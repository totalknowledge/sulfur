#ifndef SULFUR_FBX_INTERNAL_H
#define SULFUR_FBX_INTERNAL_H

#include <sulfur/format/fbx.h>
#include <ufbx.h>

typedef struct fbx_allocation {
    struct fbx_allocation *next;
    max_align_t alignment;
} fbx_allocation;

struct sulfur_fbx {
    sulfur_scene_asset scene;
    fbx_allocation *allocations;
    sulfur_mesh **meshes;
    sulfur_mesh_image *images;
    uint32_t image_count;
    size_t bytes;
};

typedef struct fbx_import {
    sulfur_fbx *asset;
    sulfur_fbx_configuration config;
    sulfur_fbx_diagnostic *diagnostic;
    const ufbx_scene *source;
    const char *name;
    char *resource_prefix;
    int root;
    sulfur_status status;
    size_t vertices, indices, external, embedded, decoded, references;
    size_t tracks, keys, bake_samples, morph_targets, joints;
} fbx_import;

sulfur_status fbx_fail(fbx_import *import, sulfur_status status, sulfur_fbx_diagnostic_kind kind, const char *reason);
void fbx_warn(fbx_import *import, sulfur_fbx_diagnostic_kind kind, const char *reason);
void *fbx_alloc(fbx_import *import, size_t count, size_t size);
char *fbx_string(fbx_import *import, ufbx_string text);
sulfur_mat4f fbx_matrix(ufbx_matrix matrix);
sulfur_vec3f fbx_vec3(ufbx_vec3 value);
sulfur_vec2f fbx_vec2(ufbx_vec2 value);
sulfur_quatf fbx_quat(ufbx_quat value);
bool fbx_finite3(sulfur_vec3f value);
bool fbx_finite_matrix(sulfur_mat4f matrix);
double fbx_time(void);
sulfur_status fbx_ufbx_error(fbx_import *import, const ufbx_error *error, sulfur_fbx_diagnostic_kind kind);
sulfur_status fbx_read(int fd, size_t limit, sulfur_asset_resource *resource);
sulfur_status fbx_convert_mesh(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result);
sulfur_status fbx_convert_materials(fbx_import *import, const sulfur_mesh_material **materials, const sulfur_mesh_image **images);
sulfur_status fbx_convert_deformers(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result);
sulfur_status fbx_convert_animation(fbx_import *import);

#endif
