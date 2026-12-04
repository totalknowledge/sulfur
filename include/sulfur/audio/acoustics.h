#ifndef SULFUR_AUDIO_ACOUSTICS_H
#define SULFUR_AUDIO_ACOUSTICS_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SULFUR_AUDIO_ACOUSTIC_BANDS = 6 };

typedef struct sulfur_audio_acoustic_material {
    float absorption[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float scattering[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float transmission[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_audio_acoustic_material;

typedef enum sulfur_audio_acoustic_preset {
    SULFUR_AUDIO_ACOUSTIC_CONCRETE = 1,
    SULFUR_AUDIO_ACOUSTIC_BRICK,
    SULFUR_AUDIO_ACOUSTIC_PLASTER,
    SULFUR_AUDIO_ACOUSTIC_WOOD_FLOOR,
    SULFUR_AUDIO_ACOUSTIC_GLASS,
    SULFUR_AUDIO_ACOUSTIC_CARPET,
    SULFUR_AUDIO_ACOUSTIC_CURTAIN,
    SULFUR_AUDIO_ACOUSTIC_CEILING_TILE,
} sulfur_audio_acoustic_preset;

typedef struct sulfur_audio_acoustic_reflection {
    float specular[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float diffuse[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float transmitted[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_audio_acoustic_reflection;

typedef struct sulfur_audio_acoustic_surface {
    sulfur_audio_acoustic_material material;
    double area;
} sulfur_audio_acoustic_surface;

typedef enum sulfur_audio_reverberation_formula {
    SULFUR_AUDIO_REVERBERATION_SABINE = 1,
    SULFUR_AUDIO_REVERBERATION_EYRING,
} sulfur_audio_reverberation_formula;

typedef struct sulfur_audio_acoustic_medium {
    double speed_of_sound;
    double density;
} sulfur_audio_acoustic_medium;

typedef struct sulfur_audio_acoustic_refraction {
    double refracted_angle;
    double transmitted;
    double reflected;
    bool total_reflection;
} sulfur_audio_acoustic_refraction;

sulfur_status sulfur_audio_acoustic_refract(const sulfur_audio_acoustic_medium *incident,
                                            const sulfur_audio_acoustic_medium *transmitted, double incident_angle,
                                            sulfur_audio_acoustic_refraction *refraction);
sulfur_status sulfur_audio_acoustic_path_difference(sulfur_vec3d source, sulfur_vec3d edge, sulfur_vec3d listener,
                                                    double *difference);
sulfur_status sulfur_audio_acoustic_diffraction(double path_difference, double speed_of_sound,
                                                float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_status sulfur_audio_acoustic_band_frequency(uint32_t band, double *hertz);
sulfur_audio_acoustic_material sulfur_audio_acoustic_material_default(void);
sulfur_status sulfur_audio_acoustic_material_validate(const sulfur_audio_acoustic_material *material);
sulfur_status sulfur_audio_acoustic_material_get_preset(sulfur_audio_acoustic_preset preset,
                                                        sulfur_audio_acoustic_material *material);
sulfur_status sulfur_audio_acoustic_material_from_coefficients(float absorption, float diffuse, float refraction,
                                                               float specular,
                                                               sulfur_audio_acoustic_material *material);
sulfur_status sulfur_audio_acoustic_material_reflect(const sulfur_audio_acoustic_material *material,
                                                     sulfur_audio_acoustic_reflection *reflection);
sulfur_status sulfur_audio_renderer_set_element_bands(sulfur_audio_renderer *renderer,
                                                      const sulfur_audio_element *element,
                                                      const float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_status sulfur_audio_renderer_get_element_bands(const sulfur_audio_renderer *renderer,
                                                      const sulfur_audio_element *element,
                                                      float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_status sulfur_audio_acoustic_reverberation_time(const sulfur_audio_acoustic_surface *surfaces, size_t count,
                                                       double volume, sulfur_audio_reverberation_formula formula,
                                                       double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS]);

#ifdef __cplusplus
}
#endif

#endif
