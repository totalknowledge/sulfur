#ifndef SULFUR_AUDIO_HRTF_H
#define SULFUR_AUDIO_HRTF_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SULFUR_AUDIO_HRIR_MAX_FRAMES = 4096,
};

typedef struct sulfur_audio_hrtf sulfur_audio_hrtf;

typedef struct sulfur_audio_hrir_set_description {
    uint32_t sample_rate;
    uint32_t measurement_count;
    uint32_t response_frames;
    const sulfur_audio_polar *directions;
    const float *left;
    const float *right;
} sulfur_audio_hrir_set_description;

typedef struct sulfur_audio_spherical_head {
    double head_radius_meters;
    double speed_of_sound;
    double ear_azimuth_degrees;
    double minimum_shadow;
    double shadow_angle_degrees;
    bool pinna_echoes;
} sulfur_audio_spherical_head;

typedef struct sulfur_audio_hrtf_information {
    uint32_t sample_rate;
    uint32_t measurement_count;
    uint32_t response_frames;
} sulfur_audio_hrtf_information;

sulfur_audio_spherical_head sulfur_audio_spherical_head_default(void);
sulfur_status sulfur_audio_hrtf_create(const sulfur_audio_hrir_set_description *desc, sulfur_audio_hrtf **hrtf);
sulfur_status sulfur_audio_hrtf_create_spherical_head(const sulfur_audio_spherical_head *head, uint32_t sample_rate,
                                                      sulfur_audio_hrtf **hrtf);
void sulfur_audio_hrtf_destroy(sulfur_audio_hrtf *hrtf);
sulfur_status sulfur_audio_hrtf_get_information(const sulfur_audio_hrtf *hrtf, sulfur_audio_hrtf_information *info);
sulfur_status sulfur_audio_hrtf_get_measurement(const sulfur_audio_hrtf *hrtf, uint32_t index,
                                                sulfur_audio_polar *direction, const float **left,
                                                const float **right);
sulfur_status sulfur_audio_hrtf_interpolate(const sulfur_audio_hrtf *hrtf, double azimuth_degrees,
                                            double elevation_degrees, float *left, float *right, size_t frames);

#ifdef __cplusplus
}
#endif

#endif
