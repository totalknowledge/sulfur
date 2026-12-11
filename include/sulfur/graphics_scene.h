#ifndef SULFUR_GRAPHICS_SCENE_H
#define SULFUR_GRAPHICS_SCENE_H

#include <sulfur/graphics_mesh.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_graphics_scene_renderer sulfur_graphics_scene_renderer;

typedef struct sulfur_graphics_scene_camera {
    sulfur_mat4f view;
    sulfur_mat4f projection;
    sulfur_vec3d origin;
    float near_plane;
    float far_plane;
    bool reverse_winding;
} sulfur_graphics_scene_camera;

typedef struct sulfur_graphics_scene_draw {
    sulfur_graphics_scene_camera camera;
    sulfur_graphics_depth_state depth;
    const sulfur_graphics_light *additional_lights;
    size_t additional_light_count;
    const sulfur_graphics_light *fallback_lights;
    size_t fallback_light_count;
    sulfur_graphics_environment *prepared_environment;
    sulfur_graphics_tone_map tone_map;
    uint32_t disabled_maps;
    uint32_t shadow_atlas_size;
    uint32_t mesh_filter;
    bool draw_background;
    bool unlit;
    /* Optional: applies these post-processing settings and grading LUT to the target. NULL keeps the target's. */
    const sulfur_post_process *post_process;
    sulfur_graphics_texture *grading_lut;
} sulfur_graphics_scene_draw;

typedef struct sulfur_graphics_scene_stats {
    uint32_t meshes;
    uint32_t material_variants;
    uint32_t deformers;
    uint32_t visible_occurrences;
    size_t draw_sections;
    size_t resolved_lights;
    size_t unsupported_lights;
    size_t shadow_views;
    uint64_t mesh_uploads, mesh_attribute_updates;
    uint64_t material_updates;
    uint64_t deformation_updates;
    uint64_t light_resolutions;
    uint64_t mesh_device_bytes;
    uint64_t texture_upload_bytes;
    uint32_t textures;
    uint64_t environment_device_bytes;
    uint64_t shadow_device_bytes;
    size_t owned_host_bytes;
} sulfur_graphics_scene_stats;

sulfur_status sulfur_graphics_scene_renderer_create(sulfur_graphics_context *context,
    const sulfur_scene_instance *instance, sulfur_graphics_scene_renderer **renderer);
sulfur_status sulfur_graphics_scene_renderer_prepare(sulfur_graphics_scene_renderer *renderer,
    sulfur_deformation_policy deformation);
sulfur_status sulfur_graphics_scene_renderer_set_mesh_upload_budget(sulfur_graphics_scene_renderer *renderer,
    uint32_t mesh_uploads);
bool sulfur_graphics_scene_renderer_mesh_upload_pending(const sulfur_graphics_scene_renderer *renderer);
sulfur_status sulfur_graphics_scene_renderer_set_mesh_buffers(sulfur_graphics_scene_renderer *renderer,
    uint32_t mesh, const sulfur_graphics_geometry_buffers *buffers);
sulfur_status sulfur_graphics_scene_renderer_set_occurrence_shader(sulfur_graphics_scene_renderer *renderer,
    uint32_t occurrence, uint32_t section, const sulfur_graphics_shader_material *material);
sulfur_status sulfur_graphics_scene_camera_prepare(const sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, sulfur_graphics_scene_camera *camera);
sulfur_status sulfur_graphics_scene_camera_ray(const sulfur_graphics_scene_camera *camera, sulfur_vec2f ndc,
    sulfur_rayd *ray);
sulfur_status sulfur_graphics_scene_renderer_draw(sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_target *target, const sulfur_graphics_scene_draw *draw);
sulfur_status sulfur_graphics_scene_renderer_get_stats(const sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_scene_stats *stats);
sulfur_status sulfur_graphics_scene_renderer_get_mesh_draw_calls(const sulfur_graphics_scene_renderer *renderer,
    size_t *count);
sulfur_status sulfur_graphics_scene_renderer_invalidate_shadows(sulfur_graphics_scene_renderer *renderer);
sulfur_status sulfur_graphics_scene_renderer_destroy(sulfur_graphics_scene_renderer *renderer);

#ifdef __cplusplus
}
#endif

#endif
