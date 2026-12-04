#ifndef SULFUR_SCENE_ACOUSTICS_H
#define SULFUR_SCENE_ACOUSTICS_H

#include <sulfur/audio/acoustics.h>
#include <sulfur/math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_scene_acoustic_geometry sulfur_scene_acoustic_geometry;

typedef struct sulfur_scene_acoustic_mesh {
    const sulfur_vec3d *positions;
    size_t position_count;
    const uint32_t *indices;
    size_t index_count;
    uint32_t material;
} sulfur_scene_acoustic_mesh;

typedef struct sulfur_scene_acoustic_hit {
    double distance;
    sulfur_vec3d point;
    sulfur_vec3d normal;
    uint32_t material;
    size_t triangle;
} sulfur_scene_acoustic_hit;

typedef struct sulfur_scene_acoustic_room {
    double volume;
    double area;
    size_t surface_count;
} sulfur_scene_acoustic_room;

enum { SULFUR_SCENE_ACOUSTIC_MAX_PROBES = 32 };

typedef struct sulfur_scene_acoustic_occlusion_desc {
    uint32_t probe_count;
    double probe_radius;
    float detour_gain[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_scene_acoustic_occlusion_desc;

typedef struct sulfur_scene_acoustic_occlusion {
    float obstruction;
    float occlusion;
    float transmission[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
} sulfur_scene_acoustic_occlusion;

typedef struct sulfur_scene_acoustic_ray_desc {
    uint32_t ray_count;
    uint32_t max_order;
    double listener_radius;
    double speed_of_sound;
    double bin_seconds;
    size_t bin_count;
} sulfur_scene_acoustic_ray_desc;

sulfur_status sulfur_scene_acoustic_geometry_create(const sulfur_audio_acoustic_material *materials,
                                                    size_t material_count, size_t triangle_capacity,
                                                    sulfur_scene_acoustic_geometry **geometry);
void sulfur_scene_acoustic_geometry_destroy(sulfur_scene_acoustic_geometry *geometry);
sulfur_status sulfur_scene_acoustic_geometry_add_mesh(sulfur_scene_acoustic_geometry *geometry,
                                                      const sulfur_scene_acoustic_mesh *mesh,
                                                      const sulfur_mat4d *transform);
sulfur_status sulfur_scene_acoustic_geometry_clear(sulfur_scene_acoustic_geometry *geometry);
sulfur_status sulfur_scene_acoustic_geometry_triangle_count(const sulfur_scene_acoustic_geometry *geometry,
                                                            size_t *count);
sulfur_status sulfur_scene_acoustic_geometry_trace(const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_vec3d origin, sulfur_vec3d direction, double max_distance,
                                                   sulfur_scene_acoustic_hit *hit, bool *found);
sulfur_status sulfur_scene_acoustic_geometry_transmission(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d from, sulfur_vec3d to,
                                                          float gains[SULFUR_AUDIO_ACOUSTIC_BANDS]);
sulfur_scene_acoustic_occlusion_desc sulfur_scene_acoustic_occlusion_desc_default(void);
sulfur_status sulfur_scene_acoustic_geometry_occlusion(const sulfur_scene_acoustic_geometry *geometry,
                                                       sulfur_vec3d source, sulfur_vec3d listener,
                                                       const sulfur_scene_acoustic_occlusion_desc *desc,
                                                       sulfur_scene_acoustic_occlusion *occlusion);
sulfur_scene_acoustic_ray_desc sulfur_scene_acoustic_ray_desc_default(void);
sulfur_status sulfur_scene_acoustic_geometry_trace_energy(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d source, sulfur_vec3d listener,
                                                          const sulfur_scene_acoustic_ray_desc *desc,
                                                          float *energies);
sulfur_status sulfur_scene_acoustic_geometry_room(const sulfur_scene_acoustic_geometry *geometry,
                                                  sulfur_audio_acoustic_surface *surfaces, size_t surface_capacity,
                                                  sulfur_scene_acoustic_room *room);

#ifdef __cplusplus
}
#endif

#endif
