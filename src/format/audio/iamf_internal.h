#ifndef SULFUR_FORMAT_AUDIO_IAMF_INTERNAL_H
#define SULFUR_FORMAT_AUDIO_IAMF_INTERNAL_H

#include <sulfur/format/audio/iamf.h>

enum {
    IAMF_OBU_CODEC_CONFIG = 0,
    IAMF_OBU_AUDIO_ELEMENT = 1,
    IAMF_OBU_MIX_PRESENTATION = 2,
    IAMF_OBU_PARAMETER_BLOCK = 3,
    IAMF_OBU_TEMPORAL_DELIMITER = 4,
    IAMF_OBU_AUDIO_FRAME = 5,
    IAMF_OBU_AUDIO_FRAME_ID0 = 6,
    IAMF_OBU_AUDIO_FRAME_ID17 = 23,
    IAMF_OBU_METADATA = 24,
    IAMF_OBU_SEQUENCE_HEADER = 31,
    IAMF_PARAMETER_MIX_GAIN = 0,
    IAMF_PARAMETER_DEMIXING = 1,
    IAMF_PARAMETER_RECON_GAIN = 2,
    IAMF_PARAMETER_POLAR = 3,
    IAMF_PARAMETER_CART8 = 4,
    IAMF_PARAMETER_CART16 = 5,
    IAMF_PARAMETER_DUAL_POLAR = 6,
    IAMF_PARAMETER_DUAL_CART8 = 7,
    IAMF_PARAMETER_DUAL_CART16 = 8,
    IAMF_ANIMATION_STEP = 0,
    IAMF_ANIMATION_LINEAR = 1,
    IAMF_ANIMATION_BEZIER = 2,
    IAMF_ANIMATION_INTER_LINEAR = 3,
    IAMF_ANIMATION_INTER_BEZIER = 4,
    IAMF_LAYOUT_EXPANDED = 15,
    IAMF_RECON_CHANNELS = 12,
    IAMF_MAX_CHANNELS = 28,
    IAMF_STRING_MAX = 128,
};

typedef struct iamf_reader {
    const unsigned char *data;
    size_t size;
    size_t position;
    bool overrun;
} iamf_reader;

uint32_t iamf_read_bits(iamf_reader *reader, uint32_t count);
uint64_t iamf_read_leb128(iamf_reader *reader);
int32_t iamf_read_signed(iamf_reader *reader, uint32_t count);
void iamf_read_string(iamf_reader *reader, char *text, size_t capacity);
size_t iamf_reader_byte(const iamf_reader *reader);

typedef struct iamf_writer {
    unsigned char *bytes;
    size_t size;
    size_t capacity;
    uint32_t bits;
    uint32_t pending;
    bool failed;
} iamf_writer;

void iamf_write_bits(iamf_writer *writer, uint32_t value, uint32_t count);
void iamf_write_leb128(iamf_writer *writer, uint64_t value);
void iamf_write_bytes(iamf_writer *writer, const void *bytes, size_t size);
void iamf_write_string(iamf_writer *writer, const char *text);
void iamf_write_obu(iamf_writer *writer, uint32_t type, const iamf_writer *payload);

typedef struct iamf_parameter_definition {
    uint32_t id;
    uint32_t type;
    uint32_t rate;
    uint32_t mode;
    uint32_t duration;
    uint32_t constant_duration;
    uint32_t subblock_count;
    uint32_t *subblock_durations;
    uint32_t element_index;
    uint64_t next_start;
    float default_position[2][3];
    float previous_position[2][3];
} iamf_parameter_definition;

typedef struct iamf_animation {
    uint32_t type;
    float start;
    float end;
    float control;
    float control_time;
} iamf_animation;

typedef struct iamf_position_segment {
    uint64_t start, end;
    iamf_animation axes[2][3];
} iamf_position_segment;

typedef struct iamf_parameter_segment {
    uint32_t parameter_id;
    uint64_t start;
    uint32_t duration;
    union {
        iamf_animation gain;
        uint32_t dmixp_mode;
        struct {
            uint8_t recon[SULFUR_IAMF_MAX_LAYERS][IAMF_RECON_CHANNELS];
            uint16_t recon_flags[SULFUR_IAMF_MAX_LAYERS];
        };
        iamf_position_segment position;
    };
} iamf_parameter_segment;

typedef struct iamf_frame {
    size_t offset;
    size_t size;
    uint32_t trim_start;
    uint32_t trim_end;
} iamf_frame;

typedef struct iamf_substream {
    uint32_t id;
    iamf_frame *frames;
    size_t count;
    size_t capacity;
} iamf_substream;

typedef struct iamf_codec_entry {
    sulfur_iamf_codec_configuration config;
    const unsigned char *decoder_config;
    size_t decoder_config_size;
} iamf_codec_entry;

typedef struct iamf_element_entry {
    sulfur_iamf_audio_element element;
    uint8_t channel_mapping[SULFUR_AUDIO_MAX_CHANNELS];
    float *demixing_matrix;
    uint32_t demixing_id;
    uint32_t recon_gain_id;
    bool has_recon_gain;
} iamf_element_entry;

typedef struct iamf_rendering_config {
    float gain_offset_db;
    uint32_t position_id;
    bool has_position;
} iamf_rendering_config;

typedef struct iamf_mix_entry {
    sulfur_iamf_mix_presentation presentation;
    char annotation[IAMF_STRING_MAX];
    sulfur_iamf_sub_mix *sub_mixes;
    iamf_rendering_config **rendering;
} iamf_mix_entry;

struct sulfur_iamf_document {
    unsigned char *data;
    size_t size;
    uint32_t primary_profile;
    uint32_t additional_profile;
    iamf_codec_entry *codecs;
    size_t codec_count;
    iamf_element_entry *elements;
    size_t element_count;
    iamf_mix_entry *mixes;
    size_t mix_count;
    iamf_parameter_definition *parameters;
    size_t parameter_count;
    iamf_parameter_segment *segments;
    size_t segment_count;
    size_t segment_capacity;
    iamf_substream *substreams;
    size_t substream_count;
    size_t temporal_units;
};

const iamf_codec_entry *iamf_find_codec(const sulfur_iamf_document *document, uint32_t id);
const iamf_parameter_definition *iamf_find_parameter(const sulfur_iamf_document *document, uint32_t id);
const iamf_substream *iamf_find_substream(const sulfur_iamf_document *document, uint32_t id);
bool iamf_layout_channels(uint32_t layout, uint32_t expanded, sulfur_audio_format *format);
uint32_t iamf_substream_order(const sulfur_audio_format *format, uint32_t coupled, uint32_t *order);
sulfur_status iamf_element_format(const iamf_element_entry *entry, uint32_t sample_rate, sulfur_audio_format *format);
uint32_t iamf_parameter_rate(const sulfur_iamf_document *document, const iamf_parameter_definition *definition);
bool iamf_polar_parameter(uint32_t type);
void iamf_evaluate_position_axes(const iamf_animation axes[3], double fraction, float values[3]);
void iamf_fill_gains(const sulfur_iamf_document *document, uint32_t parameter_id, float fallback_db, uint64_t frame,
                     size_t count, uint32_t sample_rate, float *gains);

typedef enum iamf_symbol {
    IAMF_MONO,
    IAMF_L2,
    IAMF_R2,
    IAMF_C,
    IAMF_L3,
    IAMF_R3,
    IAMF_L5,
    IAMF_R5,
    IAMF_LS5,
    IAMF_RS5,
    IAMF_LSS7,
    IAMF_RSS7,
    IAMF_LRS7,
    IAMF_RRS7,
    IAMF_LTF2,
    IAMF_RTF2,
    IAMF_LTF3,
    IAMF_RTF3,
    IAMF_LTF4,
    IAMF_RTF4,
    IAMF_LTB4,
    IAMF_RTB4,
    IAMF_LFE,
    IAMF_SYMBOL_COUNT,
} iamf_symbol;

typedef struct iamf_demix {
    float alpha;
    float beta;
    float gamma;
    float delta;
    int32_t w_offset;
} iamf_demix;

extern const iamf_demix iamf_demix_modes[8];
extern const float iamf_w_table[11];

bool iamf_layout_shape(uint32_t layout, uint32_t *surround, uint32_t *lfe, uint32_t *height);
bool iamf_scalable_layout(uint32_t layout);
sulfur_status iamf_layer_symbols(const sulfur_iamf_audio_element *element, uint32_t layer, iamf_symbol *symbols,
                                 uint32_t *count, uint32_t *pairs);
sulfur_status iamf_output_symbols(const sulfur_iamf_audio_element *element, iamf_symbol *symbols);

#endif
