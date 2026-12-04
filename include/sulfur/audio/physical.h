#ifndef SULFUR_AUDIO_PHYSICAL_H
#define SULFUR_AUDIO_PHYSICAL_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SULFUR_AUDIO_PHYSICAL_MAX_MODES = 32 };

typedef struct sulfur_audio_elastic_material {
    double youngs_modulus;
    double density;
    double poisson_ratio;
    double loss_factor;
} sulfur_audio_elastic_material;

typedef enum sulfur_audio_elastic_preset {
    SULFUR_AUDIO_ELASTIC_STEEL = 1,
    SULFUR_AUDIO_ELASTIC_ALUMINIUM,
    SULFUR_AUDIO_ELASTIC_GLASS,
    SULFUR_AUDIO_ELASTIC_OAK,
    SULFUR_AUDIO_ELASTIC_CONCRETE,
    SULFUR_AUDIO_ELASTIC_RUBBER,
} sulfur_audio_elastic_preset;

typedef struct sulfur_audio_physical_mode {
    double frequency;
    double decay_seconds;
    float amplitude;
} sulfur_audio_physical_mode;

typedef struct sulfur_audio_physical_body {
    sulfur_audio_physical_mode modes[SULFUR_AUDIO_PHYSICAL_MAX_MODES];
    uint32_t mode_count;
} sulfur_audio_physical_body;

typedef struct sulfur_audio_physical_impact {
    double speed;
    double contact_seconds;
    float gain;
} sulfur_audio_physical_impact;

typedef struct sulfur_audio_physical_scrape {
    double speed;
    double roughness_meters;
    double seconds;
    float gain;
} sulfur_audio_physical_scrape;

typedef struct sulfur_audio_physical_synth sulfur_audio_physical_synth;

sulfur_status sulfur_audio_elastic_material_get_preset(sulfur_audio_elastic_preset preset,
                                                       sulfur_audio_elastic_material *material);
sulfur_status sulfur_audio_elastic_contact_seconds(const sulfur_audio_elastic_material *body,
                                                   const sulfur_audio_elastic_material *striker, double striker_mass,
                                                   double striker_radius, double speed, double *seconds);
sulfur_status sulfur_audio_physical_body_validate(const sulfur_audio_physical_body *body);
sulfur_status sulfur_audio_physical_body_from_bar(const sulfur_audio_elastic_material *material, double length,
                                                  double thickness, uint32_t mode_count,
                                                  sulfur_audio_physical_body *body);
sulfur_status sulfur_audio_physical_body_from_plate(const sulfur_audio_elastic_material *material, double width,
                                                    double depth, double thickness, uint32_t mode_count,
                                                    sulfur_audio_physical_body *body);

sulfur_status sulfur_audio_physical_synth_create(const sulfur_audio_format *format, size_t voice_count,
                                                 size_t event_capacity, sulfur_audio_physical_synth **synth);
void sulfur_audio_physical_synth_destroy(sulfur_audio_physical_synth *synth);
sulfur_status sulfur_audio_physical_synth_reset(sulfur_audio_physical_synth *synth);
sulfur_status sulfur_audio_physical_synth_strike(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_physical_body *body,
                                                 const sulfur_audio_physical_impact *impact);
sulfur_status sulfur_audio_physical_synth_scrape(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_physical_body *body,
                                                 const sulfur_audio_physical_scrape *scrape);
sulfur_status sulfur_audio_physical_synth_render(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_physical_synth_generate(void *synth, uint64_t frame,
                                                   const sulfur_audio_buffer_view *destination,
                                                   size_t *frames_generated);
sulfur_status sulfur_audio_physical_synth_active_voices(const sulfur_audio_physical_synth *synth, size_t *count);

#ifdef __cplusplus
}
#endif

#endif
