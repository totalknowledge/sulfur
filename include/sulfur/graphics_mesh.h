#ifndef SULFUR_GRAPHICS_MESH_H
#define SULFUR_GRAPHICS_MESH_H

#include <sulfur/format/mesh.h>
#include <sulfur/graphics.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_graphics_mesh sulfur_graphics_mesh;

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
} sulfur_graphics_mesh_draw;

/* Uploads an indexed mesh and its images. The CPU asset may be destroyed after
 * this call returns. All sections share one vertex and one index buffer. */
sulfur_status sulfur_graphics_mesh_create(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh **mesh);
sulfur_status sulfur_graphics_draw_mesh(sulfur_graphics_target *target,
    const sulfur_graphics_mesh *mesh, const sulfur_graphics_mesh_draw *draw);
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
