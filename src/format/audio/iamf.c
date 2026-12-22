#include "iamf_internal.h"

#include "aac_internal.h"
#include "mp4_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    CODEC_OPUS = 0x4F707573,
    CODEC_AAC = 0x6D703461,
    CODEC_FLAC = 0x664C6143,
    CODEC_LPCM = 0x6970636D,
    IA_CODE = 0x69616D66,
    OPUS_RATE = 48000,
    MAX_PROFILE = 5,
};

uint32_t iamf_read_bits(iamf_reader *reader, uint32_t count)
{
    if (reader->position + count > reader->size * 8U) {
        reader->overrun = true;
        reader->position = reader->size * 8U;
        return 0U;
    }
    uint32_t value = 0U;
    for (uint32_t index = 0U; index < count; index++) {
        size_t bit = reader->position++;
        value = value << 1U | ((reader->data[bit >> 3U] >> (7U - (bit & 7U))) & 1U);
    }
    return value;
}

uint64_t iamf_read_leb128(iamf_reader *reader)
{
    uint64_t value = 0U;
    for (uint32_t index = 0U; index < 8U; index++) {
        uint32_t byte = iamf_read_bits(reader, 8U);
        value |= (uint64_t)(byte & 0x7FU) << (7U * index);
        if ((byte & 0x80U) == 0U) {
            return value;
        }
    }
    reader->overrun = true;
    return 0U;
}

int32_t iamf_read_signed(iamf_reader *reader, uint32_t count)
{
    uint32_t value = iamf_read_bits(reader, count);
    return (value & (1U << (count - 1U))) != 0U ? (int32_t)value - (int32_t)(1U << count) : (int32_t)value;
}

void iamf_read_string(iamf_reader *reader, char *text, size_t capacity)
{
    size_t length = 0U;
    for (size_t index = 0U; index < IAMF_STRING_MAX; index++) {
        char character = (char)iamf_read_bits(reader, 8U);
        if (character == '\0' || reader->overrun) {
            break;
        }
        if (text != NULL && length + 1U < capacity) {
            text[length++] = character;
        }
    }
    if (text != NULL && capacity > 0U) {
        text[length] = '\0';
    }
}

size_t iamf_reader_byte(const iamf_reader *reader)
{
    return (reader->position + 7U) / 8U;
}

static void writer_reserve(iamf_writer *writer, size_t extra)
{
    if (writer->failed || writer->size + extra <= writer->capacity) {
        return;
    }
    size_t capacity = writer->capacity == 0U ? 256U : writer->capacity;
    while (capacity < writer->size + extra) {
        capacity *= 2U;
    }
    unsigned char *grown = realloc(writer->bytes, capacity);
    if (grown == NULL) {
        writer->failed = true;
        return;
    }
    writer->bytes = grown;
    writer->capacity = capacity;
}

void iamf_write_bits(iamf_writer *writer, uint32_t value, uint32_t count)
{
    for (uint32_t index = count; index-- > 0U;) {
        writer->pending = writer->pending << 1U | ((value >> index) & 1U);
        if (++writer->bits == 8U) {
            writer_reserve(writer, 1U);
            if (!writer->failed) {
                writer->bytes[writer->size++] = (unsigned char)writer->pending;
            }
            writer->bits = 0U;
            writer->pending = 0U;
        }
    }
}

void iamf_write_leb128(iamf_writer *writer, uint64_t value)
{
    do {
        uint32_t byte = (uint32_t)(value & 0x7FU);
        value >>= 7U;
        iamf_write_bits(writer, byte | (value != 0U ? 0x80U : 0U), 8U);
    } while (value != 0U);
}

void iamf_write_bytes(iamf_writer *writer, const void *bytes, size_t size)
{
    const unsigned char *source = bytes;
    for (size_t index = 0U; index < size; index++) {
        iamf_write_bits(writer, source[index], 8U);
    }
}

void iamf_write_string(iamf_writer *writer, const char *text)
{
    size_t length = text != NULL ? strlen(text) : 0U;
    if (length >= IAMF_STRING_MAX) {
        length = IAMF_STRING_MAX - 1U;
    }
    iamf_write_bytes(writer, text, length);
    iamf_write_bits(writer, 0U, 8U);
}

void iamf_write_obu(iamf_writer *writer, uint32_t type, const iamf_writer *payload)
{
    iamf_write_bits(writer, type, 5U);
    iamf_write_bits(writer, 0U, 3U);
    iamf_write_leb128(writer, payload->size);
    iamf_write_bytes(writer, payload->bytes, payload->size);
    writer->failed = writer->failed || payload->failed;
}

enum {
    C = SULFUR_AUDIO_CHANNEL_FRONT_CENTER,
    L = SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
    R = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
    LFE = SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
    LFE2 = SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2,
    SL = SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
    SR = SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,
    BL = SULFUR_AUDIO_CHANNEL_BACK_LEFT,
    BR = SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
    BC = SULFUR_AUDIO_CHANNEL_BACK_CENTER,
    WL = SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE,
    WR = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE,
    TFL = SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT,
    TFR = SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT,
    TFC = SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER,
    TBL = SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT,
    TBR = SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT,
    TBC = SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER,
    TSL = SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT,
    TSR = SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT,
    TC = SULFUR_AUDIO_CHANNEL_TOP_CENTER,
    BFL = SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_LEFT,
    BFR = SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_RIGHT,
    BFC = SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER,
    BBL = SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT,
    BBR = SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT,
};

typedef struct channel_list {
    uint32_t count;
    sulfur_audio_channel channels[24];
} channel_list;

static const channel_list loudspeaker_layouts[10] = {
    {1, {C}},
    {2, {L, R}},
    {6, {L, C, R, SL, SR, LFE}},
    {8, {L, C, R, SL, SR, TFL, TFR, LFE}},
    {10, {L, C, R, SL, SR, TFL, TFR, TBL, TBR, LFE}},
    {8, {L, C, R, SL, SR, BL, BR, LFE}},
    {10, {L, C, R, SL, SR, BL, BR, TFL, TFR, LFE}},
    {12, {L, C, R, SL, SR, BL, BR, TFL, TFR, TBL, TBR, LFE}},
    {6, {L, C, R, TFL, TFR, LFE}},
    {2, {L, R}},
};

static const channel_list expanded_layouts[20] = {
    {1, {LFE}},
    {2, {SL, SR}},
    {2, {SL, SR}},
    {2, {BL, BR}},
    {2, {TFL, TFR}},
    {2, {TBL, TBR}},
    {4, {TFL, TFR, TBL, TBR}},
    {3, {L, C, R}},
    {16, {L, C, R, WL, WR, SL, SR, BL, BR, TFL, TFR, TSL, TSR, TBL, TBR, LFE}},
    {2, {WL, WR}},
    {2, {SL, SR}},
    {2, {TSL, TSR}},
    {6, {TFL, TFR, TSL, TSR, TBL, TBR}},
    {24, {L, C, R, WL, WR, SL, SR, BL, BC, BR, TFL, TFC, TFR, TSL, TC, TSR, TBL, TBC, TBR, BFL, BFC, BFR, LFE, LFE2}},
    {2, {LFE, LFE2}},
    {3, {BFL, BFC, BFR}},
    {17, {L, C, R, SL, SR, BL, BR, TFL, TFR, TC, TBL, TBR, BFL, BFR, BBL, BBR, LFE}},
    {4, {BFL, BFR, BBL, BBR}},
    {1, {TC}},
    {5, {TFL, TFR, TC, TBL, TBR}},
};

bool iamf_layout_channels(uint32_t layout, uint32_t expanded, sulfur_audio_format *format)
{
    const channel_list *list = NULL;
    if (layout < 10U) {
        list = &loudspeaker_layouts[layout];
    } else if (layout == IAMF_LAYOUT_EXPANDED && expanded < 20U) {
        list = &expanded_layouts[expanded];
    } else {
        return false;
    }
    format->channel_count = list->count;
    memcpy(format->channels, list->channels, list->count * sizeof(list->channels[0]));
    return true;
}

static sulfur_audio_channel partner(sulfur_audio_channel channel)
{
    static const sulfur_audio_channel pairs[][2] = {
        {L, R}, {SL, SR}, {BL, BR}, {WL, WR}, {TFL, TFR}, {TBL, TBR}, {TSL, TSR}, {BFL, BFR}, {BBL, BBR},
    };
    for (size_t index = 0U; index < sizeof(pairs) / sizeof(pairs[0]); index++) {
        if (pairs[index][0] == channel) {
            return pairs[index][1];
        }
    }
    return SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
}

uint32_t iamf_substream_order(const sulfur_audio_format *format, uint32_t coupled, uint32_t *order)
{
    bool used[SULFUR_AUDIO_MAX_CHANNELS] = {false};
    uint32_t count = 0U;
    uint32_t pairs = 0U;
    for (uint32_t channel = 0U; channel < format->channel_count && pairs < coupled; channel++) {
        sulfur_audio_channel right = partner(format->channels[channel]);
        for (uint32_t other = 0U; right != SULFUR_AUDIO_CHANNEL_UNPOSITIONED && other < format->channel_count;
             other++) {
            if (format->channels[other] == right && !used[other]) {
                order[count++] = channel;
                order[count++] = other;
                used[channel] = true;
                used[other] = true;
                pairs++;
                break;
            }
        }
    }
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        if (!used[channel]) {
            order[count++] = channel;
        }
    }
    return pairs;
}

static sulfur_status grow(void **items, size_t *capacity, size_t count, size_t item_size)
{
    if (count < *capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t next = *capacity == 0U ? 8U : *capacity * 2U;
    void *grown = realloc(*items, next * item_size);
    if (grown == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *items = grown;
    *capacity = next;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct parse_state {
    sulfur_iamf_document *document;
    size_t codec_capacity;
    size_t element_capacity;
    size_t mix_capacity;
    size_t parameter_capacity;
    size_t substream_capacity;
    bool data_started, unsupported_mix;
} parse_state;

const iamf_codec_entry *iamf_find_codec(const sulfur_iamf_document *document, uint32_t id)
{
    for (size_t index = 0U; index < document->codec_count; index++) {
        if (document->codecs[index].config.id == id) {
            return &document->codecs[index];
        }
    }
    return NULL;
}

const iamf_parameter_definition *iamf_find_parameter(const sulfur_iamf_document *document, uint32_t id)
{
    for (size_t index = 0U; index < document->parameter_count; index++) {
        if (document->parameters[index].id == id) {
            return &document->parameters[index];
        }
    }
    return NULL;
}

const iamf_substream *iamf_find_substream(const sulfur_iamf_document *document, uint32_t id)
{
    for (size_t index = 0U; index < document->substream_count; index++) {
        if (document->substreams[index].id == id) {
            return &document->substreams[index];
        }
    }
    return NULL;
}

static uint32_t read_u32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] << 24U | (uint32_t)bytes[1] << 16U | (uint32_t)bytes[2] << 8U | bytes[3];
}

static sulfur_status codec_rate(iamf_codec_entry *entry)
{
    const unsigned char *config = entry->decoder_config;
    size_t size = entry->decoder_config_size;
    sulfur_iamf_codec_configuration *info = &entry->config;
    switch (info->codec) {
    case SULFUR_IAMF_CODEC_OPUS:
        info->sample_rate = OPUS_RATE;
        info->bit_depth = 0U;
        return size >= 11U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_IAMF_CODEC_AAC: {
        aac_config aac;
        sulfur_status status = aac_parse_decoder_config_descriptor(config, size, &aac);
        info->sample_rate = aac.sample_rate;
        return status;
    }
    case SULFUR_IAMF_CODEC_FLAC: {
        size_t offset = size >= 4U && memcmp(config, "fLaC", 4) == 0 ? 4U : 0U;
        if (size < offset + 4U + 18U || (config[offset] & 0x7FU) != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const unsigned char *stream_info = config + offset + 4U;
        info->sample_rate = (uint32_t)stream_info[10] << 12U | (uint32_t)stream_info[11] << 4U |
                            (uint32_t)stream_info[12] >> 4U;
        info->bit_depth = (((uint32_t)stream_info[12] & 1U) << 4U | (uint32_t)stream_info[13] >> 4U) + 1U;
        return info->sample_rate != 0U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    case SULFUR_IAMF_CODEC_LPCM:
        if (size < 6U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        info->bit_depth = config[1];
        info->sample_rate = read_u32(config + 2U);
        return (info->bit_depth == 16U || info->bit_depth == 24U || info->bit_depth == 32U) && info->sample_rate != 0U
                   ? SULFUR_STATUS_SUCCESS
                   : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_status parse_codec_config(parse_state *state, iamf_reader *reader)
{
    sulfur_iamf_document *document = state->document;
    sulfur_status status = grow((void **)&document->codecs, &state->codec_capacity, document->codec_count,
                                sizeof(*document->codecs));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    iamf_codec_entry entry = {0};
    entry.config.id = (uint32_t)iamf_read_leb128(reader);
    uint32_t codec = iamf_read_bits(reader, 32U);
    entry.config.samples_per_frame = (uint32_t)iamf_read_leb128(reader);
    entry.config.roll_distance = iamf_read_signed(reader, 16U);
    if (reader->overrun || entry.config.samples_per_frame == 0U || iamf_find_codec(document, entry.config.id) != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    entry.config.codec = codec == CODEC_OPUS   ? SULFUR_IAMF_CODEC_OPUS
                         : codec == CODEC_AAC  ? SULFUR_IAMF_CODEC_AAC
                         : codec == CODEC_FLAC ? SULFUR_IAMF_CODEC_FLAC
                         : codec == CODEC_LPCM ? SULFUR_IAMF_CODEC_LPCM
                                               : 0;
    if (entry.config.codec == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t at = iamf_reader_byte(reader);
    entry.decoder_config = reader->data + at;
    entry.decoder_config_size = reader->size - at;
    status = codec_rate(&entry);
    if (status == SULFUR_STATUS_SUCCESS) {
        document->codecs[document->codec_count++] = entry;
    }
    return status;
}

static void skip_bytes(iamf_reader *reader, uint64_t count);

static unsigned position_object_count(uint32_t type)
{
    if (type >= IAMF_PARAMETER_POLAR && type <= IAMF_PARAMETER_DUAL_CART16) {
        return type >= IAMF_PARAMETER_DUAL_POLAR ? 2U : 1U;
    }
    return 0U;
}

bool iamf_polar_parameter(uint32_t type)
{
    return type == IAMF_PARAMETER_POLAR || type == IAMF_PARAMETER_DUAL_POLAR;
}

static float read_position_value(iamf_reader *reader, uint32_t type, unsigned axis)
{
    if (iamf_polar_parameter(type)) {
        if (axis == 2U) {
            return (float)iamf_read_bits(reader, 7U) / 127.0f;
        }
        const float limit = axis == 0U ? 180.0f : 90.0f;
        const float value = (float)iamf_read_signed(reader, axis == 0U ? 9U : 8U);
        return fmaxf(-limit, fminf(limit, value));
    }
    const bool wide = type == IAMF_PARAMETER_CART16 || type == IAMF_PARAMETER_DUAL_CART16;
    return fmaxf(-1.0f, (float)iamf_read_signed(reader, wide ? 16U : 8U) / (wide ? 32767.0f : 127.0f));
}

static sulfur_status add_parameter(parse_state *state, const iamf_parameter_definition *definition)
{
    sulfur_iamf_document *document = state->document;
    const iamf_parameter_definition *existing = iamf_find_parameter(document, definition->id);
    if (existing != NULL) {
        const bool same_position = position_object_count(definition->type) == 0U ||
            (existing->element_index == definition->element_index && existing->rate == definition->rate &&
             existing->mode == definition->mode && existing->duration == definition->duration &&
             existing->constant_duration == definition->constant_duration &&
             existing->subblock_count == definition->subblock_count &&
             memcmp(existing->default_position, definition->default_position, sizeof(definition->default_position)) == 0 &&
             (definition->subblock_durations == NULL || (existing->subblock_durations != NULL &&
              memcmp(existing->subblock_durations, definition->subblock_durations,
                     definition->subblock_count * sizeof(uint32_t)) == 0)));
        free(definition->subblock_durations);
        return existing->type == definition->type && same_position ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = grow((void **)&document->parameters, &state->parameter_capacity,
                                document->parameter_count, sizeof(*document->parameters));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(definition->subblock_durations);
        return status;
    }
    document->parameters[document->parameter_count++] = *definition;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_parameter_definition(iamf_reader *reader, uint32_t type, iamf_parameter_definition *definition)
{
    *definition = (iamf_parameter_definition){.type = type};
    definition->id = (uint32_t)iamf_read_leb128(reader);
    definition->rate = (uint32_t)iamf_read_leb128(reader);
    definition->mode = iamf_read_bits(reader, 1U);
    iamf_read_bits(reader, 7U);
    if (definition->mode == 0U) {
        definition->duration = (uint32_t)iamf_read_leb128(reader);
        definition->constant_duration = (uint32_t)iamf_read_leb128(reader);
        if (definition->constant_duration == 0U) {
            uint64_t count = iamf_read_leb128(reader);
            if (count == 0U || count > 4096U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            definition->subblock_count = (uint32_t)count;
            definition->subblock_durations = calloc(count, sizeof(uint32_t));
            if (definition->subblock_durations == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (uint32_t index = 0U; index < definition->subblock_count; index++) {
                definition->subblock_durations[index] = (uint32_t)iamf_read_leb128(reader);
            }
        } else {
            definition->subblock_count = definition->duration / definition->constant_duration +
                                         (definition->duration % definition->constant_duration != 0U);
        }
    }
    if (reader->overrun || definition->rate == 0U) {
        free(definition->subblock_durations);
        definition->subblock_durations = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status parse_scalable(iamf_reader *reader, sulfur_iamf_audio_element *element)
{
    element->layer_count = iamf_read_bits(reader, 3U);
    iamf_read_bits(reader, 5U);
    if (element->layer_count == 0U || element->layer_count > SULFUR_IAMF_MAX_LAYERS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t substreams = 0U;
    for (uint32_t index = 0U; index < element->layer_count; index++) {
        sulfur_iamf_layer *layer = &element->layers[index];
        layer->loudspeaker_layout = iamf_read_bits(reader, 4U);
        bool output_gain = iamf_read_bits(reader, 1U) != 0U;
        layer->recon_gain = iamf_read_bits(reader, 1U) != 0U;
        iamf_read_bits(reader, 2U);
        layer->substream_count = iamf_read_bits(reader, 8U);
        layer->coupled_substream_count = iamf_read_bits(reader, 8U);
        if (output_gain) {
            layer->output_gain_flags = iamf_read_bits(reader, 6U);
            iamf_read_bits(reader, 2U);
            layer->output_gain_db = (float)iamf_read_signed(reader, 16U) / 256.0f;
        }
        if (index == 0U && layer->loudspeaker_layout == IAMF_LAYOUT_EXPANDED) {
            layer->expanded_layout = iamf_read_bits(reader, 8U);
        }
        substreams += layer->substream_count;
        sulfur_audio_format format;
        if (!iamf_layout_channels(layer->loudspeaker_layout, layer->expanded_layout, &format) ||
            (layer->loudspeaker_layout == IAMF_LAYOUT_EXPANDED && element->layer_count != 1U)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (layer->coupled_substream_count > layer->substream_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return substreams == element->substream_count && !reader->overrun ? SULFUR_STATUS_SUCCESS
                                                                        : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status parse_ambisonics(iamf_reader *reader, iamf_element_entry *entry)
{
    sulfur_iamf_audio_element *element = &entry->element;
    element->ambisonics_mode = (sulfur_iamf_ambisonics_mode)iamf_read_leb128(reader);
    uint32_t channels = iamf_read_bits(reader, 8U);
    uint32_t substreams = iamf_read_bits(reader, 8U);
    element->ambisonics_channels = channels;
    uint32_t order = (uint32_t)lround(sqrt((double)channels)) - 1U;
    if (channels == 0U || (order + 1U) * (order + 1U) != channels || substreams != element->substream_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (channels > SULFUR_AUDIO_MAX_CHANNELS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (element->ambisonics_mode == SULFUR_IAMF_AMBISONICS_MONO) {
        for (uint32_t channel = 0U; channel < channels; channel++) {
            entry->channel_mapping[channel] = (uint8_t)iamf_read_bits(reader, 8U);
            if (entry->channel_mapping[channel] != 255U && entry->channel_mapping[channel] >= substreams) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    }
    if (element->ambisonics_mode != SULFUR_IAMF_AMBISONICS_PROJECTION) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->coupled_substream_count = iamf_read_bits(reader, 8U);
    if (element->coupled_substream_count > substreams) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t columns = substreams + element->coupled_substream_count;
    entry->demixing_matrix = calloc(columns * channels, sizeof(float));
    if (entry->demixing_matrix == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t index = 0U; index < columns * channels; index++) {
        entry->demixing_matrix[index] = (float)iamf_read_signed(reader, 16U) / 32768.0f;
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status parse_audio_element(parse_state *state, iamf_reader *reader)
{
    sulfur_iamf_document *document = state->document;
    sulfur_status status = grow((void **)&document->elements, &state->element_capacity, document->element_count,
                                sizeof(*document->elements));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    iamf_element_entry *entry = &document->elements[document->element_count];
    *entry = (iamf_element_entry){0};
    sulfur_iamf_audio_element *element = &entry->element;
    element->id = (uint32_t)iamf_read_leb128(reader);
    element->type = (sulfur_iamf_element_type)iamf_read_bits(reader, 3U);
    iamf_read_bits(reader, 5U);
    element->codec_config_id = (uint32_t)iamf_read_leb128(reader);
    uint64_t substreams = iamf_read_leb128(reader);
    if (substreams == 0U || substreams > SULFUR_IAMF_MAX_SUBSTREAMS) {
        return reader->overrun || substreams == 0U ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_UNSUPPORTED;
    }
    element->substream_count = (uint32_t)substreams;
    for (uint32_t index = 0U; index < element->substream_count; index++) {
        element->substream_ids[index] = (uint32_t)iamf_read_leb128(reader);
    }
    uint64_t parameters = iamf_read_leb128(reader);
    for (uint64_t index = 0U; index < parameters && !reader->overrun; index++) {
        uint32_t type = (uint32_t)iamf_read_leb128(reader);
        if (type == IAMF_PARAMETER_DEMIXING || type == IAMF_PARAMETER_RECON_GAIN) {
            iamf_parameter_definition definition;
            status = read_parameter_definition(reader, type, &definition);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (type == IAMF_PARAMETER_DEMIXING) {
                element->demixing = true;
                element->default_w = iamf_read_bits(reader, 4U);
                iamf_read_bits(reader, 4U);
                entry->demixing_id = definition.id;
            } else {
                entry->recon_gain_id = definition.id;
                entry->has_recon_gain = true;
            }
            definition.element_index = (uint32_t)document->element_count;
            status = add_parameter(state, &definition);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } else if (type > 9U) {
            uint64_t skip = iamf_read_leb128(reader);
            if (skip > reader->size) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            reader->position += (size_t)skip * 8U;
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (reader->overrun || iamf_find_codec(document, element->codec_config_id) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
        status = parse_scalable(reader, element);
    } else if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        status = parse_ambisonics(reader, entry);
    } else if (element->type == SULFUR_IAMF_ELEMENT_OBJECT_BASED) {
        const uint64_t config_size = iamf_read_leb128(reader);
        if (config_size == 0U || element->substream_count != 1U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        element->object_count = iamf_read_bits(reader, 8U);
        skip_bytes(reader, config_size - 1U);
        status = !reader->overrun && (element->object_count == 1U || element->object_count == 2U) ?
            SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    } else {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = iamf_element_format(entry, iamf_find_codec(document, element->codec_config_id)->config.sample_rate,
                                     &element->format);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(entry->demixing_matrix);
        return status;
    }
    document->element_count++;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status iamf_element_format(const iamf_element_entry *entry, uint32_t sample_rate, sulfur_audio_format *format)
{
    const sulfur_iamf_audio_element *element = &entry->element;
    *format = (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = sample_rate,
    };
    if (element->type == SULFUR_IAMF_ELEMENT_CHANNEL_BASED) {
        const sulfur_iamf_layer *top = &element->layers[element->layer_count - 1U];
        return iamf_layout_channels(top->loudspeaker_layout, top->expanded_layout, format)
                   ? SULFUR_STATUS_SUCCESS
                   : SULFUR_STATUS_UNSUPPORTED;
    }
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        format->channel_count = element->ambisonics_channels;
        return SULFUR_STATUS_SUCCESS;
    }
    format->channel_count = element->object_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_mix_gain_definition(parse_state *state, iamf_reader *reader, uint32_t *id, float *gain_db)
{
    iamf_parameter_definition definition;
    sulfur_status status = read_parameter_definition(reader, IAMF_PARAMETER_MIX_GAIN, &definition);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *gain_db = (float)iamf_read_signed(reader, 16U) / 256.0f;
    *id = definition.id;
    definition.element_index = UINT32_MAX;
    return add_parameter(state, &definition);
}

static void skip_bytes(iamf_reader *reader, uint64_t count)
{
    if (count > reader->size - iamf_reader_byte(reader)) {
        reader->overrun = true;
        return;
    }
    reader->position += (size_t)count * 8U;
}

static sulfur_status read_rendering_config(parse_state *state, iamf_reader *reader,
    sulfur_iamf_mix_element *element, iamf_rendering_config *config, uint32_t element_index)
{
    element->headphones_rendering_mode = iamf_read_bits(reader, 2U);
    const bool gain_offset = iamf_read_bits(reader, 1U) != 0U;
    iamf_read_bits(reader, 5U);
    const uint64_t length = iamf_read_leb128(reader);
    const size_t start = iamf_reader_byte(reader);
    if (reader->overrun || length > reader->size - start) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t objects = state->document->elements[element_index].element.object_count;
    if (objects == 0U && !gain_offset) {
        skip_bytes(reader, length);
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 0U) {
        return gain_offset || objects != 0U ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    }
    iamf_reader extension = {.data = reader->data + start, .size = (size_t)length};
    skip_bytes(reader, length);
    const uint64_t count = iamf_read_leb128(&extension);
    if (count > 1U || (objects != 0U) != (count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count != 0U) {
        const uint64_t type = iamf_read_leb128(&extension);
        if (type > IAMF_PARAMETER_DUAL_CART16 || position_object_count((uint32_t)type) != objects) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        iamf_parameter_definition definition;
        sulfur_status status = read_parameter_definition(&extension, (uint32_t)type, &definition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (unsigned object = 0; object < objects; ++object) {
            for (unsigned axis = 0; axis < 3U; ++axis) {
                definition.default_position[object][axis] = read_position_value(&extension, (uint32_t)type, axis);
            }
        }
        if (extension.overrun) {
            free(definition.subblock_durations);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        definition.element_index = element_index;
        config->position_id = definition.id;
        config->has_position = true;
        status = add_parameter(state, &definition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (gain_offset) {
        const uint32_t type = iamf_read_bits(&extension, 8U);
        if (type <= 1U) {
            config->gain_offset_db = (float)iamf_read_signed(&extension, 16U) / 256.0f;
            if (type == 1U) {
                iamf_read_bits(&extension, 32U);
            }
        } else {
            const uint64_t size = iamf_read_leb128(&extension);
            skip_bytes(&extension, size);
        }
    }
    return extension.overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_loudness(iamf_reader *reader, sulfur_iamf_loudness *loudness)
{
    loudness->layout_type = (sulfur_iamf_layout_type)iamf_read_bits(reader, 2U);
    if (loudness->layout_type == SULFUR_IAMF_LAYOUT_LOUDSPEAKERS) {
        loudness->sound_system = iamf_read_bits(reader, 4U);
        iamf_read_bits(reader, 2U);
    } else {
        iamf_read_bits(reader, 6U);
    }
    uint32_t info_type = iamf_read_bits(reader, 8U);
    loudness->integrated_lufs = (float)iamf_read_signed(reader, 16U) / 256.0f;
    loudness->digital_peak_dbfs = (float)iamf_read_signed(reader, 16U) / 256.0f;
    if ((info_type & 1U) != 0U) {
        loudness->has_true_peak = true;
        loudness->true_peak_dbtp = (float)iamf_read_signed(reader, 16U) / 256.0f;
    }
    if ((info_type & 2U) != 0U) {
        uint32_t anchors = iamf_read_bits(reader, 8U);
        skip_bytes(reader, (uint64_t)anchors * 3U);
    }
    if ((info_type & 0xFCU) != 0U) {
        skip_bytes(reader, iamf_read_leb128(reader));
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status parse_mix_presentation(parse_state *state, iamf_reader *reader, bool optional_fields)
{
    (void)optional_fields;
    sulfur_iamf_document *document = state->document;
    sulfur_status status = grow((void **)&document->mixes, &state->mix_capacity, document->mix_count,
                                sizeof(*document->mixes));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    iamf_mix_entry *entry = &document->mixes[document->mix_count];
    *entry = (iamf_mix_entry){0};
    entry->presentation.id = (uint32_t)iamf_read_leb128(reader);
    uint64_t labels = iamf_read_leb128(reader);
    if (labels > 64U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint64_t index = 0U; index < labels; index++) {
        iamf_read_string(reader, NULL, 0U);
    }
    for (uint64_t index = 0U; index < labels; index++) {
        iamf_read_string(reader, index == 0U ? entry->annotation : NULL, sizeof(entry->annotation));
    }
    entry->presentation.annotation = entry->annotation;
    uint64_t sub_mixes = iamf_read_leb128(reader);
    if (sub_mixes == 0U || sub_mixes > 16U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    entry->sub_mixes = calloc((size_t)sub_mixes, sizeof(*entry->sub_mixes));
    entry->rendering = calloc((size_t)sub_mixes, sizeof(*entry->rendering));
    if (entry->sub_mixes == NULL || entry->rendering == NULL) {
        free(entry->sub_mixes);
        free(entry->rendering);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    entry->presentation.sub_mixes = entry->sub_mixes;
    entry->presentation.sub_mix_count = (size_t)sub_mixes;
    document->mix_count++;
    for (size_t mix = 0U; mix < entry->presentation.sub_mix_count; mix++) {
        sulfur_iamf_sub_mix *sub_mix = &entry->sub_mixes[mix];
        uint64_t elements = iamf_read_leb128(reader);
        if (elements == 0U || elements > SULFUR_IAMF_MAX_SUBSTREAMS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_iamf_mix_element *items = calloc((size_t)elements, sizeof(*items));
        sub_mix->elements = items;
        entry->rendering[mix] = calloc((size_t)elements, sizeof(*entry->rendering[mix]));
        if (items == NULL || entry->rendering[mix] == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sub_mix->element_count = (size_t)elements;
        for (size_t index = 0U; index < sub_mix->element_count; index++) {
            items[index].audio_element_id = (uint32_t)iamf_read_leb128(reader);
            for (uint64_t label = 0U; label < labels; label++) {
                iamf_read_string(reader, NULL, 0U);
            }
            uint32_t element = 0U;
            while (element < document->element_count &&
                   document->elements[element].element.id != items[index].audio_element_id) {
                ++element;
            }
            if (element == document->element_count) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            status = read_rendering_config(state, reader, &items[index], &entry->rendering[mix][index], element);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = read_mix_gain_definition(state, reader, &items[index].mix_gain_parameter_id,
                                                  &items[index].mix_gain_db);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        status = read_mix_gain_definition(state, reader, &sub_mix->output_mix_gain_parameter_id,
                                          &sub_mix->output_mix_gain_db);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint64_t layouts = iamf_read_leb128(reader);
        if (layouts == 0U || layouts > 32U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_iamf_loudness *loudness = calloc((size_t)layouts, sizeof(*loudness));
        if (loudness == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sub_mix->loudness = loudness;
        sub_mix->loudness_count = (size_t)layouts;
        for (size_t index = 0U; index < sub_mix->loudness_count; index++) {
            status = read_loudness(reader, &loudness[index]);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_segment(sulfur_iamf_document *document, const iamf_parameter_segment *segment)
{
    sulfur_status status = grow((void **)&document->segments, &document->segment_capacity, document->segment_count,
                                sizeof(*document->segments));
    if (status == SULFUR_STATUS_SUCCESS) {
        document->segments[document->segment_count++] = *segment;
    }
    return status;
}

static float read_q78(iamf_reader *reader)
{
    return (float)iamf_read_signed(reader, 16U) / 256.0f;
}

static bool read_position_segment(iamf_reader *reader, uint32_t type, float previous[2][3],
    uint32_t rate, uint32_t sample_rate, uint32_t used, uint32_t duration, iamf_position_segment *position)
{
    const uint64_t animation = iamf_read_leb128(reader);
    const bool polar = iamf_polar_parameter(type);
    if (animation != IAMF_ANIMATION_STEP && animation != IAMF_ANIMATION_INTER_LINEAR &&
        (polar || animation != IAMF_ANIMATION_INTER_BEZIER)) {
        return false;
    }
    const uint64_t first = (uint64_t)used * sample_rate / rate;
    const uint64_t end = ((uint64_t)used + duration) * sample_rate / rate;
    for (unsigned object = 0; object < position_object_count(type); ++object) {
        for (unsigned axis = 0; axis < 3U; ++axis) {
            iamf_animation *value = &position->axes[object][axis];
            if (animation == IAMF_ANIMATION_STEP) {
                value->start = value->end = read_position_value(reader, type, axis);
                value->type = IAMF_ANIMATION_STEP;
            } else {
                value->type = animation == IAMF_ANIMATION_INTER_LINEAR ? IAMF_ANIMATION_LINEAR : IAMF_ANIMATION_BEZIER;
                value->start = previous[object][axis];
                value->end = read_position_value(reader, type, axis);
                if (value->type == IAMF_ANIMATION_BEZIER) {
                    value->control = read_position_value(reader, type, axis);
                    const uint32_t control_time = iamf_read_bits(reader, 8U);
                    if (control_time == 0U) {
                        value->type = IAMF_ANIMATION_LINEAR;
                    } else {
                        const uint64_t relative = ((uint64_t)duration * control_time + 128U) / 256U;
                        const uint64_t control = ((uint64_t)used + relative) * sample_rate / rate;
                        value->control_time = end > first ? (float)((double)(control - first) / (double)(end - first)) : 0.0f;
                    }
                }
            }
            previous[object][axis] = value->end;
        }
    }
    position->start += first;
    position->end = position->start + (end - first);
    return true;
}

static sulfur_status parse_parameter_block(parse_state *state, iamf_reader *reader)
{
    sulfur_iamf_document *document = state->document;
    uint32_t id = (uint32_t)iamf_read_leb128(reader);
    iamf_parameter_definition *definition = (iamf_parameter_definition *)iamf_find_parameter(document, id);
    if (definition == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const bool positioned = position_object_count(definition->type) != 0U;
    uint64_t block_frame = 0U;
    uint32_t sample_rate = 0U;
    float previous[2][3] = {{0}};
    if (positioned) {
        const sulfur_iamf_audio_element *element = &document->elements[definition->element_index].element;
        const iamf_substream *substream = iamf_find_substream(document, element->substream_ids[0]);
        const iamf_codec_entry *codec = iamf_find_codec(document, element->codec_config_id);
        sample_rate = codec->config.sample_rate;
        if (substream != NULL && substream->count > UINT64_MAX / codec->config.samples_per_frame) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        block_frame = substream != NULL ? (uint64_t)substream->count * codec->config.samples_per_frame : 0U;
        if (block_frame < definition->next_start) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        memcpy(previous, block_frame != 0U && block_frame == definition->next_start ?
                         definition->previous_position : definition->default_position, sizeof(previous));
    }
    uint32_t duration = definition->duration;
    uint32_t constant = definition->constant_duration;
    uint32_t count = definition->subblock_count;
    if (definition->mode == 1U) {
        duration = (uint32_t)iamf_read_leb128(reader);
        constant = (uint32_t)iamf_read_leb128(reader);
        count = constant == 0U ? (uint32_t)iamf_read_leb128(reader)
                               : duration / constant + (duration % constant != 0U);
    }
    if (count == 0U || count > 4096U || duration == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t block_end = positioned ? (uint64_t)duration * sample_rate / definition->rate : duration;
    if (block_end > UINT64_MAX - (positioned ? block_frame : definition->next_start)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t initial_segments = document->segment_count;
    uint64_t start = definition->next_start;
    uint32_t used = 0U;
    for (uint32_t index = 0U; index < count && !reader->overrun; index++) {
        iamf_parameter_segment segment = {.parameter_id = id, .start = start};
        if (constant != 0U) {
            segment.duration = duration - used < constant ? duration - used : constant;
        } else if (definition->mode == 1U) {
            segment.duration = (uint32_t)iamf_read_leb128(reader);
        } else {
            segment.duration = definition->subblock_durations[index];
        }
        if (segment.duration == 0U || segment.duration > duration - used) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (positioned) {
            segment.position.start = block_frame;
            const bool recognized = read_position_segment(reader, definition->type, previous, definition->rate,
                sample_rate, used, segment.duration, &segment.position);
            if (!recognized) {
                document->segment_count = initial_segments;
                return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
            }
        } else if (definition->type == IAMF_PARAMETER_MIX_GAIN) {
            segment.gain.type = (uint32_t)iamf_read_leb128(reader);
            segment.gain.start = read_q78(reader);
            segment.gain.end = segment.gain.start;
            if (segment.gain.type == IAMF_ANIMATION_LINEAR || segment.gain.type == IAMF_ANIMATION_BEZIER) {
                segment.gain.end = read_q78(reader);
            }
            if (segment.gain.type == IAMF_ANIMATION_BEZIER) {
                segment.gain.control = read_q78(reader);
                segment.gain.control_time = (float)iamf_read_bits(reader, 8U) / 256.0f;
            } else if (segment.gain.type > IAMF_ANIMATION_BEZIER) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        } else if (definition->type == IAMF_PARAMETER_DEMIXING) {
            segment.dmixp_mode = iamf_read_bits(reader, 3U);
            iamf_read_bits(reader, 5U);
        } else {
            const sulfur_iamf_audio_element *element = &document->elements[definition->element_index].element;
            for (uint32_t layer = 0U; layer < element->layer_count; layer++) {
                if (!element->layers[layer].recon_gain) {
                    continue;
                }
                uint32_t flags = (uint32_t)iamf_read_leb128(reader);
                segment.recon_flags[layer] = (uint16_t)flags;
                for (uint32_t bit = 0U; bit < IAMF_RECON_CHANNELS; bit++) {
                    segment.recon[layer][bit] = (flags & (1U << bit)) != 0U ? (uint8_t)iamf_read_bits(reader, 8U) : 255U;
                }
            }
        }
        sulfur_status status = add_segment(document, &segment);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        start += segment.duration;
        used += segment.duration;
    }
    if (reader->overrun || used != duration) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (positioned) {
        definition->next_start = block_frame + block_end;
        memcpy(definition->previous_position, previous, sizeof(previous));
    } else {
        definition->next_start += duration;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_frame(parse_state *state, uint32_t id, const iamf_frame *frame)
{
    sulfur_iamf_document *document = state->document;
    iamf_substream *substream = (iamf_substream *)iamf_find_substream(document, id);
    if (substream == NULL) {
        bool known = false;
        for (size_t element = 0U; element < document->element_count && !known; element++) {
            for (uint32_t index = 0U; index < document->elements[element].element.substream_count; index++) {
                known = known || document->elements[element].element.substream_ids[index] == id;
            }
        }
        if (!known) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status status = grow((void **)&document->substreams, &state->substream_capacity,
                                    document->substream_count, sizeof(*document->substreams));
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        substream = &document->substreams[document->substream_count++];
        *substream = (iamf_substream){.id = id};
    }
    sulfur_status status = grow((void **)&substream->frames, &substream->capacity, substream->count,
                                sizeof(*substream->frames));
    if (status == SULFUR_STATUS_SUCCESS) {
        substream->frames[substream->count++] = *frame;
    }
    return status;
}

static void release_mix(iamf_mix_entry *entry)
{
    for (size_t index = 0U; index < entry->presentation.sub_mix_count; ++index) {
        free((void *)entry->sub_mixes[index].elements);
        free((void *)entry->sub_mixes[index].loudness);
        free(entry->rendering[index]);
    }
    free(entry->sub_mixes);
    free(entry->rendering);
}

static sulfur_status parse_obus(parse_state *state, const unsigned char *data, size_t size, size_t base)
{
    sulfur_iamf_document *document = state->document;
    size_t offset = 0U;
    while (offset < size) {
        iamf_reader header = {.data = data + offset, .size = size - offset};
        uint32_t type = iamf_read_bits(&header, 5U);
        bool redundant = iamf_read_bits(&header, 1U) != 0U;
        bool flag = iamf_read_bits(&header, 1U) != 0U;
        bool extension = iamf_read_bits(&header, 1U) != 0U;
        uint64_t length = iamf_read_leb128(&header);
        size_t start = iamf_reader_byte(&header);
        if (header.overrun || length > header.size - start) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        iamf_reader payload = {.data = data + offset + start, .size = (size_t)length};
        offset += start + (size_t)length;
        uint32_t trim_end = 0U;
        uint32_t trim_start = 0U;
        bool audio = type >= IAMF_OBU_AUDIO_FRAME && type <= IAMF_OBU_AUDIO_FRAME_ID17;
        if (audio && flag) {
            trim_end = (uint32_t)iamf_read_leb128(&payload);
            trim_start = (uint32_t)iamf_read_leb128(&payload);
        }
        if (extension) {
            skip_bytes(&payload, iamf_read_leb128(&payload));
        }
        if (payload.overrun) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (redundant && type <= IAMF_OBU_MIX_PRESENTATION) {
            continue;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        bool descriptor = type <= IAMF_OBU_MIX_PRESENTATION || type == IAMF_OBU_SEQUENCE_HEADER;
        if (descriptor && state->data_started) {
            continue;
        }
        switch (type) {
        case IAMF_OBU_SEQUENCE_HEADER:
            if (iamf_read_bits(&payload, 32U) != IA_CODE) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            document->primary_profile = iamf_read_bits(&payload, 8U);
            document->additional_profile = iamf_read_bits(&payload, 8U);
            if (document->primary_profile > MAX_PROFILE) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            break;
        case IAMF_OBU_CODEC_CONFIG:
            status = parse_codec_config(state, &payload);
            break;
        case IAMF_OBU_AUDIO_ELEMENT:
            status = parse_audio_element(state, &payload);
            break;
        case IAMF_OBU_MIX_PRESENTATION: {
            const size_t definitions = document->parameter_count;
            const size_t mixes = document->mix_count;
            status = parse_mix_presentation(state, &payload, flag);
            if (status == SULFUR_STATUS_UNSUPPORTED && document->mix_count > mixes) {
                release_mix(&document->mixes[--document->mix_count]);
                while (document->parameter_count > definitions) {
                    free(document->parameters[--document->parameter_count].subblock_durations);
                }
                state->unsupported_mix = true;
                status = SULFUR_STATUS_SUCCESS;
            }
            break;
        }
        case IAMF_OBU_PARAMETER_BLOCK:
            state->data_started = true;
            status = parse_parameter_block(state, &payload);
            break;
        case IAMF_OBU_TEMPORAL_DELIMITER:
            state->data_started = true;
            break;
        default:
            if (audio) {
                state->data_started = true;
                uint32_t id = type == IAMF_OBU_AUDIO_FRAME ? (uint32_t)iamf_read_leb128(&payload)
                                                           : type - IAMF_OBU_AUDIO_FRAME_ID0;
                size_t at = iamf_reader_byte(&payload);
                if (payload.overrun) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                iamf_frame frame = {
                    .offset = base + (size_t)(payload.data - data) + at,
                    .size = payload.size - at,
                    .trim_start = trim_start,
                    .trim_end = trim_end,
                };
                status = add_frame(state, id, &frame);
            }
            break;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool sequence_start(const unsigned char *data, size_t size)
{
    return size >= 6U && (data[0] >> 3U) == IAMF_OBU_SEQUENCE_HEADER && data[1] < 0x80U && data[1] >= 6U &&
           (size_t)data[1] + 2U <= size && memcmp(data + 2, "iamf", 4) == 0;
}

bool sulfur_iamf_recognize(const void *data, size_t size)
{
    if (data == NULL) {
        return false;
    }
    const unsigned char *bytes = data;
    return sequence_start(bytes, size) || mp4_recognize(bytes, size, "iamf");
}

void sulfur_iamf_document_destroy(sulfur_iamf_document *document)
{
    if (document == NULL) {
        return;
    }
    for (size_t index = 0U; index < document->parameter_count; index++) {
        free(document->parameters[index].subblock_durations);
    }
    for (size_t index = 0U; index < document->element_count; index++) {
        free(document->elements[index].demixing_matrix);
    }
    for (size_t index = 0U; index < document->mix_count; index++) {
        release_mix(&document->mixes[index]);
    }
    for (size_t index = 0U; index < document->substream_count; index++) {
        free(document->substreams[index].frames);
    }
    free(document->codecs);
    free(document->elements);
    free(document->mixes);
    free(document->parameters);
    free(document->segments);
    free(document->substreams);
    free(document->data);
    free(document);
}

static sulfur_status parse_mp4(parse_state *state, const unsigned char *data, size_t size)
{
    mp4_track track;
    sulfur_status status = mp4_find_track(data, size, "iamf", &track);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t header = mp4_audio_entry_header(track.entry, track.entry_size);
    mp4_box config;
    if (header == 0U || !mp4_child(track.entry + header, track.entry_size - header, "iacb", &config) ||
        config.size < 2U || config.payload[0] != 1U) {
        mp4_track_release(&track);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    iamf_reader reader = {.data = config.payload + 1U, .size = config.size - 1U};
    uint64_t length = iamf_read_leb128(&reader);
    size_t at = iamf_reader_byte(&reader);
    if (reader.overrun || length > reader.size - at) {
        mp4_track_release(&track);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = parse_obus(state, reader.data + at, (size_t)length, (size_t)(reader.data + at - data));
    for (size_t index = 0U; index < track.sample_count && status == SULFUR_STATUS_SUCCESS; index++) {
        state->data_started = true;
        status = parse_obus(state, data + track.samples[index].offset, track.samples[index].size,
                            (size_t)track.samples[index].offset);
    }
    mp4_track_release(&track);
    return status;
}

sulfur_status sulfur_iamf_document_parse(const void *data, size_t size, sulfur_iamf_document **document)
{
    if (document != NULL) {
        *document = NULL;
    }
    if (data == NULL || document == NULL || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_iamf_document *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->data = malloc(size);
    if (created->data == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(created->data, data, size);
    created->size = size;
    parse_state state = {.document = created};
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    if (sequence_start(created->data, size)) {
        status = parse_obus(&state, created->data, size, 0U);
    } else if (mp4_recognize(created->data, size, "iamf")) {
        status = parse_mp4(&state, created->data, size);
    }
    if (status == SULFUR_STATUS_SUCCESS && (created->codec_count == 0U || created->element_count == 0U ||
                                            created->mix_count == 0U)) {
        status = state.unsupported_mix && created->mix_count == 0U ?
            SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t index = 0U; index < created->substream_count; index++) {
            if (created->substreams[index].count > created->temporal_units) {
                created->temporal_units = created->substreams[index].count;
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_iamf_document_destroy(created);
        return status;
    }
    *document = created;
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t substream_frames(const sulfur_iamf_document *document, const iamf_substream *substream,
                                 uint32_t samples_per_frame)
{
    (void)document;
    uint64_t total = 0U;
    for (size_t index = 0U; index < substream->count; index++) {
        uint32_t trim = substream->frames[index].trim_start + substream->frames[index].trim_end;
        total += trim < samples_per_frame ? samples_per_frame - trim : 0U;
    }
    return total;
}

sulfur_status sulfur_iamf_document_get_information(const sulfur_iamf_document *document, sulfur_iamf_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = (sulfur_iamf_information){
        .primary_profile = document->primary_profile,
        .additional_profile = document->additional_profile,
        .codec_config_count = document->codec_count,
        .audio_element_count = document->element_count,
        .mix_presentation_count = document->mix_count,
        .temporal_unit_count = document->temporal_units,
        .sample_rate = document->codecs[0].config.sample_rate,
    };
    const sulfur_iamf_audio_element *first = &document->elements[0].element;
    const iamf_substream *substream = iamf_find_substream(document, first->substream_ids[0]);
    const iamf_codec_entry *codec = iamf_find_codec(document, first->codec_config_id);
    info->sample_rate = codec->config.sample_rate;
    if (substream != NULL) {
        info->frame_count = substream_frames(document, substream, codec->config.samples_per_frame);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_document_get_codec_configuration(const sulfur_iamf_document *document, size_t index,
                                                    sulfur_iamf_codec_configuration *config)
{
    if (document == NULL || config == NULL || index >= document->codec_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *config = document->codecs[index].config;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_document_get_audio_element(const sulfur_iamf_document *document, size_t index,
                                                     sulfur_iamf_audio_element *element)
{
    if (document == NULL || element == NULL || index >= document->element_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *element = document->elements[index].element;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_document_get_mix_presentation(const sulfur_iamf_document *document, size_t index,
                                                        sulfur_iamf_mix_presentation *presentation)
{
    if (document == NULL || presentation == NULL || index >= document->mix_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *presentation = document->mixes[index].presentation;
    presentation->annotation = document->mixes[index].annotation;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t iamf_parameter_rate(const sulfur_iamf_document *document, const iamf_parameter_definition *definition)
{
    (void)document;
    return definition->rate;
}

static float animate(const iamf_animation *animation, double fraction)
{
    if (animation->type == IAMF_ANIMATION_STEP) {
        return animation->start;
    }
    if (animation->type == IAMF_ANIMATION_LINEAR) {
        return (float)((1.0 - fraction) * animation->start + fraction * animation->end);
    }
    double control = animation->control_time;
    double a = 1.0 - 2.0 * control;
    double b = 2.0 * control;
    double t = fabs(a) < 1e-9 ? fraction / (b > 0.0 ? b : 1.0)
                              : (-b + sqrt(b * b + 4.0 * a * fraction)) / (2.0 * a);
    t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
    return (float)((1.0 - t) * (1.0 - t) * animation->start + 2.0 * t * (1.0 - t) * animation->control +
                   t * t * animation->end);
}

void iamf_evaluate_position_axes(const iamf_animation axes[3], double fraction, float values[3])
{
    for (unsigned axis = 0; axis < 3U; ++axis) {
        values[axis] = animate(&axes[axis], fraction);
    }
}

void iamf_fill_gains(const sulfur_iamf_document *document, uint32_t parameter_id, float fallback_db, uint64_t frame,
                     size_t count, uint32_t sample_rate, float *gains)
{
    const iamf_parameter_definition *definition = iamf_find_parameter(document, parameter_id);
    size_t segment = 0U;
    for (size_t index = 0U; index < count; index++) {
        float decibels = fallback_db;
        if (definition != NULL) {
            double position = (double)(frame + index) * definition->rate / sample_rate;
            for (size_t probe = 0U; probe < document->segment_count; probe++) {
                const iamf_parameter_segment *candidate = &document->segments[(segment + probe) % document->segment_count];
                if (candidate->parameter_id != parameter_id || position < (double)candidate->start ||
                    position >= (double)candidate->start + candidate->duration) {
                    continue;
                }
                segment = (segment + probe) % document->segment_count;
                decibels = animate(&candidate->gain, (position - (double)candidate->start) / candidate->duration);
                break;
            }
        }
        gains[index] = powf(10.0f, decibels / 20.0f);
    }
}
