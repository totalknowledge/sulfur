#ifndef SULFUR_GRAPHICS_MESH_INTERNAL_H
#define SULFUR_GRAPHICS_MESH_INTERNAL_H

#include <math.h>
#include <sulfur/graphics_mesh.h>

#include "graphics/graphics_internal.h"

typedef struct graphics_mesh_section {
    sulfur_graphics_lit_material material;
    sulfur_graphics_topology topology;
    uint32_t first_index;
    uint32_t index_count;
    sulfur_vec3f center;
    bool transparent_vertices;
    bool single_sided;
    const sulfur_mesh_material *source_material;
    uint64_t source_revision;
} graphics_mesh_section;

typedef struct graphics_mesh_order {
    uint32_t index;
    float depth;
    bool back;
} graphics_mesh_order;

static inline float graphics_mesh_projected_depth(sulfur_mat4f transform, sulfur_vec3f center)
{
    const sulfur_vec4f clip = sulfur_mat4f_mul_vec(transform, (sulfur_vec4f){center.x, center.y, center.z, 1.f});
    const float depth = clip.w > 0.f ? clip.z / clip.w : clip.z;
    return isfinite(depth) ? -depth : 0.f;
}

typedef struct graphics_mesh_reflection {
    sulfur_graphics_environment *environment;
    sulfur_mesh_map maps[SULFUR_MESH_REFLECTION_COUNT];
} graphics_mesh_reflection;

struct sulfur_graphics_mesh {
    sulfur_graphics_context *context;
    sulfur_graphics_geometry *geometry;
    graphics_mesh_section *sections;
    graphics_mesh_section *backs;
    sulfur_graphics_shader_material *section_shaders;
    graphics_mesh_order *order;
    sulfur_graphics_texture **images;
    sulfur_cache_entry **image_entries;
    graphics_mesh_reflection *reflections;
    uint32_t reflection_count, reflection_capacity;
    uint32_t section_count;
    uint32_t image_count;
    size_t blended_count, transmission_count;
    uint32_t back_count;
    uint32_t deformers;
    uint32_t variants;
    sulfur_graphics_mesh *base;
    const sulfur_vec3f *source_positions;
    const uint32_t *source_indices;
    sulfur_image **source_image_ids;
    const sulfur_scene_instance *instance;
    uint64_t material_revision, source_geometry_revision, texture_revision;
    struct graphics_mesh_image *replacement_images;
    struct graphics_mesh_image_reference *replacement_references;
    sulfur_texture_transform texture_transform;
    bool has_texture_transform;
    uint32_t occurrence;
    sulfur_graphics_mesh *image_owner;
    sulfur_graphics_mesh **image_sources;
};

static inline const graphics_mesh_section *sulfur_graphics_mesh_back(const sulfur_graphics_mesh *mesh, uint32_t index)
{
    return mesh->backs != NULL && mesh->backs[index].source_material != NULL ? &mesh->backs[index] : NULL;
}

sulfur_status sulfur_graphics_mesh_update_attributes(sulfur_graphics_mesh *mesh,const sulfur_mesh_asset *asset,
    bool replace_geometry);
sulfur_status sulfur_graphics_mesh_draw_section(sulfur_graphics_target *target, const sulfur_graphics_mesh *mesh,
    uint32_t section, bool back, const sulfur_graphics_shader_material *shader, const sulfur_graphics_mesh_draw *draw);
sulfur_graphics_depth_state sulfur_graphics_mesh_transform_depth(sulfur_mat4f model, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_scene_light_resolve(const sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_light *source, sulfur_vec3d origin, sulfur_graphics_light *light);
sulfur_status sulfur_graphics_mesh_create_reusing_images(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh *const *candidates, uint32_t count, sulfur_graphics_mesh **out);
sulfur_status sulfur_graphics_mesh_create_scene_resource(sulfur_graphics_context *context, const sulfur_mesh_asset *asset,
    const sulfur_scene *owner, uint32_t index, sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh *const *candidates,
    uint32_t candidate_count, sulfur_graphics_mesh **out);
bool sulfur_graphics_mesh_images_match(const sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset);
bool sulfur_graphics_mesh_deformer_busy(const sulfur_graphics_mesh_deformer *deformer);

sulfur_graphics_geometry *sulfur_deformer_draw_geometry(const sulfur_graphics_mesh_deformer *deformer,
    const sulfur_graphics_mesh *mesh);

#endif
sulfur_status sulfur_graphics_draw_instances(sulfur_graphics_target *target, size_t first_draw,
    const sulfur_mat4f *models, uint32_t count, sulfur_mat4f view, sulfur_mat4f projection);
