#include "aac_internal.h"

#include <sulfur/math/fft.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    ONLY_LONG = 0,
    LONG_START = 1,
    EIGHT_SHORT = 2,
    LONG_STOP = 3,
    ZERO_BOOK = 0,
    ESCAPE_BOOK = 11,
    NOISE_BOOK = 13,
    INTENSITY_OUT_OF_PHASE = 14,
    INTENSITY_IN_PHASE = 15,
    ELEMENT_SCE = 0,
    ELEMENT_CPE = 1,
    ELEMENT_CCE = 2,
    ELEMENT_LFE = 3,
    ELEMENT_DSE = 4,
    ELEMENT_PCE = 5,
    ELEMENT_FIL = 6,
    ELEMENT_END = 7,
    LONG_BLOCK = 2048,
    SHORT_BLOCK = 256,
    SHORT_LENGTH = 128,
    MAX_BANDS = 64,
    MAX_WINDOWS = 8,
    MAX_TNS_FILTERS = 4,
    MAX_TNS_ORDER = 12,
    MAX_SHORT_TNS_ORDER = 7,
    MAX_QUANT = 8191,
    SCALE_OFFSET = 100,
    BOOK_COUNT = 12,
    SCALEFACTOR_CENTER = 60,
    OBJECT_LC = 2,
    OBJECT_SBR = 5,
    OBJECT_PS = 29,
    SAMPLE_RATES = 12,
    TAG_DECODER_CONFIG = 0x04,
    TAG_DECODER_SPECIFIC = 0x05,
};

extern const unsigned short huff_ltab1_2[3][3][3][3];
extern const unsigned short huff_ltab3_4[3][3][3][3];
extern const unsigned short huff_ltab5_6[9][9];
extern const unsigned short huff_ltab7_8[8][8];
extern const unsigned short huff_ltab9_10[13][13];
extern const unsigned short huff_ltab11[17][17];
extern const unsigned short huff_ltabscf[121];
extern const unsigned short huff_ctab1[3][3][3][3];
extern const unsigned short huff_ctab2[3][3][3][3];
extern const unsigned short huff_ctab3[3][3][3][3];
extern const unsigned short huff_ctab4[3][3][3][3];
extern const unsigned short huff_ctab5[9][9];
extern const unsigned short huff_ctab6[9][9];
extern const unsigned short huff_ctab7[8][8];
extern const unsigned short huff_ctab8[8][8];
extern const unsigned short huff_ctab9[13][13];
extern const unsigned short huff_ctab10[13][13];
extern const unsigned short huff_ctab11[17][17];
extern const unsigned int huff_ctabscf[121];
extern const unsigned char sfBandTotalShort[];
extern const unsigned char sfBandTotalLong[];
extern const int sfBandTabShortOffset[];
extern const short sfBandTabShort[];
extern const int sfBandTabLongOffset[];
extern const short sfBandTabLong[];

static const uint32_t sample_rates[SAMPLE_RATES] = {96000, 88200, 64000, 48000, 44100, 32000,
                                                    24000, 22050, 16000, 12000, 11025, 8000};
static const uint8_t tns_bands_long[SAMPLE_RATES] = {31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39};
static const uint8_t tns_bands_short[SAMPLE_RATES] = {9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14};

typedef struct bit_reader {
    const unsigned char *data;
    size_t size;
    size_t position;
    bool overrun;
} bit_reader;

typedef struct huffman_tree {
    int32_t (*nodes)[2];
    uint32_t count;
    uint32_t capacity;
} huffman_tree;

typedef struct codebook {
    uint32_t dimension;
    uint32_t modulo;
    bool is_signed;
} codebook;

static const codebook books[BOOK_COUNT] = {
    {0, 0, false}, {4, 3, true},   {4, 3, true},   {4, 3, false}, {4, 3, false},  {2, 9, true},
    {2, 9, true},  {2, 8, false},  {2, 8, false},  {2, 13, false}, {2, 13, false}, {2, 17, false},
};

typedef struct tns_filter {
    uint32_t length;
    uint32_t order;
    bool downward;
    float lpc[MAX_TNS_ORDER + 1];
} tns_filter;

typedef struct channel_stream {
    uint32_t global_gain;
    uint32_t window_sequence;
    uint32_t window_shape;
    uint32_t max_sfb;
    uint32_t windows;
    uint32_t groups;
    uint32_t group_length[MAX_WINDOWS];
    uint8_t codebooks[MAX_WINDOWS][MAX_BANDS];
    int32_t scalefactors[MAX_WINDOWS][MAX_BANDS];
    bool pulse;
    uint32_t pulse_count;
    uint32_t pulse_start;
    uint32_t pulse_offset[4];
    uint32_t pulse_amplitude[4];
    bool tns;
    uint32_t tns_filters[MAX_WINDOWS];
    tns_filter filters[MAX_WINDOWS][MAX_TNS_FILTERS];
} channel_stream;

typedef struct channel_state {
    float overlap[AAC_FRAME_LENGTH];
    uint32_t previous_shape;
} channel_state;

struct aac_frame_decoder {
    aac_config config;
    huffman_tree books[BOOK_COUNT];
    huffman_tree scalefactor_book;
    const short *long_bands;
    uint32_t long_band_count;
    const short *short_bands;
    uint32_t short_band_count;
    uint32_t tns_long;
    uint32_t tns_short;
    float long_windows[2][LONG_BLOCK];
    float short_windows[2][SHORT_BLOCK];
    float power[MAX_QUANT + 1];
    channel_state channels[AAC_MAX_CHANNELS];
    uint32_t random;
    channel_stream streams[2];
    int32_t quantized[AAC_FRAME_LENGTH];
    float spectra[2][AAC_FRAME_LENGTH];
    float transform[LONG_BLOCK];
    float block[LONG_BLOCK];
    int32_t values[AAC_FRAME_LENGTH];
};

static uint32_t read_bits(bit_reader *reader, uint32_t count)
{
    if (count == 0U) {
        return 0U;
    }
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

static void skip_bits(bit_reader *reader, size_t count)
{
    if (reader->position + count > reader->size * 8U) {
        reader->overrun = true;
        reader->position = reader->size * 8U;
        return;
    }
    reader->position += count;
}

static void byte_align(bit_reader *reader)
{
    skip_bits(reader, (8U - (reader->position & 7U)) & 7U);
}

static bool tree_insert(huffman_tree *tree, uint32_t code, uint32_t length, uint32_t symbol)
{
    uint32_t node = 0U;
    for (uint32_t depth = 0U; depth < length; depth++) {
        uint32_t bit = (code >> (length - 1U - depth)) & 1U;
        if (depth + 1U == length) {
            if (tree->nodes[node][bit] != 0) {
                return false;
            }
            tree->nodes[node][bit] = -(int32_t)symbol - 1;
            return true;
        }
        int32_t next = tree->nodes[node][bit];
        if (next < 0) {
            return false;
        }
        if (next == 0) {
            if (tree->count == tree->capacity) {
                return false;
            }
            next = (int32_t)tree->count++;
            tree->nodes[node][bit] = next;
        }
        node = (uint32_t)next;
    }
    return false;
}

static bool tree_build(huffman_tree *tree, uint32_t symbols, uint32_t (*code)(uint32_t), uint32_t (*length)(uint32_t))
{
    tree->capacity = symbols * 20U + 1U;
    tree->nodes = calloc(tree->capacity, sizeof(*tree->nodes));
    tree->count = 1U;
    if (tree->nodes == NULL) {
        return false;
    }
    for (uint32_t symbol = 0U; symbol < symbols; symbol++) {
        if (length(symbol) == 0U || !tree_insert(tree, code(symbol), length(symbol), symbol)) {
            return false;
        }
    }
    return true;
}

static int32_t tree_decode(const huffman_tree *tree, bit_reader *reader)
{
    int32_t node = 0;
    while (node >= 0) {
        uint32_t bit = read_bits(reader, 1U);
        if (reader->overrun) {
            return -1;
        }
        int32_t next = tree->nodes[node][bit];
        if (next == 0) {
            reader->overrun = true;
            return -1;
        }
        if (next < 0) {
            return -next - 1;
        }
        node = next;
    }
    return -1;
}

static uint32_t high(uint16_t value) { return value >> 8U; }
static uint32_t low(uint16_t value) { return value & 0xFFU; }

static uint32_t code1(uint32_t s) { return ((const unsigned short *)huff_ctab1)[s]; }
static uint32_t code2(uint32_t s) { return ((const unsigned short *)huff_ctab2)[s]; }
static uint32_t code3(uint32_t s) { return ((const unsigned short *)huff_ctab3)[s]; }
static uint32_t code4(uint32_t s) { return ((const unsigned short *)huff_ctab4)[s]; }
static uint32_t code5(uint32_t s) { return ((const unsigned short *)huff_ctab5)[s]; }
static uint32_t code6(uint32_t s) { return ((const unsigned short *)huff_ctab6)[s]; }
static uint32_t code7(uint32_t s) { return ((const unsigned short *)huff_ctab7)[s]; }
static uint32_t code8(uint32_t s) { return ((const unsigned short *)huff_ctab8)[s]; }
static uint32_t code9(uint32_t s) { return ((const unsigned short *)huff_ctab9)[s]; }
static uint32_t code10(uint32_t s) { return ((const unsigned short *)huff_ctab10)[s]; }
static uint32_t code11(uint32_t s) { return ((const unsigned short *)huff_ctab11)[s]; }
static uint32_t length1(uint32_t s) { return high(((const unsigned short *)huff_ltab1_2)[s]); }
static uint32_t length2(uint32_t s) { return low(((const unsigned short *)huff_ltab1_2)[s]); }
static uint32_t length3(uint32_t s) { return high(((const unsigned short *)huff_ltab3_4)[s]); }
static uint32_t length4(uint32_t s) { return low(((const unsigned short *)huff_ltab3_4)[s]); }
static uint32_t length5(uint32_t s) { return high(((const unsigned short *)huff_ltab5_6)[s]); }
static uint32_t length6(uint32_t s) { return low(((const unsigned short *)huff_ltab5_6)[s]); }
static uint32_t length7(uint32_t s) { return high(((const unsigned short *)huff_ltab7_8)[s]); }
static uint32_t length8(uint32_t s) { return low(((const unsigned short *)huff_ltab7_8)[s]); }
static uint32_t length9(uint32_t s) { return high(((const unsigned short *)huff_ltab9_10)[s]); }
static uint32_t length10(uint32_t s) { return low(((const unsigned short *)huff_ltab9_10)[s]); }
static uint32_t length11(uint32_t s) { return ((const unsigned short *)huff_ltab11)[s]; }
static uint32_t scalefactor_code(uint32_t s) { return huff_ctabscf[s]; }
static uint32_t scalefactor_length(uint32_t s) { return huff_ltabscf[s]; }

static bool build_books(aac_frame_decoder *decoder)
{
    uint32_t (*const codes[BOOK_COUNT])(uint32_t) = {NULL,  code1, code2, code3, code4,  code5,
                                                     code6, code7, code8, code9, code10, code11};
    uint32_t (*const lengths[BOOK_COUNT])(uint32_t) = {NULL,    length1, length2, length3, length4,  length5,
                                                       length6, length7, length8, length9, length10, length11};
    for (uint32_t book = 1U; book < BOOK_COUNT; book++) {
        uint32_t symbols = books[book].dimension == 4U ? 81U : books[book].modulo * books[book].modulo;
        if (!tree_build(&decoder->books[book], symbols, codes[book], lengths[book])) {
            return false;
        }
    }
    return tree_build(&decoder->scalefactor_book, 121U, scalefactor_code, scalefactor_length);
}

uint32_t aac_sample_rate_index(uint32_t sample_rate)
{
    static const uint32_t thresholds[SAMPLE_RATES - 1U] = {92017, 75132, 55426, 46009, 37566, 27713,
                                                           23004, 18783, 13856, 11502, 9391};
    for (uint32_t index = 0U; index < SAMPLE_RATES - 1U; index++) {
        if (sample_rate >= thresholds[index]) {
            return index;
        }
    }
    return SAMPLE_RATES - 1U;
}

bool aac_configuration_channels(uint32_t configuration, sulfur_audio_format *format)
{
    enum {
        C = SULFUR_AUDIO_CHANNEL_FRONT_CENTER,
        L = SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
        R = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        LFE = SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
        BL = SULFUR_AUDIO_CHANNEL_BACK_LEFT,
        BR = SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
        BC = SULFUR_AUDIO_CHANNEL_BACK_CENTER,
        SL = SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
        SR = SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,
        LC = SULFUR_AUDIO_CHANNEL_FRONT_LEFT_OF_CENTER,
        RC = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_OF_CENTER,
        TL = SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT,
        TR = SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT,
    };
    static const struct {
        uint32_t count;
        sulfur_audio_channel channels[8];
    } layouts[15] = {
        {0, {0}},
        {1, {C}},
        {2, {L, R}},
        {3, {C, L, R}},
        {4, {C, L, R, BC}},
        {5, {C, L, R, BL, BR}},
        {6, {C, L, R, BL, BR, LFE}},
        {8, {C, LC, RC, L, R, BL, BR, LFE}},
        {0, {0}},
        {0, {0}},
        {0, {0}},
        {7, {C, L, R, SL, SR, BC, LFE}},
        {8, {C, L, R, SL, SR, BL, BR, LFE}},
        {0, {0}},
        {8, {C, L, R, BL, BR, LFE, TL, TR}},
    };
    if (configuration >= 15U || layouts[configuration].count == 0U) {
        return false;
    }
    format->channel_count = layouts[configuration].count;
    memcpy(format->channels, layouts[configuration].channels,
           layouts[configuration].count * sizeof(layouts[configuration].channels[0]));
    return true;
}

static uint32_t object_type(bit_reader *reader)
{
    uint32_t type = read_bits(reader, 5U);
    return type == 31U ? 32U + read_bits(reader, 6U) : type;
}

static uint32_t sample_rate(bit_reader *reader, uint32_t *index)
{
    *index = read_bits(reader, 4U);
    if (*index == 15U) {
        uint32_t rate = read_bits(reader, 24U);
        *index = aac_sample_rate_index(rate);
        return rate;
    }
    return *index < SAMPLE_RATES ? sample_rates[*index] : 0U;
}

sulfur_status aac_parse_audio_specific_config(const unsigned char *data, size_t size, aac_config *config)
{
    bit_reader reader = {.data = data, .size = size};
    *config = (aac_config){0};
    config->object_type = object_type(&reader);
    config->sample_rate = sample_rate(&reader, &config->sample_rate_index);
    config->channel_configuration = read_bits(&reader, 4U);
    if (config->object_type == OBJECT_SBR || config->object_type == OBJECT_PS) {
        uint32_t extension_index = 0U;
        sample_rate(&reader, &extension_index);
        config->object_type = object_type(&reader);
    }
    if (reader.overrun || config->sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config->object_type != OBJECT_LC) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t frame_length_flag = read_bits(&reader, 1U);
    if (read_bits(&reader, 1U) != 0U) {
        skip_bits(&reader, 14U);
    }
    read_bits(&reader, 1U);
    if (reader.overrun) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    if (frame_length_flag != 0U || !aac_configuration_channels(config->channel_configuration, &format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool descriptor(const unsigned char *data, size_t size, size_t *offset, uint32_t *tag, size_t *length)
{
    if (*offset >= size) {
        return false;
    }
    *tag = data[(*offset)++];
    *length = 0U;
    for (uint32_t count = 0U; count < 4U; count++) {
        if (*offset >= size) {
            return false;
        }
        unsigned char byte = data[(*offset)++];
        *length = *length << 7U | (byte & 0x7FU);
        if ((byte & 0x80U) == 0U) {
            return *length <= size - *offset;
        }
    }
    return false;
}

sulfur_status aac_parse_decoder_config_descriptor(const unsigned char *data, size_t size, aac_config *config)
{
    size_t offset = 0U;
    uint32_t tag = 0U;
    size_t length = 0U;
    if (!descriptor(data, size, &offset, &tag, &length) || tag != TAG_DECODER_CONFIG || length < 13U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t indication = data[offset];
    if (indication != 0x40U && (indication < 0x66U || indication > 0x68U)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t end = offset + length;
    offset += 13U;
    while (offset < end) {
        size_t inner = 0U;
        if (!descriptor(data, end, &offset, &tag, &inner)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (tag == TAG_DECODER_SPECIFIC) {
            return aac_parse_audio_specific_config(data + offset, inner, config);
        }
        offset += inner;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status aac_frame_decoder_create(const aac_config *config, aac_frame_decoder **decoder)
{
    *decoder = NULL;
    if (config->sample_rate_index >= SAMPLE_RATES) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    aac_frame_decoder *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->config = *config;
    uint32_t index = config->sample_rate_index;
    created->long_bands = sfBandTabLong + sfBandTabLongOffset[index];
    created->long_band_count = sfBandTotalLong[index];
    created->short_bands = sfBandTabShort + sfBandTabShortOffset[index];
    created->short_band_count = sfBandTotalShort[index];
    created->tns_long = tns_bands_long[index];
    created->tns_short = tns_bands_short[index];
    created->random = 0x1F2E3D4CU;
    if (!build_books(created)) {
        aac_frame_decoder_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_sine_window_f32(LONG_BLOCK, created->long_windows[0]);
    sulfur_kbd_window_f32(LONG_BLOCK, 4.0f, created->long_windows[1]);
    sulfur_sine_window_f32(SHORT_BLOCK, created->short_windows[0]);
    sulfur_kbd_window_f32(SHORT_BLOCK, 6.0f, created->short_windows[1]);
    for (uint32_t value = 0U; value <= MAX_QUANT; value++) {
        created->power[value] = (float)pow((double)value, 4.0 / 3.0);
    }
    *decoder = created;
    return SULFUR_STATUS_SUCCESS;
}

void aac_frame_decoder_destroy(aac_frame_decoder *decoder)
{
    if (decoder == NULL) {
        return;
    }
    for (uint32_t book = 0U; book < BOOK_COUNT; book++) {
        free(decoder->books[book].nodes);
    }
    free(decoder->scalefactor_book.nodes);
    free(decoder);
}

void aac_frame_decoder_reset(aac_frame_decoder *decoder)
{
    memset(decoder->channels, 0, sizeof(decoder->channels));
}

static bool short_window(const channel_stream *stream)
{
    return stream->window_sequence == EIGHT_SHORT;
}

static const short *bands_for(const aac_frame_decoder *decoder, const channel_stream *stream, uint32_t *count)
{
    *count = short_window(stream) ? decoder->short_band_count : decoder->long_band_count;
    return short_window(stream) ? decoder->short_bands : decoder->long_bands;
}

static sulfur_status read_stream_info(const aac_frame_decoder *decoder, bit_reader *reader, channel_stream *stream)
{
    read_bits(reader, 1U);
    stream->window_sequence = read_bits(reader, 2U);
    stream->window_shape = read_bits(reader, 1U);
    stream->groups = 1U;
    stream->group_length[0] = 1U;
    if (short_window(stream)) {
        stream->max_sfb = read_bits(reader, 4U);
        uint32_t grouping = read_bits(reader, 7U);
        stream->windows = MAX_WINDOWS;
        for (uint32_t bit = 0U; bit < 7U; bit++) {
            if ((grouping & (1U << (6U - bit))) != 0U) {
                stream->group_length[stream->groups - 1U]++;
            } else {
                stream->group_length[stream->groups++] = 1U;
            }
        }
    } else {
        stream->max_sfb = read_bits(reader, 6U);
        stream->windows = 1U;
        if (read_bits(reader, 1U) != 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    uint32_t band_count = 0U;
    bands_for(decoder, stream, &band_count);
    return reader->overrun || stream->max_sfb > band_count ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_sections(bit_reader *reader, channel_stream *stream)
{
    uint32_t bits = short_window(stream) ? 3U : 5U;
    uint32_t escape = (1U << bits) - 1U;
    memset(stream->codebooks, 0, sizeof(stream->codebooks));
    for (uint32_t group = 0U; group < stream->groups; group++) {
        uint32_t band = 0U;
        while (band < stream->max_sfb) {
            uint32_t book = read_bits(reader, 4U);
            uint32_t length = 0U;
            uint32_t increment = 0U;
            do {
                increment = read_bits(reader, bits);
                length += increment;
            } while (increment == escape && !reader->overrun);
            if (book == 12U || reader->overrun || band + length > stream->max_sfb) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (uint32_t index = 0U; index < length; index++) {
                stream->codebooks[group][band + index] = (uint8_t)book;
            }
            band += length;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_scalefactors(const aac_frame_decoder *decoder, bit_reader *reader, channel_stream *stream)
{
    int32_t scalefactor = (int32_t)stream->global_gain;
    int32_t position = 0;
    int32_t noise = (int32_t)stream->global_gain - 90;
    bool first_noise = true;
    for (uint32_t group = 0U; group < stream->groups; group++) {
        for (uint32_t band = 0U; band < stream->max_sfb; band++) {
            uint32_t book = stream->codebooks[group][band];
            int32_t value = 0;
            if (book == ZERO_BOOK) {
                stream->scalefactors[group][band] = 0;
                continue;
            }
            if (book == NOISE_BOOK && first_noise) {
                first_noise = false;
                noise += (int32_t)read_bits(reader, 9U) - 256;
                stream->scalefactors[group][band] = noise;
                continue;
            }
            int32_t symbol = tree_decode(&decoder->scalefactor_book, reader);
            if (symbol < 0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            value = symbol - SCALEFACTOR_CENTER;
            if (book == INTENSITY_IN_PHASE || book == INTENSITY_OUT_OF_PHASE) {
                position += value;
                stream->scalefactors[group][band] = position;
            } else if (book == NOISE_BOOK) {
                noise += value;
                stream->scalefactors[group][band] = noise;
            } else {
                scalefactor += value;
                if (scalefactor < 0 || scalefactor > 255) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                stream->scalefactors[group][band] = scalefactor;
            }
        }
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_pulses(bit_reader *reader, channel_stream *stream)
{
    if (short_window(stream)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    stream->pulse_count = read_bits(reader, 2U) + 1U;
    stream->pulse_start = read_bits(reader, 6U);
    for (uint32_t index = 0U; index < stream->pulse_count; index++) {
        stream->pulse_offset[index] = read_bits(reader, 5U);
        stream->pulse_amplitude[index] = read_bits(reader, 4U);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void parcor_to_lpc(const float *parcor, uint32_t order, float *lpc)
{
    float previous[MAX_TNS_ORDER + 1];
    lpc[0] = 1.0f;
    for (uint32_t m = 1U; m <= order; m++) {
        memcpy(previous, lpc, m * sizeof(float));
        for (uint32_t i = 1U; i < m; i++) {
            lpc[i] = previous[i] + parcor[m - 1U] * previous[m - i];
        }
        lpc[m] = parcor[m - 1U];
    }
}

static sulfur_status read_tns(bit_reader *reader, channel_stream *stream)
{
    bool is_short = short_window(stream);
    uint32_t filter_bits = is_short ? 1U : 2U;
    uint32_t length_bits = is_short ? 4U : 6U;
    uint32_t order_bits = is_short ? 3U : 5U;
    uint32_t max_order = is_short ? MAX_SHORT_TNS_ORDER : MAX_TNS_ORDER;
    for (uint32_t window = 0U; window < stream->windows; window++) {
        stream->tns_filters[window] = read_bits(reader, filter_bits);
        if (stream->tns_filters[window] == 0U) {
            continue;
        }
        uint32_t resolution = read_bits(reader, 1U) + 3U;
        for (uint32_t index = 0U; index < stream->tns_filters[window]; index++) {
            tns_filter *filter = &stream->filters[window][index];
            filter->length = read_bits(reader, length_bits);
            filter->order = read_bits(reader, order_bits);
            if (filter->order > max_order) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (filter->order == 0U) {
                continue;
            }
            filter->downward = read_bits(reader, 1U) != 0U;
            uint32_t bits = resolution - read_bits(reader, 1U);
            double positive = ((double)(1U << (resolution - 1U)) - 0.5) / (3.14159265358979323846 / 2.0);
            double negative = ((double)(1U << (resolution - 1U)) + 0.5) / (3.14159265358979323846 / 2.0);
            float parcor[MAX_TNS_ORDER];
            for (uint32_t coefficient = 0U; coefficient < filter->order; coefficient++) {
                int32_t value = (int32_t)read_bits(reader, bits);
                if ((value & (1 << (bits - 1U))) != 0) {
                    value -= 1 << bits;
                }
                parcor[coefficient] = (float)sin((double)value / (value >= 0 ? positive : negative));
            }
            parcor_to_lpc(parcor, filter->order, filter->lpc);
        }
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_escape(bit_reader *reader, int32_t *value)
{
    uint32_t prefix = 0U;
    while (read_bits(reader, 1U) != 0U) {
        if (++prefix > 8U || reader->overrun) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    uint32_t bits = prefix + 4U;
    *value = (int32_t)((1U << bits) + read_bits(reader, bits));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_values(const aac_frame_decoder *decoder, bit_reader *reader, uint32_t book, int32_t *values,
                                 uint32_t count)
{
    const codebook *layout = &books[book];
    for (uint32_t done = 0U; done < count; done += layout->dimension) {
        int32_t symbol = tree_decode(&decoder->books[book], reader);
        if (symbol < 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        int32_t offset = layout->is_signed ? (int32_t)(layout->modulo / 2U) : 0;
        for (uint32_t index = layout->dimension; index-- > 0U;) {
            values[done + index] = symbol % (int32_t)layout->modulo - offset;
            symbol /= (int32_t)layout->modulo;
        }
        if (!layout->is_signed) {
            for (uint32_t index = 0U; index < layout->dimension; index++) {
                if (values[done + index] != 0 && read_bits(reader, 1U) != 0U) {
                    values[done + index] = -values[done + index];
                }
            }
        }
        if (book == ESCAPE_BOOK) {
            for (uint32_t index = 0U; index < layout->dimension; index++) {
                int32_t magnitude = values[done + index] < 0 ? -values[done + index] : values[done + index];
                if (magnitude != 16) {
                    continue;
                }
                int32_t escaped = 0;
                if (read_escape(reader, &escaped) != SULFUR_STATUS_SUCCESS) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                values[done + index] = values[done + index] < 0 ? -escaped : escaped;
            }
        }
    }
    return reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_spectrum(aac_frame_decoder *decoder, bit_reader *reader, const channel_stream *stream)
{
    uint32_t band_count = 0U;
    const short *bands = bands_for(decoder, stream, &band_count);
    memset(decoder->quantized, 0, sizeof(decoder->quantized));
    uint32_t first_window = 0U;
    for (uint32_t group = 0U; group < stream->groups; group++) {
        uint32_t length = stream->group_length[group];
        for (uint32_t band = 0U; band < stream->max_sfb; band++) {
            uint32_t book = stream->codebooks[group][band];
            uint32_t width = (uint32_t)(bands[band + 1U] - bands[band]);
            if (book == ZERO_BOOK || book >= NOISE_BOOK) {
                continue;
            }
            uint32_t count = width * length;
            sulfur_status status = read_values(decoder, reader, book, decoder->values, count);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            for (uint32_t index = 0U; index < count; index++) {
                uint32_t window = first_window + index / width;
                decoder->quantized[window * SHORT_LENGTH * (stream->windows > 1U) + (uint32_t)bands[band] +
                                   index % width] = decoder->values[index];
            }
        }
        first_window += length;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_channel_stream(aac_frame_decoder *decoder, bit_reader *reader, channel_stream *stream,
                                         bool common_window)
{
    stream->global_gain = read_bits(reader, 8U);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!common_window) {
        status = read_stream_info(decoder, reader, stream);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_sections(reader, stream);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_scalefactors(decoder, reader, stream);
    }
    stream->pulse = status == SULFUR_STATUS_SUCCESS && read_bits(reader, 1U) != 0U;
    if (stream->pulse) {
        status = read_pulses(reader, stream);
    }
    stream->tns = status == SULFUR_STATUS_SUCCESS && read_bits(reader, 1U) != 0U;
    if (stream->tns) {
        status = read_tns(reader, stream);
    }
    if (status == SULFUR_STATUS_SUCCESS && read_bits(reader, 1U) != 0U) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    return status == SULFUR_STATUS_SUCCESS && reader->overrun ? SULFUR_STATUS_INVALID_ARGUMENT : status;
}

static float next_random(aac_frame_decoder *decoder)
{
    decoder->random = decoder->random * 1664525U + 1013904223U;
    return (float)(int32_t)decoder->random;
}

static sulfur_status reconstruct(aac_frame_decoder *decoder, const channel_stream *stream, float *spectrum)
{
    uint32_t band_count = 0U;
    const short *bands = bands_for(decoder, stream, &band_count);
    if (stream->pulse) {
        uint32_t position = stream->pulse_start < band_count ? (uint32_t)bands[stream->pulse_start] : AAC_FRAME_LENGTH;
        for (uint32_t index = 0U; index < stream->pulse_count; index++) {
            position += stream->pulse_offset[index];
            if (position >= AAC_FRAME_LENGTH) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            int32_t *value = &decoder->quantized[position];
            *value += *value > 0 ? (int32_t)stream->pulse_amplitude[index] : -(int32_t)stream->pulse_amplitude[index];
        }
    }
    memset(spectrum, 0, AAC_FRAME_LENGTH * sizeof(float));
    uint32_t window = 0U;
    uint32_t stride = stream->windows > 1U ? SHORT_LENGTH : 0U;
    for (uint32_t group = 0U; group < stream->groups; group++) {
        for (uint32_t member = 0U; member < stream->group_length[group]; member++, window++) {
            for (uint32_t band = 0U; band < stream->max_sfb; band++) {
                uint32_t book = stream->codebooks[group][band];
                int32_t factor = stream->scalefactors[group][band];
                uint32_t start = window * stride + (uint32_t)bands[band];
                uint32_t end = window * stride + (uint32_t)bands[band + 1U];
                if (book == ZERO_BOOK || book == INTENSITY_IN_PHASE || book == INTENSITY_OUT_OF_PHASE) {
                    continue;
                }
                if (book == NOISE_BOOK) {
                    double energy = 0.0;
                    for (uint32_t bin = start; bin < end; bin++) {
                        spectrum[bin] = next_random(decoder);
                        energy += (double)spectrum[bin] * spectrum[bin];
                    }
                    float scale = energy > 0.0 ? (float)(pow(2.0, 0.25 * factor) / sqrt(energy)) : 0.0f;
                    for (uint32_t bin = start; bin < end; bin++) {
                        spectrum[bin] *= scale;
                    }
                    continue;
                }
                float gain = (float)pow(2.0, 0.25 * (factor - SCALE_OFFSET));
                for (uint32_t bin = start; bin < end; bin++) {
                    int32_t value = decoder->quantized[bin];
                    int32_t magnitude = value < 0 ? -value : value;
                    if (magnitude > MAX_QUANT) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    spectrum[bin] = (value < 0 ? -gain : gain) * decoder->power[magnitude];
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void apply_stereo(const aac_frame_decoder *decoder, const channel_stream *left_stream,
                         const channel_stream *right_stream, uint32_t mask, const uint8_t (*used)[MAX_BANDS],
                         float *left, float *right)
{
    uint32_t band_count = 0U;
    const short *bands = bands_for(decoder, right_stream, &band_count);
    uint32_t stride = right_stream->windows > 1U ? SHORT_LENGTH : 0U;
    uint32_t window = 0U;
    for (uint32_t group = 0U; group < right_stream->groups; group++) {
        for (uint32_t member = 0U; member < right_stream->group_length[group]; member++, window++) {
            for (uint32_t band = 0U; band < right_stream->max_sfb; band++) {
                uint32_t right_book = right_stream->codebooks[group][band];
                uint32_t left_book = left_stream->codebooks[group][band];
                bool selected = mask == 2U || (mask == 1U && used[group][band] != 0U);
                uint32_t start = window * stride + (uint32_t)bands[band];
                uint32_t end = window * stride + (uint32_t)bands[band + 1U];
                if (right_book == INTENSITY_IN_PHASE || right_book == INTENSITY_OUT_OF_PHASE) {
                    float scale = (float)pow(0.5, 0.25 * right_stream->scalefactors[group][band]);
                    if ((right_book == INTENSITY_OUT_OF_PHASE) != (mask == 1U && used[group][band] != 0U)) {
                        scale = -scale;
                    }
                    for (uint32_t bin = start; bin < end; bin++) {
                        right[bin] = left[bin] * scale;
                    }
                    continue;
                }
                if (!selected || right_book == NOISE_BOOK || left_book == NOISE_BOOK) {
                    continue;
                }
                for (uint32_t bin = start; bin < end; bin++) {
                    float middle = left[bin];
                    float side = right[bin];
                    left[bin] = middle + side;
                    right[bin] = middle - side;
                }
            }
        }
    }
}

static void apply_tns(const aac_frame_decoder *decoder, const channel_stream *stream, float *spectrum)
{
    if (!stream->tns) {
        return;
    }
    uint32_t band_count = 0U;
    const short *bands = bands_for(decoder, stream, &band_count);
    uint32_t limit = short_window(stream) ? decoder->tns_short : decoder->tns_long;
    limit = limit < stream->max_sfb ? limit : stream->max_sfb;
    for (uint32_t window = 0U; window < stream->windows; window++) {
        float *values = spectrum + window * (stream->windows > 1U ? SHORT_LENGTH : 0U);
        uint32_t top = band_count;
        for (uint32_t index = 0U; index < stream->tns_filters[window]; index++) {
            const tns_filter *filter = &stream->filters[window][index];
            uint32_t bottom = top > filter->length ? top - filter->length : 0U;
            uint32_t low = bottom < limit ? bottom : limit;
            uint32_t high = top < limit ? top : limit;
            top = bottom;
            if (filter->order == 0U || high <= low) {
                continue;
            }
            int32_t start = bands[low];
            int32_t end = bands[high];
            int32_t step = filter->downward ? -1 : 1;
            int32_t position = filter->downward ? end - 1 : start;
            float history[MAX_TNS_ORDER] = {0};
            for (int32_t count = 0; count < end - start; count++, position += step) {
                float value = values[position];
                for (uint32_t tap = 0U; tap < filter->order; tap++) {
                    value -= filter->lpc[tap + 1U] * history[tap];
                }
                for (uint32_t tap = filter->order - 1U; tap > 0U; tap--) {
                    history[tap] = history[tap - 1U];
                }
                history[0] = value;
                values[position] = value;
            }
        }
    }
}

static void synthesize(aac_frame_decoder *decoder, const channel_stream *stream, const float *spectrum,
                       channel_state *state, float *output)
{
    const float *previous_long = decoder->long_windows[state->previous_shape];
    const float *current_long = decoder->long_windows[stream->window_shape];
    const float *previous_short = decoder->short_windows[state->previous_shape];
    const float *current_short = decoder->short_windows[stream->window_shape];
    float *block = decoder->block;
    if (short_window(stream)) {
        memset(block, 0, sizeof(decoder->block));
        for (uint32_t window = 0U; window < MAX_WINDOWS; window++) {
            sulfur_imdct_native_f32(spectrum + window * SHORT_LENGTH, decoder->transform, SHORT_BLOCK);
            const float *rising = window == 0U ? previous_short : current_short;
            float *target = block + 448U + window * SHORT_LENGTH;
            for (uint32_t n = 0U; n < SHORT_LENGTH; n++) {
                target[n] += decoder->transform[n] * rising[n] * (2.0f / SHORT_BLOCK);
                target[n + SHORT_LENGTH] +=
                    decoder->transform[n + SHORT_LENGTH] * current_short[n + SHORT_LENGTH] * (2.0f / SHORT_BLOCK);
            }
        }
    } else {
        sulfur_imdct_native_f32(spectrum, block, LONG_BLOCK);
        for (uint32_t n = 0U; n < AAC_FRAME_LENGTH; n++) {
            float rising = previous_long[n];
            if (stream->window_sequence == LONG_STOP) {
                rising = n < 448U ? 0.0f : n < 576U ? previous_short[n - 448U] : 1.0f;
            }
            float falling = current_long[n + AAC_FRAME_LENGTH];
            if (stream->window_sequence == LONG_START) {
                falling = n < 448U ? 1.0f : n < 576U ? current_short[n - 448U + SHORT_LENGTH] : 0.0f;
            }
            block[n] *= rising * (2.0f / LONG_BLOCK);
            block[n + AAC_FRAME_LENGTH] *= falling * (2.0f / LONG_BLOCK);
        }
    }
    for (uint32_t n = 0U; n < AAC_FRAME_LENGTH; n++) {
        output[n] = (state->overlap[n] + block[n]) * (1.0f / 32768.0f);
        state->overlap[n] = block[n + AAC_FRAME_LENGTH];
    }
    state->previous_shape = stream->window_shape;
}

static sulfur_status decode_single(aac_frame_decoder *decoder, bit_reader *reader, float *const *planes,
                                   uint32_t plane_count, uint32_t *channel)
{
    read_bits(reader, 4U);
    channel_stream *stream = &decoder->streams[0];
    sulfur_status status = read_channel_stream(decoder, reader, stream, false);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_spectrum(decoder, reader, stream);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reconstruct(decoder, stream, decoder->spectra[0]);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (*channel >= plane_count || *channel >= AAC_MAX_CHANNELS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    apply_tns(decoder, stream, decoder->spectra[0]);
    synthesize(decoder, stream, decoder->spectra[0], &decoder->channels[*channel], planes[*channel]);
    (*channel)++;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_pair(aac_frame_decoder *decoder, bit_reader *reader, float *const *planes,
                                 uint32_t plane_count, uint32_t *channel)
{
    read_bits(reader, 4U);
    channel_stream *left = &decoder->streams[0];
    channel_stream *right = &decoder->streams[1];
    bool common = read_bits(reader, 1U) != 0U;
    uint32_t mask = 0U;
    uint8_t used[MAX_WINDOWS][MAX_BANDS] = {{0}};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (common) {
        status = read_stream_info(decoder, reader, left);
        mask = read_bits(reader, 2U);
        if (mask == 3U) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t group = 0U; status == SULFUR_STATUS_SUCCESS && mask == 1U && group < left->groups; group++) {
            for (uint32_t band = 0U; band < left->max_sfb; band++) {
                used[group][band] = (uint8_t)read_bits(reader, 1U);
            }
        }
        right->window_sequence = left->window_sequence;
        right->window_shape = left->window_shape;
        right->max_sfb = left->max_sfb;
        right->windows = left->windows;
        right->groups = left->groups;
        memcpy(right->group_length, left->group_length, sizeof(left->group_length));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_channel_stream(decoder, reader, left, common);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_spectrum(decoder, reader, left);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reconstruct(decoder, left, decoder->spectra[0]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_channel_stream(decoder, reader, right, common);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = read_spectrum(decoder, reader, right);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reconstruct(decoder, right, decoder->spectra[1]);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (*channel + 1U >= plane_count || *channel + 1U >= AAC_MAX_CHANNELS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (common) {
        apply_stereo(decoder, left, right, mask, (const uint8_t(*)[MAX_BANDS])used, decoder->spectra[0],
                     decoder->spectra[1]);
    }
    apply_tns(decoder, left, decoder->spectra[0]);
    apply_tns(decoder, right, decoder->spectra[1]);
    synthesize(decoder, left, decoder->spectra[0], &decoder->channels[*channel], planes[*channel]);
    synthesize(decoder, right, decoder->spectra[1], &decoder->channels[*channel + 1U], planes[*channel + 1U]);
    *channel += 2U;
    return SULFUR_STATUS_SUCCESS;
}

static void skip_program_config(bit_reader *reader)
{
    read_bits(reader, 10U);
    uint32_t front = read_bits(reader, 4U);
    uint32_t side = read_bits(reader, 4U);
    uint32_t back = read_bits(reader, 4U);
    uint32_t lfe = read_bits(reader, 2U);
    uint32_t data = read_bits(reader, 3U);
    uint32_t coupling = read_bits(reader, 4U);
    for (uint32_t mixdown = 0U; mixdown < 2U; mixdown++) {
        if (read_bits(reader, 1U) != 0U) {
            read_bits(reader, 4U);
        }
    }
    if (read_bits(reader, 1U) != 0U) {
        read_bits(reader, 3U);
    }
    skip_bits(reader, (size_t)(front + side + back) * 5U + (size_t)(lfe + data) * 4U + (size_t)coupling * 5U);
    byte_align(reader);
    skip_bits(reader, (size_t)read_bits(reader, 8U) * 8U);
}

sulfur_status aac_frame_decoder_decode(aac_frame_decoder *decoder, const unsigned char *data, size_t size,
                                       float *const *planes, uint32_t plane_count, uint32_t *channels)
{
    bit_reader reader = {.data = data, .size = size};
    uint32_t channel = 0U;
    *channels = 0U;
    for (;;) {
        uint32_t element = read_bits(&reader, 3U);
        if (reader.overrun) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        switch (element) {
        case ELEMENT_SCE:
        case ELEMENT_LFE:
            status = decode_single(decoder, &reader, planes, plane_count, &channel);
            break;
        case ELEMENT_CPE:
            status = decode_pair(decoder, &reader, planes, plane_count, &channel);
            break;
        case ELEMENT_CCE:
            return SULFUR_STATUS_UNSUPPORTED;
        case ELEMENT_DSE: {
            read_bits(&reader, 4U);
            bool align = read_bits(&reader, 1U) != 0U;
            size_t count = read_bits(&reader, 8U);
            if (count == 255U) {
                count += read_bits(&reader, 8U);
            }
            if (align) {
                byte_align(&reader);
            }
            skip_bits(&reader, count * 8U);
            break;
        }
        case ELEMENT_PCE:
            skip_program_config(&reader);
            break;
        case ELEMENT_FIL: {
            size_t count = read_bits(&reader, 4U);
            if (count == 15U) {
                count += read_bits(&reader, 8U) - 1U;
            }
            skip_bits(&reader, count * 8U);
            break;
        }
        default:
            *channels = channel;
            return SULFUR_STATUS_SUCCESS;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (reader.overrun) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
}
