#include "iamf_internal.h"

#include "aac_internal.h"

#include <FLAC/stream_decoder.h>
#include <opus.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { RECON_SMOOTHING = 7 };

typedef struct substream_samples {
    uint32_t channels;
    float *planes[2];
    size_t frames;
} substream_samples;

typedef struct flac_input {
    unsigned char *bytes;
    size_t size;
    size_t position;
    substream_samples *output;
    size_t capacity;
    uint32_t bits;
    bool failed;
} flac_input;

static void release_samples(substream_samples *samples)
{
    free(samples->planes[0]);
    free(samples->planes[1]);
    *samples = (substream_samples){0};
}

static sulfur_status allocate_samples(substream_samples *samples, uint32_t channels, size_t frames)
{
    samples->channels = channels;
    samples->frames = frames;
    for (uint32_t channel = 0U; channel < channels; channel++) {
        samples->planes[channel] = calloc(frames > 0U ? frames : 1U, sizeof(float));
        if (samples->planes[channel] == NULL) {
            release_samples(samples);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_opus(const sulfur_iamf_document *document, const iamf_codec_entry *codec,
                                 const iamf_substream *substream, substream_samples *samples)
{
    uint32_t frame_length = codec->config.samples_per_frame;
    int error = 0;
    OpusDecoder *decoder = opus_decoder_create((opus_int32)codec->config.sample_rate, (int)samples->channels, &error);
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    float *interleaved = malloc((size_t)frame_length * samples->channels * sizeof(float));
    sulfur_status status = interleaved == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    for (size_t index = 0U; index < substream->count && status == SULFUR_STATUS_SUCCESS; index++) {
        const iamf_frame *frame = &substream->frames[index];
        int count = opus_decode_float(decoder, document->data + frame->offset, (opus_int32)frame->size, interleaved,
                                      (int)frame_length, 0);
        if (count != (int)frame_length) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (uint32_t sample = 0U; sample < frame_length; sample++) {
            for (uint32_t channel = 0U; channel < samples->channels; channel++) {
                samples->planes[channel][index * frame_length + sample] = interleaved[sample * samples->channels + channel];
            }
        }
    }
    free(interleaved);
    opus_decoder_destroy(decoder);
    return status;
}

static sulfur_status decode_aac(const sulfur_iamf_document *document, const iamf_codec_entry *codec,
                                const iamf_substream *substream, substream_samples *samples)
{
    aac_config config;
    sulfur_status status = aac_parse_decoder_config_descriptor(codec->decoder_config, codec->decoder_config_size,
                                                               &config);
    aac_frame_decoder *decoder = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = aac_frame_decoder_create(&config, &decoder);
    }
    if (status != SULFUR_STATUS_SUCCESS || codec->config.samples_per_frame != AAC_FRAME_LENGTH) {
        aac_frame_decoder_destroy(decoder);
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t index = 0U; index < substream->count && status == SULFUR_STATUS_SUCCESS; index++) {
        const iamf_frame *frame = &substream->frames[index];
        float *planes[2] = {samples->planes[0] + index * AAC_FRAME_LENGTH,
                            samples->channels > 1U ? samples->planes[1] + index * AAC_FRAME_LENGTH : NULL};
        uint32_t channels = 0U;
        status = aac_frame_decoder_decode(decoder, document->data + frame->offset, frame->size, planes,
                                          samples->channels, &channels);
        if (status == SULFUR_STATUS_SUCCESS && channels != samples->channels) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    aac_frame_decoder_destroy(decoder);
    return status;
}

static sulfur_status decode_lpcm(const sulfur_iamf_document *document, const iamf_codec_entry *codec,
                                 const iamf_substream *substream, substream_samples *samples)
{
    uint32_t bytes = codec->config.bit_depth / 8U;
    bool little = (codec->decoder_config[0] & 1U) != 0U;
    uint32_t frame_length = codec->config.samples_per_frame;
    double scale = 1.0 / (double)(1ULL << (codec->config.bit_depth - 1U));
    for (size_t index = 0U; index < substream->count; index++) {
        const iamf_frame *frame = &substream->frames[index];
        if (frame->size != (size_t)frame_length * bytes * samples->channels) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const unsigned char *data = document->data + frame->offset;
        for (uint32_t sample = 0U; sample < frame_length; sample++) {
            for (uint32_t channel = 0U; channel < samples->channels; channel++) {
                const unsigned char *at = data + ((size_t)sample * samples->channels + channel) * bytes;
                uint32_t value = 0U;
                for (uint32_t byte = 0U; byte < bytes; byte++) {
                    value |= (uint32_t)at[little ? byte : bytes - 1U - byte] << (8U * byte);
                }
                int64_t signed_value = (int64_t)value;
                if ((value & (1U << (codec->config.bit_depth - 1U))) != 0U) {
                    signed_value -= (int64_t)1 << codec->config.bit_depth;
                }
                samples->planes[channel][index * frame_length + sample] = (float)((double)signed_value * scale);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static FLAC__StreamDecoderReadStatus flac_read(const FLAC__StreamDecoder *stream, FLAC__byte buffer[], size_t *bytes,
                                               void *user)
{
    (void)stream;
    flac_input *input = user;
    size_t remaining = input->size - input->position;
    if (remaining == 0U) {
        *bytes = 0U;
        return FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
    }
    *bytes = *bytes < remaining ? *bytes : remaining;
    memcpy(buffer, input->bytes + input->position, *bytes);
    input->position += *bytes;
    return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
}

static FLAC__StreamDecoderWriteStatus flac_write(const FLAC__StreamDecoder *stream, const FLAC__Frame *frame,
                                                 const FLAC__int32 *const buffer[], void *user)
{
    (void)stream;
    flac_input *input = user;
    substream_samples *output = input->output;
    if (frame->header.channels != output->channels ||
        input->position > input->size || output->frames + frame->header.blocksize > input->capacity) {
        input->failed = true;
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    double scale = 1.0 / (double)(1ULL << (frame->header.bits_per_sample - 1U));
    for (uint32_t channel = 0U; channel < output->channels; channel++) {
        for (uint32_t sample = 0U; sample < frame->header.blocksize; sample++) {
            output->planes[channel][output->frames + sample] = (float)((double)buffer[channel][sample] * scale);
        }
    }
    output->frames += frame->header.blocksize;
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void flac_metadata(const FLAC__StreamDecoder *stream, const FLAC__StreamMetadata *metadata, void *user)
{
    (void)stream;
    (void)metadata;
    (void)user;
}

static void flac_error(const FLAC__StreamDecoder *stream, FLAC__StreamDecoderErrorStatus error, void *user)
{
    (void)stream;
    (void)error;
    ((flac_input *)user)->failed = true;
}

static sulfur_status decode_flac(const sulfur_iamf_document *document, const iamf_codec_entry *codec,
                                 const iamf_substream *substream, substream_samples *samples)
{
    bool marked = codec->decoder_config_size >= 4U && memcmp(codec->decoder_config, "fLaC", 4) == 0;
    size_t total = (marked ? 0U : 4U) + codec->decoder_config_size;
    for (size_t index = 0U; index < substream->count; index++) {
        total += substream->frames[index].size;
    }
    flac_input input = {.output = samples, .capacity = samples->frames};
    input.bytes = malloc(total);
    if (input.bytes == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (!marked) {
        memcpy(input.bytes, "fLaC", 4);
        input.size = 4U;
    }
    memcpy(input.bytes + input.size, codec->decoder_config, codec->decoder_config_size);
    input.size += codec->decoder_config_size;
    for (size_t index = 0U; index < substream->count; index++) {
        memcpy(input.bytes + input.size, document->data + substream->frames[index].offset,
               substream->frames[index].size);
        input.size += substream->frames[index].size;
    }
    samples->frames = 0U;
    FLAC__StreamDecoder *decoder = FLAC__stream_decoder_new();
    sulfur_status status = decoder == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS &&
        FLAC__stream_decoder_init_stream(decoder, flac_read, NULL, NULL, NULL, NULL, flac_write, flac_metadata,
                                         flac_error, &input) != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS && (!FLAC__stream_decoder_process_until_end_of_stream(decoder) ||
                                            input.failed || samples->frames != input.capacity)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    samples->frames = input.capacity;
    if (decoder != NULL) {
        FLAC__stream_decoder_delete(decoder);
    }
    free(input.bytes);
    return status;
}

static sulfur_status decode_substream(const sulfur_iamf_document *document, const iamf_codec_entry *codec,
                                      uint32_t id, uint32_t channels, size_t units, substream_samples *samples)
{
    const iamf_substream *substream = iamf_find_substream(document, id);
    if (substream == NULL || substream->count < units) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    iamf_substream limited = *substream;
    limited.count = units;
    sulfur_status status = allocate_samples(samples, channels, units * codec->config.samples_per_frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    switch (codec->config.codec) {
    case SULFUR_IAMF_CODEC_OPUS:
        status = decode_opus(document, codec, &limited, samples);
        break;
    case SULFUR_IAMF_CODEC_AAC:
        status = decode_aac(document, codec, &limited, samples);
        break;
    case SULFUR_IAMF_CODEC_FLAC:
        status = decode_flac(document, codec, &limited, samples);
        break;
    case SULFUR_IAMF_CODEC_LPCM:
        status = decode_lpcm(document, codec, &limited, samples);
        break;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        release_samples(samples);
    }
    return status;
}

static size_t element_units(const sulfur_iamf_document *document, const sulfur_iamf_audio_element *element)
{
    size_t units = SIZE_MAX;
    for (uint32_t index = 0U; index < element->substream_count; index++) {
        const iamf_substream *substream = iamf_find_substream(document, element->substream_ids[index]);
        units = substream == NULL ? 0U : substream->count < units ? substream->count : units;
    }
    return units == SIZE_MAX ? 0U : units;
}

static const iamf_parameter_segment *segment_at(const sulfur_iamf_document *document, uint32_t id, uint64_t frame,
                                                uint32_t sample_rate)
{
    const iamf_parameter_definition *definition = iamf_find_parameter(document, id);
    if (definition == NULL) {
        return NULL;
    }
    double position = (double)frame * definition->rate / sample_rate;
    for (size_t index = 0U; index < document->segment_count; index++) {
        const iamf_parameter_segment *segment = &document->segments[index];
        if (segment->parameter_id == id && position >= (double)segment->start &&
            position < (double)segment->start + segment->duration) {
            return segment;
        }
    }
    return NULL;
}

typedef struct demix_plan {
    bool present[IAMF_SYMBOL_COUNT];
    bool derived[IAMF_SYMBOL_COUNT];
    uint32_t layer_of[IAMF_SYMBOL_COUNT];
} demix_plan;

static const struct {
    iamf_symbol target;
    iamf_symbol inputs[3];
    uint32_t recon_bit;
} derivations[] = {
    {IAMF_R2, {IAMF_MONO, IAMF_L2, IAMF_L2}, 2U},     {IAMF_L3, {IAMF_L2, IAMF_C, IAMF_C}, 0U},
    {IAMF_R3, {IAMF_R2, IAMF_C, IAMF_C}, 2U},         {IAMF_LS5, {IAMF_L3, IAMF_L5, IAMF_L5}, 3U},
    {IAMF_RS5, {IAMF_R3, IAMF_R5, IAMF_R5}, 4U},      {IAMF_LRS7, {IAMF_LS5, IAMF_LSS7, IAMF_LSS7}, 7U},
    {IAMF_RRS7, {IAMF_RS5, IAMF_RSS7, IAMF_RSS7}, 8U}, {IAMF_LTF2, {IAMF_LTF3, IAMF_L3, IAMF_L5}, 5U},
    {IAMF_RTF2, {IAMF_RTF3, IAMF_R3, IAMF_R5}, 6U},   {IAMF_LTB4, {IAMF_LTF2, IAMF_LTF4, IAMF_LTF4}, 9U},
    {IAMF_RTB4, {IAMF_RTF2, IAMF_RTF4, IAMF_RTF4}, 10U},
};

static float derive(iamf_symbol target, float a, float b, float c, const iamf_demix *mode, float w)
{
    switch (target) {
    case IAMF_R2:
        return 2.0f * a - b;
    case IAMF_L3:
    case IAMF_R3:
        return a - 0.707f * b;
    case IAMF_LS5:
    case IAMF_RS5:
        return (a - b) / mode->delta;
    case IAMF_LRS7:
    case IAMF_RRS7:
        return (a - mode->alpha * b) / mode->beta;
    case IAMF_LTF2:
    case IAMF_RTF2:
        return a - w * (b - c);
    default:
        return (a - b) / mode->gamma;
    }
}

static sulfur_status demix(const sulfur_iamf_document *document, const iamf_element_entry *entry, uint32_t frame_length,
                           size_t units, float **symbols, demix_plan *plan, size_t total)
{
    const sulfur_iamf_audio_element *element = &entry->element;
    for (size_t index = 0U; index < sizeof(derivations) / sizeof(derivations[0]); index++) {
        iamf_symbol target = derivations[index].target;
        const iamf_symbol *inputs = derivations[index].inputs;
        if (plan->present[target] || !plan->present[inputs[0]] || !plan->present[inputs[1]] ||
            !plan->present[inputs[2]]) {
            continue;
        }
        symbols[target] = calloc(total > 0U ? total : 1U, sizeof(float));
        if (symbols[target] == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        plan->present[target] = true;
        plan->derived[target] = true;
        uint32_t layer = plan->layer_of[inputs[0]];
        for (uint32_t input = 1U; input < 3U; input++) {
            layer = plan->layer_of[inputs[input]] > layer ? plan->layer_of[inputs[input]] : layer;
        }
        plan->layer_of[target] = layer;
    }
    uint32_t sample_rate = element->format.sample_rate;
    int32_t w_index = 0;
    float previous_recon[SULFUR_IAMF_MAX_LAYERS][IAMF_RECON_CHANNELS];
    for (uint32_t layer = 0U; layer < SULFUR_IAMF_MAX_LAYERS; layer++) {
        for (uint32_t bit = 0U; bit < IAMF_RECON_CHANNELS; bit++) {
            previous_recon[layer][bit] = 1.0f;
        }
    }
    for (size_t unit = 0U; unit < units; unit++) {
        uint64_t start = (uint64_t)unit * frame_length;
        const iamf_parameter_segment *mode_segment =
            element->demixing ? segment_at(document, entry->demixing_id, start, sample_rate) : NULL;
        uint32_t mode_index = mode_segment != NULL ? mode_segment->dmixp_mode : 0U;
        const iamf_demix *mode = &iamf_demix_modes[mode_index];
        w_index += mode->w_offset;
        w_index = w_index < 0 ? 0 : w_index > 10 ? 10 : w_index;
        float w = iamf_w_table[w_index];
        const iamf_parameter_segment *recon =
            entry->has_recon_gain ? segment_at(document, entry->recon_gain_id, start, sample_rate) : NULL;
        for (size_t index = 0U; index < sizeof(derivations) / sizeof(derivations[0]); index++) {
            iamf_symbol target = derivations[index].target;
            const iamf_symbol *inputs = derivations[index].inputs;
            if (!plan->derived[target]) {
                continue;
            }
            uint32_t layer = plan->layer_of[target];
            uint32_t bit = derivations[index].recon_bit;
            float target_gain = 1.0f;
            if (recon != NULL && layer < element->layer_count && element->layers[layer].recon_gain) {
                float smoothing = 2.0f / (RECON_SMOOTHING + 1.0f);
                target_gain = smoothing * (float)recon->recon[layer][bit] / 255.0f +
                              (1.0f - smoothing) * previous_recon[layer][bit];
            }
            float from = previous_recon[layer][bit];
            for (uint32_t sample = 0U; sample < frame_length; sample++) {
                size_t at = start + sample;
                float value = derive(target, symbols[inputs[0]][at], symbols[inputs[1]][at], symbols[inputs[2]][at],
                                     mode, w);
                float gain = recon != NULL ? from + (target_gain - from) * (float)(sample + 1U) / frame_length : 1.0f;
                symbols[target][at] = value * gain;
            }
            if (recon != NULL) {
                previous_recon[layer][bit] = target_gain;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status assemble_layers(const sulfur_iamf_document *document, const iamf_element_entry *entry,
                                     substream_samples *decoded, size_t units, uint32_t frame_length, float **output)
{
    const sulfur_iamf_audio_element *element = &entry->element;
    size_t total = units * frame_length;
    float *symbols[IAMF_SYMBOL_COUNT] = {NULL};
    demix_plan plan = {0};
    uint32_t substream = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t layer = 0U; layer < element->layer_count && status == SULFUR_STATUS_SUCCESS; layer++) {
        iamf_symbol order[IAMF_SYMBOL_COUNT];
        uint32_t count = 0U;
        status = iamf_layer_symbols(element, layer, order, &count, NULL);
        for (uint32_t index = 0U; index < count && status == SULFUR_STATUS_SUCCESS;) {
            substream_samples *samples = &decoded[substream++];
            for (uint32_t channel = 0U; channel < samples->channels; channel++, index++) {
                if (plan.present[order[index]]) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
                symbols[order[index]] = samples->planes[channel];
                plan.present[order[index]] = true;
                plan.layer_of[order[index]] = layer;
            }
        }
    }
    float *derived[IAMF_SYMBOL_COUNT] = {NULL};
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(derived, symbols, sizeof(symbols));
        status = demix(document, entry, frame_length, units, derived, &plan, total);
    }
    iamf_symbol outputs[SULFUR_AUDIO_MAX_CHANNELS];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = iamf_output_symbols(element, outputs);
    }
    const sulfur_iamf_layer *top = &element->layers[element->layer_count - 1U];
    for (uint32_t channel = 0U; channel < element->format.channel_count && status == SULFUR_STATUS_SUCCESS; channel++) {
        if (derived[outputs[channel]] == NULL) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        static const sulfur_audio_channel gained[6] = {
            SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT,
            SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,      SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
            SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,     SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
        };
        float gain = 1.0f;
        for (uint32_t bit = 0U; bit < 6U; bit++) {
            if ((top->output_gain_flags & (1U << bit)) != 0U && element->format.channels[channel] == gained[bit]) {
                gain = powf(10.0f, top->output_gain_db / 20.0f);
            }
        }
        for (size_t at = 0U; at < total; at++) {
            output[channel][at] = derived[outputs[channel]][at] * gain;
        }
    }
    for (uint32_t symbol = 0U; symbol < IAMF_SYMBOL_COUNT; symbol++) {
        if (symbols[symbol] == NULL) {
            free(derived[symbol]);
        }
    }
    return status;
}

static sulfur_status assemble(const sulfur_iamf_document *document, const iamf_element_entry *entry,
                              substream_samples *decoded, size_t units, uint32_t frame_length, float **output)
{
    const sulfur_iamf_audio_element *element = &entry->element;
    size_t total = units * frame_length;
    uint32_t channels = element->format.channel_count;
    if (element->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED && element->layer_count > 1U) {
        return assemble_layers(document, entry, decoded, units, frame_length, output);
    }
    float *sources[SULFUR_AUDIO_MAX_CHANNELS] = {NULL};
    uint32_t source_count = 0U;
    for (uint32_t substream = 0U; substream < element->substream_count; substream++) {
        for (uint32_t channel = 0U; channel < decoded[substream].channels; channel++) {
            if (source_count == SULFUR_AUDIO_MAX_CHANNELS) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            sources[source_count++] = decoded[substream].planes[channel];
        }
    }
    if (element->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
        uint32_t order[SULFUR_AUDIO_MAX_CHANNELS];
        iamf_substream_order(&element->format, element->layers[0].coupled_substream_count, order);
        if (source_count != channels) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        float gain = powf(10.0f, element->layers[0].output_gain_db / 20.0f);
        for (uint32_t index = 0U; index < channels; index++) {
            for (size_t at = 0U; at < total; at++) {
                output[order[index]][at] = sources[index][at] * (element->layers[0].output_gain_flags != 0U ? gain : 1.0f);
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED && element->ambisonics_mode == SULFUR_IAMF_AMBISONICS_MONO) {
        for (uint32_t channel = 0U; channel < channels; channel++) {
            uint8_t source = entry->channel_mapping[channel];
            if (source == 255U) {
                continue;
            }
            if (source >= source_count) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            memcpy(output[channel], sources[source], total * sizeof(float));
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        if (source_count != element->substream_count + element->coupled_substream_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t channel = 0U; channel < channels; channel++) {
            for (uint32_t source = 0U; source < source_count; source++) {
                float weight = entry->demixing_matrix[(size_t)source * channels + channel];
                for (size_t at = 0U; weight != 0.0f && at < total; at++) {
                    output[channel][at] += weight * sources[source][at];
                }
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (source_count != channels) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t channel = 0U; channel < channels; channel++) {
        memcpy(output[channel], sources[channel], total * sizeof(float));
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t substream_channels(const sulfur_iamf_audio_element *element, uint32_t substream)
{
    if (element->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
        uint32_t first = 0U;
        for (uint32_t layer = 0U; layer < element->layer_count; layer++) {
            if (substream < first + element->layers[layer].substream_count) {
                return substream - first < element->layers[layer].coupled_substream_count ? 2U : 1U;
            }
            first += element->layers[layer].substream_count;
        }
        return 1U;
    }
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        return element->ambisonics_mode == SULFUR_IAMF_AMBISONICS_PROJECTION &&
                       substream < element->coupled_substream_count
                   ? 2U
                   : 1U;
    }
    return element->object_count;
}

sulfur_status sulfur_iamf_decode_audio_element(const sulfur_iamf_document *document, size_t index,
                                               sulfur_audio_resource **resource)
{
    if (resource != NULL) {
        *resource = NULL;
    }
    if (document == NULL || resource == NULL || index >= document->element_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const iamf_element_entry *entry = &document->elements[index];
    const sulfur_iamf_audio_element *element = &entry->element;
    const iamf_codec_entry *codec = iamf_find_codec(document, element->codec_config_id);
    uint32_t frame_length = codec->config.samples_per_frame;
    size_t units = element_units(document, element);
    substream_samples decoded[SULFUR_IAMF_MAX_SUBSTREAMS] = {{0}};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t substream = 0U; substream < element->substream_count && status == SULFUR_STATUS_SUCCESS;
         substream++) {
        status = decode_substream(document, codec, element->substream_ids[substream],
                                  substream_channels(element, substream), units, &decoded[substream]);
    }
    size_t total = units * frame_length;
    sulfur_audio_buffer *buffer = NULL;
    sulfur_audio_buffer_view view = {0};
    float *planes[SULFUR_AUDIO_MAX_CHANNELS] = {NULL};
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t channel = 0U; channel < element->format.channel_count && status == SULFUR_STATUS_SUCCESS;
             channel++) {
            planes[channel] = calloc(total > 0U ? total : 1U, sizeof(float));
            status = planes[channel] == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = assemble(document, entry, decoded, units, frame_length, planes);
    }
    const iamf_substream *timing = iamf_find_substream(document, element->substream_ids[0]);
    size_t kept = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t unit = 0U; unit < units; unit++) {
            const iamf_frame *frame = &timing->frames[unit];
            uint32_t trim = frame->trim_start + frame->trim_end;
            kept += trim < frame_length ? frame_length - trim : 0U;
        }
        status = sulfur_audio_buffer_create(&element->format, kept, &buffer);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(buffer, &view);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t channel = 0U; channel < element->format.channel_count; channel++) {
            float *target = (float *)view.planes[channel];
            size_t written = 0U;
            for (size_t unit = 0U; unit < units; unit++) {
                const iamf_frame *frame = &timing->frames[unit];
                uint32_t start = frame->trim_start < frame_length ? frame->trim_start : frame_length;
                uint32_t end = frame->trim_end < frame_length - start ? frame_length - frame->trim_end : start;
                memcpy(target + written, planes[channel] + unit * frame_length + start, (end - start) * sizeof(float));
                written += end - start;
            }
        }
        status = sulfur_audio_resource_create(&view, resource);
    }
    sulfur_audio_buffer_destroy(buffer);
    for (uint32_t channel = 0U; channel < SULFUR_AUDIO_MAX_CHANNELS; channel++) {
        free(planes[channel]);
    }
    for (uint32_t substream = 0U; substream < SULFUR_IAMF_MAX_SUBSTREAMS; substream++) {
        release_samples(&decoded[substream]);
    }
    return status;
}
