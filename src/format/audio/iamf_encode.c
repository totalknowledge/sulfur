#include "iamf_internal.h"

#include "aac_internal.h"

#include <sulfur/audio/post.h>

#include <FLAC/stream_encoder.h>
#include <cmnMemory.h>
#include <opus.h>
#include <voAAC.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    OPUS_RATE = 48000,
    OPUS_FRAME = 960,
    DEFAULT_FRAME = 1024,
    AAC_DELAY = 1600,
    MAX_PACKET = 8192,
    FLAC_LEVEL = 5,
    FIRST_PARAMETER = 100,
};

typedef struct encoded_frame {
    unsigned char *bytes;
    size_t size;
} encoded_frame;

typedef struct encoded_substream {
    uint32_t id;
    uint32_t channels;
    const float *planes[2];
    encoded_frame *frames;
    size_t count;
} encoded_substream;

typedef struct element_plan {
    sulfur_iamf_audio_element element;
    uint32_t first_substream;
    float *owned[IAMF_SYMBOL_COUNT];
    float mix_gain_db;
    uint32_t mix_gain_id;
} element_plan;

typedef struct encode_job {
    const sulfur_iamf_encoder_description *desc;
    uint32_t sample_rate;
    uint32_t frame_length;
    uint32_t bit_depth;
    uint64_t frames;
    uint32_t delay;
    size_t units;
    element_plan *plans;
    encoded_substream substreams[SULFUR_IAMF_MAX_SUBSTREAMS * 4];
    uint32_t substream_count;
    iamf_writer codec_config;
} encode_job;

static bool same_channels(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    if (first->channel_count != second->channel_count) {
        return false;
    }
    for (uint32_t index = 0U; index < first->channel_count; index++) {
        bool found = false;
        for (uint32_t other = 0U; other < second->channel_count && !found; other++) {
            found = first->channels[index] == second->channels[other];
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static bool standard_code(sulfur_audio_standard_layout standard, uint32_t *layout, uint32_t *expanded)
{
    static const struct {
        sulfur_audio_standard_layout standard;
        uint8_t layout;
        uint8_t expanded;
    } codes[] = {
        {SULFUR_AUDIO_LAYOUT_MONO, 0, 0},     {SULFUR_AUDIO_LAYOUT_STEREO, 1, 0},    {SULFUR_AUDIO_LAYOUT_5_1, 2, 0},
        {SULFUR_AUDIO_LAYOUT_5_1_2, 3, 0},    {SULFUR_AUDIO_LAYOUT_5_1_4, 4, 0},     {SULFUR_AUDIO_LAYOUT_7_1, 5, 0},
        {SULFUR_AUDIO_LAYOUT_7_1_2, 6, 0},    {SULFUR_AUDIO_LAYOUT_7_1_4, 7, 0},     {SULFUR_AUDIO_LAYOUT_3_1_2, 8, 0},
        {SULFUR_AUDIO_LAYOUT_9_1_6, 15, 8},   {SULFUR_AUDIO_LAYOUT_7_1_5_4, 15, 16}, {SULFUR_AUDIO_LAYOUT_22_2, 15, 13},
    };
    for (size_t index = 0U; index < sizeof(codes) / sizeof(codes[0]); index++) {
        if (codes[index].standard == standard) {
            *layout = codes[index].layout;
            *expanded = codes[index].expanded;
            return true;
        }
    }
    return false;
}

static bool detect_layout(const sulfur_audio_format *format, uint32_t *layout, uint32_t *expanded)
{
    for (uint32_t standard = SULFUR_AUDIO_LAYOUT_MONO; standard <= SULFUR_AUDIO_LAYOUT_22_2; standard++) {
        sulfur_audio_format candidate = {0};
        if (standard_code((sulfur_audio_standard_layout)standard, layout, expanded) &&
            iamf_layout_channels(*layout, *expanded, &candidate) && same_channels(&candidate, format)) {
            return true;
        }
    }
    return false;
}

static const float *input_plane(const sulfur_audio_buffer_view *view, sulfur_audio_channel channel)
{
    for (uint32_t index = 0U; index < view->format.channel_count; index++) {
        if (view->format.channels[index] == channel) {
            return view->planes[index];
        }
    }
    return NULL;
}

static sulfur_status add_substream(encode_job *job, uint32_t channels, const float *first, const float *second)
{
    if (job->substream_count == sizeof(job->substreams) / sizeof(job->substreams[0])) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    encoded_substream *substream = &job->substreams[job->substream_count];
    *substream = (encoded_substream){.id = job->substream_count, .channels = channels, .planes = {first, second}};
    job->substream_count++;
    return SULFUR_STATUS_SUCCESS;
}

static float *symbol_plane(element_plan *plan, iamf_symbol symbol, size_t frames)
{
    if (plan->owned[symbol] == NULL) {
        plan->owned[symbol] = calloc(frames > 0U ? frames : 1U, sizeof(float));
    }
    return plan->owned[symbol];
}

static sulfur_status downmix(element_plan *plan, size_t frames)
{
    const iamf_demix *mode = &iamf_demix_modes[0];
    float *s[IAMF_SYMBOL_COUNT];
    for (uint32_t symbol = 0U; symbol < IAMF_SYMBOL_COUNT; symbol++) {
        s[symbol] = plan->owned[symbol];
    }
    for (uint32_t side = 0U; side < 2U; side++) {
        if (s[IAMF_LSS7 + side] != NULL && s[IAMF_LS5 + side] == NULL) {
            s[IAMF_LS5 + side] = symbol_plane(plan, (iamf_symbol)(IAMF_LS5 + side), frames);
            for (size_t at = 0U; s[IAMF_LS5 + side] != NULL && at < frames; at++) {
                s[IAMF_LS5 + side][at] = mode->alpha * s[IAMF_LSS7 + side][at] + mode->beta * s[IAMF_LRS7 + side][at];
            }
        }
        if (s[IAMF_LS5 + side] != NULL && s[IAMF_L3 + side] == NULL) {
            s[IAMF_L3 + side] = symbol_plane(plan, (iamf_symbol)(IAMF_L3 + side), frames);
            for (size_t at = 0U; s[IAMF_L3 + side] != NULL && at < frames; at++) {
                s[IAMF_L3 + side][at] = s[IAMF_L5 + side][at] + mode->delta * s[IAMF_LS5 + side][at];
            }
        }
        if (s[IAMF_LTB4 + side] != NULL && s[IAMF_LTF2 + side] == NULL) {
            s[IAMF_LTF2 + side] = symbol_plane(plan, (iamf_symbol)(IAMF_LTF2 + side), frames);
            for (size_t at = 0U; s[IAMF_LTF2 + side] != NULL && at < frames; at++) {
                s[IAMF_LTF2 + side][at] = s[IAMF_LTF4 + side][at] + mode->gamma * s[IAMF_LTB4 + side][at];
            }
        }
        if (s[IAMF_LTF2 + side] != NULL && s[IAMF_LTF3 + side] == NULL) {
            s[IAMF_LTF3 + side] = symbol_plane(plan, (iamf_symbol)(IAMF_LTF3 + side), frames);
            for (size_t at = 0U; s[IAMF_LTF3 + side] != NULL && at < frames; at++) {
                s[IAMF_LTF3 + side][at] = s[IAMF_LTF2 + side][at];
            }
        }
        if (s[IAMF_L3 + side] != NULL && s[IAMF_C] != NULL && s[IAMF_L2 + side] == NULL) {
            s[IAMF_L2 + side] = symbol_plane(plan, (iamf_symbol)(IAMF_L2 + side), frames);
            for (size_t at = 0U; s[IAMF_L2 + side] != NULL && at < frames; at++) {
                s[IAMF_L2 + side][at] = s[IAMF_L3 + side][at] + 0.707f * s[IAMF_C][at];
            }
        }
    }
    if (s[IAMF_L2] != NULL && s[IAMF_R2] != NULL && s[IAMF_MONO] == NULL) {
        s[IAMF_MONO] = symbol_plane(plan, IAMF_MONO, frames);
        for (size_t at = 0U; s[IAMF_MONO] != NULL && at < frames; at++) {
            s[IAMF_MONO][at] = 0.5f * (s[IAMF_L2][at] + s[IAMF_R2][at]);
        }
    }
    for (uint32_t symbol = 0U; symbol < IAMF_SYMBOL_COUNT; symbol++) {
        if (s[symbol] != NULL && plan->owned[symbol] == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status plan_layers(encode_job *job, element_plan *plan, const sulfur_iamf_element_description *desc,
                                 const sulfur_audio_buffer_view *planar)
{
    sulfur_iamf_audio_element *element = &plan->element;
    element->layer_count = (uint32_t)desc->layer_count;
    for (uint32_t layer = 0U; layer < element->layer_count; layer++) {
        uint32_t expanded = 0U;
        if (!standard_code(desc->layers[layer], &element->layers[layer].loudspeaker_layout, &expanded) ||
            !iamf_scalable_layout(element->layers[layer].loudspeaker_layout)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    sulfur_audio_format top = {0};
    iamf_layout_channels(element->layers[element->layer_count - 1U].loudspeaker_layout, 0U, &top);
    if (!same_channels(&top, &planar->format)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    iamf_symbol outputs[SULFUR_AUDIO_MAX_CHANNELS];
    iamf_output_symbols(element, outputs);
    for (uint32_t channel = 0U; channel < top.channel_count; channel++) {
        float *plane = symbol_plane(plan, outputs[channel], planar->frames);
        if (plane == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(plane, input_plane(planar, top.channels[channel]), planar->frames * sizeof(float));
    }
    sulfur_status status = downmix(plan, planar->frames);
    for (uint32_t layer = 0U; layer < element->layer_count && status == SULFUR_STATUS_SUCCESS; layer++) {
        iamf_symbol symbols[IAMF_SYMBOL_COUNT];
        uint32_t count = 0U;
        uint32_t pairs = 0U;
        status = iamf_layer_symbols(element, layer, symbols, &count, &pairs);
        for (uint32_t index = 0U; index < count && status == SULFUR_STATUS_SUCCESS;) {
            if (plan->owned[symbols[index]] == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            bool pair = index / 2U < pairs && index < pairs * 2U;
            status = add_substream(job, pair ? 2U : 1U, plan->owned[symbols[index]],
                                   pair ? plan->owned[symbols[index + 1U]] : NULL);
            index += pair ? 2U : 1U;
        }
        element->layers[layer].substream_count = count - pairs;
        element->layers[layer].coupled_substream_count = pairs;
    }
    element->demixing = true;
    return status;
}

static sulfur_status plan_element(encode_job *job, element_plan *plan, const sulfur_iamf_element_description *desc,
                                  const sulfur_audio_buffer_view *planar)
{
    sulfur_iamf_audio_element *element = &plan->element;
    element->type = desc->type;
    plan->first_substream = job->substream_count;
    plan->mix_gain_db = desc->mix_gain_db;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (desc->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        uint32_t order = (uint32_t)lround(sqrt((double)planar->format.channel_count)) - 1U;
        if ((order + 1U) * (order + 1U) != planar->format.channel_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        element->ambisonics_mode = SULFUR_IAMF_AMBISONICS_MONO;
        element->ambisonics_channels = planar->format.channel_count;
        for (uint32_t channel = 0U; channel < planar->format.channel_count && status == SULFUR_STATUS_SUCCESS;
             channel++) {
            status = add_substream(job, 1U, planar->planes[channel], NULL);
        }
    } else if (desc->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED && desc->layer_count > 1U) {
        status = plan_layers(job, plan, desc, planar);
    } else if (desc->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
        element->layer_count = 1U;
        sulfur_iamf_layer *layer = &element->layers[0];
        if (!detect_layout(&planar->format, &layer->loudspeaker_layout, &layer->expanded_layout)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        sulfur_audio_format layout = {0};
        iamf_layout_channels(layer->loudspeaker_layout, layer->expanded_layout, &layout);
        uint32_t order[SULFUR_AUDIO_MAX_CHANNELS];
        uint32_t pairs = iamf_substream_order(&layout, SULFUR_AUDIO_MAX_CHANNELS, order);
        for (uint32_t index = 0U; index < layout.channel_count && status == SULFUR_STATUS_SUCCESS;) {
            bool pair = index < pairs * 2U;
            status = add_substream(job, pair ? 2U : 1U, input_plane(planar, layout.channels[order[index]]),
                                   pair ? input_plane(planar, layout.channels[order[index + 1U]]) : NULL);
            index += pair ? 2U : 1U;
        }
        layer->coupled_substream_count = pairs;
        layer->substream_count = layout.channel_count - pairs;
    } else {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->substream_count = job->substream_count - plan->first_substream;
    if (status == SULFUR_STATUS_SUCCESS && element->substream_count > SULFUR_IAMF_MAX_SUBSTREAMS) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    for (uint32_t index = 0U; status == SULFUR_STATUS_SUCCESS && index < element->substream_count; index++) {
        element->substream_ids[index] = plan->first_substream + index;
    }
    return status;
}

static void frame_samples(const encode_job *job, const encoded_substream *substream, size_t unit, uint32_t channel,
                          float *samples)
{
    for (uint32_t sample = 0U; sample < job->frame_length; sample++) {
        uint64_t at = (uint64_t)unit * job->frame_length + sample;
        samples[sample] = at < job->frames ? substream->planes[channel][at] : 0.0f;
    }
}

static sulfur_status store_frame(encoded_substream *substream, size_t unit, const void *bytes, size_t size)
{
    substream->frames[unit].bytes = malloc(size > 0U ? size : 1U);
    if (substream->frames[unit].bytes == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(substream->frames[unit].bytes, bytes, size);
    substream->frames[unit].size = size;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status encode_lpcm(encode_job *job, encoded_substream *substream)
{
    uint32_t bytes = job->bit_depth / 8U;
    size_t size = (size_t)job->frame_length * substream->channels * bytes;
    unsigned char *packet = malloc(size);
    float *samples = malloc((size_t)job->frame_length * 2U * sizeof(float));
    sulfur_status status = packet == NULL || samples == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    double scale = (double)(1U << (job->bit_depth - 1U));
    for (size_t unit = 0U; unit < job->units && status == SULFUR_STATUS_SUCCESS; unit++) {
        for (uint32_t channel = 0U; channel < substream->channels; channel++) {
            frame_samples(job, substream, unit, channel, samples + channel * job->frame_length);
        }
        for (uint32_t sample = 0U; sample < job->frame_length; sample++) {
            for (uint32_t channel = 0U; channel < substream->channels; channel++) {
                double value = round((double)samples[channel * job->frame_length + sample] * scale);
                value = value > scale - 1.0 ? scale - 1.0 : value < -scale ? -scale : value;
                uint32_t word = (uint32_t)(int32_t)value;
                unsigned char *at = packet + ((size_t)sample * substream->channels + channel) * bytes;
                for (uint32_t byte = 0U; byte < bytes; byte++) {
                    at[byte] = (unsigned char)(word >> (8U * byte));
                }
            }
        }
        status = store_frame(substream, unit, packet, size);
    }
    free(packet);
    free(samples);
    return status;
}

static sulfur_status encode_opus(encode_job *job, encoded_substream *substream)
{
    int error = 0;
    OpusEncoder *encoder = opus_encoder_create(OPUS_RATE, (int)substream->channels, OPUS_APPLICATION_AUDIO, &error);
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_audio_encoder_options *options = &job->desc->options;
    opus_int32 bitrate = OPUS_AUTO;
    if (options->bitrate != 0U) {
        bitrate = (opus_int32)options->bitrate;
    } else if (options->quality > 0.0f) {
        bitrate = (opus_int32)((float)substream->channels * (6000.0f + options->quality * 122000.0f));
    }
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(bitrate));
    float *samples = malloc((size_t)job->frame_length * 2U * sizeof(float));
    float *interleaved = malloc((size_t)job->frame_length * 2U * sizeof(float));
    unsigned char *packet = malloc(MAX_PACKET);
    sulfur_status status = samples == NULL || interleaved == NULL || packet == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
                                                                                    : SULFUR_STATUS_SUCCESS;
    for (size_t unit = 0U; unit < job->units && status == SULFUR_STATUS_SUCCESS; unit++) {
        for (uint32_t channel = 0U; channel < substream->channels; channel++) {
            frame_samples(job, substream, unit, channel, samples + channel * job->frame_length);
        }
        for (uint32_t sample = 0U; sample < job->frame_length; sample++) {
            for (uint32_t channel = 0U; channel < substream->channels; channel++) {
                interleaved[sample * substream->channels + channel] = samples[channel * job->frame_length + sample];
            }
        }
        opus_int32 size = opus_encode_float(encoder, interleaved, (int)job->frame_length, packet, MAX_PACKET);
        status = size < 0 ? SULFUR_STATUS_INVALID_ARGUMENT : store_frame(substream, unit, packet, (size_t)size);
    }
    free(samples);
    free(interleaved);
    free(packet);
    opus_encoder_destroy(encoder);
    return status;
}

static sulfur_status encode_aac(encode_job *job, encoded_substream *substream)
{
    VO_AUDIO_CODECAPI api;
    VO_HANDLE handle = NULL;
    VO_MEM_OPERATOR memory = {
        .Alloc = cmnMemAlloc, .Free = cmnMemFree, .Set = cmnMemSet, .Copy = cmnMemCopy, .Check = cmnMemCheck};
    VO_CODEC_INIT_USERDATA user = {.memflag = VO_IMF_USERMEMOPERATOR, .memData = &memory};
    if (voGetAACEncAPI(&api) != VO_ERR_NONE || api.Init(&handle, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_audio_encoder_options *options = &job->desc->options;
    uint32_t bitrate = options->bitrate;
    if (bitrate == 0U && options->quality > 0.0f) {
        bitrate = (uint32_t)((float)substream->channels * (24000.0f + options->quality * 136000.0f));
    }
    AACENC_PARAM parameters = {
        .sampleRate = (int)job->sample_rate,
        .bitRate = (int)bitrate,
        .nChannels = (short)substream->channels,
        .adtsUsed = 0,
    };
    sulfur_status status = api.SetParam(handle, VO_PID_AAC_ENCPARAM, &parameters) == VO_ERR_NONE
                               ? SULFUR_STATUS_SUCCESS
                               : SULFUR_STATUS_UNSUPPORTED;
    int16_t *block = malloc((size_t)AAC_FRAME_LENGTH * 2U * sizeof(int16_t));
    float *samples = malloc((size_t)AAC_FRAME_LENGTH * 2U * sizeof(float));
    unsigned char *packet = malloc(MAX_PACKET);
    if (status == SULFUR_STATUS_SUCCESS && (block == NULL || samples == NULL || packet == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t unit = 0U; unit < job->units && status == SULFUR_STATUS_SUCCESS; unit++) {
        for (uint32_t channel = 0U; channel < substream->channels; channel++) {
            frame_samples(job, substream, unit, channel, samples + channel * AAC_FRAME_LENGTH);
        }
        for (uint32_t sample = 0U; sample < AAC_FRAME_LENGTH; sample++) {
            for (uint32_t channel = 0U; channel < substream->channels; channel++) {
                float scaled = samples[channel * AAC_FRAME_LENGTH + sample] * 32768.0f;
                block[sample * substream->channels + channel] =
                    scaled >= 32767.0f ? 32767 : scaled <= -32768.0f ? -32768 : (int16_t)lrintf(scaled);
            }
        }
        VO_CODECBUFFER input = {.Buffer = (VO_PBYTE)block,
                                .Length = (VO_U32)(AAC_FRAME_LENGTH * substream->channels * sizeof(int16_t))};
        VO_CODECBUFFER output = {.Buffer = packet, .Length = MAX_PACKET};
        VO_AUDIO_OUTPUTINFO info = {0};
        if (api.SetInputData(handle, &input) != VO_ERR_NONE ||
            api.GetOutputData(handle, &output, &info) != VO_ERR_NONE) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        status = store_frame(substream, unit, packet, output.Length);
    }
    free(block);
    free(samples);
    free(packet);
    api.Uninit(handle);
    return status;
}

typedef struct flac_output {
    iamf_writer *header;
    encoded_substream *substream;
    size_t unit;
    size_t units;
    sulfur_status status;
} flac_output;

static FLAC__StreamEncoderWriteStatus flac_write(const FLAC__StreamEncoder *stream, const FLAC__byte bytes[],
                                                 size_t size, uint32_t samples, uint32_t frame, void *user)
{
    (void)stream;
    (void)frame;
    flac_output *output = user;
    if (samples == 0U) {
        if (output->unit == 0U && output->header != NULL) {
            iamf_write_bytes(output->header, bytes, size);
        }
        return FLAC__STREAM_ENCODER_WRITE_STATUS_OK;
    }
    if (output->unit >= output->units) {
        output->status = SULFUR_STATUS_INVALID_ARGUMENT;
        return FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
    }
    output->status = store_frame(output->substream, output->unit++, bytes, size);
    return output->status == SULFUR_STATUS_SUCCESS ? FLAC__STREAM_ENCODER_WRITE_STATUS_OK
                                                   : FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
}

static sulfur_status encode_flac(encode_job *job, encoded_substream *substream, iamf_writer *header)
{
    FLAC__StreamEncoder *encoder = FLAC__stream_encoder_new();
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    flac_output output = {.header = header, .substream = substream, .units = job->units};
    FLAC__stream_encoder_set_channels(encoder, substream->channels);
    FLAC__stream_encoder_set_bits_per_sample(encoder, job->bit_depth);
    FLAC__stream_encoder_set_sample_rate(encoder, job->sample_rate);
    FLAC__stream_encoder_set_blocksize(encoder, job->frame_length);
    FLAC__stream_encoder_set_compression_level(encoder, FLAC_LEVEL);
    FLAC__stream_encoder_set_blocksize(encoder, job->frame_length);
    FLAC__stream_encoder_set_streamable_subset(encoder, false);
    sulfur_status status = FLAC__stream_encoder_init_stream(encoder, flac_write, NULL, NULL, NULL, &output) ==
                                   FLAC__STREAM_ENCODER_INIT_STATUS_OK
                               ? SULFUR_STATUS_SUCCESS
                               : SULFUR_STATUS_UNSUPPORTED;
    FLAC__int32 *interleaved = malloc((size_t)job->frame_length * 2U * sizeof(FLAC__int32));
    float *samples = malloc((size_t)job->frame_length * 2U * sizeof(float));
    if (status == SULFUR_STATUS_SUCCESS && (interleaved == NULL || samples == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    double scale = (double)(1U << (job->bit_depth - 1U));
    for (size_t unit = 0U; unit < job->units && status == SULFUR_STATUS_SUCCESS; unit++) {
        for (uint32_t channel = 0U; channel < substream->channels; channel++) {
            frame_samples(job, substream, unit, channel, samples + channel * job->frame_length);
        }
        for (uint32_t sample = 0U; sample < job->frame_length; sample++) {
            for (uint32_t channel = 0U; channel < substream->channels; channel++) {
                double value = round((double)samples[channel * job->frame_length + sample] * scale);
                interleaved[sample * substream->channels + channel] =
                    (FLAC__int32)(value > scale - 1.0 ? scale - 1.0 : value < -scale ? -scale : value);
            }
        }
        if (!FLAC__stream_encoder_process_interleaved(encoder, interleaved, job->frame_length)) {
            status = output.status != SULFUR_STATUS_SUCCESS ? output.status : SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !FLAC__stream_encoder_finish(encoder)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS && output.unit != job->units) {
        status = output.status != SULFUR_STATUS_SUCCESS ? output.status : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    free(interleaved);
    free(samples);
    FLAC__stream_encoder_delete(encoder);
    return status;
}

static void write_codec_config(encode_job *job, iamf_writer *payload, const iamf_writer *flac_header)
{
    static const char *const codes[] = {"", "Opus", "mp4a", "fLaC", "ipcm"};
    iamf_write_leb128(payload, 0U);
    iamf_write_bytes(payload, codes[job->desc->codec], 4U);
    iamf_write_leb128(payload, job->frame_length);
    int32_t roll = job->desc->codec == SULFUR_IAMF_CODEC_OPUS
                       ? -(int32_t)((3840U + job->frame_length - 1U) / job->frame_length)
                   : job->desc->codec == SULFUR_IAMF_CODEC_AAC ? -1
                                                                : 0;
    iamf_write_bits(payload, (uint32_t)roll & 0xFFFFU, 16U);
    switch (job->desc->codec) {
    case SULFUR_IAMF_CODEC_OPUS:
        iamf_write_bits(payload, 1U, 8U);
        iamf_write_bits(payload, 2U, 8U);
        iamf_write_bits(payload, job->delay, 16U);
        iamf_write_bits(payload, job->sample_rate, 32U);
        iamf_write_bits(payload, 0U, 16U);
        iamf_write_bits(payload, 0U, 8U);
        break;
    case SULFUR_IAMF_CODEC_AAC: {
        uint32_t index = aac_sample_rate_index(job->sample_rate);
        static const unsigned char head[] = {0x04, 0x11, 0x40, 0x15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        iamf_write_bytes(payload, head, sizeof(head));
        iamf_write_bits(payload, 0x05U, 8U);
        iamf_write_bits(payload, 2U, 8U);
        iamf_write_bits(payload, 2U, 5U);
        iamf_write_bits(payload, index, 4U);
        iamf_write_bits(payload, 2U, 4U);
        iamf_write_bits(payload, 0U, 3U);
        break;
    }
    case SULFUR_IAMF_CODEC_FLAC:
        iamf_write_bytes(payload, flac_header->bytes + 4U, flac_header->size - 4U);
        break;
    case SULFUR_IAMF_CODEC_LPCM:
        iamf_write_bits(payload, 1U, 8U);
        iamf_write_bits(payload, job->bit_depth, 8U);
        iamf_write_bits(payload, job->sample_rate, 32U);
        break;
    }
}

static void write_parameter_base(iamf_writer *payload, uint32_t id, uint32_t rate, uint32_t duration)
{
    iamf_write_leb128(payload, id);
    iamf_write_leb128(payload, rate);
    iamf_write_bits(payload, duration == 0U ? 1U : 0U, 1U);
    iamf_write_bits(payload, 0U, 7U);
    if (duration != 0U) {
        iamf_write_leb128(payload, duration);
        iamf_write_leb128(payload, duration);
    }
}

static void write_audio_element(encode_job *job, uint32_t index, iamf_writer *payload)
{
    const element_plan *plan = &job->plans[index];
    const sulfur_iamf_audio_element *element = &plan->element;
    iamf_write_leb128(payload, index);
    iamf_write_bits(payload, element->type, 3U);
    iamf_write_bits(payload, 0U, 5U);
    iamf_write_leb128(payload, 0U);
    iamf_write_leb128(payload, element->substream_count);
    for (uint32_t substream = 0U; substream < element->substream_count; substream++) {
        iamf_write_leb128(payload, element->substream_ids[substream]);
    }
    iamf_write_leb128(payload, element->demixing ? 1U : 0U);
    if (element->demixing) {
        iamf_write_leb128(payload, IAMF_PARAMETER_DEMIXING);
        write_parameter_base(payload, FIRST_PARAMETER + 2U * index, job->sample_rate, job->frame_length);
        iamf_write_bits(payload, 0U, 4U);
        iamf_write_bits(payload, 0U, 4U);
    }
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        iamf_write_leb128(payload, SULFUR_IAMF_AMBISONICS_MONO);
        iamf_write_bits(payload, element->ambisonics_channels, 8U);
        iamf_write_bits(payload, element->substream_count, 8U);
        for (uint32_t channel = 0U; channel < element->ambisonics_channels; channel++) {
            iamf_write_bits(payload, channel, 8U);
        }
        return;
    }
    iamf_write_bits(payload, element->layer_count, 3U);
    iamf_write_bits(payload, 0U, 5U);
    for (uint32_t layer = 0U; layer < element->layer_count; layer++) {
        const sulfur_iamf_layer *info = &element->layers[layer];
        iamf_write_bits(payload, info->loudspeaker_layout, 4U);
        iamf_write_bits(payload, 0U, 4U);
        iamf_write_bits(payload, info->substream_count, 8U);
        iamf_write_bits(payload, info->coupled_substream_count, 8U);
        if (layer == 0U && info->loudspeaker_layout == IAMF_LAYOUT_EXPANDED) {
            iamf_write_bits(payload, info->expanded_layout, 8U);
        }
    }
}

static void write_q78(iamf_writer *payload, double value)
{
    long scaled = lround(value * 256.0);
    scaled = scaled > 32767 ? 32767 : scaled < -32768 ? -32768 : scaled;
    iamf_write_bits(payload, (uint32_t)scaled & 0xFFFFU, 16U);
}

static bool sound_system(const sulfur_audio_layout *layout, uint32_t *system)
{
    for (uint32_t candidate = 0U; candidate < 15U; candidate++) {
        sulfur_iamf_loudness loudness = {.layout_type = SULFUR_IAMF_LAYOUT_LOUDSPEAKERS, .sound_system = candidate};
        sulfur_audio_layout standard;
        if (sulfur_iamf_layout_for_loudness(&loudness, &standard) != SULFUR_STATUS_SUCCESS ||
            standard.speaker_count != layout->speaker_count) {
            continue;
        }
        bool same = true;
        for (uint32_t index = 0U; index < layout->speaker_count && same; index++) {
            bool found = false;
            for (uint32_t other = 0U; other < standard.speaker_count && !found; other++) {
                found = layout->speakers[index].channel == standard.speakers[other].channel;
            }
            same = found;
        }
        if (same) {
            *system = candidate;
            return true;
        }
    }
    return false;
}

static void write_mix_presentation(encode_job *job, const sulfur_audio_layout *layouts, const uint32_t *systems,
                                   const sulfur_audio_loudness *measured, size_t layout_count, iamf_writer *payload)
{
    const sulfur_iamf_encoder_description *desc = job->desc;
    iamf_write_leb128(payload, 0U);
    bool labelled = desc->annotation != NULL;
    iamf_write_leb128(payload, labelled ? 1U : 0U);
    if (labelled) {
        iamf_write_string(payload, "und");
        iamf_write_string(payload, desc->annotation);
    }
    iamf_write_leb128(payload, 1U);
    iamf_write_leb128(payload, desc->element_count);
    for (size_t index = 0U; index < desc->element_count; index++) {
        iamf_write_leb128(payload, index);
        if (labelled) {
            iamf_write_string(payload, desc->annotation);
        }
        iamf_write_bits(payload, 0U, 8U);
        iamf_write_leb128(payload, 0U);
        write_parameter_base(payload, FIRST_PARAMETER + 2U * (uint32_t)index + 1U, job->sample_rate, 0U);
        write_q78(payload, job->plans[index].mix_gain_db);
    }
    write_parameter_base(payload, FIRST_PARAMETER - 1U, job->sample_rate, 0U);
    write_q78(payload, desc->output_mix_gain_db);
    iamf_write_leb128(payload, layout_count);
    for (size_t index = 0U; index < layout_count; index++) {
        (void)layouts;
        iamf_write_bits(payload, SULFUR_IAMF_LAYOUT_LOUDSPEAKERS, 2U);
        iamf_write_bits(payload, systems[index], 4U);
        iamf_write_bits(payload, 0U, 2U);
        iamf_write_bits(payload, 1U, 8U);
        double integrated = isfinite(measured[index].integrated_lufs) ? measured[index].integrated_lufs : -127.0;
        double peak = isfinite(measured[index].sample_peak_dbfs) ? measured[index].sample_peak_dbfs : -127.0;
        double true_peak = isfinite(measured[index].true_peak_dbtp) ? measured[index].true_peak_dbtp : -127.0;
        write_q78(payload, integrated);
        write_q78(payload, peak);
        write_q78(payload, true_peak);
    }
}

static void write_frame_obu(iamf_writer *writer, uint32_t id, const encoded_frame *frame, uint32_t trim_start,
                            uint32_t trim_end)
{
    iamf_writer payload = {0};
    bool trimmed = trim_start != 0U || trim_end != 0U;
    if (trimmed) {
        iamf_write_leb128(&payload, trim_end);
        iamf_write_leb128(&payload, trim_start);
    }
    bool implicit = id <= IAMF_OBU_AUDIO_FRAME_ID17 - IAMF_OBU_AUDIO_FRAME_ID0;
    if (!implicit) {
        iamf_write_leb128(&payload, id);
    }
    iamf_write_bytes(&payload, frame->bytes, frame->size);
    iamf_write_bits(writer, implicit ? IAMF_OBU_AUDIO_FRAME_ID0 + id : IAMF_OBU_AUDIO_FRAME, 5U);
    iamf_write_bits(writer, 0U, 1U);
    iamf_write_bits(writer, trimmed ? 1U : 0U, 1U);
    iamf_write_bits(writer, 0U, 1U);
    iamf_write_leb128(writer, payload.size);
    iamf_write_bytes(writer, payload.bytes, payload.size);
    writer->failed = writer->failed || payload.failed;
    free(payload.bytes);
}

static void unit_trim(const encode_job *job, size_t unit, uint32_t *start, uint32_t *end)
{
    uint64_t begin = (uint64_t)unit * job->frame_length;
    uint64_t finish = begin + job->frame_length;
    uint64_t keep_from = job->delay;
    uint64_t keep_to = job->delay + job->frames;
    uint64_t low = begin > keep_from ? begin : keep_from;
    uint64_t high = finish < keep_to ? finish : keep_to;
    if (high <= low) {
        *start = job->frame_length;
        *end = 0U;
        return;
    }
    *start = (uint32_t)(low - begin);
    *end = (uint32_t)(finish - high);
}

static sulfur_status write_descriptors(encode_job *job, const sulfur_audio_layout *layouts, const uint32_t *systems,
                                       const sulfur_audio_loudness *measured, size_t layout_count, iamf_writer *out)
{
    iamf_writer payload = {0};
    iamf_write_bytes(&payload, "iamf", 4U);
    uint32_t profile = job->desc->element_count == 1U ? 0U : job->desc->element_count == 2U ? 1U : 2U;
    iamf_write_bits(&payload, profile, 8U);
    iamf_write_bits(&payload, profile, 8U);
    iamf_write_obu(out, IAMF_OBU_SEQUENCE_HEADER, &payload);
    free(payload.bytes);
    iamf_write_obu(out, IAMF_OBU_CODEC_CONFIG, &job->codec_config);
    for (uint32_t index = 0U; index < job->desc->element_count; index++) {
        payload = (iamf_writer){0};
        write_audio_element(job, index, &payload);
        iamf_write_obu(out, IAMF_OBU_AUDIO_ELEMENT, &payload);
        free(payload.bytes);
    }
    payload = (iamf_writer){0};
    write_mix_presentation(job, layouts, systems, measured, layout_count, &payload);
    iamf_write_obu(out, IAMF_OBU_MIX_PRESENTATION, &payload);
    free(payload.bytes);
    return out->failed ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static sulfur_status write_units(encode_job *job, iamf_writer *out, size_t *offsets)
{
    for (size_t unit = 0U; unit < job->units; unit++) {
        if (offsets != NULL) {
            offsets[unit] = out->size;
        } else {
            iamf_write_bits(out, IAMF_OBU_TEMPORAL_DELIMITER << 3U, 8U);
            iamf_write_bits(out, 0U, 8U);
        }
        uint32_t start = 0U;
        uint32_t end = 0U;
        unit_trim(job, unit, &start, &end);
        for (uint32_t index = 0U; index < job->substream_count; index++) {
            write_frame_obu(out, job->substreams[index].id, &job->substreams[index].frames[unit], start, end);
        }
    }
    if (offsets != NULL) {
        offsets[job->units] = out->size;
    }
    return out->failed ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static void put_u32(iamf_writer *writer, uint32_t value)
{
    iamf_write_bits(writer, value, 32U);
}

static size_t box_begin(iamf_writer *writer, const char *type)
{
    size_t start = writer->size;
    put_u32(writer, 0U);
    iamf_write_bytes(writer, type, 4U);
    return start;
}

static void box_end(iamf_writer *writer, size_t start)
{
    if (writer->failed) {
        return;
    }
    uint32_t size = (uint32_t)(writer->size - start);
    for (uint32_t byte = 0U; byte < 4U; byte++) {
        writer->bytes[start + byte] = (unsigned char)(size >> (24U - 8U * byte));
    }
}

static void zeros(iamf_writer *writer, size_t count)
{
    for (size_t index = 0U; index < count; index++) {
        iamf_write_bits(writer, 0U, 8U);
    }
}

static sulfur_status write_mp4(encode_job *job, const iamf_writer *descriptors, iamf_writer *out)
{
    iamf_writer units = {0};
    size_t *offsets = calloc(job->units + 1U, sizeof(size_t));
    sulfur_status status = offsets == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : write_units(job, &units, offsets);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(offsets);
        free(units.bytes);
        return status;
    }
    size_t box = box_begin(out, "ftyp");
    iamf_write_bytes(out, "iamf", 4U);
    put_u32(out, 0U);
    iamf_write_bytes(out, "iamfiso6", 8U);
    box_end(out, box);
    box = box_begin(out, "mdat");
    size_t data_offset = out->size;
    iamf_write_bytes(out, units.bytes, units.size);
    box_end(out, box);
    uint64_t duration = (uint64_t)job->units * job->frame_length;
    size_t moov = box_begin(out, "moov");
    box = box_begin(out, "mvhd");
    zeros(out, 12U);
    put_u32(out, job->sample_rate);
    put_u32(out, (uint32_t)duration);
    put_u32(out, 0x00010000U);
    iamf_write_bits(out, 0x0100U, 16U);
    zeros(out, 10U);
    static const uint32_t matrix[9] = {0x00010000U, 0, 0, 0, 0x00010000U, 0, 0, 0, 0x40000000U};
    for (uint32_t index = 0U; index < 9U; index++) {
        put_u32(out, matrix[index]);
    }
    zeros(out, 24U);
    put_u32(out, 2U);
    box_end(out, box);
    size_t trak = box_begin(out, "trak");
    box = box_begin(out, "tkhd");
    put_u32(out, 7U);
    zeros(out, 8U);
    put_u32(out, 1U);
    zeros(out, 4U);
    put_u32(out, (uint32_t)duration);
    zeros(out, 12U);
    iamf_write_bits(out, 0x0100U, 16U);
    zeros(out, 2U);
    for (uint32_t index = 0U; index < 9U; index++) {
        put_u32(out, matrix[index]);
    }
    zeros(out, 8U);
    box_end(out, box);
    size_t edts = box_begin(out, "edts");
    box = box_begin(out, "elst");
    zeros(out, 4U);
    put_u32(out, 1U);
    put_u32(out, (uint32_t)job->frames);
    put_u32(out, job->delay);
    put_u32(out, 0x00010000U);
    box_end(out, box);
    box_end(out, edts);
    size_t mdia = box_begin(out, "mdia");
    box = box_begin(out, "mdhd");
    zeros(out, 12U);
    put_u32(out, job->sample_rate);
    put_u32(out, (uint32_t)duration);
    iamf_write_bits(out, 0x55C4U, 16U);
    zeros(out, 2U);
    box_end(out, box);
    box = box_begin(out, "hdlr");
    zeros(out, 8U);
    iamf_write_bytes(out, "soun", 4U);
    zeros(out, 12U);
    iamf_write_string(out, "Sulfur IAMF");
    box_end(out, box);
    size_t minf = box_begin(out, "minf");
    box = box_begin(out, "smhd");
    zeros(out, 8U);
    box_end(out, box);
    size_t dinf = box_begin(out, "dinf");
    size_t dref = box_begin(out, "dref");
    zeros(out, 4U);
    put_u32(out, 1U);
    box = box_begin(out, "url ");
    put_u32(out, 1U);
    box_end(out, box);
    box_end(out, dref);
    box_end(out, dinf);
    size_t stbl = box_begin(out, "stbl");
    size_t stsd = box_begin(out, "stsd");
    zeros(out, 4U);
    put_u32(out, 1U);
    size_t entry = box_begin(out, "iamf");
    zeros(out, 6U);
    iamf_write_bits(out, 1U, 16U);
    zeros(out, 8U);
    iamf_write_bits(out, 0U, 16U);
    iamf_write_bits(out, 16U, 16U);
    zeros(out, 8U);
    box = box_begin(out, "iacb");
    iamf_write_bits(out, 1U, 8U);
    iamf_write_leb128(out, descriptors->size);
    iamf_write_bytes(out, descriptors->bytes, descriptors->size);
    box_end(out, box);
    box_end(out, entry);
    box_end(out, stsd);
    box = box_begin(out, "stts");
    zeros(out, 4U);
    put_u32(out, 1U);
    put_u32(out, (uint32_t)job->units);
    put_u32(out, job->frame_length);
    box_end(out, box);
    box = box_begin(out, "stsc");
    zeros(out, 4U);
    put_u32(out, 1U);
    put_u32(out, 1U);
    put_u32(out, (uint32_t)job->units);
    put_u32(out, 1U);
    box_end(out, box);
    box = box_begin(out, "stsz");
    zeros(out, 8U);
    put_u32(out, (uint32_t)job->units);
    for (size_t unit = 0U; unit < job->units; unit++) {
        put_u32(out, (uint32_t)(offsets[unit + 1U] - offsets[unit]));
    }
    box_end(out, box);
    box = box_begin(out, "stco");
    zeros(out, 4U);
    put_u32(out, 1U);
    put_u32(out, (uint32_t)data_offset);
    box_end(out, box);
    box_end(out, stbl);
    box_end(out, minf);
    box_end(out, mdia);
    box_end(out, trak);
    box_end(out, moov);
    free(offsets);
    free(units.bytes);
    return out->failed ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static sulfur_status assemble_stream(encode_job *job, const sulfur_audio_layout *layouts, const uint32_t *systems,
                                     const sulfur_audio_loudness *measured, size_t layout_count, iamf_writer *out)
{
    iamf_writer descriptors = {0};
    sulfur_status status = write_descriptors(job, layouts, systems, measured, layout_count, &descriptors);
    if (status == SULFUR_STATUS_SUCCESS && job->desc->mp4) {
        status = write_mp4(job, &descriptors, out);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        iamf_write_bytes(out, descriptors.bytes, descriptors.size);
        status = write_units(job, out, NULL);
    }
    free(descriptors.bytes);
    return status;
}

static sulfur_status measure(const iamf_writer *stream, const sulfur_audio_layout *layouts, size_t layout_count,
                             sulfur_audio_loudness *measured)
{
    sulfur_iamf_document *document = NULL;
    sulfur_status status = sulfur_iamf_document_parse(stream->bytes, stream->size, &document);
    for (size_t index = 0U; index < layout_count && status == SULFUR_STATUS_SUCCESS; index++) {
        sulfur_audio_resource *rendered = NULL;
        status = sulfur_iamf_render(document, 0U, &layouts[index], false, &rendered);
        sulfur_audio_buffer_view view;
        sulfur_audio_loudness_meter *meter = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_resource_get_view(rendered, &view);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_loudness_meter_create(&layouts[index], view.format.sample_rate, &meter);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_loudness_meter_process(meter, &view);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_loudness_meter_get(meter, &measured[index]);
        }
        sulfur_audio_loudness_meter_destroy(meter);
        sulfur_audio_resource_destroy(rendered);
    }
    sulfur_iamf_document_destroy(document);
    return status;
}

static sulfur_status prepare(encode_job *job, sulfur_audio_buffer **converted)
{
    const sulfur_iamf_encoder_description *desc = job->desc;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t index = 0U; index < desc->element_count && status == SULFUR_STATUS_SUCCESS; index++) {
        const sulfur_audio_buffer_view *samples = desc->elements[index].samples;
        if (samples == NULL || sulfur_audio_buffer_view_validate(samples) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (index == 0U) {
            job->sample_rate = samples->format.sample_rate;
            job->frames = samples->frames;
            job->bit_depth = samples->format.sample_type == SULFUR_AUDIO_SAMPLE_U8 ||
                                     samples->format.sample_type == SULFUR_AUDIO_SAMPLE_S16
                                 ? 16U
                                 : 24U;
        } else if (samples->format.sample_rate != job->sample_rate || samples->frames != job->frames) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_audio_format planar = samples->format;
        planar.sample_type = SULFUR_AUDIO_SAMPLE_F32;
        planar.layout = SULFUR_AUDIO_PLANAR;
        status = sulfur_audio_buffer_create(&planar, samples->frames, &converted[index]);
        sulfur_audio_buffer_view view;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_get_view(converted[index], &view);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_convert(samples, &view);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = plan_element(job, &job->plans[index], &desc->elements[index], &view);
        }
    }
    return status;
}

static sulfur_status configure(encode_job *job)
{
    const sulfur_iamf_encoder_description *desc = job->desc;
    job->frame_length = desc->samples_per_frame;
    switch (desc->codec) {
    case SULFUR_IAMF_CODEC_OPUS:
        if (job->sample_rate != OPUS_RATE) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        job->frame_length = job->frame_length == 0U ? OPUS_FRAME : job->frame_length;
        if (job->frame_length != 120U && job->frame_length != 240U && job->frame_length != 480U &&
            job->frame_length != 960U && job->frame_length != 1920U && job->frame_length != 2880U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        job->delay = 312U;
        break;
    case SULFUR_IAMF_CODEC_AAC: {
        static const uint32_t rates[12] = {96000, 88200, 64000, 48000, 44100, 32000,
                                           24000, 22050, 16000, 12000, 11025, 8000};
        if (rates[aac_sample_rate_index(job->sample_rate)] != job->sample_rate ||
            (job->frame_length != 0U && job->frame_length != AAC_FRAME_LENGTH)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        job->frame_length = AAC_FRAME_LENGTH;
        job->delay = AAC_DELAY;
        break;
    }
    case SULFUR_IAMF_CODEC_FLAC:
    case SULFUR_IAMF_CODEC_LPCM:
        job->frame_length = job->frame_length == 0U ? DEFAULT_FRAME : job->frame_length;
        if (desc->codec == SULFUR_IAMF_CODEC_LPCM && job->sample_rate != 16000U && job->sample_rate != 32000U &&
            job->sample_rate != 44100U && job->sample_rate != 48000U && job->sample_rate != 96000U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (job->frame_length < 16U || job->frame_length > 65535U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        break;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    job->units = (size_t)((job->frames + job->delay + job->frame_length - 1U) / job->frame_length);
    return job->units > 0U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status encode_substreams(encode_job *job)
{
    iamf_writer flac_header = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t index = 0U; index < job->substream_count && status == SULFUR_STATUS_SUCCESS; index++) {
        encoded_substream *substream = &job->substreams[index];
        substream->frames = calloc(job->units, sizeof(*substream->frames));
        substream->count = job->units;
        if (substream->frames == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        switch (job->desc->codec) {
        case SULFUR_IAMF_CODEC_OPUS:
            status = encode_opus(job, substream);
            break;
        case SULFUR_IAMF_CODEC_AAC:
            status = encode_aac(job, substream);
            break;
        case SULFUR_IAMF_CODEC_FLAC:
            status = encode_flac(job, substream, index == 0U ? &flac_header : NULL);
            break;
        case SULFUR_IAMF_CODEC_LPCM:
            status = encode_lpcm(job, substream);
            break;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && job->desc->codec == SULFUR_IAMF_CODEC_FLAC && flac_header.size < 4U) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        write_codec_config(job, &job->codec_config, &flac_header);
        status = job->codec_config.failed || flac_header.failed ? SULFUR_STATUS_ALLOCATION_FAILED : status;
    }
    free(flac_header.bytes);
    return status;
}

static sulfur_status loudness_layouts(const encode_job *job, sulfur_audio_layout *layouts, uint32_t *systems,
                                      size_t *count)
{
    const sulfur_iamf_encoder_description *desc = job->desc;
    *count = desc->loudness_layout_count;
    if (*count == 0U) {
        *count = 1U;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        const sulfur_iamf_audio_element *first = &job->plans[0].element;
        if (first->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
            sulfur_audio_format format = {0};
            const sulfur_iamf_layer *top = &first->layers[first->layer_count - 1U];
            iamf_layout_channels(top->loudspeaker_layout, top->expanded_layout, &format);
            format.sample_rate = job->sample_rate;
            status = sulfur_audio_layout_from_format(&format, &layouts[0]);
        } else {
            status = SULFUR_STATUS_UNSUPPORTED;
        }
        if (status != SULFUR_STATUS_SUCCESS || !sound_system(&layouts[0], &systems[0])) {
            sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &layouts[0]);
            systems[0] = 0U;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (*count > 15U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < *count; index++) {
        layouts[index] = desc->loudness_layouts[index];
        if (!sound_system(&layouts[index], &systems[index])) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_encode(const sulfur_iamf_encoder_description *desc, void **data, size_t *size)
{
    if (data != NULL) {
        *data = NULL;
    }
    if (size != NULL) {
        *size = 0U;
    }
    if (desc == NULL || data == NULL || size == NULL || desc->elements == NULL || desc->element_count == 0U ||
        desc->element_count > SULFUR_IAMF_MAX_SUBSTREAMS || (desc->loudness_layout_count > 0U &&
                                                             desc->loudness_layouts == NULL) ||
        !(desc->options.quality >= 0.0f && desc->options.quality <= 1.0f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    encode_job *job = calloc(1, sizeof(*job));
    sulfur_audio_buffer **converted = calloc(desc->element_count, sizeof(*converted));
    if (job == NULL || converted == NULL) {
        free(job);
        free(converted);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    job->desc = desc;
    job->plans = calloc(desc->element_count, sizeof(*job->plans));
    sulfur_status status = job->plans == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : prepare(job, converted);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = configure(job);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = encode_substreams(job);
    }
    sulfur_audio_layout layouts[15];
    uint32_t systems[15] = {0};
    size_t layout_count = 0U;
    sulfur_audio_loudness measured[15] = {{0}};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = loudness_layouts(job, layouts, systems, &layout_count);
    }
    iamf_writer draft = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        bool mp4 = desc->mp4;
        sulfur_iamf_encoder_description raw = *desc;
        raw.mp4 = false;
        job->desc = &raw;
        status = assemble_stream(job, layouts, systems, measured, layout_count, &draft);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = measure(&draft, layouts, layout_count, measured);
        }
        raw.mp4 = mp4;
        iamf_writer final = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = assemble_stream(job, layouts, systems, measured, layout_count, &final);
        }
        job->desc = desc;
        if (status == SULFUR_STATUS_SUCCESS) {
            *data = final.bytes;
            *size = final.size;
        } else {
            free(final.bytes);
        }
    }
    free(draft.bytes);
    free(job->codec_config.bytes);
    for (uint32_t index = 0U; index < job->substream_count; index++) {
        for (size_t unit = 0U; job->substreams[index].frames != NULL && unit < job->substreams[index].count; unit++) {
            free(job->substreams[index].frames[unit].bytes);
        }
        free(job->substreams[index].frames);
    }
    for (size_t index = 0U; job->plans != NULL && index < desc->element_count; index++) {
        for (uint32_t symbol = 0U; symbol < IAMF_SYMBOL_COUNT; symbol++) {
            free(job->plans[index].owned[symbol]);
        }
    }
    for (size_t index = 0U; index < desc->element_count; index++) {
        sulfur_audio_buffer_destroy(converted[index]);
    }
    free(converted);
    free(job->plans);
    free(job);
    return status;
}

void sulfur_iamf_free(void *data)
{
    free(data);
}
