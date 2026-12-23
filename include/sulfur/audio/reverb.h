#ifndef SULFUR_AUDIO_REVERB_H
#define SULFUR_AUDIO_REVERB_H

#include <sulfur/audio/acoustics.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_reverb sulfur_audio_reverb;

#define SULFUR_AUDIO_MAX_REFLECTION_DELAY_SECONDS 0.128

typedef struct sulfur_audio_reverb_description {
    double decay_seconds[SULFUR_AUDIO_ACOUSTIC_BANDS];
    double pre_delay_seconds;
    double size;
    float wet;
    float dry;
} sulfur_audio_reverb_description;

sulfur_audio_reverb_description sulfur_audio_reverb_description_default(void);
sulfur_status sulfur_audio_reverb_description_from_room(const double decay_seconds[SULFUR_AUDIO_ACOUSTIC_BANDS],
                                                 double volume_cubic_meters, sulfur_audio_reverb_description *desc);
sulfur_status sulfur_audio_reverb_create(const sulfur_audio_reverb_description *desc, uint32_t channel_count,
                                         uint32_t sample_rate, sulfur_audio_reverb **reverb);
void sulfur_audio_reverb_destroy(sulfur_audio_reverb *reverb);
sulfur_status sulfur_audio_reverb_set_description(sulfur_audio_reverb *reverb, const sulfur_audio_reverb_description *desc);
sulfur_status sulfur_audio_reverb_get_description(const sulfur_audio_reverb *reverb, sulfur_audio_reverb_description *desc);
sulfur_status sulfur_audio_reverb_reset(sulfur_audio_reverb *reverb);
sulfur_status sulfur_audio_reverb_process(sulfur_audio_reverb *reverb, const sulfur_audio_buffer_view *buffer);

sulfur_status sulfur_audio_renderer_set_reverb(sulfur_audio_renderer *renderer, const sulfur_audio_reverb_description *desc);
sulfur_status sulfur_audio_renderer_set_element_reflection(sulfur_audio_renderer *renderer,
    const sulfur_audio_element *element, double delay_seconds, float gain);

#ifdef __cplusplus
}
#endif

#endif
