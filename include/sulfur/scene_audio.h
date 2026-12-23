#ifndef SULFUR_SCENE_AUDIO_H
#define SULFUR_SCENE_AUDIO_H

#include <sulfur/audio.h>
#include <sulfur/scene.h>
#include <sulfur/scene_acoustics.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_scene_audio_emitter {
    sulfur_vec3d location;
    sulfur_vec3d direction;
    double min_front;
    double min_back;
    double max_front;
    double max_back;
    float gain;
    bool spatialize;
    sulfur_audio_spatial_profile profile;
} sulfur_scene_audio_emitter;

typedef struct sulfur_scene_audio sulfur_scene_audio;

sulfur_scene_audio_emitter sulfur_scene_audio_emitter_default(void);
sulfur_status sulfur_scene_audio_create(const sulfur_scene_instance *instance, sulfur_audio_renderer *renderer,
                                        size_t emitter_capacity, sulfur_scene_audio **bridge);
void sulfur_scene_audio_destroy(sulfur_scene_audio *bridge);
sulfur_status sulfur_scene_audio_attach(sulfur_scene_audio *bridge, uint32_t occurrence, sulfur_audio_element *element,
                                        const sulfur_scene_audio_emitter *emitter);
sulfur_status sulfur_scene_audio_detach(sulfur_scene_audio *bridge, sulfur_audio_element *element);
sulfur_status sulfur_scene_audio_set_emitter(sulfur_scene_audio *bridge, sulfur_audio_element *element,
                                             const sulfur_scene_audio_emitter *emitter);
sulfur_status sulfur_scene_audio_emitter_count(const sulfur_scene_audio *bridge, size_t *count);
sulfur_status sulfur_scene_audio_emitter_spatial(const sulfur_scene_audio *bridge, uint32_t occurrence,
                                                 const sulfur_scene_audio_emitter *emitter,
                                                 sulfur_audio_sound_spatial *spatial, bool *visible);
sulfur_status sulfur_scene_audio_update(sulfur_scene_audio *bridge, const sulfur_audio_listener *listener);
sulfur_status sulfur_scene_audio_set_acoustics(sulfur_scene_audio *bridge,
                                               const sulfur_scene_acoustic_geometry *geometry,
                                               const sulfur_scene_acoustic_occlusion_description *desc);
sulfur_status sulfur_scene_audio_set_reflections(sulfur_scene_audio *bridge, bool enabled);
sulfur_status sulfur_scene_audio_set_zones(sulfur_scene_audio *bridge, const sulfur_scene_acoustic_zones *zones);
sulfur_status sulfur_scene_audio_set_loudspeaker_distance(sulfur_scene_audio *bridge, double meters);
sulfur_status sulfur_scene_audio_listener(const sulfur_scene_audio *bridge, const sulfur_scene_camera_pose *pose,
                                          sulfur_audio_listener *listener);
sulfur_status sulfur_scene_audio_occurrence_listener(const sulfur_scene_audio *bridge, uint32_t occurrence,
    sulfur_audio_listener *listener);

#ifdef __cplusplus
}
#endif

#endif
