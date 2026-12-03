#ifndef SULFUR_SCENE_INTERNAL_H
#define SULFUR_SCENE_INTERNAL_H

#include <sulfur/scene.h>

const sulfur_coordinate_system *sulfur_scene_placement_system(const sulfur_scene_asset *asset,
    const sulfur_scene_placement *placement);
const size_t *sulfur_scene_morph_offsets(const sulfur_scene_instance *instance);
void *sulfur_scene_get_evaluation_workspace(const sulfur_scene_instance *instance);
void sulfur_scene_set_evaluation_workspace(sulfur_scene_instance *instance, void *workspace, void (*release)(void *));
void *sulfur_scene_get_time_workspace(const sulfur_scene_instance *instance);
void sulfur_scene_set_time_workspace(sulfur_scene_instance *instance, void *workspace);
void *sulfur_scene_get_interpolation_workspace(const sulfur_scene_instance *instance);
void sulfur_scene_set_interpolation_workspace(sulfur_scene_instance *instance, void *workspace, void (*release)(void *));
bool sulfur_scene_has_precise_transforms(const sulfur_scene_instance *instance);
void sulfur_scene_commit_morphs(sulfur_scene_instance *instance, const float *values);
const sulfur_scene_mesh *sulfur_scene_definition_mesh(const sulfur_scene_instance *instance, uint32_t definition);
sulfur_status sulfur_scene_instance_replace_mesh_geometry(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_mesh_asset *geometry, size_t bytes, void *owner, void (*release)(void *));
sulfur_status sulfur_scene_instance_replace_mesh_geometry_ex(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_mesh_asset *geometry, const sulfur_mesh_mappings *mappings, size_t bytes, size_t limit,
    bool allow_section_changes, void *owner, void (*release)(void *));
size_t sulfur_scene_instance_mesh_edit_bytes(const sulfur_scene_instance *instance);
const sulfur_environment_backdrop *sulfur_scene_instance_definition_backdrop(const sulfur_scene_instance *instance,
    uint32_t definition);
sulfur_status sulfur_scene_instance_set_definition_gradient(sulfur_scene_instance *instance, uint32_t definition,
    bool ground, const sulfur_environment_color_stop *stops, uint32_t count);
sulfur_status sulfur_scene_resolve_joint(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t definition, uint32_t *joint);

typedef struct sulfur_scene_subscene_mapping {
    uint32_t definition, mesh, camera, light;
} sulfur_scene_subscene_mapping;

sulfur_status sulfur_scene_instance_replace_subscene(sulfur_scene_instance *instance,uint32_t parent,
    const sulfur_scene_asset *child,double scale,void (*release)(void *),void *owner,sulfur_scene_subscene_mapping *mapping);

#endif
