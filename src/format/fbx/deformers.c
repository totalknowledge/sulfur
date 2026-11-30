#include "fbx_internal.h"

#include <sulfur/animation.h>

#include <math.h>
#include <string.h>

static sulfur_status fbx_skin(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result)
{
    if (mesh->skin_deformers.count == 0U) return SULFUR_STATUS_SUCCESS;
    const ufbx_skin_deformer *skin = mesh->skin_deformers.data[0];
    if (mesh->skin_deformers.count != 1U || (skin->skinning_method != UFBX_SKINNING_METHOD_LINEAR &&
            skin->skinning_method != UFBX_SKINNING_METHOD_RIGID)) {
        return fbx_fail(import, SULFUR_STATUS_UNSUPPORTED, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, "unsupported skinning mode");
    }
    if (skin->clusters.count > import->config.max_joints - import->joints) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "joint count limit exceeded");
    }
    import->joints += skin->clusters.count;
    const uint32_t vertex_count = result->geometry.vertex_count;
    sulfur_scene_skin *output = fbx_alloc(import, 1U, sizeof(*output));
    sulfur_skin_joint *joints = fbx_alloc(import, skin->clusters.count, sizeof(*joints));
    uint32_t *offsets = fbx_alloc(import, (size_t)vertex_count + 1U, sizeof(*offsets));
    if (import->status != SULFUR_STATUS_SUCCESS) return import->status;
    for (size_t i = 0U; i < skin->clusters.count; ++i) {
        const ufbx_skin_cluster *cluster = skin->clusters.data[i];
        const ufbx_dom_node *mode = cluster->element.dom_node != NULL ? ufbx_dom_find(cluster->element.dom_node, "Mode") : NULL;
        if (mode != NULL && mode->values.count != 0U &&
            (mode->values.data[0].value_str.data == NULL || strcmp(mode->values.data[0].value_str.data, "Normalize") != 0)) {
            return fbx_fail(import, SULFUR_STATUS_UNSUPPORTED, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED,
                "non-normalized or additive skin clusters are unsupported");
        }
        if (cluster->bone_node == NULL || cluster->bone_node->typed_id >= import->source->nodes.count) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "skin has an invalid joint");
        }
        sulfur_skin_joint *joint = &joints[i];
        joint->node = cluster->bone_node->typed_id;
        joint->bind_world = fbx_matrix(cluster->bind_to_world);
        joint->geometry_to_joint = fbx_matrix(cluster->geometry_to_bone);
        if (!fbx_finite_matrix(joint->bind_world) || !fbx_finite_matrix(joint->geometry_to_joint) ||
            sulfur_mat4f_inverse(joint->bind_world, &joint->inverse_bind) != SULFUR_STATUS_SUCCESS) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "invalid inverse bind matrix");
        }
    }
    for (uint32_t i = 0U; i < vertex_count; ++i) {
        if (result->control_points[i] >= skin->vertices.count) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "invalid skin control point");
        }
        const ufbx_skin_vertex v = skin->vertices.data[result->control_points[i]];
        const uint32_t n = v.num_weights > import->config.max_influences ? import->config.max_influences : v.num_weights;
        if (n > UINT32_MAX - offsets[i] || v.weight_begin > skin->weights.count ||
            v.num_weights > skin->weights.count - v.weight_begin) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "invalid skin weights");
        }
        offsets[i + 1U] = offsets[i] + n;
    }
    if (skin->max_weights_per_vertex > import->config.max_influences) {
        fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_LIMIT, "reduced skin weights to the strongest configured influences");
    }
    sulfur_skin_influence *weights = fbx_alloc(import, offsets[vertex_count], sizeof(*weights));
    if (import->status != SULFUR_STATUS_SUCCESS) return import->status;
    for (uint32_t i = 0U; i < vertex_count; ++i) {
        const ufbx_skin_vertex v = skin->vertices.data[result->control_points[i]];
        const uint32_t first = offsets[i], count = offsets[i + 1U] - first;
        double total = 0.0;
        for (uint32_t j = 0U; j < v.num_weights; ++j) {
            const ufbx_skin_weight weight = skin->weights.data[v.weight_begin + j];
            if (weight.cluster_index >= skin->clusters.count || !isfinite(weight.weight) || weight.weight < 0.0) {
                return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "invalid skin influence");
            }
            if (j < count) total += weight.weight;
        }
        if (count != 0U && (!(total > 0.0) || !isfinite(total))) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_SKELETON, "invalid skin influence sum");
        }
        for (uint32_t j = 0U; j < count; ++j) {
            const ufbx_skin_weight weight = skin->weights.data[v.weight_begin + j];
            weights[first + j] = (sulfur_skin_influence){weight.cluster_index, (float)(weight.weight / total)};
        }
    }
    *output = (sulfur_scene_skin){.joints = joints, .joint_count = (uint32_t)skin->clusters.count,
        .first_influence = offsets, .influences = weights, .influence_count = offsets[vertex_count]};
    result->skin = output;
    return SULFUR_STATUS_SUCCESS;
}

static void fbx_morph_shape(fbx_import *import, const ufbx_blend_keyframe *key, const sulfur_scene_mesh *mesh,
    sulfur_morph_shape *target)
{
    const ufbx_blend_shape *shape = key->shape;
    if (shape == NULL) {
        fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "blend key has no shape");
        return;
    }
    const uint32_t count = mesh->geometry.vertex_count;
    sulfur_vec3f *positions = fbx_alloc(import, count, sizeof(*positions));
    sulfur_vec3f *normals = fbx_alloc(import, shape->normal_offsets.count != 0U ? count : 0U, sizeof(*normals));
    target->name = fbx_string(import, shape->name);
    target->weight = (float)key->target_weight;
    target->positions = positions;
    target->normals = normals;
    for (uint32_t i = 0U; i < count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = ufbx_get_blend_shape_offset_index(shape, mesh->control_points[i]);
        if (index == UFBX_NO_INDEX) continue;
        if (index >= shape->position_offsets.count || (normals != NULL && index >= shape->normal_offsets.count)) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "invalid blend shape offset");
            break;
        }
        positions[i] = fbx_vec3(shape->position_offsets.data[index]);
        if (normals != NULL) normals[i] = fbx_vec3(shape->normal_offsets.data[index]);
        if (!fbx_finite3(positions[i]) || (normals != NULL && !fbx_finite3(normals[i]))) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "nonfinite blend shape offset");
        }
    }
}

static sulfur_status fbx_morphs(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result)
{
    size_t count = 0U;
    for (size_t i = 0U; i < mesh->blend_deformers.count; ++i) {
        const size_t channels = mesh->blend_deformers.data[i]->channels.count;
        if (channels > import->config.max_morph_targets - count) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "morph channel limit exceeded");
        }
        count += channels;
    }
    sulfur_scene_morph *morphs = fbx_alloc(import, count, sizeof(*morphs));
    size_t next = 0U;
    for (size_t i = 0U; i < mesh->blend_deformers.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_blend_deformer *deformer = mesh->blend_deformers.data[i];
        for (size_t j = 0U; j < deformer->channels.count && import->status == SULFUR_STATUS_SUCCESS; ++j) {
            const ufbx_blend_channel *channel = deformer->channels.data[j];
            const size_t keys = channel->keyframes.count;
            if (keys > import->config.max_morph_targets - import->morph_targets) {
                return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "morph target limit exceeded");
            }
            import->morph_targets += keys;
            sulfur_scene_morph *out = &morphs[next++];
            sulfur_morph_shape *shapes = fbx_alloc(import, keys, sizeof(*shapes));
            out->id = channel->element_id;
            out->name = fbx_string(import, channel->name);
            out->shapes = shapes;
            out->shape_count = (uint32_t)keys;
            float previous = -INFINITY;
            for (size_t k = 0U; k < keys && import->status == SULFUR_STATUS_SUCCESS; ++k) {
                const float weight = (float)channel->keyframes.data[k].target_weight;
                if (!isfinite(weight) || weight == 0.f || weight <= previous) {
                    return fbx_fail(import, SULFUR_STATUS_UNSUPPORTED, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED,
                        "morph target weights must be nonzero and strictly increasing");
                }
                fbx_morph_shape(import, &channel->keyframes.data[k], result, &shapes[k]);
                previous = weight;
            }
            const float initial = (float)channel->weight;
            if (!isfinite(initial)) {
                return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_ANIMATION, "nonfinite blend channel weight");
            }
            out->min_weight = keys != 0U ? fminf(0.f, shapes[0].weight) : 0.f;
            out->max_weight = fmaxf(0.f, previous);
            out->default_weight = initial;
        }
    }
    result->morphs = morphs;
    result->morph_count = (uint32_t)count;
    return import->status;
}

sulfur_status fbx_convert_deformers(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result)
{
    if (result->geometry.vertex_count == 0U) return SULFUR_STATUS_SUCCESS;
    if (import->config.load_skeletons && fbx_skin(import, mesh, result) != SULFUR_STATUS_SUCCESS) return import->status;
    if (import->config.load_morphs) return fbx_morphs(import, mesh, result);
    return import->status;
}
