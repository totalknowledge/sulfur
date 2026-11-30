#ifndef SULFUR_GRAPHICS_MESH_INTERNAL_H
#define SULFUR_GRAPHICS_MESH_INTERNAL_H

#include <sulfur/graphics_mesh.h>

#include "graphics/graphics_internal.h"

typedef struct graphics_mesh_section {
    sulfur_graphics_lit_material material;
    sulfur_graphics_topology topology;
    uint32_t first_index;
    uint32_t index_count;
    sulfur_vec3f center;
    bool transparent_vertices;
} graphics_mesh_section;

typedef struct graphics_mesh_order {
    uint32_t index;
    float depth;
} graphics_mesh_order;

typedef struct graphics_mesh_reflection {
    sulfur_graphics_environment *environment;
    sulfur_mesh_map maps[SULFUR_MESH_REFLECTION_COUNT];
} graphics_mesh_reflection;

struct sulfur_graphics_mesh {
    sulfur_graphics_context *context;
    sulfur_graphics_geometry *geometry;
    graphics_mesh_section *sections;
    graphics_mesh_order *order;
    sulfur_graphics_texture **images;
    graphics_mesh_reflection *reflections;
    uint32_t reflection_count, reflection_capacity;
    uint32_t section_count;
    uint32_t image_count;
    uint32_t blended_count;
    uint32_t deformers;
    uint32_t variants;
    sulfur_graphics_mesh *base;
    const sulfur_vec3f *source_positions;
    const uint32_t *source_indices;
    const sulfur_mesh_image *source_images;
    const sulfur_scene_instance *instance;
    uint64_t material_revision;
    uint32_t occurrence;
    sulfur_graphics_mesh *image_owner;
};

sulfur_graphics_geometry *sulfur_deformer_draw_geometry(const sulfur_graphics_mesh_deformer *deformer,
    const sulfur_graphics_mesh *mesh);

#endif
