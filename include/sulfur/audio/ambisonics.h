#ifndef SULFUR_AUDIO_AMBISONICS_H
#define SULFUR_AUDIO_AMBISONICS_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SULFUR_AUDIO_AMBISONICS_MAX_ORDER = 7,
    SULFUR_AUDIO_AMBISONICS_ROTATION_COEFFICIENTS = 680,
};

typedef enum sulfur_audio_ambisonics_normalization {
    SULFUR_AUDIO_AMBISONICS_SN3D = 1,
    SULFUR_AUDIO_AMBISONICS_N3D,
} sulfur_audio_ambisonics_normalization;

typedef struct sulfur_audio_ambisonics_rotation {
    uint32_t order;
    float coefficients[SULFUR_AUDIO_AMBISONICS_ROTATION_COEFFICIENTS];
} sulfur_audio_ambisonics_rotation;

sulfur_status sulfur_audio_ambisonics_channel_count(uint32_t order, uint32_t *channel_count);
sulfur_status sulfur_audio_ambisonics_order_from_channels(uint32_t channel_count, uint32_t *order);
sulfur_status sulfur_audio_ambisonics_component(uint32_t channel, uint32_t *order, int32_t *degree);
sulfur_status sulfur_audio_ambisonics_encode(uint32_t order, sulfur_audio_ambisonics_normalization normalization,
                                             double azimuth_degrees, double elevation_degrees,
                                             float coefficients[SULFUR_AUDIO_MAX_CHANNELS]);
sulfur_status sulfur_audio_ambisonics_normalization_gain(uint32_t channel,
                                                         sulfur_audio_ambisonics_normalization from,
                                                         sulfur_audio_ambisonics_normalization to, float *gain);
sulfur_status sulfur_audio_ambisonics_rotation_create(uint32_t order, sulfur_quatd orientation,
                                                      sulfur_audio_ambisonics_rotation *rotation);
sulfur_status sulfur_audio_ambisonics_rotate(const sulfur_audio_ambisonics_rotation *rotation,
                                             const float input[SULFUR_AUDIO_MAX_CHANNELS],
                                             float output[SULFUR_AUDIO_MAX_CHANNELS]);
sulfur_status sulfur_audio_ambisonics_rotate_view(const sulfur_audio_ambisonics_rotation *rotation,
                                                  const sulfur_audio_buffer_view *field);
sulfur_status sulfur_audio_ambisonics_decoder_matrix(const sulfur_audio_layout *layout, uint32_t order,
                                                     float *matrix, size_t matrix_count);

sulfur_status sulfur_audio_element_create_scene_based(sulfur_audio_sound *sound,
                                                      sulfur_audio_ambisonics_normalization normalization,
                                                      sulfur_audio_element **element);
sulfur_status sulfur_audio_element_get_ambisonics(const sulfur_audio_element *element, uint32_t *order,
                                                  sulfur_audio_ambisonics_normalization *normalization);
sulfur_status sulfur_audio_element_set_orientation(sulfur_audio_element *element, sulfur_quatd orientation);
sulfur_status sulfur_audio_element_get_orientation(const sulfur_audio_element *element, sulfur_quatd *orientation);

#ifdef __cplusplus
}
#endif

#endif
