#ifndef SULFUR_FORMAT_AUDIO_IAMF_H
#define SULFUR_FORMAT_AUDIO_IAMF_H

#include <sulfur/audio.h>
#include <sulfur/format/audio/codec.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SULFUR_IAMF_MAX_LAYERS = 6,
    SULFUR_IAMF_MAX_SUBSTREAMS = 28,
};

typedef enum sulfur_iamf_codec {
    SULFUR_IAMF_CODEC_OPUS = 1,
    SULFUR_IAMF_CODEC_AAC,
    SULFUR_IAMF_CODEC_FLAC,
    SULFUR_IAMF_CODEC_LPCM,
} sulfur_iamf_codec;

typedef enum sulfur_iamf_element_type {
    SULFUR_IAMF_ELEMENT_CHANNEL_BASED = 0,
    SULFUR_IAMF_ELEMENT_SCENE_BASED = 1,
    SULFUR_IAMF_ELEMENT_OBJECT_BASED = 2,
} sulfur_iamf_element_type;

typedef enum sulfur_iamf_ambisonics_mode {
    SULFUR_IAMF_AMBISONICS_MONO = 0,
    SULFUR_IAMF_AMBISONICS_PROJECTION = 1,
} sulfur_iamf_ambisonics_mode;

typedef enum sulfur_iamf_layout_type {
    SULFUR_IAMF_LAYOUT_LOUDSPEAKERS = 2,
    SULFUR_IAMF_LAYOUT_BINAURAL = 3,
} sulfur_iamf_layout_type;

typedef struct sulfur_iamf_codec_configuration {
    uint32_t id;
    sulfur_iamf_codec codec;
    uint32_t samples_per_frame;
    int32_t roll_distance;
    uint32_t sample_rate;
    uint32_t bit_depth;
} sulfur_iamf_codec_configuration;

typedef struct sulfur_iamf_layer {
    uint32_t loudspeaker_layout;
    uint32_t expanded_layout;
    uint32_t substream_count;
    uint32_t coupled_substream_count;
    uint32_t output_gain_flags;
    float output_gain_db;
    bool recon_gain;
} sulfur_iamf_layer;

typedef struct sulfur_iamf_audio_element {
    uint32_t id;
    sulfur_iamf_element_type type;
    uint32_t codec_config_id;
    uint32_t substream_count;
    uint32_t substream_ids[SULFUR_IAMF_MAX_SUBSTREAMS];
    uint32_t layer_count;
    sulfur_iamf_layer layers[SULFUR_IAMF_MAX_LAYERS];
    bool demixing;
    uint32_t default_w;
    sulfur_iamf_ambisonics_mode ambisonics_mode;
    uint32_t ambisonics_channels;
    uint32_t coupled_substream_count;
    uint32_t object_count;
    sulfur_audio_format format;
} sulfur_iamf_audio_element;

typedef struct sulfur_iamf_loudness {
    sulfur_iamf_layout_type layout_type;
    uint32_t sound_system;
    float integrated_lufs;
    float digital_peak_dbfs;
    bool has_true_peak;
    float true_peak_dbtp;
} sulfur_iamf_loudness;

typedef struct sulfur_iamf_mix_element {
    uint32_t audio_element_id;
    uint32_t headphones_rendering_mode;
    uint32_t mix_gain_parameter_id;
    float mix_gain_db;
} sulfur_iamf_mix_element;

typedef struct sulfur_iamf_sub_mix {
    size_t element_count;
    const sulfur_iamf_mix_element *elements;
    uint32_t output_mix_gain_parameter_id;
    float output_mix_gain_db;
    size_t loudness_count;
    const sulfur_iamf_loudness *loudness;
} sulfur_iamf_sub_mix;

typedef struct sulfur_iamf_mix_presentation {
    uint32_t id;
    const char *annotation;
    size_t sub_mix_count;
    const sulfur_iamf_sub_mix *sub_mixes;
} sulfur_iamf_mix_presentation;

typedef struct sulfur_iamf_information {
    uint32_t primary_profile;
    uint32_t additional_profile;
    size_t codec_config_count;
    size_t audio_element_count;
    size_t mix_presentation_count;
    size_t temporal_unit_count;
    uint32_t sample_rate;
    uint64_t frame_count;
} sulfur_iamf_information;

typedef struct sulfur_iamf_document sulfur_iamf_document;

bool sulfur_iamf_recognize(const void *data, size_t size);
sulfur_status sulfur_iamf_document_parse(const void *data, size_t size, sulfur_iamf_document **document);
void sulfur_iamf_document_destroy(sulfur_iamf_document *document);
sulfur_status sulfur_iamf_document_get_information(const sulfur_iamf_document *document, sulfur_iamf_information *info);
sulfur_status sulfur_iamf_document_get_codec_configuration(const sulfur_iamf_document *document, size_t index,
                                                    sulfur_iamf_codec_configuration *config);
sulfur_status sulfur_iamf_document_get_audio_element(const sulfur_iamf_document *document, size_t index,
                                                     sulfur_iamf_audio_element *element);
sulfur_status sulfur_iamf_document_get_mix_presentation(const sulfur_iamf_document *document, size_t index,
                                                        sulfur_iamf_mix_presentation *presentation);

sulfur_status sulfur_iamf_decode_audio_element(const sulfur_iamf_document *document, size_t index,
                                               sulfur_audio_resource **resource);

typedef struct sulfur_iamf_presentation sulfur_iamf_presentation;

sulfur_status sulfur_iamf_layout_for_loudness(const sulfur_iamf_loudness *loudness, sulfur_audio_layout *layout);
sulfur_status sulfur_iamf_select_mix(const sulfur_iamf_document *document, const sulfur_audio_layout *layout,
                                     bool binaural, size_t *mix_index, size_t *loudness_index);
sulfur_status sulfur_iamf_presentation_create(const sulfur_iamf_document *document, size_t mix_index,
                                              sulfur_iamf_presentation **presentation);
void sulfur_iamf_presentation_destroy(sulfur_iamf_presentation *presentation);
sulfur_status sulfur_iamf_presentation_element_count(const sulfur_iamf_presentation *presentation, size_t *count);
sulfur_status sulfur_iamf_presentation_get_element(const sulfur_iamf_presentation *presentation, size_t index,
                                                   sulfur_audio_element **element);
sulfur_status sulfur_iamf_presentation_attach(sulfur_iamf_presentation *presentation,
                                              sulfur_audio_renderer *renderer, uint64_t start_frame);
sulfur_status sulfur_iamf_presentation_detach(sulfur_iamf_presentation *presentation,
                                              sulfur_audio_renderer *renderer);
sulfur_status sulfur_iamf_render(const sulfur_iamf_document *document, size_t mix_index,
                                 const sulfur_audio_layout *layout, bool normalize_loudness,
                                 sulfur_audio_resource **resource);

typedef struct sulfur_iamf_element_description {
    const sulfur_audio_buffer_view *samples;
    sulfur_iamf_element_type type;
    float mix_gain_db;
    const sulfur_audio_standard_layout *layers;
    size_t layer_count;
} sulfur_iamf_element_description;

typedef struct sulfur_iamf_encoder_description {
    sulfur_iamf_codec codec;
    uint32_t samples_per_frame;
    sulfur_audio_encoder_options options;
    const sulfur_iamf_element_description *elements;
    size_t element_count;
    const char *annotation;
    float output_mix_gain_db;
    const sulfur_audio_layout *loudness_layouts;
    size_t loudness_layout_count;
    bool mp4;
} sulfur_iamf_encoder_description;

sulfur_status sulfur_iamf_encode(const sulfur_iamf_encoder_description *desc, void **data, size_t *size);
void sulfur_iamf_free(void *data);

const sulfur_audio_codec *sulfur_audio_iamf_codec(void);

#ifdef __cplusplus
}
#endif

#endif
