#include "aac_internal.h"
#include "codec_internal.h"
#include "mp4_internal.h"

#include <sulfur/format/audio/aac.h>

#include <cmnMemory.h>
#include <voAAC.h>

#include <stdlib.h>
#include <string.h>

enum {
    ADTS_HEADER = 7,
    ADTS_CRC = 2,
    ADTS_PROBE_FRAMES = 3,
    AAC_PLANES = 8,
    AAC_ENCODE_CHANNELS = 2,
    AAC_OUTPUT_BYTES = 6144 / 8 * AAC_ENCODE_CHANNELS + ADTS_HEADER + ADTS_CRC,
    TAG_ES = 0x03,
    ID3_HEADER = 10,
};

typedef struct aac_packet {
    size_t offset;
    size_t size;
} aac_packet;

typedef struct aac_decoder {
    aac_frame_decoder *frames;
    const unsigned char *data;
    aac_packet *packets;
    size_t packet_count;
    size_t next_packet;
    uint64_t priming;
    uint64_t end;
    uint64_t emit_from;
    uint64_t cached_base;
    bool cached;
    sulfur_audio_format format;
    float samples[AAC_PLANES][AAC_FRAME_LENGTH];
} aac_decoder;

typedef struct aac_encoder {
    VO_AUDIO_CODECAPI api;
    VO_HANDLE handle;
    VO_MEM_OPERATOR memory;
    uint32_t channel_count;
    uint32_t positions[AAC_ENCODE_CHANNELS];
    size_t pending;
    int16_t block[AAC_FRAME_LENGTH * AAC_ENCODE_CHANNELS];
    float converted[AAC_FRAME_LENGTH * AAC_ENCODE_CHANNELS];
    unsigned char packet[AAC_OUTPUT_BYTES];
} aac_encoder;

typedef struct adts_header {
    aac_config config;
    size_t header_size;
    size_t frame_size;
} adts_header;

static size_t id3_size(const unsigned char *data, size_t size)
{
    if (size < ID3_HEADER || memcmp(data, "ID3", 3) != 0) {
        return 0U;
    }
    size_t length = (size_t)(data[6] & 0x7FU) << 21U | (size_t)(data[7] & 0x7FU) << 14U |
                    (size_t)(data[8] & 0x7FU) << 7U | (data[9] & 0x7FU);
    size_t total = ID3_HEADER + length + ((data[5] & 0x10U) != 0U ? ID3_HEADER : 0U);
    return total <= size ? total : 0U;
}

static bool read_adts(const unsigned char *data, size_t size, adts_header *header)
{
    if (size < ADTS_HEADER || data[0] != 0xFFU || (data[1] & 0xF6U) != 0xF0U) {
        return false;
    }
    bool crc = (data[1] & 1U) == 0U;
    header->config = (aac_config){
        .object_type = (uint32_t)(data[2] >> 6U) + 1U,
        .sample_rate_index = (uint32_t)(data[2] >> 2U) & 0xFU,
        .channel_configuration = (uint32_t)(data[2] & 1U) << 2U | (uint32_t)(data[3] >> 6U),
    };
    header->frame_size = (size_t)(data[3] & 3U) << 11U | (size_t)data[4] << 3U | (size_t)(data[5] >> 5U);
    header->header_size = ADTS_HEADER + (crc ? ADTS_CRC : 0U);
    if (header->config.sample_rate_index >= 12U || header->frame_size <= header->header_size ||
        header->frame_size > size || (data[6] & 3U) != 0U) {
        return false;
    }
    static const uint32_t rates[12] = {96000, 88200, 64000, 48000, 44100, 32000,
                                       24000, 22050, 16000, 12000, 11025, 8000};
    header->config.sample_rate = rates[header->config.sample_rate_index];
    return true;
}

static bool adts_recognize(const unsigned char *data, size_t size)
{
    size_t offset = id3_size(data, size);
    adts_header first;
    if (!read_adts(data + offset, size - offset, &first)) {
        return false;
    }
    adts_header next = first;
    for (uint32_t count = 0U; count < ADTS_PROBE_FRAMES && offset + next.frame_size < size; count++) {
        offset += next.frame_size;
        if (!read_adts(data + offset, size - offset, &next) ||
            next.config.sample_rate_index != first.config.sample_rate_index ||
            next.config.channel_configuration != first.config.channel_configuration) {
            return false;
        }
    }
    return true;
}

static bool aac_recognize(const unsigned char *data, size_t size)
{
    return adts_recognize(data, size) || mp4_recognize(data, size, "mp4a");
}

static sulfur_status open_adts(const unsigned char *data, size_t size, aac_decoder *decoder, aac_config *config)
{
    size_t offset = id3_size(data, size);
    size_t capacity = 0U;
    while (offset < size) {
        adts_header header;
        if (!read_adts(data + offset, size - offset, &header)) {
            break;
        }
        if (decoder->packet_count == 0U) {
            *config = header.config;
        } else if (header.config.sample_rate_index != config->sample_rate_index ||
                   header.config.channel_configuration != config->channel_configuration) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (decoder->packet_count == capacity) {
            capacity = capacity == 0U ? 256U : capacity * 2U;
            aac_packet *grown = realloc(decoder->packets, capacity * sizeof(*grown));
            if (grown == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            decoder->packets = grown;
        }
        decoder->packets[decoder->packet_count++] =
            (aac_packet){.offset = offset + header.header_size, .size = header.frame_size - header.header_size};
        offset += header.frame_size;
    }
    if (decoder->packet_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config->object_type != 2U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    decoder->end = (uint64_t)decoder->packet_count * AAC_FRAME_LENGTH;
    return SULFUR_STATUS_SUCCESS;
}

static bool descriptor_header(const unsigned char *data, size_t size, size_t *offset, uint32_t *tag, size_t *length)
{
    if (*offset >= size) {
        return false;
    }
    *tag = data[(*offset)++];
    *length = 0U;
    for (uint32_t count = 0U; count < 4U && *offset < size; count++) {
        unsigned char byte = data[(*offset)++];
        *length = *length << 7U | (byte & 0x7FU);
        if ((byte & 0x80U) == 0U) {
            return *length <= size - *offset;
        }
    }
    return false;
}

static sulfur_status mp4_config(const mp4_track *track, aac_config *config)
{
    size_t header = mp4_audio_entry_header(track->entry, track->entry_size);
    mp4_box esds;
    if (header == 0U || !mp4_child(track->entry + header, track->entry_size - header, "esds", &esds) ||
        esds.size < 4U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const unsigned char *data = esds.payload + 4U;
    size_t size = esds.size - 4U;
    size_t offset = 0U;
    uint32_t tag = 0U;
    size_t length = 0U;
    if (!descriptor_header(data, size, &offset, &tag, &length) || tag != TAG_ES || length < 3U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t end = offset + length;
    unsigned char flags = data[offset + 2U];
    offset += 3U;
    if ((flags & 0x80U) != 0U) {
        offset += 2U;
    }
    if ((flags & 0x40U) != 0U) {
        offset += offset < end ? 1U + data[offset] : 0U;
    }
    if ((flags & 0x20U) != 0U) {
        offset += 2U;
    }
    if (offset >= end) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return aac_parse_decoder_config_descriptor(data + offset, end - offset, config);
}

static sulfur_status open_mp4(const unsigned char *data, size_t size, aac_decoder *decoder, aac_config *config)
{
    mp4_track track;
    sulfur_status status = mp4_find_track(data, size, "mp4a", &track);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mp4_config(&track, config);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        decoder->packets = calloc(track.sample_count, sizeof(*decoder->packets));
        status = decoder->packets == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        mp4_track_release(&track);
        return status;
    }
    uint64_t total = 0U;
    for (size_t index = 0U; index < track.sample_count; index++) {
        decoder->packets[index] = (aac_packet){.offset = (size_t)track.samples[index].offset,
                                               .size = track.samples[index].size};
        total += track.samples[index].duration;
    }
    decoder->packet_count = track.sample_count;
    uint64_t available = (uint64_t)track.sample_count * AAC_FRAME_LENGTH;
    uint64_t rate = config->sample_rate;
    if (track.edited) {
        decoder->priming = track.media_start * rate / track.timescale;
        decoder->end = decoder->priming + track.media_duration * rate / track.timescale;
    } else {
        decoder->end = total * rate / track.timescale;
    }
    if (decoder->end > available) {
        decoder->end = available;
    }
    if (decoder->priming > decoder->end) {
        decoder->priming = decoder->end;
    }
    mp4_track_release(&track);
    return SULFUR_STATUS_SUCCESS;
}

static void aac_close(void *state)
{
    aac_decoder *decoder = state;
    aac_frame_decoder_destroy(decoder->frames);
    free(decoder->packets);
    free(decoder);
}

static sulfur_status aac_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                              uint64_t *frame_count, void **state)
{
    aac_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    decoder->data = data;
    aac_config config = {0};
    sulfur_status status = adts_recognize(data, size) ? open_adts(data, size, decoder, &config)
                                                       : open_mp4(data, size, decoder, &config);
    decoder->format = (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = config.sample_rate,
    };
    if (status == SULFUR_STATUS_SUCCESS && !aac_configuration_channels(config.channel_configuration, &decoder->format)) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = aac_frame_decoder_create(&config, &decoder->frames);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        aac_close(decoder);
        return status;
    }
    decoder->emit_from = decoder->priming;
    *format = decoder->format;
    *frame_count = decoder->end - decoder->priming;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_packet(aac_decoder *decoder)
{
    const aac_packet *packet = &decoder->packets[decoder->next_packet++];
    float *planes[AAC_PLANES];
    for (uint32_t channel = 0U; channel < AAC_PLANES; channel++) {
        planes[channel] = decoder->samples[channel];
    }
    uint32_t channels = 0U;
    sulfur_status status = aac_frame_decoder_decode(decoder->frames, decoder->data + packet->offset, packet->size,
                                                    planes, decoder->format.channel_count, &channels);
    if (status == SULFUR_STATUS_SUCCESS && channels != decoder->format.channel_count) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return status;
}

static sulfur_status aac_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    aac_decoder *decoder = state;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format};
    while (decoder->emit_from < decoder->end) {
        if (!decoder->cached || decoder->emit_from >= decoder->cached_base + AAC_FRAME_LENGTH) {
            if (decoder->next_packet >= decoder->packet_count) {
                break;
            }
            decoder->cached_base = (uint64_t)decoder->next_packet * AAC_FRAME_LENGTH;
            sulfur_status status = decode_packet(decoder);
            decoder->cached = status == SULFUR_STATUS_SUCCESS;
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            continue;
        }
        uint64_t low = decoder->emit_from;
        uint64_t high = decoder->cached_base + AAC_FRAME_LENGTH < decoder->end
                            ? decoder->cached_base + AAC_FRAME_LENGTH
                            : decoder->end;
        if (high - low > frames) {
            high = low + frames;
        }
        for (uint32_t channel = 0U; channel < decoder->format.channel_count; channel++) {
            decoded->planes[channel] = decoder->samples[channel] + (low - decoder->cached_base);
        }
        decoded->frames = (size_t)(high - low);
        decoder->emit_from = high;
        break;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status aac_seek(void *state, uint64_t frame)
{
    aac_decoder *decoder = state;
    uint64_t target = decoder->priming + frame;
    if (target > decoder->end) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t packet = (size_t)(target / AAC_FRAME_LENGTH);
    aac_frame_decoder_reset(decoder->frames);
    decoder->next_packet = packet > 0U ? packet - 1U : 0U;
    if (packet > 0U && decoder->next_packet < decoder->packet_count) {
        sulfur_status status = decode_packet(decoder);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    decoder->next_packet = packet;
    decoder->emit_from = target;
    decoder->cached = false;
    return SULFUR_STATUS_SUCCESS;
}

static void aac_end_encode(void *state)
{
    aac_encoder *encoder = state;
    if (encoder == NULL) {
        return;
    }
    if (encoder->handle != NULL) {
        encoder->api.Uninit(encoder->handle);
    }
    free(encoder);
}

static sulfur_status aac_begin_encode(const sulfur_audio_format *format, const sulfur_audio_encoder_options *options,
                                      audio_codec_output *output, void **state)
{
    (void)output;
    sulfur_audio_channel order[AAC_ENCODE_CHANNELS];
    if (format->channel_count > AAC_ENCODE_CHANNELS || !audio_codec_vorbis_channels(format->channel_count, order)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    aac_encoder *encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    encoder->channel_count = format->channel_count;
    if (!audio_codec_channel_positions(format, order, encoder->positions) ||
        aac_sample_rate_index(format->sample_rate) >= 12U || voGetAACEncAPI(&encoder->api) != VO_ERR_NONE) {
        aac_end_encode(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    static const uint32_t rates[12] = {96000, 88200, 64000, 48000, 44100, 32000,
                                       24000, 22050, 16000, 12000, 11025, 8000};
    if (rates[aac_sample_rate_index(format->sample_rate)] != format->sample_rate) {
        aac_end_encode(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    encoder->memory = (VO_MEM_OPERATOR){
        .Alloc = cmnMemAlloc, .Free = cmnMemFree, .Set = cmnMemSet, .Copy = cmnMemCopy, .Check = cmnMemCheck};
    VO_CODEC_INIT_USERDATA user = {.memflag = VO_IMF_USERMEMOPERATOR, .memData = &encoder->memory};
    if (encoder->api.Init(&encoder->handle, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE) {
        encoder->handle = NULL;
        aac_end_encode(encoder);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t bitrate = options->bitrate;
    if (bitrate == 0U && options->quality > 0.0f) {
        bitrate = (uint32_t)((float)format->channel_count * (24000.0f + audio_codec_quality(options, 0.5f) * 136000.0f));
    }
    AACENC_PARAM parameters = {
        .sampleRate = (int)format->sample_rate,
        .bitRate = (int)bitrate,
        .nChannels = (short)format->channel_count,
        .adtsUsed = 1,
    };
    if (encoder->api.SetParam(encoder->handle, VO_PID_AAC_ENCPARAM, &parameters) != VO_ERR_NONE) {
        aac_end_encode(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *state = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status encode_block(aac_encoder *encoder, audio_codec_output *output)
{
    VO_CODECBUFFER input = {
        .Buffer = (VO_PBYTE)encoder->block,
        .Length = (VO_U32)(AAC_FRAME_LENGTH * encoder->channel_count * sizeof(int16_t)),
    };
    if (encoder->api.SetInputData(encoder->handle, &input) != VO_ERR_NONE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (;;) {
        VO_CODECBUFFER packet = {.Buffer = encoder->packet, .Length = sizeof(encoder->packet)};
        VO_AUDIO_OUTPUTINFO info = {0};
        VO_U32 result = encoder->api.GetOutputData(encoder->handle, &packet, &info);
        if (result == VO_ERR_INPUT_BUFFER_SMALL) {
            encoder->pending = 0U;
            return SULFUR_STATUS_SUCCESS;
        }
        if (result != VO_ERR_NONE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = audio_codec_output_append(output, encoder->packet, packet.Length);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
}

static int16_t to_pcm(float sample)
{
    float scaled = sample * 32768.0f;
    return scaled >= 32767.0f ? 32767 : scaled <= -32768.0f ? -32768 : (int16_t)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
}

static sulfur_status aac_encode(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output)
{
    aac_encoder *encoder = state;
    uint32_t channels = encoder->channel_count;
    for (size_t done = 0U; done < source->frames;) {
        size_t space = AAC_FRAME_LENGTH - encoder->pending;
        size_t frames = source->frames - done < space ? source->frames - done : space;
        sulfur_audio_buffer_view part;
        sulfur_status status = sulfur_audio_buffer_view_slice(source, done, frames, &part);
        sulfur_audio_buffer_view converted = {.format = source->format, .planes = {encoder->converted}, .frames = frames};
        converted.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
        converted.format.layout = SULFUR_AUDIO_INTERLEAVED;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_convert(&part, &converted);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (size_t frame = 0U; frame < frames; frame++) {
            for (uint32_t channel = 0U; channel < channels; channel++) {
                encoder->block[(encoder->pending + frame) * channels + encoder->positions[channel]] =
                    to_pcm(encoder->converted[frame * channels + channel]);
            }
        }
        encoder->pending += frames;
        done += frames;
        if (encoder->pending == AAC_FRAME_LENGTH) {
            status = encode_block(encoder, output);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status aac_finish_encode(void *state, audio_codec_output *output)
{
    aac_encoder *encoder = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (encoder->pending > 0U) {
        memset(encoder->block + encoder->pending * encoder->channel_count, 0,
               (AAC_FRAME_LENGTH - encoder->pending) * encoder->channel_count * sizeof(int16_t));
        status = encode_block(encoder, output);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        memset(encoder->block, 0, sizeof(encoder->block));
        status = encode_block(encoder, output);
    }
    return status;
}

static const sulfur_audio_codec aac_codec = {
    .recognize = aac_recognize,
    .open = aac_open,
    .decode = aac_decode,
    .seek = aac_seek,
    .close = aac_close,
    .begin_encode = aac_begin_encode,
    .encode = aac_encode,
    .finish_encode = aac_finish_encode,
    .end_encode = aac_end_encode,
};

const sulfur_audio_codec *sulfur_audio_aac_codec(void)
{
    return &aac_codec;
}
