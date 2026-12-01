#include <sulfur/animation.h>
#include <sulfur/math/transform.h>
#include <sulfur/scheduler_native.h>
#include "src/scene/scene_internal.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static sulfur_vec4f combine(sulfur_vec4f a, double wa, sulfur_vec4f b, double wb)
{
    return (sulfur_vec4f){(float)(wa * a.x + wb * b.x), (float)(wa * a.y + wb * b.y),
        (float)(wa * a.z + wb * b.z), (float)(wa * a.w + wb * b.w)};
}

sulfur_status sulfur_animation_track_sample(const sulfur_animation_track *track, double time, sulfur_vec4f *value)
{
    if (track == NULL || value == NULL || track->key_count == 0U || track->keys == NULL || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t left = 0U, right = track->key_count;
    while (left != right) {
        const uint32_t middle = left + (right - left) / 2U;
        if (time < track->keys[middle].time) right = middle;
        else left = middle + 1U;
    }
    const sulfur_animation_key *a = &track->keys[left == 0U ? 0U : left - 1U];
    if (left == 0U || left == track->key_count || a->interpolation == SULFUR_ANIMATION_STEP || time == a->time) {
        *value = a->value;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_animation_key *b = a + 1U;
    const double duration = b->time - a->time;
    if (!(duration > 0.0) || !isfinite(duration)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const double t = (time - a->time) / duration;
    if (track->target == SULFUR_ANIMATION_ROTATION) {
        const sulfur_quatf qa = {a->value.x, a->value.y, a->value.z, a->value.w};
        const sulfur_quatf qb = {b->value.x, b->value.y, b->value.z, b->value.w};
        sulfur_quatf rotation;
        const sulfur_status status = sulfur_quatf_slerp(qa, qb, (float)t, &rotation);
        if (status == SULFUR_STATUS_SUCCESS) *value = (sulfur_vec4f){rotation.x, rotation.y, rotation.z, rotation.w};
        return status;
    }
    if (a->interpolation == SULFUR_ANIMATION_CUBIC) {
        const double t2 = t * t, t3 = t2 * t;
        const sulfur_vec4f point = combine(a->value, 2. * t3 - 3. * t2 + 1., b->value, 3. * t2 - 2. * t3);
        const sulfur_vec4f tangent = combine(a->outgoing, (t3 - 2. * t2 + t) * duration, b->incoming, (t3 - t2) * duration);
        *value = combine(point, 1., tangent, 1.);
    } else {
        *value = combine(a->value, 1. - t, b->value, t);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_apply_appearance(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_appearance_property property, const sulfur_animation_track *track, double time)
{
    if (track == NULL || track->target != SULFUR_ANIMATION_SCALAR) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_vec4f value;
    sulfur_status status = sulfur_animation_track_sample(track, time, &value);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (target == SULFUR_ANIMATION_SHARED_LIGHT || target == SULFUR_ANIMATION_OCCURRENCE_LIGHT) {
        const sulfur_scene_light *source;
        status = target == SULFUR_ANIMATION_SHARED_LIGHT ? sulfur_scene_instance_get_light(instance, index, &source) :
            sulfur_scene_instance_get_occurrence_light_description(instance, index, &source);
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_scene_light light = *source;
        switch (property) {
        case SULFUR_ANIMATION_LIGHT_COLOR: light.color = (sulfur_vec3f){value.x, value.y, value.z}; break;
        case SULFUR_ANIMATION_LIGHT_INTENSITY: light.intensity = value.x; break;
        case SULFUR_ANIMATION_LIGHT_CONES:
            if (light.type != SULFUR_LIGHT_SPOT) return SULFUR_STATUS_INVALID_ARGUMENT;
            light.inner_cone = value.x;
            light.outer_cone = value.y;
            break;
        case SULFUR_ANIMATION_LIGHT_ENABLED: light.enabled = value.x >= .5f; break;
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return target == SULFUR_ANIMATION_SHARED_LIGHT ? sulfur_scene_instance_set_light(instance, index, &light) :
            sulfur_scene_instance_set_occurrence_light(instance, index, &light);
    }
    const sulfur_mesh_material *source;
    if (target == SULFUR_ANIMATION_SHARED_MATERIAL) {
        status = sulfur_scene_instance_get_shared_material(instance, index, &source);
    } else if (target == SULFUR_ANIMATION_OCCURRENCE_MATERIAL) {
        status = sulfur_scene_instance_resolve_material(instance, index, section, NULL, &source);
    } else {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mesh_material material = *source;
    if (property >= SULFUR_ANIMATION_MATERIAL_METALLIC && property <= SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY &&
        material.shading != SULFUR_SHADING_PBR) return SULFUR_STATUS_INVALID_ARGUMENT;
    switch (property) {
    case SULFUR_ANIMATION_MATERIAL_COLOR: material.diffuse = (sulfur_vec3f){value.x, value.y, value.z}; break;
    case SULFUR_ANIMATION_MATERIAL_OPACITY: material.opacity = value.x; break;
    case SULFUR_ANIMATION_MATERIAL_METALLIC: material.pbr.metallic = value.x; break;
    case SULFUR_ANIMATION_MATERIAL_ROUGHNESS: material.pbr.roughness = value.x; break;
    case SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY: material.pbr.emissive_intensity = value.x; break;
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_OFFSET:
        material.diffuse_map.offset = (sulfur_vec2f){value.x, value.y};
        break;
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_SCALE:
        material.diffuse_map.scale = (sulfur_vec2f){value.x, value.y};
        break;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return target == SULFUR_ANIMATION_SHARED_MATERIAL ? sulfur_scene_instance_set_shared_material(instance, index, &material) :
        sulfur_scene_instance_set_occurrence_material(instance, index, section, &material);
}

sulfur_status sulfur_animation_playback_advance(const sulfur_animation_clip *clip, double elapsed,
    sulfur_animation_playback *playback)
{
    if (clip == NULL || playback == NULL || !isfinite(elapsed) || !isfinite(playback->time) ||
        !isfinite(playback->speed) || !isfinite(clip->start) || !isfinite(clip->end) || clip->end < clip->start) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->paused) return SULFUR_STATUS_SUCCESS;
    const double duration = clip->end - clip->start;
    double time = playback->time + elapsed * playback->speed - clip->start;
    if (!isfinite(time) || !isfinite(duration)) return SULFUR_STATUS_INVALID_RANGE;
    if (playback->loop && duration > 0.) {
        time = fmod(time, duration);
        if (time < 0.) time += duration;
    }
    playback->time = clip->start + fmax(0., fmin(duration, time));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status bind_failure(sulfur_animation_binding_diagnostic *diagnostic, sulfur_animation_binding_issue issue,
    uint32_t node, const char *property, sulfur_status status)
{
    if (diagnostic != NULL) *diagnostic = (sulfur_animation_binding_diagnostic){issue,node,property};
    return status;
}

sulfur_status sulfur_animation_bind_with_diagnostic(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t count,
    sulfur_animation_binding_diagnostic *diagnostic)
{
    if (diagnostic != NULL) *diagnostic = (sulfur_animation_binding_diagnostic){0};
    if (source == NULL || target == NULL || clip == NULL || mapping == NULL || count != source->node_count ||
        source->nodes == NULL || target->nodes == NULL || (target->mesh_count != 0U && target->meshes == NULL) ||
        (clip->track_count != 0U && clip->tracks == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!isfinite(source->unit_meters) || !isfinite(target->unit_meters) ||
        fabs(source->unit_meters - target->unit_meters) > 1e-7 ||
        (source->axes.right != SULFUR_SCENE_AXIS_UNKNOWN && target->axes.right != SULFUR_SCENE_AXIS_UNKNOWN &&
          (source->axes.right != target->axes.right || source->axes.up != target->axes.up ||
           source->axes.front != target->axes.front))) {
        return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_COORDINATES,UINT32_MAX,NULL,SULFUR_STATUS_UNSUPPORTED);
    }
    for (uint32_t i = 0U; i < count; ++i) mapping[i] = UINT32_MAX;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_SCALAR) continue;
        if (track->scope != SULFUR_ANIMATION_OCCURRENCE) return SULFUR_STATUS_UNSUPPORTED;
        uint32_t node = track->index;
        while (node != UINT32_MAX) {
            if (!sulfur_scene_occurrence_exists(source, node)) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (mapping[node] != UINT32_MAX) break;
            mapping[node] = UINT32_MAX - 1U;
            const uint32_t parent = source->nodes[node].parent;
            if (parent != UINT32_MAX && parent >= node) return SULFUR_STATUS_INVALID_ARGUMENT;
            node = parent;
        }
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (mapping[i] == UINT32_MAX) continue;
        const sulfur_scene_node *src = &source->nodes[i];
        const uint32_t parent = src->parent == UINT32_MAX ? UINT32_MAX : mapping[src->parent];
        uint32_t match = explicit_map != NULL ? explicit_map[i] : UINT32_MAX;
        if (match == UINT32_MAX) {
            for (uint32_t j = 0U; j < target->node_count; ++j) {
                const sulfur_scene_node *dst = &target->nodes[j];
                if (parent == dst->parent && src->name != NULL && dst->name != NULL && strcmp(src->name, dst->name) == 0) {
                    if (match != UINT32_MAX) return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_AMBIGUOUS_NODE,i,NULL,
                        SULFUR_STATUS_INVALID_ARGUMENT);
                    match = j;
                }
            }
        }
        if (!sulfur_scene_occurrence_exists(target, match)) return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_MISSING_NODE,i,NULL,
            SULFUR_STATUS_UNSUPPORTED);
        const sulfur_scene_node *dst = &target->nodes[match];
        if (parent != dst->parent || src->joint != dst->joint) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_HIERARCHY,i,NULL,SULFUR_STATUS_UNSUPPORTED);
        }
        if (!sulfur_mat4f_approx_equal(src->local,dst->local,1e-4f,1e-4f)) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_REST_POSE,i,NULL,SULFUR_STATUS_UNSUPPORTED);
        }
        mapping[i] = match;
    }
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target != SULFUR_ANIMATION_MORPH) continue;
        const uint32_t mesh = target->nodes[mapping[track->index]].mesh;
        if (mesh >= target->mesh_count || track->channel >= target->meshes[mesh].morph_count ||
            target->meshes[mesh].morphs == NULL || track->property == NULL ||
            target->meshes[mesh].morphs[track->channel].name == NULL ||
            strcmp(track->property, target->meshes[mesh].morphs[track->channel].name) != 0) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_PROPERTY,track->index,track->property,
                SULFUR_STATUS_UNSUPPORTED);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_bind(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t count)
{
    return sulfur_animation_bind_with_diagnostic(source,clip,target,explicit_map,mapping,count,NULL);
}

struct animation_pose {
    sulfur_scene_transform *transforms;
    uint8_t *animated;
    float *weights;
    bool *animated_weights;
};

struct animation_workspace {
    sulfur_scene_transform *transforms;
    uint8_t *animated;
    float *morphs;
    bool *animated_weights;
    size_t *definition_morph_offsets;
    size_t targets, weights;
};

static void destroy_workspace(void *data)
{
    struct animation_workspace *workspace = data;
    free(workspace->definition_morph_offsets);
    free(workspace->animated_weights);
    free(workspace->morphs);
    free(workspace->animated);
    free(workspace->transforms);
    free(workspace);
}

static sulfur_status create_workspace(sulfur_scene_instance *instance, struct animation_workspace **out)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    const size_t nodes = asset->node_count, definitions = sulfur_scene_definition_slots(asset);
    if (definitions > SIZE_MAX - nodes || nodes + definitions > SIZE_MAX / 2U / sizeof(sulfur_scene_transform) ||
        definitions >= SIZE_MAX / sizeof(size_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct animation_workspace *workspace = calloc(1U, sizeof(*workspace));
    if (workspace == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    workspace->targets = nodes + definitions;
    workspace->weights = sulfur_scene_morph_offsets(instance)[nodes];
    if (definitions != 0U) {
        workspace->definition_morph_offsets = calloc(definitions + 1U, sizeof(*workspace->definition_morph_offsets));
        if (workspace->definition_morph_offsets == NULL) {
            destroy_workspace(workspace);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        workspace->definition_morph_offsets[0] = workspace->weights;
        for (uint32_t i = 0U; i < definitions; ++i) {
            const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, i);
            if (mesh != NULL) {
                if (mesh->morph_count > SIZE_MAX - workspace->weights) {
                    destroy_workspace(workspace);
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                workspace->weights += mesh->morph_count;
            }
            workspace->definition_morph_offsets[i + 1U] = workspace->weights;
        }
    }
    if (workspace->weights > SIZE_MAX / 2U / sizeof(float)) {
        destroy_workspace(workspace);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t targets = workspace->targets != 0U ? workspace->targets : 1U;
    workspace->transforms = malloc(targets * 2U * sizeof(*workspace->transforms));
    workspace->animated = malloc(targets * 2U * sizeof(*workspace->animated));
    if (workspace->weights != 0U) {
        workspace->morphs = malloc(workspace->weights * 2U * sizeof(*workspace->morphs));
        if (asset->native_scene != NULL) {
            workspace->animated_weights = malloc(workspace->weights * 2U * sizeof(*workspace->animated_weights));
        }
    }
    if (workspace->transforms == NULL || workspace->animated == NULL ||
        (workspace->weights != 0U && (workspace->morphs == NULL ||
        (asset->native_scene != NULL && workspace->animated_weights == NULL)))) {
        destroy_workspace(workspace);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_scene_set_evaluation_workspace(instance, workspace, destroy_workspace);
    *out = workspace;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_scene_node *target_node(const sulfur_scene_asset *asset, size_t target)
{
    if (target < asset->node_count) {
        return sulfur_scene_occurrence_exists(asset, (uint32_t)target) ? &asset->nodes[target] : NULL;
    }
    return sulfur_scene_get_definition(asset->native_scene, (uint32_t)(target - asset->node_count));
}

static const sulfur_scene_mesh *target_mesh(const sulfur_scene_instance *instance, size_t target)
{
    const uint32_t count = sulfur_scene_instance_get_asset(instance)->node_count;
    return target < count ? sulfur_scene_node_mesh(instance, (uint32_t)target) :
        sulfur_scene_definition_mesh(instance, (uint32_t)(target - count));
}

static size_t target_morph_offset(const sulfur_scene_instance *instance, const struct animation_workspace *workspace, size_t target)
{
    const uint32_t count = sulfur_scene_instance_get_asset(instance)->node_count;
    return target < count ? sulfur_scene_morph_offsets(instance)[target] : workspace->definition_morph_offsets[target - count];
}

static sulfur_status evaluate_sample(sulfur_scene_instance *instance, const struct animation_workspace *workspace,
    const sulfur_animation_sample *sample, struct animation_pose *pose)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (pose->animated_weights != NULL) {
        memset(pose->animated_weights, 0, workspace->weights * sizeof(*pose->animated_weights));
    }
    for (size_t i = 0U; i < workspace->targets; ++i) {
        pose->animated[i] = 0U;
        const sulfur_scene_node *node = target_node(asset, i);
        if (node == NULL) {
            continue;
        }
        pose->transforms[i] = node->rest;
        const sulfur_scene_mesh *mesh = target_mesh(instance, i);
        if (mesh != NULL && mesh->morph_count != 0U) {
            if (mesh->morphs == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const size_t offset = target_morph_offset(instance, workspace, i);
            for (uint32_t j = 0U; j < mesh->morph_count; ++j) {
                pose->weights[offset + j] = mesh->morphs[j].default_weight;
            }
        }
    }
    if (sample == NULL || sample->clip == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_clip *clip = sample->clip;
    if (!isfinite(sample->time) || (clip->track_count != 0U && clip->tracks == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_SCALAR) continue;
        if (track->scope != SULFUR_ANIMATION_DEFINITION && track->scope != SULFUR_ANIMATION_OCCURRENCE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool shared = track->scope == SULFUR_ANIMATION_DEFINITION;
        const uint32_t *mapping = shared ? sample->definition_mapping : sample->node_mapping;
        const uint32_t mapping_count = shared ? sample->definition_mapping_count : sample->mapping_count;
        uint32_t index = track->index;
        if (mapping != NULL) {
            if (index >= mapping_count) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            index = mapping[index];
        }
        if (index >= (shared ? workspace->targets - asset->node_count : asset->node_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t target = shared ? (size_t)asset->node_count + index : index;
        if (target_node(asset, target) == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_vec4f value;
        sulfur_status status = sulfur_animation_track_sample(track, sample->time, &value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_scene_transform *transform = &pose->transforms[target];
        const sulfur_vec3f vector = {value.x, value.y, value.z};
        switch (track->target) {
        case SULFUR_ANIMATION_TRANSLATION: transform->translation = vector; break;
        case SULFUR_ANIMATION_SCALE: transform->scale = vector; break;
        case SULFUR_ANIMATION_ROTATION:
            transform->rotation = (sulfur_quatf){value.x, value.y, value.z, value.w}; break;
        case SULFUR_ANIMATION_MORPH: {
            const sulfur_scene_mesh *mesh = target_mesh(instance, target);
            if (mesh == NULL || track->channel >= mesh->morph_count || !isfinite(value.x)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const size_t offset = target_morph_offset(instance, workspace, target) + track->channel;
            pose->weights[offset] = value.x;
            if (pose->animated_weights != NULL) {
                pose->animated_weights[offset] = true;
            }
            continue;
        }
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        pose->animated[target] = 1U;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3f mix(sulfur_vec3f a, sulfur_vec3f b, float t)
{
    return sulfur_vec3f_add(sulfur_vec3f_scale(a, 1.f - t), sulfur_vec3f_scale(b, t));
}

sulfur_status sulfur_animation_apply(sulfur_scene_instance *instance, const sulfur_animation_sample *first,
    const sulfur_animation_sample *second, float blend)
{
    if (instance == NULL || !isfinite(blend) || blend < 0.f || blend > 1.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    struct animation_workspace *workspace = sulfur_scene_get_evaluation_workspace(instance);
    if (workspace == NULL) {
        const sulfur_status status = create_workspace(instance, &workspace);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const size_t targets = workspace->targets, weights = workspace->weights;
    struct animation_pose a = {.transforms = workspace->transforms, .animated = workspace->animated,
        .weights = workspace->morphs, .animated_weights = workspace->animated_weights};
    struct animation_pose b = {.transforms = a.transforms + targets, .animated = a.animated + targets,
        .weights = a.weights != NULL ? a.weights + weights : NULL,
        .animated_weights = a.animated_weights != NULL ? a.animated_weights + weights : NULL};
    sulfur_status status = evaluate_sample(instance, workspace, first, &a);
    if (status == SULFUR_STATUS_SUCCESS && blend != 0.f) {
        status = evaluate_sample(instance, workspace, second, &b);
    }
    for (size_t target = 0U; target < targets && status == SULFUR_STATUS_SUCCESS; ++target) {
        const sulfur_scene_node *node = target_node(asset, target);
        if (node == NULL) {
            continue;
        }
        const bool shared = target >= asset->node_count;
        const uint32_t index = (uint32_t)(shared ? target - asset->node_count : target);
        const bool animated = a.animated[target] != 0U || (blend != 0.f && b.animated[target] != 0U);
        if (animated) {
            sulfur_scene_transform transform = a.transforms[target];
            if (blend != 0.f) {
                const sulfur_scene_transform other = b.transforms[target];
                transform.translation = mix(transform.translation, other.translation, blend);
                transform.scale = mix(transform.scale, other.scale, blend);
                status = sulfur_quatf_slerp(transform.rotation, other.rotation, blend, &transform.rotation);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
            sulfur_mat4f rotation;
            status = sulfur_quatf_to_mat4(transform.rotation, &rotation);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            const sulfur_mat4f local = sulfur_mat4f_mul(sulfur_transform_translation_f32(transform.translation),
                sulfur_mat4f_mul(rotation, sulfur_transform_scale_f32(transform.scale)));
            status = shared ? sulfur_scene_instance_set_definition_local(instance, index, local) :
                sulfur_scene_instance_set_local(instance, index, local);
        } else if (asset->native_scene == NULL) {
            status = sulfur_scene_instance_set_local(instance, index, node->local);
        }
        if (a.animated_weights != NULL && status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_mesh *mesh = target_mesh(instance, target);
            if (mesh == NULL || mesh->morph_count == 0U) {
                continue;
            }
            const size_t offset = target_morph_offset(instance, workspace, target);
            for (uint32_t channel = 0U; channel < mesh->morph_count && status == SULFUR_STATUS_SUCCESS; ++channel) {
                const size_t weight = offset + channel;
                if (a.animated_weights[weight] || (blend != 0.f && b.animated_weights[weight])) {
                    const float value = blend != 0.f ? a.weights[weight] * (1.f - blend) + b.weights[weight] * blend :
                        a.weights[weight];
                    status = shared ? sulfur_scene_instance_set_definition_morph(instance, index, channel, value) :
                        sulfur_scene_instance_set_morph(instance, index, channel, value);
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (asset->native_scene == NULL) {
            if (blend != 0.f) {
                for (size_t i = 0U; i < weights; ++i) {
                    a.weights[i] = a.weights[i] * (1.f - blend) + b.weights[i] * blend;
                }
            }
            sulfur_scene_commit_morphs(instance, a.weights);
        }
        status = sulfur_scene_instance_update(instance);
    }
    return status;
}

sulfur_status sulfur_scene_skin_palette(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *positions, sulfur_mat3f *normals, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || mesh->skin == NULL || positions == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_skin *skin = mesh->skin;
    if (capacity < skin->joint_count || (skin->joint_count != 0U && skin->joints == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    const bool precise = sulfur_scene_has_precise_transforms(instance);
    sulfur_mat4f inverse32;
    sulfur_mat4d inverse64;
    sulfur_status status;
    if (precise) {
        sulfur_mat4d world;
        status = sulfur_scene_instance_get_world_f64(instance, node, NULL, &world);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mat4d_inverse(world, &inverse64);
        }
    } else {
        sulfur_mat4f world;
        status = sulfur_scene_instance_get_node(instance, node, NULL, NULL, &world);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mat4f_inverse(world, &inverse32);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0U; i < skin->joint_count; ++i) {
        const sulfur_skin_joint *joint = &skin->joints[i];
        uint32_t joint_node = joint->node;
        if (skin->joints_are_definitions) {
            status = sulfur_scene_resolve_joint(instance, node, joint->node, &joint_node);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        if (precise) {
            sulfur_mat4d world;
            status = sulfur_scene_instance_get_world_f64(instance, joint_node, &world, NULL);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_transform_relative_f32(sulfur_mat4d_mul(inverse64,
                    sulfur_mat4d_mul(world, sulfur_transform_widen_f32(joint->geometry_to_joint))),
                    (sulfur_vec3d){0}, &positions[i]);
            }
        } else {
            sulfur_mat4f world;
            status = sulfur_scene_instance_get_node(instance, joint_node, NULL, &world, NULL);
            if (status == SULFUR_STATUS_SUCCESS) {
                positions[i] = sulfur_mat4f_mul(inverse32, sulfur_mat4f_mul(world, joint->geometry_to_joint));
                if (!sulfur_transform_is_affine_f32(positions[i])) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (normals != NULL) {
            status = sulfur_transform_normal_matrix_f32(positions[i], &normals[i]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct morph_work {
    sulfur_vec3f *outputs[3];
    const sulfur_vec3f *offsets[3];
    float weight;
};

static void apply_shape_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const struct morph_work *work = user;
    for (size_t component = 0U; component < 3U; ++component) {
        sulfur_vec3f *output = work->outputs[component];
        const sulfur_vec3f *offset = work->offsets[component];
        if (output == NULL || offset == NULL) continue;
        for (uint64_t i = first; i < end; ++i) {
            output[i] = sulfur_vec3f_add(output[i], sulfur_vec3f_scale(offset[i], work->weight));
        }
    }
}

static void apply_shape(const sulfur_morph_shape *shape, uint32_t count, float weight,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    if (shape == NULL || weight == 0.f) return;
    struct morph_work work = {
        .outputs = {positions, normals, tangents}, .offsets = {shape->positions, shape->normals, shape->tangents},
        .weight = weight,
    };
    const unsigned components = (positions != NULL && shape->positions != NULL) +
        (normals != NULL && shape->normals != NULL) + (tangents != NULL && shape->tangents != NULL);
    (void)sulfur_scheduler_run_native(count, (double)count * components * 6.0, apply_shape_range, &work);
}

sulfur_status sulfur_morph_sample(const sulfur_scene_morph *morph, float weight, uint32_t indices[2], float factors[2])
{
    if (morph == NULL || indices == NULL || factors == NULL || !isfinite(weight) ||
        (morph->shape_count != 0U && morph->shapes == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    indices[0] = indices[1] = UINT32_MAX;
    factors[0] = factors[1] = 0.f;
    if (weight == 0.f || morph->shape_count == 0U) return SULFUR_STATUS_SUCCESS;
    uint32_t start = 0U;
    while (start < morph->shape_count && morph->shapes[start].weight < 0.f) ++start;
    uint32_t previous = UINT32_MAX, next = UINT32_MAX;
    if (weight > 0.f) {
        if (start != 0U) previous = start - 1U;
        for (uint32_t i = start; i < morph->shape_count; ++i) {
            previous = next;
            next = i;
            if (morph->shapes[i].weight > weight) break;
        }
    } else {
        if (start < morph->shape_count) previous = start;
        for (uint32_t i = start; i != 0U; --i) {
            previous = next;
            next = i - 1U;
            if (morph->shapes[next].weight < weight) break;
        }
    }
    const float a = previous != UINT32_MAX ? morph->shapes[previous].weight : 0.f;
    const float b = next != UINT32_MAX ? morph->shapes[next].weight : 0.f;
    if (a == b) return SULFUR_STATUS_SUCCESS;
    const float t = (weight - a) / (b - a);
    if (!isfinite(t)) return SULFUR_STATUS_INVALID_ARGUMENT;
    indices[0] = previous;
    indices[1] = next;
    factors[0] = 1.f - t;
    factors[1] = t;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_morphs(const sulfur_scene_instance *instance, uint32_t node, const sulfur_scene_mesh *mesh,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    for (uint32_t c = 0U; c < mesh->morph_count; ++c) {
        const sulfur_scene_morph *morph = &mesh->morphs[c];
        float weight;
        const sulfur_status weight_status = sulfur_scene_instance_get_morph(instance, node, c, &weight);
        if (weight_status != SULFUR_STATUS_SUCCESS) return weight_status;
        uint32_t indices[2];
        float factors[2];
        const sulfur_status status = sulfur_morph_sample(morph, weight, indices, factors);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (unsigned i = 0U; i < 2U; ++i) {
            if (indices[i] != UINT32_MAX) {
                apply_shape(&morph->shapes[indices[i]], mesh->geometry.vertex_count, factors[i], positions, normals, tangents);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3f skin_direction(sulfur_vec3f value, sulfur_vec3f fallback)
{
    sulfur_vec3f normalized;
    return sulfur_vec3f_normalize(value, &normalized) == SULFUR_STATUS_SUCCESS ? normalized : fallback;
}

static sulfur_status skin_vertices(const sulfur_scene_skin *skin, const sulfur_mat4f *palette,
    const sulfur_mat3f *normal_palette, uint64_t begin, uint64_t end,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    for (uint64_t i = begin; i < end; ++i) {
        const uint32_t first = skin->first_influence[i], last = skin->first_influence[i + 1U];
        if (first > last || last > skin->influence_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (first == last) continue;
        sulfur_vec3f position = {0}, normal = {0}, tangent = {0};
        const sulfur_vec4f point = {positions[i].x, positions[i].y, positions[i].z, 1.f};
        float sum = 0.f;
        for (uint32_t j = first; j < last; ++j) {
            const sulfur_skin_influence influence = skin->influences[j];
            if (influence.joint >= skin->joint_count || !isfinite(influence.weight) || influence.weight < 0.f) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const sulfur_mat4f m = palette[influence.joint];
            const sulfur_vec4f p = sulfur_mat4f_mul_vec(m, point);
            position = sulfur_vec3f_add(position, sulfur_vec3f_scale((sulfur_vec3f){p.x,p.y,p.z}, influence.weight));
            if (normals != NULL) {
                const sulfur_vec3f n = sulfur_mat3f_mul_vec(normal_palette[influence.joint], normals[i]);
                normal = sulfur_vec3f_add(normal, sulfur_vec3f_scale(n, influence.weight));
            }
            if (tangents != NULL) {
                const sulfur_vec4f t = sulfur_mat4f_mul_vec(m, (sulfur_vec4f){tangents[i].x,tangents[i].y,tangents[i].z,0.f});
                tangent = sulfur_vec3f_add(tangent, sulfur_vec3f_scale((sulfur_vec3f){t.x,t.y,t.z}, influence.weight));
            }
            sum += influence.weight;
        }
        if (!isfinite(sum) || sum <= 0.f) return SULFUR_STATUS_INVALID_ARGUMENT;
        positions[i] = sulfur_vec3f_scale(position, 1.f / sum);
        if (normals != NULL) normals[i] = skin_direction(normal, normals[i]);
        if (tangents != NULL) tangents[i] = skin_direction(tangent, tangents[i]);
    }
    return SULFUR_STATUS_SUCCESS;
}

struct skin_work {
    const sulfur_scene_skin *skin;
    const sulfur_mat4f *palette;
    const sulfur_mat3f *normal_palette;
    sulfur_vec3f *positions, *normals, *tangents;
    atomic_int status;
};

static void skin_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct skin_work *work = user;
    const sulfur_status status = skin_vertices(work->skin, work->palette, work->normal_palette,
        first, end, work->positions, work->normals, work->tangents);
    if (status != SULFUR_STATUS_SUCCESS) atomic_store(&work->status, status);
}

sulfur_status sulfur_scene_deform_cpu(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || positions == NULL || mesh->geometry.positions == NULL ||
        (normals != NULL && mesh->geometry.normals == NULL) || (tangents != NULL && mesh->tangents == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t count = mesh->geometry.vertex_count;
    if (count > capacity) return SULFUR_STATUS_INVALID_RANGE;
    memcpy(positions, mesh->geometry.positions, (size_t)count * sizeof(*positions));
    if (normals != NULL) memcpy(normals, mesh->geometry.normals, (size_t)count * sizeof(*normals));
    if (tangents != NULL) memcpy(tangents, mesh->tangents, (size_t)count * sizeof(*tangents));
    sulfur_status status = apply_morphs(instance, node, mesh, positions, normals, tangents);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mesh->skin != NULL && mesh->skin->joint_count != 0U) {
        const uint32_t joints = mesh->skin->joint_count;
        sulfur_mat4f *palette = calloc(joints, sizeof(*palette));
        sulfur_mat3f *normal_palette = normals != NULL ? calloc(joints, sizeof(*normal_palette)) : NULL;
        if (palette == NULL || (normals != NULL && normal_palette == NULL)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            status = sulfur_scene_skin_palette(instance, node, palette, normal_palette, joints);
            if (status == SULFUR_STATUS_SUCCESS) {
                if (mesh->skin->first_influence == NULL ||
                    (mesh->skin->influence_count != 0U && mesh->skin->influences == NULL)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                } else {
                    struct skin_work work = {mesh->skin, palette, normal_palette, positions, normals, tangents, 0};
                    atomic_init(&work.status, SULFUR_STATUS_SUCCESS);
                    const double per_influence = 32.0 + (normals != NULL ? 18.0 : 0) + (tangents != NULL ? 32.0 : 0);
                    (void)sulfur_scheduler_run_native(count, (double)mesh->skin->influence_count * per_influence,
                        skin_range, &work);
                    status = atomic_load(&work.status);
                }
            }
        }
        free(normal_palette);
        free(palette);
    }
    if (normals != NULL) {
        for (uint32_t i = 0; i < count; ++i) normals[i] = skin_direction(normals[i], mesh->geometry.normals[i]);
    }
    if (tangents != NULL) {
        for (uint32_t i = 0; i < count; ++i) tangents[i] = skin_direction(tangents[i], mesh->tangents[i]);
    }
    return status;
}

sulfur_status sulfur_animation_interpolate_position(const sulfur_coordinate_system *system,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user, sulfur_vec3d *result)
{
    if (result == NULL || !(fraction >= 0.0 && fraction <= 1.0) ||
        policy < SULFUR_ANIMATION_COORDINATES_NATIVE || policy > SULFUR_ANIMATION_COORDINATES_CUSTOM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t dimensions = sulfur_coordinate_dimensions(system);
    const size_t embedding = sulfur_coordinate_embedding_dimensions(system);
    if (dimensions < 2U || dimensions > 3U || embedding < 2U || embedding > 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double a[] = {first.x, first.y, first.z}, b[] = {second.x, second.y, second.z};
    double value[3] = {0};
    sulfur_status status;
    if (policy == SULFUR_ANIMATION_COORDINATES_CUSTOM) {
        if (custom == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        sulfur_vec3d p;
        status = custom(first, second, fraction, &p, user);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        value[0] = p.x; value[1] = p.y; value[2] = p.z;
    } else if (policy == SULFUR_ANIMATION_COORDINATES_CARTESIAN ||
               policy == SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION) {
        double x[3] = {0}, y[3] = {0};
        status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, a, x);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, b, y);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_vec3d left = {x[0], x[1], x[2]}, right = {y[0], y[1], y[2]};
        sulfur_vec3d point = sulfur_vec3d_lerp(left, right, fraction);
        if (policy == SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION && fraction > 0.0 && fraction < 1.0) {
            sulfur_vec3d u, v;
            if (sulfur_vec3d_normalize(left, &u) != SULFUR_STATUS_SUCCESS ||
                sulfur_vec3d_normalize(right, &v) != SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const sulfur_vec3d axis = sulfur_vec3d_cross(u, v);
            const double sine = sulfur_vec3d_length(axis), cosine = sulfur_vec3d_dot(u, v);
            if (sine == 0.0 && cosine < 0.0) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            sulfur_vec3d direction = u;
            if (sine != 0.0) {
                sulfur_quatd rotation;
                status = sulfur_quatd_from_axis_angle(axis, fraction * atan2(sine, cosine), &rotation);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_quatd_rotate_vec3(rotation, u, &direction);
                }
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            const double radius = (1.0 - fraction) * sulfur_vec3d_length(left) + fraction * sulfur_vec3d_length(right);
            point = sulfur_vec3d_scale(direction, radius);
        }
        const double cartesian[] = {point.x, point.y, point.z};
        status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_INVERSE, cartesian, value);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    } else {
        for (size_t i = 0U; i < dimensions; ++i) {
            if (!isfinite(a[i]) || !isfinite(b[i])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            double period = 0.0;
            if (policy == SULFUR_ANIMATION_COORDINATES_PERIODIC) {
                status = sulfur_coordinate_period(system, i, &period);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            value[i] = period > 0.0
                ? remainder(remainder(a[i], period) + fraction * remainder(remainder(b[i], period) - remainder(a[i], period), period), period)
                : (1.0 - fraction) * a[i] + fraction * b[i];
        }
    }
    double checked[3];
    status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, value, checked);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = (sulfur_vec3d){value[0], value[1], value[2]};
    }
    return status;
}

static sulfur_status apply_position(sulfur_scene_instance *instance, uint32_t index, bool shared,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user)
{
    sulfur_scene_placement placement;
    sulfur_status status = shared ? sulfur_scene_instance_get_definition_placement(instance, index, &placement) :
        sulfur_scene_instance_get_placement(instance, index, &placement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_coordinate_system *system = sulfur_scene_placement_system(sulfur_scene_instance_get_asset(instance), &placement);
    status = sulfur_animation_interpolate_position(system, policy, first, second, fraction, custom, user, &placement.position);
    if (status == SULFUR_STATUS_SUCCESS) {
        placement.enabled = true;
        status = shared ? sulfur_scene_instance_set_definition_placement(instance, index, &placement) :
            sulfur_scene_instance_set_placement(instance, index, &placement);
    }
    return status;
}

sulfur_status sulfur_animation_apply_position(sulfur_scene_instance *instance, uint32_t node,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user)
{
    return apply_position(instance, node, false, policy, first, second, fraction, custom, user);
}

sulfur_status sulfur_animation_apply_definition_position(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user)
{
    return apply_position(instance, definition, true, policy, first, second, fraction, custom, user);
}
