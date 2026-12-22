#ifndef SULFUR_FORMAT_MODEL_H
#define SULFUR_FORMAT_MODEL_H

#include <sulfur/format/fbx.h>
#include <sulfur/format/gltf.h>
#include <sulfur/format/obj.h>
#include <sulfur/math/geometry.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_model sulfur_model;

typedef enum sulfur_model_format {
    SULFUR_MODEL_AUTO,
    SULFUR_MODEL_OBJ,
    SULFUR_MODEL_FBX,
    SULFUR_MODEL_GLTF,
    SULFUR_MODEL_GLB,
} sulfur_model_format;

typedef struct sulfur_model_configuration {
    sulfur_model_format format;
    const sulfur_obj_configuration *obj;
    const sulfur_fbx_configuration *fbx;
    sulfur_asset_resolve_function resolve;
    void *resolve_user;
    const sulfur_gltf_configuration *gltf;
    size_t gltf_scene_selection;
    sulfur_asset_resolve_relative_function resolve_relative;
} sulfur_model_configuration;

typedef struct sulfur_model_diagnostic {
    sulfur_model_format format;
    sulfur_obj_diagnostic obj;
    sulfur_fbx_diagnostic fbx;
    sulfur_gltf_diagnostic gltf;
} sulfur_model_diagnostic;

sulfur_status sulfur_model_load(const char *location, const sulfur_model_configuration *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **model);
sulfur_status sulfur_model_load_file(const char *path, const sulfur_model_configuration *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **model);
sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_model_configuration *config, sulfur_model_diagnostic *diagnostic, sulfur_model **model);
const sulfur_scene_asset *sulfur_model_get_scene(const sulfur_model *model);
const sulfur_gltf_scene_sources *sulfur_model_get_gltf_sources(const sulfur_model *model);
void sulfur_model_destroy(sulfur_model *model);

#ifdef __cplusplus
}
#endif

#endif
