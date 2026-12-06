#ifndef SULFUR_GRAPHICS_MESH_H
#define SULFUR_GRAPHICS_MESH_H

#include <sulfur/animation.h>
#include <sulfur/mesh.h>
#include <sulfur/graphics.h>
#include <sulfur/compute.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_graphics_mesh sulfur_graphics_mesh;
typedef struct sulfur_graphics_mesh_deformer sulfur_graphics_mesh_deformer;

typedef enum sulfur_deformation_policy {
    SULFUR_DEFORMATION_AUTO,
    SULFUR_DEFORMATION_CPU,
    SULFUR_DEFORMATION_VULKAN,
} sulfur_deformation_policy;

typedef enum sulfur_graphics_mesh_map_group {
    SULFUR_GRAPHICS_MESH_MAP_COLORS = 1U,
    SULFUR_GRAPHICS_MESH_MAP_OPACITY = 2U,
    SULFUR_GRAPHICS_MESH_MAP_NORMALS = 4U,
    SULFUR_GRAPHICS_MESH_MAP_SURFACE = 8U,
    SULFUR_GRAPHICS_MESH_MAP_REFLECTION = 16U,
    SULFUR_GRAPHICS_MESH_MAP_ALL = 31U,
} sulfur_graphics_mesh_map_group;

typedef struct sulfur_graphics_mesh_draw {
    sulfur_mat4f model;
    sulfur_mat4f view;
    sulfur_mat4f projection;
    sulfur_graphics_depth_state depth;
    const sulfur_graphics_light *lights;
    size_t light_count;
    bool unlit;
    float exposure_ev;
    sulfur_graphics_tone_map tone_map;
    const sulfur_graphics_lighting *lighting;
    bool ignore_shadows;
    const sulfur_graphics_mesh_deformer *deformer;
    uint32_t disabled_maps;
    float line_width;
} sulfur_graphics_mesh_draw;

/* Uploads an indexed mesh and its images. The CPU asset may be destroyed after
 * this call returns. All sections share one vertex and one index buffer. */
sulfur_status sulfur_graphics_mesh_create(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh **mesh);
sulfur_status sulfur_graphics_mesh_create_from_primitive(sulfur_graphics_context *context,
    const sulfur_primitive_mesh *primitive, sulfur_graphics_mesh **mesh);
sulfur_status sulfur_graphics_mesh_create_with_shared_images(sulfur_graphics_mesh *owner, const sulfur_mesh_asset *asset,
    sulfur_graphics_mesh **mesh);
sulfur_status sulfur_graphics_mesh_create_material_variant(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const uint32_t *section_materials, uint32_t section_count, sulfur_graphics_mesh **variant);
sulfur_status sulfur_graphics_draw_mesh(sulfur_graphics_target *target,
    const sulfur_graphics_mesh *mesh, const sulfur_graphics_mesh_draw *draw);
sulfur_status sulfur_graphics_draw_mesh_instances(sulfur_graphics_target *target, const sulfur_graphics_mesh *mesh,
    const sulfur_graphics_mesh_draw *draw, const sulfur_mat4f *models, uint32_t count);
/* The caller supplies an uploaded mesh or material variant for this
 * occurrence. The draw uses its effective visibility and relative transform. */
sulfur_status sulfur_graphics_draw_scene_mesh(sulfur_graphics_target *target,
    const sulfur_graphics_mesh *mesh, const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_vec3d origin, const sulfur_graphics_mesh_draw *draw);
/* Resolve evaluated Scene lights in the same coordinate space as mesh draws.
 * A disabled result represents a hidden or inapplicable occurrence. */
sulfur_status sulfur_graphics_scene_light_prepare(const sulfur_scene_instance *instance,
    uint32_t occurrence, uint32_t recipient, sulfur_vec3d origin, sulfur_graphics_light *light);
sulfur_status sulfur_graphics_scene_lights(const sulfur_scene_instance *instance, uint32_t recipient,
    sulfur_vec3d origin, sulfur_graphics_light *lights, size_t capacity, size_t *count, size_t *unsupported);
typedef struct sulfur_graphics_scene_light_cache {
    sulfur_graphics_light *lights;
    size_t capacity;
    size_t count, unsupported;
    const sulfur_scene_instance *instance;
    sulfur_graphics_light *prepared;
    size_t prepared_capacity;
    sulfur_vec3d origin;
    uint64_t revision;
    uint32_t recipient;
} sulfur_graphics_scene_light_cache;

sulfur_status sulfur_graphics_scene_lights_update(const sulfur_scene_instance *instance, uint32_t recipient,
    sulfur_vec3d origin, sulfur_graphics_scene_light_cache *cache);
sulfur_status sulfur_graphics_scene_environment_create(sulfur_graphics_context *context,
    const sulfur_scene_instance *instance, sulfur_graphics_environment **environment);
sulfur_status sulfur_graphics_scene_environment_replace(const sulfur_scene_instance *instance,
    sulfur_graphics_environment *environment);
sulfur_status sulfur_graphics_scene_environment_lighting(const sulfur_scene_instance *instance,
    sulfur_graphics_environment *environment, sulfur_graphics_lighting *lighting);
/* Returns an owned variant, or NULL if the original section bindings match. */
sulfur_status sulfur_graphics_mesh_create_occurrence_variant(sulfur_graphics_mesh *mesh,
    const sulfur_scene_instance *instance, uint32_t occurrence, sulfur_graphics_mesh **variant);
sulfur_status sulfur_graphics_mesh_update_occurrence_variant(sulfur_graphics_mesh *variant,
    const sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_graphics_mesh_get_material(const sulfur_graphics_mesh *mesh, uint32_t section,
    sulfur_graphics_lit_material *material);
sulfur_status sulfur_graphics_mesh_set_section_shader(sulfur_graphics_mesh *mesh, uint32_t section,
    const sulfur_graphics_shader_material *material);
sulfur_status sulfur_graphics_mesh_deformer_create(sulfur_graphics_mesh *mesh,
    const sulfur_scene_mesh *source, uint32_t gpu_vertex_threshold, sulfur_graphics_mesh_deformer **deformer);
sulfur_status sulfur_graphics_mesh_deformer_update(sulfur_graphics_mesh_deformer *deformer,
    const sulfur_scene_instance *instance, uint32_t node, sulfur_deformation_policy policy,
    sulfur_compute_timing *timing);
sulfur_status sulfur_graphics_mesh_deformer_get_vertices(const sulfur_graphics_mesh_deformer *deformer,
    sulfur_buffer **buffer, uint32_t *stride);
sulfur_status sulfur_graphics_mesh_deformer_get_tangents(const sulfur_graphics_mesh_deformer *deformer,
    sulfur_buffer **buffer);
sulfur_status sulfur_graphics_mesh_deformer_destroy(sulfur_graphics_mesh_deformer *deformer);
sulfur_status sulfur_graphics_mesh_shadow_casters(const sulfur_graphics_mesh *mesh,
    sulfur_mat4f model, sulfur_graphics_depth_state depth,
    sulfur_graphics_shadow_caster *casters, size_t capacity, size_t *count);
/* Reports actual Vulkan buffer and image allocations owned by this mesh. */
sulfur_status sulfur_graphics_mesh_get_allocation(const sulfur_graphics_mesh *mesh,
    uint64_t *bytes);
/* Returns RESOURCE_BUSY while an active frame or retained pane uses the mesh. */
sulfur_status sulfur_graphics_mesh_destroy(sulfur_graphics_mesh *mesh);

#ifdef __cplusplus
}
#endif

#endif
