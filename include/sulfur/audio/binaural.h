#ifndef SULFUR_AUDIO_BINAURAL_H
#define SULFUR_AUDIO_BINAURAL_H

#include <sulfur/audio/ambisonics.h>
#include <sulfur/audio/hrtf.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SULFUR_AUDIO_BINAURAL_DEFAULT_ORDER = 3,
    SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES = 256,
};

typedef struct sulfur_audio_binaural_description {
    const sulfur_audio_hrtf *hrtf;
    uint32_t order;
} sulfur_audio_binaural_description;

sulfur_status sulfur_audio_renderer_create_binaural(const sulfur_audio_binaural_description *desc, uint32_t sample_rate,
                                                    size_t element_capacity, sulfur_audio_renderer **renderer);
sulfur_status sulfur_audio_renderer_is_binaural(const sulfur_audio_renderer *renderer, bool *binaural);
sulfur_status sulfur_audio_renderer_set_head_orientation(sulfur_audio_renderer *renderer, sulfur_quatd orientation);
sulfur_status sulfur_audio_renderer_get_head_orientation(const sulfur_audio_renderer *renderer,
                                                         sulfur_quatd *orientation);

#ifdef __cplusplus
}
#endif

#endif
