#ifndef SULFUR_FORMAT_AUDIO_AAC_INTERNAL_H
#define SULFUR_FORMAT_AUDIO_AAC_INTERNAL_H

#include <sulfur/audio.h>

enum { AAC_FRAME_LENGTH = 1024, AAC_MAX_CHANNELS = 48 };

typedef struct aac_config {
    uint32_t object_type;
    uint32_t sample_rate_index;
    uint32_t sample_rate;
    uint32_t channel_configuration;
} aac_config;

typedef struct aac_frame_decoder aac_frame_decoder;

sulfur_status aac_parse_audio_specific_config(const unsigned char *data, size_t size, aac_config *config);
sulfur_status aac_parse_decoder_config_descriptor(const unsigned char *data, size_t size, aac_config *config);
uint32_t aac_sample_rate_index(uint32_t sample_rate);
bool aac_configuration_channels(uint32_t configuration, sulfur_audio_format *format);

sulfur_status aac_frame_decoder_create(const aac_config *config, aac_frame_decoder **decoder);
void aac_frame_decoder_destroy(aac_frame_decoder *decoder);
void aac_frame_decoder_reset(aac_frame_decoder *decoder);
sulfur_status aac_frame_decoder_decode(aac_frame_decoder *decoder, const unsigned char *data, size_t size,
                                       float *const *planes, uint32_t plane_count, uint32_t *channels);

#endif
