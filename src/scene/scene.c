#include "scene_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct node_state {
    uint32_t parent;
    bool dirty, changed, visible, resolved_visible;
};

struct spatial_state {
    sulfur_scene_placement placement;
    sulfur_mat4d local, world;
    uint64_t frame_revision;
    bool precise_local;
};

struct sulfur_scene_instance {
    const sulfur_scene_asset *asset;
    sulfur_mat4f root, *local, *world;
    sulfur_mat4d root64;
    struct node_state *nodes;
    struct spatial_state *spatial;
    size_t *morph_offsets, *material_offsets;
    uint32_t *materials;
    float *morphs;
    void *evaluation_workspace;
    void (*release_workspace)(void *);
    double time;
    uint64_t revision;
    uint32_t dirty_from, updated, framed;
    bool full_update;
};

struct sulfur_scene {
    sulfur_scene_asset asset;
    uint32_t node_capacity, mesh_capacity, camera_capacity, light_capacity;
    bool sealed;
};

static bool valid_node(const sulfur_scene_instance *instance, uint32_t node)
{
    return instance != NULL && node < instance->asset->node_count;
}

static bool valid_placement(const sulfur_scene_placement *placement)
{
    return isfinite(placement->position.x) && isfinite(placement->position.y) && isfinite(placement->position.z);
}

const sulfur_scene_mesh *sulfur_scene_node_mesh(const sulfur_scene_instance *instance, uint32_t node)
{
    if (!valid_node(instance, node)) {
        return NULL;
    }
    const uint32_t index = instance->asset->nodes[node].mesh;
    return index < instance->asset->mesh_count ? &instance->asset->meshes[index] : NULL;
}

const size_t *sulfur_scene_morph_offsets(const sulfur_scene_instance *instance)
{
    return instance->morph_offsets;
}

void *sulfur_scene_get_evaluation_workspace(const sulfur_scene_instance *instance)
{
    return instance->evaluation_workspace;
}

void sulfur_scene_set_evaluation_workspace(sulfur_scene_instance *instance, void *workspace, void (*release)(void *))
{
    instance->evaluation_workspace = workspace;
    instance->release_workspace = release;
}

bool sulfur_scene_has_precise_transforms(const sulfur_scene_instance *instance)
{
    return instance->spatial != NULL;
}

void sulfur_scene_commit_morphs(sulfur_scene_instance *instance, const float *values)
{
    const size_t count = instance->morph_offsets[instance->asset->node_count];
    if (count != 0U && memcmp(instance->morphs, values, count * sizeof(*values)) != 0) {
        memcpy(instance->morphs, values, count * sizeof(*values));
        ++instance->revision;
    }
}

static void dirty(sulfur_scene_instance *instance, uint32_t node)
{
    instance->nodes[node].dirty = true;
    if (node < instance->dirty_from) {
        instance->dirty_from = node;
    }
}

static void dirty_all(sulfur_scene_instance *instance)
{
    instance->full_update = true;
    instance->dirty_from = 0U;
}

static sulfur_status enable_spatial(sulfur_scene_instance *instance)
{
    if (instance->spatial == NULL) {
        instance->spatial = calloc(instance->asset->node_count, sizeof(*instance->spatial));
        if (instance->spatial == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        instance->root64 = sulfur_transform_widen_f32(instance->root);
        for (uint32_t i = 0U; i < instance->asset->node_count; ++i) {
            instance->spatial[i].placement = instance->asset->nodes[i].placement;
            instance->spatial[i].world = sulfur_transform_widen_f32(instance->world[i]);
        }
        dirty_all(instance);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_node_associations(const sulfur_scene_asset *asset, const sulfur_scene_node *node, uint32_t index)
{
    return (node->parent == UINT32_MAX || node->parent < index) &&
        (node->mesh == UINT32_MAX || node->mesh < asset->mesh_count) &&
        (node->camera == UINT32_MAX || node->camera < asset->camera_count) &&
        (node->light == UINT32_MAX || node->light < asset->light_count) &&
        sulfur_transform_is_affine_f32(node->local) && sulfur_transform_is_affine_f32(node->geometry_to_node) &&
        valid_placement(&node->placement);
}

sulfur_status sulfur_scene_instance_create(const sulfur_scene_asset *asset, sulfur_scene_instance **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (asset == NULL || asset->node_count == 0U || asset->nodes == NULL ||
        (asset->mesh_count != 0U && asset->meshes == NULL) ||
        (asset->camera_count != 0U && asset->cameras == NULL) ||
        (asset->light_count != 0U && asset->lights == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t count = asset->node_count;
    size_t morph_count = 0U, material_count = 0U;
    bool spatial = false;
    for (uint32_t i = 0U; i < count; ++i) {
        const sulfur_scene_node *node = &asset->nodes[i];
        if (!valid_node_associations(asset, node, i)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        spatial |= node->placement.enabled || node->placement.frame != NULL;
        if (node->mesh != UINT32_MAX) {
            const sulfur_scene_mesh *mesh = &asset->meshes[node->mesh];
            if (mesh->morph_count > SIZE_MAX / sizeof(float) - morph_count ||
                (mesh->morph_count != 0U && mesh->morphs == NULL)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (mesh->geometry.section_count > SIZE_MAX / sizeof(uint32_t) - material_count ||
                (mesh->geometry.section_count != 0U && mesh->geometry.sections == NULL) ||
                (node->material_count != 0U && node->materials == NULL)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            morph_count += mesh->morph_count;
            material_count += mesh->geometry.section_count;
        }
    }
    if (count >= SIZE_MAX / sizeof(sulfur_mat4f) || (spatial && count >= SIZE_MAX / sizeof(struct spatial_state))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_instance *instance = calloc(1U, sizeof(*instance));
    if (instance == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    instance->asset = asset;
    instance->root = sulfur_mat4f_identity();
    instance->local = calloc(count, sizeof(*instance->local));
    instance->world = calloc(count, sizeof(*instance->world));
    instance->nodes = calloc(count, sizeof(*instance->nodes));
    instance->morph_offsets = calloc(count + 1U, sizeof(*instance->morph_offsets));
    instance->material_offsets = calloc(count + 1U, sizeof(*instance->material_offsets));
    instance->materials = material_count != 0U ? calloc(material_count, sizeof(*instance->materials)) : NULL;
    instance->morphs = morph_count != 0U ? calloc(morph_count, sizeof(*instance->morphs)) : NULL;
    if (instance->local == NULL || instance->world == NULL || instance->nodes == NULL ||
        instance->morph_offsets == NULL || instance->material_offsets == NULL ||
        (material_count != 0U && instance->materials == NULL) || (morph_count != 0U && instance->morphs == NULL) ||
        (spatial && enable_spatial(instance) != SULFUR_STATUS_SUCCESS)) {
        sulfur_scene_instance_destroy(instance);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, i);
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
        if (instance->release_workspace != NULL) {
            instance->release_workspace(instance->evaluation_workspace);
        }
        free(instance->spatial);
        free(instance->nodes);
        free(instance->morphs);
        free(instance->morph_offsets);
        free(instance->materials);
        free(instance->material_offsets);
        free(instance->local);
        free(instance->world);
        free(instance);
    }
}

void sulfur_scene_instance_reset(sulfur_scene_instance *instance)
{
    if (instance == NULL) {
        return;
    }
    instance->framed = 0U;
    for (uint32_t i = 0U; i < instance->asset->node_count; ++i) {
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        instance->local[i] = node->local;
        instance->nodes[i] = (struct node_state){.parent = node->parent, .visible = node->visible};
        if (instance->spatial != NULL) {
            instance->spatial[i] = (struct spatial_state){.placement = node->placement};
            instance->framed += node->placement.frame != NULL;
        }
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, i);
        if (mesh != NULL) {
            for (uint32_t j = 0U; j < mesh->morph_count; ++j) {
                instance->morphs[instance->morph_offsets[i] + j] = mesh->morphs[j].default_weight;
            }
        }
    }
    dirty_all(instance);
}

sulfur_status sulfur_scene_instance_set_root(sulfur_scene_instance *instance, sulfur_mat4f transform)
{
    if (instance == NULL || !sulfur_transform_is_affine_f32(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->spatial != NULL) {
        return sulfur_scene_instance_set_root_f64(instance, sulfur_transform_widen_f32(transform));
    }
    if (memcmp(&instance->root, &transform, sizeof(transform)) != 0) {
        instance->root = transform;
        dirty_all(instance);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_root_f64(sulfur_scene_instance *instance, sulfur_mat4d transform)
{
    if (instance == NULL || !sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = enable_spatial(instance);
    if (status == SULFUR_STATUS_SUCCESS && memcmp(&instance->root64, &transform, sizeof(transform)) != 0) {
        instance->root64 = transform;
        dirty_all(instance);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_local(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4f transform)
{
    if (!valid_node(instance, node) || !sulfur_transform_is_affine_f32(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool precise = instance->spatial != NULL && instance->spatial[node].precise_local;
    if (precise || memcmp(&instance->local[node], &transform, sizeof(transform)) != 0) {
        instance->local[node] = transform;
        if (precise) {
            instance->spatial[node].precise_local = false;
        }
        dirty(instance, node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_local_f64(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d transform)
{
    if (!valid_node(instance, node) || !sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = enable_spatial(instance);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct spatial_state *state = &instance->spatial[node];
        if (!state->precise_local || memcmp(&state->local, &transform, sizeof(transform)) != 0) {
            state->local = transform;
            state->precise_local = true;
            dirty(instance, node);
        }
    }
    return status;
}

sulfur_status sulfur_scene_instance_get_local_f64(const sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d *local)
{
    if (!valid_node(instance, node) || local == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *local = instance->spatial != NULL && instance->spatial[node].precise_local ? instance->spatial[node].local :
        sulfur_transform_widen_f32(instance->local[node]);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_placement(sulfur_scene_instance *instance, uint32_t node,
    const sulfur_scene_placement *placement)
{
    if (!valid_node(instance, node) || placement == NULL || !valid_placement(placement)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!placement->enabled && placement->frame == NULL && instance->spatial == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = enable_spatial(instance);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_placement *current = &instance->spatial[node].placement;
        if (current->enabled != placement->enabled || current->coordinates != placement->coordinates ||
            current->frame != placement->frame || current->revision != placement->revision ||
            current->position.x != placement->position.x || current->position.y != placement->position.y ||
            current->position.z != placement->position.z) {
            instance->framed -= current->frame != NULL;
            instance->framed += placement->frame != NULL;
            *current = *placement;
            dirty(instance, node);
        }
    }
    return status;
}

sulfur_status sulfur_scene_instance_get_placement(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_scene_placement *placement)
{
    if (!valid_node(instance, node) || placement == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *placement = instance->spatial != NULL ? instance->spatial[node].placement : instance->asset->nodes[node].placement;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_parent(sulfur_scene_instance *instance, uint32_t node, uint32_t parent)
{
    if (!valid_node(instance, node) || (parent != UINT32_MAX && parent >= node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->nodes[node].parent != parent) {
        instance->nodes[node].parent = parent;
        dirty(instance, node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_visible(sulfur_scene_instance *instance, uint32_t node, bool visible)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->nodes[node].visible != visible) {
        instance->nodes[node].visible = visible;
        dirty(instance, node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_visible(const sulfur_scene_instance *instance, uint32_t node, bool *visible)
{
    if (!valid_node(instance, node) || visible == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *visible = instance->nodes[node].resolved_visible;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_invalidate(sulfur_scene_instance *instance, uint32_t node)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dirty(instance, node);
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_coordinate_system *sulfur_scene_placement_system(const sulfur_scene_asset *asset,
    const sulfur_scene_placement *placement)
{
    if (placement->coordinates != NULL) {
        return placement->coordinates;
    }
    if (placement->frame != NULL && placement->frame->coordinates != NULL) {
        return placement->frame->coordinates;
    }
    return asset->coordinates;
}

static sulfur_status update_spatial(sulfur_scene_instance *instance, uint32_t index, uint32_t parent, double time)
{
    struct spatial_state *state = &instance->spatial[index];
    const sulfur_scene_placement *placement = &state->placement;
    sulfur_mat4d local = state->precise_local ? state->local : sulfur_transform_widen_f32(instance->local[index]);
    if (placement->enabled) {
        const sulfur_coordinate_system *system = sulfur_scene_placement_system(instance->asset, placement);
        const size_t dimensions = sulfur_coordinate_dimensions(system);
        const size_t embedding = sulfur_coordinate_embedding_dimensions(system);
        if (dimensions < 2U || dimensions > 3U || embedding < 2U || embedding > 3U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const double input[] = {placement->position.x, placement->position.y, placement->position.z};
        double point[3] = {0};
        const sulfur_status status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, input, point);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        local.m[3] += point[0]; local.m[7] += point[1]; local.m[11] += point[2];
    }
    sulfur_mat4d base = parent == UINT32_MAX ? instance->root64 : instance->spatial[parent].world;
    if (placement->frame != NULL) {
        sulfur_mat4d frame;
        const sulfur_status status = sulfur_reference_frame_resolve(placement->frame, time, &frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        base = sulfur_mat4d_mul(instance->root64, frame);
    }
    const sulfur_mat4d world = sulfur_mat4d_mul(base, local);
    if (!sulfur_transform_is_affine_f64(world)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    state->world = world;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_update_at(sulfur_scene_instance *instance, double time)
{
    if (instance == NULL || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t count = instance->asset->node_count;
    instance->updated = 0U;
    if (instance->framed != 0U) {
        for (uint32_t i = 0U; i < count; ++i) {
            struct spatial_state *state = &instance->spatial[i];
            if (state->placement.frame == NULL) {
                continue;
            }
            uint64_t revision;
            bool moving;
            const sulfur_status status = sulfur_reference_frame_info(state->placement.frame, &revision, &moving);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (revision != state->frame_revision || (moving && time != instance->time)) {
                state->frame_revision = revision;
                dirty(instance, i);
            }
        }
    }
    if (instance->dirty_from == UINT32_MAX) {
        instance->time = time;
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t start = instance->dirty_from;
    for (uint32_t i = start; i < count; ++i) {
        struct node_state *node = &instance->nodes[i];
        const uint32_t parent = node->parent;
        node->changed = instance->full_update || node->dirty ||
            (parent != UINT32_MAX && parent >= start && instance->nodes[parent].changed);
        if (!node->changed) {
            continue;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (instance->spatial != NULL) {
            status = update_spatial(instance, i, parent, time);
        } else {
            const sulfur_mat4f base = parent == UINT32_MAX ? instance->root : instance->world[parent];
            const sulfur_mat4f world = sulfur_mat4f_mul(base, instance->local[i]);
            if (!sulfur_transform_is_affine_f32(world)) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else {
                instance->world[i] = world;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            dirty_all(instance);
            return status;
        }
        node->resolved_visible = node->visible && (parent == UINT32_MAX || instance->nodes[parent].resolved_visible);
        node->dirty = false;
        ++instance->updated;
    }
    instance->full_update = false;
    instance->dirty_from = UINT32_MAX;
    instance->time = time;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_update(sulfur_scene_instance *instance)
{
    return instance != NULL ? sulfur_scene_instance_update_at(instance, instance->time) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_scene_instance_get_world_f64(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4d *world, sulfur_mat4d *geometry_world)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mat4d value = instance->spatial != NULL ? instance->spatial[node].world :
        sulfur_transform_widen_f32(instance->world[node]);
    if (world != NULL) {
        *world = value;
    }
    if (geometry_world != NULL) {
        *geometry_world = sulfur_mat4d_mul(value,
            sulfur_transform_widen_f32(instance->asset->nodes[node].geometry_to_node));
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_render_transform(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3d origin, sulfur_mat4f *geometry)
{
    sulfur_mat4d world;
    const sulfur_status status = sulfur_scene_instance_get_world_f64(instance, node, NULL, &world);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_transform_relative_f32(world, origin, geometry) : status;
}

sulfur_status sulfur_scene_instance_get_node(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *local, sulfur_mat4f *world, sulfur_mat4f *geometry_world)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->spatial == NULL) {
        if (local != NULL) {
            *local = instance->local[node];
        }
        if (world != NULL) {
            *world = instance->world[node];
        }
        if (geometry_world != NULL) {
            *geometry_world = sulfur_mat4f_mul(instance->world[node], instance->asset->nodes[node].geometry_to_node);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (local != NULL) {
        if (instance->spatial[node].precise_local) {
            status = sulfur_transform_relative_f32(instance->spatial[node].local, (sulfur_vec3d){0}, local);
        } else {
            *local = instance->local[node];
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && world != NULL) {
        status = sulfur_transform_relative_f32(instance->spatial[node].world, (sulfur_vec3d){0}, world);
    }
    if (status == SULFUR_STATUS_SUCCESS && geometry_world != NULL) {
        status = sulfur_scene_instance_get_render_transform(instance, node, (sulfur_vec3d){0}, geometry_world);
    }
    return status;
}

uint64_t sulfur_scene_instance_revision(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->revision : 0U;
}

uint32_t sulfur_scene_instance_updated_nodes(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->updated : 0U;
}

sulfur_status sulfur_scene_instance_set_material(sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t material)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (material != UINT32_MAX && material >= mesh->geometry.material_count)) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t *current = &instance->materials[instance->material_offsets[node] + section];
    if (*current != material) {
        *current = material;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_material(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t *material)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || material == NULL || section >= mesh->geometry.section_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    *material = instance->materials[instance->material_offsets[node] + section];
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_asset *sulfur_scene_instance_get_asset(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->asset : NULL;
}

sulfur_status sulfur_scene_instance_set_morph(sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float weight)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || channel >= mesh->morph_count || !isfinite(weight)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_morph *morph = &mesh->morphs[channel];
    if (weight < morph->min_weight || weight > morph->max_weight) return SULFUR_STATUS_INVALID_RANGE;
    float *current = &instance->morphs[instance->morph_offsets[node] + channel];
    if (*current != weight) {
        *current = weight;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_morph(const sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float *weight)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || channel >= mesh->morph_count || weight == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *weight = instance->morphs[instance->morph_offsets[node] + channel];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_node sulfur_scene_node_default(void)
{
    return (sulfur_scene_node){.parent = UINT32_MAX, .mesh = UINT32_MAX, .camera = UINT32_MAX, .light = UINT32_MAX,
        .visible = true, .rest = {.rotation = {0,0,0,1}, .scale = {1,1,1}},
        .local = sulfur_mat4f_identity(), .geometry_to_node = sulfur_mat4f_identity()};
}

sulfur_status sulfur_scene_create(const sulfur_coordinate_system *coordinates, sulfur_scene **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (sulfur_coordinate_dimensions(coordinates) == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene *scene = calloc(1U, sizeof(*scene));
    if (scene == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    scene->asset.unit_meters = 1.0;
    scene->asset.coordinates = coordinates;
    *out = scene;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_destroy(sulfur_scene *scene)
{
    if (scene != NULL) {
        free((void *)scene->asset.nodes);
        free((void *)scene->asset.meshes);
        free((void *)scene->asset.cameras);
        free((void *)scene->asset.lights);
        free(scene);
    }
}

static sulfur_status append(const void *array, const void *value, size_t width, uint32_t count, uint32_t *capacity,
    void **result)
{
    if (count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (count == *capacity) {
        const uint32_t next = count < 8U ? 8U : count <= UINT32_MAX / 2U ? count * 2U : UINT32_MAX;
        if (next > SIZE_MAX / width) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *memory = realloc((void *)array, (size_t)next * width);
        if (memory == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        array = memory;
        *capacity = next;
    }
    *result = (void *)array;
    memcpy((unsigned char *)*result + (size_t)count * width, value, width);
    return SULFUR_STATUS_SUCCESS;
}

#define SCENE_APPEND(operation, type, field, capacity, counter) \
    sulfur_status sulfur_scene_add_##operation(sulfur_scene *scene, const type *item, uint32_t *index) \
    { \
        if (scene == NULL || item == NULL || index == NULL || scene->sealed) { \
            return SULFUR_STATUS_INVALID_ARGUMENT; \
        } \
        const type value = *item; \
        void *array; \
        const sulfur_status status = append(scene->asset.field, &value, sizeof(value), scene->asset.counter, \
                                            &scene->capacity, &array); \
        if (status == SULFUR_STATUS_SUCCESS) { \
            scene->asset.field = array; \
            *index = scene->asset.counter++; \
        } \
        return status; \
    }

SCENE_APPEND(mesh, sulfur_scene_mesh, meshes, mesh_capacity, mesh_count)
SCENE_APPEND(camera, sulfur_scene_camera, cameras, camera_capacity, camera_count)
SCENE_APPEND(light, sulfur_scene_light, lights, light_capacity, light_count)

sulfur_status sulfur_scene_add_node(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *index)
{
    if (scene == NULL || node == NULL || index == NULL || scene->sealed ||
        !valid_node_associations(&scene->asset, node, scene->asset.node_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_node value = *node;
    void *array;
    const sulfur_status status = append(scene->asset.nodes, &value, sizeof(value), scene->asset.node_count,
        &scene->node_capacity, &array);
    if (status == SULFUR_STATUS_SUCCESS) {
        scene->asset.nodes = array;
        *index = scene->asset.node_count++;
    }
    return status;
}

sulfur_status sulfur_scene_add_occurrence(sulfur_scene *scene, const sulfur_scene_node *definition,
    uint32_t parent, uint32_t *index)
{
    if (definition == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_node node = *definition;
    node.parent = parent;
    node.definition = definition;
    return sulfur_scene_add_node(scene, &node, index);
}

const sulfur_scene_asset *sulfur_scene_get_asset(sulfur_scene *scene)
{
    if (scene == NULL) {
        return NULL;
    }
    scene->sealed = true;
    return &scene->asset;
}
