#include <sulfur/animation.h>
#include <sulfur/math/transform.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_scene_instance {
    const sulfur_scene_asset *asset;
    sulfur_mat4f root;
    sulfur_mat4f *local;
    sulfur_mat4f *world;
    sulfur_scene_transform *samples[2];
    uint8_t *animated[2];
    size_t *morph_offsets;
    size_t *material_offsets;
    uint32_t *materials;
    float *morphs[2];
};

static bool valid_matrix(sulfur_mat4f m)
{
    for (unsigned i = 0U; i < 16U; ++i) if (!isfinite(m.m[i])) return false;
    return m.m[12] == 0.f && m.m[13] == 0.f && m.m[14] == 0.f && m.m[15] == 1.f;
}

static const sulfur_scene_mesh *node_mesh(const sulfur_scene_instance *instance, uint32_t node)
{
    if (instance == NULL || node >= instance->asset->node_count) return NULL;
    const uint32_t index = instance->asset->nodes[node].mesh;
    return index < instance->asset->mesh_count ? &instance->asset->meshes[index] : NULL;
}

sulfur_status sulfur_scene_instance_create(const sulfur_scene_asset *asset, sulfur_scene_instance **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (asset == NULL || asset->node_count == 0U || asset->nodes == NULL ||
        (asset->mesh_count != 0U && asset->meshes == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const size_t count = asset->node_count;
    size_t morph_count = 0U, material_count = 0U;
    for (size_t i = 0U; i < count; ++i) {
        const sulfur_scene_node *node = &asset->nodes[i];
        if ((node->parent != UINT32_MAX && node->parent >= i) || !valid_matrix(node->local) ||
            !valid_matrix(node->geometry_to_node) || (node->mesh != UINT32_MAX && node->mesh >= asset->mesh_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (node->mesh != UINT32_MAX) {
            const sulfur_scene_mesh *mesh = &asset->meshes[node->mesh];
            if (mesh->morph_count > SIZE_MAX / sizeof(float) - morph_count ||
                (mesh->morph_count != 0U && mesh->morphs == NULL)) return SULFUR_STATUS_INVALID_RANGE;
            if (mesh->geometry.section_count > SIZE_MAX / sizeof(uint32_t) - material_count ||
                (mesh->geometry.section_count != 0U && mesh->geometry.sections == NULL) ||
                (node->material_count != 0U && node->materials == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
            morph_count += mesh->morph_count;
            material_count += mesh->geometry.section_count;
        }
    }
    if (count >= SIZE_MAX / sizeof(sulfur_mat4f)) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_scene_instance *instance = calloc(1U, sizeof(*instance));
    if (instance == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    instance->asset = asset;
    instance->root = sulfur_mat4f_identity();
    instance->local = calloc(count, sizeof(*instance->local));
    instance->world = calloc(count, sizeof(*instance->world));
    instance->morph_offsets = calloc(count + 1U, sizeof(*instance->morph_offsets));
    instance->material_offsets = calloc(count + 1U, sizeof(*instance->material_offsets));
    instance->materials = calloc(material_count == 0U ? 1U : material_count, sizeof(*instance->materials));
    for (unsigned i = 0; i < 2U; ++i) {
        instance->samples[i] = calloc(count, sizeof(*instance->samples[i]));
        instance->animated[i] = calloc(count, sizeof(*instance->animated[i]));
        instance->morphs[i] = calloc(morph_count == 0U ? 1U : morph_count, sizeof(*instance->morphs[i]));
    }
    if (instance->local == NULL || instance->world == NULL || instance->morph_offsets == NULL ||
        instance->material_offsets == NULL || instance->materials == NULL ||
        instance->samples[0] == NULL || instance->samples[1] == NULL ||
        instance->animated[0] == NULL || instance->animated[1] == NULL ||
        instance->morphs[0] == NULL || instance->morphs[1] == NULL) {
        sulfur_scene_instance_destroy(instance);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_scene_mesh *mesh = node_mesh(instance, i);
        instance->morph_offsets[i + 1U] = instance->morph_offsets[i] + (mesh != NULL ? mesh->morph_count : 0U);
        const uint32_t sections = mesh != NULL ? mesh->geometry.section_count : 0U;
        instance->material_offsets[i + 1U] = instance->material_offsets[i] + sections;
        for (uint32_t j = 0U; j < sections; ++j) {
            const sulfur_scene_node *node = &asset->nodes[i];
            const uint32_t slot = mesh->material_slots != NULL ? mesh->material_slots[j] : UINT32_MAX;
            const uint32_t material = slot < node->material_count ? node->materials[slot] : mesh->geometry.sections[j].material;
            if (material != UINT32_MAX && material >= mesh->geometry.material_count) {
                sulfur_scene_instance_destroy(instance);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            instance->materials[instance->material_offsets[i] + j] = material;
        }
    }
    sulfur_scene_instance_reset(instance);
    const sulfur_status status = sulfur_scene_instance_update(instance);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_instance_destroy(instance);
        return status;
    }
    *out = instance;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_instance_destroy(sulfur_scene_instance *instance)
{
    if (instance != NULL) {
        for (unsigned i = 0; i < 2U; ++i) {
            free(instance->samples[i]);
            free(instance->animated[i]);
            free(instance->morphs[i]);
        }
        free(instance->morph_offsets);
        free(instance->materials);
        free(instance->material_offsets);
        free(instance->local);
        free(instance->world);
        free(instance);
    }
}

static void reset_sample(sulfur_scene_instance *instance, unsigned sample)
{
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) {
        instance->samples[sample][i] = instance->asset->nodes[i].rest;
        instance->animated[sample][i] = 0U;
        const sulfur_scene_mesh *mesh = node_mesh(instance, i);
        if (mesh == NULL) continue;
        for (uint32_t j = 0; j < mesh->morph_count; ++j) {
            instance->morphs[sample][instance->morph_offsets[i] + j] = mesh->morphs[j].default_weight;
        }
    }
}

void sulfur_scene_instance_reset(sulfur_scene_instance *instance)
{
    if (instance != NULL) {
        reset_sample(instance, 0U);
        for (uint32_t i = 0U; i < instance->asset->node_count; ++i) {
            instance->local[i] = instance->asset->nodes[i].local;
        }
    }
}

sulfur_status sulfur_scene_instance_set_root(sulfur_scene_instance *instance, sulfur_mat4f transform)
{
    if (instance == NULL || !valid_matrix(transform)) return SULFUR_STATUS_INVALID_ARGUMENT;
    instance->root = transform;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_local(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4f transform)
{
    if (instance == NULL || node >= instance->asset->node_count || !valid_matrix(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    instance->local[node] = transform;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_update(sulfur_scene_instance *instance)
{
    if (instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) {
        const uint32_t parent = instance->asset->nodes[i].parent;
        instance->world[i] = sulfur_mat4f_mul(parent == UINT32_MAX ? instance->root : instance->world[parent], instance->local[i]);
        if (!valid_matrix(instance->world[i])) return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_node(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *local, sulfur_mat4f *world, sulfur_mat4f *geometry_world)
{
    if (instance == NULL || node >= instance->asset->node_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (local != NULL) *local = instance->local[node];
    if (world != NULL) *world = instance->world[node];
    if (geometry_world != NULL) {
        *geometry_world = sulfur_mat4f_mul(instance->world[node], instance->asset->nodes[node].geometry_to_node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_material(sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t material)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance,node);
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (material != UINT32_MAX && material >= mesh->geometry.material_count)) return SULFUR_STATUS_INVALID_ARGUMENT;
    instance->materials[instance->material_offsets[node] + section] = material;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_material(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t *material)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance,node);
    if (mesh == NULL || material == NULL || section >= mesh->geometry.section_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    *material = instance->materials[instance->material_offsets[node] + section];
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_asset *sulfur_scene_instance_get_asset(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->asset : NULL;
}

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
        uint32_t node = track->index;
        while (node != UINT32_MAX) {
            if (node >= count) return SULFUR_STATUS_INVALID_ARGUMENT;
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
        if (match >= target->node_count) return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_MISSING_NODE,i,NULL,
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

static sulfur_status evaluate_sample(sulfur_scene_instance *instance, const sulfur_animation_sample *sample, unsigned slot)
{
    reset_sample(instance, slot);
    if (sample == NULL || sample->clip == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_clip *clip = sample->clip;
    if (!isfinite(sample->time) || (clip->track_count != 0U && clip->tracks == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_SCALAR) continue;
        uint32_t node = track->index;
        if (sample->node_mapping != NULL) {
            if (node >= sample->mapping_count) return SULFUR_STATUS_INVALID_ARGUMENT;
            node = sample->node_mapping[node];
        }
        if (node >= instance->asset->node_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_vec4f value;
        sulfur_status status = sulfur_animation_track_sample(track, sample->time, &value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_scene_transform *transform = &instance->samples[slot][node];
        const sulfur_vec3f vector = {value.x, value.y, value.z};
        switch (track->target) {
        case SULFUR_ANIMATION_TRANSLATION: transform->translation = vector; break;
        case SULFUR_ANIMATION_SCALE: transform->scale = vector; break;
        case SULFUR_ANIMATION_ROTATION:
            transform->rotation = (sulfur_quatf){value.x, value.y, value.z, value.w}; break;
        case SULFUR_ANIMATION_MORPH: {
            const sulfur_scene_mesh *mesh = node_mesh(instance, node);
            if (mesh == NULL || track->channel >= mesh->morph_count || !isfinite(value.x)) return SULFUR_STATUS_INVALID_ARGUMENT;
            instance->morphs[slot][instance->morph_offsets[node] + track->channel] = value.x;
            continue;
        }
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        instance->animated[slot][node] = 1U;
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
    if (instance == NULL || !isfinite(blend) || blend < 0.f || blend > 1.f) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = evaluate_sample(instance, first, 0U);
    if (status == SULFUR_STATUS_SUCCESS && blend != 0.f) status = evaluate_sample(instance, second, 1U);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t node = 0; node < instance->asset->node_count; ++node) {
        if (instance->animated[0][node] == 0U && (blend == 0.f || instance->animated[1][node] == 0U)) {
            instance->local[node] = instance->asset->nodes[node].local;
            continue;
        }
        sulfur_scene_transform transform = instance->samples[0][node];
        if (blend != 0.f) {
            const sulfur_scene_transform other = instance->samples[1][node];
            transform.translation = mix(transform.translation, other.translation, blend);
            transform.scale = mix(transform.scale, other.scale, blend);
            status = sulfur_quatf_slerp(transform.rotation, other.rotation, blend, &transform.rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        sulfur_mat4f rotation;
        status = sulfur_quatf_to_mat4(transform.rotation, &rotation);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        instance->local[node] = sulfur_mat4f_mul(sulfur_transform_translation_f32(transform.translation),
            sulfur_mat4f_mul(rotation, sulfur_transform_scale_f32(transform.scale)));
    }
    if (blend != 0.f) {
        const size_t n = instance->morph_offsets[instance->asset->node_count];
        for (size_t i = 0; i < n; ++i) {
            instance->morphs[0][i] = instance->morphs[0][i] * (1.f - blend) + instance->morphs[1][i] * blend;
        }
    }
    return sulfur_scene_instance_update(instance);
}

sulfur_status sulfur_scene_instance_set_morph(sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float weight)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance, node);
    if (mesh == NULL || channel >= mesh->morph_count || !isfinite(weight)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_morph *morph = &mesh->morphs[channel];
    if (weight < morph->min_weight || weight > morph->max_weight) return SULFUR_STATUS_INVALID_RANGE;
    instance->morphs[0][instance->morph_offsets[node] + channel] = weight;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_morph(const sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float *weight)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance, node);
    if (mesh == NULL || channel >= mesh->morph_count || weight == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *weight = instance->morphs[0][instance->morph_offsets[node] + channel];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_skin_palette(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *positions, sulfur_mat3f *normals, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance, node);
    if (mesh == NULL || mesh->skin == NULL || positions == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_skin *skin = mesh->skin;
    if (capacity < skin->joint_count || (skin->joint_count != 0U && skin->joints == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    const sulfur_mat4f mesh_world = sulfur_mat4f_mul(instance->world[node], instance->asset->nodes[node].geometry_to_node);
    sulfur_mat4f mesh_inverse;
    sulfur_status status = sulfur_mat4f_inverse(mesh_world, &mesh_inverse);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0U; i < skin->joint_count; ++i) {
        const sulfur_skin_joint *joint = &skin->joints[i];
        if (joint->node >= instance->asset->node_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        positions[i] = sulfur_mat4f_mul(mesh_inverse,
            sulfur_mat4f_mul(instance->world[joint->node], joint->geometry_to_joint));
        if (!valid_matrix(positions[i])) return SULFUR_STATUS_INVALID_RANGE;
        if (normals != NULL) {
            status = sulfur_transform_normal_matrix_f32(positions[i], &normals[i]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void apply_shape(const sulfur_morph_shape *shape, uint32_t count, float weight,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    if (shape == NULL || weight == 0.f) return;
    sulfur_vec3f *outputs[] = {positions, normals, tangents};
    const sulfur_vec3f *offsets[] = {shape->positions, shape->normals, shape->tangents};
    for (size_t component = 0U; component < 3U; ++component) {
        if (outputs[component] == NULL || offsets[component] == NULL) continue;
        for (uint32_t i = 0U; i < count; ++i) {
            outputs[component][i] = sulfur_vec3f_add(outputs[component][i], sulfur_vec3f_scale(offsets[component][i], weight));
        }
    }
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
        const float weight = instance->morphs[0][instance->morph_offsets[node] + c];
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
    const sulfur_mat3f *normal_palette, uint32_t count, sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    if (skin->first_influence == NULL || (skin->influence_count != 0U && skin->influences == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0U; i < count; ++i) {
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

sulfur_status sulfur_scene_deform_cpu(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = node_mesh(instance, node);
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
            if (status == SULFUR_STATUS_SUCCESS) status = skin_vertices(mesh->skin, palette, normal_palette, count, positions, normals, tangents);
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
