#ifndef SULFUR_SCENE_ACOUSTICS_H
#define SULFUR_SCENE_ACOUSTICS_H

#include <sulfur/audio/acoustics.h>
#include <sulfur/audio/reverb.h>
#include <sulfur/math.h>
#include <sulfur/scene.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_scene_acoustic_geometry sulfur_scene_acoustic_geometry;

typedef struct sulfur_scene_acoustic_hit {
    double distance;
    sulfur_vec3d point;
    sulfur_vec3d normal;
    uint32_t occurrence;
    uint32_t material;
    sulfur_audio_acoustic_material acoustic;
} sulfur_scene_acoustic_hit;

typedef struct sulfur_scene_acoustic_room {
    double volume;
    double area;
    size_t surface_count;
} sulfur_scene_acoustic_room;

enum { SULFUR_SCENE_ACOUSTIC_MAX_PROBES = 32 };

typedef struct sulfur_scene_acoustic_occlusion_description {
    uint32_t probe_count;
    double probe_radius;
    float detour_gain[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_scene_acoustic_occlusion_description;

typedef struct sulfur_scene_acoustic_occlusion {
    float obstruction;
    float occlusion;
    float transmission[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_scene_acoustic_occlusion;

typedef struct sulfur_scene_acoustic_ray_description {
    uint32_t ray_count;
    uint32_t max_order;
    double listener_radius;
    double speed_of_sound;
    double bin_seconds;
    size_t bin_count;
} sulfur_scene_acoustic_ray_description;

typedef struct sulfur_scene_acoustic_zone {
    uint32_t occurrence;
    sulfur_sdf_primitived shape;
    double fade;
    int32_t priority;
    float transmission[SULFUR_AUDIO_ACOUSTIC_BANDS];
    sulfur_audio_reverb_description reverb;
} sulfur_scene_acoustic_zone;

typedef struct sulfur_scene_acoustic_zones sulfur_scene_acoustic_zones;

sulfur_status sulfur_scene_acoustic_geometry_create(const sulfur_scene_instance *instance,
                                                    const sulfur_audio_acoustic_material *fallback,
                                                    sulfur_scene_acoustic_geometry **geometry);
void sulfur_scene_acoustic_geometry_destroy(sulfur_scene_acoustic_geometry *geometry);
sulfur_status sulfur_scene_acoustic_geometry_set_material(sulfur_scene_acoustic_geometry *geometry, uint32_t material,
                                                          const sulfur_audio_acoustic_material *acoustic);
sulfur_status sulfur_scene_acoustic_geometry_set_definition_material(sulfur_scene_acoustic_geometry *geometry,
    uint32_t definition, const sulfur_audio_acoustic_material *acoustic);
sulfur_status sulfur_scene_acoustic_geometry_get_material(const sulfur_scene_acoustic_geometry *geometry,
                                                          uint32_t material,
                                                          sulfur_audio_acoustic_material *acoustic);
sulfur_status sulfur_scene_acoustic_geometry_trace(const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_vec3d origin, sulfur_vec3d direction, double max_distance,
                                                   sulfur_scene_acoustic_hit *hit, bool *found);
sulfur_status sulfur_scene_acoustic_geometry_transmission(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d from, sulfur_vec3d to,
                                                          float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_scene_acoustic_occlusion_description sulfur_scene_acoustic_occlusion_description_default(void);
sulfur_status sulfur_scene_acoustic_geometry_occlusion(const sulfur_scene_acoustic_geometry *geometry,
                                                       sulfur_vec3d source, sulfur_vec3d listener,
                                                       const sulfur_scene_acoustic_occlusion_description *desc,
                                                       sulfur_scene_acoustic_occlusion *occlusion);
sulfur_scene_acoustic_ray_description sulfur_scene_acoustic_ray_description_default(void);
sulfur_status sulfur_scene_acoustic_geometry_trace_energy(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d source, sulfur_vec3d listener,
                                                          const sulfur_scene_acoustic_ray_description *desc,
                                                          float *energies);
sulfur_status sulfur_scene_acoustic_geometry_trace_energy_accelerated(const sulfur_scene_acoustic_geometry *geometry,
                                                                     const sulfur_math_executor *executor,
                                                                     sulfur_vec3d source, sulfur_vec3d listener,
                                                                     const sulfur_scene_acoustic_ray_description *desc,
                                                                     float *energies);
sulfur_status sulfur_scene_acoustic_geometry_trace_reflections(const sulfur_scene_acoustic_geometry *geometry,
    sulfur_vec3d source, sulfur_vec3d listener, const sulfur_scene_acoustic_ray_description *desc, float *energies);
sulfur_status sulfur_scene_acoustic_geometry_room(const sulfur_scene_acoustic_geometry *geometry,
                                                  sulfur_audio_acoustic_surface *surfaces, size_t surface_capacity,
                                                  sulfur_scene_acoustic_room *room);
sulfur_status sulfur_scene_acoustic_geometry_room_within(const sulfur_scene_acoustic_geometry *geometry,
                                                         uint32_t occurrence, const sulfur_sdf_primitived *shape,
                                                         sulfur_audio_acoustic_surface *surfaces,
                                                         size_t surface_capacity, sulfur_scene_acoustic_room *room);

sulfur_scene_acoustic_zone sulfur_scene_acoustic_zone_default(void);
sulfur_status sulfur_scene_acoustic_zones_create(const sulfur_scene_instance *instance, uint32_t capacity,
                                                 sulfur_scene_acoustic_zones **zones);
void sulfur_scene_acoustic_zones_destroy(sulfur_scene_acoustic_zones *zones);
sulfur_status sulfur_scene_acoustic_zones_add(sulfur_scene_acoustic_zones *zones,
                                              const sulfur_scene_acoustic_zone *zone, uint32_t *index);
sulfur_status sulfur_scene_acoustic_zones_set(sulfur_scene_acoustic_zones *zones, uint32_t index,
                                              const sulfur_scene_acoustic_zone *zone);
sulfur_status sulfur_scene_acoustic_zones_get(const sulfur_scene_acoustic_zones *zones, uint32_t index,
                                              sulfur_scene_acoustic_zone *zone);
sulfur_status sulfur_scene_acoustic_zones_remove(sulfur_scene_acoustic_zones *zones, uint32_t index);
sulfur_status sulfur_scene_acoustic_zones_weights(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d point,
                                                  float *weights, uint32_t weight_count, float *outside);
sulfur_status sulfur_scene_acoustic_zones_reverb(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d point,
                                                 const sulfur_audio_reverb_description *outside,
                                                 sulfur_audio_reverb_description *desc);
sulfur_status sulfur_scene_acoustic_zones_transmission(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d source,
                                                       sulfur_vec3d listener,
                                                       float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_status sulfur_scene_acoustic_zones_estimate(sulfur_scene_acoustic_zones *zones, uint32_t index,
                                                   const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_audio_reverberation_formula formula);

#ifdef __cplusplus
}
#endif

#endif
