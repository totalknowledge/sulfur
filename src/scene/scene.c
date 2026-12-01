#include "scene_internal.h"

#include <sulfur/math/arithmetic.h>
#include <sulfur/scheduler_native.h>

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct node_state {
    uint32_t parent;
    bool dirty, changed, visible, resolved_visible, exclude_from_shadows;
};

enum property_override {
    OVERRIDE_LOCAL = 1U << 0,
    OVERRIDE_PLACEMENT = 1U << 1,
    OVERRIDE_VISIBILITY = 1U << 2,
    OVERRIDE_MESH = 1U << 3,
    OVERRIDE_ASSOCIATIONS = 1U << 4,
};

struct definition_state {
    sulfur_mat4f local;
    sulfur_mat4d local64;
    sulfur_scene_placement placement;
    uint64_t *materials;
    float *morphs;
    uint32_t mesh, camera, light;
    uint8_t overrides;
    bool precise_local, visible;
};

struct spatial_state {
    sulfur_scene_placement placement;
    sulfur_mat4d local, world;
    uint64_t frame_revision;
    bool precise_local;
};

struct resource_state {
    size_t *morph_offsets, *material_offsets;
    uint32_t *materials;
    bool *material_overridden;
    bool *morph_overridden;
    float *morphs;
};

struct material_edit {
    sulfur_mesh_material value;
    uint64_t revision;
};

struct section_material_edit {
    struct section_material_edit *next;
    struct material_edit material;
    uint32_t section;
    bool back;
};

struct sulfur_scene_instance {
    const sulfur_scene_asset *asset;
    sulfur_mat4f root, *local, *world;
    sulfur_mat4d root64;
    struct node_state *nodes;
    uint32_t *last_descendant;
    uint8_t *overrides;
    struct spatial_state *spatial;
    struct definition_state **definitions;
    sulfur_scene_light **lights, **occurrence_lights;
    struct material_edit **materials;
    struct section_material_edit **section_materials;
    sulfur_scene_environment environment;
    bool environment_edited;
    struct resource_state resources, authored_resources;
    void *evaluation_workspace;
    void (*release_workspace)(void *);
    double time;
    uint64_t revision, material_revision, lighting_revision;
    uint32_t dirty_from, dirty_to, updated, framed;
    bool full_update;
};

struct scene_definition {
    sulfur_scene_node node;
    uint32_t index;
    uint32_t *children;
    uint32_t child_count, child_capacity;
    uint32_t expansion, height;
    uint32_t first_occurrence;
    size_t incoming;
};

struct occurrence_link {
    uint32_t edge, depth;
    uint32_t previous, next;
};

struct definition_extent {
    uint32_t count, height;
};

struct sulfur_scene {
    sulfur_scene_asset asset;
    sulfur_scene_environment environment;
    struct scene_definition **definitions;
    struct occurrence_link *occurrences;
    sulfur_scene_limits limits;
    uint32_t definition_count, definition_capacity;
    uint32_t occurrence_capacity;
    uint32_t node_capacity, mesh_capacity, camera_capacity, light_capacity, material_capacity;
    atomic_size_t references;
    bool sealed, removed_occurrences;
};

static const struct scene_definition *occurrence_definition(const sulfur_scene_asset *asset, uint32_t node)
{
    return (const struct scene_definition *)asset->nodes[node].definition;
}

static const struct definition_state *definition_state(const sulfur_scene_instance *instance, uint32_t node)
{
    return instance->definitions != NULL ? instance->definitions[occurrence_definition(instance->asset, node)->index] : NULL;
}

static const sulfur_mat4f *effective_local(const sulfur_scene_instance *instance, uint32_t node)
{
    const struct definition_state *definition = definition_state(instance, node);
    if (definition != NULL && !(instance->overrides[node] & OVERRIDE_LOCAL) &&
        (definition->overrides & OVERRIDE_LOCAL)) {
        return &definition->local;
    }
    return &instance->local[node];
}

static const sulfur_mat4d *effective_precise_local(const sulfur_scene_instance *instance, uint32_t node)
{
    if (instance->spatial == NULL) {
        return NULL;
    }
    if (instance->spatial[node].precise_local) {
        return &instance->spatial[node].local;
    }
    const struct definition_state *definition = definition_state(instance, node);
    return definition != NULL && !(instance->overrides[node] & OVERRIDE_LOCAL) && definition->precise_local ?
        &definition->local64 : NULL;
}

static const sulfur_scene_placement *effective_placement(const sulfur_scene_instance *instance, uint32_t node)
{
    const struct definition_state *definition = definition_state(instance, node);
    if (definition != NULL && !(instance->overrides[node] & OVERRIDE_PLACEMENT) &&
        (definition->overrides & OVERRIDE_PLACEMENT)) {
        return &definition->placement;
    }
    return instance->spatial != NULL ? &instance->spatial[node].placement : &instance->asset->nodes[node].placement;
}

static bool effective_visibility(const sulfur_scene_instance *instance, uint32_t node)
{
    const struct definition_state *definition = definition_state(instance, node);
    if (definition != NULL && !(instance->overrides[node] & OVERRIDE_VISIBILITY) &&
        (definition->overrides & OVERRIDE_VISIBILITY)) {
        return definition->visible;
    }
    return instance->nodes[node].visible;
}

bool sulfur_scene_occurrence_exists(const sulfur_scene_asset *asset, uint32_t occurrence)
{
    return asset != NULL && occurrence < asset->node_count && asset->nodes != NULL &&
        (asset->native_scene == NULL || asset->nodes[occurrence].definition != NULL);
}

static bool valid_node(const sulfur_scene_instance *instance, uint32_t node)
{
    return instance != NULL && sulfur_scene_occurrence_exists(instance->asset, node);
}

static uint32_t effective_mesh(const sulfur_scene_instance *instance, uint32_t node)
{
    const struct definition_state *definition = definition_state(instance, node);
    return definition != NULL && (definition->overrides & OVERRIDE_MESH) ?
        definition->mesh : instance->asset->nodes[node].mesh;
}

static bool valid_placement(const sulfur_scene_placement *placement)
{
    return isfinite(placement->position.x) && isfinite(placement->position.y) && isfinite(placement->position.z);
}

static bool equal_placements(const sulfur_scene_placement *a, const sulfur_scene_placement *b)
{
    return a->enabled == b->enabled && a->coordinates == b->coordinates && a->frame == b->frame &&
        a->revision == b->revision && a->position.x == b->position.x && a->position.y == b->position.y &&
        a->position.z == b->position.z;
}

static sulfur_status validate_definition_placement(const sulfur_scene_asset *asset, const sulfur_scene_placement *placement)
{
    if (placement->frame != NULL) {
        uint64_t revision;
        bool moving;
        const sulfur_status status = sulfur_reference_frame_info(placement->frame, &revision, &moving);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (placement->enabled) {
        const sulfur_coordinate_system *system = sulfur_scene_placement_system(asset, placement);
        const size_t dimensions = sulfur_coordinate_dimensions(system);
        const size_t embedding = sulfur_coordinate_embedding_dimensions(system);
        if (dimensions < 2U || dimensions > 3U || embedding < 2U || embedding > 3U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const double point[] = {placement->position.x, placement->position.y, placement->position.z};
        return sulfur_coordinate_validate_f64(system, point);
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_mesh *sulfur_scene_node_mesh(const sulfur_scene_instance *instance, uint32_t node)
{
    if (!valid_node(instance, node)) {
        return NULL;
    }
    const uint32_t index = effective_mesh(instance, node);
    return index < instance->asset->mesh_count ? &instance->asset->meshes[index] : NULL;
}

const sulfur_scene_mesh *sulfur_scene_definition_mesh(const sulfur_scene_instance *instance, uint32_t definition)
{
    const sulfur_scene_asset *asset = instance != NULL ? instance->asset : NULL;
    const sulfur_scene_node *source = sulfur_scene_get_definition(asset != NULL ? asset->native_scene : NULL, definition);
    if (source == NULL) {
        return NULL;
    }
    const struct definition_state *state = instance->definitions != NULL ? instance->definitions[definition] : NULL;
    const uint32_t mesh = state != NULL && (state->overrides & OVERRIDE_MESH) ? state->mesh : source->mesh;
    return mesh < asset->mesh_count ? &asset->meshes[mesh] : NULL;
}

sulfur_status sulfur_scene_resolve_joint(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t definition, uint32_t *joint)
{
    if (!valid_node(instance, occurrence) || joint == NULL ||
        sulfur_scene_get_definition(instance->asset->native_scene, definition) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene *scene = instance->asset->native_scene;
    for (uint32_t root = occurrence; root != UINT32_MAX; root = instance->nodes[root].parent) {
        uint32_t match = UINT32_MAX;
        for (uint32_t candidate = scene->definitions[definition]->first_occurrence; candidate != UINT32_MAX;
             candidate = scene->occurrences[candidate].next) {
            uint32_t ancestor = candidate;
            while (ancestor != UINT32_MAX && ancestor > root) {
                ancestor = instance->nodes[ancestor].parent;
            }
            if (ancestor == root) {
                if (match != UINT32_MAX) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                match = candidate;
            }
        }
        if (match != UINT32_MAX) {
            *joint = match;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

const size_t *sulfur_scene_morph_offsets(const sulfur_scene_instance *instance)
{
    return instance->resources.morph_offsets;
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
    const size_t count = instance->resources.morph_offsets[instance->asset->node_count];
    if (count != 0U && memcmp(instance->resources.morphs, values, count * sizeof(*values)) != 0) {
        memcpy(instance->resources.morphs, values, count * sizeof(*values));
        ++instance->revision;
    }
}

static void dirty(sulfur_scene_instance *instance, uint32_t node)
{
    instance->nodes[node].dirty = true;
    if (node < instance->dirty_from) {
        instance->dirty_from = node;
    }
    const uint32_t end = instance->last_descendant[node] + 1U;
    if (end > instance->dirty_to) {
        instance->dirty_to = end;
    }
}

static void dirty_all(sulfur_scene_instance *instance)
{
    instance->full_update = true;
    instance->dirty_from = 0U;
    instance->dirty_to = instance->asset->node_count;
}

static void index_subtrees(sulfur_scene_instance *instance)
{
    const uint32_t count = instance->asset->node_count;
    for (uint32_t i = 0U; i < count; ++i) {
        instance->last_descendant[i] = i;
    }
    for (uint32_t i = count; i > 0U; --i) {
        const uint32_t node = i - 1U;
        const uint32_t parent = instance->nodes[node].parent;
        if (parent != UINT32_MAX && instance->last_descendant[node] > instance->last_descendant[parent]) {
            instance->last_descendant[parent] = instance->last_descendant[node];
        }
    }
}

static sulfur_status get_mutable_definition(sulfur_scene_instance *instance, uint32_t index, struct definition_state **out)
{
    sulfur_scene *scene = instance != NULL ? instance->asset->native_scene : NULL;
    if (sulfur_scene_get_definition(scene, index) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->definitions == NULL) {
        instance->definitions = calloc(scene->definition_count, sizeof(*instance->definitions));
        if (instance->definitions == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (instance->definitions[index] == NULL) {
        instance->definitions[index] = calloc(1U, sizeof(*instance->definitions[index]));
        if (instance->definitions[index] == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    *out = instance->definitions[index];
    return SULFUR_STATUS_SUCCESS;
}

static void dirty_definition(sulfur_scene_instance *instance, uint32_t index, uint8_t property)
{
    const sulfur_scene *scene = instance->asset->native_scene;
    for (uint32_t node = scene->definitions[index]->first_occurrence; node != UINT32_MAX;
         node = scene->occurrences[node].next) {
        if (!(instance->overrides[node] & property)) {
            dirty(instance, node);
        }
    }
}

static void clear_definitions(sulfur_scene_instance *instance)
{
    if (instance->definitions != NULL) {
        for (uint32_t i = 0U; i < instance->asset->native_scene->definition_count; ++i) {
            if (instance->definitions[i] != NULL) {
                free(instance->definitions[i]->materials);
                free(instance->definitions[i]->morphs);
            }
            free(instance->definitions[i]);
        }
        free(instance->definitions);
        instance->definitions = NULL;
    }
}

static void release_resources(struct resource_state *resources)
{
    free(resources->morph_offsets);
    free(resources->material_offsets);
    free(resources->materials);
    free(resources->material_overridden);
    free(resources->morph_overridden);
    free(resources->morphs);
    *resources = (struct resource_state){0};
}

static void clear_light_edits(sulfur_scene_instance *instance)
{
    sulfur_scene_light **edits[] = {instance->lights, instance->occurrence_lights};
    const uint32_t counts[] = {instance->asset->light_count, instance->asset->node_count};
    for (size_t i = 0U; i < 2U; ++i) {
        if (edits[i] != NULL) {
            for (uint32_t j = 0U; j < counts[i]; ++j) {
                free(edits[i][j]);
            }
            free(edits[i]);
        }
    }
    instance->lights = NULL;
    instance->occurrence_lights = NULL;
}

static void clear_section_materials(struct section_material_edit *edit)
{
    while (edit != NULL) {
        struct section_material_edit *next = edit->next;
        free(edit);
        edit = next;
    }
}

static void clear_material_edits(sulfur_scene_instance *instance)
{
    if (instance->materials != NULL) {
        for (uint32_t i = 0U; i < instance->asset->material_count; ++i) {
            free(instance->materials[i]);
        }
        free(instance->materials);
        instance->materials = NULL;
    }
    if (instance->section_materials != NULL) {
        for (uint32_t i = 0U; i < instance->asset->node_count; ++i) {
            clear_section_materials(instance->section_materials[i]);
        }
        free(instance->section_materials);
        instance->section_materials = NULL;
    }
}

static bool valid_material_bindings(const sulfur_scene_asset *asset, const sulfur_scene_mesh *mesh)
{
    if (mesh->shared_materials == NULL) {
        return true;
    }
    if (asset->material_image_count != 0U &&
        (mesh->geometry.image_count != asset->material_image_count || mesh->geometry.images != asset->material_images)) {
        return false;
    }
    for (uint32_t i = 0U; i < mesh->geometry.material_count; ++i) {
        if (mesh->shared_materials[i] != UINT32_MAX && mesh->shared_materials[i] >= asset->material_count) {
            return false;
        }
    }
    return true;
}

static void release_workspace(sulfur_scene_instance *instance)
{
    if (instance->release_workspace != NULL) {
        instance->release_workspace(instance->evaluation_workspace);
        instance->evaluation_workspace = NULL;
        instance->release_workspace = NULL;
    }
}

static sulfur_status enable_spatial(sulfur_scene_instance *instance)
{
    if (instance->spatial == NULL) {
        const size_t count = instance->asset->node_count;
        instance->spatial = calloc(count != 0U ? count : 1U, sizeof(*instance->spatial));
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
    const sulfur_scene_material_coverage coverage = node->material_coverage;
    return (node->parent == UINT32_MAX || node->parent < index) &&
        (node->mesh == UINT32_MAX || node->mesh < asset->mesh_count) &&
        (node->camera == UINT32_MAX || node->camera < asset->camera_count) &&
        (node->light == UINT32_MAX || node->light < asset->light_count) &&
        (node->appearance_texture_transform == NULL ||
            sulfur_texture_transform_valid(*node->appearance_texture_transform)) &&
        sulfur_transform_is_affine_f32(node->local) && sulfur_transform_is_affine_f32(node->geometry_to_node) &&
        valid_placement(&node->placement) && (!coverage.enabled ||
            (coverage.mode >= SULFUR_COVERAGE_OPAQUE && coverage.mode <= SULFUR_COVERAGE_BLENDED &&
             coverage.alpha_cutoff >= 0.f && coverage.alpha_cutoff <= 1.f));
}

static uint32_t authored_material(const sulfur_scene_node *node, const sulfur_scene_mesh *mesh, uint32_t section)
{
    const uint32_t slot = mesh->material_slots != NULL ? mesh->material_slots[section] : UINT32_MAX;
    return slot < node->material_count ? node->materials[slot] : mesh->geometry.sections[section].material;
}

static uint32_t authored_back_material(const sulfur_scene_node *node, const sulfur_scene_mesh *mesh, uint32_t section)
{
    const sulfur_mesh_section *source = &mesh->geometry.sections[section];
    if (source->topology != SULFUR_MESH_TRIANGLES) return UINT32_MAX;
    const uint32_t slot = mesh->back_material_slots != NULL ? mesh->back_material_slots[section] : UINT32_MAX;
    return slot < node->material_count ? node->materials[slot] :
        source->has_back_material ? source->back_material : UINT32_MAX;
}

static bool retain_scene(sulfur_scene *scene)
{
    size_t references = atomic_load_explicit(&scene->references, memory_order_relaxed);
    while (references != SIZE_MAX) {
        if (atomic_compare_exchange_weak_explicit(&scene->references, &references, references + 1U,
            memory_order_relaxed, memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_scene_instance_create(const sulfur_scene_asset *asset, sulfur_scene_instance **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (asset == NULL || (asset->node_count == 0U && asset->native_scene == NULL) ||
        (asset->node_count != 0U && asset->nodes == NULL) ||
        (asset->native_scene != NULL && &asset->native_scene->asset != asset) ||
        (asset->mesh_count != 0U && asset->meshes == NULL) ||
        (asset->camera_count != 0U && asset->cameras == NULL) ||
        (asset->light_count != 0U && asset->lights == NULL) ||
        (asset->material_count != 0U && asset->materials == NULL) ||
        (asset->material_image_count != 0U && asset->material_images == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (asset->environment != NULL) {
        const sulfur_status status = sulfur_scene_environment_validate(asset->environment);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    for (uint32_t i = 0U; i < asset->mesh_count; ++i) {
        if (!valid_material_bindings(asset, &asset->meshes[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t count = asset->node_count;
    size_t morph_count = 0U, material_count = 0U;
    bool spatial = false;
    for (uint32_t i = 0U; i < count; ++i) {
        if (asset->native_scene != NULL && asset->nodes[i].definition == NULL) {
            continue;
        }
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
    if (asset->native_scene != NULL && !retain_scene(asset->native_scene)) {
        free(instance);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    instance->asset = asset;
    instance->root = sulfur_mat4f_identity();
    const size_t allocated = count != 0U ? count : 1U;
    instance->local = calloc(allocated, sizeof(*instance->local));
    instance->world = calloc(allocated, sizeof(*instance->world));
    instance->nodes = calloc(allocated, sizeof(*instance->nodes));
    instance->last_descendant = calloc(allocated, sizeof(*instance->last_descendant));
    instance->overrides = asset->native_scene != NULL ? calloc(allocated, sizeof(*instance->overrides)) : NULL;
    instance->resources.morph_offsets = calloc(count + 1U, sizeof(*instance->resources.morph_offsets));
    instance->resources.material_offsets = calloc(count + 1U, sizeof(*instance->resources.material_offsets));
    instance->resources.materials = material_count != 0U ? calloc(material_count, sizeof(*instance->resources.materials)) : NULL;
    instance->resources.morphs = morph_count != 0U ? calloc(morph_count, sizeof(*instance->resources.morphs)) : NULL;
    if (instance->local == NULL || instance->world == NULL || instance->nodes == NULL ||
        instance->last_descendant == NULL ||
        (asset->native_scene != NULL && instance->overrides == NULL) ||
        instance->resources.morph_offsets == NULL || instance->resources.material_offsets == NULL ||
        (material_count != 0U && instance->resources.materials == NULL) || (morph_count != 0U && instance->resources.morphs == NULL) ||
        (spatial && enable_spatial(instance) != SULFUR_STATUS_SUCCESS)) {
        sulfur_scene_instance_destroy(instance);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, i);
        instance->resources.morph_offsets[i + 1U] = instance->resources.morph_offsets[i] + (mesh != NULL ? mesh->morph_count : 0U);
        const uint32_t sections = mesh != NULL ? mesh->geometry.section_count : 0U;
        instance->resources.material_offsets[i + 1U] = instance->resources.material_offsets[i] + sections;
        for (uint32_t j = 0U; j < sections; ++j) {
            const sulfur_scene_node *node = &asset->nodes[i];
            const uint32_t material = authored_material(node, mesh, j);
            const uint32_t back = authored_back_material(node, mesh, j);
            if ((material != UINT32_MAX && material >= mesh->geometry.material_count) ||
                (back != UINT32_MAX && back >= mesh->geometry.material_count)) {
                sulfur_scene_instance_destroy(instance);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            instance->resources.materials[instance->resources.material_offsets[i] + j] = material;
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
        release_workspace(instance);
        clear_definitions(instance);
        clear_light_edits(instance);
        clear_material_edits(instance);
        free(instance->spatial);
        free(instance->nodes);
        free(instance->last_descendant);
        free(instance->overrides);
        release_resources(&instance->resources);
        release_resources(&instance->authored_resources);
        free(instance->local);
        free(instance->world);
        sulfur_scene_destroy(instance->asset->native_scene);
        free(instance);
    }
}

void sulfur_scene_instance_reset(sulfur_scene_instance *instance)
{
    if (instance == NULL) {
        return;
    }
    clear_definitions(instance);
    clear_light_edits(instance);
    clear_material_edits(instance);
    instance->environment_edited = false;
    ++instance->material_revision;
    ++instance->lighting_revision;
    if (instance->authored_resources.morph_offsets != NULL) {
        release_workspace(instance);
        release_resources(&instance->resources);
        instance->resources = instance->authored_resources;
        instance->authored_resources = (struct resource_state){0};
    }
    free(instance->resources.material_overridden);
    instance->resources.material_overridden = NULL;
    free(instance->resources.morph_overridden);
    instance->resources.morph_overridden = NULL;
    instance->framed = 0U;
    if (instance->overrides != NULL && instance->asset->node_count != 0U) {
        memset(instance->overrides, 0, (size_t)instance->asset->node_count * sizeof(*instance->overrides));
    }
    for (uint32_t i = 0U; i < instance->asset->node_count; ++i) {
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        instance->local[i] = node->local;
        instance->nodes[i] = (struct node_state){.parent = node->parent, .visible = node->visible,
            .exclude_from_shadows = node->exclude_from_shadows};
        if (instance->spatial != NULL) {
            instance->spatial[i] = (struct spatial_state){.placement = node->placement};
            instance->framed += node->placement.frame != NULL;
        }
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, i);
        if (mesh != NULL) {
            if (instance->asset->native_scene == NULL) {
                for (uint32_t j = 0U; j < mesh->geometry.section_count; ++j) {
                    instance->resources.materials[instance->resources.material_offsets[i] + j] =
                        authored_material(node, mesh, j);
                }
            }
            for (uint32_t j = 0U; j < mesh->morph_count; ++j) {
                instance->resources.morphs[instance->resources.morph_offsets[i] + j] = mesh->morphs[j].default_weight;
            }
        }
    }
    index_subtrees(instance);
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
    const bool changed = effective_precise_local(instance, node) != NULL ||
        memcmp(effective_local(instance, node), &transform, sizeof(transform)) != 0;
    if (instance->overrides != NULL) {
        instance->overrides[node] |= OVERRIDE_LOCAL;
    }
    instance->local[node] = transform;
    if (instance->spatial != NULL) {
        instance->spatial[node].precise_local = false;
    }
    if (changed) {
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
        const sulfur_mat4d *previous = effective_precise_local(instance, node);
        const bool changed = previous == NULL || memcmp(previous, &transform, sizeof(transform)) != 0;
        struct spatial_state *state = &instance->spatial[node];
        if (instance->overrides != NULL) {
            instance->overrides[node] |= OVERRIDE_LOCAL;
        }
        state->local = transform;
        state->precise_local = true;
        if (changed) {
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
    const sulfur_mat4d *precise = effective_precise_local(instance, node);
    *local = precise != NULL ? *precise : sulfur_transform_widen_f32(*effective_local(instance, node));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_placement(sulfur_scene_instance *instance, uint32_t node,
    const sulfur_scene_placement *placement)
{
    if (!valid_node(instance, node) || placement == NULL || !valid_placement(placement)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!placement->enabled && placement->frame == NULL && instance->spatial == NULL &&
        instance->asset->native_scene == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (instance->asset->native_scene != NULL) {
        const sulfur_status checked = validate_definition_placement(instance->asset, placement);
        if (checked != SULFUR_STATUS_SUCCESS) {
            return checked;
        }
    }
    const sulfur_status status = enable_spatial(instance);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_placement *current = effective_placement(instance, node);
        if (!equal_placements(current, placement)) {
            instance->framed -= current->frame != NULL;
            instance->framed += placement->frame != NULL;
            dirty(instance, node);
        }
        if (instance->overrides != NULL) {
            instance->overrides[node] |= OVERRIDE_PLACEMENT;
        }
        instance->spatial[node].placement = *placement;
    }
    return status;
}

sulfur_status sulfur_scene_instance_get_placement(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_scene_placement *placement)
{
    if (!valid_node(instance, node) || placement == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *placement = *effective_placement(instance, node);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_parent(sulfur_scene_instance *instance, uint32_t node, uint32_t parent)
{
    if (!valid_node(instance, node) || (parent != UINT32_MAX && (parent >= node || !valid_node(instance, parent)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->nodes[node].parent != parent) {
        if (instance->asset->native_scene != NULL && parent != UINT32_MAX) {
            uint32_t depth = 1U;
            for (uint32_t ancestor = parent; ancestor != UINT32_MAX; ancestor = instance->nodes[ancestor].parent) {
                ++depth;
            }
            const uint32_t limit = instance->asset->native_scene->limits.max_depth;
            if (depth > limit) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            for (uint32_t i = node + 1U; i < instance->asset->node_count; ++i) {
                uint32_t cursor = i, child_depth = depth;
                while (cursor != UINT32_MAX && cursor > node) {
                    cursor = instance->nodes[cursor].parent;
                    ++child_depth;
                }
                if (cursor == node && child_depth > limit) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
            }
        }
        instance->nodes[node].parent = parent;
        ++instance->lighting_revision;
        index_subtrees(instance);
        dirty(instance, node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_visible(sulfur_scene_instance *instance, uint32_t node, bool visible)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (effective_visibility(instance, node) != visible) {
        dirty(instance, node);
    }
    if (instance->overrides != NULL) {
        instance->overrides[node] |= OVERRIDE_VISIBILITY;
    }
    instance->nodes[node].visible = visible;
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

sulfur_status sulfur_scene_instance_set_cast_shadow(sulfur_scene_instance *instance, uint32_t node, bool cast_shadow)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->nodes[node].exclude_from_shadows == cast_shadow) {
        instance->nodes[node].exclude_from_shadows = !cast_shadow;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_cast_shadow(const sulfur_scene_instance *instance, uint32_t node, bool *cast_shadow)
{
    if (!valid_node(instance, node) || cast_shadow == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *cast_shadow = !instance->nodes[node].exclude_from_shadows;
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

sulfur_status sulfur_scene_instance_set_definition_local(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_mat4f transform)
{
    if (!sulfur_transform_is_affine_f32(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *state;
    const sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mat4f *current = state->overrides & OVERRIDE_LOCAL ? &state->local :
            &instance->asset->native_scene->definitions[definition]->node.local;
        if (state->precise_local || memcmp(current, &transform, sizeof(transform)) != 0) {
            state->overrides |= OVERRIDE_LOCAL;
            state->precise_local = false;
            state->local = transform;
            dirty_definition(instance, definition, OVERRIDE_LOCAL);
        }
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_local_f64(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_mat4d transform)
{
    if (!sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *state;
    sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = enable_spatial(instance);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (!state->precise_local || memcmp(&state->local64, &transform, sizeof(transform)) != 0)) {
        state->overrides |= OVERRIDE_LOCAL;
        state->precise_local = true;
        state->local64 = transform;
        dirty_definition(instance, definition, OVERRIDE_LOCAL);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_visible(sulfur_scene_instance *instance, uint32_t definition, bool visible)
{
    struct definition_state *state;
    const sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status == SULFUR_STATUS_SUCCESS) {
        const bool current = state->overrides & OVERRIDE_VISIBILITY ? state->visible :
            instance->asset->native_scene->definitions[definition]->node.visible;
        if (current != visible) {
            state->overrides |= OVERRIDE_VISIBILITY;
            state->visible = visible;
            dirty_definition(instance, definition, OVERRIDE_VISIBILITY);
        }
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_placement(sulfur_scene_instance *instance, uint32_t definition,
    const sulfur_scene_placement *placement)
{
    if (instance == NULL || placement == NULL || !valid_placement(placement)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = validate_definition_placement(instance->asset, placement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct definition_state *state;
    status = get_mutable_definition(instance, definition, &state);
    if (status == SULFUR_STATUS_SUCCESS && (placement->enabled || placement->frame != NULL)) {
        status = enable_spatial(instance);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene *scene = instance->asset->native_scene;
        const struct scene_definition *source = scene->definitions[definition];
        const sulfur_scene_placement *current = state->overrides & OVERRIDE_PLACEMENT ? &state->placement :
            &source->node.placement;
        if (!equal_placements(current, placement)) {
            for (uint32_t node = source->first_occurrence; node != UINT32_MAX; node = scene->occurrences[node].next) {
                if (!(instance->overrides[node] & OVERRIDE_PLACEMENT)) {
                    instance->framed -= current->frame != NULL;
                    instance->framed += placement->frame != NULL;
                    dirty(instance, node);
                }
            }
            state->overrides |= OVERRIDE_PLACEMENT;
            state->placement = *placement;
        }
    }
    return status;
}

sulfur_status sulfur_scene_instance_get_definition_placement(const sulfur_scene_instance *instance, uint32_t definition,
    sulfur_scene_placement *placement)
{
    const sulfur_scene_node *source = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,
        definition);
    if (source == NULL || placement == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct definition_state *state = instance->definitions != NULL ? instance->definitions[definition] : NULL;
    *placement = state != NULL && (state->overrides & OVERRIDE_PLACEMENT) ? state->placement : source->placement;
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
    const sulfur_scene_placement *placement = effective_placement(instance, index);
    const sulfur_mat4d *precise = effective_precise_local(instance, index);
    sulfur_mat4d local = precise != NULL ? *precise : sulfur_transform_widen_f32(*effective_local(instance, index));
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
    const sulfur_scene *scene = instance->asset->native_scene;
    const sulfur_scene_node *native_nodes = scene != NULL && scene->removed_occurrences ? instance->asset->nodes : NULL;
    instance->updated = 0U;
    if (instance->framed != 0U) {
        for (uint32_t i = 0U; i < count; ++i) {
            if (native_nodes != NULL && native_nodes[i].definition == NULL) {
                continue;
            }
            struct spatial_state *state = &instance->spatial[i];
            const sulfur_reference_frame *frame = effective_placement(instance, i)->frame;
            if (frame == NULL) {
                continue;
            }
            uint64_t revision;
            bool moving;
            const sulfur_status status = sulfur_reference_frame_info(frame, &revision, &moving);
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
    const uint32_t end = instance->dirty_to;
    bool light_changed = false;
    for (uint32_t i = start; i < end; ++i) {
        struct node_state *node = &instance->nodes[i];
        const uint32_t parent = node->parent;
        node->changed = instance->full_update || node->dirty ||
            (parent != UINT32_MAX && parent >= start && instance->nodes[parent].changed);
        if (!node->changed) {
            continue;
        }
        if (native_nodes != NULL && native_nodes[i].definition == NULL) {
            node->changed = false;
            continue;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (instance->spatial != NULL) {
            status = update_spatial(instance, i, parent, time);
        } else {
            const sulfur_mat4f base = parent == UINT32_MAX ? instance->root : instance->world[parent];
            const sulfur_mat4f world = sulfur_mat4f_mul(base, *effective_local(instance, i));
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
        node->resolved_visible = effective_visibility(instance, i) &&
            (parent == UINT32_MAX || instance->nodes[parent].resolved_visible);
        node->dirty = false;
        ++instance->updated;
        if (!light_changed && instance->asset->light_count != 0U) {
            uint32_t light;
            if (sulfur_scene_instance_get_associations(instance, i, NULL, NULL, &light) == SULFUR_STATUS_SUCCESS) {
                light_changed = light != UINT32_MAX;
            }
        }
    }
    if (light_changed) ++instance->lighting_revision;
    instance->full_update = false;
    instance->dirty_from = UINT32_MAX;
    instance->dirty_to = 0U;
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

sulfur_status sulfur_scene_instance_get_bounds(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_aabbd *bounds)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, occurrence);
    if (mesh == NULL || bounds == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d world;
    const sulfur_status status = sulfur_scene_instance_get_world_f64(instance, occurrence, NULL, &world);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_aabbf local = mesh->geometry.bounds.box;
    return sulfur_aabb_transform_f64((sulfur_aabbd){.min = {local.min.x, local.min.y, local.min.z},
        .max = {local.max.x, local.max.y, local.max.z}}, world, bounds);
}

bool sulfur_scene_instance_is_evaluated(const sulfur_scene_instance *instance)
{
    return instance != NULL && instance->dirty_from == UINT32_MAX;
}

struct visible_bounds_slice {
    sulfur_aabbd bounds;
    bool found;
    sulfur_status status;
};

struct visible_bounds_work {
    const sulfur_scene_instance *instance;
    struct visible_bounds_slice ranges[SULFUR_SCHEDULER_NATIVE_MAX_WORKERS];
};

static void include_bounds(sulfur_aabbd *bounds, bool *found, const sulfur_aabbd *node)
{
    if (!*found) {
        *bounds = *node;
        *found = true;
    } else {
        bounds->min.x = fmin(bounds->min.x, node->min.x);
        bounds->min.y = fmin(bounds->min.y, node->min.y);
        bounds->min.z = fmin(bounds->min.z, node->min.z);
        bounds->max.x = fmax(bounds->max.x, node->max.x);
        bounds->max.y = fmax(bounds->max.y, node->max.y);
        bounds->max.z = fmax(bounds->max.z, node->max.z);
    }
}

static void visible_bounds_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    struct visible_bounds_work *work = user;
    const sulfur_scene_instance *instance = work->instance;
    struct visible_bounds_slice *slice = &work->ranges[worker];
    *slice = (struct visible_bounds_slice){.status = SULFUR_STATUS_SUCCESS};
    for (uint64_t i = first; i < end; ++i) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, (uint32_t)i);
        if (mesh == NULL || mesh->geometry.vertex_count == 0U || !instance->nodes[i].resolved_visible) continue;
        sulfur_aabbd node;
        slice->status = sulfur_scene_instance_get_bounds(instance, (uint32_t)i, &node);
        if (slice->status != SULFUR_STATUS_SUCCESS) return;
        include_bounds(&slice->bounds, &slice->found, &node);
    }
}

sulfur_status sulfur_scene_instance_visible_bounds(const sulfur_scene_instance *instance, sulfur_aabbd *bounds,
    bool *found)
{
    if (!sulfur_scene_instance_is_evaluated(instance) || bounds == NULL || found == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *found = false;
    *bounds = (sulfur_aabbd){0};
    struct visible_bounds_work work;
    work.instance = instance;
    const uint32_t count = instance->asset->node_count;
    const uint32_t workers = sulfur_scheduler_run_native(count, 36.0 * count, visible_bounds_range, &work);
    for (uint32_t i = 0U; i < workers; ++i) {
        const struct visible_bounds_slice *slice = &work.ranges[i];
        if (slice->found) include_bounds(bounds, found, &slice->bounds);
        if (slice->status != SULFUR_STATUS_SUCCESS) return slice->status;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_node(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *local, sulfur_mat4f *world, sulfur_mat4f *geometry_world)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->spatial == NULL) {
        if (local != NULL) {
            *local = *effective_local(instance, node);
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
        const sulfur_mat4d *precise = effective_precise_local(instance, node);
        if (precise != NULL) {
            status = sulfur_transform_relative_f32(*precise, (sulfur_vec3d){0}, local);
        } else {
            *local = *effective_local(instance, node);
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

uint64_t sulfur_scene_instance_material_revision(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->material_revision : 0U;
}

uint64_t sulfur_scene_instance_lighting_revision(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->lighting_revision : 0U;
}

uint32_t sulfur_scene_instance_updated_nodes(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->updated : 0U;
}

static size_t resource_bytes(const struct resource_state *resources, uint32_t count)
{
    if (resources->morph_offsets == NULL) {
        return 0U;
    }
    const size_t morphs = resources->morph_offsets[count], materials = resources->material_offsets[count];
    return ((size_t)count + 1U) * (sizeof(*resources->morph_offsets) + sizeof(*resources->material_offsets)) +
        morphs * (sizeof(*resources->morphs) + (resources->morph_overridden != NULL ? sizeof(bool) : 0U)) +
        materials * (sizeof(*resources->materials) + (resources->material_overridden != NULL ? sizeof(bool) : 0U));
}

sulfur_status sulfur_scene_instance_get_stats(const sulfur_scene_instance *instance, sulfur_scene_stats *stats)
{
    if (instance == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = instance->asset;
    const size_t count = asset->node_count != 0U ? asset->node_count : 1U;
    sulfur_scene_stats value = {.mesh_resources = asset->mesh_count,
        .owned_instance_bytes = sizeof(*instance) + count * (sizeof(*instance->nodes) +
            sizeof(*instance->last_descendant) +
            sizeof(*instance->local) + sizeof(*instance->world) +
            (instance->overrides != NULL ? sizeof(*instance->overrides) : 0U) +
            (instance->spatial != NULL ? sizeof(*instance->spatial) : 0U)) +
            resource_bytes(&instance->resources, asset->node_count) +
            resource_bytes(&instance->authored_resources, asset->node_count)};
    if (instance->materials != NULL) {
        value.owned_instance_bytes += (size_t)asset->material_count * sizeof(*instance->materials);
        for (uint32_t i = 0U; i < asset->material_count; ++i) {
            if (instance->materials[i] != NULL) value.owned_instance_bytes += sizeof(*instance->materials[i]);
        }
    }
    if (instance->section_materials != NULL) {
        value.owned_instance_bytes += (size_t)asset->node_count * sizeof(*instance->section_materials);
        for (uint32_t i = 0U; i < asset->node_count; ++i) {
            for (const struct section_material_edit *edit = instance->section_materials[i]; edit != NULL; edit = edit->next) {
                value.owned_instance_bytes += sizeof(*edit);
            }
        }
    }
    if (instance->lights != NULL) {
        value.owned_instance_bytes += (size_t)asset->light_count * sizeof(*instance->lights);
        for (uint32_t i = 0U; i < asset->light_count; ++i) {
            if (instance->lights[i] != NULL) value.owned_instance_bytes += sizeof(*instance->lights[i]);
        }
    }
    if (instance->occurrence_lights != NULL) {
        value.owned_instance_bytes += (size_t)asset->node_count * sizeof(*instance->occurrence_lights);
        for (uint32_t i = 0U; i < asset->node_count; ++i) {
            if (instance->occurrence_lights[i] != NULL) value.owned_instance_bytes += sizeof(*instance->occurrence_lights[i]);
        }
    }
    const sulfur_scene *scene = asset->native_scene;
    if (scene == NULL) {
        value.occurrences = asset->node_count;
    } else {
        value.owned_asset_bytes = sizeof(*scene) + (size_t)scene->definition_capacity * sizeof(*scene->definitions) +
            (size_t)scene->node_capacity * sizeof(*asset->nodes) + (size_t)scene->mesh_capacity * sizeof(*asset->meshes) +
            (size_t)scene->camera_capacity * sizeof(*asset->cameras) + (size_t)scene->light_capacity * sizeof(*asset->lights) +
            (size_t)scene->occurrence_capacity * sizeof(*scene->occurrences) +
            (size_t)scene->material_capacity * sizeof(*asset->materials);
        for (uint32_t i = 0; i < asset->light_count; ++i) {
            if (asset->lights[i].name != NULL) value.owned_asset_bytes += strlen(asset->lights[i].name) + 1;
        }
        if (instance->definitions != NULL) {
            value.owned_instance_bytes += (size_t)scene->definition_count * sizeof(*instance->definitions);
        }
        for (uint32_t i = 0U; i < scene->definition_count; ++i) {
            const struct scene_definition *definition = scene->definitions[i];
            if (definition == NULL) {
                continue;
            }
            ++value.definitions;
            value.owned_asset_bytes += sizeof(*definition) +
                (size_t)definition->child_capacity * sizeof(*definition->children) +
                (size_t)definition->node.material_count * sizeof(*definition->node.materials);
            if (definition->node.name != NULL) {
                value.owned_asset_bytes += strlen(definition->node.name) + 1U;
            }
            const struct definition_state *state = instance->definitions != NULL ? instance->definitions[i] : NULL;
            if (state != NULL) {
                value.owned_instance_bytes += sizeof(*state);
                const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, i);
                if (state->materials != NULL) {
                    value.owned_instance_bytes += (size_t)mesh->geometry.section_count * sizeof(*state->materials);
                }
                if (state->morphs != NULL) {
                    value.owned_instance_bytes += (size_t)mesh->morph_count * sizeof(*state->morphs);
                }
            }
        }
        for (uint32_t i = 0U; i < asset->node_count; ++i) {
            value.occurrences += asset->nodes[i].definition != NULL;
        }
    }
    *stats = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_material(sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t material)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (material != UINT32_MAX && material >= mesh->geometry.material_count)) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t current;
    sulfur_scene_instance_get_material(instance, node, section, &current);
    const size_t index = instance->resources.material_offsets[node] + section;
    if (instance->asset->native_scene != NULL) {
        if (instance->resources.material_overridden == NULL) {
            const size_t count = instance->resources.material_offsets[instance->asset->node_count];
            instance->resources.material_overridden = calloc(count, sizeof(*instance->resources.material_overridden));
            if (instance->resources.material_overridden == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        instance->resources.material_overridden[index] = true;
    }
    instance->resources.materials[index] = material;
    if (current != material) {
        ++instance->material_revision;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_material(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t *material)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || material == NULL || section >= mesh->geometry.section_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const size_t index = instance->resources.material_offsets[node] + section;
    if (instance->asset->native_scene == NULL ||
        (instance->resources.material_overridden != NULL && instance->resources.material_overridden[index])) {
        *material = instance->resources.materials[index];
    } else {
        const struct definition_state *definition = definition_state(instance, node);
        const uint64_t override = definition != NULL && definition->materials != NULL ? definition->materials[section] : 0U;
        *material = override != 0U ? (uint32_t)(override - 1U) : authored_material(&instance->asset->nodes[node], mesh, section);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_shared_material(const sulfur_scene_instance *instance, uint32_t material,
    const sulfur_mesh_material **value)
{
    if (instance == NULL || value == NULL || material >= instance->asset->material_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = instance->materials != NULL && instance->materials[material] != NULL ?
        &instance->materials[material]->value : &instance->asset->materials[material];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_shared_material(sulfur_scene_instance *instance, uint32_t material,
    const sulfur_mesh_material *value)
{
    if (instance == NULL || material >= instance->asset->material_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value != NULL) {
        const sulfur_status status = sulfur_mesh_material_validate(value, instance->asset->material_image_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (instance->materials == NULL) {
            instance->materials = calloc(instance->asset->material_count, sizeof(*instance->materials));
            if (instance->materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (instance->materials[material] == NULL) {
            instance->materials[material] = malloc(sizeof(*instance->materials[material]));
            if (instance->materials[material] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *instance->materials[material] = (struct material_edit){*value,instance->material_revision+1U};
    } else {
        if (instance->materials == NULL || instance->materials[material] == NULL) return SULFUR_STATUS_SUCCESS;
        free(instance->materials[material]);
        instance->materials[material] = NULL;
    }
    ++instance->material_revision;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_occurrence_surface(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, bool back, const sulfur_mesh_material *value)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, occurrence);
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (back && mesh->geometry.sections[section].topology != SULFUR_MESH_TRIANGLES)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value != NULL) {
        const sulfur_status status = sulfur_mesh_material_validate(value, mesh->geometry.image_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (instance->section_materials == NULL) {
        if (value == NULL) return SULFUR_STATUS_SUCCESS;
        instance->section_materials = calloc(instance->asset->node_count, sizeof(*instance->section_materials));
        if (instance->section_materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    struct section_material_edit **entry = &instance->section_materials[occurrence];
    while (*entry != NULL && ((*entry)->section != section || (*entry)->back != back)) entry = &(*entry)->next;
    if (value != NULL) {
        if (*entry == NULL) {
            *entry = calloc(1U, sizeof(**entry));
            if (*entry == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            (*entry)->section = section;
            (*entry)->back = back;
        }
        (*entry)->material = (struct material_edit){*value,instance->material_revision+1U};
    } else {
        if (*entry == NULL) return SULFUR_STATUS_SUCCESS;
        struct section_material_edit *removed = *entry;
        *entry = removed->next;
        free(removed);
    }
    ++instance->material_revision;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_occurrence_material(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, const sulfur_mesh_material *value)
{
    return set_occurrence_surface(instance, occurrence, section, false, value);
}

sulfur_status sulfur_scene_instance_set_occurrence_back_material(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, const sulfur_mesh_material *value)
{
    return set_occurrence_surface(instance, occurrence, section, true, value);
}

sulfur_status sulfur_scene_instance_resolve_material(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, uint32_t *shared, const sulfur_mesh_material **value)
{
    return sulfur_scene_instance_resolve_material_at_revision(instance,occurrence,section,shared,value,NULL);
}

static sulfur_status resolve_surface(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, bool back, uint32_t *shared, const sulfur_mesh_material **value, uint64_t *revision)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, occurrence);
    if (mesh == NULL || section >= mesh->geometry.section_count || value == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t local = UINT32_MAX;
    if (back) {
        local = authored_back_material(&instance->asset->nodes[occurrence], mesh, section);
    } else {
        const sulfur_status status = sulfur_scene_instance_get_material(instance, occurrence, section, &local);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    uint32_t binding = UINT32_MAX;
    if (local != UINT32_MAX) {
        if (local >= mesh->geometry.material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (mesh->shared_materials != NULL) {
            binding = mesh->shared_materials[local];
        } else if (mesh->geometry.materials == instance->asset->materials && local < instance->asset->material_count) {
            binding = local;
        }
    }
    if (shared != NULL) *shared = binding;
    if (revision != NULL) *revision = 0U;
    if (instance->section_materials != NULL) {
        for (const struct section_material_edit *edit = instance->section_materials[occurrence]; edit != NULL; edit = edit->next) {
            if (edit->section == section && edit->back == back) {
                *value = &edit->material.value;
                if (revision != NULL) *revision = edit->material.revision;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    if (binding != UINT32_MAX) {
        if (revision != NULL && instance->materials != NULL && instance->materials[binding] != NULL) {
            *revision = instance->materials[binding]->revision;
        }
        return sulfur_scene_instance_get_shared_material(instance, binding, value);
    }
    if (local != UINT32_MAX && mesh->geometry.materials == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *value = local != UINT32_MAX ? &mesh->geometry.materials[local] : NULL;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_resolve_material_at_revision(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, uint32_t *shared, const sulfur_mesh_material **value, uint64_t *revision)
{
    return resolve_surface(instance, occurrence, section, false, shared, value, revision);
}

sulfur_status sulfur_scene_instance_resolve_back_material_at_revision(const sulfur_scene_instance *instance,
    uint32_t occurrence, uint32_t section, uint32_t *shared, const sulfur_mesh_material **value, uint64_t *revision)
{
    return resolve_surface(instance, occurrence, section, true, shared, value, revision);
}

sulfur_status sulfur_scene_instance_get_material_coverage(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_scene_material_coverage *coverage)
{
    if (!valid_node(instance, occurrence) || coverage == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *coverage = instance->asset->nodes[occurrence].material_coverage;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_definition_material(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t section, uint32_t material)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, definition);
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (material != UINT32_MAX && material >= mesh->geometry.material_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *state;
    const sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (state->materials == NULL) {
        state->materials = calloc(mesh->geometry.section_count, sizeof(*state->materials));
        if (state->materials == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    const uint64_t override = (uint64_t)material + 1U;
    if (state->materials[section] != override) {
        state->materials[section] = override;
        ++instance->material_revision;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_resources(const sulfur_scene_instance *instance, uint32_t definition,
    const sulfur_scene_mesh *replacement, struct resource_state *resources)
{
    const uint32_t count = instance->asset->node_count;
    resources->material_offsets = calloc((size_t)count + 1U, sizeof(*resources->material_offsets));
    resources->morph_offsets = calloc((size_t)count + 1U, sizeof(*resources->morph_offsets));
    if (resources->morph_offsets == NULL || resources->material_offsets == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t materials = 0U, morphs = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        if (sulfur_scene_occurrence_exists(instance->asset, i)) {
            const sulfur_scene_mesh *mesh = occurrence_definition(instance->asset, i)->index == definition ?
                replacement : sulfur_scene_node_mesh(instance, i);
            if (mesh != NULL) {
                if (mesh->geometry.section_count > SIZE_MAX / sizeof(*resources->materials) - materials ||
                    mesh->morph_count > SIZE_MAX / sizeof(*resources->morphs) - morphs) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                materials += mesh->geometry.section_count;
                morphs += mesh->morph_count;
            }
        }
        resources->material_offsets[i + 1U] = materials;
        resources->morph_offsets[i + 1U] = morphs;
    }
    if (materials != 0U) {
        resources->materials = calloc(materials, sizeof(*resources->materials));
        if (instance->resources.material_overridden != NULL) {
            resources->material_overridden = calloc(materials, sizeof(*resources->material_overridden));
        }
        if (resources->materials == NULL ||
            (instance->resources.material_overridden != NULL && resources->material_overridden == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (morphs != 0U) {
        resources->morphs = calloc(morphs, sizeof(*resources->morphs));
        if (instance->resources.morph_overridden != NULL) {
            resources->morph_overridden = calloc(morphs, sizeof(*resources->morph_overridden));
        }
        if (resources->morphs == NULL ||
            (instance->resources.morph_overridden != NULL && resources->morph_overridden == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (!sulfur_scene_occurrence_exists(instance->asset, i)) {
            continue;
        }
        const size_t material = resources->material_offsets[i], morph = resources->morph_offsets[i];
        if (occurrence_definition(instance->asset, i)->index == definition) {
            if (replacement != NULL) {
                for (uint32_t j = 0U; j < replacement->morph_count; ++j) {
                    resources->morphs[morph + j] = replacement->morphs[j].default_weight;
                }
            }
            continue;
        }
        const struct resource_state *old = &instance->resources;
        const size_t sections = resources->material_offsets[i + 1U] - material;
        const size_t weights = resources->morph_offsets[i + 1U] - morph;
        if (sections != 0U && resources->material_overridden != NULL) {
            const size_t from = old->material_offsets[i];
            memcpy(resources->materials + material, old->materials + from, sections * sizeof(*resources->materials));
            memcpy(resources->material_overridden + material, old->material_overridden + from,
                sections * sizeof(*resources->material_overridden));
        }
        if (weights != 0U) {
            memcpy(resources->morphs + morph, old->morphs + old->morph_offsets[i], weights * sizeof(*resources->morphs));
            if (resources->morph_overridden != NULL) {
                memcpy(resources->morph_overridden + morph, old->morph_overridden + old->morph_offsets[i],
                    weights * sizeof(*resources->morph_overridden));
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_definition_mesh(sulfur_scene_instance *instance, uint32_t definition, uint32_t mesh)
{
    const sulfur_scene_asset *asset = instance != NULL ? instance->asset : NULL;
    const sulfur_scene_node *node = sulfur_scene_get_definition(asset != NULL ? asset->native_scene : NULL, definition);
    if (node == NULL || (mesh != UINT32_MAX && mesh >= asset->mesh_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_mesh *replacement = mesh != UINT32_MAX ? &asset->meshes[mesh] : NULL;
    if (replacement != NULL) {
        if ((replacement->geometry.section_count != 0U && replacement->geometry.sections == NULL) ||
            (replacement->morph_count != 0U && replacement->morphs == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t section = 0U; section < replacement->geometry.section_count; ++section) {
            const uint32_t material = authored_material(node, replacement, section);
            const uint32_t back = authored_back_material(node, replacement, section);
            if ((material != UINT32_MAX && material >= replacement->geometry.material_count) ||
                (back != UINT32_MAX && back >= replacement->geometry.material_count)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    struct definition_state *state;
    sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t current = state->overrides & OVERRIDE_MESH ? state->mesh : node->mesh;
    if (mesh == current) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct resource_state resources = {0};
    status = prepare_resources(instance, definition, replacement, &resources);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_resources(&resources);
        return status;
    }
    release_workspace(instance);
    if (instance->authored_resources.morph_offsets == NULL) {
        instance->authored_resources = instance->resources;
    } else {
        release_resources(&instance->resources);
    }
    instance->resources = resources;
    state->mesh = mesh;
    state->overrides |= OVERRIDE_MESH;
    free(state->materials);
    state->materials = NULL;
    free(state->morphs);
    state->morphs = NULL;
    if (instance->section_materials != NULL) {
        const sulfur_scene *scene = asset->native_scene;
        for (uint32_t occurrence = scene->definitions[definition]->first_occurrence; occurrence != UINT32_MAX;
             occurrence = scene->occurrences[occurrence].next) {
            clear_section_materials(instance->section_materials[occurrence]);
            instance->section_materials[occurrence] = NULL;
        }
    }
    dirty_definition(instance, definition, OVERRIDE_MESH);
    ++instance->material_revision;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_definition_associations(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t camera, uint32_t light)
{
    if (instance == NULL || (camera != UINT32_MAX && camera >= instance->asset->camera_count) ||
        (light != UINT32_MAX && light >= instance->asset->light_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *state;
    const sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status == SULFUR_STATUS_SUCCESS && (!(state->overrides & OVERRIDE_ASSOCIATIONS) ||
        state->camera != camera || state->light != light)) {
        state->camera = camera;
        ++instance->lighting_revision;
        state->light = light;
        state->overrides |= OVERRIDE_ASSOCIATIONS;
        ++instance->revision;
    }
    return status;
}

sulfur_status sulfur_scene_instance_get_associations(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t *mesh, uint32_t *camera, uint32_t *light)
{
    if (!valid_node(instance, occurrence)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_node *source = &instance->asset->nodes[occurrence];
    const struct definition_state *state = definition_state(instance, occurrence);
    const bool associations = state != NULL && (state->overrides & OVERRIDE_ASSOCIATIONS);
    if (mesh != NULL) {
        *mesh = effective_mesh(instance, occurrence);
    }
    if (camera != NULL) {
        *camera = associations ? state->camera : source->camera;
    }
    if (light != NULL) {
        *light = associations ? state->light : source->light;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_light sulfur_scene_light_default(sulfur_light_type type)
{
    return (sulfur_scene_light){.type = type, .color = {1,1,1}, .intensity = 1.f, .enabled = true,
        .direction = {0,0,-1}, .up = {0,1,0}, .inner_cone = .3f, .outer_cone = .6f,
        .width = 1.f, .height = 1.f, .radius = .5f, .scope_occurrence = UINT32_MAX,
        .shadow = {.intensity = 1.f, .filter = SULFUR_SHADOW_PCF, .filter_radius = 1U}};
}

sulfur_status sulfur_scene_light_validate(const sulfur_scene_light *light)
{
    if (light == NULL || !sulfur_light_color_valid(light->color, light->profile.color_encoding) || !isfinite(light->intensity) ||
        light->intensity < 0.f || light->scope < SULFUR_SCENE_LIGHT_GLOBAL ||
        light->scope > SULFUR_SCENE_LIGHT_OBJECT || !isfinite(light->attenuation_unit_meters) ||
        light->attenuation_unit_meters < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (light->type == SULFUR_LIGHT_UNSUPPORTED || light->type == SULFUR_LIGHT_ENVIRONMENT) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_status profile = sulfur_light_profile_validate(light->type, &light->profile);
    if (profile != SULFUR_STATUS_SUCCESS) {
        return profile;
    }
    const bool spot = light->type == SULFUR_LIGHT_SPOT;
    const bool area = light->type == SULFUR_LIGHT_AREA;
    if ((spot || area || light->type == SULFUR_LIGHT_POINT) &&
        (!isfinite(light->position.x) || !isfinite(light->position.y) || !isfinite(light->position.z) ||
        !isfinite(light->range) || light->range < 0.f || !isfinite(light->minimum_distance) || light->minimum_distance < 0.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3f direction, up;
    if ((spot || light->type == SULFUR_LIGHT_DIRECTIONAL || (area && light->area_shape != SULFUR_LIGHT_AREA_SPHERE)) &&
        sulfur_vec3f_normalize(light->direction, &direction) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (spot && (!isfinite(light->inner_cone) || !isfinite(light->outer_cone) || light->inner_cone < 0.f ||
        light->outer_cone < light->inner_cone || light->outer_cone > SULFUR_MATH_PI_F32 * .5f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (area) {
        if (light->area_shape < SULFUR_LIGHT_AREA_RECTANGLE || light->area_shape > SULFUR_LIGHT_AREA_SPHERE ||
            (light->area_shape == SULFUR_LIGHT_AREA_RECTANGLE ?
             (!isfinite(light->width) || !isfinite(light->height) || light->width <= 0.f || light->height <= 0.f) :
             (!isfinite(light->radius) || light->radius <= 0.f))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (light->area_shape != SULFUR_LIGHT_AREA_SPHERE &&
            (sulfur_vec3f_normalize(light->up, &up) != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3f_length_sq(sulfur_vec3f_cross(up, direction)) < 1e-10f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return sulfur_light_shadow_validate(&light->shadow);
}

sulfur_status sulfur_scene_instance_get_light(const sulfur_scene_instance *instance, uint32_t light,
    const sulfur_scene_light **value)
{
    if (instance == NULL || value == NULL || light >= instance->asset->light_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_light *edited = instance->lights != NULL ? instance->lights[light] : NULL;
    *value = edited != NULL ? edited : &instance->asset->lights[light];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_light_edit(sulfur_scene_instance *instance, const sulfur_scene_light *value,
    sulfur_scene_light ***table, uint32_t index, uint32_t count)
{
    if (value != NULL) {
        const sulfur_status status = sulfur_scene_light_validate(value);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (value->scope == SULFUR_SCENE_LIGHT_OBJECT && !valid_node(instance, value->scope_occurrence)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (*table == NULL) {
            *table = calloc(count, sizeof(**table));
            if (*table == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        sulfur_scene_light **entry = &(*table)[index];
        if (*entry == NULL) {
            *entry = malloc(sizeof(**entry));
            if (*entry == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        **entry = *value;
    } else {
        if (*table == NULL || (*table)[index] == NULL) return SULFUR_STATUS_SUCCESS;
        free((*table)[index]);
        (*table)[index] = NULL;
    }
    ++instance->lighting_revision;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_light(sulfur_scene_instance *instance, uint32_t light,
    const sulfur_scene_light *value)
{
    if (instance == NULL || light >= instance->asset->light_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return set_light_edit(instance, value, &instance->lights, light, instance->asset->light_count);
}

sulfur_status sulfur_scene_instance_set_occurrence_light(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_light *value)
{
    uint32_t light;
    if (sulfur_scene_instance_get_associations(instance, occurrence, NULL, NULL, &light) != SULFUR_STATUS_SUCCESS ||
        light == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return set_light_edit(instance, value, &instance->occurrence_lights, occurrence, instance->asset->node_count);
}

sulfur_status sulfur_scene_instance_get_occurrence_light_description(const sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_scene_light **value)
{
    uint32_t light;
    if (value == NULL || sulfur_scene_instance_get_associations(instance, occurrence, NULL, NULL, &light) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = NULL;
    if (light == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    if (instance->occurrence_lights != NULL && instance->occurrence_lights[occurrence] != NULL) {
        *value = instance->occurrence_lights[occurrence];
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_scene_instance_get_light(instance, light, value);
}

sulfur_status sulfur_scene_instance_get_occurrence_light(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t recipient, const sulfur_scene_light **value)
{
    if (!valid_node(instance, occurrence) || value == NULL ||
        (recipient != UINT32_MAX && !valid_node(instance, recipient))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = NULL;
    const sulfur_scene_light *source;
    const sulfur_status status = sulfur_scene_instance_get_occurrence_light_description(instance, occurrence, &source);
    if (status != SULFUR_STATUS_SUCCESS || source == NULL || !source->enabled || !instance->nodes[occurrence].resolved_visible) {
        return status;
    }
    bool applies = source->scope == SULFUR_SCENE_LIGHT_GLOBAL;
    if (source->scope == SULFUR_SCENE_LIGHT_OBJECT) {
        applies = recipient != UINT32_MAX && recipient == source->scope_occurrence;
    } else if (source->scope == SULFUR_SCENE_LIGHT_PARENT_SUBTREE) {
        const uint32_t root = instance->nodes[occurrence].parent;
        applies = root == UINT32_MAX;
        while (!applies && recipient != UINT32_MAX && recipient >= root) {
            applies = recipient == root;
            recipient = instance->nodes[recipient].parent;
        }
    }
    if (applies && !source->ignore_ancestor_light_boundaries) {
        for (uint32_t ancestor = instance->nodes[occurrence].parent; ancestor != UINT32_MAX;
             ancestor = instance->nodes[ancestor].parent) {
            if (instance->asset->nodes[ancestor].contain_lights) {
                uint32_t candidate = recipient;
                while (candidate != UINT32_MAX && candidate > ancestor) {
                    candidate = instance->nodes[candidate].parent;
                }
                applies = candidate == ancestor;
                break;
            }
        }
    }
    if (applies) {
        *value = source;
    }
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
    float current;
    sulfur_scene_instance_get_morph(instance, node, channel, &current);
    const size_t index = instance->resources.morph_offsets[node] + channel;
    if (instance->asset->native_scene != NULL) {
        if (instance->resources.morph_overridden == NULL) {
            const size_t count = instance->resources.morph_offsets[instance->asset->node_count];
            instance->resources.morph_overridden = calloc(count, sizeof(*instance->resources.morph_overridden));
            if (instance->resources.morph_overridden == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        instance->resources.morph_overridden[index] = true;
    }
    instance->resources.morphs[index] = weight;
    if (current != weight) {
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_morph(const sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float *weight)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || channel >= mesh->morph_count || weight == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const struct definition_state *definition = definition_state(instance, node);
    const size_t index = instance->resources.morph_offsets[node] + channel;
    const bool explicit_weight = instance->resources.morph_overridden != NULL && instance->resources.morph_overridden[index];
    const float shared = definition != NULL && definition->morphs != NULL ? definition->morphs[channel] : NAN;
    *weight = !explicit_weight && !isnan(shared) ? shared : instance->resources.morphs[index];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_definition_morph(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t channel, float weight)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, definition);
    if (mesh == NULL || mesh->morphs == NULL || channel >= mesh->morph_count || !isfinite(weight)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (weight < mesh->morphs[channel].min_weight || weight > mesh->morphs[channel].max_weight) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct definition_state *state;
    const sulfur_status status = get_mutable_definition(instance, definition, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (state->morphs == NULL) {
        state->morphs = calloc(mesh->morph_count, sizeof(*state->morphs));
        if (state->morphs == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0U; i < mesh->morph_count; ++i) {
            state->morphs[i] = NAN;
        }
    }
    if (state->morphs[channel] != weight) {
        state->morphs[channel] = weight;
        ++instance->revision;
    }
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
    scene->asset.native_scene = scene;
    scene->limits = (sulfur_scene_limits){.max_depth = 256U, .max_occurrences = 1048576U};
    atomic_init(&scene->references, 1U);
    *out = scene;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_definition(struct scene_definition *definition)
{
    if (definition != NULL) {
        free((void *)definition->node.name);
        free((void *)definition->node.materials);
        free(definition->children);
        free(definition);
    }
}

void sulfur_scene_destroy(sulfur_scene *scene)
{
    if (scene != NULL && atomic_fetch_sub_explicit(&scene->references, 1U, memory_order_acq_rel) == 1U) {
        for (uint32_t i = 0U; i < scene->definition_count; ++i) {
            destroy_definition(scene->definitions[i]);
        }
        free(scene->definitions);
        free(scene->occurrences);
        free((void *)scene->asset.nodes);
        free((void *)scene->asset.meshes);
        free((void *)scene->asset.cameras);
        for (uint32_t i = 0; i < scene->asset.light_count; ++i) {
            free((void *)scene->asset.lights[i].name);
        }
        free((void *)scene->asset.lights);
        free((void *)scene->asset.materials);
        free(scene);
    }
}

static sulfur_status reserve(const void *array, size_t width, uint32_t count, uint32_t *capacity, void **result)
{
    if (count > *capacity) {
        uint32_t next = *capacity < 8U ? 8U : *capacity;
        while (next < count) {
            next = next <= UINT32_MAX / 2U ? next * 2U : UINT32_MAX;
        }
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
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status append(const void *array, const void *value, size_t width, uint32_t count, uint32_t *capacity,
    void **result)
{
    if (count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_status status = reserve(array, width, count + 1U, capacity, result);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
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

sulfur_scene_environment sulfur_scene_environment_default(const sulfur_environment_source *source)
{
    return (sulfur_scene_environment){.source = source, .settings = sulfur_environment_default_settings(), .enabled = true};
}

sulfur_status sulfur_scene_environment_validate(const sulfur_scene_environment *environment)
{
    if (environment == NULL || !sulfur_environment_settings_valid(&environment->settings) ||
        !(environment->exposure_ev >= -126.f && environment->exposure_ev <= 126.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = sulfur_environment_source_validate(environment->source);
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_environment_validate_quality(sulfur_environment_resolve_quality(&environment->quality)) : status;
}

sulfur_status sulfur_scene_set_environment(sulfur_scene *scene, const sulfur_scene_environment *environment)
{
    if (scene == NULL || scene->sealed) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (environment == NULL) {
        scene->asset.environment = NULL;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_scene_environment_validate(environment);
    if (status == SULFUR_STATUS_SUCCESS) {
        scene->environment = *environment;
        scene->asset.environment = &scene->environment;
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_environment(sulfur_scene_instance *instance,
    const sulfur_scene_environment *environment)
{
    if (instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (environment != NULL) {
        const sulfur_status status = sulfur_scene_environment_validate(environment);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        instance->environment = *environment;
    }
    instance->environment_edited = environment != NULL;
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_environment *sulfur_scene_instance_get_environment(const sulfur_scene_instance *instance)
{
    if (instance == NULL) return NULL;
    return instance->environment_edited ? &instance->environment : instance->asset->environment;
}

sulfur_status sulfur_scene_set_unit_meters(sulfur_scene *scene, double unit_meters)
{
    if (scene == NULL || scene->sealed || !isfinite(unit_meters) || unit_meters <= 0.) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scene->asset.unit_meters = unit_meters;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_add_material(sulfur_scene *scene, const sulfur_mesh_material *material,
    const sulfur_mesh_image *images, uint32_t image_count, uint32_t *index)
{
    if (scene == NULL || scene->sealed || index == NULL || (image_count != 0U && images == NULL) ||
        (scene->asset.material_count != 0U &&
            (scene->asset.material_images != images || scene->asset.material_image_count != image_count))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_material_validate(material, image_count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    void *array;
    const sulfur_mesh_material value = *material;
    status = append(scene->asset.materials, &value, sizeof(value), scene->asset.material_count,
        &scene->material_capacity, &array);
    if (status == SULFUR_STATUS_SUCCESS) {
        scene->asset.materials = array;
        scene->asset.material_images = images;
        scene->asset.material_image_count = image_count;
        *index = scene->asset.material_count++;
    }
    return status;
}

sulfur_status sulfur_scene_add_light(sulfur_scene *scene, const sulfur_scene_light *light, uint32_t *index)
{
    if (scene == NULL || index == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_scene_light_validate(light);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scene_light value = *light;
    if (light->name != NULL) {
        const size_t length = strlen(light->name) + 1;
        char *name = malloc(length);
        if (name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(name, light->name, length);
        value.name = name;
    }
    void *array;
    status = append(scene->asset.lights, &value, sizeof(value), scene->asset.light_count, &scene->light_capacity, &array);
    if (status == SULFUR_STATUS_SUCCESS) {
        scene->asset.lights = array;
        *index = scene->asset.light_count++;
    } else {
        free((void *)value.name);
    }
    return status;
}

sulfur_status sulfur_scene_set_limits(sulfur_scene *scene, const sulfur_scene_limits *limits)
{
    if (scene == NULL || limits == NULL || scene->sealed || scene->definition_count != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (limits->max_depth == 0U || limits->max_depth > 1024U || limits->max_occurrences == 0U ||
        limits->max_occurrences == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    scene->limits = *limits;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status copy_definition_node(const sulfur_scene_asset *asset, const sulfur_scene_node *node,
    sulfur_scene_node *copy)
{
    sulfur_scene_node value = *node;
    value.parent = UINT32_MAX;
    value.definition = NULL;
    if (!valid_node_associations(asset, &value, 0U) ||
        (value.material_count != 0U && value.materials == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status placement = validate_definition_placement(asset, &value.placement);
    if (placement != SULFUR_STATUS_SUCCESS) {
        return placement;
    }
    const size_t material_count = value.material_count;
    if (material_count > SIZE_MAX / sizeof(*value.materials)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *name = NULL;
    uint32_t *materials = NULL;
    if (value.name != NULL) {
        const size_t size = strlen(value.name) + 1U;
        name = malloc(size);
        if (name == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(name, value.name, size);
    }
    if (material_count != 0U) {
        const size_t size = material_count * sizeof(*value.materials);
        materials = malloc(size);
        if (materials == NULL) {
            free(name);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(materials, value.materials, size);
    }
    value.name = name;
    value.materials = materials;
    *copy = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_add_definition(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *index)
{
    if (scene == NULL || node == NULL || index == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_definition *definition = malloc(sizeof(*definition));
    if (definition == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *definition = (struct scene_definition){.index = scene->definition_count,
        .expansion = 1U, .height = 1U, .first_occurrence = UINT32_MAX};
    sulfur_status status = copy_definition_node(&scene->asset, node, &definition->node);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(definition);
        return status;
    }
    void *array;
    status = append(scene->definitions, &definition, sizeof(definition), scene->definition_count,
        &scene->definition_capacity, &array);
    if (status != SULFUR_STATUS_SUCCESS) {
        destroy_definition(definition);
        return status;
    }
    scene->definitions = array;
    *index = scene->definition_count++;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_node *sulfur_scene_get_definition(const sulfur_scene *scene, uint32_t index)
{
    return scene != NULL && index < scene->definition_count && scene->definitions[index] != NULL ?
        &scene->definitions[index]->node : NULL;
}

sulfur_status sulfur_scene_set_definition(sulfur_scene *scene, uint32_t index, const sulfur_scene_node *node)
{
    if (sulfur_scene_get_definition(scene, index) == NULL || node == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_node copy;
    const sulfur_status status = copy_definition_node(&scene->asset, node, &copy);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_node *current = &scene->definitions[index]->node;
        free((void *)current->name);
        free((void *)current->materials);
        *current = copy;
    }
    return status;
}

static sulfur_status copy_definition_tree(sulfur_scene *scene, uint32_t index, uint32_t *mapping, uint32_t *copy)
{
    if (mapping != NULL && mapping[index] != 0U) {
        *copy = mapping[index] - 1U;
        return SULFUR_STATUS_SUCCESS;
    }
    const struct scene_definition *source = scene->definitions[index];
    uint32_t cloned;
    sulfur_status status = sulfur_scene_add_definition(scene, &source->node, &cloned);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (mapping != NULL) {
        mapping[index] = cloned + 1U;
    }
    struct scene_definition *destination = scene->definitions[cloned];
    destination->height = source->height;
    destination->expansion = source->expansion;
    if (source->child_count != 0U) {
        const size_t bytes = (size_t)source->child_count * sizeof(*source->children);
        destination->children = malloc(bytes);
        if (destination->children == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(destination->children, source->children, bytes);
        destination->child_count = source->child_count;
        destination->child_capacity = source->child_count;
        if (mapping != NULL) {
            for (uint32_t i = 0U; i < source->child_count; ++i) {
                if (source->children[i] != UINT32_MAX) {
                    status = copy_definition_tree(scene, source->children[i], mapping, &destination->children[i]);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        return status;
                    }
                }
            }
        }
    }
    *copy = cloned;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_copy_definition(sulfur_scene *scene, uint32_t index, bool descendants, uint32_t *copy)
{
    if (sulfur_scene_get_definition(scene, index) == NULL || scene->sealed || copy == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t original = scene->definition_count;
    uint32_t *mapping = descendants ? calloc(original, sizeof(*mapping)) : NULL;
    if (descendants && mapping == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = copy_definition_tree(scene, index, mapping, copy);
    free(mapping);
    if (status != SULFUR_STATUS_SUCCESS) {
        while (scene->definition_count > original) {
            destroy_definition(scene->definitions[--scene->definition_count]);
        }
        return status;
    }
    for (uint32_t i = original; i < scene->definition_count; ++i) {
        const struct scene_definition *cloned = scene->definitions[i];
        for (uint32_t j = 0U; j < cloned->child_count; ++j) {
            if (cloned->children[j] != UINT32_MAX) {
                ++scene->definitions[cloned->children[j]]->incoming;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status measure_definition(const sulfur_scene *scene, uint32_t definition, uint32_t depth,
    struct definition_extent *extents)
{
    struct definition_extent *extent = &extents[definition];
    if (extent->height == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (depth > scene->limits.max_depth) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (extent->height != 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    extent->height = UINT32_MAX;
    const struct scene_definition *source = scene->definitions[definition];
    uint32_t count = 1U, height = 1U;
    for (uint32_t i = 0U; i < source->child_count; ++i) {
        const uint32_t child = source->children[i];
        if (child == UINT32_MAX) {
            continue;
        }
        const sulfur_status status = measure_definition(scene, child, depth + 1U, extents);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const struct definition_extent branch = extents[child];
        if (branch.count > scene->limits.max_occurrences - count || branch.height >= scene->limits.max_depth) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        count += branch.count;
        if (height <= branch.height) {
            height = branch.height + 1U;
        }
    }
    *extent = (struct definition_extent){.count = count, .height = height};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status measure_definitions(const sulfur_scene *scene, struct definition_extent *extents)
{
    for (uint32_t i = 0U; i < scene->definition_count; ++i) {
        if (scene->definitions[i] != NULL) {
            const sulfur_status status = measure_definition(scene, i, 1U, extents);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void commit_extents(sulfur_scene *scene, const struct definition_extent *extents)
{
    for (uint32_t i = 0U; i < scene->definition_count; ++i) {
        if (scene->definitions[i] != NULL) {
            scene->definitions[i]->expansion = extents[i].count;
            scene->definitions[i]->height = extents[i].height;
        }
    }
}

static sulfur_status reserve_occurrences(sulfur_scene *scene, uint32_t additional)
{
    if (additional > scene->limits.max_occurrences - scene->asset.node_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t count = scene->asset.node_count + additional;
    void *array;
    sulfur_status status = reserve(scene->asset.nodes, sizeof(*scene->asset.nodes), count,
        &scene->node_capacity, &array);
    if (status == SULFUR_STATUS_SUCCESS) {
        scene->asset.nodes = array;
        status = reserve(scene->occurrences, sizeof(*scene->occurrences), count, &scene->occurrence_capacity, &array);
        if (status == SULFUR_STATUS_SUCCESS) {
            scene->occurrences = array;
        }
    }
    return status;
}

static uint32_t expand_occurrence(sulfur_scene *scene, struct scene_definition *definition, uint32_t parent,
    uint32_t edge)
{
    const uint32_t index = scene->asset.node_count++;
    sulfur_scene_node *nodes = (sulfur_scene_node *)scene->asset.nodes;
    nodes[index] = (sulfur_scene_node){.parent = parent, .definition = &definition->node};
    scene->occurrences[index] = (struct occurrence_link){.edge = edge,
        .depth = parent == UINT32_MAX ? 1U : scene->occurrences[parent].depth + 1U,
        .previous = UINT32_MAX, .next = definition->first_occurrence};
    if (definition->first_occurrence != UINT32_MAX) {
        scene->occurrences[definition->first_occurrence].previous = index;
    }
    definition->first_occurrence = index;
    for (uint32_t i = 0U; i < definition->child_count; ++i) {
        if (definition->children[i] != UINT32_MAX) {
            expand_occurrence(scene, scene->definitions[definition->children[i]], index, i);
        }
    }
    return index;
}

sulfur_status sulfur_scene_instantiate(sulfur_scene *scene, uint32_t definition, uint32_t parent, uint32_t *index)
{
    if (sulfur_scene_get_definition(scene, definition) == NULL || index == NULL || scene->sealed ||
        (parent != UINT32_MAX && !sulfur_scene_occurrence_exists(&scene->asset, parent))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t depth = parent == UINT32_MAX ? 0U : scene->occurrences[parent].depth;
    struct scene_definition *source = scene->definitions[definition];
    if (source->height > scene->limits.max_depth - depth) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_status status = reserve_occurrences(scene, source->expansion);
    if (status == SULFUR_STATUS_SUCCESS) {
        *index = expand_occurrence(scene, source, parent, UINT32_MAX);
    }
    return status;
}

sulfur_status sulfur_scene_add_definition_child(sulfur_scene *scene, uint32_t parent, uint32_t child, uint32_t *edge)
{
    if (sulfur_scene_get_definition(scene, parent) == NULL || sulfur_scene_get_definition(scene, child) == NULL ||
        scene->sealed || parent == child || edge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t definition_count = scene->definition_count;
    if (definition_count > SIZE_MAX / sizeof(struct definition_extent) || scene->definitions[child]->incoming == SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct definition_extent *extents = calloc(definition_count, sizeof(*extents));
    if (extents == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    struct scene_definition *source = scene->definitions[parent];
    void *children;
    sulfur_status status = append(source->children, &child, sizeof(child), source->child_count,
        &source->child_capacity, &children);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(extents);
        return status;
    }
    source->children = children;
    const uint32_t slot = source->child_count++;
    status = measure_definitions(scene, extents);
    uint32_t additional = 0U;
    for (uint32_t i = source->first_occurrence; i != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
         i = scene->occurrences[i].next) {
        if (extents[child].height > scene->limits.max_depth - scene->occurrences[i].depth ||
            extents[child].count > scene->limits.max_occurrences - additional) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            additional += extents[child].count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reserve_occurrences(scene, additional);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        commit_extents(scene, extents);
        ++scene->definitions[child]->incoming;
        for (uint32_t i = source->first_occurrence; i != UINT32_MAX; i = scene->occurrences[i].next) {
            expand_occurrence(scene, scene->definitions[child], i, slot);
        }
        *edge = slot;
    } else {
        --source->child_count;
    }
    free(extents);
    return status;
}

const uint32_t *sulfur_scene_get_definition_children(const sulfur_scene *scene, uint32_t definition, uint32_t *slots)
{
    if (sulfur_scene_get_definition(scene, definition) == NULL || slots == NULL) {
        return NULL;
    }
    const struct scene_definition *source = scene->definitions[definition];
    *slots = source->child_count;
    return source->children;
}

sulfur_status sulfur_scene_get_occurrence_definition(const sulfur_scene_asset *asset, uint32_t occurrence,
    uint32_t *definition)
{
    if (!sulfur_scene_occurrence_exists(asset, occurrence) || definition == NULL ||
        asset->native_scene == NULL || &asset->native_scene->asset != asset) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct scene_definition *source = (const struct scene_definition *)asset->nodes[occurrence].definition;
    *definition = source->index;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_scene_next_occurrence(const sulfur_scene_asset *asset, uint32_t definition, uint32_t previous)
{
    const sulfur_scene *scene = asset != NULL ? asset->native_scene : NULL;
    if (scene == NULL || &scene->asset != asset || sulfur_scene_get_definition(scene, definition) == NULL) {
        return UINT32_MAX;
    }
    if (previous == UINT32_MAX) {
        return scene->definitions[definition]->first_occurrence;
    }
    uint32_t actual;
    return sulfur_scene_get_occurrence_definition(asset, previous, &actual) == SULFUR_STATUS_SUCCESS &&
        actual == definition ? scene->occurrences[previous].next : UINT32_MAX;
}

uint32_t sulfur_scene_definition_slots(const sulfur_scene_asset *asset)
{
    return asset != NULL && asset->native_scene != NULL && &asset->native_scene->asset == asset ?
        asset->native_scene->definition_count : 0U;
}

uint32_t sulfur_scene_next_child(const sulfur_scene_asset *asset, uint32_t parent, uint32_t previous)
{
    if (!sulfur_scene_occurrence_exists(asset, parent) ||
        (previous != UINT32_MAX && (!sulfur_scene_occurrence_exists(asset, previous) || asset->nodes[previous].parent != parent))) {
        return UINT32_MAX;
    }
    for (uint32_t i = previous == UINT32_MAX ? parent + 1U : previous + 1U; i < asset->node_count; ++i) {
        if (asset->nodes[i].parent == parent) {
            return i;
        }
    }
    return UINT32_MAX;
}

static void remove_occurrences(sulfur_scene *scene, uint32_t root, const sulfur_scene_node *source, uint32_t edge)
{
    sulfur_scene_node *nodes = (sulfur_scene_node *)scene->asset.nodes;
    for (uint32_t i = root == UINT32_MAX ? 0U : root; i < scene->asset.node_count; ++i) {
        const uint32_t parent = nodes[i].parent;
        const bool parent_removed = parent != UINT32_MAX && nodes[parent].definition == NULL;
        const bool edge_removed = parent != UINT32_MAX && source != NULL &&
            nodes[parent].definition == source && scene->occurrences[i].edge == edge;
        if (nodes[i].definition == NULL || (i != root && !parent_removed && !edge_removed)) {
            continue;
        }
        const struct occurrence_link link = scene->occurrences[i];
        if (link.previous != UINT32_MAX) {
            scene->occurrences[link.previous].next = link.next;
        } else {
            const struct scene_definition *definition = (const struct scene_definition *)nodes[i].definition;
            scene->definitions[definition->index]->first_occurrence = link.next;
        }
        if (link.next != UINT32_MAX) {
            scene->occurrences[link.next].previous = link.previous;
        }
        nodes[i] = sulfur_scene_node_default();
        nodes[i].visible = false;
        scene->removed_occurrences = true;
    }
}

sulfur_status sulfur_scene_remove_occurrence(sulfur_scene *scene, uint32_t occurrence)
{
    if (scene == NULL || scene->sealed || !sulfur_scene_occurrence_exists(&scene->asset, occurrence)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    remove_occurrences(scene, occurrence, NULL, UINT32_MAX);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_remove_definition_child(sulfur_scene *scene, uint32_t parent, uint32_t edge)
{
    if (sulfur_scene_get_definition(scene, parent) == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_definition *source = scene->definitions[parent];
    if (edge >= source->child_count || source->children[edge] == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_extent *extents = calloc(scene->definition_count, sizeof(*extents));
    if (extents == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const uint32_t child = source->children[edge];
    source->children[edge] = UINT32_MAX;
    const sulfur_status status = measure_definitions(scene, extents);
    if (status == SULFUR_STATUS_SUCCESS) {
        commit_extents(scene, extents);
        --scene->definitions[child]->incoming;
        remove_occurrences(scene, UINT32_MAX, &source->node, edge);
    } else {
        source->children[edge] = child;
    }
    free(extents);
    return status;
}

sulfur_status sulfur_scene_remove_definition(sulfur_scene *scene, uint32_t definition)
{
    if (sulfur_scene_get_definition(scene, definition) == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_definition *source = scene->definitions[definition];
    if (source->first_occurrence != UINT32_MAX || source->incoming != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (uint32_t i = 0U; i < source->child_count; ++i) {
        if (source->children[i] != UINT32_MAX) {
            --scene->definitions[source->children[i]]->incoming;
        }
    }
    destroy_definition(source);
    scene->definitions[definition] = NULL;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_add_node(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *index)
{
    if (scene == NULL || node == NULL || index == NULL || scene->sealed ||
        (node->parent != UINT32_MAX && !sulfur_scene_occurrence_exists(&scene->asset, node->parent))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t parent = node->parent;
    uint32_t definition;
    sulfur_status status = sulfur_scene_add_definition(scene, node, &definition);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instantiate(scene, definition, parent, index);
        if (status != SULFUR_STATUS_SUCCESS) {
            destroy_definition(scene->definitions[--scene->definition_count]);
        }
    }
    return status;
}

sulfur_status sulfur_scene_add_occurrence(sulfur_scene *scene, const sulfur_scene_node *definition,
    uint32_t parent, uint32_t *index)
{
    if (scene == NULL || definition == NULL || scene->sealed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0U; i < scene->definition_count; ++i) {
        if (sulfur_scene_get_definition(scene, i) == definition) {
            return sulfur_scene_instantiate(scene, i, parent, index);
        }
    }
    sulfur_scene_node node = *definition;
    node.parent = parent;
    return sulfur_scene_add_node(scene, &node, index);
}

const sulfur_scene_asset *sulfur_scene_get_asset(sulfur_scene *scene)
{
    if (scene == NULL) {
        return NULL;
    }
    if (!scene->sealed) {
        sulfur_scene_node *nodes = (sulfur_scene_node *)scene->asset.nodes;
        for (uint32_t i = 0U; i < scene->asset.node_count; ++i) {
            const sulfur_scene_node *definition = nodes[i].definition;
            if (definition != NULL) {
                const uint32_t parent = nodes[i].parent;
                nodes[i] = *definition;
                nodes[i].parent = parent;
                nodes[i].definition = definition;
            }
        }
        scene->sealed = true;
    }
    return &scene->asset;
}
