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
sulfur_status sulfur_scene_resolve_joint(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t definition, uint32_t *joint);

#endif
