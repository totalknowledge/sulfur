#include "fbx_internal.h"

#include <sulfur/animation.h>

#include <math.h>
#include <string.h>

static sulfur_animation_key *fbx_keys(fbx_import *import, size_t count, sulfur_animation_track *track)
{
    if (count > import->config.max_keyframes - import->keys) {
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "animation keyframe limit exceeded");
        return NULL;
    }
    sulfur_animation_key *keys = fbx_alloc(import, count, sizeof(*keys));
    track->keys = keys;
    track->key_count = (uint32_t)count;
    import->keys += count;
    return keys;
}

static bool fbx_key(fbx_import *import, sulfur_animation_key *key, const sulfur_animation_key *previous,
    double time, sulfur_vec4f value)
{
    if (!isfinite(time) || !isfinite(value.x) || !isfinite(value.y) || !isfinite(value.z) || !isfinite(value.w) ||
        (previous != NULL && time <= previous->time)) {
        fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid baked keyframe");
        return false;
    }
    *key = (sulfur_animation_key){.time = time, .value = value};
    return true;
}

static void fbx_vector_track(fbx_import *import, sulfur_animation_track *track, ufbx_baked_vec3_list source, double factor)
{
    sulfur_animation_key *keys = fbx_keys(import, source.count, track);
    for (size_t k = 0U; keys != NULL && k < source.count; ++k) {
        const ufbx_baked_vec3 key = source.data[k];
        if (!fbx_key(import, &keys[k], k != 0U ? &keys[k - 1U] : NULL, key.time,
            (sulfur_vec4f){(float)(key.value.x * factor), (float)(key.value.y * factor), (float)(key.value.z * factor), 0.f})) {
            return;
        }
    }
}

static void fbx_rotation_track(fbx_import *import, sulfur_animation_track *track, ufbx_baked_quat_list source)
{
    sulfur_animation_key *keys = fbx_keys(import, source.count, track);
    sulfur_quatf previous = sulfur_quatf_identity();
    for (size_t k = 0U; keys != NULL && k < source.count; ++k) {
        const ufbx_baked_quat key = source.data[k];
        sulfur_quatf value = fbx_quat(key.value);
        if (sulfur_quatf_normalize(value, &value) != SULFUR_STATUS_SUCCESS) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid animated rotation");
            return;
        }
        if (sulfur_quatf_dot(value, previous) < 0.f) value = sulfur_quatf_scale(value, -1.f);
        if (!fbx_key(import, &keys[k], k != 0U ? &keys[k - 1U] : NULL, key.time,
            (sulfur_vec4f){value.x, value.y, value.z, value.w})) {
            return;
        }
        previous = value;
    }
}

static bool fbx_morph_prop(const ufbx_element *element, const ufbx_baked_prop *property)
{
    return element->type == UFBX_ELEMENT_BLEND_CHANNEL && strcmp(property->name.data, "DeformPercent") == 0;
}

static sulfur_animation_track *fbx_append_track(fbx_import *import, sulfur_animation_track *tracks, size_t capacity,
    uint32_t *count)
{
    if (*count >= capacity || import->tracks >= import->config.max_tracks) {
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "animation track limit exceeded");
        return NULL;
    }
    ++import->tracks;
    return &tracks[(*count)++];
}

static void fbx_baked_tracks(fbx_import *import, const ufbx_baked_anim *animation, sulfur_animation_clip *clip)
{
    const sulfur_scene_asset *scene = &import->asset->scene;
    size_t track_capacity = 0U;
    for (size_t i = 0; i < animation->nodes.count; ++i) {
        const ufbx_baked_node *node = &animation->nodes.data[i];
        track_capacity += (node->translation_keys.count != 0U) + (node->rotation_keys.count != 0U) +
            (node->scale_keys.count != 0U);
    }
    for (size_t i = 0; i < animation->elements.count; ++i) {
        const ufbx_baked_element *element = &animation->elements.data[i];
        if (element->element_id >= import->source->elements.count) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid animated element");
            return;
        }
        const ufbx_element *source = import->source->elements.data[element->element_id];
        for (size_t j = 0U; j < element->props.count; ++j) {
            const ufbx_baked_prop *property = &element->props.data[j];
            size_t additional = property->keys.count != 0U ? 1U : 0U;
            if (additional != 0U && fbx_morph_prop(source, property)) {
                additional = 0U;
                for (uint32_t n = 0U; n < scene->node_count; ++n) {
                    const uint32_t mesh = scene->nodes[n].mesh;
                    if (mesh == UINT32_MAX) continue;
                    for (uint32_t c = 0U; c < scene->meshes[mesh].morph_count; ++c) {
                        additional += scene->meshes[mesh].morphs[c].id == source->element_id;
                    }
                }
            }
            if (track_capacity > import->config.max_tracks - import->tracks ||
                additional > import->config.max_tracks - import->tracks - track_capacity) {
                fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "animation track limit exceeded");
                return;
            }
            track_capacity += additional;
        }
    }
    if (track_capacity > import->config.max_tracks - import->tracks) {
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "animation track limit exceeded");
        return;
    }
    sulfur_animation_track *tracks = fbx_alloc(import, track_capacity, sizeof(*tracks));
    clip->tracks = tracks;
    for (size_t i = 0U; i < animation->nodes.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_baked_node *node = &animation->nodes.data[i];
        if (node->typed_id >= scene->node_count) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid animated node");
            return;
        }
        if (node->translation_keys.count != 0U) {
            sulfur_animation_track *track = fbx_append_track(import, tracks, track_capacity, &clip->track_count);
            if (track == NULL) return;
            *track = (sulfur_animation_track){.target = SULFUR_ANIMATION_TRANSLATION, .index = node->typed_id};
            fbx_vector_track(import, track, node->translation_keys, 1.);
        }
        if (node->rotation_keys.count != 0U) {
            sulfur_animation_track *track = fbx_append_track(import, tracks, track_capacity, &clip->track_count);
            if (track == NULL) return;
            *track = (sulfur_animation_track){.target = SULFUR_ANIMATION_ROTATION, .index = node->typed_id};
            fbx_rotation_track(import, track, node->rotation_keys);
        }
        if (node->scale_keys.count != 0U) {
            sulfur_animation_track *track = fbx_append_track(import, tracks, track_capacity, &clip->track_count);
            if (track == NULL) return;
            *track = (sulfur_animation_track){.target = SULFUR_ANIMATION_SCALE, .index = node->typed_id};
            fbx_vector_track(import, track, node->scale_keys, 1.);
        }
    }
    for (size_t i = 0U; i < animation->elements.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_baked_element *element = &animation->elements.data[i];
        const ufbx_element *source = import->source->elements.data[element->element_id];
        for (size_t j = 0U; j < element->props.count && import->status == SULFUR_STATUS_SUCCESS; ++j) {
            const ufbx_baked_prop *property = &element->props.data[j];
            if (property->keys.count == 0U) continue;
            if (fbx_morph_prop(source, property)) {
                for (uint32_t n = 0U; n < scene->node_count; ++n) {
                    const uint32_t mesh = scene->nodes[n].mesh;
                    if (mesh == UINT32_MAX) continue;
                    for (uint32_t c = 0U; c < scene->meshes[mesh].morph_count; ++c) {
                        const sulfur_scene_morph *morph = &scene->meshes[mesh].morphs[c];
                        if (morph->id != source->element_id) continue;
                        sulfur_animation_track *track = fbx_append_track(import, tracks, track_capacity, &clip->track_count);
                        if (track == NULL) return;
                        *track = (sulfur_animation_track){.target = SULFUR_ANIMATION_MORPH, .index = n, .channel = c,
                            .property = morph->name};
                        fbx_vector_track(import, track, property->keys, .01);
                    }
                }
            } else {
                sulfur_animation_track *track = fbx_append_track(import, tracks, track_capacity, &clip->track_count);
                if (track == NULL) return;
                *track = (sulfur_animation_track){.target = SULFUR_ANIMATION_SCALAR,
                    .index = source->type == UFBX_ELEMENT_NODE ? source->typed_id : UINT32_MAX,
                    .property = fbx_string(import, property->name)};
                fbx_vector_track(import, track, property->keys, 1.);
            }
        }
    }
}

sulfur_status fbx_convert_animation(fbx_import *import)
{
    const ufbx_anim_stack_list stacks = import->source->anim_stacks;
    sulfur_animation_clip *clips = fbx_alloc(import, stacks.count, sizeof(*clips));
    import->asset->scene.clips = clips;
    import->asset->scene.clip_count = (uint32_t)stacks.count;
    const sulfur_fbx_configuration *config = &import->config;
    const ufbx_allocator_opts memory = {.memory_limit = config->max_parser_bytes / 2U,
        .allocation_limit = config->max_parser_allocations};
    const ufbx_bake_opts options = {.temp_allocator = memory, .result_allocator = memory,
        .resample_rate = config->bake_rate, .step_handling = UFBX_BAKE_STEP_HANDLING_ADJACENT_DOUBLE,
        .max_keyframe_segments = 32, .key_reduction_enabled = true, .key_reduction_rotation = true};
    for (size_t i = 0U; i < stacks.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_anim_stack *stack = stacks.data[i];
        const size_t curves = import->source->anim_curves.count;
        const double span = stack->time_end - stack->time_begin;
        const double work = (ceil(span * config->bake_rate) + 1.) * (double)(curves != 0U ? curves : 1U);
        if (!isfinite(span) || span < 0.) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid source animation interval");
        }
        if (!isfinite(work) || work >= (double)(config->max_bake_samples - import->bake_samples)) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "animation bake work limit exceeded");
        }
        import->bake_samples += (size_t)work;
        ufbx_error error;
        const double start = fbx_time();
        ufbx_baked_anim *animation = ufbx_bake_anim(import->source, stack->anim, &options, &error);
        if (config->profile != NULL) config->profile->bake_seconds += fbx_time() - start;
        if (animation == NULL) return fbx_ufbx_error(import, &error, SULFUR_FBX_DIAGNOSTIC_ANIMATION);
        const double begin = animation->playback_time_begin, end = animation->playback_time_end;
        if (!isfinite(begin) || !isfinite(end) || end < begin) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid animation time range");
        } else {
            clips[i] = (sulfur_animation_clip){.name = fbx_string(import, stack->name), .start = begin, .end = end};
            fbx_baked_tracks(import, animation, &clips[i]);
        }
        ufbx_free_baked_anim(animation);
    }
    return import->status;
}
