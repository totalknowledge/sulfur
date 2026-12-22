#include "gltf_internal.h"
#include "dispatch.h"

#include <sulfur/animation.h>
#include <sulfur/math/arithmetic.h>

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct scene_node_entry {
    uint32_t source, definition;
    uint32_t first_instance, instance_count;
} scene_node_entry;

typedef struct scene_storage {
    sulfur_scene *scene;
    const sulfur_gltf_document *document;
    sulfur_gltf_diagnostic *diagnostic;
    size_t *retained;
} scene_storage;

static sulfur_status retain_array(const scene_storage *storage, size_t count, size_t width, void **out)
{
    *out = NULL;
    const size_t limit = storage->document->budget.limits.max_retained_bytes;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    if (count > SIZE_MAX / width || !asset_charge(storage->retained, 3 * sizeof(void *), limit) ||
        !asset_charge(storage->retained, count * width, limit)) return SULFUR_STATUS_INVALID_RANGE;
    void *array = calloc(count, width);
    if (array == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_status status = sulfur_scene_own_resource(storage->scene, array, free);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = array;
    } else {
        free(array);
    }
    return status;
}

static sulfur_status read_floats(const sulfur_gltf_document *document, const cgltf_accessor *accessor,
    size_t first, size_t count, float *values, size_t capacity)
{
    return sulfur_gltf_accessor_read_f32(document, accessor - document->parsed->accessors,
        first, count, values, capacity);
}

static size_t morph_count(const cgltf_mesh *mesh)
{
    return mesh != NULL && mesh->primitives_count != 0 ? mesh->primitives[0].targets_count : 0;
}

static bool unit_f32(float x)
{
    return x >= 0.f && x <= 1.f;
}

static bool valid_pointer_keyframe(const cgltf_data *data, const gltf_pointer_target *resolved, sulfur_vec4f value)
{
    if (resolved->kind == GLTF_POINTER_CAMERA_PROPERTY) {
        const bool ortho = data->cameras[resolved->index].type == cgltf_camera_type_orthographic;
        switch (resolved->appearance_property) {
        case SULFUR_ANIMATION_CAMERA_FOV: return value.x > 0.f && value.x < SULFUR_MATH_PI_F32;
        case SULFUR_ANIMATION_CAMERA_ASPECT: return isfinite(value.x) && value.x > 0.f;
        case SULFUR_ANIMATION_CAMERA_NEAR_PLANE: return isfinite(value.x) && (ortho ? value.x >= 0.f : value.x > 0.f);
        case SULFUR_ANIMATION_CAMERA_FAR_PLANE: return isfinite(value.x) && value.x > 0.f;
        case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X:
        case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y:
            return isfinite(value.x) && value.x != 0.f && fabsf(value.x) <= FLT_MAX * .5f;
        default: return false;
        }
    }
    if (resolved->kind == GLTF_POINTER_LIGHT_PROPERTY) {
        switch (resolved->appearance_property) {
        case SULFUR_ANIMATION_LIGHT_COLOR:
            return unit_f32(value.x) && unit_f32(value.y) && unit_f32(value.z);
        case SULFUR_ANIMATION_LIGHT_INTENSITY:
        case SULFUR_ANIMATION_LIGHT_RANGE:
            return isfinite(value.x) && value.x >= 0.f;
        case SULFUR_ANIMATION_LIGHT_INNER_CONE:
        case SULFUR_ANIMATION_LIGHT_OUTER_CONE:
            return isfinite(value.x) && value.x >= 0.f && value.x <= SULFUR_MATH_PI_F32 * .5f;
        default: return false;
        }
    }
    if (resolved->kind == GLTF_POINTER_MATERIAL_PROPERTY) {
        switch (resolved->appearance_property) {
        case SULFUR_ANIMATION_MATERIAL_BASE_COLOR:
            return unit_f32(value.x) && unit_f32(value.y) && unit_f32(value.z) && unit_f32(value.w);
        case SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR:
        case SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR:
        case SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR:
            return unit_f32(value.x) && unit_f32(value.y) && unit_f32(value.z);
        case SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR:
            return isfinite(value.x) && value.x >= 0.f && isfinite(value.y) && value.y >= 0.f &&
                isfinite(value.z) && value.z >= 0.f;
        case SULFUR_ANIMATION_MATERIAL_METALLIC:
        case SULFUR_ANIMATION_MATERIAL_ROUGHNESS:
        case SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH:
        case SULFUR_ANIMATION_MATERIAL_CLEARCOAT:
        case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS:
        case SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS:
        case SULFUR_ANIMATION_MATERIAL_ANISOTROPY:
        case SULFUR_ANIMATION_MATERIAL_TRANSMISSION:
        case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE:
        case SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH:
            return unit_f32(value.x);
        case SULFUR_ANIMATION_MATERIAL_IOR:
        case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR:
            return isfinite(value.x) && (value.x == 0.f || value.x >= 1.f);
        case SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY:
        case SULFUR_ANIMATION_MATERIAL_THICKNESS:
        case SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE:
        case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN:
        case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX:
        case SULFUR_ANIMATION_MATERIAL_DISPERSION:
        case SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF:
            return isfinite(value.x) && value.x >= 0.f;
        case SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH:
        case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH:
        case SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION:
            return isfinite(value.x);
        default: return false;
        }
    }
    if (resolved->kind == GLTF_POINTER_NODE_VISIBILITY) return isfinite(value.x);
    if (resolved->kind == GLTF_POINTER_TEXTURE_TRANSFORM) {
        return resolved->texture_property == SULFUR_ANIMATION_TEXTURE_ROTATION ?
            isfinite(value.x) : (isfinite(value.x) && isfinite(value.y));
    }
    return true;
}

static size_t animation_channel_layout(const cgltf_animation_channel *channel, const uint32_t *definitions,
    const scene_node_entry *order, const uint32_t *camera_indices, const uint32_t *light_indices,
    const sulfur_gltf_document *document, gltf_pointer_target *resolved, size_t *copies)
{
    const cgltf_data *data = document->parsed;
    *copies = 1U;
    if (resolved != NULL) *resolved = (gltf_pointer_target){0};
    if (channel->target_path == cgltf_animation_path_type_pointer) {
        gltf_pointer_target local;
        if (gltf_resolve_animation_pointer(data, channel, &local) != SULFUR_STATUS_SUCCESS) return 0U;
        if (resolved != NULL) *resolved = local;
        switch (local.kind) {
        case GLTF_POINTER_NODE_TRANSLATION:
        case GLTF_POINTER_NODE_ROTATION:
        case GLTF_POINTER_NODE_SCALE:
        case GLTF_POINTER_NODE_VISIBILITY:
            return definitions[local.index] == UINT32_MAX ? 0U : 1U;
        case GLTF_POINTER_NODE_WEIGHTS: {
            if (definitions[local.index] == UINT32_MAX) return 0U;
            const cgltf_node *node = &data->nodes[local.index];
            const size_t count = morph_count(node->mesh);
            if (count == 0U) return 0U;
            if (node->has_mesh_gpu_instancing) {
                *copies = order[definitions[local.index]].instance_count;
            }
            return count;
        }
        case GLTF_POINTER_CAMERA_PROPERTY:
            return camera_indices != NULL && camera_indices[local.index] != 0U ? 1U : 0U;
        case GLTF_POINTER_LIGHT_PROPERTY:
            return light_indices != NULL && light_indices[local.index] != 0U ? 1U : 0U;
        case GLTF_POINTER_MATERIAL_PROPERTY:
            return document->images != NULL && local.index < document->images->material_count ? 1U : 0U;
        case GLTF_POINTER_TEXTURE_TRANSFORM:
            if (document->images == NULL || local.index >= document->images->material_count) return 0U;
            *copies = local.has_secondary_texture ? 2U : 1U;
            return 1U;
        default: return 0U;
        }
    }
    if (channel->target_node == NULL || definitions[channel->target_node - data->nodes] == UINT32_MAX) return 0U;
    if (channel->target_path == cgltf_animation_path_type_weights) {
        const size_t count = morph_count(channel->target_node->mesh);
        if (count != 0U && channel->target_node->has_mesh_gpu_instancing) {
            *copies = order[definitions[channel->target_node - data->nodes]].instance_count;
        }
        return count != 0U ? count : 1U;
    }
    return 1U;
}

static sulfur_status read_animation_channel(const scene_storage *storage, const cgltf_animation_channel *channel,
    const gltf_pointer_target *resolved, uint32_t target_index, size_t width, sulfur_animation_clip *clip,
    sulfur_animation_track *tracks)
{
    const cgltf_animation_sampler *sampler = channel->sampler;
    const cgltf_accessor *input = sampler->input, *output = sampler->output;
    const bool cubic = sampler->interpolation == cgltf_interpolation_type_cubic_spline;
    const sulfur_animation_interpolation mode = cubic ? SULFUR_ANIMATION_CUBIC :
        sampler->interpolation == cgltf_interpolation_type_step ? SULFUR_ANIMATION_STEP : SULFUR_ANIMATION_LINEAR;
    sulfur_animation_target target;
    sulfur_animation_appearance_target appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL;
    sulfur_animation_appearance_property appearance_property = SULFUR_ANIMATION_MATERIAL_COLOR;
    sulfur_animation_texture_binding texture_binding = SULFUR_ANIMATION_TEXTURE_DIFFUSE;
    sulfur_animation_texture_property texture_property = SULFUR_ANIMATION_TEXTURE_OFFSET;
    const bool pointer = resolved != NULL && resolved->kind != GLTF_POINTER_NONE;
    if (pointer) {
        switch (resolved->kind) {
        case GLTF_POINTER_NODE_TRANSLATION: target = SULFUR_ANIMATION_TRANSLATION; break;
        case GLTF_POINTER_NODE_ROTATION: target = SULFUR_ANIMATION_ROTATION; break;
        case GLTF_POINTER_NODE_SCALE: target = SULFUR_ANIMATION_SCALE; break;
        case GLTF_POINTER_NODE_WEIGHTS: target = SULFUR_ANIMATION_MORPH; break;
        case GLTF_POINTER_NODE_VISIBILITY: target = SULFUR_ANIMATION_VISIBILITY; break;
        case GLTF_POINTER_CAMERA_PROPERTY:
            target = SULFUR_ANIMATION_APPEARANCE;
            appearance_target = SULFUR_ANIMATION_SHARED_CAMERA;
            appearance_property = resolved->appearance_property;
            break;
        case GLTF_POINTER_LIGHT_PROPERTY:
            target = SULFUR_ANIMATION_APPEARANCE;
            appearance_target = SULFUR_ANIMATION_SHARED_LIGHT;
            appearance_property = resolved->appearance_property;
            break;
        case GLTF_POINTER_MATERIAL_PROPERTY:
            target = SULFUR_ANIMATION_APPEARANCE;
            appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL;
            appearance_property = resolved->appearance_property;
            break;
        case GLTF_POINTER_TEXTURE_TRANSFORM:
            target = SULFUR_ANIMATION_TEXTURE_TRANSFORM;
            appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL;
            texture_binding = resolved->texture_binding;
            texture_property = resolved->texture_property;
            break;
        default: return SULFUR_STATUS_UNSUPPORTED;
        }
    } else {
        switch (channel->target_path) {
        case cgltf_animation_path_type_translation: target = SULFUR_ANIMATION_TRANSLATION; break;
        case cgltf_animation_path_type_scale: target = SULFUR_ANIMATION_SCALE; break;
        case cgltf_animation_path_type_rotation: target = SULFUR_ANIMATION_ROTATION; break;
        case cgltf_animation_path_type_weights:
            if (morph_count(channel->target_node->mesh) == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            target = SULFUR_ANIMATION_MORPH;
            break;
        default: return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    const size_t parts = cubic ? 3 : 1;
    if (input->count < (cubic ? 2U : 1U) || input->count > UINT32_MAX ||
        (!pointer && target != SULFUR_ANIMATION_MORPH && channel->target_node->has_matrix) ||
        output->count % parts != 0 || output->count / parts % width != 0 ||
        output->count / parts / width != input->count) return SULFUR_STATUS_INVALID_ARGUMENT;
    void *memory;
    sulfur_status status = retain_array(storage, output->count / parts, sizeof(sulfur_animation_key), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_animation_key *keys = memory;
    for (size_t i = 0; i < width; ++i) {
        tracks[i] = (sulfur_animation_track){
            .target = target, .index = target_index, .channel = (uint32_t)i,
            .keys = keys + i * input->count, .key_count = (uint32_t)input->count,
            .scope = SULFUR_ANIMATION_DEFINITION,
            .appearance_target = appearance_target, .appearance_property = appearance_property,
            .texture_binding = texture_binding, .texture_property = texture_property,
        };
    }
    float previous = -1;
    const size_t components = cgltf_num_components(output->type);
    for (size_t i = 0; i < input->count; ++i) {
        float time;
        status = read_floats(storage->document, input, i, 1, &time, 1);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (!isfinite(time) || time < 0 || time <= previous) return SULFUR_STATUS_INVALID_ARGUMENT;
        previous = time;
        for (size_t j = 0; j < width; ++j) {
            sulfur_animation_key *key = &keys[j * input->count + i];
            *key = (sulfur_animation_key){.time = time, .interpolation = mode};
            sulfur_vec4f *destination[] = {&key->incoming, &key->value, &key->outgoing};
            for (size_t part = 0; part < parts; ++part) {
                float value[4] = {0};
                status = read_floats(storage->document, output, (i * parts + part) * width + j, 1,
                    value, components);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                for (size_t c = 0; c < components; ++c) {
                    if (!isfinite(value[c])) return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                *destination[cubic ? part : 1] = (sulfur_vec4f){value[0], value[1], value[2], value[3]};
            }
            if (target == SULFUR_ANIMATION_ROTATION) {
                sulfur_quatf rotation;
                status = sulfur_quatf_normalize(
                    (sulfur_quatf){key->value.x, key->value.y, key->value.z, key->value.w}, &rotation);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                key->value = (sulfur_vec4f){rotation.x, rotation.y, rotation.z, rotation.w};
            } else if (pointer && !valid_pointer_keyframe(storage->document->parsed, resolved, key->value)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (j % 1024 == 0) {
                status = gltf_checkpoint(storage->document, storage->diagnostic);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
    }
    clip->end = fmax(clip->end, previous);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_animations(const scene_storage *storage, const uint32_t *definitions,
    const scene_node_entry *order, const uint32_t *camera_indices, const uint32_t *light_indices)
{
    const cgltf_data *data = storage->document->parsed;
    if (data->animations_count > UINT32_MAX) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_animation_clip *clips = NULL;
    uint32_t count = 0;
    for (size_t i = 0; i < data->animations_count; ++i) {
        const cgltf_animation *source = &data->animations[i];
        size_t track_count = 0;
        for (size_t j = 0; j < source->channels_count; ++j) {
            const cgltf_animation_channel *channel = &source->channels[j];
            size_t copies = 1;
            const size_t width = animation_channel_layout(channel, definitions, order, camera_indices, light_indices,
                storage->document, NULL, &copies);
            if (copies != 0 && width > (UINT32_MAX - track_count) / copies) return SULFUR_STATUS_INVALID_RANGE;
            track_count += width * copies;
            if (j % 1024 == 0) {
                const sulfur_status status = gltf_checkpoint(storage->document, storage->diagnostic);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
        if (track_count == 0) continue;
        void *memory;
        if (clips == NULL) {
            const sulfur_status status = retain_array(storage, data->animations_count, sizeof(*clips), &memory);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            clips = memory;
        }
        sulfur_animation_clip *clip = &clips[count++];
        if (source->name != NULL) {
            const size_t bytes = strlen(source->name) + 1;
            const sulfur_status status = retain_array(storage, bytes, sizeof(char), &memory);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            clip->name = memcpy(memory, source->name, bytes);
        }
        sulfur_status status = retain_array(storage, track_count, sizeof(sulfur_animation_track), &memory);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_animation_track *tracks = memory;
        clip->tracks = tracks;
        clip->track_count = (uint32_t)track_count;
        for (size_t j = 0; j < source->channels_count; ++j) {
            const cgltf_animation_channel *channel = &source->channels[j];
            gltf_pointer_target resolved;
            size_t copies = 1;
            const size_t width = animation_channel_layout(channel, definitions, order, camera_indices, light_indices,
                storage->document, &resolved, &copies);
            if (width == 0) continue;
            uint32_t target_index = 0U;
            if (resolved.kind == GLTF_POINTER_NONE) {
                target_index = definitions[channel->target_node - data->nodes];
                if (channel->target_path == cgltf_animation_path_type_weights &&
                    channel->target_node->has_mesh_gpu_instancing) {
                    target_index = order[target_index].first_instance;
                }
            } else if (resolved.kind <= GLTF_POINTER_NODE_VISIBILITY) {
                target_index = definitions[resolved.index];
                if (resolved.kind == GLTF_POINTER_NODE_WEIGHTS && data->nodes[resolved.index].has_mesh_gpu_instancing) {
                    target_index = order[target_index].first_instance;
                }
            } else if (resolved.kind == GLTF_POINTER_CAMERA_PROPERTY) {
                target_index = camera_indices[resolved.index] - 1U;
            } else if (resolved.kind == GLTF_POINTER_LIGHT_PROPERTY) {
                target_index = light_indices[resolved.index] - 1U;
            } else {
                target_index = (uint32_t)resolved.index;
            }
            status = read_animation_channel(storage, channel, resolved.kind != GLTF_POINTER_NONE ? &resolved : NULL,
                target_index, width, clip, tracks);
            if (status != SULFUR_STATUS_SUCCESS) {
                if (storage->diagnostic->asset.status != SULFUR_STATUS_SUCCESS) return status;
                return gltf_failure(storage->diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, i,
                    resolved.kind != GLTF_POINTER_NONE ? "KHR_animation_pointer" : "animations.channels",
                    status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT :
                    SULFUR_ASSET_FAILURE_NONE, status, "Cannot convert animation channel to a Scene track");
            }
            if (resolved.kind == GLTF_POINTER_TEXTURE_TRANSFORM && resolved.has_secondary_texture) {
                tracks[1] = tracks[0];
                tracks[1].texture_binding = resolved.secondary_texture_binding;
            } else {
                for (size_t instance = 1; instance < copies; ++instance) {
                    sulfur_animation_track *copy = tracks + instance * width;
                    memcpy(copy, tracks, width * sizeof(*copy));
                    for (size_t weight = 0; weight < width; ++weight) {
                        copy[weight].index += (uint32_t)instance;
                    }
                }
            }
            tracks += width * copies;
        }
    }
    return sulfur_scene_share_animations(storage->scene, clips, count);
}

static sulfur_status add_gpu_instances(const scene_storage *storage, const cgltf_node *source, scene_node_entry *entry,
    size_t temporary)
{
    const cgltf_mesh_gpu_instancing *authored = &source->mesh_gpu_instancing;
    const cgltf_accessor *streams[3] = {0};
    const unsigned components[] = {3, 4, 3};
    if (source->mesh == NULL || source->skin != NULL || authored->attributes_count == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t count = authored->attributes[0].data->count;
    const uint32_t parent = entry->definition;
    for (size_t i = 0; i < authored->attributes_count; ++i) {
        const cgltf_attribute *attribute = &authored->attributes[i];
        const cgltf_accessor *accessor = attribute->data;
        if (accessor->count != count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const char *name = attribute->name;
        const unsigned stream = strcmp(name, "TRANSLATION") == 0 ? 0 : strcmp(name, "ROTATION") == 0 ? 1 :
            strcmp(name, "SCALE") == 0 ? 2 : 3;
        if (stream == 3) {
            if (name[0] != '_') {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            continue;
        }
        const bool quantized_rotation = stream == 1 && accessor->normalized &&
            (accessor->component_type == cgltf_component_type_r_8 || accessor->component_type == cgltf_component_type_r_16);
        if (streams[stream] != NULL || accessor->type != (stream == 1 ? cgltf_type_vec4 : cgltf_type_vec3) ||
            (accessor->component_type != cgltf_component_type_r_32f && !quantized_rotation)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        streams[stream] = accessor;
    }
    if (count > GLTF_MAX_NODES || !asset_charge(storage->retained, count * (4 * sizeof(sulfur_scene_node) + 128),
        storage->document->budget.limits.max_retained_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_node group = *sulfur_scene_get_definition(storage->scene, parent);
    uint32_t child_count;
    const uint32_t *children = sulfur_scene_get_definition_children(storage->scene, parent, &child_count);
    const size_t total = count + child_count;
    if (total > temporary / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *combined = malloc(total * sizeof(*combined));
    if (combined == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (child_count != 0) {
        memcpy(combined, children, child_count * sizeof(*combined));
    }
    const uint32_t mesh = group.mesh;
    group.mesh = UINT32_MAX;
    sulfur_status status = sulfur_scene_set_definition(storage->scene, parent, &group);
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (i % 1024 == 0) {
            status = gltf_checkpoint(storage->document, storage->diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        float values[3][4] = {{0}, {0,0,0,1}, {1,1,1}};
        for (unsigned j = 0; j < 3 && status == SULFUR_STATUS_SUCCESS; ++j) {
            if (streams[j] != NULL) {
                status = read_floats(storage->document, streams[j], i, 1, values[j], components[j]);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_scene_node node = sulfur_scene_node_default();
        node.mesh = mesh;
        node.rest.translation = (sulfur_vec3f){values[0][0], values[0][1], values[0][2]};
        node.rest.scale = (sulfur_vec3f){values[2][0], values[2][1], values[2][2]};
        status = sulfur_quatf_normalize((sulfur_quatf){values[1][0], values[1][1], values[1][2], values[1][3]},
            &node.rest.rotation);
        sulfur_mat4f rotation;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_transform_from_quat_f32(node.rest.rotation, &rotation);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            node.local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(node.rest.translation),
                sulfur_mat4f_multiply(rotation, sulfur_transform_scale_f32(node.rest.scale)));
            status = sulfur_scene_add_definition(storage->scene, &node, &combined[child_count + i]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_definition_children(storage->scene, parent, combined, (uint32_t)total);
        if (status == SULFUR_STATUS_SUCCESS) {
            entry->first_instance = combined[child_count];
            entry->instance_count = (uint32_t)count;
        }
    }
    free(combined);
    return status;
}

sulfur_status gltf_node_transform(const cgltf_node *source, sulfur_scene_node *node)
{
    if (source->has_matrix) {
        sulfur_mat4f column_major;
        memcpy(column_major.m, source->matrix, sizeof(column_major.m));
        node->local = sulfur_mat4f_transpose(column_major);
        return sulfur_transform_decompose_trs_f32(node->local, &node->rest.translation,
            &node->rest.rotation, &node->rest.scale);
    }
    if (source->has_translation) {
        node->rest.translation = (sulfur_vec3f){source->translation[0], source->translation[1],
            source->translation[2]};
    }
    if (source->has_rotation) {
        node->rest.rotation = (sulfur_quatf){source->rotation[0], source->rotation[1], source->rotation[2],
            source->rotation[3]};
        const sulfur_quatf value = node->rest.rotation;
        const double norm = (double)value.x * value.x + (double)value.y * value.y +
            (double)value.z * value.z + (double)value.w * value.w;
        if (!(fabs(norm - 1.) <= 0.001)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (source->has_scale) {
        node->rest.scale = (sulfur_vec3f){source->scale[0], source->scale[1], source->scale[2]};
    }
    sulfur_mat4f rotation;
    const sulfur_status status = sulfur_transform_from_quat_f32(node->rest.rotation, &rotation);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    node->local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(node->rest.translation),
        sulfur_mat4f_multiply(rotation, sulfur_transform_scale_f32(node->rest.scale)));
    return sulfur_transform_is_affine_f32(node->local) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status add_camera(sulfur_scene *scene, const cgltf_camera *source, size_t *retained, size_t limit,
    uint32_t *index)
{
    const size_t name_bytes = source->name != NULL ? strlen(source->name) + 1 : 0;
    if (!asset_charge(retained, 8 * sizeof(sulfur_scene_camera), limit) ||
        !asset_charge(retained, name_bytes + (name_bytes != 0 ? 3 * sizeof(void *) : 0), limit)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_camera camera = {.forward = {0, 0, -1}, .up = {0, 1, 0}, .ignore_scale = true};
    if (source->type == cgltf_camera_type_perspective) {
        const cgltf_camera_perspective *value = &source->data.perspective;
        camera.near_plane = value->znear;
        camera.far_plane = value->has_zfar ? value->zfar : INFINITY;
        camera.vertical_fov = value->yfov;
        camera.aspect = value->has_aspect_ratio ? value->aspect_ratio : 0;
    } else {
        const cgltf_camera_orthographic *value = &source->data.orthographic;
        camera.orthographic = true;
        camera.near_plane = value->znear;
        camera.far_plane = value->zfar;
        camera.orthographic_size = (sulfur_vec2f){2 * fabsf(value->xmag), 2 * fabsf(value->ymag)};
        camera.orthographic_flip_x = value->xmag < 0;
        camera.orthographic_flip_y = value->ymag < 0;
    }
    if (name_bytes != 0) {
        char *name = malloc(name_bytes);
        if (name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(name, source->name, name_bytes);
        const sulfur_status status = sulfur_scene_own_resource(scene, name, free);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(name);
            return status;
        }
        camera.name = name;
    }
    return sulfur_scene_add_camera(scene, &camera, index);
}

static sulfur_status add_light(sulfur_scene *scene, const cgltf_light *source, size_t *retained, size_t limit,
    uint32_t *index)
{
    const size_t name_bytes = source->name != NULL ? strlen(source->name) + 1 : 0;
    if (!asset_charge(retained, 8 * sizeof(sulfur_scene_light), limit) ||
        !asset_charge(retained, name_bytes, limit)) return SULFUR_STATUS_INVALID_RANGE;
    const sulfur_light_type type = source->type == cgltf_light_type_directional ? SULFUR_LIGHT_DIRECTIONAL :
        source->type == cgltf_light_type_point ? SULFUR_LIGHT_POINT : SULFUR_LIGHT_SPOT;
    sulfur_scene_light light = sulfur_scene_light_default(type);
    light.name = source->name;
    light.color = (sulfur_vec3f){source->color[0], source->color[1], source->color[2]};
    light.intensity = source->intensity;
    light.ignore_scale = true;
    light.profile.color_encoding = SULFUR_COLOR_LINEAR;
    light.profile.intensity_unit = type == SULFUR_LIGHT_DIRECTIONAL ? SULFUR_LIGHT_INTENSITY_LUX :
        SULFUR_LIGHT_INTENSITY_CANDELA;
    light.profile.attenuation = type == SULFUR_LIGHT_DIRECTIONAL ? SULFUR_LIGHT_CONSTANT :
        SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE;
    light.profile.falloff = SULFUR_SPOT_SQUARED_COSINE;
    light.range = source->range;
    light.range_limited = source->range > 0;
    if (type == SULFUR_LIGHT_SPOT) {
        light.inner_cone = source->spot_inner_cone_angle;
        light.outer_cone = source->spot_outer_cone_angle;
    }
    return sulfur_scene_add_light(scene, &light, index);
}

typedef struct scene_mesh_variant {
    struct scene_mesh_variant *next;
    size_t source_skin;
    const sulfur_scene_skin *skin;
    const sulfur_scene_morph *morphs;
    uint32_t index;
} scene_mesh_variant;

typedef struct scene_mesh_resource {
    sulfur_mesh *mesh;
    sulfur_mesh_mappings mappings;
    sulfur_scene_mesh descriptor;
    scene_mesh_variant *variants;
} scene_mesh_resource;

static void release_mesh(void *owned)
{
    scene_mesh_resource *resource = owned;
    sulfur_mesh_destroy(resource->mesh);
    free(resource);
}

static sulfur_status generate_morph_normals(const scene_storage *storage, const scene_mesh_resource *mesh,
    size_t temporary, const sulfur_vec3f *positions, sulfur_vec3f **normals)
{
    const uint32_t count = mesh->mappings.vertex_count;
    const uint32_t *domains = mesh->mappings.normal_domains;
    if (positions == NULL || domains == NULL) return SULFUR_STATUS_SUCCESS;
    uint32_t vertex = 0;
    while (vertex < count && domains[vertex] == 0) ++vertex;
    if (vertex == count) return SULFUR_STATUS_SUCCESS;
    const uint64_t scratch = ((uint64_t)count + 1) * (sizeof(sulfur_vec3d) + sizeof(uint32_t));
    if (scratch > temporary || count > (temporary - scratch) / (2 * sizeof(sulfur_vec3f))) return SULFUR_STATUS_INVALID_RANGE;
    if (*normals == NULL) {
        void *memory;
        const sulfur_status status = retain_array(storage, count, sizeof(sulfur_vec3f), &memory);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        *normals = memory;
    }
    sulfur_vec3f *sample = malloc(2 * (size_t)count * sizeof(*sample));
    if (sample == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_vec3f *result = sample + count;
    const sulfur_mesh_asset *geometry = &mesh->descriptor.geometry;
    for (uint32_t i = 0; i < count; ++i) sample[i] = sulfur_vec3f_add(geometry->positions[i], positions[i]);
    const sulfur_status status = sulfur_mesh_deformed_polygon_normals(mesh->mesh, sample, geometry->normals, result, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = vertex; i < count; ++i) {
            if (domains[i] != 0) (*normals)[i] = sulfur_vec3f_sub(result[i], geometry->normals[i]);
        }
    }
    free(sample);
    return status;
}

static sulfur_status add_morphs(const scene_storage *storage, const cgltf_mesh *source, scene_mesh_resource *mesh,
    size_t temporary)
{
    const size_t count = morph_count(source);
    if (count > UINT32_MAX || (source->weights_count != 0 && source->weights_count != count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < source->primitives_count; ++i) {
        if (source->primitives[i].targets_count != count) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    void *memory;
    sulfur_status status = retain_array(storage, count, sizeof(sulfur_scene_morph), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_scene_morph *morphs = memory;
    status = retain_array(storage, count, sizeof(sulfur_morph_shape), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_morph_shape *shapes = memory;
    const size_t vertices = mesh->mappings.vertex_count;
    for (size_t target = 0; target < count; ++target) {
        sulfur_morph_shape *shape = &shapes[target];
        shape->weight = 1;
        morphs[target] = (sulfur_scene_morph){.id = target + 1, .shapes = shape, .shape_count = 1,
            .default_weight = source->weights_count != 0 ? source->weights[target] : 0,
            .min_weight = -FLT_MAX, .max_weight = FLT_MAX, .linear = true};
        if (!isfinite(morphs[target].default_weight)) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_vec3f *deltas[3] = {0};
        for (size_t vertex = 0; vertex < vertices; ++vertex) {
            const uint32_t primitive_index = mesh->mappings.attribute_origins[vertex].batch;
            const cgltf_primitive *primitive = &source->primitives[primitive_index];
            const cgltf_morph_target *morph = &primitive->targets[target];
            for (size_t i = 0; i < morph->attributes_count; ++i) {
                const cgltf_attribute *attribute = &morph->attributes[i];
                unsigned stream;
                switch (attribute->type) {
                case cgltf_attribute_type_position: stream = 0; break;
                case cgltf_attribute_type_normal: stream = 1; break;
                case cgltf_attribute_type_tangent: stream = 2; break;
                default: continue;
                }
                if (stream == 2 && mesh->mappings.normal_domains != NULL && mesh->mappings.normal_domains[vertex] != 0) {
                    continue;
                }
                if (deltas[stream] == NULL) {
                    status = retain_array(storage, vertices, sizeof(sulfur_vec3f), &memory);
                    if (status != SULFUR_STATUS_SUCCESS) return status;
                    deltas[stream] = memory;
                }
                float values[3];
                status = read_floats(storage->document, attribute->data,
                    mesh->mappings.vertices[vertex].control_point, 1, values, 3);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                deltas[stream][vertex] = (sulfur_vec3f){values[0], values[1], values[2]};
            }
            if (vertex % 1024 == 0) {
                status = gltf_checkpoint(storage->document, storage->diagnostic);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
        status = generate_morph_normals(storage, mesh, temporary, deltas[0], &deltas[1]);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        shape->positions = deltas[0];
        shape->normals = deltas[1];
        shape->tangents = deltas[2];
    }
    mesh->descriptor.morphs = morphs;
    mesh->descriptor.morph_count = (uint32_t)count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status build_mesh(const scene_storage *storage, size_t source, size_t temporary, scene_mesh_resource **out)
{
    const sulfur_gltf_document *document = storage->document;
    const size_t limit = document->budget.limits.max_retained_bytes;
    if (!asset_charge(storage->retained, sizeof(scene_mesh_resource) + 3 * sizeof(void *), limit) ||
        *storage->retained == limit || temporary == 0) return SULFUR_STATUS_INVALID_RANGE;
    scene_mesh_resource *resource = calloc(1, sizeof(*resource));
    if (resource == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_scene_own_resource(storage->scene, resource, release_mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_mesh(resource);
        return status;
    }
    const sulfur_mesh_limits limits = {.max_retained_bytes = limit - *storage->retained,
        .max_temporary_bytes = temporary};
    status = gltf_build_geometry(document, source, &limits, storage->diagnostic, &resource->mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mesh *mesh = resource->mesh;
    gltf_assign_materials(document, mesh);
    (void)sulfur_mesh_get_mappings(mesh, &resource->mappings);
    sulfur_mesh_memory memory;
    (void)sulfur_mesh_get_memory(mesh, &memory);
    *storage->retained += memory.retained_bytes;
    sulfur_mesh_asset geometry = *sulfur_mesh_view(mesh);
    geometry.materials = document->images->materials;
    geometry.material_count = document->images->material_count;
    geometry.images = document->images != NULL ? document->images->entries : NULL;
    geometry.image_count = document->images != NULL ? document->images->count : 0;
    resource->descriptor = (sulfur_scene_mesh){.geometry = geometry, .source_mappings = &resource->mappings,
        .name = geometry.section_count != 0 ? geometry.sections[0].object : NULL};
    *out = resource;
    return add_morphs(storage, &document->parsed->meshes[source], resource, temporary);
}

static sulfur_status add_skin(const scene_storage *storage, const cgltf_node *source,
    const uint32_t *definitions, const sulfur_mesh_mappings *mappings, const sulfur_scene_skin **out)
{
    const cgltf_data *data = storage->document->parsed;
    const cgltf_skin *skin = source->skin;
    const cgltf_accessor *matrices = skin->inverse_bind_matrices;
    if (skin->joints_count > UINT32_MAX) return SULFUR_STATUS_INVALID_RANGE;
    void *memory;
    sulfur_status status = retain_array(storage, skin->joints_count, sizeof(sulfur_skin_joint), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_skin_joint *joints = memory;
    for (size_t i = 0; i < skin->joints_count; ++i) {
        const uint32_t definition = definitions[skin->joints[i] - data->nodes];
        if (definition == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_mat4f inverse = sulfur_mat4f_identity();
        if (matrices != NULL) {
            status = read_floats(storage->document, matrices, i, 1, inverse.m, 16);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            inverse = sulfur_mat4f_transpose(inverse);
            if (!sulfur_transform_is_affine_f32(inverse)) return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_mat4f bind;
        status = sulfur_mat4f_inverse(inverse, &bind);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        joints[i] = (sulfur_skin_joint){.node = definition, .bind_world = bind, .inverse_bind = inverse,
            .geometry_to_joint = inverse};
        if (i % 1024 == 0) {
            status = gltf_checkpoint(storage->document, storage->diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    const size_t vertices = mappings->vertex_count;
    status = retain_array(storage, vertices + 1, sizeof(uint32_t), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t *offsets = memory;
    size_t capacity = 0, set_count = 0;
    uint32_t previous = UINT32_MAX;
    for (size_t i = 0; i < vertices; ++i) {
        const uint32_t batch = mappings->attribute_origins[i].batch;
        if (batch != previous) {
            const cgltf_primitive *primitive = &source->mesh->primitives[batch];
            set_count = 0;
            for (size_t a = 0; a < primitive->attributes_count; ++a) {
                set_count += primitive->attributes[a].type == cgltf_attribute_type_joints;
            }
            if (set_count == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            previous = batch;
        }
        if (set_count > (UINT32_MAX - capacity) / 4) return SULFUR_STATUS_INVALID_RANGE;
        capacity += 4 * set_count;
        if (i % 1024 == 0) {
            status = gltf_checkpoint(storage->document, storage->diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    status = retain_array(storage, capacity, sizeof(sulfur_skin_influence), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_skin_influence *influences = memory;
    uint32_t count = 0;
    for (size_t i = 0; i < vertices; ++i) {
        const cgltf_primitive *primitive = &source->mesh->primitives[mappings->attribute_origins[i].batch];
        const uint32_t vertex = mappings->vertices[i].control_point;
        double total = 0;
        offsets[i] = count;
        for (size_t a = 0; a < primitive->attributes_count; ++a) {
            const cgltf_attribute *attribute = &primitive->attributes[a];
            if (attribute->type != cgltf_attribute_type_joints) continue;
            const cgltf_accessor *indices = attribute->data;
            const cgltf_accessor *weights = cgltf_find_accessor(primitive, cgltf_attribute_type_weights, attribute->index);
            if (weights == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            uint32_t set_joints[4];
            float set_weights[4];
            status = sulfur_gltf_accessor_read_u32(storage->document, indices - data->accessors, vertex, 1, set_joints, 4);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            status = read_floats(storage->document, weights, vertex, 1, set_weights, 4);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            for (unsigned component = 0; component < 4; ++component) {
                const float weight = set_weights[component];
                if (!isfinite(weight) || weight < 0 || set_joints[component] >= skin->joints_count) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (weight == 0) continue;
                influences[count++] = (sulfur_skin_influence){set_joints[component], weight};
                total += weight;
            }
        }
        for (uint32_t j = offsets[i]; j < count; ++j) influences[j].weight = (float)(influences[j].weight / total);
        if (i % 1024 == 0) {
            status = gltf_checkpoint(storage->document, storage->diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    offsets[vertices] = count;
    status = retain_array(storage, 1, sizeof(sulfur_scene_skin), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_scene_skin *descriptor = memory;
    *descriptor = (sulfur_scene_skin){.joints = joints, .joint_count = (uint32_t)skin->joints_count,
        .first_influence = offsets, .influences = influences, .influence_count = count,
        .joints_are_definitions = true, .allow_external_joints = true, .translation_only_mesh_frame = true,
        .skeleton_definition = skin->skeleton != NULL ? definitions[skin->skeleton - data->nodes] : UINT32_MAX};
    *out = descriptor;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mesh_variant(const scene_storage *storage, const cgltf_node *source,
    const uint32_t *definitions, scene_mesh_resource *mesh, uint32_t *index)
{
    sulfur_scene_mesh descriptor = mesh->descriptor;
    if (source->weights_count != 0 && source->weights_count != descriptor.morph_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const size_t skin_index = source->skin != NULL ? (size_t)(source->skin - storage->document->parsed->skins) : SIZE_MAX;
    size_t visited = 0;
    for (const scene_mesh_variant *variant = mesh->variants; variant != NULL; variant = variant->next) {
        if (++visited % 1024 == 0) {
            const sulfur_status status = gltf_checkpoint(storage->document, storage->diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (variant->source_skin != skin_index) continue;
        descriptor.skin = variant->skin;
        uint32_t channel = 0;
        for (; channel < descriptor.morph_count; ++channel) {
            const float weight = source->weights_count != 0 ? source->weights[channel] : descriptor.morphs[channel].default_weight;
            if (weight != variant->morphs[channel].default_weight) break;
        }
        if (channel == descriptor.morph_count) {
            *index = variant->index;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_status status;
    if (source->skin != NULL && descriptor.skin == NULL) {
        status = add_skin(storage, source, definitions, &mesh->mappings, &descriptor.skin);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    void *memory;
    if (source->weights_count != 0) {
        status = retain_array(storage, descriptor.morph_count, sizeof(sulfur_scene_morph), &memory);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_scene_morph *morphs = memory;
        for (uint32_t i = 0; i < descriptor.morph_count; ++i) {
            if (!isfinite(source->weights[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
            morphs[i] = descriptor.morphs[i];
            morphs[i].default_weight = source->weights[i];
        }
        descriptor.morphs = morphs;
    }
    if ((descriptor.skin != NULL || descriptor.morph_count != 0) &&
        mesh->descriptor.tangents == NULL && mesh->mappings.tangents != NULL) {
        status = retain_array(storage, mesh->mappings.vertex_count, sizeof(sulfur_vec3f), &memory);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_vec3f *tangents = memory;
        for (uint32_t i = 0; i < mesh->mappings.vertex_count; ++i) {
            const sulfur_vec4f t = mesh->mappings.tangents[i];
            tangents[i] = (sulfur_vec3f){t.x, t.y, t.z};
        }
        mesh->descriptor.tangents = tangents;
    }
    descriptor.tangents = mesh->descriptor.tangents;
    if (!asset_charge(storage->retained, 8 * sizeof(descriptor), storage->document->budget.limits.max_retained_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    status = sulfur_scene_add_mesh(storage->scene, &descriptor, index);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = retain_array(storage, 1, sizeof(scene_mesh_variant), &memory);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    scene_mesh_variant *variant = memory;
    *variant = (scene_mesh_variant){.next = mesh->variants, .source_skin = skin_index, .skin = descriptor.skin,
        .morphs = descriptor.morphs, .index = *index};
    mesh->variants = variant;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_material_variants(const scene_storage *storage, scene_mesh_resource *const *meshes,
    size_t temporary)
{
    const cgltf_data *data = storage->document->parsed;
    const size_t count = data->variants_count;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    sulfur_scene_material_variant *variants;
    if (count > temporary / sizeof(*variants)) return SULFUR_STATUS_INVALID_RANGE;
    const size_t descriptor_bytes = count * sizeof(*variants);
    temporary -= descriptor_bytes;
    variants = calloc(count, sizeof(*variants));
    if (variants == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    size_t retained = descriptor_bytes, binding_bytes = 0;
    const size_t limit = storage->document->budget.limits.max_retained_bytes;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < count; ++i) {
        variants[i].name = data->variants[i].name;
        if (!asset_charge(&retained, strlen(variants[i].name) + 1, limit)) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
    }
    sulfur_scene_material_variant_binding *bindings = NULL;
    for (unsigned pass = 0; pass < 2 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        for (size_t i = 0; i < data->meshes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const scene_mesh_resource *mesh = meshes[i];
            if (mesh == NULL) continue;
            status = gltf_checkpoint(storage->document, storage->diagnostic);
            for (uint32_t section = 0; section < mesh->descriptor.geometry.section_count &&
                status == SULFUR_STATUS_SUCCESS; ++section) {
                if (section != 0 && (section & 1023U) == 0) {
                    status = gltf_checkpoint(storage->document, storage->diagnostic);
                    if (status != SULFUR_STATUS_SUCCESS) break;
                }
                const uint32_t index = mesh->descriptor.geometry.sections[section].source.primitive;
                const cgltf_primitive *primitive = &data->meshes[i].primitives[index];
                if (primitive->mappings_count == 0) continue;
                for (const scene_mesh_variant *copy = mesh->variants; copy != NULL &&
                    status == SULFUR_STATUS_SUCCESS; copy = copy->next) {
                    for (size_t k = 0; k < primitive->mappings_count; ++k) {
                        const cgltf_material_mapping *mapping = &primitive->mappings[k];
                        sulfur_scene_material_variant *variant = &variants[mapping->variant];
                        if (pass == 0) {
                            if (variant->binding_count == UINT32_MAX ||
                                !asset_charge(&binding_bytes, sizeof(*bindings), temporary)) {
                                status = SULFUR_STATUS_INVALID_RANGE;
                                break;
                            }
                            ++variant->binding_count;
                        } else {
                            sulfur_scene_material_variant_binding *entry = (void *)variant->bindings;
                            entry[variant->binding_count++] = (sulfur_scene_material_variant_binding){copy->index,
                                section, (uint32_t)(mapping->material - data->materials)};
                        }
                    }
                }
            }
        }
        if (pass == 0 && status == SULFUR_STATUS_SUCCESS) {
            if (!asset_charge(&retained, binding_bytes, limit) ||
                !asset_charge(storage->retained, retained, limit)) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            if (binding_bytes != 0) {
                bindings = malloc(binding_bytes);
                if (bindings == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
            }
            size_t offset = 0;
            for (size_t i = 0; i < count; ++i) {
                variants[i].bindings = variants[i].binding_count != 0 ? bindings + offset : NULL;
                offset += variants[i].binding_count;
                variants[i].binding_count = 0;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_material_variants(storage->scene, variants, (uint32_t)count);
    }
    free(bindings);
    free(variants);
    return status;
}

typedef struct gltf_source_tables {
    sulfur_gltf_scene_sources public;
    sulfur_gltf_scene_source_node *nodes;
    sulfur_gltf_scene_source_channel *channels;
} gltf_source_tables;

static void release_sources(void *owned)
{
    gltf_source_tables *tables = owned;
    free(tables->channels);
    free(tables->nodes);
    free(tables);
}

static sulfur_status retain_sources(sulfur_scene *scene, const sulfur_gltf_document *document,
    size_t selection, const scene_node_entry *order, size_t count, const uint32_t *definitions,
    const uint32_t *camera_indices, const uint32_t *light_indices,
    size_t retained, sulfur_gltf_diagnostic *diagnostic, const sulfur_gltf_scene_sources **out)
{
    const cgltf_data *data = document->parsed;
    const size_t remaining = document->budget.limits.max_retained_bytes - retained;
    size_t bytes = sizeof(gltf_source_tables), channels = 0, visited = 0;
    if (remaining < bytes || count > (remaining - bytes) / sizeof(sulfur_gltf_scene_source_node)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bytes += count * sizeof(sulfur_gltf_scene_source_node);
    const size_t channel_limit = (remaining - bytes) / sizeof(sulfur_gltf_scene_source_channel);
    for (size_t i = 0; i < data->animations_count; ++i) {
        const cgltf_animation *animation = &data->animations[i];
        for (size_t j = 0; j < animation->channels_count; ++j) {
            size_t copies = 1U;
            if (animation_channel_layout(&animation->channels[j], definitions, order, camera_indices, light_indices,
                document, NULL, &copies) != 0U) {
                if (channels == channel_limit) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                ++channels;
            }
            if (++visited % 1024 == 0) {
                const sulfur_status status = gltf_checkpoint(document, diagnostic);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    gltf_source_tables *tables = calloc(1, sizeof(*tables));
    if (tables == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    tables->nodes = count != 0 ? calloc(count, sizeof(*tables->nodes)) : NULL;
    tables->channels = channels != 0 ? calloc(channels, sizeof(*tables->channels)) : NULL;
    if ((count != 0 && tables->nodes == NULL) || (channels != 0 && tables->channels == NULL)) {
        release_sources(tables);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < count; ++i) {
        sulfur_gltf_scene_source_node *source = &tables->nodes[order[i].definition];
        source->node = order[i].source;
        (void)sulfur_gltf_get_node_links(document, source->node, &source->links);
    }
    size_t channel = 0;
    for (size_t i = 0; i < data->animations_count && channel < channels; ++i) {
        const cgltf_animation *animation = &data->animations[i];
        for (size_t j = 0; j < animation->channels_count; ++j) {
            size_t copies = 1U;
            if (animation_channel_layout(&animation->channels[j], definitions, order, camera_indices, light_indices,
                document, NULL, &copies) == 0U) {
                continue;
            }
            sulfur_gltf_scene_source_channel *source = &tables->channels[channel];
            if (sulfur_gltf_get_animation_channel(document, i, j, &source->target) == SULFUR_STATUS_SUCCESS) {
                source->animation = i;
                source->channel = j;
                ++channel;
            }
        }
    }
    tables->public = (sulfur_gltf_scene_sources){.scene = selection, .nodes = tables->nodes, .node_count = count,
        .channels = tables->channels, .channel_count = channel,
        .accounted_bytes = retained + bytes + channels * sizeof(*tables->channels)};
    const sulfur_status status = sulfur_scene_own_resource(scene, tables, release_sources);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = &tables->public;
    } else {
        release_sources(tables);
    }
    return status;
}

static sulfur_status build_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out, const sulfur_gltf_scene_sources **sources, bool for_model)
{
    if (sources != NULL) {
        *sources = NULL;
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_gltf_diagnostic local;
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    sulfur_status status = sulfur_gltf_document_validate(document, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_gltf_document operation = *document;
    if (for_model) {
        operation.budget.deadline.running = document->load_deadline_started;
    } else {
        operation.budget.deadline = asset_deadline_start(document->budget.limits.max_duration_ms,
            document->budget.deadline.cancelled, document->budget.deadline.user);
    }
    document = &operation;
    const cgltf_data *data = document->parsed;
    const sulfur_gltf_diagnostic warning = *diagnostic;
    *diagnostic = (sulfur_gltf_diagnostic){0};
    snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s", document->source);
    if (data->scenes_count == 0) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, SULFUR_GLTF_NO_INDEX, "scenes",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_UNSUPPORTED, "Document contains no scene to instantiate");
    }
    if (selection == SULFUR_GLTF_NO_INDEX) {
        selection = data->scene != NULL ? (size_t)(data->scene - data->scenes) : 0;
    }
    if (selection >= data->scenes_count) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, selection, "scenes",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_RANGE, "Scene index is out of range");
    }
    const cgltf_scene *selected = &data->scenes[selection];
    const sulfur_asset_limits limits = document->budget.limits;
    size_t temporary = 0, retained = document->budget.retained;
    const size_t nodes = data->nodes_count, meshes = data->meshes_count;
    const size_t cameras = data->cameras_count, lights = data->lights_count;
    if (nodes > GLTF_MAX_NODES || meshes > UINT32_MAX || meshes > SIZE_MAX / sizeof(scene_mesh_resource *) ||
        !asset_charge(&temporary, nodes * (sizeof(scene_node_entry) + 2 * sizeof(uint32_t)), limits.max_temporary_bytes) ||
        !asset_charge(&temporary, meshes * sizeof(scene_mesh_resource *), limits.max_temporary_bytes) ||
        cameras > UINT32_MAX || cameras > SIZE_MAX / sizeof(uint32_t) ||
        !asset_charge(&temporary, cameras * sizeof(uint32_t), limits.max_temporary_bytes) ||
        lights > UINT32_MAX || lights > SIZE_MAX / sizeof(uint32_t) ||
        !asset_charge(&temporary, lights * sizeof(uint32_t), limits.max_temporary_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, selection, "scenes",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Scene exceeds conversion limits");
    }
    scene_node_entry *order = nodes != 0 ? calloc(nodes, sizeof(*order)) : NULL;
    uint32_t *definitions = nodes != 0 ? malloc(nodes * sizeof(*definitions)) : NULL;
    uint32_t *children = nodes != 0 ? malloc(nodes * sizeof(*children)) : NULL;
    scene_mesh_resource **mesh_resources = meshes != 0 ? calloc(meshes, sizeof(*mesh_resources)) : NULL;
    uint32_t *camera_indices = cameras != 0 ? calloc(cameras, sizeof(*camera_indices)) : NULL;
    uint32_t *light_indices = lights != 0 ? calloc(lights, sizeof(*light_indices)) : NULL;
    sulfur_scene *scene = NULL;
    if ((nodes != 0 && (order == NULL || definitions == NULL || children == NULL)) ||
        (meshes != 0 && mesh_resources == NULL) || (cameras != 0 && camera_indices == NULL) ||
        (lights != 0 && light_indices == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }

    if (nodes != 0) {
        memset(definitions, 0xff, nodes * sizeof(*definitions));
        memset(children, 0, nodes * sizeof(*children));
    }
    size_t joint_references = 0;
    for (size_t i = 0; i < data->skins_count; ++i) {
        const cgltf_skin *skin = &data->skins[i];
        for (size_t j = 0; j < skin->joints_count; ++j) {
            children[skin->joints[j] - data->nodes] = 1;
            if (++joint_references % 1024 == 0) {
                status = gltf_checkpoint(document, diagnostic);
                if (status != SULFUR_STATUS_SUCCESS) goto cleanup;
            }
        }
    }
    status = sulfur_scene_create(NULL, &scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_axes(scene, (sulfur_scene_axes){
            SULFUR_SCENE_AXIS_NEGATIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z}, 1.);
    }
    if (status == SULFUR_STATUS_SUCCESS && document->images != NULL) {
        gltf_images *resources = document->images;
        status = sulfur_scene_share_materials(scene, resources->materials, resources->material_count,
            resources->entries, resources->count, resources, gltf_release_images);
        if (status == SULFUR_STATUS_SUCCESS) {
            atomic_fetch_add_explicit(&resources->references, 1, memory_order_relaxed);
        }
    }
    const scene_storage storage = {scene, document, diagnostic, &retained};
    size_t count = selected->nodes_count;
    for (size_t i = 0; i < count; ++i) {
        order[i].source = (uint32_t)(selected->nodes[i] - data->nodes);
    }
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t source_index = order[i].source;
        const cgltf_node *source = &data->nodes[source_index];
        status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const size_t node_bytes = 4 * sizeof(sulfur_scene_node) + 128;
        const size_t name_bytes = source->name != NULL ? strlen(source->name) + 1 : 0;
        if (!asset_charge(&retained, node_bytes, limits.max_retained_bytes) ||
            !asset_charge(&retained, name_bytes, limits.max_retained_bytes)) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        sulfur_scene_node node = sulfur_scene_node_default();
        node.name = source->name;
        node.id = (uint64_t)source_index + 1;
        node.separate_rotation = true;
        node.joint = children[source_index] != 0;
        status = gltf_node_transform(source, &node);
        if (status != SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, source_index, "nodes.transform",
                SULFUR_ASSET_FAILURE_NONE, status, "Node transform is not a finite, decomposable affine transform");
            break;
        }
        bool visible = true;
        status = gltf_node_visibility(source, &visible);
        if (status != SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, source_index, "KHR_node_visibility",
                SULFUR_ASSET_FAILURE_NONE, status, "KHR_node_visibility visible must be a boolean");
            break;
        }
        node.visible = visible;
        if (source->camera != NULL) {
            const size_t camera = (size_t)(source->camera - data->cameras);
            if (camera_indices[camera] == 0) {
                uint32_t index;
                status = add_camera(scene, source->camera, &retained, limits.max_retained_bytes, &index);
                if (status != SULFUR_STATUS_SUCCESS) break;
                camera_indices[camera] = index + 1;
            }
            node.camera = camera_indices[camera] - 1;
        }
        if (source->light != NULL) {
            const size_t light = (size_t)(source->light - data->lights);
            if (light_indices[light] == 0) {
                uint32_t index;
                status = add_light(scene, source->light, &retained, limits.max_retained_bytes, &index);
                if (status != SULFUR_STATUS_SUCCESS) break;
                light_indices[light] = index + 1;
            }
            node.light = light_indices[light] - 1;
        }
        status = sulfur_scene_add_definition(scene, &node, &order[i].definition);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        definitions[source_index] = order[i].definition;
        for (size_t j = 0; j < source->children_count; ++j) {
            order[count++].source = (uint32_t)(source->children[j] - data->nodes);
        }
    }
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const scene_node_entry entry = order[i];
        const cgltf_node *source = &data->nodes[entry.source];
        if (source->mesh == NULL) continue;
        const size_t mesh = (size_t)(source->mesh - data->meshes);
        if (mesh_resources[mesh] == NULL) {
            status = build_mesh(&storage, mesh, limits.max_temporary_bytes - temporary, &mesh_resources[mesh]);
            if (status != SULFUR_STATUS_SUCCESS) break;
        }
        sulfur_scene_node node = *sulfur_scene_get_definition(scene, entry.definition);
        status = mesh_variant(&storage, source, definitions, mesh_resources[mesh], &node.mesh);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_definition(scene, entry.definition, &node);
        if (status != SULFUR_STATUS_SUCCESS && diagnostic->asset.status == SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, entry.source, "nodes.mesh",
                status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT : SULFUR_ASSET_FAILURE_NONE,
                status, "Cannot attach mesh and deformation resources to Scene node");
        }
    }
    for (size_t i = count; i != 0 && status == SULFUR_STATUS_SUCCESS; --i) {
        const scene_node_entry entry = order[i - 1];
        const cgltf_node *source = &data->nodes[entry.source];
        for (size_t j = 0; j < source->children_count; ++j) {
            children[j] = definitions[source->children[j] - data->nodes];
        }
        status = sulfur_scene_set_definition_children(scene, entry.definition, children, (uint32_t)source->children_count);
    }
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const scene_node_entry entry = order[i];
        const cgltf_node *source = &data->nodes[entry.source];
        if (source->has_mesh_gpu_instancing) {
            status = add_gpu_instances(&storage, source, &order[i], limits.max_temporary_bytes - temporary);
            if (status != SULFUR_STATUS_SUCCESS && diagnostic->asset.status == SULFUR_STATUS_SUCCESS) {
                gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, entry.source, "EXT_mesh_gpu_instancing",
                    status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT : SULFUR_ASSET_FAILURE_NONE,
                    status, "Cannot convert instanced mesh transforms");
            }
        }
    }
    for (size_t i = 0; i < selected->nodes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t root;
        status = sulfur_scene_instantiate(scene, order[i].definition, UINT32_MAX, &root);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_material_variants(&storage, mesh_resources, limits.max_temporary_bytes - temporary);
        if (status != SULFUR_STATUS_SUCCESS && diagnostic->asset.status == SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, selection, "KHR_materials_variants",
                status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT : SULFUR_ASSET_FAILURE_NONE,
                status, "Cannot publish material variant bindings for the selected Scene");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_animations(&storage, definitions, order, camera_indices, light_indices);
    }
    const sulfur_gltf_scene_sources *metadata = NULL;
    if (status == SULFUR_STATUS_SUCCESS && sources != NULL) {
        status = retain_sources(scene, document, selection, order, count, definitions, camera_indices, light_indices,
            retained, diagnostic, &metadata);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_checkpoint(document, diagnostic);
    }

cleanup:
    free(light_indices);
    free(camera_indices);
    free(mesh_resources);
    free(children);
    free(definitions);
    free(order);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_scene_get_asset(scene);
        *out = scene;
        if (sources != NULL) {
            *sources = metadata;
        }
        *diagnostic = warning;
    } else {
        sulfur_scene_destroy(scene);
        if (diagnostic->asset.status == SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, selection, "scenes",
                status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_ASSET_ALLOCATION_FAILED :
                status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT : SULFUR_ASSET_FAILURE_NONE,
                status, "Cannot publish selected scene");
        }
    }
    return status;
}


sulfur_status sulfur_gltf_build_scene_with_sources(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out, const sulfur_gltf_scene_sources **sources)
{
    return build_scene(document, selection, diagnostic, out, sources, false);
}

sulfur_status gltf_build_model_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out, const sulfur_gltf_scene_sources **sources)
{
    return build_scene(document, selection, diagnostic, out, sources, true);
}

sulfur_status sulfur_gltf_build_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out)
{
    return sulfur_gltf_build_scene_with_sources(document, selection, diagnostic, out, NULL);
}
