#include "scene_internal.h"

#include <sulfur/math/arithmetic.h>
#include <sulfur/scheduler_native.h>

#include <math.h>
#include <float.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct node_state {
    uint32_t parent, lod_level, lod_child, child_count, fog_child, navigation_child;
    bool dirty, changed, visible, resolved_visible, hidden, exclude_from_shadows;
    uint64_t decal_layers;
};

enum property_override {
    OVERRIDE_LOCAL = 1U << 0,
    OVERRIDE_PLACEMENT = 1U << 1,
    OVERRIDE_VISIBILITY = 1U << 2,
    OVERRIDE_MESH = 1U << 3,
    OVERRIDE_ASSOCIATIONS = 1U << 4,
};

struct mesh_attribute_edit {
    sulfur_scene_mesh mesh;
    sulfur_vec3f *positions, *normals;
    void *owner;
    void (*release)(void *);
    size_t geometry_bytes, attribute_bytes;
    uint64_t revision, geometry_revision;
};

struct morph_position_edit {
    struct morph_position_edit *next;
    uint32_t channel, shape;
    sulfur_vec3f values[];
};

struct backdrop_edit {
    sulfur_environment_backdrop backdrop;
    sulfur_environment_source source;
    sulfur_environment_color_stop *stops;
    uint64_t revision;
};

struct scene_texture_image {
    sulfur_scene_texture_image value;
    void *owner;
    void (*release)(void *);
    size_t references;
    uint64_t revision;
};

struct scene_texture_edit {
    struct scene_texture_edit *next;
    const sulfur_texture_resource *binding;
    struct scene_texture_image *image;
};

struct definition_state {
    sulfur_mat4f local;
    sulfur_mat4d local64;
    sulfur_scene_placement placement;
    uint64_t *materials;
    float *morphs;
    struct morph_position_edit *morph_positions;
    size_t morph_position_bytes;
    uint64_t morph_position_revision;
    uint32_t mesh, camera, light;
    uint8_t overrides;
    bool precise_local, visible;
    bool has_switch, has_texture_transform, has_camera_fov, has_navigation, has_fog, has_background_transparency;
    bool has_collision_enabled, collision_enabled;
    bool has_billboard_axis;
    sulfur_vec3f billboard_axis;
    int32_t switch_choice;
    float camera_fov, background_transparency;
    sulfur_texture_transform texture_transform;
    struct scene_texture_edit *textures;
    uint64_t texture_revision;
    sulfur_scene_navigation navigation;
    sulfur_fog fog;
    struct backdrop_edit *background;
};

struct spatial_state {
    sulfur_scene_placement placement;
    sulfur_mat4d local, world, external_world;
    const void *world_authority;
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

struct binding_stack {
    sulfur_scene_binding *entries;
    uint32_t count, capacity;
};

struct camera_offset {
    uint32_t occurrence;
    sulfur_vec3d displacement, pivot;
    sulfur_quatd rotation;
    sulfur_vec2f center_offset, size_scale;
    float near_plane, far_plane;
};

struct camera_animation {
    sulfur_scene_camera_pose from, to;
    uint32_t occurrence;
    double start, duration;
    bool active, smooth;
};

struct scene_particle {
    sulfur_mat4d birth_frame;
    sulfur_vec3d position, velocity, acceleration, spin_axis, step_position, step_velocity;
    long double birth, death;
    double lifetime, size, rotation, angular_velocity, damping, angular_damping, step, step_rotation,
        step_angular_velocity, velocity_acceleration;
    uint64_t steps;
    bool local, integrated;
};

struct sulfur_scene_particle_emitter {
    sulfur_scene_instance *instance;
    sulfur_scene_particle_emitter *next;
    sulfur_scene_particle_emitter_description description;
    sulfur_scene_particle_key *keys;
    sulfur_scene_particle_curve_point *curve_points;
    struct scene_particle *particles;
    sulfur_mat4d detached_frame;
    uint32_t occurrence, count;
    uint64_t seed, random;
    long double time, phase;
    double cosine_spread;
    bool running, paused, starting, retired;
};

struct sulfur_scene_instance {
    const sulfur_scene_asset *asset, *source_asset;
    sulfur_mat4f root, *local, *world;
    sulfur_mat4d root64, convention;
    sulfur_scene_axes axes;
    double unit_meters;
    bool convert_convention;
    struct node_state *nodes;
    uint32_t *last_descendant, *order;
    uint8_t *overrides;
    struct spatial_state *spatial;
    struct definition_state **definitions;
    struct mesh_attribute_edit **mesh_edits;
    size_t morph_position_bytes;
    uint64_t mesh_revision;
    size_t mesh_edit_bytes;
    sulfur_scene_light **lights, **occurrence_lights;
    sulfur_scene_camera **cameras, **occurrence_cameras;
    struct material_edit **materials;
    struct section_material_edit **section_materials;
    uint32_t material_variant;
    sulfur_scene_environment environment;
    struct binding_stack bindings[SULFUR_SCENE_BINDABLE_COUNT];
    uint32_t root_local_fog;
    struct camera_offset *camera_offsets;
    uint32_t camera_offset_count, camera_offset_capacity;
    struct camera_animation camera_animation;
    sulfur_scene_camera_pose evaluated_camera;
    bool has_evaluated_camera;
    bool environment_edited;
    struct resource_state resources, authored_resources;
    void *evaluation_workspace, *time_workspace, *interpolation_workspace;
    void (*release_interpolation)(void *);
    void (*release_workspace)(void *);
    double time;
    uint64_t revision, material_revision, lighting_revision, structure_revision, backdrop_revision;
    sulfur_scene_particle_emitter *particle_emitters;
    uint64_t particle_resource_revision;
    sulfur_scene_decal *decals;
    uint64_t decal_sequence, decal_revision;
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

struct scene_owned_resource {
    struct scene_owned_resource *next;
    void *value;
    void (*release)(void *);
};

struct scene_subscene {
    atomic_size_t references;
    void (*release)(void *);
    void *owner;
    const sulfur_scene_asset *source;
    sulfur_scene_subscene_mapping base;
    uint32_t parent, definitions, meshes, cameras, lights;
    sulfur_scene_skin **skins;
};

struct sulfur_scene {
    sulfur_scene_asset asset;
    void *variant_storage;
    size_t variant_storage_bytes;
    sulfur_scene_environment environment;
    sulfur_scene *resource_owner;
    struct scene_owned_resource *owned_resources;
    struct scene_subscene **subscenes;
    uint32_t subscene_count, subscene_capacity;
    struct scene_definition **definitions;
    struct occurrence_link *occurrences;
    sulfur_scene_limits limits;
    uint32_t definition_count, definition_capacity;
    uint32_t occurrence_capacity;
    uint32_t node_capacity, mesh_capacity, camera_capacity, light_capacity, material_capacity;
    atomic_size_t references;
    bool sealed, removed_occurrences, runtime_hierarchy, borrowed_resources, owns_import_tables;
};

static const struct scene_definition *occurrence_definition(const sulfur_scene_asset *asset, uint32_t node)
{
    return (const struct scene_definition *)asset->nodes[node].definition;
}

static int compare_variant_bindings(const void *first, const void *second)
{
    const sulfur_scene_material_variant_binding *a = first, *b = second;
    if (a->mesh != b->mesh) {
        return a->mesh < b->mesh ? -1 : 1;
    }
    return (a->section > b->section) - (a->section < b->section);
}

static bool valid_variant(const sulfur_scene_asset *asset, const sulfur_scene_material_variant *variant)
{
    if (variant->name == NULL || (variant->binding_count != 0 && variant->bindings == NULL)) {
        return false;
    }
    for (uint32_t i = 0; i < variant->binding_count; ++i) {
        const sulfur_scene_material_variant_binding *binding = &variant->bindings[i];
        if (binding->mesh >= asset->mesh_count || binding->section >= asset->meshes[binding->mesh].geometry.section_count ||
            binding->material >= asset->material_count ||
            (i != 0 && compare_variant_bindings(binding - 1, binding) >= 0)) {
            return false;
        }
    }
    return true;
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
        const sulfur_status status = sulfur_reference_frame_information(placement->frame, &revision, &moving);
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

const sulfur_scene_mesh *sulfur_scene_instance_mesh_resource(const sulfur_scene_instance *instance, uint32_t index,
    uint64_t *revision)
{
    if (revision != NULL) *revision = 0;
    if (instance == NULL || index >= instance->asset->mesh_count) return NULL;
    const struct mesh_attribute_edit *edit = instance->mesh_edits != NULL ? instance->mesh_edits[index] : NULL;
    if (edit != NULL) {
        if (revision != NULL) *revision = edit->revision;
        return &edit->mesh;
    }
    return &instance->asset->meshes[index];
}

static void clear_mesh_attributes(sulfur_scene_instance *instance)
{
    if (instance->mesh_edits != NULL) {
        for (uint32_t i = 0; i < instance->asset->mesh_count; ++i) {
            struct mesh_attribute_edit *edit = instance->mesh_edits[i];
            if (edit != NULL) {
                free(edit->positions);
                free(edit->normals);
                if (edit->release != NULL) edit->release(edit->owner);
                free(edit);
            }
        }
        free(instance->mesh_edits);
        instance->mesh_edits = NULL;
        instance->mesh_edit_bytes = 0;
    }
}

bool sulfur_scene_instance_mesh_geometry_replaced(const sulfur_scene_instance *instance, uint32_t mesh)
{
    return sulfur_scene_instance_mesh_geometry_revision(instance, mesh) != 0;
}

uint64_t sulfur_scene_instance_mesh_geometry_revision(const sulfur_scene_instance *instance, uint32_t mesh)
{
    return instance != NULL && mesh < instance->asset->mesh_count && instance->mesh_edits != NULL &&
        instance->mesh_edits[mesh] != NULL ? instance->mesh_edits[mesh]->geometry_revision : 0;
}

const sulfur_scene_mesh *sulfur_scene_node_mesh(const sulfur_scene_instance *instance, uint32_t node)
{
    if (!valid_node(instance, node)) {
        return NULL;
    }
    const uint32_t index = effective_mesh(instance, node);
    return sulfur_scene_instance_mesh_resource(instance,index,NULL);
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
    return sulfur_scene_instance_mesh_resource(instance,mesh,NULL);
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
            while (ancestor != UINT32_MAX && ancestor != root) {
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

void *sulfur_scene_get_interpolation_workspace(const sulfur_scene_instance *instance)
{
    return instance->interpolation_workspace;
}

void sulfur_scene_set_interpolation_workspace(sulfur_scene_instance *instance, void *workspace, void (*release)(void *))
{
    if (instance->release_interpolation != NULL) {
        instance->release_interpolation(instance->interpolation_workspace);
    }
    instance->interpolation_workspace = workspace;
    instance->release_interpolation = release;
}

void *sulfur_scene_get_time_workspace(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->time_workspace : NULL;
}

void sulfur_scene_set_time_workspace(sulfur_scene_instance *instance, void *workspace)
{
    instance->time_workspace = workspace;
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

static void dirty_all(sulfur_scene_instance *instance);

static void dirty(sulfur_scene_instance *instance, uint32_t node)
{
    if (instance->order != NULL) {
        dirty_all(instance);
        return;
    }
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
    if (instance->order != NULL) return;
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

sulfur_status sulfur_scene_instance_lod_level(const sulfur_scene_instance *instance, uint32_t definition, uint32_t *level)
{
    if (instance == NULL || level == NULL || instance->asset == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t occurrence = sulfur_scene_next_occurrence(instance->asset, definition, UINT32_MAX);
    if (occurrence == UINT32_MAX || occurrence >= instance->asset->node_count ||
        !instance->asset->nodes[occurrence].lod) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *level = instance->nodes[occurrence].lod_level;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_switch(sulfur_scene_instance *instance, uint32_t definition, int32_t choice)
{
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,definition);
    if (node == NULL || !node->switch_node || choice < -1) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS && (edit->has_switch ? edit->switch_choice : node->switch_choice) != choice) {
        edit->has_switch = true;
        edit->switch_choice = choice;
        dirty_definition(instance,definition,0);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_billboard_axis(sulfur_scene_instance *instance,uint32_t definition,sulfur_vec3f axis)
{
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,definition);
    if (node == NULL || !node->billboard || !isfinite(axis.x) || !isfinite(axis.y) || !isfinite(axis.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_vec3f prior = edit->has_billboard_axis ? edit->billboard_axis : node->billboard_axis;
        if (prior.x != axis.x || prior.y != axis.y || prior.z != axis.z) {
            edit->has_billboard_axis = true;
            edit->billboard_axis = axis;
            dirty_definition(instance,definition,0);
        }
    }
    return status;
}

static void release_texture_image(struct scene_texture_image *image)
{
    if (image != NULL && --image->references == 0) {
        if (image->release != NULL) image->release(image->owner);
        free(image);
    }
}

static struct scene_texture_edit *find_texture_edit(const struct definition_state *definition,
    const sulfur_texture_resource *binding)
{
    for (struct scene_texture_edit *edit = definition->textures; edit != NULL; edit = edit->next) {
        if (edit->binding == binding) return edit;
    }
    return NULL;
}

sulfur_status sulfur_scene_instance_set_definition_texture_image(sulfur_scene_instance *instance,
    const uint32_t *definitions, uint32_t count, const sulfur_texture_resource *binding,
    sulfur_scene_texture_image image, void *owner, void (*release)(void *))
{
    if (instance == NULL || definitions == NULL || count == 0 || binding == NULL ||
        (image.image != NULL && (owner == NULL || release == NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < count; ++i) {
        struct definition_state *definition;
        const sulfur_status status = get_mutable_definition(instance,definitions[i],&definition);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (find_texture_edit(definition,binding) == NULL) {
            struct scene_texture_edit *edit = malloc(sizeof(*edit));
            if (edit == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            *edit = (struct scene_texture_edit){.next = definition->textures,.binding = binding};
            definition->textures = edit;
        }
        const sulfur_scene_node *node = sulfur_scene_get_definition(instance->asset->native_scene,definitions[i]);
        if (node->background_texture_bindings != NULL && definition->background == NULL) {
            if (node->background == NULL || node->background->source == NULL ||
                node->background->source->type != SULFUR_ENVIRONMENT_BACKDROP || node->background->source->backdrop == NULL)
                return SULFUR_STATUS_INVALID_ARGUMENT;
            struct backdrop_edit *backdrop = calloc(1,sizeof(*backdrop));
            if (backdrop == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            backdrop->backdrop = *node->background->source->backdrop;
            backdrop->source = *node->background->source;
            backdrop->source.backdrop = &backdrop->backdrop;
            definition->background = backdrop;
        }
    }
    struct scene_texture_image *replacement = malloc(sizeof(*replacement));
    if (replacement == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *replacement = (struct scene_texture_image){.value = image,.owner = owner,.release = release,
        .revision = ++instance->material_revision};
    for (uint32_t i = 0; i < count; ++i) {
        struct definition_state *definition = instance->definitions[definitions[i]];
        struct scene_texture_edit *edit = find_texture_edit(definition,binding);
        if (edit->image == replacement) continue;
        release_texture_image(edit->image);
        ++replacement->references;
        edit->image = replacement;
        definition->texture_revision = replacement->revision;
        const sulfur_scene_node *node = sulfur_scene_get_definition(instance->asset->native_scene,definitions[i]);
        if (node->background_texture_bindings != NULL) {
            for (size_t face = 0; face < SULFUR_ENVIRONMENT_FACE_COUNT; ++face) {
                if (node->background_texture_bindings[face] == binding)
                    definition->background->backdrop.faces[face] = image.image;
            }
            definition->background->revision = ++instance->backdrop_revision;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_texture_image *sulfur_scene_instance_texture_image(const sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_texture_resource *binding, uint64_t *revision)
{
    if (revision != NULL) *revision = 0;
    if (binding == NULL || !valid_node(instance,occurrence)) return NULL;
    const struct definition_state *definition = definition_state(instance,occurrence);
    const struct scene_texture_edit *edit = definition != NULL ? find_texture_edit(definition,binding) : NULL;
    if (edit == NULL || edit->image == NULL) return NULL;
    if (revision != NULL) *revision = edit->image->revision;
    return &edit->image->value;
}

uint64_t sulfur_scene_instance_texture_revision(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    if (!valid_node(instance,occurrence)) return 0;
    const struct definition_state *definition = definition_state(instance,occurrence);
    return definition != NULL ? definition->texture_revision : 0;
}

sulfur_status sulfur_scene_instance_set_definition_texture_transform(sulfur_scene_instance *instance,
    uint32_t definition, const sulfur_texture_transform *transform)
{
    if (transform == NULL || !sulfur_texture_transform_valid(*transform)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS && (!edit->has_texture_transform ||
        memcmp(&edit->texture_transform,transform,sizeof(*transform)) != 0)) {
        edit->has_texture_transform = true;
        edit->texture_transform = *transform;
        ++instance->material_revision;
        dirty_definition(instance,definition,0);
    }
    return status;
}

const sulfur_texture_transform *sulfur_scene_instance_texture_transform(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    if (!valid_node(instance,occurrence)) return NULL;
    const struct definition_state *edit = definition_state(instance,occurrence);
    return edit != NULL && edit->has_texture_transform ? &edit->texture_transform :
        instance->asset->nodes[occurrence].appearance_texture_transform;
}

sulfur_status sulfur_scene_instance_set_definition_camera_fov(sulfur_scene_instance *instance,uint32_t definition,float radians)
{
    if (!(radians > 0 && radians < SULFUR_MATH_PI_F32)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,definition);
    if (node == NULL || node->camera >= instance->asset->camera_count || instance->asset->cameras[node->camera].orthographic) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS && (!edit->has_camera_fov || edit->camera_fov != radians)) {
        edit->has_camera_fov = true;
        edit->camera_fov = radians;
        dirty_definition(instance,definition,0);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_navigation(sulfur_scene_instance *instance,uint32_t definition,
    const sulfur_scene_navigation *navigation)
{
    if (navigation == NULL || !isfinite(navigation->speed) || navigation->speed < 0 ||
        !isfinite(navigation->visibility_limit) || navigation->visibility_limit < 0 ||
        !isfinite(navigation->transition_time) || navigation->transition_time < 0 ||
        !isfinite(navigation->radius) || navigation->radius < 0 ||
        !isfinite(navigation->eye_height) || navigation->eye_height < 0 ||
        !isfinite(navigation->step_height) || navigation->step_height < 0 ||
        navigation->mode_count > SULFUR_SCENE_NAV_MODE_COUNT) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        edit->has_navigation = true;
        edit->navigation = *navigation;
        ++instance->lighting_revision;
        dirty_definition(instance,definition,0);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_fog(sulfur_scene_instance *instance,uint32_t definition,const sulfur_fog *fog)
{
    if (fog == NULL || !sulfur_fog_valid(fog)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        edit->has_fog = true;
        edit->fog = *fog;
        const sulfur_scene_asset *asset = instance->asset;
        for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); occurrence != UINT32_MAX;
             occurrence = sulfur_scene_next_occurrence(asset,definition,occurrence)) {
            if (!asset->nodes[occurrence].local_fog) continue;
            const uint32_t parent = instance->nodes[occurrence].parent;
            uint32_t *slot = parent == UINT32_MAX ? &instance->root_local_fog : &instance->nodes[parent].fog_child;
            *slot = UINT32_MAX;
            for (uint32_t i = parent == UINT32_MAX ? 0 : parent+1; i < asset->node_count; ++i) {
                if (instance->nodes[i].parent != parent || !asset->nodes[i].has_fog || !asset->nodes[i].local_fog) continue;
                const struct definition_state *candidate = definition_state(instance,i);
                const sulfur_fog *value = candidate != NULL && candidate->has_fog ? &candidate->fog : &asset->nodes[i].fog;
                if (value->enabled && value->visibility_range > 0) {
                    *slot = i;
                    break;
                }
            }
        }
        dirty_definition(instance,definition,0);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_definition_background_transparency(sulfur_scene_instance *instance,
    uint32_t definition,float transparency)
{
    if (!(transparency >= 0 && transparency <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,definition);
    if (node == NULL || node->background == NULL || node->background->source == NULL ||
        node->background->source->backdrop == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS && (!edit->has_background_transparency ||
        edit->background_transparency != transparency)) {
        edit->background_transparency = transparency;
        edit->has_background_transparency = true;
        dirty_definition(instance,definition,0);
    }
    return status;
}

const sulfur_environment_backdrop *sulfur_scene_instance_definition_backdrop(const sulfur_scene_instance *instance,
    uint32_t definition)
{
    const sulfur_scene *scene = instance != NULL ? instance->asset->native_scene : NULL;
    const sulfur_scene_node *node = sulfur_scene_get_definition(scene,definition);
    if (node == NULL || node->background == NULL || node->background->source == NULL) return NULL;
    const struct definition_state *edit = instance->definitions != NULL ? instance->definitions[definition] : NULL;
    return edit != NULL && edit->background != NULL ? &edit->background->backdrop : node->background->source->backdrop;
}

sulfur_status sulfur_scene_instance_set_definition_gradient(sulfur_scene_instance *instance, uint32_t definition,
    bool ground, const sulfur_environment_color_stop *stops, uint32_t count)
{
    const sulfur_environment_backdrop *previous = sulfur_scene_instance_definition_backdrop(instance,definition);
    if (previous == NULL || count > 1024 || (count != 0 && stops == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const unsigned current_count = ground ? previous->ground_count : previous->sky_count;
    const sulfur_environment_color_stop *current = ground ? previous->ground : previous->sky;
    if (current_count == count && (count == 0 || memcmp(current,stops,count*sizeof(*stops)) == 0)) return SULFUR_STATUS_SUCCESS;
    sulfur_environment_backdrop backdrop = *previous;
    if (ground) {
        backdrop.ground = stops;
        backdrop.ground_count = count;
    } else {
        backdrop.sky = stops;
        backdrop.sky_count = count;
    }
    sulfur_environment_source source = {.type = SULFUR_ENVIRONMENT_BACKDROP,.backdrop = &backdrop};
    sulfur_status status = sulfur_environment_source_validate(&source);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t total = backdrop.sky_count + backdrop.ground_count;
    sulfur_environment_color_stop *copy = calloc(total != 0 ? total : 1,sizeof(*copy));
    if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (backdrop.sky_count != 0) memcpy(copy,backdrop.sky,backdrop.sky_count*sizeof(*copy));
    if (backdrop.ground_count != 0) memcpy(copy+backdrop.sky_count,backdrop.ground,backdrop.ground_count*sizeof(*copy));
    struct definition_state *edit;
    status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS && edit->background == NULL) {
        edit->background = calloc(1,sizeof(*edit->background));
        if (edit->background == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(copy);
        return status;
    }
    struct backdrop_edit *override = edit->background;
    free(override->stops);
    override->stops = copy;
    override->backdrop = backdrop;
    override->backdrop.sky = copy;
    override->backdrop.ground = copy + backdrop.sky_count;
    override->source = source;
    override->source.backdrop = &override->backdrop;
    dirty_definition(instance,definition,0);
    override->revision = ++instance->backdrop_revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_resources(const sulfur_scene_instance *instance, uint32_t definition,
    uint32_t mesh, const sulfur_scene_mesh *replacement, struct resource_state *resources);
static void release_resources(struct resource_state *resources);
static void clear_section_materials(struct section_material_edit *edit);

size_t sulfur_scene_instance_mesh_edit_bytes(const sulfur_scene_instance *instance)
{
    return instance->mesh_edit_bytes;
}

sulfur_status sulfur_scene_instance_replace_mesh_geometry_ex(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_mesh_asset *geometry, const sulfur_mesh_mappings *mappings, size_t bytes, size_t limit,
    bool allow_section_changes, void *owner, void (*release)(void *))
{
    const sulfur_scene_mesh *source = sulfur_scene_instance_mesh_resource(instance,mesh,NULL);
    if (source == NULL || geometry == NULL || owner == NULL || release == NULL || source->skin != NULL ||
        source->morph_count != 0 || (geometry->section_count != 0 && geometry->sections == NULL))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool layout_changed = geometry->section_count != source->geometry.section_count;
    if (!allow_section_changes && (layout_changed || geometry->section_count == 0))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (geometry->section_count == 0 && (geometry->index_count != 0 || geometry->vertex_count != 0))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mesh_asset replacement = *geometry;
    replacement.materials = source->geometry.materials;
    replacement.material_count = source->geometry.material_count;
    replacement.images = source->geometry.images;
    replacement.image_count = source->geometry.image_count;
    for (uint32_t i = 0; i < geometry->section_count; ++i) {
        const sulfur_mesh_section *section = &geometry->sections[i];
        if (allow_section_changes ? !sulfur_mesh_section_valid(&replacement, section) :
            ((section->material != UINT32_MAX && section->material >= replacement.material_count) ||
                section->topology != source->geometry.sections[i].topology))
            return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->mesh_edits == NULL) {
        instance->mesh_edits = calloc(instance->asset->mesh_count,sizeof(*instance->mesh_edits));
        if (instance->mesh_edits == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    struct mesh_attribute_edit *edit = instance->mesh_edits[mesh];
    const size_t previous = edit != NULL ? edit->geometry_bytes + edit->attribute_bytes : 0;
    const size_t occupied = instance->mesh_edit_bytes - previous;
    if (occupied > limit || bytes > limit - occupied) return SULFUR_STATUS_INVALID_RANGE;
    struct resource_state resources = {0};
    if (layout_changed) {
        sulfur_scene_mesh new_mesh = *source;
        new_mesh.geometry = replacement;
        const sulfur_status status = prepare_resources(instance, UINT32_MAX, mesh, &new_mesh, &resources);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_resources(&resources);
            return status;
        }
    }
    if (edit == NULL) {
        edit = calloc(1,sizeof(*edit));
        if (edit == NULL) {
            release_resources(&resources);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        edit->mesh = *source;
        instance->mesh_edits[mesh] = edit;
    } else {
        free(edit->positions);
        free(edit->normals);
        if (edit->release != NULL) edit->release(edit->owner);
        edit->positions = edit->normals = NULL;
        edit->attribute_bytes = 0;
    }
    instance->mesh_edit_bytes = instance->mesh_edit_bytes - previous + bytes;
    edit->mesh.geometry = replacement;
    edit->mesh.source_mappings = mappings;
    edit->geometry_bytes = bytes;
    edit->owner = owner;
    edit->release = release;
    edit->revision = ++instance->mesh_revision;
    edit->geometry_revision = edit->revision;
    if (layout_changed) {
        if (instance->authored_resources.morph_offsets == NULL) {
            instance->authored_resources = instance->resources;
        } else {
            release_resources(&instance->resources);
        }
        instance->resources = resources;
        ++instance->structure_revision;
        ++instance->material_revision;
    }
    for (uint32_t occurrence = 0; occurrence < instance->asset->node_count; ++occurrence) {
        if (!valid_node(instance,occurrence) || effective_mesh(instance,occurrence) != mesh) continue;
        if (layout_changed && instance->section_materials != NULL) {
            clear_section_materials(instance->section_materials[occurrence]);
            instance->section_materials[occurrence] = NULL;
        }
        if (layout_changed && instance->definitions != NULL && instance->asset->native_scene != NULL) {
            const uint32_t id = occurrence_definition(instance->asset, occurrence)->index;
            if (instance->definitions[id] != NULL) {
                free(instance->definitions[id]->materials);
                instance->definitions[id]->materials = NULL;
            }
        }
        dirty(instance,occurrence);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_replace_mesh_geometry(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_mesh_asset *geometry, size_t bytes, void *owner, void (*release)(void *))
{
    return sulfur_scene_instance_replace_mesh_geometry_ex(instance, mesh, geometry, NULL, bytes, 64U << 20,
        false, owner, release);
}

struct scene_primitive_edit {
    sulfur_primitive_mesh *primitive;
    sulfur_mesh_mappings mappings;
    void *mapping_storage;
    sulfur_mesh_section sections[];
};

static void release_scene_primitive(void *data)
{
    struct scene_primitive_edit *edit = data;
    sulfur_primitive_mesh_destroy(edit->primitive);
    free(edit->mapping_storage);
    free(edit);
}

sulfur_status sulfur_scene_instance_replace_primitive(sulfur_scene_instance *instance, uint32_t mesh,
    sulfur_primitive_mesh **owned_primitive, uint32_t material, bool solid, bool retain_sources,
    bool allow_section_changes, size_t retained_overhead, size_t byte_limit)
{
    if (owned_primitive == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_primitive_mesh *primitive = *owned_primitive;
    const uint32_t section_count = primitive != NULL ? primitive->section_count : 0;
    const uint64_t owner_bytes = sizeof(struct scene_primitive_edit) + (uint64_t)section_count * sizeof(sulfur_mesh_section);
    uint64_t bytes = owner_bytes;
    if (primitive != NULL) {
        const size_t vertex_width = sizeof(sulfur_vec3f) +
            (primitive->normals != NULL ? sizeof(sulfur_vec3f) : 0) +
            (primitive->texcoords != NULL ? sizeof(sulfur_vec2f) : 0) +
            (primitive->colors != NULL ? sizeof(sulfur_vec4f) : 0) +
            (primitive->tangents != NULL ? sizeof(sulfur_vec4f) : 0) +
            ((primitive->source_vertices != NULL) + (primitive->position_ids != NULL)) * sizeof(uint32_t);
        bytes += sizeof(*primitive) + (uint64_t)primitive->geometry.vertex_count * vertex_width +
            (uint64_t)primitive->geometry.index_count * sizeof(uint32_t) +
            (uint64_t)section_count * sizeof(*primitive->sections);
        if (primitive->source_cells != NULL) bytes += (uint64_t)(primitive->geometry.index_count / 3U) * sizeof(uint32_t);
    }
    if (retained_overhead > byte_limit || bytes > byte_limit-retained_overhead) return SULFUR_STATUS_INVALID_RANGE;
    struct scene_primitive_edit *edit = calloc(1,(size_t)owner_bytes);
    if (edit == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_mesh_asset geometry = {0};
    sulfur_status status = primitive != NULL ?
        sulfur_mesh_asset_from_primitive(primitive,edit->sections,section_count,&geometry) : SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < geometry.section_count; ++i) {
        edit->sections[i].material = material;
        edit->sections[i].double_sided = !solid;
        edit->sections[i].single_sided = solid;
    }
    size_t mapped = 0;
    if (status == SULFUR_STATUS_SUCCESS && primitive != NULL && retain_sources) {
        status = sulfur_mesh_map_primitive_sources(primitive,byte_limit-retained_overhead-(size_t)bytes,
            &edit->mappings,&edit->mapping_storage,&mapped);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_replace_mesh_geometry_ex(instance,mesh,&geometry,
            edit->mapping_storage != NULL ? &edit->mappings : NULL,(size_t)bytes+retained_overhead+mapped,byte_limit,
            allow_section_changes,edit,release_scene_primitive);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        edit->primitive = primitive;
        *owned_primitive = NULL;
    } else {
        release_scene_primitive(edit);
    }
    return status;
}

sulfur_status sulfur_scene_instance_set_mesh_attributes(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_vec3f *positions, const sulfur_vec3f *normals, uint32_t count)
{
    const sulfur_scene_mesh *source = sulfur_scene_instance_mesh_resource(instance,mesh,NULL);
    if (source == NULL || count == 0 || (positions == NULL && normals == NULL) ||
        count != source->geometry.vertex_count || source->skin != NULL || source->morph_count != 0 ||
        count > (64U*1024*1024)/sizeof(sulfur_vec3f)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mesh_bounds bounds = source->geometry.bounds;
    sulfur_status status = positions != NULL ? sulfur_mesh_bounds_f32(positions,count,&bounds) : SULFUR_STATUS_SUCCESS;
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0; normals != NULL && i < count; ++i) {
        if (!isfinite(normals[i].x) || !isfinite(normals[i].y) || !isfinite(normals[i].z)) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t bytes = count*sizeof(sulfur_vec3f);
    const bool change_position = positions != NULL && memcmp(source->geometry.positions,positions,bytes) != 0;
    const bool change_normal = normals != NULL && (source->geometry.normals == NULL ||
        memcmp(source->geometry.normals,normals,bytes) != 0);
    if (!change_position && !change_normal) return SULFUR_STATUS_SUCCESS;
    if (instance->mesh_edits == NULL) {
        instance->mesh_edits = calloc(instance->asset->mesh_count,sizeof(*instance->mesh_edits));
        if (instance->mesh_edits == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    struct mesh_attribute_edit *edit = instance->mesh_edits[mesh];
    if (edit == NULL) {
        edit = calloc(1,sizeof(*edit));
        if (edit == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        edit->mesh = *source;
        instance->mesh_edits[mesh] = edit;
    }
    bool new_positions = change_position && edit->positions == NULL;
    bool new_normals = change_normal && edit->normals == NULL;
    size_t growth = bytes*((unsigned)new_positions+(unsigned)new_normals);
    const size_t limit = 64U << 20;
    if (growth != 0 && (instance->mesh_edit_bytes > limit || growth > limit - instance->mesh_edit_bytes))
        return SULFUR_STATUS_INVALID_RANGE;
    sulfur_vec3f *position_copy = new_positions ? malloc(bytes) : edit->positions;
    sulfur_vec3f *normal_copy = new_normals ? malloc(bytes) : edit->normals;
    if ((change_position && position_copy == NULL) || (change_normal && normal_copy == NULL)) {
        if (new_positions) free(position_copy);
        if (new_normals) free(normal_copy);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    instance->mesh_edit_bytes += growth;
    edit->attribute_bytes += growth;
    if (change_position) {
        memcpy(position_copy,positions,bytes);
        edit->positions = position_copy;
        edit->mesh.geometry.positions = position_copy;
        edit->mesh.geometry.bounds = bounds;
    }
    if (change_normal) {
        memcpy(normal_copy,normals,bytes);
        edit->normals = normal_copy;
        edit->mesh.geometry.normals = normal_copy;
    }
    edit->revision = ++instance->mesh_revision;
    for (uint32_t occurrence = 0; occurrence < instance->asset->node_count; ++occurrence) {
        if (valid_node(instance,occurrence) && effective_mesh(instance,occurrence) == mesh) {
            dirty(instance,occurrence);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void clear_morph_positions(sulfur_scene_instance *instance,struct definition_state *state)
{
    while (state->morph_positions != NULL) {
        struct morph_position_edit *edit = state->morph_positions;
        state->morph_positions = edit->next;
        free(edit);
    }
    instance->morph_position_bytes -= state->morph_position_bytes;
    state->morph_position_bytes = 0;
    state->morph_position_revision = 0;
}

static void clear_definitions(sulfur_scene_instance *instance)
{
    if (instance->definitions != NULL) {
        for (uint32_t i = 0U; i < instance->asset->native_scene->definition_count; ++i) {
            if (instance->definitions[i] != NULL) {
                free(instance->definitions[i]->materials);
                free(instance->definitions[i]->morphs);
                struct backdrop_edit *background = instance->definitions[i]->background;
                if (background != NULL) {
                    free(background->stops);
                    free(background);
                }
                struct scene_texture_edit *texture = instance->definitions[i]->textures;
                while (texture != NULL) {
                    struct scene_texture_edit *next = texture->next;
                    release_texture_image(texture->image);
                    free(texture);
                    texture = next;
                }
                clear_morph_positions(instance,instance->definitions[i]);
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

static void clear_camera_edits(sulfur_scene_instance *instance)
{
    sulfur_scene_camera **edits[] = {instance->cameras, instance->occurrence_cameras};
    const uint32_t counts[] = {instance->asset->camera_count, instance->asset->node_count};
    for (size_t i = 0U; i < 2U; ++i) {
        if (edits[i] != NULL) {
            for (uint32_t j = 0U; j < counts[i]; ++j) {
                free(edits[i][j]);
            }
            free(edits[i]);
        }
    }
    instance->cameras = NULL;
    instance->occurrence_cameras = NULL;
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
    return (node->parent == UINT32_MAX || node->parent < index ||
        (asset->native_scene != NULL && asset->native_scene->runtime_hierarchy && node->parent < asset->node_count)) &&
        (node->mesh == UINT32_MAX || node->mesh < asset->mesh_count) &&
        (node->camera == UINT32_MAX || node->camera < asset->camera_count) &&
        (node->light == UINT32_MAX || node->light < asset->light_count) &&
        (node->appearance_texture_transform == NULL ||
            sulfur_texture_transform_valid(*node->appearance_texture_transform)) &&
        sulfur_transform_is_affine_f32(node->local) && sulfur_transform_is_affine_f32(node->geometry_to_node) &&
        valid_placement(&node->placement) && (!coverage.enabled ||
            (coverage.mode >= SULFUR_COVERAGE_OPAQUE && coverage.mode <= SULFUR_COVERAGE_BLENDED &&
             coverage.alpha_cutoff >= 0.f));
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

static sulfur_status make_evaluation_order(sulfur_scene_instance *instance)
{
    const sulfur_scene_asset *asset = instance->asset;
    const sulfur_scene *scene = asset->native_scene;
    if (scene == NULL || !scene->runtime_hierarchy || asset->node_count == 0U) return SULFUR_STATUS_SUCCESS;
    uint32_t offsets[1025] = {0};
    uint32_t *order = malloc((size_t)asset->node_count*sizeof(*order));
    if (order == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const uint32_t depth = valid_node(instance,i) ? scene->occurrences[i].depth : 0;
        ++offsets[depth];
    }
    uint32_t offset = 0;
    for (uint32_t i = 0; i <= scene->limits.max_depth; ++i) {
        const uint32_t count = offsets[i];
        offsets[i] = offset;
        offset += count;
    }
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const uint32_t depth = valid_node(instance,i) ? scene->occurrences[i].depth : 0;
        order[offsets[depth]++] = i;
    }
    instance->order = order;
    return SULFUR_STATUS_SUCCESS;
}

static void index_child_roles(sulfur_scene_instance *instance)
{
    const sulfur_scene_asset *asset = instance->asset;
    const sulfur_scene *scene = asset->native_scene;
    instance->root_local_fog = UINT32_MAX;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        struct node_state *node = &instance->nodes[i];
        node->fog_child = node->navigation_child = UINT32_MAX;
        node->lod_child = node->child_count = 0;
    }
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (!valid_node(instance,i)) continue;
        const uint32_t parent = instance->nodes[i].parent;
        const sulfur_scene_node *source = &asset->nodes[i];
        if (source->has_navigation && parent != UINT32_MAX && asset->nodes[parent].camera != UINT32_MAX &&
            instance->nodes[parent].navigation_child == UINT32_MAX) instance->nodes[parent].navigation_child = i;
        if (source->has_fog && source->local_fog && source->fog.enabled && source->fog.visibility_range > 0) {
            uint32_t *scope = parent == UINT32_MAX ? &instance->root_local_fog : &instance->nodes[parent].fog_child;
            if (*scope == UINT32_MAX) *scope = i;
        }
        if (parent == UINT32_MAX) continue;
        struct node_state *group = &instance->nodes[parent];
        instance->nodes[i].lod_child = group->child_count++;
        if (scene != NULL && scene->runtime_hierarchy && (asset->nodes[parent].lod || asset->nodes[parent].switch_node)) {
            const struct scene_definition *definition = occurrence_definition(asset,parent);
            const uint32_t edge = scene->occurrences[i].edge;
            uint32_t index = 0;
            const uint32_t limit = edge == UINT32_MAX ? definition->child_count : edge;
            for (uint32_t j = 0; j < limit; ++j) index += definition->children[j] != UINT32_MAX;
            if (edge == UINT32_MAX) {
                for (uint32_t j = 0; j < i; ++j) {
                    if (instance->nodes[j].parent == parent && scene->occurrences[j].edge == UINT32_MAX) ++index;
                }
            }
            instance->nodes[i].lod_child = index;
        }
    }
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
        (asset->material_image_count != 0U && asset->material_images == NULL) ||
        (asset->material_variant_count != 0U && asset->material_variants == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; asset->native_scene == NULL && i < asset->material_variant_count; ++i) {
        if (!valid_variant(asset, &asset->material_variants[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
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
    instance->asset = instance->source_asset = asset;
    instance->material_variant = UINT32_MAX;
    instance->root = sulfur_mat4f_identity();
    instance->convention = sulfur_mat4d_identity();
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
    for (unsigned i = 0; i < SULFUR_SCENE_BINDABLE_COUNT; ++i) {
        const bool has_viewpoint = i == SULFUR_SCENE_BIND_NAVIGATION && asset->initial_bindings[SULFUR_SCENE_BIND_VIEWPOINT] != 0;
        const uint32_t capacity = (asset->initial_bindings[i] != 0) + has_viewpoint;
        if (capacity == 0) continue;
        instance->bindings[i].entries = malloc(capacity * sizeof(*instance->bindings[i].entries));
        if (instance->bindings[i].entries == NULL) {
            sulfur_scene_instance_destroy(instance);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        instance->bindings[i].capacity = capacity;
    }
    sulfur_status status = make_evaluation_order(instance);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_instance_reset(instance);
        status = sulfur_scene_instance_update(instance);
    }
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
        while (instance->particle_emitters != NULL) {
            sulfur_scene_particle_emitter_destroy(instance->particle_emitters);
        }
        while (instance->decals != NULL) {
            sulfur_scene_decal_destroy(instance->decals);
        }
        release_workspace(instance);
        clear_mesh_attributes(instance);
        clear_definitions(instance);
        clear_light_edits(instance);
        clear_camera_edits(instance);
        clear_material_edits(instance);
        free(instance->spatial);
        free(instance->nodes);
        free(instance->last_descendant);
        free(instance->order);
        free(instance->overrides);
        release_resources(&instance->resources);
        release_resources(&instance->authored_resources);
        free(instance->local);
        free(instance->world);
        for (unsigned i = 0; i < SULFUR_SCENE_BINDABLE_COUNT; ++i) free(instance->bindings[i].entries);
        free(instance->camera_offsets);
        free(instance->time_workspace);
        sulfur_scene_set_interpolation_workspace(instance, NULL, NULL);
        if (instance->asset != instance->source_asset) sulfur_scene_destroy(instance->source_asset->native_scene);
        sulfur_scene_destroy(instance->asset->native_scene);
        free(instance);
    }
}

void sulfur_scene_instance_reset(sulfur_scene_instance *instance)
{
    if (instance == NULL) {
        return;
    }
    sulfur_scene_particle_emitter *next;
    for (sulfur_scene_particle_emitter *emitter = instance->particle_emitters; emitter != NULL; emitter = next) {
        next = emitter->next;
        sulfur_scene_particle_emitter_stop(emitter, true);
        emitter->time = 0;
        emitter->random = emitter->seed;
        if (emitter->retired) {
            sulfur_scene_particle_emitter_destroy(emitter);
        }
    }
    free(instance->time_workspace);
    instance->time_workspace = NULL;
    sulfur_scene_set_interpolation_workspace(instance, NULL, NULL);
    clear_mesh_attributes(instance);
    clear_definitions(instance);
    clear_light_edits(instance);
    clear_camera_edits(instance);
    clear_material_edits(instance);
    instance->material_variant = UINT32_MAX;
    for (unsigned i = 0; i < SULFUR_SCENE_BINDABLE_COUNT; ++i) {
        struct binding_stack *stack = &instance->bindings[i];
        stack->count = 0;
        const uint32_t initial = instance->asset->initial_bindings[i];
        if (initial != 0 && stack->capacity != 0 && valid_node(instance,initial-1)) {
            stack->entries[stack->count++] = (sulfur_scene_binding){initial-1,0};
        }
    }
    instance->camera_offset_count = 0;
    instance->camera_animation.active = false;
    instance->environment_edited = false;
    ++instance->material_revision;
    ++instance->lighting_revision;
    if (instance->authored_resources.morph_offsets != NULL) {
        release_workspace(instance);
        release_resources(&instance->resources);
        instance->resources = instance->authored_resources;
        instance->authored_resources = (struct resource_state){0};
        ++instance->structure_revision;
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
            const struct spatial_state previous = instance->spatial[i];
            instance->spatial[i] = (struct spatial_state){.placement = node->placement,
                .external_world = previous.external_world, .world_authority = previous.world_authority};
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
    index_child_roles(instance);
    const sulfur_scene_binding camera = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_VIEWPOINT);
    if (camera.occurrence != UINT32_MAX) {
        struct binding_stack *navigation = &instance->bindings[SULFUR_SCENE_BIND_NAVIGATION];
        const uint32_t dedicated = instance->nodes[camera.occurrence].navigation_child;
        if (dedicated != UINT32_MAX && navigation->count < navigation->capacity &&
            (navigation->count == 0 || navigation->entries[navigation->count-1].occurrence != dedicated)) {
            navigation->entries[navigation->count++] = (sulfur_scene_binding){dedicated,camera.time};
        }
    }
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) instance->nodes[i].lod_level = 0;
    instance->has_evaluated_camera = false;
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

sulfur_status sulfur_scene_instance_get_root_f64(const sulfur_scene_instance *instance, sulfur_mat4d *transform)
{
    if (instance == NULL || transform == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *transform = instance->spatial != NULL ? instance->root64 : sulfur_transform_widen_f32(instance->root);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_mat4d presented_root(const sulfur_scene_instance *instance)
{
    sulfur_mat4d root;
    (void)sulfur_scene_instance_get_root_f64(instance, &root);
    return instance->convert_convention ? sulfur_mat4d_multiply(root, instance->convention) : root;
}

static bool valid_axes(sulfur_scene_axes axes)
{
    return (unsigned)axes.right < 7U && (unsigned)axes.up < 7U && (unsigned)axes.front < 7U &&
        axes.right != 0 && axes.up != 0 && axes.front != 0 &&
        (axes.right - 1) / 2 != (axes.up - 1) / 2 &&
        (axes.right - 1) / 2 != (axes.front - 1) / 2 &&
        (axes.up - 1) / 2 != (axes.front - 1) / 2;
}

static int signed_axis(sulfur_scene_axis axis)
{
    const int direction = ((int)axis + 1) / 2;
    return ((int)axis & 1) != 0 ? direction : -direction;
}

static sulfur_scene_axes authored_axes(const sulfur_scene_asset *asset)
{
    return valid_axes(asset->axes) ? asset->axes : (sulfur_scene_axes){
        SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z};
}

static double authored_units(const sulfur_scene_asset *asset)
{
    return isfinite(asset->unit_meters) && asset->unit_meters > 0 ? asset->unit_meters : 1;
}

sulfur_status sulfur_scene_instance_set_axes(sulfur_scene_instance *instance, sulfur_scene_axes axes, double unit_meters)
{
    if (instance == NULL || !valid_axes(axes) || !isfinite(unit_meters) || unit_meters <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_axes source = authored_axes(instance->asset);
    const double scale = authored_units(instance->asset) / unit_meters;
    if (!isfinite(scale) || scale <= 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const bool convert = source.right != axes.right || source.up != axes.up || source.front != axes.front || scale != 1;
    sulfur_mat4d basis = sulfur_mat4d_identity();
    if (convert) {
        const int from[] = {signed_axis(source.right), signed_axis(source.up), signed_axis(source.front)};
        const int to[] = {signed_axis(axes.right), signed_axis(axes.up), signed_axis(axes.front)};
        sulfur_status status = sulfur_coordinate_axes_transform_f64(from, to, scale, &basis);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = enable_spatial(instance);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (memcmp(&instance->convention, &basis, sizeof(basis)) != 0) {
        dirty_all(instance);
    }
    instance->convention = basis;
    instance->convert_convention = convert;
    instance->axes = axes;
    instance->unit_meters = unit_meters;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_axes(const sulfur_scene_instance *instance, sulfur_scene_axes *axes,
    double *unit_meters)
{
    if (instance == NULL || (axes == NULL && unit_meters == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (axes != NULL) {
        *axes = instance->unit_meters > 0 ? instance->axes : authored_axes(instance->asset);
    }
    if (unit_meters != NULL) {
        *unit_meters = instance->unit_meters > 0 ? instance->unit_meters : authored_units(instance->asset);
    }
    return SULFUR_STATUS_SUCCESS;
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

sulfur_status sulfur_scene_instance_set_external_world(sulfur_scene_instance *instance, uint32_t occurrence,
    const void *authority, const sulfur_mat4d *transform)
{
    if (!valid_node(instance, occurrence) || authority == NULL ||
        (transform != NULL && !sulfur_transform_is_affine_f64(*transform))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (transform == NULL && instance->spatial == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = enable_spatial(instance);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct spatial_state *state = &instance->spatial[occurrence];
    if (state->world_authority != NULL && state->world_authority != authority) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (transform != NULL) {
        if (state->world_authority != authority ||
            memcmp(&state->external_world, transform, sizeof(*transform)) != 0) {
            state->external_world = *transform;
            state->world_authority = authority;
            dirty(instance, occurrence);
        }
    } else if (state->world_authority != NULL) {
        state->world_authority = NULL;
        dirty(instance, occurrence);
    }
    return SULFUR_STATUS_SUCCESS;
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

static sulfur_status set_runtime_parent(sulfur_scene_instance *instance,uint32_t occurrence,uint32_t parent);

sulfur_status sulfur_scene_instance_set_parent(sulfur_scene_instance *instance, uint32_t node, uint32_t parent)
{
    if (!valid_node(instance,node) || (parent != UINT32_MAX && !valid_node(instance,parent))) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (instance->nodes[node].parent == parent) return SULFUR_STATUS_SUCCESS;
    if (instance->asset != instance->source_asset || (parent != UINT32_MAX && parent >= node)) {
        return set_runtime_parent(instance,node,parent);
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
        index_child_roles(instance);
        ++instance->structure_revision;
        ++instance->lighting_revision;
        index_subtrees(instance);
        dirty(instance, node);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_find_occurrence(const sulfur_scene_instance *instance, uint32_t scope,
    const char *name, uint32_t *occurrence)
{
    if (occurrence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *occurrence = UINT32_MAX;
    if (instance == NULL || name == NULL || *name == '\0' ||
        (scope != UINT32_MAX && !valid_node(instance, scope))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) {
        if (!valid_node(instance, i)) {
            continue;
        }
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        const char *authored = node->definition != NULL ? node->definition->name : node->name;
        if (authored == NULL || strcmp(authored, name) != 0) {
            continue;
        }
        uint32_t ancestor = i;
        while (ancestor != scope && ancestor != UINT32_MAX) {
            ancestor = instance->nodes[ancestor].parent;
        }
        if (ancestor == scope) {
            *occurrence = i;
            break;
        }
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

sulfur_status sulfur_scene_instance_set_hidden(sulfur_scene_instance *instance, uint32_t node, bool hidden)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (instance->nodes[node].hidden != hidden) {
        instance->nodes[node].hidden = hidden;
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

static sulfur_mat4d billboard_world(sulfur_mat4d world, sulfur_vec3f axis,
    const sulfur_scene_camera_pose *camera)
{
    sulfur_vec3d facing = sulfur_vec3d_sub(camera->origin,(sulfur_vec3d){world.m[3],world.m[7],world.m[11]});
    sulfur_vec3d up;
    if ((camera->orthographic &&
        sulfur_quatd_rotate_vec3(camera->orientation,(sulfur_vec3d){0,0,1},&facing) != SULFUR_STATUS_SUCCESS) ||
        sulfur_quatd_rotate_vec3(camera->orientation,(sulfur_vec3d){0,1,0},&up) != SULFUR_STATUS_SUCCESS) {
        return world;
    }
    return sulfur_transform_face_f64(world, (sulfur_vec3d){axis.x,axis.y,axis.z}, facing, up);
}

static sulfur_status update_spatial(sulfur_scene_instance *instance, uint32_t index, uint32_t parent, double time,
    sulfur_mat4d root)
{
    struct spatial_state *state = &instance->spatial[index];
    if (state->world_authority != NULL) {
        state->world = state->external_world;
        return SULFUR_STATUS_SUCCESS;
    }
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
    sulfur_mat4d base = parent == UINT32_MAX ? root : instance->spatial[parent].world;
    if (placement->frame != NULL) {
        sulfur_mat4d frame;
        const sulfur_status status = sulfur_reference_frame_resolve(placement->frame, time, &frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        base = sulfur_mat4d_multiply(root, frame);
    }
    const sulfur_mat4d world = sulfur_mat4d_multiply(base, local);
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
            if (frame == NULL || state->world_authority != NULL) {
                continue;
            }
            uint64_t revision;
            bool moving;
            const sulfur_status status = sulfur_reference_frame_information(frame, &revision, &moving);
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
    const sulfur_mat4d root = presented_root(instance);
    bool light_changed = false;
    for (uint32_t cursor = start; cursor < end; ++cursor) {
        const uint32_t i = instance->order == NULL ? cursor : instance->order[cursor];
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
            status = update_spatial(instance, i, parent, time, root);
        } else {
            const sulfur_mat4f base = parent == UINT32_MAX ? instance->root : instance->world[parent];
            const sulfur_mat4f world = sulfur_mat4f_multiply(base, *effective_local(instance, i));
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
        const sulfur_scene_node *source = &instance->asset->nodes[i];
        if (instance->has_evaluated_camera && (source->billboard || source->lod)) {
            sulfur_mat4d world = instance->spatial != NULL ? instance->spatial[i].world :
                sulfur_transform_widen_f32(instance->world[i]);
            if (source->billboard &&
                (instance->spatial == NULL || instance->spatial[i].world_authority == NULL)) {
                const struct definition_state *edit = definition_state(instance,i);
                const sulfur_vec3f axis = edit != NULL && edit->has_billboard_axis ? edit->billboard_axis : source->billboard_axis;
                world = billboard_world(world,axis,&instance->evaluated_camera);
                if (instance->spatial != NULL) instance->spatial[i].world = world;
                for (unsigned element = 0; element < 16; ++element) {
                    instance->world[i].m[element] = (float)world.m[element];
                }
            }
            if (source->lod) {
                sulfur_mat4d inverse;
                sulfur_vec3d local;
                if (sulfur_transform_inverse_f64(world,&inverse) == SULFUR_STATUS_SUCCESS &&
                    sulfur_transform_point_f64(inverse,instance->evaluated_camera.origin,&local) == SULFUR_STATUS_SUCCESS) {
                    const sulfur_vec3f center = source->lod_center;
                    const double distance = sulfur_vec3d_length(sulfur_vec3d_sub(local,(sulfur_vec3d){center.x,center.y,center.z}));
                    uint32_t level = 0, children = node->child_count;
                    while (level < source->lod_range_count && level + 1 < children && distance >= source->lod_ranges[level]) {
                        ++level;
                    }
                    if (source->force_lod_transitions && level > node->lod_level + 1) level = node->lod_level + 1;
                    if (source->force_lod_transitions && level + 1 < node->lod_level) level = node->lod_level - 1;
                    node->lod_level = level;
                }
            }
        }
        bool switch_visible = true;
        if (parent != UINT32_MAX && instance->asset->nodes[parent].switch_node) {
            const struct definition_state *choice = definition_state(instance,parent);
            const int32_t selected = choice != NULL && choice->has_switch ?
                choice->switch_choice : instance->asset->nodes[parent].switch_choice;
            switch_visible = selected >= 0 && (uint32_t)selected == node->lod_child;
        }
        node->resolved_visible = switch_visible && !node->hidden && effective_visibility(instance,i) && !source->collision_proxy &&
            (parent == UINT32_MAX || (instance->nodes[parent].resolved_visible &&
                (!instance->asset->nodes[parent].lod || node->lod_child == instance->nodes[parent].lod_level)));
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
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
        if (mesh != NULL && mesh->skin != NULL && mesh->skin->translation_only_mesh_frame) {
            *geometry_world = sulfur_transform_translation_f64((sulfur_vec3d){value.m[3], value.m[7], value.m[11]});
            if (instance->convert_convention) {
                *geometry_world = sulfur_mat4d_multiply(*geometry_world, instance->convention);
            }
        } else {
            *geometry_world = sulfur_mat4d_multiply(value,
                sulfur_transform_widen_f32(instance->asset->nodes[node].geometry_to_node));
        }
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

sulfur_scene_particle_emitter_description sulfur_scene_particle_emitter_default(void)
{
    return (sulfur_scene_particle_emitter_description){.max_particles = 128, .lifetime = 1, .size = 1,
        .direction = {0,1,0}, .spin_axis = {0,0,1}, .presentation = {.mesh = UINT32_MAX, .billboard_axis = {0,1,0}},
        .time_scale = 1, .step = 1. / 60};
}

enum particle_curve_kind { PARTICLE_CURVE_SCALE, PARTICLE_CURVE_COLOR, PARTICLE_CURVE_SIGNED };

static bool particle_curve_valid(sulfur_scene_particle_curve curve, enum particle_curve_kind kind)
{
    if (curve.count != 0 && curve.points == NULL) {
        return false;
    }
    float previous = -1;
    for (uint32_t i = 0; i < curve.count; ++i) {
        const sulfur_scene_particle_curve_point point = curve.points[i];
        const float values[] = {point.value.x, point.value.y, point.value.z, point.value.w,
            point.incoming.x, point.incoming.y, point.incoming.z, point.incoming.w,
            point.outgoing.x, point.outgoing.y, point.outgoing.z, point.outgoing.w};
        for (size_t j = 0; j < sizeof(values) / sizeof(*values); ++j) {
            if (!isfinite(values[j])) {
                return false;
            }
        }
        if (!isfinite(point.time) || point.time < 0 || point.time > 1 || point.time <= previous ||
            point.interpolation < SULFUR_SCENE_PARTICLE_CONSTANT || point.interpolation > SULFUR_SCENE_PARTICLE_CUBIC ||
            (kind == PARTICLE_CURVE_SCALE && point.value.x < 0) ||
            (kind == PARTICLE_CURVE_COLOR && (point.value.x < 0 || point.value.y < 0 || point.value.z < 0 ||
                point.value.w < 0 || point.value.w > 1))) {
            return false;
        }
        previous = point.time;
    }
    return true;
}

static bool particle_range_valid(double value, double variation)
{
    return isfinite(value) && isfinite(variation) && isfinite(value + variation) && variation >= 0 &&
        value >= variation;
}

static bool particle_vector_finite(sulfur_vec3d value)
{
    return isfinite(value.x) && isfinite(value.y) && isfinite(value.z);
}

static bool particle_vector_nonnegative(sulfur_vec3d value)
{
    return particle_vector_finite(value) && value.x >= 0 && value.y >= 0 && value.z >= 0;
}

sulfur_status sulfur_scene_particle_emitter_configure(sulfur_scene_particle_emitter *emitter,
    const sulfur_scene_particle_emitter_description *description)
{
    if (emitter == NULL || description == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_particle_emitter_description value = *description;
    const sulfur_scene_particle_presentation *view = &value.presentation;
    if (value.shape < SULFUR_SAMPLE_POINT || value.shape > SULFUR_SAMPLE_DISC ||
        value.space < SULFUR_SCENE_PARTICLE_LOCAL || value.space > SULFUR_SCENE_PARTICLE_WORLD ||
        value.max_particles < emitter->count ||
        !particle_vector_nonnegative(value.dimensions) || !isfinite(value.emission_rate) || value.emission_rate < 0 ||
        !isfinite(value.lifetime + value.lifetime_variation) || !isfinite(value.lifetime_variation) ||
        value.lifetime_variation < 0 || value.lifetime <= value.lifetime_variation ||
        !particle_vector_finite(value.velocity) || !particle_vector_nonnegative(value.velocity_variation) ||
        !particle_vector_finite(value.direction) ||
        !particle_vector_finite(sulfur_vec3d_add(value.gravity, value.acceleration)) ||
        !isfinite(value.speed + value.speed_variation) || !isfinite(value.speed_variation) ||
        value.speed_variation < 0 || value.speed < value.speed_variation ||
        !isfinite(value.angular_spread) || value.angular_spread < 0 || value.angular_spread > SULFUR_MATH_PI_F64 ||
        !isfinite(value.size + value.size_variation) || !isfinite(value.size_variation) ||
        value.size_variation < 0 || value.size < value.size_variation ||
        !isfinite(value.rotation) || !isfinite(value.angular_velocity) || !particle_vector_finite(value.spin_axis) ||
        !isfinite(value.rotation_variation) || value.rotation_variation < 0 ||
        !isfinite(value.angular_velocity_variation) || value.angular_velocity_variation < 0 ||
        !particle_range_valid(value.damping, value.damping_variation) ||
        !isfinite(value.velocity_acceleration) || !isfinite(value.velocity_acceleration_variation) ||
        value.velocity_acceleration_variation < 0 ||
        !particle_range_valid(value.angular_damping, value.angular_damping_variation) ||
        !isfinite(value.time_scale) || value.time_scale < 0 || !isfinite(value.step) || value.step < 0 ||
        !isfinite(value.warmup) || value.warmup < 0 ||
        !particle_curve_valid(value.size_curve, PARTICLE_CURVE_SCALE) ||
        !particle_curve_valid(value.color_curve, PARTICLE_CURVE_COLOR) ||
        !particle_curve_valid(value.velocity_curve, PARTICLE_CURVE_SIGNED) ||
        !particle_curve_valid(value.angular_velocity_curve, PARTICLE_CURVE_SIGNED) ||
        (value.key_count != 0 && value.keys == NULL) ||
        view->mode < SULFUR_SCENE_PARTICLE_BILLBOARD || view->mode > SULFUR_SCENE_PARTICLE_MESH ||
        !particle_vector_finite(view->billboard_axis) ||
        (view->mode == SULFUR_SCENE_PARTICLE_AXIS_BILLBOARD && sulfur_vec3d_length(view->billboard_axis) == 0) ||
        (view->mesh == UINT32_MAX && view->mode == SULFUR_SCENE_PARTICLE_MESH) ||
        ((view->atlas_columns == 0) != (view->atlas_rows == 0)) ||
        !isfinite(view->atlas_frames_per_second) || view->atlas_frames_per_second < 0 ||
        !isfinite(view->soft_min_distance) || !isfinite(view->soft_max_distance) || view->soft_min_distance < 0 ||
        (view->soft_max_distance != 0 || view->soft_min_distance != 0 ?
            view->soft_max_distance <= view->soft_min_distance : false)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (view->mesh != UINT32_MAX) {
        const sulfur_scene_mesh *mesh = sulfur_scene_instance_mesh_resource(emitter->instance, view->mesh, NULL);
        if (mesh == NULL || mesh->geometry.vertex_count == 0 || mesh->geometry.index_count == 0 ||
            mesh->geometry.section_count == 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (sulfur_vec3d_normalize(value.direction, &value.direction) != SULFUR_STATUS_SUCCESS) {
        if (value.speed != 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        value.direction = (sulfur_vec3d){0,1,0};
    }
    if (sulfur_vec3d_normalize(value.spin_axis, &value.spin_axis) != SULFUR_STATUS_SUCCESS) {
        value.spin_axis = (sulfur_vec3d){0,0,1};
    }
    if (value.time_scale == 0) {
        value.time_scale = 1;
    }
    if (value.step == 0) {
        value.step = 1. / 60;
    }
    float previous = -1;
    for (uint32_t i = 0; i < value.key_count; ++i) {
        const sulfur_scene_particle_key key = value.keys[i];
        if (!isfinite(key.time) || key.time < 0 || key.time > 1 || key.time <= previous ||
            !isfinite(key.size) || key.size < 0 || !isfinite(value.size * key.size) ||
            !particle_vector_nonnegative((sulfur_vec3d){key.color.x,key.color.y,key.color.z}) ||
            !isfinite(key.color.w) || key.color.w < 0 || key.color.w > 1) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        previous = key.time;
    }
    sulfur_scene_particle_curve *curves[] = {&value.size_curve, &value.color_curve, &value.velocity_curve,
        &value.angular_velocity_curve};
    const size_t key_count = value.key_count, capacity = value.max_particles;
    size_t point_count = 0;
    for (size_t i = 0; i < sizeof(curves) / sizeof(*curves); ++i) {
        point_count += curves[i]->count;
    }
    if (key_count > SIZE_MAX / sizeof(*emitter->keys) || capacity > SIZE_MAX / sizeof(*emitter->particles) ||
        point_count > SIZE_MAX / sizeof(*emitter->curve_points)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_particle_key *keys = NULL;
    if (key_count != 0) {
        keys = malloc(key_count * sizeof(*keys));
        if (keys == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(keys, value.keys, key_count * sizeof(*keys));
    }
    sulfur_scene_particle_curve_point *points = NULL;
    if (point_count != 0) {
        points = malloc(point_count * sizeof(*points));
        if (points == NULL) {
            free(keys);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size_t offset = 0;
        for (size_t i = 0; i < sizeof(curves) / sizeof(*curves); ++i) {
            if (curves[i]->count != 0) {
                memcpy(points + offset, curves[i]->points, curves[i]->count * sizeof(*points));
                curves[i]->points = points + offset;
                offset += curves[i]->count;
            } else {
                curves[i]->points = NULL;
            }
        }
    }
    if (capacity != emitter->description.max_particles) {
        if (capacity == 0) {
            free(emitter->particles);
            emitter->particles = NULL;
        } else {
            struct scene_particle *particles = realloc(emitter->particles, capacity * sizeof(*particles));
            if (particles == NULL) {
                free(keys);
                free(points);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            emitter->particles = particles;
        }
    }
    if (value.emission_rate != emitter->description.emission_rate || capacity == 0) {
        emitter->phase = 0;
    }
    if (emitter->description.lifetime == 0 || value.seeded != emitter->description.seeded ||
        (value.seeded && value.seed != emitter->description.seed)) {
        if (value.seeded) {
            emitter->seed = value.seed;
        } else {
            struct timespec time = {0};
            (void)timespec_get(&time, TIME_UTC);
            emitter->seed = (uint64_t)time.tv_sec ^ ((uint64_t)time.tv_nsec << 32U) ^ (uintptr_t)emitter;
        }
        emitter->random = emitter->seed;
    }
    if (view->mesh != emitter->description.presentation.mesh) {
        ++emitter->instance->particle_resource_revision;
    }
    free(emitter->keys);
    free(emitter->curve_points);
    emitter->keys = keys;
    emitter->curve_points = points;
    value.keys = keys;
    emitter->description = value;
    emitter->cosine_spread = cos(value.angular_spread);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_particle_emitter_create(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_particle_emitter_description *description, sulfur_scene_particle_emitter **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (instance == NULL || (occurrence != UINT32_MAX && !valid_node(instance, occurrence))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_particle_emitter *emitter = calloc(1, sizeof(*emitter));
    if (emitter == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    emitter->instance = instance;
    emitter->occurrence = occurrence;
    emitter->detached_frame = sulfur_mat4d_identity();
    emitter->description.presentation.mesh = UINT32_MAX;
    const sulfur_status status = sulfur_scene_particle_emitter_configure(emitter, description);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(emitter);
        return status;
    }
    emitter->next = instance->particle_emitters;
    instance->particle_emitters = emitter;
    ++instance->particle_resource_revision;
    *out = emitter;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_particle_emitter_start(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL && !emitter->retired && !emitter->running) {
        emitter->running = true;
        emitter->starting = true;
    }
}

void sulfur_scene_particle_emitter_stop(sulfur_scene_particle_emitter *emitter, bool clear)
{
    if (emitter != NULL) {
        emitter->running = false;
        emitter->paused = false;
        emitter->starting = false;
        emitter->phase = 0;
        if (clear) {
            sulfur_scene_particle_emitter_clear(emitter);
        }
    }
}

void sulfur_scene_particle_emitter_clear(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        emitter->count = 0;
        emitter->time = 0;
    }
}

void sulfur_scene_particle_emitter_pause(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        emitter->paused = true;
    }
}

void sulfur_scene_particle_emitter_resume(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        emitter->paused = false;
    }
}

void sulfur_scene_particle_emitter_restart(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        sulfur_scene_particle_emitter_stop(emitter, true);
        emitter->random = emitter->seed;
        if (!emitter->retired) {
            emitter->running = true;
            emitter->starting = true;
        }
    }
}

void sulfur_scene_particle_emitter_retire(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        emitter->running = false;
        emitter->paused = false;
        emitter->phase = 0;
        emitter->retired = true;
        if (emitter->occurrence != UINT32_MAX &&
            sulfur_scene_instance_get_world_f64(emitter->instance, emitter->occurrence, &emitter->detached_frame, NULL) ==
                SULFUR_STATUS_SUCCESS) {
            emitter->occurrence = UINT32_MAX;
        }
        if (emitter->count == 0 && !emitter->starting) {
            sulfur_scene_particle_emitter_destroy(emitter);
        }
    }
}

void sulfur_scene_particle_emitter_destroy(sulfur_scene_particle_emitter *emitter)
{
    if (emitter != NULL) {
        sulfur_scene_particle_emitter **link = &emitter->instance->particle_emitters;
        while (*link != emitter) {
            link = &(*link)->next;
        }
        *link = emitter->next;
        ++emitter->instance->particle_resource_revision;
        free(emitter->particles);
        free(emitter->keys);
        free(emitter->curve_points);
        free(emitter);
    }
}

static sulfur_status particle_emitter_frame(const sulfur_scene_particle_emitter *emitter, sulfur_mat4d *frame)
{
    if (emitter->occurrence == UINT32_MAX) {
        *frame = emitter->detached_frame;
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_scene_instance_get_world_f64(emitter->instance, emitter->occurrence, frame, NULL);
}

static double particle_variation(sulfur_scene_particle_emitter *emitter, double value, double variation)
{
    return variation == 0 ? value : value + variation * (2 * sulfur_random_uniform_f64(&emitter->random) - 1);
}

static void particle_birth(sulfur_scene_particle_emitter *emitter, long double time, sulfur_mat4d frame)
{
    const sulfur_scene_particle_emitter_description *description = &emitter->description;
    double random[11];
    for (size_t i = 0; i < sizeof(random) / sizeof(*random); ++i) {
        random[i] = sulfur_random_uniform_f64(&emitter->random);
    }
    const sulfur_vec3d direction = description->planar ?
        sulfur_sample_planar_angle_f64(description->direction, description->angular_spread, random[3]) :
        sulfur_sample_solid_angle_f64(description->direction, emitter->cosine_spread, (sulfur_vec2d){random[3],random[4]});
    const sulfur_vec3d jitter = sulfur_vec3d_multiply(description->velocity_variation,
        (sulfur_vec3d){2 * random[5] - 1, 2 * random[6] - 1, 2 * random[7] - 1});
    const double speed = description->speed + description->speed_variation * (2 * random[8] - 1);
    const double lifetime = description->lifetime + description->lifetime_variation * (2 * random[9] - 1);
    struct scene_particle particle = {
        .birth_frame = frame, .birth = time, .death = time + lifetime, .lifetime = lifetime,
        .position = sulfur_sample_shape_f64(description->shape, description->dimensions,
            (sulfur_vec3d){random[0],random[1],random[2]}),
        .velocity = sulfur_vec3d_add(sulfur_vec3d_add(description->velocity, jitter), sulfur_vec3d_scale(direction, speed)),
        .acceleration = sulfur_vec3d_add(description->gravity, description->acceleration),
        .size = description->size + description->size_variation * (2 * random[10] - 1),
        .rotation = particle_variation(emitter, description->rotation, description->rotation_variation),
        .angular_velocity = particle_variation(emitter, description->angular_velocity,
            description->angular_velocity_variation),
        .damping = particle_variation(emitter, description->damping, description->damping_variation),
        .angular_damping = particle_variation(emitter, description->angular_damping,
            description->angular_damping_variation),
        .velocity_acceleration = particle_variation(emitter, description->velocity_acceleration,
            description->velocity_acceleration_variation),
        .step = description->step,
        .spin_axis = description->spin_axis, .local = description->space == SULFUR_SCENE_PARTICLE_LOCAL,
    };
    if (description->planar) {
        particle.position.z = 0;
        particle.velocity.z = 0;
        particle.acceleration.z = 0;
    }
    particle.integrated = particle.damping > 0 || particle.angular_damping > 0 || particle.velocity_acceleration != 0 ||
        description->velocity_curve.count != 0 || description->angular_velocity_curve.count != 0;
    particle.step_position = particle.position;
    particle.step_velocity = particle.velocity;
    particle.step_rotation = particle.rotation;
    particle.step_angular_velocity = particle.angular_velocity;
    uint32_t slot = emitter->count++;
    while (slot != 0) {
        const uint32_t parent = (slot - 1) / 2;
        if (emitter->particles[parent].death <= particle.death) {
            break;
        }
        emitter->particles[slot] = emitter->particles[parent];
        slot = parent;
    }
    emitter->particles[slot] = particle;
}

static float particle_curve_component(float a, float b, float outgoing, float incoming, double t, double span,
    sulfur_scene_particle_interpolation interpolation)
{
    if (interpolation == SULFUR_SCENE_PARTICLE_LINEAR) {
        return (float)sulfur_math_lerp_f64(a, b, t);
    }
    double weights[4];
    sulfur_math_hermite_weights_f64(t, weights);
    const double tangents = interpolation == SULFUR_SCENE_PARTICLE_CUBIC ?
        (weights[2] * outgoing + weights[3] * incoming) * span : 0;
    return (float)(weights[0] * a + weights[1] * b + tangents);
}

static sulfur_vec4f particle_curve_sample(sulfur_scene_particle_curve curve, double fraction)
{
    if (curve.count == 0) {
        return (sulfur_vec4f){1,1,1,1};
    }
    const sulfur_scene_particle_curve_point *points = curve.points;
    if (!(fraction > points[0].time)) {
        return points[0].value;
    }
    if (fraction >= points[curve.count - 1].time) {
        return points[curve.count - 1].value;
    }
    uint32_t low = 0, high = curve.count - 1;
    while (high - low > 1) {
        const uint32_t middle = low + (high - low) / 2;
        if (points[middle].time <= fraction) {
            low = middle;
        } else {
            high = middle;
        }
    }
    const sulfur_scene_particle_curve_point *a = &points[low], *b = &points[high];
    if (a->interpolation == SULFUR_SCENE_PARTICLE_CONSTANT) {
        return a->value;
    }
    const double span = (double)b->time - a->time, t = (fraction - a->time) / span;
    return (sulfur_vec4f){
        particle_curve_component(a->value.x, b->value.x, a->outgoing.x, b->incoming.x, t, span, a->interpolation),
        particle_curve_component(a->value.y, b->value.y, a->outgoing.y, b->incoming.y, t, span, a->interpolation),
        particle_curve_component(a->value.z, b->value.z, a->outgoing.z, b->incoming.z, t, span, a->interpolation),
        particle_curve_component(a->value.w, b->value.w, a->outgoing.w, b->incoming.w, t, span, a->interpolation),
    };
}

struct particle_motion {
    sulfur_vec3d position, velocity;
    double rotation, angular_velocity;
};

static void particle_step(const sulfur_scene_particle_emitter *emitter, const struct scene_particle *particle,
    double seconds, double age, struct particle_motion *motion)
{
    sulfur_vec3d velocity = sulfur_vec3d_add(motion->velocity, sulfur_vec3d_scale(particle->acceleration, seconds));
    if (particle->velocity_acceleration != 0) {
        const double speed = sulfur_vec3d_length(velocity);
        if (speed > 0) {
            const double changed = speed + particle->velocity_acceleration * seconds;
            velocity = changed > 0 ? sulfur_vec3d_scale(velocity, changed / speed) : (sulfur_vec3d){0};
        }
    }
    if (particle->damping > 0) {
        const double speed = sulfur_vec3d_length(velocity), reduced = speed - particle->damping * seconds;
        velocity = reduced > 0 ? sulfur_vec3d_scale(velocity, reduced / speed) : (sulfur_vec3d){0};
    }
    const double fraction = age / particle->lifetime;
    motion->position = sulfur_vec3d_add(motion->position, sulfur_vec3d_scale(velocity,
        seconds * particle_curve_sample(emitter->description.velocity_curve, fraction).x));
    motion->velocity = velocity;
    double spin = motion->angular_velocity;
    if (particle->angular_damping > 0) {
        const double reduced = fabs(spin) - particle->angular_damping * seconds;
        spin = reduced > 0 ? copysign(reduced, spin) : 0;
    }
    motion->rotation += spin * seconds * particle_curve_sample(emitter->description.angular_velocity_curve, fraction).x;
    motion->angular_velocity = spin;
}

static struct particle_motion particle_step_motion(const struct scene_particle *particle)
{
    return (struct particle_motion){particle->step_position, particle->step_velocity, particle->step_rotation,
        particle->step_angular_velocity};
}

static void particle_integrate(const sulfur_scene_particle_emitter *emitter, struct scene_particle *particle,
    long double time)
{
    const long double age = time - particle->birth;
    if (!particle->integrated || (long double)(particle->steps + 1) * particle->step > age) {
        return;
    }
    struct particle_motion motion = particle_step_motion(particle);
    while ((long double)(particle->steps + 1) * particle->step <= age) {
        ++particle->steps;
        particle_step(emitter, particle, particle->step, (double)((long double)particle->steps * particle->step), &motion);
    }
    particle->step_position = motion.position;
    particle->step_velocity = motion.velocity;
    particle->step_rotation = fmod(motion.rotation, 2 * SULFUR_MATH_PI_F64);
    particle->step_angular_velocity = motion.angular_velocity;
}

static void particle_expire(sulfur_scene_particle_emitter *emitter, long double time)
{
    struct scene_particle *particles = emitter->particles;
    while (emitter->count != 0 && particles[0].death <= time) {
        const struct scene_particle last = particles[--emitter->count];
        uint32_t slot = 0;
        while (slot < emitter->count / 2) {
            uint32_t child = 2 * slot + 1;
            if (child + 1 < emitter->count && particles[child + 1].death < particles[child].death) {
                ++child;
            }
            if (last.death <= particles[child].death) {
                break;
            }
            particles[slot] = particles[child];
            slot = child;
        }
        particles[slot] = last;
    }
}

sulfur_status sulfur_scene_particle_emitter_emit(sulfur_scene_particle_emitter *emitter, uint32_t count,
    uint32_t *emitted)
{
    if (emitted != NULL) {
        *emitted = 0;
    }
    if (emitter == NULL || !sulfur_scene_instance_is_evaluated(emitter->instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d frame;
    const sulfur_status status = particle_emitter_frame(emitter, &frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t available = emitter->description.max_particles - emitter->count;
    const uint32_t births = count < available ? count : available;
    for (uint32_t i = 0; i < births; ++i) {
        particle_birth(emitter, emitter->time, frame);
    }
    if (emitted != NULL) {
        *emitted = births;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status particle_emitter_advance(sulfur_scene_particle_emitter *emitter, long double seconds)
{
    if (emitter->starting) {
        emitter->starting = false;
        const uint32_t available = emitter->description.max_particles - emitter->count;
        const uint32_t births = emitter->description.burst < available ? emitter->description.burst : available;
        if (births != 0) {
            sulfur_mat4d frame;
            const sulfur_status status = particle_emitter_frame(emitter, &frame);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            for (uint32_t i = 0; i < births; ++i) {
                particle_birth(emitter, emitter->time, frame);
            }
        }
        if (emitter->description.warmup > 0) {
            const sulfur_status status = particle_emitter_advance(emitter,
                (long double)emitter->description.warmup * emitter->description.time_scale);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    if (seconds == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const long double end = emitter->time + seconds;
    const long double rate = emitter->running && emitter->description.max_particles != 0 ?
        emitter->description.emission_rate : 0;
    const long double scheduled = emitter->phase + rate * seconds;
    const long double births = floorl(scheduled);
    if (births >= 1) {
        sulfur_mat4d frame;
        const sulfur_status status = particle_emitter_frame(emitter, &frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (long double event = 1; event <= births;) {
            const long double time = emitter->time + (event - emitter->phase) / rate;
            particle_expire(emitter, time);
            if (emitter->count < emitter->description.max_particles) {
                particle_birth(emitter, time, frame);
                ++event;
            } else {
                const long double expired = (emitter->particles[0].death - emitter->time) * rate + emitter->phase;
                event = fmaxl(event + 1, ceill(expired));
            }
        }
    }
    emitter->phase = scheduled - births;
    emitter->time = end;
    particle_expire(emitter, end);
    for (uint32_t i = 0; i < emitter->count; ++i) {
        particle_integrate(emitter, &emitter->particles[i], end);
    }
    if (emitter->count == 0) {
        emitter->time = 0;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_advance_particles(sulfur_scene_instance *instance, double seconds)
{
    if (!sulfur_scene_instance_is_evaluated(instance) || !isfinite(seconds) || seconds < 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (const sulfur_scene_particle_emitter *emitter = instance->particle_emitters; emitter != NULL; emitter = emitter->next) {
        const long double scaled = ((long double)seconds +
            (emitter->starting ? emitter->description.warmup : 0)) * emitter->description.time_scale;
        if (!emitter->paused && (!isfinite(emitter->time + scaled) ||
            (emitter->running && emitter->description.max_particles != 0 &&
                emitter->phase + scaled * emitter->description.emission_rate >= 1 / LDBL_EPSILON))) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_scene_particle_emitter *next;
    for (sulfur_scene_particle_emitter *emitter = instance->particle_emitters; emitter != NULL; emitter = next) {
        next = emitter->next;
        if (emitter->paused) {
            continue;
        }
        const sulfur_status status = particle_emitter_advance(emitter,
            (long double)seconds * emitter->description.time_scale);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (emitter->retired && emitter->count == 0 && !emitter->starting) {
            sulfur_scene_particle_emitter_destroy(emitter);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_scene_instance_particles_pending(const sulfur_scene_instance *instance)
{
    for (const sulfur_scene_particle_emitter *emitter = instance == NULL ? NULL : instance->particle_emitters;
        emitter != NULL; emitter = emitter->next) {
        if (!emitter->paused && (emitter->count != 0 || emitter->starting ||
            (emitter->running && emitter->description.max_particles != 0 && emitter->description.emission_rate > 0))) {
            return true;
        }
    }
    return false;
}

const sulfur_scene_particle_emitter *sulfur_scene_instance_next_particle_emitter(const sulfur_scene_instance *instance,
    const sulfur_scene_particle_emitter *previous)
{
    if (instance == NULL || (previous != NULL && previous->instance != instance)) {
        return NULL;
    }
    return previous == NULL ? instance->particle_emitters : previous->next;
}

uint64_t sulfur_scene_instance_particle_resource_revision(const sulfur_scene_instance *instance)
{
    return instance == NULL ? 0 : instance->particle_resource_revision;
}

uint32_t sulfur_scene_particle_emitter_occurrence(const sulfur_scene_particle_emitter *emitter)
{
    return emitter == NULL ? UINT32_MAX : emitter->occurrence;
}

sulfur_scene_particle_presentation sulfur_scene_particle_emitter_presentation(const sulfur_scene_particle_emitter *emitter)
{
    return emitter == NULL ? (sulfur_scene_particle_presentation){.mesh = UINT32_MAX} : emitter->description.presentation;
}

uint32_t sulfur_scene_particle_emitter_count(const sulfur_scene_particle_emitter *emitter)
{
    return emitter == NULL ? 0 : emitter->count;
}

bool sulfur_scene_particle_emitter_visible(const sulfur_scene_particle_emitter *emitter)
{
    if (emitter == NULL) {
        return false;
    }
    if (emitter->occurrence == UINT32_MAX || emitter->description.space == SULFUR_SCENE_PARTICLE_WORLD) {
        return true;
    }
    bool visible;
    return sulfur_scene_instance_get_visible(emitter->instance, emitter->occurrence, &visible) == SULFUR_STATUS_SUCCESS &&
        visible;
}

sulfur_status sulfur_scene_particle_emitter_sample(const sulfur_scene_particle_emitter *emitter, uint32_t index,
    sulfur_scene_particle_sample *sample)
{
    if (emitter == NULL || sample == NULL || index >= emitter->count ||
        !sulfur_scene_instance_is_evaluated(emitter->instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct scene_particle *particle = &emitter->particles[index];
    sulfur_mat4d frame = particle->birth_frame;
    if (particle->local) {
        const sulfur_status status = particle_emitter_frame(emitter, &frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const long double elapsed = emitter->time - particle->birth;
    const double age = (double)elapsed;
    const double fraction = age / particle->lifetime;
    sulfur_vec3d position, local_velocity;
    long double rotation;
    if (particle->integrated) {
        struct particle_motion motion = particle_step_motion(particle);
        uint64_t steps = particle->steps;
        while ((long double)(steps + 1) * particle->step <= elapsed) {
            ++steps;
            particle_step(emitter, particle, particle->step, (double)((long double)steps * particle->step), &motion);
        }
        const double offset = (double)(elapsed - (long double)steps * particle->step);
        if (offset > 0) {
            particle_step(emitter, particle, offset, age, &motion);
        }
        position = motion.position;
        local_velocity = sulfur_vec3d_scale(motion.velocity,
            particle_curve_sample(emitter->description.velocity_curve, fraction).x);
        rotation = motion.rotation;
    } else {
        position = sulfur_kinematic_position_f64(particle->position, particle->velocity, particle->acceleration, age);
        local_velocity = sulfur_vec3d_add(particle->velocity, sulfur_vec3d_scale(particle->acceleration, age));
        rotation = particle->rotation + elapsed * particle->angular_velocity;
    }
    sulfur_vec3d world;
    const sulfur_status status = sulfur_transform_point_f64(frame, position, &world);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_vec4f color = {1,1,1,1};
    double size = particle->size;
    if (emitter->description.key_count != 0) {
        const float key_fraction = (float)fraction;
        const sulfur_scene_particle_key *keys = emitter->keys;
        uint32_t low = 0, high = emitter->description.key_count - 1;
        while (high - low > 1) {
            const uint32_t middle = low + (high - low) / 2;
            if (keys[middle].time <= key_fraction) {
                low = middle;
            } else {
                high = middle;
            }
        }
        const float weight = low == high ? 0 : sulfur_math_clamp_f32(
            (key_fraction - keys[low].time) / (keys[high].time - keys[low].time), 0, 1);
        color = sulfur_vec4f_lerp(keys[low].color, keys[high].color, weight);
        size *= sulfur_math_lerp_f64(keys[low].size, keys[high].size, weight);
    }
    const sulfur_vec4f tint = particle_curve_sample(emitter->description.color_curve, fraction);
    color = (sulfur_vec4f){color.x * tint.x, color.y * tint.y, color.z * tint.z, color.w * tint.w};
    size *= particle_curve_sample(emitter->description.size_curve, fraction).x;
    const sulfur_vec3d velocity = sulfur_transform_direction_f64(frame, local_velocity);
    frame.m[3] = world.x;
    frame.m[7] = world.y;
    frame.m[11] = world.z;
    const long double turn = 2 * (long double)SULFUR_MATH_PI_F64;
    *sample = (sulfur_scene_particle_sample){.placement = frame, .velocity = velocity, .spin_axis = particle->spin_axis,
        .age = age, .lifetime = particle->lifetime, .size = size, .color = color,
        .rotation = (double)fmodl(rotation, turn)};
    return SULFUR_STATUS_SUCCESS;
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
            const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
            const sulfur_mat4f value = instance->world[node];
            *geometry_world = mesh != NULL && mesh->skin != NULL && mesh->skin->translation_only_mesh_frame ?
                sulfur_transform_translation_f32((sulfur_vec3f){value.m[3], value.m[7], value.m[11]}) :
                sulfur_mat4f_multiply(value, instance->asset->nodes[node].geometry_to_node);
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
    for (const sulfur_scene_particle_emitter *emitter = instance->particle_emitters; emitter != NULL; emitter = emitter->next) {
        value.owned_instance_bytes += sizeof(*emitter) +
            (size_t)emitter->description.max_particles * sizeof(*emitter->particles) +
            (size_t)emitter->description.key_count * sizeof(*emitter->keys);
    }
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
    if (instance->cameras != NULL) {
        value.owned_instance_bytes += (size_t)asset->camera_count * sizeof(*instance->cameras);
        for (uint32_t i = 0U; i < asset->camera_count; ++i) {
            if (instance->cameras[i] != NULL) value.owned_instance_bytes += sizeof(*instance->cameras[i]);
        }
    }
    if (instance->occurrence_cameras != NULL) {
        value.owned_instance_bytes += (size_t)asset->node_count * sizeof(*instance->occurrence_cameras);
        for (uint32_t i = 0U; i < asset->node_count; ++i) {
            if (instance->occurrence_cameras[i] != NULL) value.owned_instance_bytes += sizeof(*instance->occurrence_cameras[i]);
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
            (size_t)scene->material_capacity * sizeof(*asset->materials) + scene->variant_storage_bytes;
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
    bool new_override = false;
    if (instance->asset->native_scene != NULL || instance->asset->material_variant_count != 0) {
        if (instance->resources.material_overridden == NULL) {
            const size_t count = instance->resources.material_offsets[instance->asset->node_count];
            instance->resources.material_overridden = calloc(count, sizeof(*instance->resources.material_overridden));
            if (instance->resources.material_overridden == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        new_override = !instance->resources.material_overridden[index];
        instance->resources.material_overridden[index] = true;
    }
    instance->resources.materials[index] = material;
    if (current != material || (new_override && instance->material_variant != UINT32_MAX)) {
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

sulfur_status sulfur_scene_instance_set_material_variant(sulfur_scene_instance *instance, uint32_t variant)
{
    if (instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (variant != UINT32_MAX && variant >= instance->asset->material_variant_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (instance->material_variant != variant) {
        instance->material_variant = variant;
        ++instance->material_revision;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_scene_instance_get_material_variant(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->material_variant : UINT32_MAX;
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

static sulfur_status validate_occurrence_surface(const sulfur_scene_mesh *mesh,
    uint32_t section, bool back, const sulfur_mesh_material *value)
{
    if (mesh == NULL || section >= mesh->geometry.section_count ||
        (back && mesh->geometry.sections[section].topology != SULFUR_MESH_TRIANGLES)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value != NULL) {
        const sulfur_status status = sulfur_mesh_material_validate(value, mesh->geometry.image_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return sulfur_mesh_material_validate_texcoords(value, &mesh->geometry,
            &mesh->geometry.sections[section]);
    }
    return SULFUR_STATUS_SUCCESS;
}

static struct section_material_edit **section_material_slot(struct section_material_edit **entry,
    uint32_t section, bool back)
{
    while (*entry != NULL && ((*entry)->section != section || (*entry)->back != back)) {
        entry = &(*entry)->next;
    }
    return entry;
}

static sulfur_status set_occurrence_surface(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, bool back, const sulfur_mesh_material *value)
{
    const sulfur_status status = validate_occurrence_surface(sulfur_scene_node_mesh(instance, occurrence),
        section, back, value);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (instance->section_materials == NULL) {
        if (value == NULL) return SULFUR_STATUS_SUCCESS;
        instance->section_materials = calloc(instance->asset->node_count, sizeof(*instance->section_materials));
        if (instance->section_materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    struct section_material_edit **entry = section_material_slot(&instance->section_materials[occurrence], section, back);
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

sulfur_status sulfur_scene_instance_set_definitions_material(sulfur_scene_instance *instance,
    const uint32_t *definitions, uint32_t count, const sulfur_mesh_material *value)
{
    if (instance == NULL || (count != 0 && definitions == NULL) || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = instance->asset;
    struct section_material_edit **pending = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool changed = false;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (definitions[i] >= sulfur_scene_definition_slots(asset)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (uint32_t node = sulfur_scene_next_occurrence(asset, definitions[i], UINT32_MAX);
            node != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
            node = sulfur_scene_next_occurrence(asset, definitions[i], node)) {
            const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
            for (uint32_t section = 0; mesh != NULL && section < mesh->geometry.section_count; ++section) {
                status = validate_occurrence_surface(mesh, section, false, value);
                if (status != SULFUR_STATUS_SUCCESS) break;
                changed = true;
                if (instance->section_materials != NULL &&
                    *section_material_slot(&instance->section_materials[node], section, false) != NULL) continue;
                if (pending == NULL) {
                    pending = calloc(asset->node_count, sizeof(*pending));
                    if (pending == NULL) {
                        status = SULFUR_STATUS_ALLOCATION_FAILED;
                        break;
                    }
                }
                struct section_material_edit **slot = section_material_slot(&pending[node], section, false);
                if (*slot == NULL) {
                    *slot = calloc(1, sizeof(**slot));
                    if (*slot == NULL) {
                        status = SULFUR_STATUS_ALLOCATION_FAILED;
                        break;
                    }
                    (*slot)->section = section;
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        if (instance->section_materials == NULL) {
            instance->section_materials = pending;
            pending = NULL;
        } else if (pending != NULL) {
            for (uint32_t node = 0; node < asset->node_count; ++node) {
                struct section_material_edit **tail = &pending[node];
                while (*tail != NULL) tail = &(*tail)->next;
                *tail = instance->section_materials[node];
                instance->section_materials[node] = pending[node];
            }
            free(pending);
            pending = NULL;
        }
        const struct material_edit edit = {*value, ++instance->material_revision};
        ++instance->revision;
        for (uint32_t i = 0; i < count; ++i) {
            for (uint32_t node = sulfur_scene_next_occurrence(asset, definitions[i], UINT32_MAX); node != UINT32_MAX;
                node = sulfur_scene_next_occurrence(asset, definitions[i], node)) {
                const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
                for (uint32_t section = 0; mesh != NULL && section < mesh->geometry.section_count; ++section) {
                    (*section_material_slot(&instance->section_materials[node], section, false))->material = edit;
                }
            }
        }
    }
    if (pending != NULL) {
        for (uint32_t node = 0; node < asset->node_count; ++node) clear_section_materials(pending[node]);
        free(pending);
    }
    return status;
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
    if (!back && instance->material_variant != UINT32_MAX) {
        const size_t index = instance->resources.material_offsets[occurrence] + section;
        const struct definition_state *definition = definition_state(instance, occurrence);
        const bool overridden = (instance->resources.material_overridden != NULL &&
            instance->resources.material_overridden[index]) ||
            (definition != NULL && definition->materials != NULL && definition->materials[section] != 0);
        if (!overridden) {
            const sulfur_scene_material_variant *variant = &instance->asset->material_variants[instance->material_variant];
            if (variant->binding_count != 0) {
                const sulfur_scene_material_variant_binding key = {.mesh = effective_mesh(instance, occurrence), .section = section};
                const sulfur_scene_material_variant_binding *selected = bsearch(&key, variant->bindings,
                    variant->binding_count, sizeof(*variant->bindings), compare_variant_bindings);
                if (selected != NULL) {
                    binding = selected->material;
                }
            }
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
    uint32_t edited_mesh, const sulfur_scene_mesh *replacement, struct resource_state *resources)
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
            const sulfur_scene_mesh *mesh = (edited_mesh != UINT32_MAX ? effective_mesh(instance, i) == edited_mesh :
                occurrence_definition(instance->asset, i)->index == definition) ?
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
        if ((edited_mesh != UINT32_MAX ? effective_mesh(instance, i) == edited_mesh :
                occurrence_definition(instance->asset, i)->index == definition)) {
            if (replacement != NULL) {
                if (edited_mesh != UINT32_MAX) {
                    for (uint32_t j = 0; j < replacement->geometry.section_count; ++j)
                        resources->materials[material + j] = authored_material(&instance->asset->nodes[i], replacement, j);
                }
                for (uint32_t j = 0U; j < replacement->morph_count; ++j) {
                    resources->morphs[morph + j] = replacement->morphs[j].default_weight;
                }
            }
            continue;
        }
        const struct resource_state *old = &instance->resources;
        const size_t sections = resources->material_offsets[i + 1U] - material;
        const size_t weights = resources->morph_offsets[i + 1U] - morph;
        if (sections != 0U && (resources->material_overridden != NULL || instance->asset->native_scene == NULL)) {
            const size_t from = old->material_offsets[i];
            memcpy(resources->materials + material, old->materials + from, sections * sizeof(*resources->materials));
            if (resources->material_overridden != NULL)
                memcpy(resources->material_overridden + material, old->material_overridden + from,
                    sections * sizeof(*resources->material_overridden));
        }
        if (weights != 0U && old->morphs != NULL) {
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
    status = prepare_resources(instance, definition, UINT32_MAX, replacement, &resources);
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
    clear_morph_positions(instance,state);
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

static const struct morph_position_edit *find_morph_positions(const struct definition_state *state,uint32_t channel,uint32_t shape)
{
    for (const struct morph_position_edit *edit = state != NULL ? state->morph_positions : NULL; edit != NULL; edit = edit->next) {
        if (edit->channel == channel && edit->shape == shape) return edit;
    }
    return NULL;
}

const sulfur_vec3f *sulfur_scene_instance_morph_positions(const sulfur_scene_instance *instance,uint32_t node,
    uint32_t channel,uint32_t shape)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || mesh->morphs == NULL || channel >= mesh->morph_count ||
        mesh->morphs[channel].shapes == NULL || shape >= mesh->morphs[channel].shape_count) return NULL;
    const struct morph_position_edit *edit = find_morph_positions(definition_state(instance,node),channel,shape);
    return edit != NULL ? edit->values : mesh->morphs[channel].shapes[shape].positions;
}

uint64_t sulfur_scene_instance_morph_position_revision(const sulfur_scene_instance *instance,uint32_t node)
{
    if (!valid_node(instance,node)) return 0;
    const struct definition_state *state = definition_state(instance,node);
    return state != NULL ? state->morph_position_revision : 0;
}

sulfur_status sulfur_scene_instance_set_morph_positions(sulfur_scene_instance *instance,
    const sulfur_scene_morph_position_update *updates,uint32_t count)
{
    enum { limit = 64U*1024*1024 };
    if (instance == NULL || (count != 0 && updates == NULL) || count > 65536) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    struct morph_position_stage {
        struct definition_state *state;
        struct morph_position_edit *value;
        size_t bytes;
        bool new_value;
    } *staged = calloc(count,sizeof(*staged));
    if (staged == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    size_t growth = 0, scratch = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_morph_position_update *update = &updates[i];
        const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance,update->definition);
        if (mesh == NULL || mesh->morphs == NULL || update->channel >= mesh->morph_count ||
            mesh->morphs[update->channel].shapes == NULL || update->shape >= mesh->morphs[update->channel].shape_count ||
            update->count != mesh->geometry.vertex_count || update->count == 0 || update->positions == NULL ||
            update->count > (limit-sizeof(struct morph_position_edit))/sizeof(*update->positions)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (updates[j].definition == update->definition && updates[j].channel == update->channel && updates[j].shape == update->shape) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        struct definition_state *state;
        status = get_mutable_definition(instance,update->definition,&state);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const struct morph_position_edit *prior = find_morph_positions(state,update->channel,update->shape);
        const sulfur_vec3f *original = prior != NULL ? prior->values : mesh->morphs[update->channel].shapes[update->shape].positions;
        const size_t bytes = (size_t)update->count*sizeof(*update->positions);
        if (original != NULL && memcmp(original,update->positions,bytes) == 0) continue;
        for (uint32_t v = 0; v < update->count; ++v) {
            const sulfur_vec3f delta = update->positions[v];
            if (!isfinite(delta.x) || !isfinite(delta.y) || !isfinite(delta.z)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        const size_t allocation = sizeof(struct morph_position_edit)+bytes;
        if (allocation > limit-scratch || (prior == NULL && allocation > limit-instance->morph_position_bytes-growth)) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        struct morph_position_edit *value = malloc(allocation);
        if (value == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        value->channel = update->channel;
        value->shape = update->shape;
        memcpy(value->values,update->positions,bytes);
        staged[i] = (struct morph_position_stage){state,value,allocation,prior == NULL};
        scratch += allocation;
        if (prior == NULL) growth += allocation;
    }
    if (status == SULFUR_STATUS_SUCCESS && scratch != 0) {
        ++instance->revision;
        instance->morph_position_bytes += growth;
        for (uint32_t i = 0; i < count; ++i) {
            struct morph_position_stage *stage = &staged[i];
            if (stage->value == NULL) continue;
            struct morph_position_edit **slot = &stage->state->morph_positions;
            while (*slot != NULL && ((*slot)->channel != stage->value->channel || (*slot)->shape != stage->value->shape)) {
                slot = &(*slot)->next;
            }
            stage->value->next = *slot != NULL ? (*slot)->next : NULL;
            free(*slot);
            *slot = stage->value;
            stage->state->morph_position_revision = instance->revision;
            if (stage->new_value) stage->state->morph_position_bytes += stage->bytes;
            stage->value = NULL;
        }
    }
    for (uint32_t i = 0; i < count; ++i) free(staged[i].value);
    free(staged);
    return status;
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
        free((void *)definition->node.lod_ranges);
        free((void *)definition->node.time_sensor);
        free(definition->children);
        free(definition);
    }
}

static void release_subscene(struct scene_subscene *subscene)
{
    if (atomic_fetch_sub_explicit(&subscene->references, 1, memory_order_acq_rel) == 1) {
        for (uint32_t i = 0; subscene->skins != NULL && i < subscene->meshes; ++i) {
            free(subscene->skins[i]);
        }
        free(subscene->skins);
        if (subscene->release != NULL) {
            subscene->release(subscene->owner);
        }
        free(subscene);
    }
}

sulfur_status sulfur_scene_retain(const sulfur_scene *scene, sulfur_scene **reference)
{
    if (reference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reference = NULL;
    if (scene == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene *shared = (sulfur_scene *)scene;
    if (!retain_scene(shared)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *reference = shared;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_destroy(sulfur_scene *scene)
{
    if (scene != NULL && atomic_fetch_sub_explicit(&scene->references, 1U, memory_order_acq_rel) == 1U) {
        for (uint32_t i = 0U; i < scene->definition_count; ++i) {
            destroy_definition(scene->definitions[i]);
        }
        free(scene->definitions);
        free(scene->occurrences);
        free(scene->variant_storage);
        free((void *)scene->asset.nodes);
        if (!scene->borrowed_resources) {
            free((void *)scene->asset.meshes);
            free((void *)scene->asset.cameras);
            for (uint32_t i = 0; i < scene->asset.light_count; ++i) {
                free((void *)scene->asset.lights[i].name);
            }
            free((void *)scene->asset.lights);
            if (scene->material_capacity != 0) free((void *)scene->asset.materials);
        }
        if (scene->owns_import_tables) {
            free((void *)scene->asset.meshes);
            free((void *)scene->asset.cameras);
            free((void *)scene->asset.lights);
        }
        for (uint32_t i = 0; i < scene->subscene_count; ++i) {
            release_subscene(scene->subscenes[i]);
        }
        free(scene->subscenes);
        while (scene->owned_resources != NULL) {
            struct scene_owned_resource *resource = scene->owned_resources;
            scene->owned_resources = resource->next;
            resource->release(resource->value);
            free(resource);
        }
        sulfur_scene_destroy(scene->resource_owner);
        free(scene);
    }
}

sulfur_status sulfur_scene_own_resource(sulfur_scene *scene, void *resource, void (*release)(void *))
{
    if (scene == NULL || scene->sealed || resource == NULL || release == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_owned_resource *entry = malloc(sizeof(*entry));
    if (entry == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *entry = (struct scene_owned_resource){scene->owned_resources, resource, release};
    scene->owned_resources = entry;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_set_axes(sulfur_scene *scene, sulfur_scene_axes axes, double unit_meters)
{
    if (scene == NULL || scene->sealed || !valid_axes(axes) || !isfinite(unit_meters) || unit_meters <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scene->asset.axes = axes;
    scene->asset.unit_meters = unit_meters;
    return SULFUR_STATUS_SUCCESS;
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

sulfur_status sulfur_scene_set_material_variants(sulfur_scene *scene,
    const sulfur_scene_material_variant *variants, uint32_t count)
{
    if (scene == NULL || scene->sealed || scene->borrowed_resources || (count != 0 && variants == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t descriptors = (uint64_t)count * sizeof(*variants);
    if (descriptors > SIZE_MAX) return SULFUR_STATUS_INVALID_RANGE;
    size_t bindings = 0, names = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_scene_material_variant *variant = &variants[i];
        if (variant->name == NULL || (variant->binding_count != 0 && variant->bindings == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t length = strlen(variant->name) + 1;
        if (variant->binding_count > (SIZE_MAX - bindings) / sizeof(*variant->bindings) || length > SIZE_MAX - names) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        bindings += (size_t)variant->binding_count * sizeof(*variant->bindings);
        names += length;
    }
    if (bindings > SIZE_MAX - descriptors || names > SIZE_MAX - descriptors - bindings) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t bytes = (size_t)descriptors + bindings + names;
    sulfur_scene_material_variant *copy = bytes != 0 ? malloc(bytes) : NULL;
    if (bytes != 0 && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (copy != NULL) {
        sulfur_scene_material_variant_binding *destination = (void *)(copy + count);
        char *name = (char *)destination + bindings;
        for (uint32_t i = 0; i < count; ++i) {
            const sulfur_scene_material_variant *source = &variants[i];
            const size_t length = strlen(source->name) + 1;
            memcpy(name, source->name, length);
            copy[i] = (sulfur_scene_material_variant){name, destination, source->binding_count};
            if (source->binding_count != 0) {
                memcpy(destination, source->bindings, (size_t)source->binding_count * sizeof(*destination));
                qsort(destination, source->binding_count, sizeof(*destination), compare_variant_bindings);
                if (!valid_variant(&scene->asset, &copy[i])) {
                    free(copy);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            name += length;
            destination += source->binding_count;
        }
    }
    free(scene->variant_storage);
    scene->variant_storage = copy;
    scene->variant_storage_bytes = bytes;
    scene->asset.material_variants = copy;
    scene->asset.material_variant_count = count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_environment sulfur_scene_environment_default(const sulfur_environment_source *source)
{
    sulfur_scene_environment result = {.source = source, .settings = sulfur_environment_default_settings(), .enabled = true};
    if (source != NULL && source->type == SULFUR_ENVIRONMENT_BACKDROP) result.settings.background_visible = true;
    return result;
}

sulfur_status sulfur_scene_environment_validate(const sulfur_scene_environment *environment)
{
    if (environment == NULL || !sulfur_environment_settings_valid(&environment->settings) ||
        !(environment->exposure_ev >= -126.f && environment->exposure_ev <= 126.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = sulfur_environment_source_validate(environment->source);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_environment_quality quality = sulfur_environment_resolve_quality(&environment->quality);
    return environment->source->type == SULFUR_ENVIRONMENT_BACKDROP ?
        sulfur_environment_backdrop_quality_validate(quality) : sulfur_environment_validate_quality(quality);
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

sulfur_status sulfur_scene_share_materials(sulfur_scene *scene, const sulfur_mesh_material *materials,
    uint32_t material_count, const sulfur_mesh_image *images, uint32_t image_count,
    void *resource, void (*release)(void *))
{
    if (scene == NULL || scene->sealed || scene->asset.material_count != 0 ||
        materials == NULL || material_count == 0 || (image_count != 0 && images == NULL) ||
        (resource == NULL) != (release == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < material_count; ++i) {
        const sulfur_status status = sulfur_mesh_material_validate(&materials[i], image_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (release != NULL) {
        const sulfur_status status = sulfur_scene_own_resource(scene, resource, release);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    scene->asset.materials = materials;
    scene->asset.material_count = material_count;
    scene->asset.material_images = images;
    scene->asset.material_image_count = image_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_share_animations(sulfur_scene *scene, const sulfur_animation_clip *clips, uint32_t count)
{
    if (scene == NULL || scene->sealed || scene->asset.clip_count != 0 || (clips == NULL) != (count == 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scene->asset.clips = clips;
    scene->asset.clip_count = count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_add_material(sulfur_scene *scene, const sulfur_mesh_material *material,
    const sulfur_mesh_image *images, uint32_t image_count, uint32_t *index)
{
    if (scene == NULL || scene->sealed || index == NULL || (image_count != 0U && images == NULL) ||
        (scene->asset.material_count != 0U &&
            (scene->material_capacity == 0 || scene->asset.material_images != images ||
                scene->asset.material_image_count != image_count))) {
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
        (value.material_count != 0U && value.materials == NULL) ||
        (value.lod_range_count != 0U && value.lod_ranges == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status placement = validate_definition_placement(asset, &value.placement);
    if (placement != SULFUR_STATUS_SUCCESS) {
        return placement;
    }
    const size_t material_count = value.material_count, range_count = value.lod_range_count;
    if (range_count > SIZE_MAX / sizeof(*value.lod_ranges)) return SULFUR_STATUS_INVALID_RANGE;
    for (size_t i = 0; i < range_count; ++i) {
        if (!isfinite(value.lod_ranges[i]) || value.lod_ranges[i] <= (i == 0 ? 0 : value.lod_ranges[i-1])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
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
    double *ranges = NULL;
    if (range_count != 0U) {
        ranges = malloc(range_count * sizeof(*ranges));
        if (ranges == NULL) {
            free(materials);
            free(name);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(ranges,value.lod_ranges,range_count * sizeof(*ranges));
    }
    if (value.time_sensor != NULL) {
        const sulfur_time_sensor_inputs *source = value.time_sensor;
        if (!(isfinite(source->cycle_interval) && source->cycle_interval > 0) || !isfinite(source->start_time) ||
            !isfinite(source->stop_time) || !isfinite(source->pause_time) || !isfinite(source->resume_time)) {
            free(ranges);
            free(materials);
            free(name);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const char *description = value.time_sensor_description != NULL ? value.time_sensor_description : "";
        const size_t description_size = strlen(description) + 1;
        sulfur_time_sensor_inputs *copy_inputs = description_size <= SIZE_MAX - sizeof(*copy_inputs) ?
            malloc(sizeof(*copy_inputs) + description_size) : NULL;
        if (copy_inputs == NULL) {
            free(ranges);
            free(materials);
            free(name);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *copy_inputs = *source;
        value.time_sensor = copy_inputs;
        value.time_sensor_description = memcpy(copy_inputs + 1,description,description_size);
    }
    value.name = name;
    value.materials = materials;
    value.lod_ranges = ranges;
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
        free((void *)current->lod_ranges);
        free((void *)current->time_sensor);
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

sulfur_status sulfur_scene_set_definition_children(sulfur_scene *scene, uint32_t parent,
    const uint32_t *children, uint32_t count)
{
    if (sulfur_scene_get_definition(scene, parent) == NULL || scene->sealed ||
        (count != 0 && children == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_definition *source = scene->definitions[parent];
    if (source->incoming != 0 || source->child_count != 0 || source->first_occurrence != UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t expansion = 1, height = 1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t child = children[i];
        if (child == parent || sulfur_scene_get_definition(scene, child) == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const struct scene_definition *branch = scene->definitions[child];
        if (branch->height >= scene->limits.max_depth ||
            branch->expansion > scene->limits.max_occurrences - expansion ||
            branch->incoming > SIZE_MAX - count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        expansion += branch->expansion;
        if (height <= branch->height) {
            height = branch->height + 1;
        }
    }
    void *edges;
    const sulfur_status status = reserve(source->children, sizeof(*children), count, &source->child_capacity, &edges);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (count != 0) {
        memcpy(edges, children, (size_t)count * sizeof(*children));
    }
    source->children = edges;
    source->child_count = count;
    source->height = height;
    source->expansion = expansion;
    for (uint32_t i = 0; i < count; ++i) {
        ++scene->definitions[children[i]]->incoming;
    }
    return SULFUR_STATUS_SUCCESS;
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
    const sulfur_scene *scene = asset->native_scene;
    if (scene != NULL && scene->runtime_hierarchy) {
        const uint32_t after = previous == UINT32_MAX ? 0 : scene->occurrences[previous].edge;
        uint32_t next = UINT32_MAX, best = UINT32_MAX;
        for (uint32_t i = 0; i < asset->node_count; ++i) {
            if (!sulfur_scene_occurrence_exists(asset,i) || asset->nodes[i].parent != parent) continue;
            const uint32_t edge = scene->occurrences[i].edge;
            if ((previous == UINT32_MAX || edge > after || (edge == after && i > previous)) &&
                (next == UINT32_MAX || edge < best)) {
                next = i;
                best = edge;
            }
        }
        return next;
    }
    for (uint32_t i = previous == UINT32_MAX ? parent + 1U : previous + 1U; i < asset->node_count; ++i) {
        if (asset->nodes[i].parent == parent) {
            return i;
        }
    }
    return UINT32_MAX;
}

static bool occurrence_in_removed_branch(const sulfur_scene *scene,uint32_t occurrence,uint32_t root,
    const sulfur_scene_node *source,uint32_t edge)
{
    const sulfur_scene_node *nodes = scene->asset.nodes;
    for (uint32_t i = occurrence; i != UINT32_MAX; i = nodes[i].parent) {
        if (i == root || nodes[i].definition == NULL) return true;
        const uint32_t parent = nodes[i].parent;
        if (source != NULL && parent != UINT32_MAX && nodes[parent].definition == source &&
            scene->occurrences[i].edge == edge) return true;
    }
    return false;
}

static void remove_occurrences(sulfur_scene *scene, uint32_t root, const sulfur_scene_node *source, uint32_t edge)
{
    sulfur_scene_node *nodes = (sulfur_scene_node *)scene->asset.nodes;
    for (uint32_t i = root == UINT32_MAX || scene->runtime_hierarchy ? 0U : root; i < scene->asset.node_count; ++i) {
        const uint32_t parent = nodes[i].parent;
        const bool parent_removed = parent != UINT32_MAX && nodes[parent].definition == NULL;
        const bool edge_removed = parent != UINT32_MAX && source != NULL &&
            nodes[parent].definition == source && scene->occurrences[i].edge == edge;
        if (nodes[i].definition == NULL) continue;
        const bool remove = scene->runtime_hierarchy ? occurrence_in_removed_branch(scene,i,root,source,edge) :
            i == root || parent_removed || edge_removed;
        if (!remove) continue;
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

static sulfur_status refresh_occurrence_depths(sulfur_scene *scene)
{
    for (uint32_t i = 0; i < scene->asset.node_count; ++i) {
        if (!sulfur_scene_occurrence_exists(&scene->asset,i)) continue;
        uint32_t depth = 1;
        for (uint32_t p = scene->asset.nodes[i].parent; p != UINT32_MAX; p = scene->asset.nodes[p].parent) {
            if (p == i || !sulfur_scene_occurrence_exists(&scene->asset,p)) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (++depth > scene->limits.max_depth) return SULFUR_STATUS_INVALID_RANGE;
        }
        scene->occurrences[i].depth = depth;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status append_scene_table(const void *a, uint32_t a_count, const void *b, uint32_t b_count,
    size_t stride, void **table);

static sulfur_status copy_subscenes(sulfur_scene *scene, const sulfur_scene *source)
{
    void *meshes = NULL, *cameras = NULL, *lights = NULL, *subscenes = NULL;
    sulfur_status status = append_scene_table(NULL, 0, source->asset.meshes, source->asset.mesh_count,
        sizeof(*source->asset.meshes), &meshes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_scene_table(NULL, 0, source->asset.cameras, source->asset.camera_count,
            sizeof(*source->asset.cameras), &cameras);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_scene_table(NULL, 0, source->asset.lights, source->asset.light_count,
            sizeof(*source->asset.lights), &lights);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_scene_table(NULL, 0, source->subscenes, source->subscene_count,
            sizeof(*source->subscenes), &subscenes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(meshes);
        free(cameras);
        free(lights);
        return status;
    }
    scene->asset.meshes = meshes;
    scene->asset.cameras = cameras;
    scene->asset.lights = lights;
    scene->owns_import_tables = true;
    scene->subscenes = subscenes;
    scene->subscene_count = scene->subscene_capacity = source->subscene_count;
    for (uint32_t i = 0; i < scene->subscene_count; ++i) {
        atomic_fetch_add_explicit(&scene->subscenes[i]->references, 1, memory_order_relaxed);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status stage_hierarchy(const sulfur_scene_instance *instance,sulfur_scene **out)
{
    *out = NULL;
    sulfur_scene *scene;
    const sulfur_scene_asset *asset = instance->asset;
    const sulfur_scene *source = asset->native_scene;
    sulfur_status status = sulfur_scene_create(asset->coordinates,&scene);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    scene->asset = *asset;
    scene->asset.nodes = NULL;
    scene->asset.node_count = 0;
    scene->asset.native_scene = scene;
    scene->borrowed_resources = true;
    scene->runtime_hierarchy = true;
    if (source != NULL) {
        scene->limits = source->limits;
        sulfur_scene *owner = source->resource_owner != NULL ? source->resource_owner : asset->native_scene;
        if (!retain_scene(owner)) {
            sulfur_scene_destroy(scene);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        scene->resource_owner = owner;
        if (source->owns_import_tables || source->subscene_count != 0) {
            status = copy_subscenes(scene, source);
            if (status != SULFUR_STATUS_SUCCESS) {
                sulfur_scene_destroy(scene);
                return status;
            }
        }
    }
    const uint32_t definitions = source != NULL ? source->definition_count : asset->node_count;
    for (uint32_t i = 0; i < definitions && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct scene_definition *original = source != NULL ? source->definitions[i] : NULL;
        const sulfur_scene_node empty = sulfur_scene_node_default();
        const sulfur_scene_node *node = source == NULL ? &asset->nodes[i] : original != NULL ? &original->node : &empty;
        uint32_t id;
        status = sulfur_scene_add_definition(scene,node,&id);
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) continue;
        if (original == NULL) {
            destroy_definition(scene->definitions[i]);
            scene->definitions[i] = NULL;
            continue;
        }
        struct scene_definition *copy = scene->definitions[i];
        copy->expansion = original->expansion;
        copy->height = original->height;
        copy->incoming = original->incoming;
        copy->first_occurrence = original->first_occurrence;
        if (original->child_count != 0) {
            const size_t bytes = (size_t)original->child_count*sizeof(*copy->children);
            copy->children = malloc(bytes);
            if (copy->children == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            memcpy(copy->children,original->children,bytes);
            copy->child_count = copy->child_capacity = original->child_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = reserve_occurrences(scene,asset->node_count);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_node *nodes = (sulfur_scene_node *)scene->asset.nodes;
        scene->asset.node_count = asset->node_count;
        scene->removed_occurrences = source != NULL && source->removed_occurrences;
        for (uint32_t i = 0; i < asset->node_count; ++i) {
            if (!valid_node(instance,i)) {
                nodes[i] = sulfur_scene_node_default();
                nodes[i].visible = false;
                continue;
            }
            const uint32_t definition = source != NULL ? occurrence_definition(asset,i)->index : i;
            struct scene_definition *copy = scene->definitions[definition];
            const uint32_t parent = instance->nodes[i].parent;
            nodes[i] = (sulfur_scene_node){.parent = parent,.definition = &copy->node};
            if (source != NULL) {
                scene->occurrences[i] = source->occurrences[i];
                if (parent != asset->nodes[i].parent) scene->occurrences[i].edge = UINT32_MAX;
            } else {
                copy->first_occurrence = i;
                scene->occurrences[i] = (struct occurrence_link){.edge = UINT32_MAX,
                    .previous = UINT32_MAX,.next = UINT32_MAX};
            }
        }
        status = refresh_occurrence_depths(scene);
    }
    if (status != SULFUR_STATUS_SUCCESS) sulfur_scene_destroy(scene);
    else *out = scene;
    return status;
}

static sulfur_status migrate_resources(const sulfur_scene_instance *previous,sulfur_scene_instance *next)
{
    struct resource_state effective = {0};
    struct resource_state *resources = &next->resources;
    const uint32_t count = next->asset->node_count;
    bool mesh_edit = false;
    for (uint32_t i = 0; next->definitions != NULL && i < next->asset->native_scene->definition_count; ++i) {
        if (next->definitions[i] != NULL) mesh_edit |= (next->definitions[i]->overrides & OVERRIDE_MESH) != 0;
    }
    const uint32_t old_meshes = previous->asset->mesh_count;
    for (uint32_t i = 0; previous->mesh_edits != NULL && i < old_meshes && i < next->asset->mesh_count; ++i) {
        if (previous->mesh_edits[i] != NULL && previous->mesh_edits[i]->mesh.geometry.section_count !=
            next->asset->meshes[i].geometry.section_count) mesh_edit = true;
    }
    if (mesh_edit) {
        sulfur_scene_instance view = *next;
        if (previous->mesh_edits != NULL) {
            const uint32_t copy = old_meshes < next->asset->mesh_count ? old_meshes : next->asset->mesh_count;
            if (next->mesh_edits != NULL) {
                memcpy(next->mesh_edits, previous->mesh_edits, (size_t)copy * sizeof(*next->mesh_edits));
            } else {
                view.mesh_edits = previous->mesh_edits;
            }
        }
        view.resources.material_overridden = NULL;
        view.resources.morph_overridden = NULL;
        view.resources.morphs = NULL;
        const sulfur_status status = prepare_resources(&view,UINT32_MAX,UINT32_MAX,NULL,&effective);
        if (next->mesh_edits != NULL)
            memset(next->mesh_edits, 0, (size_t)next->asset->mesh_count * sizeof(*next->mesh_edits));
        if (status != SULFUR_STATUS_SUCCESS) {
            release_resources(&effective);
            return status;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(next,i);
            if (mesh == NULL) continue;
            for (uint32_t j = 0; j < mesh->morph_count; ++j) {
                effective.morphs[effective.morph_offsets[i]+j] = mesh->morphs[j].default_weight;
            }
        }
        next->authored_resources = *resources;
        *resources = effective;
    }
    const struct resource_state *old = &previous->resources;
    const size_t sections = resources->material_offsets[count], weights = resources->morph_offsets[count];
    const bool flat = previous->asset->native_scene == NULL;
    if (sections != 0 && (flat || old->material_overridden != NULL)) {
        resources->material_overridden = calloc(sections,sizeof(*resources->material_overridden));
        if (resources->material_overridden == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (weights != 0 && (flat || old->morph_overridden != NULL)) {
        resources->morph_overridden = calloc(weights,sizeof(*resources->morph_overridden));
        if (resources->morph_overridden == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < previous->asset->node_count; ++i) {
        if (!valid_node(next,i)) continue;
        const size_t material = resources->material_offsets[i], morph = resources->morph_offsets[i];
        const size_t old_material = old->material_offsets[i], old_morph = old->morph_offsets[i];
        const size_t section_count = resources->material_offsets[i+1]-material;
        const size_t weight_count = resources->morph_offsets[i+1]-morph;
        if (resources->material_overridden != NULL && section_count != 0) {
            memcpy(resources->materials+material,old->materials+old_material,section_count*sizeof(*resources->materials));
            if (flat) {
                for (size_t j = 0; j < section_count; ++j) resources->material_overridden[material+j] = true;
            } else {
                memcpy(resources->material_overridden+material,old->material_overridden+old_material,
                    section_count*sizeof(*resources->material_overridden));
            }
        }
        if (weight_count != 0) {
            memcpy(resources->morphs+morph,old->morphs+old_morph,weight_count*sizeof(*resources->morphs));
            if (flat) {
                for (size_t j = 0; j < weight_count; ++j) resources->morph_overridden[morph+j] = true;
            } else if (resources->morph_overridden != NULL) {
                memcpy(resources->morph_overridden+morph,old->morph_overridden+old_morph,
                    weight_count*sizeof(*resources->morph_overridden));
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status migrate_spatial_state(const sulfur_scene_instance *previous,sulfur_scene_instance *next)
{
    if (previous->spatial != NULL) {
        const sulfur_status status = enable_spatial(next);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    next->root = previous->root;
    next->root64 = previous->spatial != NULL ? previous->root64 : sulfur_transform_widen_f32(previous->root);
    if (previous->unit_meters > 0) {
        const sulfur_status status = sulfur_scene_instance_set_axes(next, previous->axes, previous->unit_meters);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    next->framed = 0;
    for (uint32_t i = 0; i < next->asset->node_count; ++i) {
        if (!valid_node(next,i)) continue;
        if (valid_node(previous,i)) {
            next->local[i] = previous->local[i];
            next->nodes[i].visible = previous->nodes[i].visible;
            next->nodes[i].hidden = previous->nodes[i].hidden;
            next->nodes[i].exclude_from_shadows = previous->nodes[i].exclude_from_shadows;
            next->nodes[i].decal_layers = previous->nodes[i].decal_layers;
            next->nodes[i].lod_level = previous->nodes[i].lod_level;
            next->overrides[i] = previous->overrides != NULL ? previous->overrides[i] :
                OVERRIDE_LOCAL | OVERRIDE_PLACEMENT | OVERRIDE_VISIBILITY;
            if (previous->spatial != NULL) next->spatial[i] = previous->spatial[i];
        }
        next->framed += effective_placement(next,i)->frame != NULL;
    }
    next->evaluated_camera = previous->evaluated_camera;
    next->has_evaluated_camera = previous->has_evaluated_camera;
    next->camera_animation = previous->camera_animation;
    next->camera_animation.active &= valid_node(next,next->camera_animation.occurrence);
    for (unsigned k = 0; k < SULFUR_SCENE_BINDABLE_COUNT; ++k) {
        struct binding_stack *stack = &next->bindings[k];
        const struct binding_stack *old = &previous->bindings[k];
        void *storage;
        const sulfur_status status = reserve(stack->entries,sizeof(*stack->entries),old->count,&stack->capacity,&storage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        stack->entries = storage;
        stack->count = 0;
        for (uint32_t j = 0; j < old->count; ++j) {
            if (valid_node(next,old->entries[j].occurrence)) stack->entries[stack->count++] = old->entries[j];
        }
    }
    void *storage;
    const sulfur_status status = reserve(next->camera_offsets,sizeof(*next->camera_offsets),previous->camera_offset_count,
        &next->camera_offset_capacity,&storage);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    next->camera_offsets = storage;
    for (uint32_t i = 0; i < previous->camera_offset_count; ++i) {
        const struct camera_offset value = previous->camera_offsets[i];
        if (valid_node(next,value.occurrence)) next->camera_offsets[next->camera_offset_count++] = value;
    }
    dirty_all(next);
    return sulfur_scene_instance_update_at(next,previous->time);
}

static bool subscene_uses_resources(const struct scene_subscene *subscene, uint32_t mesh, uint32_t camera, uint32_t light)
{
    return (mesh >= subscene->base.mesh && mesh - subscene->base.mesh < subscene->meshes) ||
        (camera >= subscene->base.camera && camera - subscene->base.camera < subscene->cameras) ||
        (light >= subscene->base.light && light - subscene->base.light < subscene->lights);
}

static bool subscene_detached(const sulfur_scene_instance *instance, const sulfur_scene *scene,
    const struct scene_subscene *subscene)
{
    for (const sulfur_scene_particle_emitter *emitter = instance->particle_emitters; emitter != NULL; emitter = emitter->next) {
        if (subscene_uses_resources(subscene, emitter->description.presentation.mesh, UINT32_MAX, UINT32_MAX)) {
            return false;
        }
    }
    const uint32_t start = subscene->base.definition - 1, end = subscene->base.definition + subscene->definitions;
    uint64_t incoming = 0, internal = 0;
    for (uint32_t i = start; i < end; ++i) {
        const struct scene_definition *definition = scene->definitions[i];
        if (definition == NULL) {
            continue;
        }
        if (definition->first_occurrence != UINT32_MAX) {
            return false;
        }
        incoming += definition->incoming;
        for (uint32_t j = 0; j < definition->child_count; ++j) {
            internal += definition->children[j] >= start && definition->children[j] < end;
        }
    }
    if (incoming != internal) {
        return false;
    }
    const uint32_t previous = sulfur_scene_definition_slots(instance->asset);
    for (uint32_t i = 0; i < scene->definition_count; ++i) {
        const struct scene_definition *definition = scene->definitions[i];
        if ((i >= start && i < end) || definition == NULL) {
            continue;
        }
        const sulfur_scene_node *node = &definition->node;
        if (subscene_uses_resources(subscene, node->mesh, node->camera, node->light)) {
            return false;
        }
        const struct definition_state *override = instance->definitions != NULL && i < previous ?
            instance->definitions[i] : NULL;
        if (override != NULL && subscene_uses_resources(subscene,
            override->overrides & OVERRIDE_MESH ? override->mesh : UINT32_MAX,
            override->overrides & OVERRIDE_ASSOCIATIONS ? override->camera : UINT32_MAX,
            override->overrides & OVERRIDE_ASSOCIATIONS ? override->light : UINT32_MAX)) {
            return false;
        }
    }
    return true;
}

static void prune_subscenes(const sulfur_scene_instance *instance, sulfur_scene *scene)
{
    for (uint32_t i = 0; i < scene->subscene_count;) {
        struct scene_subscene *subscene = scene->subscenes[i];
        if (!subscene_detached(instance, scene, subscene)) {
            ++i;
            continue;
        }
        const sulfur_scene_subscene_mapping base = subscene->base;
        const uint32_t start = base.definition - 1, end = base.definition + subscene->definitions;
        for (uint32_t d = start; d < end; ++d) {
            struct scene_definition *definition = scene->definitions[d];
            for (uint32_t j = 0; definition != NULL && j < definition->child_count; ++j) {
                const uint32_t child = definition->children[j];
                if (child != UINT32_MAX && (child < start || child >= end)) {
                    --scene->definitions[child]->incoming;
                }
            }
            destroy_definition(definition);
            scene->definitions[d] = NULL;
        }
        if (subscene->meshes != 0) {
            memset((sulfur_scene_mesh *)scene->asset.meshes + base.mesh, 0, subscene->meshes * sizeof(sulfur_scene_mesh));
        }
        if (subscene->cameras != 0) {
            memset((sulfur_scene_camera *)scene->asset.cameras + base.camera, 0, subscene->cameras * sizeof(sulfur_scene_camera));
        }
        if (subscene->lights != 0) {
            memset((sulfur_scene_light *)scene->asset.lights + base.light, 0, subscene->lights * sizeof(sulfur_scene_light));
        }
        scene->subscenes[i] = scene->subscenes[--scene->subscene_count];
        release_subscene(subscene);
        i = 0;
    }
}

static sulfur_status commit_hierarchy(sulfur_scene_instance *instance,sulfur_scene *scene)
{
    sulfur_scene_instance *next = NULL;
    prune_subscenes(instance, scene);
    for (unsigned k = 0; k < SULFUR_SCENE_BINDABLE_COUNT; ++k) {
        const uint32_t slot = scene->asset.initial_bindings[k];
        if (slot != 0 && !sulfur_scene_occurrence_exists(&scene->asset,slot-1)) scene->asset.initial_bindings[k] = 0;
    }
    sulfur_status status = sulfur_scene_instance_create(sulfur_scene_get_asset(scene),&next);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t count = scene->asset.node_count;
    const uint32_t old_definitions = sulfur_scene_definition_slots(instance->asset);
    if (instance->definitions != NULL) {
        next->definitions = calloc(scene->definition_count,sizeof(*next->definitions));
        if (next->definitions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < old_definitions; ++i) {
            if (scene->definitions[i] != NULL) next->definitions[i] = instance->definitions[i];
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->occurrence_lights != NULL && count != 0) {
        next->occurrence_lights = calloc(count,sizeof(*next->occurrence_lights));
        if (next->occurrence_lights == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->occurrence_cameras != NULL && count != 0) {
        next->occurrence_cameras = calloc(count,sizeof(*next->occurrence_cameras));
        if (next->occurrence_cameras == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->section_materials != NULL && count != 0) {
        next->section_materials = calloc(count,sizeof(*next->section_materials));
        if (next->section_materials == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->lights != NULL &&
        instance->asset->light_count != next->asset->light_count) {
        next->lights = calloc(next->asset->light_count,sizeof(*next->lights));
        if (next->lights == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->cameras != NULL &&
        instance->asset->camera_count != next->asset->camera_count) {
        next->cameras = calloc(next->asset->camera_count,sizeof(*next->cameras));
        if (next->cameras == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->mesh_edits != NULL &&
        instance->asset->mesh_count != next->asset->mesh_count) {
        next->mesh_edits = calloc(next->asset->mesh_count,sizeof(*next->mesh_edits));
        if (next->mesh_edits == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = migrate_resources(instance,next);
    if (status == SULFUR_STATUS_SUCCESS) status = migrate_spatial_state(instance,next);
    sulfur_scene *source = instance->source_asset->native_scene;
    if (status == SULFUR_STATUS_SUCCESS && source != NULL && !retain_scene(source)) status = SULFUR_STATUS_INVALID_RANGE;
    if (status != SULFUR_STATUS_SUCCESS) {
        free(next->definitions);
        next->definitions = NULL;
        sulfur_scene_instance_destroy(next);
        return status;
    }
    for (uint32_t i = 0; next->definitions != NULL && i < old_definitions; ++i) {
        if (scene->definitions[i] != NULL) instance->definitions[i] = NULL;
    }
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) {
        if (!valid_node(next,i)) continue;
        if (next->occurrence_lights != NULL) {
            next->occurrence_lights[i] = instance->occurrence_lights[i];
            instance->occurrence_lights[i] = NULL;
        }
        if (next->occurrence_cameras != NULL) {
            next->occurrence_cameras[i] = instance->occurrence_cameras[i];
            instance->occurrence_cameras[i] = NULL;
        }
        if (next->section_materials != NULL) {
            next->section_materials[i] = instance->section_materials[i];
            instance->section_materials[i] = NULL;
        }
    }
    next->source_asset = instance->source_asset;
    if (next->lights != NULL) {
        memcpy(next->lights,instance->lights,(size_t)instance->asset->light_count*sizeof(*next->lights));
        free(instance->lights);
    } else next->lights = instance->lights;
    if (next->cameras != NULL) {
        const uint32_t copied = instance->asset->camera_count < next->asset->camera_count ?
            instance->asset->camera_count : next->asset->camera_count;
        memcpy(next->cameras,instance->cameras,(size_t)copied*sizeof(*next->cameras));
        for (uint32_t i = copied; i < instance->asset->camera_count; ++i) {
            free(instance->cameras[i]);
        }
        free(instance->cameras);
    } else next->cameras = instance->cameras;
    next->materials = instance->materials;
    next->material_variant = instance->material_variant;
    if (next->mesh_edits != NULL) {
        const uint32_t count = instance->asset->mesh_count < next->asset->mesh_count ?
            instance->asset->mesh_count : next->asset->mesh_count;
        memcpy(next->mesh_edits,instance->mesh_edits,(size_t)count*sizeof(*next->mesh_edits));
        free(instance->mesh_edits);
    } else next->mesh_edits = instance->mesh_edits;
    next->mesh_revision = instance->mesh_revision;
    next->mesh_edit_bytes = instance->mesh_edit_bytes;
    for (uint32_t i = 0; next->mesh_edits != NULL && i < next->asset->mesh_count; ++i) {
        struct mesh_attribute_edit *edit = next->mesh_edits[i];
        if (edit != NULL && next->asset->meshes[i].geometry.positions == NULL &&
            i < instance->asset->mesh_count && instance->asset->meshes[i].geometry.positions != NULL) {
            next->mesh_edit_bytes -= edit->attribute_bytes + edit->geometry_bytes;
            free(edit->positions);
            free(edit->normals);
            if (edit->release != NULL) {
                edit->release(edit->owner);
            }
            free(edit);
            next->mesh_edits[i] = NULL;
        }
    }
    next->morph_position_bytes = instance->morph_position_bytes;
    for (uint32_t i = 0; instance->definitions != NULL && i < old_definitions; ++i) {
        if (instance->definitions[i] != NULL) next->morph_position_bytes -= instance->definitions[i]->morph_position_bytes;
    }
    next->environment = instance->environment;
    next->environment_edited = instance->environment_edited;
    next->time_workspace = instance->time_workspace;
    next->interpolation_workspace = instance->interpolation_workspace;
    next->release_interpolation = instance->release_interpolation;
    next->particle_emitters = instance->particle_emitters;
    next->particle_resource_revision = instance->particle_resource_revision;
    instance->particle_emitters = NULL;
    for (sulfur_scene_particle_emitter *emitter = next->particle_emitters; emitter != NULL; emitter = emitter->next) {
        if (emitter->occurrence != UINT32_MAX && !valid_node(next, emitter->occurrence)) {
            if (sulfur_scene_instance_get_world_f64(instance, emitter->occurrence, &emitter->detached_frame, NULL) !=
                SULFUR_STATUS_SUCCESS) {
                emitter->detached_frame = sulfur_mat4d_identity();
            }
            emitter->occurrence = UINT32_MAX;
            sulfur_scene_particle_emitter_stop(emitter, false);
        }
    }
    next->revision = instance->revision+1;
    next->material_revision = instance->material_revision+1;
    next->backdrop_revision = instance->backdrop_revision;
    next->lighting_revision = instance->lighting_revision+1;
    next->structure_revision = instance->structure_revision+1;
    instance->lights = NULL;
    instance->cameras = NULL;
    instance->materials = NULL;
    instance->mesh_edits = NULL;
    instance->time_workspace = NULL;
    instance->interpolation_workspace = NULL;
    instance->release_interpolation = NULL;
    const sulfur_scene_instance previous = *instance;
    *instance = *next;
    *next = previous;
    sulfur_scene_instance_destroy(next);
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_scene_asset *sulfur_scene_instance_get_source_asset(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->source_asset : NULL;
}

uint64_t sulfur_scene_instance_structure_revision(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->structure_revision : 0;
}

sulfur_status sulfur_scene_instance_add_definition(sulfur_scene_instance *instance,
    const sulfur_scene_node *node,uint32_t *definition)
{
    if (instance == NULL || node == NULL || definition == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene *scene;
    uint32_t id;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(scene,node,&id);
    if (status == SULFUR_STATUS_SUCCESS) status = commit_hierarchy(instance,scene);
    if (status == SULFUR_STATUS_SUCCESS) *definition = id;
    sulfur_scene_destroy(scene);
    return status;
}

sulfur_status sulfur_scene_instance_instantiate(sulfur_scene_instance *instance,uint32_t definition,
    uint32_t parent,uint32_t *occurrence)
{
    if (instance == NULL || occurrence == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene *scene;
    uint32_t id;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instantiate(scene,definition,parent,&id);
    if (status == SULFUR_STATUS_SUCCESS) status = commit_hierarchy(instance,scene);
    if (status == SULFUR_STATUS_SUCCESS) *occurrence = id;
    sulfur_scene_destroy(scene);
    return status;
}

sulfur_status sulfur_scene_instance_remove_occurrence(sulfur_scene_instance *instance,uint32_t occurrence)
{
    if (!valid_node(instance,occurrence)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene *scene;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_remove_occurrence(scene,occurrence);
    if (status == SULFUR_STATUS_SUCCESS) status = commit_hierarchy(instance,scene);
    sulfur_scene_destroy(scene);
    return status;
}

sulfur_status sulfur_scene_instance_remove_definition(sulfur_scene_instance *instance,uint32_t definition)
{
    if (instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene *scene;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_remove_definition(scene,definition);
    if (status == SULFUR_STATUS_SUCCESS) status = commit_hierarchy(instance,scene);
    sulfur_scene_destroy(scene);
    return status;
}

static sulfur_status set_runtime_parent(sulfur_scene_instance *instance,uint32_t occurrence,uint32_t parent)
{
    for (uint32_t p = parent; p != UINT32_MAX; p = instance->nodes[p].parent) {
        if (p == occurrence) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene *scene;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        ((sulfur_scene_node *)scene->asset.nodes)[occurrence].parent = parent;
        scene->occurrences[occurrence].edge = UINT32_MAX;
        status = refresh_occurrence_depths(scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = commit_hierarchy(instance,scene);
    sulfur_scene_destroy(scene);
    return status;
}

enum child_edit { ADD_CHILDREN, REMOVE_CHILDREN, REPLACE_CHILDREN };

static sulfur_status edit_definition_children(sulfur_scene_instance *instance,uint32_t parent,
    const uint32_t *children,uint32_t count,enum child_edit edit)
{
    if (instance == NULL || (children == NULL && count != 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene *scene;
    sulfur_status status = stage_hierarchy(instance,&scene);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (sulfur_scene_get_definition(scene,parent) == NULL) {
        sulfur_scene_destroy(scene);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > scene->limits.max_occurrences) {
        sulfur_scene_destroy(scene);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct scene_definition *group = scene->definitions[parent];
    bool changed = false;
    if (edit == REPLACE_CHILDREN) {
        uint32_t original = group->child_count;
        uint32_t *order = count == 0 ? NULL : malloc((size_t)count*sizeof(*order));
        uint32_t *mapped = original == 0 ? NULL : malloc((size_t)original*sizeof(*mapped));
        if ((count != 0 && order == NULL) || (original != 0 && mapped == NULL)) status = SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = 0; i < original && status == SULFUR_STATUS_SUCCESS; ++i) mapped[i] = UINT32_MAX;
        for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            uint32_t edge = 0;
            while (edge < original && (mapped[edge] != UINT32_MAX || group->children[edge] != children[i])) ++edge;
            order[i] = edge < original ? edge : UINT32_MAX;
            if (edge < original) mapped[edge] = i;
        }
        for (uint32_t i = 0; i < original && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (group->children[i] != UINT32_MAX && mapped[i] == UINT32_MAX) {
                status = sulfur_scene_remove_definition_child(scene,parent,i);
            }
        }
        for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (order[i] == UINT32_MAX) status = sulfur_scene_add_definition_child(scene,parent,children[i],&order[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            changed = original != count;
            for (uint32_t i = 0; i < count; ++i) changed |= order[i] != i;
            if (changed) {
                for (uint32_t i = 0; i < scene->asset.node_count; ++i) {
                    if (!sulfur_scene_occurrence_exists(&scene->asset,i)) continue;
                    const uint32_t p = scene->asset.nodes[i].parent;
                    const uint32_t edge = scene->occurrences[i].edge;
                    if (p == UINT32_MAX || scene->asset.nodes[p].definition != &group->node || edge == UINT32_MAX) continue;
                    for (uint32_t j = 0; j < count; ++j) {
                        if (order[j] == edge) {
                            scene->occurrences[i].edge = j;
                            break;
                        }
                    }
                }
                if (count != 0) memcpy(group->children,children,(size_t)count*sizeof(*children));
                group->child_count = count;
            }
        }
        free(mapped);
        free(order);
    } else {
        for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (edit == ADD_CHILDREN) {
                uint32_t edge;
                status = sulfur_scene_add_definition_child(scene,parent,children[i],&edge);
                changed = true;
            } else {
                for (uint32_t edge = 0; edge < group->child_count && status == SULFUR_STATUS_SUCCESS; ++edge) {
                    if (group->children[edge] != UINT32_MAX && group->children[edge] == children[i]) {
                        status = sulfur_scene_remove_definition_child(scene,parent,edge);
                        changed = true;
                    }
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) status = commit_hierarchy(instance,scene);
    sulfur_scene_destroy(scene);
    return status;
}

sulfur_status sulfur_scene_instance_add_definition_children(sulfur_scene_instance *instance,uint32_t parent,
    const uint32_t *children,uint32_t count)
{
    return edit_definition_children(instance,parent,children,count,ADD_CHILDREN);
}

sulfur_status sulfur_scene_instance_remove_definition_children(sulfur_scene_instance *instance,uint32_t parent,
    const uint32_t *children,uint32_t count)
{
    return edit_definition_children(instance,parent,children,count,REMOVE_CHILDREN);
}

sulfur_status sulfur_scene_instance_set_definition_children(sulfur_scene_instance *instance,uint32_t parent,
    const uint32_t *children,uint32_t count)
{
    return edit_definition_children(instance,parent,children,count,REPLACE_CHILDREN);
}

sulfur_status sulfur_scene_instance_edit_child_set(sulfur_scene_instance *instance, uint32_t parent,
    sulfur_scene_child_edit edit, const uint32_t *children, uint32_t count, uint32_t *result,
    uint32_t capacity, uint32_t *result_count, bool *changed)
{
    if (instance == NULL || result == NULL || result_count == NULL || changed == NULL ||
        (count != 0 && children == NULL) || edit < SULFUR_SCENE_CHILD_REPLACE || edit > SULFUR_SCENE_CHILD_REMOVE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene *scene = sulfur_scene_instance_get_asset(instance)->native_scene;
    if (sulfur_scene_get_definition(scene,parent) == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t old_count;
    const uint32_t *old = sulfur_scene_get_definition_children(scene,parent,&old_count);
    if (old_count > capacity || count > capacity) return SULFUR_STATUS_INVALID_RANGE;
    for (uint32_t i = 0; i < count; ++i) {
        if (sulfur_scene_get_definition(scene,children[i]) == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t used = 0;
    for (uint32_t i = 0; i < old_count; ++i) {
        if (old[i] == UINT32_MAX) continue;
        const sulfur_scene_node *child = sulfur_scene_get_definition(scene,old[i]);
        if (child->collision_proxy || edit == SULFUR_SCENE_CHILD_ADD) {
            result[used++] = old[i];
        } else if (edit == SULFUR_SCENE_CHILD_REMOVE) {
            uint32_t j = 0;
            while (j < count && children[j] != old[i]) ++j;
            if (j == count) result[used++] = old[i];
        }
    }
    for (uint32_t i = 0; edit != SULFUR_SCENE_CHILD_REMOVE && i < count; ++i) {
        uint32_t j = 0;
        while (j < used && result[j] != children[i]) ++j;
        if (j < used) continue;
        if (used == capacity) return SULFUR_STATUS_INVALID_RANGE;
        result[used++] = children[i];
    }
    uint32_t compared = 0;
    *changed = false;
    for (uint32_t i = 0; i < old_count; ++i) {
        if (old[i] == UINT32_MAX) continue;
        if (compared == used || old[i] != result[compared++]) {
            *changed = true;
            break;
        }
    }
    *changed |= compared != used;
    *result_count = used;
    return *changed ? sulfur_scene_instance_set_definition_children(instance,parent,result,used) : SULFUR_STATUS_SUCCESS;
}

static sulfur_status append_scene_table(const void *a,uint32_t a_count,const void *b,uint32_t b_count,
    size_t stride,void **table)
{
    *table = NULL;
    if (b_count > UINT32_MAX-a_count || (size_t)a_count+b_count > SIZE_MAX/stride) return SULFUR_STATUS_INVALID_RANGE;
    const size_t count = (size_t)a_count+b_count;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    unsigned char *storage = malloc(count*stride);
    if (storage == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (a_count != 0) memcpy(storage,a,(size_t)a_count*stride);
    if (b_count != 0) memcpy(storage+(size_t)a_count*stride,b,(size_t)b_count*stride);
    *table = storage;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status append_resource_tables(sulfur_scene *scene, const sulfur_scene_asset *source,
    bool rebase, const sulfur_mesh_image *shared_images, uint32_t shared_image_count)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint32_t index;
    if (rebase) {
        for (uint32_t i = 0; i < source->material_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_add_material(scene, &source->materials[i], shared_images, shared_image_count, &index);
        }
    }
    for (uint32_t i = 0; i < source->mesh_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_mesh mesh = source->meshes[i];
        if (rebase) {
            mesh.geometry.images = shared_images;
            mesh.geometry.image_count = shared_image_count;
        }
        status = sulfur_scene_add_mesh(scene, &mesh, &index);
    }
    for (uint32_t i = 0; i < source->camera_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_camera camera = source->cameras[i];
        if (rebase) {
            const double scale = source->unit_meters / scene->asset.unit_meters;
            camera.near_plane = (float)(camera.near_plane * scale);
            camera.far_plane = (float)(camera.far_plane * scale);
        }
        status = sulfur_scene_add_camera(scene, &camera, &index);
    }
    for (uint32_t i = 0; i < source->light_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_light light = source->lights[i];
        if (rebase && light.attenuation_unit_meters == source->unit_meters) {
            light.attenuation_unit_meters = scene->asset.unit_meters;
        }
        status = sulfur_scene_add_light(scene, &light, &index);
    }
    return status;
}

sulfur_status sulfur_scene_append_resources(sulfur_scene *scene, const sulfur_scene_asset *source,
    const sulfur_mesh_image *shared_images, uint32_t shared_image_count, sulfur_scene_resource_offsets *offsets)
{
    if (scene == NULL || source == NULL || source == &scene->asset || offsets == NULL || scene->sealed ||
        scene->borrowed_resources || (shared_image_count != 0 && shared_images == NULL) ||
        (source->material_count != 0 && source->materials == NULL) ||
        (source->mesh_count != 0 && source->meshes == NULL) ||
        (source->camera_count != 0 && source->cameras == NULL) ||
        (source->light_count != 0 && source->lights == NULL) ||
        !(source->unit_meters > 0 && isfinite(source->unit_meters))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_resource_offsets base = {scene->asset.mesh_count, scene->asset.material_count,
        scene->asset.camera_count, scene->asset.light_count};
    const sulfur_mesh_image *old_images = scene->asset.material_images;
    const uint32_t old_image_count = scene->asset.material_image_count;
    const sulfur_status status = append_resource_tables(scene, source, true, shared_images, shared_image_count);
    if (status == SULFUR_STATUS_SUCCESS) {
        *offsets = base;
        return status;
    }
    for (uint32_t i = base.light; i < scene->asset.light_count; ++i) {
        free((char *)scene->asset.lights[i].name);
    }
    scene->asset.mesh_count = base.mesh;
    scene->asset.material_count = base.material;
    scene->asset.camera_count = base.camera;
    scene->asset.light_count = base.light;
    scene->asset.material_images = old_images;
    scene->asset.material_image_count = old_image_count;
    return status;
}

static sulfur_status append_subscene_resources(sulfur_scene *scene, const sulfur_scene_asset *child,
    sulfur_scene_subscene_mapping base)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!scene->borrowed_resources) {
        return append_resource_tables(scene, child, false, NULL, 0);
    }
    void *meshes = NULL, *cameras = NULL, *lights = NULL;
    status = append_scene_table(scene->asset.meshes,base.mesh,child->meshes,child->mesh_count,
        sizeof(*scene->asset.meshes),&meshes);
    if (status == SULFUR_STATUS_SUCCESS) status = append_scene_table(scene->asset.cameras,base.camera,
        child->cameras,child->camera_count,sizeof(*scene->asset.cameras),&cameras);
    if (status == SULFUR_STATUS_SUCCESS) status = append_scene_table(scene->asset.lights,base.light,
        child->lights,child->light_count,sizeof(*scene->asset.lights),&lights);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(meshes);
        free(cameras);
        free(lights);
        return status;
    }
    if (scene->owns_import_tables) {
        free((void *)scene->asset.meshes);
        free((void *)scene->asset.cameras);
        free((void *)scene->asset.lights);
    }
    scene->owns_import_tables = true;
    scene->asset.meshes = meshes;
    scene->asset.cameras = cameras;
    scene->asset.lights = lights;
    scene->asset.mesh_count += child->mesh_count;
    scene->asset.camera_count += child->camera_count;
    scene->asset.light_count += child->light_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_add_default_viewpoint(sulfur_scene_instance *instance, uint32_t *occurrence)
{
    if (instance == NULL || occurrence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *occurrence = UINT32_MAX;
    sulfur_scene *scene = NULL;
    sulfur_status status = stage_hierarchy(instance, &scene);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_scene_camera camera = {
        .name = "Default Viewpoint", .vertical_fov = SULFUR_MATH_PI_F32 / 4.f,
        .near_plane = .01f, .far_plane = 1000.f, .forward = {0, 0, -1}, .up = {0, 1, 0},
        .automatic_near = true, .automatic_far = true, .frame_on_bind = true,
    };
    sulfur_scene_node node = sulfur_scene_node_default();
    node.name = camera.name;
    node.local.m[11] = 10.f;
    node.rest.translation.z = 10.f;
    node.camera = scene->asset.camera_count;
    const sulfur_scene_subscene_mapping table = {.camera = node.camera, .mesh = scene->asset.mesh_count,
        .light = scene->asset.light_count};
    status = append_subscene_resources(scene, &(const sulfur_scene_asset){.cameras = &camera, .camera_count = 1}, table);
    uint32_t added = UINT32_MAX;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_node(scene, &node, &added);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = commit_hierarchy(instance, scene);
    }
    sulfur_scene_destroy(scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        *occurrence = added;
    }
    return status;
}

static sulfur_status remap_subscene_skins(sulfur_scene *scene, const sulfur_scene_asset *child,
    sulfur_scene_subscene_mapping base, struct scene_subscene *subscene)
{
    sulfur_scene_mesh *catalog = (sulfur_scene_mesh *)scene->asset.meshes;
    for (uint32_t i = base.mesh; i < scene->asset.mesh_count; ++i) {
        catalog[i].shared_materials = NULL;
        const sulfur_scene_skin *source = catalog[i].skin;
        if (source == NULL || (source->joints_are_definitions && source->relative_definitions)) {
            continue;
        }
        if (source->joint_count != 0 && (source->joints == NULL ||
            sizeof(sulfur_skin_joint) > (SIZE_MAX - sizeof(sulfur_scene_skin)) / source->joint_count)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_scene_skin *skin = malloc(sizeof(*skin) + (size_t)source->joint_count * sizeof(sulfur_skin_joint));
        if (skin == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sulfur_skin_joint *joints = (void *)(skin + 1);
        *skin = *source;
        skin->joints = joints;
        skin->joints_are_definitions = true;
        for (uint32_t j = 0; j < source->joint_count; ++j) {
            uint32_t definition = source->joints[j].node;
            if (child->native_scene != NULL && !source->joints_are_definitions &&
                sulfur_scene_get_occurrence_definition(child, definition, &definition) != SULFUR_STATUS_SUCCESS) {
                free(skin);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const uint32_t definitions = child->native_scene != NULL ? sulfur_scene_definition_slots(child) : child->node_count;
            if (definition >= definitions ||
                (child->native_scene != NULL && sulfur_scene_get_definition(child->native_scene, definition) == NULL)) {
                free(skin);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            joints[j] = source->joints[j];
            joints[j].node = base.definition + definition;
        }
        if (subscene == NULL) {
            const sulfur_status status = sulfur_scene_own_resource(scene, skin, free);
            if (status != SULFUR_STATUS_SUCCESS) {
                free(skin);
                return status;
            }
        } else {
            if (subscene->skins == NULL) {
                subscene->skins = calloc(child->mesh_count, sizeof(*subscene->skins));
            }
            if (subscene->skins == NULL) {
                free(skin);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            subscene->skins[i - base.mesh] = skin;
        }
        catalog[i].skin = skin;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status attach_subscene(sulfur_scene *scene, uint32_t parent, const sulfur_scene_asset *child,
    double scale, uint32_t scope, struct scene_subscene *subscene)
{
    if (child != NULL && scale == 0.) {
        scale = child->unit_meters / scene->asset.unit_meters;
    }
    if (sulfur_scene_get_definition(scene, parent) == NULL || child == NULL || scene == child->native_scene ||
        (child->node_count != 0 && child->nodes == NULL) || !(scale >= FLT_MIN && scale <= FLT_MAX)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_axes source = child->axes, destination = scene->asset.axes;
    sulfur_mat4d basis = sulfur_transform_scale_f64((sulfur_vec3d){scale, scale, scale});
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (source.right != SULFUR_SCENE_AXIS_UNKNOWN && destination.right != SULFUR_SCENE_AXIS_UNKNOWN) {
        const int from[] = {signed_axis(source.right), signed_axis(source.up), signed_axis(source.front)};
        const int to[] = {signed_axis(destination.right), signed_axis(destination.up), signed_axis(destination.front)};
        status = sulfur_coordinate_axes_transform_f64(from, to, scale, &basis);
    }
    sulfur_scene_node wrapper = sulfur_scene_node_default();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_relative_f32(basis, (sulfur_vec3d){0}, &wrapper.local);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_decompose_trs_f32(wrapper.local, &wrapper.rest.translation,
            &wrapper.rest.rotation, &wrapper.rest.scale);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool native = child->native_scene != NULL;
    const uint32_t count = native ? sulfur_scene_definition_slots(child) : child->node_count;
    if (scene->definition_count >= scene->limits.max_occurrences ||
        count > scene->limits.max_occurrences - scene->definition_count - 1) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_scene_subscene_mapping base = {.definition = scene->definition_count + 1, .mesh = scene->asset.mesh_count,
        .camera = scene->asset.camera_count, .light = scene->asset.light_count};
    status = append_subscene_resources(scene, child, base);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = remap_subscene_skins(scene, child, base, subscene);
    }
    wrapper.id = (uint64_t)scope << 32;
    uint32_t wrapper_id;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(scene,&wrapper,&wrapper_id);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_node *source = native ? sulfur_scene_get_definition(child->native_scene,i) : &child->nodes[i];
        sulfur_scene_node node = source != NULL ? *source : sulfur_scene_node_default();
        if (node.mesh != UINT32_MAX) node.mesh += base.mesh;
        if (node.camera != UINT32_MAX) node.camera += base.camera;
        if (node.light != UINT32_MAX) node.light += base.light;
        node.id |= (uint64_t)scope << 32;
        node.shared_time_sensor_source = false;
        uint32_t def;
        status = sulfur_scene_add_definition(scene,&node,&def);
        if (status == SULFUR_STATUS_SUCCESS && source == NULL) {
            destroy_definition(scene->definitions[def]);
            scene->definitions[def] = NULL;
        }
    }
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (!native) {
            const uint32_t parent = child->nodes[i].parent;
            if (parent != UINT32_MAX) {
                uint32_t edge;
                status = parent < i ? sulfur_scene_add_definition_child(scene, base.definition + parent,
                    base.definition + i, &edge) : SULFUR_STATUS_INVALID_ARGUMENT;
            }
            continue;
        }
        if (sulfur_scene_get_definition(child->native_scene,i) == NULL) continue;
        uint32_t size;
        const uint32_t *children = sulfur_scene_get_definition_children(child->native_scene,i,&size);
        if (size == 0) continue;
        struct scene_definition *definition = scene->definitions[base.definition+i];
        definition->children = malloc((size_t)size*sizeof(*definition->children));
        if (definition->children == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        definition->child_count = definition->child_capacity = size;
        for (uint32_t j = 0; j < size; ++j) {
            definition->children[j] = children[j] == UINT32_MAX ? UINT32_MAX : base.definition+children[j];
            if (children[j] != UINT32_MAX) ++scene->definitions[base.definition+children[j]]->incoming;
        }
    }
    for (uint32_t i = 0; i < child->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (!sulfur_scene_occurrence_exists(child,i) || child->nodes[i].parent != UINT32_MAX) continue;
        const uint32_t definition = native ? occurrence_definition(child,i)->index : i;
        uint32_t edge;
        status = sulfur_scene_add_definition_child(scene,wrapper_id,base.definition+definition,&edge);
    }
    struct scene_definition *inline_node = scene->definitions[parent];
    for (uint32_t i = 0; scene->runtime_hierarchy && status == SULFUR_STATUS_SUCCESS && i < inline_node->child_count; ++i) {
        if (inline_node->children[i] != UINT32_MAX) status = sulfur_scene_remove_definition_child(scene,parent,i);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint32_t edge;
        status = sulfur_scene_add_definition_child(scene,parent,wrapper_id,&edge);
    }
    if (status == SULFUR_STATUS_SUCCESS && subscene != NULL) {
        subscene->base = base;
        subscene->definitions = count;
    }
    return status;
}

static void release_scene_resource(void *resource)
{
    sulfur_scene_destroy(resource);
}

static sulfur_status reserve_subscene(sulfur_scene *scene, uint32_t parent, const sulfur_scene_asset *child,
    struct scene_subscene **out)
{
    struct scene_subscene *subscene = calloc(1, sizeof(*subscene));
    if (subscene == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&subscene->references, 1);
    subscene->source = child;
    subscene->parent = parent;
    subscene->meshes = child->mesh_count;
    subscene->cameras = child->camera_count;
    subscene->lights = child->light_count;
    void *storage;
    const sulfur_status status = append(scene->subscenes, &subscene, sizeof(subscene), scene->subscene_count,
        &scene->subscene_capacity, &storage);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_subscene(subscene);
        return status;
    }
    scene->subscenes = storage;
    ++scene->subscene_count;
    *out = subscene;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_add_subscene(sulfur_scene *scene, uint32_t parent, const sulfur_scene_asset *child,
    double scale, uint32_t scope, void (*release)(void *), void *owner)
{
    if (scene == NULL || child == NULL || scene == child->native_scene ||
        (release == NULL) != (owner == NULL) || (release == NULL && child->native_scene == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_subscene *subscene;
    sulfur_status status = reserve_subscene(scene, parent, child, &subscene);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (release == NULL) {
        if (!retain_scene(child->native_scene)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        subscene->release = release_scene_resource;
        subscene->owner = child->native_scene;
    }
    status = attach_subscene(scene, parent, child, scale, scope, subscene);
    if (status == SULFUR_STATUS_SUCCESS && release != NULL) {
        subscene->release = release;
        subscene->owner = owner;
    }
    return status;
}

sulfur_status sulfur_scene_instance_replace_subscene(sulfur_scene_instance *instance,uint32_t parent,
    const sulfur_scene_asset *child,double scale,void (*release)(void *),void *owner,
    sulfur_scene_subscene_mapping *mapping)
{
    if (instance == NULL || child == NULL || child == instance->asset || mapping == NULL ||
        (release == NULL) != (owner == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene *scene;
    sulfur_status status = stage_hierarchy(instance, &scene);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct scene_subscene *subscene;
    status = reserve_subscene(scene, parent, child, &subscene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = attach_subscene(scene, parent, child, scale, 0, subscene);
    }
    if (status == SULFUR_STATUS_SUCCESS && release == NULL && child->native_scene != NULL) {
        if (!retain_scene(child->native_scene)) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            subscene->release = release_scene_resource;
            subscene->owner = child->native_scene;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = commit_hierarchy(instance, scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (release != NULL) {
            subscene->release = release;
            subscene->owner = owner;
        }
        *mapping = subscene->base;
    }
    sulfur_scene_destroy(scene);
    return status;
}

sulfur_status sulfur_scene_get_subscene(const sulfur_scene_asset *asset, uint32_t parent,
    const sulfur_scene_asset **child, sulfur_scene_subscene_mapping *mapping)
{
    if (asset == NULL || asset->native_scene == NULL || child == NULL || mapping == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene *scene = asset->native_scene;
    if (sulfur_scene_get_definition(scene, parent) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *child = NULL;
    *mapping = (sulfur_scene_subscene_mapping){0};
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene, parent, &count);
    for (uint32_t i = 0; i < scene->subscene_count; ++i) {
        const struct scene_subscene *subscene = scene->subscenes[i];
        if (subscene->parent != parent) {
            continue;
        }
        for (uint32_t j = 0; j < count; ++j) {
            if (children[j] == subscene->base.definition - 1) {
                *child = subscene->source;
                *mapping = subscene->base;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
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

sulfur_status sulfur_scene_set_initial_binding(sulfur_scene *scene, sulfur_scene_bindable_kind kind, uint32_t occurrence)
{
    if (scene == NULL || scene->sealed || (unsigned)kind >= SULFUR_SCENE_BINDABLE_COUNT ||
        (occurrence != UINT32_MAX && !sulfur_scene_occurrence_exists(&scene->asset,occurrence))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scene->asset.initial_bindings[kind] = occurrence == UINT32_MAX ? 0 : occurrence + 1;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_binding sulfur_scene_instance_binding(const sulfur_scene_instance *instance, sulfur_scene_bindable_kind kind)
{
    if (instance != NULL && (unsigned)kind < SULFUR_SCENE_BINDABLE_COUNT) {
        const struct binding_stack *stack = &instance->bindings[kind];
        if (stack->count != 0) return stack->entries[stack->count - 1];
    }
    return (sulfur_scene_binding){UINT32_MAX,0};
}

sulfur_status sulfur_scene_instance_bind(sulfur_scene_instance *instance, sulfur_scene_bindable_kind kind,
    uint32_t occurrence, bool bind, double time)
{
    if (instance == NULL || (unsigned)kind >= SULFUR_SCENE_BINDABLE_COUNT || !isfinite(time) ||
        !sulfur_scene_occurrence_exists(instance->asset,occurrence)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct binding_stack *stack = &instance->bindings[kind];
    uint32_t entry = 0;
    while (entry < stack->count && stack->entries[entry].occurrence != occurrence) ++entry;
    if (bind && entry < stack->count && entry == stack->count - 1) return SULFUR_STATUS_SUCCESS;
    uint32_t previous = UINT32_MAX, next = UINT32_MAX;
    if (kind == SULFUR_SCENE_BIND_VIEWPOINT) {
        previous = stack->count != 0 ? stack->entries[stack->count-1].occurrence : UINT32_MAX;
        next = bind ? occurrence : previous != occurrence ? previous :
            stack->count > 1 ? stack->entries[stack->count-2].occurrence : UINT32_MAX;
        if (previous != next && next != UINT32_MAX && instance->nodes[next].navigation_child != UINT32_MAX) {
            struct binding_stack *navigation = &instance->bindings[SULFUR_SCENE_BIND_NAVIGATION];
            void *entries;
            const sulfur_status status = reserve(navigation->entries,sizeof(*navigation->entries),
                navigation->count+1,&navigation->capacity,&entries);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            navigation->entries = entries;
        }
    }
    if (entry < stack->count) {
        --stack->count;
        memmove(stack->entries + entry,stack->entries + entry + 1,(stack->count-entry)*sizeof(*stack->entries));
        if (!bind && entry == stack->count && stack->count != 0) stack->entries[stack->count-1].time = time;
    } else if (bind) {
        void *entries;
        const sulfur_status status = reserve(stack->entries,sizeof(*stack->entries),stack->count + 1,&stack->capacity,&entries);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        stack->entries = entries;
    }
    if (bind) stack->entries[stack->count++] = (sulfur_scene_binding){occurrence,time};
    if (previous != next) {
        const uint32_t old_navigation = previous != UINT32_MAX ? instance->nodes[previous].navigation_child : UINT32_MAX;
        const uint32_t new_navigation = next != UINT32_MAX ? instance->nodes[next].navigation_child : UINT32_MAX;
        if (old_navigation != UINT32_MAX) {
            const sulfur_status status = sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_NAVIGATION,
                old_navigation,false,time);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (new_navigation != UINT32_MAX) {
            return sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_NAVIGATION,new_navigation,true,time);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}


sulfur_status sulfur_scene_instance_get_world_rotation(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_quatd *rotation)
{
    if (rotation == NULL || !valid_node(instance,occurrence)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec3d forward = {0,0,-1}, up = {0,1,0};
    sulfur_quatd orientation = {0,0,0,1};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint32_t i = occurrence;
    for (; i != UINT32_MAX; i = instance->nodes[i].parent) {
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        const struct definition_state *changes = definition_state(instance,i);
        const bool overridden = (instance->overrides != NULL && (instance->overrides[i] & OVERRIDE_LOCAL)) ||
            (changes != NULL && (changes->overrides & OVERRIDE_LOCAL));
        const sulfur_scene_placement *placement = effective_placement(instance,i);
        const bool absolute_frame = placement->frame != NULL ||
            (instance->spatial != NULL && instance->spatial[i].world_authority != NULL);
        sulfur_quatd local;
        if (node->separate_rotation && !overridden && !absolute_frame) {
            const sulfur_quatf rotation = node->rest.rotation;
            local = (sulfur_quatd){rotation.x,rotation.y,rotation.z,rotation.w};
        } else {
            sulfur_mat4d matrix;
            status = absolute_frame ? sulfur_scene_instance_get_world_f64(instance,i,&matrix,NULL) :
                sulfur_scene_instance_get_local_f64(instance,i,&matrix);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            status = sulfur_transform_view_rotation_f64(sulfur_transform_direction_f64(matrix,forward),
                sulfur_transform_direction_f64(matrix,up),&local);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        orientation = sulfur_quatd_multiply(local,orientation);
        if (absolute_frame) break;
    }
    if (i == UINT32_MAX) {
        const sulfur_mat4d root = presented_root(instance);
        sulfur_quatd rotation;
        sulfur_vec3d root_forward = forward, root_up = up;
        if (instance->convert_convention) {
            status = sulfur_quatd_rotate_vec3(orientation,forward,&root_forward);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_rotate_vec3(orientation,up,&root_up);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        status = sulfur_transform_view_rotation_f64(sulfur_transform_direction_f64(root,root_forward),
            sulfur_transform_direction_f64(root,root_up),&rotation);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        orientation = instance->convert_convention ? rotation : sulfur_quatd_multiply(rotation,orientation);
    }
    return sulfur_quatd_normalize(orientation,rotation);
}

sulfur_status sulfur_scene_instance_background(const sulfur_scene_instance *instance, sulfur_scene_environment *background)
{
    if (instance == NULL || background == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *background = (sulfur_scene_environment){0};
    const uint32_t active = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_BACKGROUND).occurrence;
    if (!valid_node(instance,active)) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_environment *source = instance->asset->nodes[active].background;
    if (source == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_quatd orientation;
    sulfur_status status = sulfur_scene_instance_get_world_rotation(instance,active,&orientation);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mat3d axes;
    status = sulfur_quatd_to_mat3(orientation,&axes);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *background = *source;
    const struct definition_state *edit = definition_state(instance,active);
    if (edit != NULL && edit->has_background_transparency) background->settings.background_transparency = edit->background_transparency;
    if (edit != NULL && edit->background != NULL && edit->background->revision != 0) {
        background->source = &edit->background->source;
        background->source_revision = edit->background->revision;
    }
    sulfur_mat3f rotation;
    for (unsigned i = 0; i < 9; ++i) rotation.m[i] = (float)axes.m[i];
    background->settings.orientation = sulfur_mat3f_multiply(source->settings.orientation,sulfur_mat3f_transpose(rotation));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_fog(const sulfur_scene_instance *instance, uint32_t recipient,
    const sulfur_fog **fog, sulfur_mat4d *world_to_fog)
{
    if (instance == NULL || (recipient != UINT32_MAX && !valid_node(instance,recipient)) ||
        fog == NULL || world_to_fog == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *fog = NULL;
    uint32_t occurrence = UINT32_MAX;
    for (uint32_t scope = recipient; scope != UINT32_MAX; scope = instance->nodes[scope].parent) {
        const uint32_t local = instance->nodes[scope].fog_child;
        if (local != UINT32_MAX && instance->nodes[local].resolved_visible) {
            occurrence = local;
            break;
        }
    }
    if (occurrence == UINT32_MAX && instance->root_local_fog != UINT32_MAX &&
        instance->nodes[instance->root_local_fog].resolved_visible) occurrence = instance->root_local_fog;
    if (occurrence == UINT32_MAX) occurrence = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_FOG).occurrence;
    if (!valid_node(instance,occurrence)) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_node *node = &instance->asset->nodes[occurrence];
    const struct definition_state *edit = definition_state(instance,occurrence);
    const sulfur_fog *effective = edit != NULL && edit->has_fog ? &edit->fog : &node->fog;
    if (!node->has_fog || !effective->enabled || effective->visibility_range <= 0) return SULFUR_STATUS_SUCCESS;
    sulfur_mat4d world;
    sulfur_status status = sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_inverse_f64(world,world_to_fog);
    if (status == SULFUR_STATUS_SUCCESS) *fog = effective;
    return status;
}

sulfur_status sulfur_scene_camera_validate(const sulfur_scene_camera *camera)
{
    if (camera == NULL || !isfinite(camera->aspect) || camera->aspect < 0.f ||
        !isfinite(camera->near_plane) || !(camera->far_plane > camera->near_plane) ||
        !isfinite(camera->forward.x) || !isfinite(camera->forward.y) || !isfinite(camera->forward.z) ||
        !isfinite(camera->up.x) || !isfinite(camera->up.y) || !isfinite(camera->up.z) ||
        !isfinite(camera->orthographic_center.x) || !isfinite(camera->orthographic_center.y) ||
        !isfinite(camera->center_of_rotation.x) || !isfinite(camera->center_of_rotation.y) ||
        !isfinite(camera->center_of_rotation.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (camera->orthographic) {
        if (camera->near_plane < 0.f || !isfinite(camera->far_plane) ||
            !isfinite(camera->orthographic_size.x) || !isfinite(camera->orthographic_size.y) ||
            !(camera->orthographic_size.x >= 0.f) || !(camera->orthographic_size.y > 0.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (!(camera->near_plane > 0.f) ||
        !(camera->vertical_fov > 0.f && camera->vertical_fov < SULFUR_MATH_PI_F32)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (camera->has_navigation) {
        const sulfur_scene_navigation *navigation = &camera->navigation;
        if (!isfinite(navigation->speed) || navigation->speed < 0.0 ||
            !isfinite(navigation->visibility_limit) || navigation->visibility_limit < 0.0 ||
            !isfinite(navigation->transition_time) || navigation->transition_time < 0.0 ||
            !isfinite(navigation->radius) || navigation->radius < 0.0 ||
            !isfinite(navigation->eye_height) || navigation->eye_height < 0.0 ||
            !isfinite(navigation->step_height) || navigation->step_height < 0.0 ||
            navigation->mode_count > SULFUR_SCENE_NAV_MODE_COUNT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_camera_edit(sulfur_scene_instance *instance, const sulfur_scene_camera *value,
    sulfur_scene_camera ***table, uint32_t index, uint32_t count)
{
    if (value != NULL) {
        const sulfur_status status = sulfur_scene_camera_validate(value);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (*table == NULL) {
            *table = calloc(count, sizeof(**table));
            if (*table == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        sulfur_scene_camera **entry = &(*table)[index];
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
    ++instance->revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_camera(const sulfur_scene_instance *instance, uint32_t camera,
    const sulfur_scene_camera **value)
{
    if (instance == NULL || value == NULL || camera >= instance->asset->camera_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_camera *edited = instance->cameras != NULL ? instance->cameras[camera] : NULL;
    *value = edited != NULL ? edited : &instance->asset->cameras[camera];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_camera(sulfur_scene_instance *instance, uint32_t camera,
    const sulfur_scene_camera *value)
{
    if (instance == NULL || camera >= instance->asset->camera_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return set_camera_edit(instance, value, &instance->cameras, camera, instance->asset->camera_count);
}

sulfur_status sulfur_scene_instance_get_occurrence_camera(const sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_camera **value)
{
    uint32_t camera;
    if (value == NULL || sulfur_scene_instance_get_associations(instance, occurrence, NULL, &camera, NULL) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = NULL;
    if (camera == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    if (instance->occurrence_cameras != NULL && instance->occurrence_cameras[occurrence] != NULL) {
        *value = instance->occurrence_cameras[occurrence];
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_scene_instance_get_camera(instance, camera, value);
}

sulfur_status sulfur_scene_instance_set_occurrence_camera(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_camera *value)
{
    uint32_t camera;
    if (sulfur_scene_instance_get_associations(instance, occurrence, NULL, &camera, NULL) != SULFUR_STATUS_SUCCESS ||
        camera == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return set_camera_edit(instance, value, &instance->occurrence_cameras, occurrence, instance->asset->node_count);
}

static const sulfur_scene_camera *camera_resource(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    const sulfur_scene_camera *camera = NULL;
    return sulfur_scene_instance_get_occurrence_camera(instance, occurrence, &camera) == SULFUR_STATUS_SUCCESS ?
        camera : NULL;
}

static sulfur_status camera_authored(const sulfur_scene_instance *instance, uint32_t occurrence, float aspect,
    sulfur_scene_camera_pose *pose)
{
    const sulfur_scene_camera *camera = camera_resource(instance,occurrence);
    if (camera == NULL || !(isfinite(aspect) && aspect > 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mat4d world;
    sulfur_status status = sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_vec3f f = camera->forward, u = camera->up;
    const sulfur_vec3d forward = f.x == 0 && f.y == 0 && f.z == 0 ? (sulfur_vec3d){0,0,-1} : (sulfur_vec3d){f.x,f.y,f.z};
    const sulfur_vec3d up = u.x == 0 && u.y == 0 && u.z == 0 ? (sulfur_vec3d){0,1,0} : (sulfur_vec3d){u.x,u.y,u.z};
    sulfur_scene_camera_pose value = {.origin = {world.m[3],world.m[7],world.m[11]},
        .pivot = camera->center_of_rotation, .vertical_fov = camera->vertical_fov,
        .orthographic = camera->orthographic, .near_plane = camera->near_plane, .far_plane = camera->far_plane,
        .aspect = camera->aspect, .orthographic_flip_x = camera->orthographic_flip_x,
        .orthographic_flip_y = camera->orthographic_flip_y};
    const double unit_scale = instance->unit_meters > 0 ? authored_units(instance->asset) / instance->unit_meters : 1;
    const double near_plane = camera->near_plane * unit_scale, far_plane = camera->far_plane * unit_scale;
    if ((isfinite(camera->near_plane) && fabs(near_plane) > FLT_MAX) ||
        (isfinite(camera->far_plane) && fabs(far_plane) > FLT_MAX)) return SULFUR_STATUS_INVALID_RANGE;
    value.near_plane = (float)near_plane;
    value.far_plane = (float)far_plane;
    const struct definition_state *edit = definition_state(instance,occurrence);
    uint32_t camera_id = UINT32_MAX;
    const bool camera_overridden =
        (instance->occurrence_cameras != NULL && instance->occurrence_cameras[occurrence] != NULL) ||
        (sulfur_scene_instance_get_associations(instance, occurrence, NULL, &camera_id, NULL) == SULFUR_STATUS_SUCCESS &&
         camera_id < instance->asset->camera_count && instance->cameras != NULL && instance->cameras[camera_id] != NULL);
    if (edit != NULL && edit->has_camera_fov && !camera_overridden) value.vertical_fov = edit->camera_fov;
    if (camera->ignore_scale) {
        sulfur_quatd world_rotation, basis;
        status = sulfur_scene_instance_get_world_rotation(instance,occurrence,&world_rotation);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_view_rotation_f64(forward,up,&basis);
        if (status == SULFUR_STATUS_SUCCESS) value.orientation = sulfur_quatd_multiply(world_rotation,basis);
    } else {
        status = sulfur_transform_view_rotation_f64(sulfur_transform_direction_f64(world,forward),sulfur_transform_direction_f64(world,up),
            &value.orientation);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (instance->nodes[occurrence].parent != UINT32_MAX) {
        sulfur_mat4d parent;
        status = sulfur_scene_instance_get_world_f64(instance,instance->nodes[occurrence].parent,&parent,NULL);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        status = sulfur_transform_point_f64(parent,value.pivot,&value.pivot);
    } else {
        status = sulfur_transform_point_f64(presented_root(instance),value.pivot,&value.pivot);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (camera->orthographic) {
        const double sx = camera->ignore_scale ? unit_scale : sulfur_vec3d_length(
            sulfur_transform_direction_f64(world,sulfur_vec3d_cross(forward,up)));
        const double sy = camera->ignore_scale ? unit_scale : sulfur_vec3d_length(sulfur_transform_direction_f64(world,up));
        const float h = camera->orthographic_size.y, w = camera->orthographic_size.x;
        value.orthographic_size = (sulfur_vec2f){w > 0 ? (float)(w*sx) :
            (float)(h*sy)*(camera->aspect > 0 ? camera->aspect : aspect), (float)(h*sy)};
        value.orthographic_center = (sulfur_vec2f){(float)(camera->orthographic_center.x*sx),
            (float)(camera->orthographic_center.y*sy)};
    } else if (camera->minimum_fov && aspect < 1) {
        value.vertical_fov = (float)(2*atan(tan(.5*camera->vertical_fov)/aspect));
    }
    *pose = value;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d camera_corner(sulfur_aabbd bounds, unsigned corner)
{
    return (sulfur_vec3d){corner & 1 ? bounds.max.x : bounds.min.x,
        corner & 2 ? bounds.max.y : bounds.min.y, corner & 4 ? bounds.max.z : bounds.min.z};
}

static void camera_depth(sulfur_scene_camera_pose *pose, sulfur_aabbd bounds, bool automatic_near, bool automatic_far)
{
    sulfur_vec3d forward;
    if (sulfur_quatd_rotate_vec3(pose->orientation,(sulfur_vec3d){0,0,-1},&forward) != SULFUR_STATUS_SUCCESS) return;
    double nearest = DBL_MAX, farthest = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const double depth = sulfur_vec3d_dot(sulfur_vec3d_sub(camera_corner(bounds,i),pose->origin),forward);
        nearest = fmin(nearest,depth);
        farthest = fmax(farthest,depth);
    }
    if (farthest > 0 && farthest < FLT_MAX/2) {
        if (automatic_far) pose->far_plane = (float)fmax(pose->near_plane * 2, farthest * 1.2 + .01);
        if (automatic_near) pose->near_plane = (float)fmax(pose->far_plane * 1e-6,
            fmin(pose->far_plane * .5, nearest > 0 ? nearest * .5 : pose->near_plane));
    }
}

sulfur_status sulfur_scene_camera_frame(sulfur_scene_camera_pose *pose, sulfur_aabbd bounds, float aspect)
{
    if (pose == NULL || !(isfinite(aspect) && aspect > 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec3d extent = sulfur_vec3d_sub(bounds.max,bounds.min);
    const double diagonal = sulfur_vec3d_length(extent);
    if (!(extent.x >= 0 && extent.y >= 0 && extent.z >= 0 && isfinite(diagonal) && diagonal < FLT_MAX/16)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_vec3d center = sulfur_vec3d_add(bounds.min,sulfur_vec3d_scale(extent,.5));
    sulfur_vec3d forward, up;
    if (sulfur_quatd_rotate_vec3(pose->orientation,(sulfur_vec3d){0,0,-1},&forward) != SULFUR_STATUS_SUCCESS ||
        sulfur_quatd_rotate_vec3(pose->orientation,(sulfur_vec3d){0,1,0},&up) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec3d toward = sulfur_vec3d_sub(center,pose->origin);
    sulfur_quatd orientation;
    if (sulfur_transform_view_rotation_f64(toward,up,&orientation) != SULFUR_STATUS_SUCCESS) orientation = pose->orientation;
    const sulfur_quatd inverse = sulfur_quatd_conjugate(orientation);
    const double vertical = tan(.5*pose->vertical_fov);
    if (!pose->orthographic && !(isfinite(vertical) && vertical > 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    double width = 0, height = 0, distance = fmax(.01,diagonal*.02);
    for (unsigned i = 0; i < 8; ++i) {
        sulfur_vec3d p;
        const sulfur_status status = sulfur_quatd_rotate_vec3(inverse,sulfur_vec3d_sub(camera_corner(bounds,i),center),&p);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        width = fmax(width,fabs(p.x));
        height = fmax(height,fabs(p.y));
        distance = fmax(distance,p.z + (pose->orthographic ? fmax(.01,diagonal*.1) :
            1.05*fmax(fabs(p.x)/(vertical*aspect),fabs(p.y)/vertical)));
    }
    if (!isfinite(distance) || distance >= FLT_MAX/4) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_scene_camera_pose value = *pose;
    value.pivot = center;
    value.orientation = orientation;
    const sulfur_status status = sulfur_quatd_rotate_vec3(orientation,(sulfur_vec3d){0,0,distance},&forward);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    value.origin = sulfur_vec3d_add(center,forward);
    if (value.orthographic) {
        value.orthographic_center = (sulfur_vec2f){0};
        value.orthographic_size = (sulfur_vec2f){(float)fmax(.01,2.1*width),(float)fmax(.01,2.1*height)};
    }
    camera_depth(&value,bounds,true,true);
    *pose = value;
    return SULFUR_STATUS_SUCCESS;
}

static struct camera_offset *camera_offset(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    for (uint32_t i = 0; i < instance->camera_offset_count; ++i) {
        if (instance->camera_offsets[i].occurrence == occurrence) return &instance->camera_offsets[i];
    }
    return NULL;
}

sulfur_status sulfur_scene_instance_camera_pose(const sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, sulfur_scene_camera_pose *pose)
{
    if (pose == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene_camera_pose value;
    sulfur_status status = camera_authored(instance,occurrence,aspect,&value);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_scene_camera *camera = camera_resource(instance,occurrence);
    const struct camera_offset *offset = camera_offset(instance,occurrence);
    if (offset != NULL) {
        sulfur_vec3d displacement, pivot;
        status = sulfur_quatd_rotate_vec3(value.orientation,offset->displacement,&displacement);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_rotate_vec3(value.orientation,offset->pivot,&pivot);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        value.origin = sulfur_vec3d_add(value.origin,displacement);
        value.pivot = sulfur_vec3d_add(value.pivot,pivot);
        value.orientation = sulfur_quatd_multiply(value.orientation,offset->rotation);
        value.orthographic_center.x += offset->center_offset.x;
        value.orthographic_center.y += offset->center_offset.y;
        value.orthographic_size.x *= offset->size_scale.x;
        value.orthographic_size.y *= offset->size_scale.y;
        value.near_plane = offset->near_plane;
        value.far_plane = offset->far_plane;
    }
    if (camera->automatic_near || camera->automatic_far || (offset == NULL && camera->frame_on_bind)) {
        sulfur_aabbd bounds;
        bool found;
        status = sulfur_scene_instance_visible_bounds(instance,&bounds,&found);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (found && offset == NULL && camera->frame_on_bind) status = sulfur_scene_camera_frame(&value,bounds,aspect);
        else if (found) camera_depth(&value,bounds,camera->automatic_near,camera->automatic_far);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (camera->automatic_far) {
        const double limit = sulfur_scene_instance_navigation(instance,occurrence).visibility_limit;
        if (limit > 0) {
            value.far_plane = (float)fmin(value.far_plane,limit);
            if (value.near_plane >= value.far_plane) {
                if (camera->automatic_near) value.near_plane = value.far_plane*.5f;
                else value.far_plane = nextafterf(value.near_plane,FLT_MAX);
            }
        }
    }
    *pose = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_set_camera_pose(sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, const sulfur_scene_camera_pose *pose)
{
    if (instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene_camera_pose authored;
    sulfur_status status = camera_authored(instance,occurrence,aspect,&authored);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    struct camera_offset *offset = camera_offset(instance,occurrence);
    if (pose == NULL) {
        if (offset != NULL) *offset = instance->camera_offsets[--instance->camera_offset_count];
        instance->camera_animation.active = false;
        return SULFUR_STATUS_SUCCESS;
    }
    if (!(isfinite(pose->origin.x) && isfinite(pose->origin.y) && isfinite(pose->origin.z) &&
        isfinite(pose->pivot.x) && isfinite(pose->pivot.y) && isfinite(pose->pivot.z) &&
        (authored.orthographic ? pose->near_plane >= 0 && isfinite(pose->far_plane) : pose->near_plane > 0) &&
        pose->far_plane > pose->near_plane) ||
        (authored.orthographic && !(pose->orthographic_size.x > 0 && pose->orthographic_size.y > 0 &&
          isfinite(pose->orthographic_size.x) && isfinite(pose->orthographic_size.y) &&
          isfinite(pose->orthographic_center.x) && isfinite(pose->orthographic_center.y)))) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_quatd inverse = sulfur_quatd_conjugate(authored.orientation);
    struct camera_offset value = {.occurrence = occurrence, .size_scale = {1,1}, .near_plane = pose->near_plane,
        .far_plane = pose->far_plane};
    status = sulfur_quatd_rotate_vec3(inverse,sulfur_vec3d_sub(pose->origin,authored.origin),&value.displacement);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatd_rotate_vec3(inverse,sulfur_vec3d_sub(pose->pivot,authored.pivot),&value.pivot);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_normalize(sulfur_quatd_multiply(inverse,pose->orientation),&value.rotation);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (authored.orthographic) {
        value.size_scale = (sulfur_vec2f){pose->orthographic_size.x/authored.orthographic_size.x,
            pose->orthographic_size.y/authored.orthographic_size.y};
        value.center_offset = (sulfur_vec2f){pose->orthographic_center.x-authored.orthographic_center.x,
            pose->orthographic_center.y-authored.orthographic_center.y};
    }
    if (offset == NULL) {
        void *storage;
        status = reserve(instance->camera_offsets,sizeof(*instance->camera_offsets),instance->camera_offset_count + 1,
            &instance->camera_offset_capacity,&storage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        instance->camera_offsets = storage;
        offset = &instance->camera_offsets[instance->camera_offset_count++];
    }
    *offset = value;
    instance->camera_animation.active = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_bind_viewpoint(sulfur_scene_instance *instance, uint32_t occurrence, float aspect,
    sulfur_scene_camera_transition transition, double time, double duration)
{
    const sulfur_scene_camera *camera = camera_resource(instance,occurrence);
    if (camera == NULL || !isfinite(time) || !isfinite(duration) || duration < 0 ||
        (unsigned)transition > SULFUR_SCENE_CAMERA_SMOOTH) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_scene_instance_update(instance);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_scene_binding active = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_VIEWPOINT);
    if (active.occurrence == occurrence) return SULFUR_STATUS_SUCCESS;
    sulfur_scene_camera_pose from, to;
    const bool previous = active.occurrence != UINT32_MAX;
    if (previous) status = sulfur_scene_instance_camera_pose(instance,active.occurrence,aspect,&from);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    bool retain = camera->retain_camera_offset;
    for (uint32_t parent = instance->nodes[occurrence].parent; !retain && parent != UINT32_MAX;
        parent = instance->nodes[parent].parent) {
        const sulfur_scene_node *group = &instance->asset->nodes[parent];
        retain = group->viewpoint_group && group->group_retain_camera_offset;
    }
    if (!retain) {
        status = sulfur_scene_instance_set_camera_pose(instance,occurrence,aspect,NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_camera_pose(instance,occurrence,aspect,&to);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (previous && camera->keep_camera_pose) {
        to.origin = from.origin;
        to.orientation = from.orientation;
        status = sulfur_scene_instance_set_camera_pose(instance,occurrence,aspect,&to);
    } else if (previous && transition != SULFUR_SCENE_CAMERA_TELEPORT && duration > 0) {
        sulfur_scene_camera_pose initial = to;
        initial.origin = from.origin;
        initial.orientation = from.orientation;
        initial.pivot = from.pivot;
        status = sulfur_scene_instance_set_camera_pose(instance,occurrence,aspect,&initial);
        if (status == SULFUR_STATUS_SUCCESS) {
            instance->camera_animation = (struct camera_animation){from,to,occurrence,time,duration,
                true,transition == SULFUR_SCENE_CAMERA_SMOOTH};
        }
    } else {
        instance->camera_animation.active = false;
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_VIEWPOINT,occurrence,true,time) : status;
}

sulfur_status sulfur_scene_instance_advance_camera(sulfur_scene_instance *instance, float aspect, double time, bool *active)
{
    if (instance == NULL || !isfinite(time) || active == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const struct camera_animation motion = instance->camera_animation;
    *active = motion.active;
    if (!motion.active) return SULFUR_STATUS_SUCCESS;
    double t = fmax(0,fmin(1,(time-motion.start)/motion.duration));
    *active = t < 1;
    if (motion.smooth) t = t*t*(3-2*t);
    sulfur_scene_camera_pose pose = motion.to;
    pose.origin = sulfur_vec3d_add(motion.from.origin,sulfur_vec3d_scale(sulfur_vec3d_sub(pose.origin,motion.from.origin),t));
    pose.pivot = sulfur_vec3d_add(motion.from.pivot,sulfur_vec3d_scale(sulfur_vec3d_sub(pose.pivot,motion.from.pivot),t));
    sulfur_status status = sulfur_quatd_slerp(motion.from.orientation,motion.to.orientation,t,&pose.orientation);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_camera_pose(instance,motion.occurrence,aspect,&pose);
    if (status == SULFUR_STATUS_SUCCESS && *active) instance->camera_animation = motion;
    return status;
}

bool sulfur_scene_instance_viewpoint_available(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_vec3d viewer)
{
    if (camera_resource(instance,occurrence) == NULL) return false;
    for (uint32_t parent = instance->nodes[occurrence].parent; parent != UINT32_MAX; parent = instance->nodes[parent].parent) {
        const sulfur_scene_node *group = &instance->asset->nodes[parent];
        if (!group->viewpoint_group) continue;
        if (!group->group_displayed) return false;
        const sulfur_vec3f size = group->group_size, center = group->group_center;
        if (size.x == 0 && size.y == 0 && size.z == 0) continue;
        sulfur_mat4d world, inverse;
        sulfur_vec3d local;
        if (sulfur_scene_instance_get_world_f64(instance,parent,&world,NULL) != SULFUR_STATUS_SUCCESS ||
            sulfur_transform_inverse_f64(world,&inverse) != SULFUR_STATUS_SUCCESS ||
            sulfur_transform_point_f64(inverse,viewer,&local) != SULFUR_STATUS_SUCCESS ||
            fabs(local.x-center.x) > .5*size.x || fabs(local.y-center.y) > .5*size.y || fabs(local.z-center.z) > .5*size.z) return false;
    }
    return true;
}

sulfur_scene_navigation sulfur_scene_navigation_default(void)
{
    return (sulfur_scene_navigation){.modes = {SULFUR_SCENE_NAV_EXAMINE,SULFUR_SCENE_NAV_ANY},
        .mode_count = 2, .speed = 1, .radius = .25, .eye_height = 1.6, .step_height = .75,
        .transition_time = 1, .up = {0,1,0}, .transition = SULFUR_SCENE_CAMERA_LINEAR, .headlight = true};
}

bool sulfur_scene_navigation_allows(const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode)
{
    if (navigation == NULL || (unsigned)mode >= SULFUR_SCENE_NAV_ANY ||
        navigation->mode_count > SULFUR_SCENE_NAV_MODE_COUNT) return false;
    for (uint32_t i = 0; i < navigation->mode_count; ++i) {
        if (navigation->modes[i] == mode || navigation->modes[i] == SULFUR_SCENE_NAV_ANY) return true;
    }
    return false;
}

sulfur_scene_navigation sulfur_scene_instance_navigation(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    const sulfur_scene_camera *camera = camera_resource(instance,occurrence);
    sulfur_scene_navigation navigation = sulfur_scene_navigation_default();
    if (instance == NULL) return navigation;
    const uint32_t active_view = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (camera != NULL && camera->has_navigation &&
        (active_view != occurrence || instance->nodes[occurrence].navigation_child == UINT32_MAX)) {
        navigation = camera->navigation;
    } else {
        const struct binding_stack *stack = &instance->bindings[SULFUR_SCENE_BIND_NAVIGATION];
        for (uint32_t i = stack->count; i > 0; --i) {
            const uint32_t bound = stack->entries[i-1].occurrence;
            const uint32_t parent = instance->nodes[bound].parent;
            if (camera != NULL && active_view != occurrence && parent != UINT32_MAX &&
                instance->nodes[parent].navigation_child == bound) continue;
            const struct definition_state *edit = definition_state(instance,bound);
            if (instance->asset->nodes[bound].has_navigation) {
                navigation = edit != NULL && edit->has_navigation ? edit->navigation : instance->asset->nodes[bound].navigation;
            }
            break;
        }
    }
    if (camera != NULL) {
        sulfur_mat4d basis = presented_root(instance);
        const uint32_t parent = instance->nodes[occurrence].parent;
        if (parent != UINT32_MAX && sulfur_scene_instance_get_world_f64(instance,parent,&basis,NULL) != SULFUR_STATUS_SUCCESS) {
            return navigation;
        }
        const sulfur_vec3d vertical = sulfur_transform_direction_f64(basis,(sulfur_vec3d){0,1,0});
        const double scale = sulfur_vec3d_length(vertical);
        if (isfinite(scale) && scale > 0) {
            navigation.up = sulfur_vec3d_scale(vertical,1/scale);
            navigation.speed *= scale;
            navigation.radius *= scale;
            navigation.eye_height *= scale;
            navigation.step_height *= scale;
            navigation.visibility_limit *= scale;
        }
    }
    return navigation;
}

sulfur_status sulfur_scene_instance_evaluate_camera_at(sulfur_scene_instance *instance,
    const sulfur_scene_camera_pose *pose,double time)
{
    if (instance == NULL || pose == NULL || !isfinite(time) || !isfinite(pose->origin.x) ||
        !isfinite(pose->origin.y) || !isfinite(pose->origin.z)) return SULFUR_STATUS_INVALID_ARGUMENT;
    instance->evaluated_camera = *pose;
    instance->has_evaluated_camera = true;
    for (uint32_t i = 0; i < instance->asset->node_count; ++i) {
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        if (node->billboard || node->lod) dirty(instance,i);
    }
    return sulfur_scene_instance_update_at(instance,time);
}

sulfur_status sulfur_scene_instance_evaluate_camera(sulfur_scene_instance *instance,const sulfur_scene_camera_pose *pose)
{
    return sulfur_scene_instance_evaluate_camera_at(instance,pose,0);
}

sulfur_status sulfur_scene_instance_set_collision_enabled(sulfur_scene_instance *instance, uint32_t definition, bool enabled)
{
    struct definition_state *edit;
    const sulfur_status status = get_mutable_definition(instance,definition,&edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        edit->has_collision_enabled = true;
        edit->collision_enabled = enabled;
    }
    return status;
}

static bool collision_candidate(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    bool proxy = false;
    for (uint32_t i = occurrence; i != UINT32_MAX; i = instance->nodes[i].parent) {
        const sulfur_scene_node *node = &instance->asset->nodes[i];
        const struct definition_state *edit = definition_state(instance,i);
        const bool enabled = edit != NULL && edit->has_collision_enabled ? edit->collision_enabled : !node->collision_disabled;
        if (!enabled || !effective_visibility(instance,i)) return false;
        const uint32_t parent = instance->nodes[i].parent;
        if (parent != UINT32_MAX) {
            const sulfur_scene_node *group = &instance->asset->nodes[parent];
            if (group->lod && instance->nodes[i].lod_child != instance->nodes[parent].lod_level) return false;
            if (group->switch_node) {
                const struct definition_state *choice = definition_state(instance,parent);
                const int32_t selected = choice != NULL && choice->has_switch ? choice->switch_choice : group->switch_choice;
                if (selected < 0 || instance->nodes[i].lod_child != (uint32_t)selected) return false;
            }
        }
        if (node->collision_proxy) proxy = true;
        if (node->collision_has_proxy) {
            if (!proxy) return false;
            proxy = false;
        }
    }
    return true;
}

sulfur_status sulfur_scene_instance_get_definition_state(const sulfur_scene_instance *instance, uint32_t definition,
    sulfur_scene_definition_state *state)
{
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,
        definition);
    if (node == NULL || state == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct definition_state *edit = instance->definitions != NULL ? instance->definitions[definition] : NULL;
    const bool visible_overridden = edit != NULL && (edit->overrides & OVERRIDE_VISIBILITY) != 0U;
    *state = (sulfur_scene_definition_state){
        .visible = visible_overridden ? edit->visible : instance->asset->native_scene->definitions[definition]->node.visible,
        .visible_overridden = visible_overridden,
        .switch_node = node->switch_node,
        .switch_choice = edit != NULL && edit->has_switch ? edit->switch_choice : node->switch_choice,
        .switch_overridden = edit != NULL && edit->has_switch,
        .collision_enabled = edit != NULL && edit->has_collision_enabled ? edit->collision_enabled : !node->collision_disabled,
        .collision_overridden = edit != NULL && edit->has_collision_enabled,
        .billboard = node->billboard,
        .billboard_axis = edit != NULL && edit->has_billboard_axis ? edit->billboard_axis : node->billboard_axis,
        .billboard_axis_overridden = edit != NULL && edit->has_billboard_axis,
        .camera_fov_overridden = edit != NULL && edit->has_camera_fov,
        .camera_fov = edit != NULL && edit->has_camera_fov ? edit->camera_fov : 0.0f,
        .navigation_overridden = edit != NULL && edit->has_navigation,
        .fog_overridden = edit != NULL && edit->has_fog,
        .background_transparency_overridden = edit != NULL && edit->has_background_transparency,
        .background_transparency = edit != NULL && edit->has_background_transparency ? edit->background_transparency : 0.0f,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_definition_navigation(const sulfur_scene_instance *instance,
    uint32_t definition, sulfur_scene_navigation *navigation, bool *overridden)
{
    const sulfur_scene_node *node = sulfur_scene_get_definition(instance != NULL ? instance->asset->native_scene : NULL,
        definition);
    if (node == NULL || navigation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct definition_state *edit = instance->definitions != NULL ? instance->definitions[definition] : NULL;
    const bool edited = edit != NULL && edit->has_navigation;
    if (!edited && !node->has_navigation) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *navigation = edited ? edit->navigation : node->navigation;
    if (overridden != NULL) {
        *overridden = edited;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_occurrence_state(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_scene_occurrence_state *state)
{
    if (!valid_node(instance, occurrence) || state == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct definition_state *edit = definition_state(instance, occurrence);
    const sulfur_scene_node *node = &instance->asset->nodes[occurrence];
    const uint32_t parent = instance->nodes[occurrence].parent;
    bool switch_selected = false;
    if (parent != UINT32_MAX && instance->asset->nodes[parent].switch_node) {
        const struct definition_state *choice = definition_state(instance, parent);
        const int32_t selected = choice != NULL && choice->has_switch ? choice->switch_choice :
            instance->asset->nodes[parent].switch_choice;
        switch_selected = selected >= 0 && (uint32_t)selected == instance->nodes[occurrence].lod_child;
    }
    *state = (sulfur_scene_occurrence_state){
        .definition = instance->asset->native_scene != NULL ? occurrence_definition(instance->asset, occurrence)->index :
            UINT32_MAX,
        .visible = effective_visibility(instance, occurrence),
        .visibility_overridden = instance->overrides != NULL && (instance->overrides[occurrence] & OVERRIDE_VISIBILITY) != 0U,
        .hidden = instance->nodes[occurrence].hidden,
        .effective_visible = instance->nodes[occurrence].resolved_visible,
        .cast_shadow = !instance->nodes[occurrence].exclude_from_shadows,
        .collision_enabled = edit != NULL && edit->has_collision_enabled ? edit->collision_enabled : !node->collision_disabled,
        .effective_collision = collision_candidate(instance, occurrence),
        .switch_selected = switch_selected,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d ray_vertex(const sulfur_mesh_asset *mesh, sulfur_mat4d relative, uint32_t index)
{
    const sulfur_vec3f value = mesh->positions[index];
    return sulfur_vec3d_add(sulfur_transform_direction_f64(relative,(sulfur_vec3d){value.x,value.y,value.z}),
        (sulfur_vec3d){relative.m[3],relative.m[7],relative.m[11]});
}

static sulfur_vec3d normal_transform(sulfur_mat4d inverse, sulfur_vec3d normal)
{
    sulfur_vec3d result = {0};
    (void)sulfur_vec3d_normalize((sulfur_vec3d){
        inverse.m[0]*normal.x + inverse.m[4]*normal.y + inverse.m[8]*normal.z,
        inverse.m[1]*normal.x + inverse.m[5]*normal.y + inverse.m[9]*normal.z,
        inverse.m[2]*normal.x + inverse.m[6]*normal.y + inverse.m[10]*normal.z},&result);
    return result;
}

static bool clip_box(sulfur_aabbd box, sulfur_vec3d origin, sulfur_vec3d direction, double *start, double *end)
{
    const double from[] = {origin.x,origin.y,origin.z}, delta[] = {direction.x,direction.y,direction.z};
    const double lower[] = {box.min.x,box.min.y,box.min.z}, upper[] = {box.max.x,box.max.y,box.max.z};
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (delta[axis] == 0) {
            if (from[axis] < lower[axis] || from[axis] > upper[axis]) return false;
        } else {
            const double a = (lower[axis]-from[axis])/delta[axis], b = (upper[axis]-from[axis])/delta[axis];
            *start = fmax(*start,fmin(a,b));
            *end = fmin(*end,fmax(a,b));
            if (*start > *end) return false;
        }
    }
    return true;
}

uint32_t sulfur_scene_instance_parent(const sulfur_scene_instance *instance, uint32_t occurrence)
{
    return valid_node(instance,occurrence) ? instance->nodes[occurrence].parent : UINT32_MAX;
}

static sulfur_status trace_range(const sulfur_scene_instance *instance,sulfur_rayd ray,double maximum_distance,
    uint32_t first,uint32_t end_node,bool navigation,bool cull,sulfur_scene_pick_deform deform,void *user,
    sulfur_scene_pick_hit *hits,size_t capacity,size_t *count)
{
    *count = 0;
    const sulfur_vec3d origin = ray.origin;
    ray.origin = (sulfur_vec3d){0};
    sulfur_vec3f *scratch = NULL;
    uint32_t scratch_count = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = first; i < end_node; ++i) {
        const sulfur_scene_mesh *resource = sulfur_scene_node_mesh(instance,i);
        if (resource == NULL || (navigation ? !collision_candidate(instance,i) :
            !instance->nodes[i].resolved_visible)) continue;
        sulfur_mesh_asset mesh = resource->geometry;
        if (mesh.vertex_count == 0) continue;
        sulfur_mat4d world, inverse;
        if (sulfur_scene_instance_get_world_f64(instance,i,NULL,&world) != SULFUR_STATUS_SUCCESS) continue;
        double start = 0, end = *count == capacity ? hits[*count-1].distance : maximum_distance;
        if (deform != NULL && (resource->skin != NULL || resource->morph_count != 0)) {
            if (mesh.vertex_count > scratch_count) {
                size_t bytes;
                if (__builtin_mul_overflow((size_t)mesh.vertex_count,2*sizeof(*scratch),&bytes)) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
                sulfur_vec3f *buffer = realloc(scratch,bytes);
                if (buffer == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                scratch = buffer;
                scratch_count = mesh.vertex_count;
            }
            status = deform(instance,i,scratch,scratch+scratch_count,mesh.vertex_count,user);
            if (status != SULFUR_STATUS_SUCCESS) break;
            mesh.positions = scratch;
            mesh.normals = scratch+scratch_count;
            sulfur_vec3f a = scratch[0], b = a;
            for (uint32_t k = 1; k < mesh.vertex_count; ++k) {
                const sulfur_vec3f v = scratch[k];
                a = (sulfur_vec3f){fminf(a.x,v.x),fminf(a.y,v.y),fminf(a.z,v.z)};
                b = (sulfur_vec3f){fmaxf(b.x,v.x),fmaxf(b.y,v.y),fmaxf(b.z,v.z)};
            }
            mesh.bounds.box = (sulfur_aabbf){a,b};
        } else {
            sulfur_aabbd bounds;
            if (sulfur_scene_instance_get_bounds(instance,i,&bounds) != SULFUR_STATUS_SUCCESS) continue;
            bounds.min = sulfur_vec3d_sub(bounds.min,origin);
            bounds.max = sulfur_vec3d_sub(bounds.max,origin);
            if (!clip_box(bounds,ray.origin,ray.direction,&start,&end)) continue;
        }
        world.m[3] -= origin.x;
        world.m[7] -= origin.y;
        world.m[11] -= origin.z;
        if (sulfur_transform_inverse_f64(world,&inverse) != SULFUR_STATUS_SUCCESS) continue;
        const sulfur_vec3f a = mesh.bounds.box.min, b = mesh.bounds.box.max;
        const sulfur_vec3d local_origin = {inverse.m[3],inverse.m[7],inverse.m[11]};
        const sulfur_vec3d local_ray = sulfur_transform_direction_f64(inverse,ray.direction);
        if (!clip_box((sulfur_aabbd){{a.x,a.y,a.z},{b.x,b.y,b.z}},local_origin,local_ray,&start,&end)) continue;
        uint32_t definition = UINT32_MAX;
        (void)sulfur_scene_get_occurrence_definition(instance->asset,i,&definition);
        for (uint32_t section = 0; section < mesh.section_count; ++section) {
            const sulfur_mesh_section *part = &mesh.sections[section];
            if (part->topology != SULFUR_MESH_TRIANGLES) continue;
            const sulfur_mesh_material *material = NULL;
            if (cull) (void)sulfur_scene_instance_resolve_material(instance,i,section,NULL,&material);
            const bool double_sided = !part->single_sided && (part->double_sided ||
                (material != NULL && (material->double_sided ||
                    (material->shading == SULFUR_SHADING_PBR && !material->double_sided_explicit && material->pbr.double_sided))));
            for (uint32_t j = 0; j + 2 < part->index_count; j += 3) {
                const uint32_t slot = part->first_index + j;
                if (slot > mesh.index_count || mesh.index_count - slot < 3) break;
                const uint32_t *indices = mesh.indices + slot;
                if (indices[0] >= mesh.vertex_count || indices[1] >= mesh.vertex_count ||
                    indices[2] >= mesh.vertex_count) continue;
                const sulfur_triangled triangle = {ray_vertex(&mesh,world,indices[0]),ray_vertex(&mesh,world,indices[1]),
                    ray_vertex(&mesh,world,indices[2])};
                double distance, u, v;
                if (!sulfur_ray_intersect_triangle_f64(ray,triangle,&distance,&u,&v) || (!cull && distance <= 1e-8) ||
                    distance > (*count == capacity ? hits[*count-1].distance : maximum_distance)) continue;
                sulfur_vec3d normal;
                if (sulfur_vec3d_normalize(sulfur_vec3d_cross(sulfur_vec3d_sub(triangle.v1,triangle.v0),
                    sulfur_vec3d_sub(triangle.v2,triangle.v0)),&normal) != SULFUR_STATUS_SUCCESS) continue;
                const double facing = sulfur_vec3d_dot(ray.direction,normal);
                if (cull && facing >= 0 && !double_sided) continue;
                const double weights[] = {1-u-v,u,v};
                sulfur_scene_pick_hit hit = {.occurrence = i,.definition = definition,.mesh = effective_mesh(instance,i),
                    .section = section,.triangle = j/3,.distance = distance,.normal = normal,
                    .position = sulfur_vec3d_add(origin,sulfur_vec3d_scale(ray.direction,distance)),
                    .barycentric = {weights[0],u,v},.has_texcoord = mesh.texcoords != NULL};
                if (cull && mesh.normals != NULL) {
                    sulfur_vec3d smooth = {0};
                    for (unsigned k = 0; k < 3; ++k) {
                        const sulfur_vec3f n = mesh.normals[indices[k]];
                        smooth = sulfur_vec3d_add(smooth,sulfur_vec3d_scale((sulfur_vec3d){n.x,n.y,n.z},weights[k]));
                    }
                    const sulfur_vec3d transformed = normal_transform(inverse,smooth);
                    if (sulfur_vec3d_dot(transformed,transformed) > 0) hit.normal = transformed;
                    if (sulfur_vec3d_dot(hit.normal,normal) < 0) hit.normal = sulfur_vec3d_scale(hit.normal,-1);
                }
                if (cull && facing > 0) hit.normal = sulfur_vec3d_scale(hit.normal,-1);
                if (hit.has_texcoord) {
                    for (unsigned k = 0; k < 3; ++k) {
                        const sulfur_vec2f uv = mesh.texcoords[indices[k]];
                        hit.texcoord.x += uv.x*weights[k];
                        hit.texcoord.y += uv.y*weights[k];
                    }
                }
                size_t pos = *count;
                while (pos != 0 && distance < hits[pos-1].distance) {
                    if (pos < capacity) hits[pos] = hits[pos-1];
                    --pos;
                }
                if (pos < capacity) {
                    hits[pos] = hit;
                    if (*count < capacity) ++*count;
                }
            }
        }
    }
    free(scratch);
    return status;
}

struct pick_slice {
    sulfur_scene_pick_hit hit;
    sulfur_status status;
    size_t count;
};

struct pick_work {
    const sulfur_scene_instance *instance;
    sulfur_rayd ray;
    double distance;
    struct pick_slice ranges[SULFUR_SCHEDULER_NATIVE_MAX_WORKERS];
};

static void pick_range(void *user,uint64_t first,uint64_t end,uint32_t worker)
{
    struct pick_work *work = user;
    struct pick_slice *slice = &work->ranges[worker];
    slice->status = trace_range(work->instance,work->ray,work->distance,(uint32_t)first,(uint32_t)end,
        false,true,NULL,NULL,&slice->hit,1,&slice->count);
}

static sulfur_status scene_trace(const sulfur_scene_instance *instance,sulfur_rayd ray,double maximum_distance,
    bool navigation,bool cull,sulfur_scene_pick_deform deform,void *user,sulfur_scene_pick_hit *hits,
    size_t capacity,size_t *count)
{
    if (!sulfur_scene_instance_is_evaluated(instance) || !isfinite(maximum_distance) || maximum_distance < 0 ||
        !isfinite(ray.origin.x) || !isfinite(ray.origin.y) || !isfinite(ray.origin.z) ||
        sulfur_vec3d_normalize(ray.direction,&ray.direction) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t nodes = instance->asset->node_count;
    if (!cull || deform != NULL || capacity != 1) {
        return trace_range(instance,ray,maximum_distance,0,nodes,navigation,cull,deform,user,hits,capacity,count);
    }
    struct pick_work work = {.instance = instance,.ray = ray,.distance = maximum_distance};
    const uint32_t workers = sulfur_scheduler_run_native(nodes,72.0*nodes,pick_range,&work);
    *count = 0;
    for (uint32_t i = 0; i < workers; ++i) {
        const struct pick_slice *slice = &work.ranges[i];
        if (slice->status != SULFUR_STATUS_SUCCESS) return slice->status;
        if (slice->count != 0 && (*count == 0 || slice->hit.distance < hits[0].distance)) {
            *hits = slice->hit;
            *count = 1;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_pick(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, sulfur_scene_pick_deform deform, void *user, sulfur_scene_pick_hit *hits,
    size_t capacity, size_t *count)
{
    if (hits == NULL || capacity == 0 || count == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return scene_trace(instance,ray,maximum_distance,false,true,deform,user,hits,capacity,count);
}

sulfur_status sulfur_scene_instance_intersect(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, sulfur_scene_pick_hit *hits, size_t capacity, size_t *count)
{
    if (hits == NULL || capacity == 0 || count == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return scene_trace(instance,ray,maximum_distance,false,false,NULL,NULL,hits,capacity,count);
}

sulfur_status sulfur_scene_instance_ray_cast(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, bool navigation_collision, sulfur_scene_ray_hit *hit)
{
    if (hit == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t count;
    sulfur_scene_pick_hit nearest;
    const sulfur_status status = scene_trace(instance,ray,maximum_distance,navigation_collision,false,NULL,NULL,&nearest,1,&count);
    if (status == SULFUR_STATUS_SUCCESS) {
        *hit = count ? (sulfur_scene_ray_hit){nearest.occurrence,nearest.distance,nearest.normal} :
            (sulfur_scene_ray_hit){.occurrence = UINT32_MAX,.distance = maximum_distance};
    }
    return status;
}

static sulfur_vec3d camera_vector(sulfur_quatd orientation, sulfur_vec3d local)
{
    sulfur_vec3d result = {0};
    (void)sulfur_quatd_rotate_vec3(orientation,local,&result);
    return result;
}

static bool camera_extent(const sulfur_scene_camera_pose *pose, double aspect, double *x, double *y)
{
    if (pose == NULL || !(aspect > 0) || !isfinite(aspect) ||
        !(pose->far_plane > pose->near_plane) || !isfinite(pose->near_plane) ||
        (pose->orthographic ? pose->near_plane < 0 || !isfinite(pose->far_plane) : !(pose->near_plane > 0)) ||
        !isfinite(pose->origin.x) || !isfinite(pose->origin.y) || !isfinite(pose->origin.z)) return false;
    if (pose->orthographic) {
        if (!isfinite(pose->orthographic_center.x) || !isfinite(pose->orthographic_center.y)) return false;
        *x = fmax(.5*pose->orthographic_size.x,.5*pose->orthographic_size.y*aspect);
        *y = fmax(.5*pose->orthographic_size.y,.5*pose->orthographic_size.x/aspect);
    } else {
        if (!(pose->vertical_fov > 0 && pose->vertical_fov < SULFUR_MATH_PI_F32)) return false;
        *y = tan(.5*pose->vertical_fov)*fmax(1,pose->aspect/aspect);
        *x = *y*aspect;
    }
    return *x > 0 && *y > 0 && isfinite(*x) && isfinite(*y);
}

sulfur_status sulfur_scene_camera_projection(const sulfur_scene_camera_pose *pose,float aspect,sulfur_mat4f *projection)
{
    double width, height;
    if (!camera_extent(pose,aspect,&width,&height)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!pose->orthographic) {
        const float yfov = pose->aspect > aspect ? (float)(2*atan(height)) : pose->vertical_fov;
        return sulfur_transform_perspective_f32(yfov,aspect,pose->near_plane,pose->far_plane,projection);
    }
    const sulfur_vec2f center = pose->orthographic_center;
    const float x = (float)(pose->orthographic_flip_x ? -width : width);
    const float y = (float)(pose->orthographic_flip_y ? -height : height);
    return sulfur_transform_orthographic_f32(center.x-x,center.x+x,center.y-y,center.y+y,
        pose->near_plane,pose->far_plane,projection);
}

sulfur_status sulfur_scene_camera_pointer_ray(const sulfur_scene_camera_pose *pose,
    sulfur_scene_viewport viewport, sulfur_vec2d pointer, sulfur_rayd *ray, double *distance)
{
    double width, height;
    if (ray == NULL || distance == NULL || !isfinite(pointer.x) || !isfinite(pointer.y) ||
        !isfinite(viewport.x) || !isfinite(viewport.y) || !(viewport.width > 0) || !(viewport.height > 0) ||
        !camera_extent(pose,viewport.width/viewport.height,&width,&height)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const double x = (pose->orthographic && pose->orthographic_flip_x ? -width : width)*
        (2*(pointer.x-viewport.x)/viewport.width-1);
    const double y = (pose->orthographic && pose->orthographic_flip_y ? -height : height)*
        (1-2*(pointer.y-viewport.y)/viewport.height);
    const sulfur_vec3d slope = pose->orthographic ? (sulfur_vec3d){0,0,-1} : (sulfur_vec3d){x,y,-1};
    const sulfur_vec3d near = pose->orthographic ?
        (sulfur_vec3d){pose->orthographic_center.x+x,pose->orthographic_center.y+y,-pose->near_plane} :
        sulfur_vec3d_scale(slope,pose->near_plane);
    ray->origin = sulfur_vec3d_add(pose->origin,camera_vector(pose->orientation,near));
    ray->direction = camera_vector(pose->orientation,slope);
    *distance = isinf(pose->far_plane) ? DBL_MAX :
        (pose->far_plane-pose->near_plane)*sulfur_vec3d_length(ray->direction);
    return sulfur_vec3d_normalize(ray->direction,&ray->direction);
}

sulfur_status sulfur_scene_instance_pick_viewport(const sulfur_scene_instance *instance,
    const sulfur_scene_camera_pose *pose, sulfur_scene_viewport viewport, sulfur_vec2d position,
    bool enabled, sulfur_scene_pick_deform deform, void *user, sulfur_rayd *ray, sulfur_scene_pick_hit *hit, bool *found)
{
    if (instance == NULL || ray == NULL || hit == NULL || found == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *found = false;
    double distance;
    const sulfur_status status = sulfur_scene_camera_pointer_ray(pose, viewport, position, ray, &distance);
    if (status != SULFUR_STATUS_SUCCESS || !enabled || position.x < viewport.x || position.y < viewport.y ||
        position.x - viewport.x >= viewport.width || position.y - viewport.y >= viewport.height) {
        return status;
    }
    size_t count;
    const sulfur_status picked = sulfur_scene_instance_pick(instance, *ray, distance, deform, user, hit, 1, &count);
    *found = picked == SULFUR_STATUS_SUCCESS && count != 0;
    return picked;
}

static int compare_region_spans(const void *a,const void *b)
{
    const sulfur_scene_region_span *left = a, *right = b;
    return left->enter < right->enter ? -1 : left->enter > right->enter ? 1 : 0;
}

static sulfur_scene_region_pose interpolate_region_pose(sulfur_scene_region_pose from,sulfur_scene_region_pose to,double t)
{
    sulfur_scene_region_pose result = {.position = sulfur_vec3d_lerp(from.position,to.position,t),
        .pivot = sulfur_vec3d_lerp(from.pivot,to.pivot,t),.orientation = to.orientation};
    (void)sulfur_quatd_slerp(from.orientation,to.orientation,t,&result.orientation);
    return result;
}

bool sulfur_scene_region_track(sulfur_vec3d center, sulfur_vec3d size, sulfur_mat4d world,
    sulfur_mat4d tracked, const sulfur_vec3d *world_pivot, bool interpolate, sulfur_scene_region_sample *sample,
    sulfur_scene_region_span *span)
{
    if (sample == NULL || span == NULL) {
        return false;
    }
    const bool sampled = sample->sampled;
    sample->sampled = false;
    sulfur_mat4d inverse;
    if (sulfur_transform_inverse_f64(world, &inverse) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    const sulfur_vec3d origin = {world.m[3], world.m[7], world.m[11]};
    tracked.m[3] -= origin.x;
    tracked.m[7] -= origin.y;
    tracked.m[11] -= origin.z;
    const sulfur_mat4d local = sulfur_transform_compose_f64(inverse, tracked);
    sulfur_quatd orientation = sulfur_quatd_identity();
    (void)sulfur_transform_view_rotation_f64((sulfur_vec3d){-local.m[2], -local.m[6], -local.m[10]},
        (sulfur_vec3d){local.m[1], local.m[5], local.m[9]}, &orientation);
    const sulfur_scene_region_pose current = {
        .position = sulfur_transform_direction_f64(inverse,
            (sulfur_vec3d){tracked.m[3], tracked.m[7], tracked.m[11]}),
        .pivot = world_pivot != NULL ? sulfur_transform_direction_f64(inverse,
            sulfur_vec3d_sub(*world_pivot, origin)) : (sulfur_vec3d){0},
        .orientation = orientation,
    };
    const sulfur_scene_region_pose previous = sample->previous;
    sample->previous = current;
    sample->sampled = true;
    span->current = current;
    if (sampled && interpolate) {
        if (!sulfur_scene_region_clip(center, size, previous.position, current.position, &span->enter, &span->exit)) {
            return false;
        }
        span->first = interpolate_region_pose(previous, current, span->enter);
        span->last = interpolate_region_pose(previous, current, span->exit);
        return true;
    }
    double enter, exit;
    if (!sulfur_scene_region_clip(center, size, current.position, current.position, &enter, &exit)) {
        return false;
    }
    span->first = span->last = current;
    span->enter = span->exit = 1;
    return true;
}

void sulfur_scene_region_transitions(sulfur_scene_region_span *spans, uint32_t count, double previous, double now,
    bool was_active, uint32_t occurrence, sulfur_scene_region_pose old, bool report_motion,
    sulfur_scene_region_emit emit, void *user)
{
    if (emit == NULL || (count != 0 && spans == NULL) || !isfinite(previous) || !isfinite(now) || now < previous) {
        return;
    }
    if (count == 0) {
        if (was_active) emit(occurrence,now,SULFUR_SCENE_REGION_EXIT,old,user);
        return;
    }
    qsort(spans,count,sizeof(*spans),compare_region_spans);
    bool active = was_active;
    const double elapsed = now-previous;
    for (uint32_t j = 0; j < count;) {
        const sulfur_scene_region_span *first = &spans[j++], *last = first;
        while (j < count && spans[j].enter <= last->exit) {
            if (spans[j].exit > last->exit) last = &spans[j];
            ++j;
        }
        if (!active) {
            emit(first->occurrence,previous+elapsed*first->enter,SULFUR_SCENE_REGION_ENTER,first->first,user);
            active = true;
        }
        if (last->exit < 1) {
            emit(last->occurrence,previous+elapsed*last->exit,SULFUR_SCENE_REGION_EXIT,last->last,user);
            active = false;
        } else if (report_motion) {
            const sulfur_scene_region_pose current = last->current;
            const sulfur_vec3d dp = sulfur_vec3d_sub(current.position,old.position);
            const sulfur_vec3d dc = sulfur_vec3d_sub(current.pivot,old.pivot);
            const sulfur_quatd a = current.orientation, b = old.orientation;
            const double similarity = fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
            if (first->enter < 1 || was_active) {
                if (occurrence != last->occurrence || sulfur_vec3d_dot(dp,dp) > 1e-20 ||
                    sulfur_vec3d_dot(dc,dc) > 1e-20 || similarity < 1-1e-12) {
                    emit(last->occurrence,now,SULFUR_SCENE_REGION_MOVE,current,user);
                }
            }
        }
    }
}

bool sulfur_scene_region_clip(sulfur_vec3d center, sulfur_vec3d size, sulfur_vec3d from, sulfur_vec3d to,
    double *enter, double *exit)
{
    if (enter == NULL || exit == NULL || !(size.x > 0 && size.y > 0 && size.z > 0) ||
        !isfinite(size.x) || !isfinite(size.y) || !isfinite(size.z) ||
        !isfinite(center.x) || !isfinite(center.y) || !isfinite(center.z) ||
        !isfinite(from.x) || !isfinite(from.y) || !isfinite(from.z) ||
        !isfinite(to.x) || !isfinite(to.y) || !isfinite(to.z)) return false;
    const sulfur_vec3d half = sulfur_vec3d_scale(size,.5);
    *enter = 0;
    *exit = 1;
    return clip_box((sulfur_aabbd){sulfur_vec3d_sub(center,half),sulfur_vec3d_add(center,half)},from,
        sulfur_vec3d_sub(to,from),enter,exit);
}

static bool separates_regions(const sulfur_vec3d a[8], const sulfur_vec3d b[8], sulfur_vec3d axis)
{
    if (sulfur_vec3d_normalize(axis,&axis) != SULFUR_STATUS_SUCCESS) return false;
    double min_a = DBL_MAX, max_a = -DBL_MAX, min_b = DBL_MAX, max_b = -DBL_MAX;
    for (unsigned i = 0; i < 8; ++i) {
        const double x = sulfur_vec3d_dot(a[i],axis), y = sulfur_vec3d_dot(b[i],axis);
        min_a = fmin(min_a,x);
        max_a = fmax(max_a,x);
        min_b = fmin(min_b,y);
        max_b = fmax(max_b,y);
    }
    return max_a < min_b || max_b < min_a;
}

bool sulfur_scene_region_visible(sulfur_vec3d center, sulfur_vec3d size, sulfur_mat4d world,
    const sulfur_scene_camera_pose *pose, double aspect)
{
    double width, height;
    if (!(size.x > 0 && size.y > 0 && size.z > 0) || !camera_extent(pose,aspect,&width,&height)) return false;
    world.m[3] -= pose->origin.x;
    world.m[7] -= pose->origin.y;
    world.m[11] -= pose->origin.z;
    const sulfur_quatd view = sulfur_quatd_conjugate(pose->orientation);
    sulfur_vec3d box[8], frustum[8];
    for (unsigned i = 0; i < 8; ++i) {
        const double sign_x = i & 1 ? .5 : -.5, sign_y = i & 2 ? .5 : -.5, sign_z = i & 4 ? .5 : -.5;
        sulfur_vec3d point;
        if (sulfur_transform_point_f64(world,(sulfur_vec3d){center.x+sign_x*size.x,
            center.y+sign_y*size.y,center.z+sign_z*size.z},&point) != SULFUR_STATUS_SUCCESS) return false;
        box[i] = camera_vector(view,point);
    }
    double far = pose->far_plane;
    if (isinf(far)) {
        far = (double)pose->near_plane*2;
        for (unsigned i = 0; i < 8; ++i) far = fmax(far,-box[i].z);
    }
    for (unsigned i = 0; i < 8; ++i) {
        const double sign_x = i & 1 ? .5 : -.5, sign_y = i & 2 ? .5 : -.5;
        const double z = i & 4 ? far : pose->near_plane;
        const double scale = pose->orthographic ? 1 : z;
        frustum[i] = (sulfur_vec3d){2*sign_x*width*scale,2*sign_y*height*scale,-z};
        if (pose->orthographic) {
            frustum[i].x += pose->orthographic_center.x;
            frustum[i].y += pose->orthographic_center.y;
        }
    }
    const sulfur_vec3d edges[] = {sulfur_vec3d_sub(box[1],box[0]),sulfur_vec3d_sub(box[2],box[0]),
        sulfur_vec3d_sub(box[4],box[0])};
    const sulfur_vec3d fx = {1,0,0}, fy = {0,1,0};
    const sulfur_vec3d lines[] = {fx,fy,sulfur_vec3d_sub(frustum[4],frustum[0]),
        sulfur_vec3d_sub(frustum[5],frustum[1]),sulfur_vec3d_sub(frustum[6],frustum[2]),
        sulfur_vec3d_sub(frustum[7],frustum[3])};
    const sulfur_vec3d frustum_normals[] = {{0,0,1},sulfur_vec3d_cross(fx,lines[2]),
        sulfur_vec3d_cross(fx,lines[4]),sulfur_vec3d_cross(fy,lines[2]),sulfur_vec3d_cross(fy,lines[3])};
    for (unsigned i = 0; i < sizeof(frustum_normals)/sizeof(*frustum_normals); ++i) {
        if (separates_regions(box,frustum,frustum_normals[i])) return false;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (separates_regions(box,frustum,sulfur_vec3d_cross(edges[i],edges[(i+1)%3]))) return false;
        for (unsigned j = 0; j < 6; ++j) {
            if (separates_regions(box,frustum,sulfur_vec3d_cross(edges[i],lines[j]))) return false;
        }
    }
    return true;
}

static sulfur_rayd drag_ray(sulfur_mat4d inverse, sulfur_rayd ray)
{
    sulfur_vec3d origin = {0};
    (void)sulfur_transform_point_f64(inverse,ray.origin,&origin);
    return (sulfur_rayd){origin,sulfur_transform_direction_f64(inverse,ray.direction)};
}

static bool drag_plane(sulfur_rayd ray, double component, double direction, double coordinate, sulfur_vec3d *track)
{
    if (fabs(direction) < 1e-12) return false;
    const double distance = (coordinate-component)/direction;
    if (distance < 0) return false;
    *track = sulfur_vec3d_add(ray.origin,sulfur_vec3d_scale(ray.direction,distance));
    return true;
}

sulfur_status sulfur_scene_drag_begin(sulfur_scene_drag *drag, sulfur_scene_drag_mode mode,
    sulfur_mat4d world_to_axis, sulfur_rayd ray, sulfur_vec3d hit, double disk_angle)
{
    if (drag == NULL || (unsigned)mode > SULFUR_SCENE_DRAG_SPHERE || !isfinite(disk_angle)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *drag = (sulfur_scene_drag){.mode = mode,.world_to_axis = world_to_axis};
    sulfur_status status = sulfur_transform_point_f64(world_to_axis,hit,&drag->initial);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_rayd local = drag_ray(world_to_axis,ray);
    drag->disk = mode == SULFUR_SCENE_DRAG_CYLINDER &&
        fabs(local.direction.y) > cos(disk_angle)*sulfur_vec3d_length(local.direction);
    drag->radius = mode == SULFUR_SCENE_DRAG_SPHERE ? sulfur_vec3d_length(drag->initial) :
        hypot(drag->initial.x,drag->initial.z);
    drag->previous_angle = atan2(drag->initial.x,drag->initial.z);
    drag->active = true;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_scene_drag_move(sulfur_scene_drag *drag, sulfur_rayd ray, sulfur_vec3d *track,
    sulfur_vec3d *translation, sulfur_quatd *rotation)
{
    if (drag == NULL || !drag->active || track == NULL || translation == NULL || rotation == NULL) return false;
    ray = drag_ray(drag->world_to_axis,ray);
    if (sulfur_vec3d_normalize(ray.direction,&ray.direction) != SULFUR_STATUS_SUCCESS) return false;
    *translation = (sulfur_vec3d){0};
    *rotation = (sulfur_quatd){0,0,0,1};
    if (drag->mode == SULFUR_SCENE_DRAG_PLANE) {
        if (!drag_plane(ray,ray.origin.z,ray.direction.z,drag->initial.z,track)) return false;
        *translation = sulfur_vec3d_sub(*track,drag->initial);
        translation->z = 0;
        return true;
    }
    if (drag->radius < 1e-12) return false;
    if (drag->mode == SULFUR_SCENE_DRAG_CYLINDER) {
        if (drag->disk) {
            if (!drag_plane(ray,ray.origin.y,ray.direction.y,drag->initial.y,track)) return false;
        } else {
            const sulfur_rayd horizontal = {{ray.origin.x,0,ray.origin.z},{ray.direction.x,0,ray.direction.z}};
            const double square = sulfur_vec3d_dot(horizontal.direction,horizontal.direction);
            if (square < 1e-24) return false;
            const sulfur_vec3d direction = sulfur_vec3d_scale(horizontal.direction,1/sqrt(square));
            double distance;
            if (!sulfur_ray_intersect_sphere_f64((sulfur_rayd){horizontal.origin,direction},
                (sulfur_sphered){{0},drag->radius},&distance)) {
                distance = -sulfur_vec3d_dot(horizontal.origin,direction);
            }
            *track = sulfur_vec3d_add(ray.origin,sulfur_vec3d_scale(ray.direction,fmax(0,distance)/sqrt(square)));
            const double length = hypot(track->x,track->z);
            if (length < 1e-12) return false;
            track->x *= drag->radius/length;
            track->z *= drag->radius/length;
        }
        if (hypot(track->x,track->z) < 1e-12) return false;
        const double angle = atan2(track->x,track->z);
        drag->angle += remainder(angle-drag->previous_angle,2*acos(-1.0));
        drag->previous_angle = angle;
        return sulfur_quatd_from_axis_angle((sulfur_vec3d){0,1,0},drag->angle,rotation) == SULFUR_STATUS_SUCCESS;
    }
    double distance;
    if (!sulfur_ray_intersect_sphere_f64(ray,(sulfur_sphered){{0},drag->radius},&distance)) {
        distance = fmax(0,-sulfur_vec3d_dot(ray.origin,ray.direction));
    }
    const sulfur_vec3d initial = sulfur_vec3d_scale(drag->initial,1/drag->radius);
    sulfur_vec3d current = sulfur_vec3d_add(ray.origin,sulfur_vec3d_scale(ray.direction,distance));
    if (sulfur_vec3d_normalize(current,&current) != SULFUR_STATUS_SUCCESS) return false;
    *track = sulfur_vec3d_scale(current,drag->radius);
    return sulfur_quatd_from_directions(initial,current,rotation) == SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_drag_begin_oriented(sulfur_scene_drag *drag, sulfur_scene_drag_mode mode,
    sulfur_mat4d world, sulfur_quatd axis, sulfur_rayd ray, sulfur_vec3d hit, double disk_angle)
{
    sulfur_mat4d axes, inverse;
    sulfur_status status = sulfur_quatd_to_mat4(axis, &axes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(sulfur_transform_compose_f64(world, axes), &inverse);
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_drag_begin(drag, mode, inverse, ray, hit, disk_angle) : status;
}

static sulfur_vec3d drag_rotate(sulfur_quatd rotation, sulfur_vec3d vector)
{
    sulfur_vec3d result = {0};
    (void)sulfur_quatd_rotate_vec3(rotation, vector, &result);
    return result;
}

bool sulfur_scene_drag_move_constrained(sulfur_scene_drag *drag, sulfur_rayd ray, sulfur_quatd axis,
    const sulfur_scene_drag_constraints *constraints, sulfur_scene_drag_result *result)
{
    if (drag == NULL || constraints == NULL || result == NULL) {
        return false;
    }
    sulfur_vec3d track, translation;
    sulfur_quatd rotation;
    if (!sulfur_scene_drag_move(drag, ray, &track, &translation, &rotation)) {
        return false;
    }
    *result = (sulfur_scene_drag_result){.track = drag_rotate(axis, track)};
    if (drag->mode == SULFUR_SCENE_DRAG_PLANE) {
        sulfur_vec3d local = sulfur_vec3d_add(translation, drag_rotate(sulfur_quatd_conjugate(axis), constraints->offset));
        if (constraints->minimum.x <= constraints->maximum.x) {
            local.x = fmax(constraints->minimum.x, fmin(constraints->maximum.x, local.x));
        }
        if (constraints->minimum.y <= constraints->maximum.y) {
            local.y = fmax(constraints->minimum.y, fmin(constraints->maximum.y, local.y));
        }
        result->translation = drag_rotate(axis, local);
    } else if (drag->mode == SULFUR_SCENE_DRAG_CYLINDER) {
        result->angle = constraints->angle + drag->angle;
        if (constraints->minimum_angle <= constraints->maximum_angle) {
            result->angle = fmax(constraints->minimum_angle, fmin(constraints->maximum_angle, result->angle));
        }
        result->axis = drag_rotate(axis, (sulfur_vec3d){0, 1, 0});
    } else {
        result->rotation = sulfur_quatd_multiply(rotation, constraints->orientation);
    }
    return true;
}

bool sulfur_scene_instance_within(const sulfur_scene_instance *instance, uint32_t occurrence, uint32_t ancestor)
{
    if (instance == NULL || !sulfur_scene_occurrence_exists(instance->asset, occurrence)) {
        return false;
    }
    while (occurrence != ancestor && occurrence != UINT32_MAX) {
        occurrence = sulfur_scene_instance_parent(instance, occurrence);
    }
    return occurrence == ancestor;
}

sulfur_status sulfur_scene_instance_local_hit(const sulfur_scene_instance *instance, uint32_t frame,
    const sulfur_scene_pick_hit *world_hit, sulfur_vec3d *point, sulfur_vec3d *normal)
{
    if (world_hit == NULL || point == NULL || normal == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d world, inverse;
    sulfur_status status = sulfur_scene_instance_get_world_f64(instance, frame, &world, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(world, &inverse);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_point_f64(inverse, world_hit->position, point);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *normal = (sulfur_vec3d){0};
    const sulfur_vec3d local = sulfur_transform_direction_f64(sulfur_mat4d_transpose(world), world_hit->normal);
    (void)sulfur_vec3d_normalize(local, normal);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_drag_end(sulfur_scene_drag *drag)
{
    if (drag != NULL) drag->active = false;
}

static bool navigation_blocked(const sulfur_scene_instance *instance, sulfur_vec3d origin, sulfur_vec3d movement,
    sulfur_vec3d right, sulfur_vec3d up, const sulfur_scene_navigation *navigation, bool walk, uint32_t *collision)
{
    if (instance == NULL) return false;
    const double distance = sulfur_vec3d_length(movement);
    const double radius = navigation->radius;
    if (distance == 0) return false;
    sulfur_vec3d lateral;
    if (sulfur_vec3d_normalize(sulfur_vec3d_cross(movement,up),&lateral) == SULFUR_STATUS_SUCCESS) {
        right = lateral;
        if (!walk) (void)sulfur_vec3d_normalize(sulfur_vec3d_cross(right,movement),&up);
    }
    for (int height = -1; height <= 1; ++height) {
        for (int side = -1; side <= 1; ++side) {
            const double y = walk ? fmax(0,navigation->eye_height-navigation->step_height-.01) * (height - 1)/2 :
                radius * height*.8;
            const sulfur_vec3d from = sulfur_vec3d_add(origin,sulfur_vec3d_add(sulfur_vec3d_scale(up,y),
                sulfur_vec3d_scale(right,radius*side*.8)));
            sulfur_scene_ray_hit hit;
            if (sulfur_scene_instance_ray_cast(instance,(sulfur_rayd){from,movement},distance + radius,
                true,&hit) == SULFUR_STATUS_SUCCESS && hit.occurrence != UINT32_MAX) {
                if (collision != NULL) *collision = hit.occurrence;
                return true;
            }
        }
    }
    return false;
}

sulfur_status sulfur_scene_camera_navigate_hit(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode, sulfur_scene_navigation_motion motion,
    uint32_t *collision)
{
    if (collision != NULL) *collision = UINT32_MAX;
    if (pose == NULL || !sulfur_scene_navigation_allows(navigation,mode) ||
        !isfinite(motion.seconds) || motion.seconds < 0 || !isfinite(motion.yaw) || !isfinite(motion.pitch) ||
        !isfinite(motion.pan_x) || !isfinite(motion.pan_y) || !isfinite(motion.zoom) ||
        !isfinite(motion.movement.x) || !isfinite(motion.movement.y) || !isfinite(motion.movement.z) ||
        !isfinite(navigation->speed) || navigation->speed < 0 || !isfinite(navigation->radius) ||
        navigation->radius < 0 || !isfinite(navigation->eye_height) || navigation->eye_height < 0 ||
        !isfinite(navigation->step_height) || navigation->step_height < 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (mode == SULFUR_SCENE_NAV_NONE || mode == SULFUR_SCENE_NAV_LOOKAT) return SULFUR_STATUS_SUCCESS;
    sulfur_scene_camera_pose result = *pose;
    sulfur_vec3d vertical;
    if (sulfur_vec3d_normalize(navigation->up,&vertical) != SULFUR_STATUS_SUCCESS) vertical = (sulfur_vec3d){0,1,0};
    sulfur_vec3d forward = camera_vector(pose->orientation,(sulfur_vec3d){0,0,-1});
    if (motion.yaw != 0 || motion.pitch != 0) {
        const double elevation = sulfur_vec3d_dot(forward,vertical);
        sulfur_vec3d horizontal = sulfur_vec3d_sub(forward,sulfur_vec3d_scale(vertical,elevation));
        if (sulfur_vec3d_normalize(horizontal,&horizontal) != SULFUR_STATUS_SUCCESS) {
            horizontal = sulfur_vec3d_cross(vertical,camera_vector(pose->orientation,(sulfur_vec3d){1,0,0}));
            if (sulfur_vec3d_normalize(horizontal,&horizontal) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_quatd yaw;
        if (sulfur_quatd_from_axis_angle(vertical,motion.yaw,&yaw) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
        horizontal = camera_vector(yaw,horizontal);
        const double pitch = fmax(-1.569,fmin(1.569,asin(fmax(-1,fmin(1,elevation))) + motion.pitch));
        forward = sulfur_vec3d_add(sulfur_vec3d_scale(horizontal,cos(pitch)),sulfur_vec3d_scale(vertical,sin(pitch)));
        const sulfur_status status = sulfur_transform_view_rotation_f64(forward,vertical,&result.orientation);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (mode == SULFUR_SCENE_NAV_EXAMINE) {
            const sulfur_quatd rotation = sulfur_quatd_multiply(result.orientation,sulfur_quatd_conjugate(pose->orientation));
            result.origin = sulfur_vec3d_add(result.pivot,camera_vector(rotation,
                sulfur_vec3d_sub(result.origin,result.pivot)));
        }
    }
    sulfur_vec3d right = camera_vector(result.orientation,(sulfur_vec3d){1,0,0});
    const sulfur_vec3d up = camera_vector(result.orientation,vertical);
    if (mode == SULFUR_SCENE_NAV_EXAMINE) {
        const double scale = exp(fmax(-8,fmin(8,-motion.zoom)));
        if (result.orthographic) {
            result.orthographic_size.x *= (float)scale;
            result.orthographic_size.y *= (float)scale;
        } else {
            result.origin = sulfur_vec3d_add(result.pivot,sulfur_vec3d_scale(
                sulfur_vec3d_sub(result.origin,result.pivot),scale));
        }
        const double height = result.orthographic ? result.orthographic_size.y :
            2*tan(.5*result.vertical_fov)*sulfur_vec3d_length(sulfur_vec3d_sub(result.origin,result.pivot));
        const sulfur_vec3d pan = sulfur_vec3d_add(sulfur_vec3d_scale(right,motion.pan_x*height),
            sulfur_vec3d_scale(up,motion.pan_y*height));
        result.origin = sulfur_vec3d_add(result.origin,pan);
        result.pivot = sulfur_vec3d_add(result.pivot,pan);
    } else {
        const bool walk = mode == SULFUR_SCENE_NAV_WALK;
        if (walk) {
            if (sulfur_vec3d_normalize(sulfur_vec3d_sub(forward,sulfur_vec3d_scale(vertical,
                sulfur_vec3d_dot(forward,vertical))),&forward) != SULFUR_STATUS_SUCCESS) {
                forward = sulfur_vec3d_cross(vertical,right);
            }
            if (sulfur_vec3d_normalize(sulfur_vec3d_cross(forward,vertical),&right) != SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        const sulfur_vec3d vector = sulfur_vec3d_add(sulfur_vec3d_scale(forward,motion.movement.z),
            sulfur_vec3d_add(sulfur_vec3d_scale(right,motion.movement.x),sulfur_vec3d_scale(up,walk ? 0 : motion.movement.y)));
        const double length = sulfur_vec3d_length(vector);
        const sulfur_vec3d movement = sulfur_vec3d_scale(vector,navigation->speed*motion.seconds/fmax(1,length));
        const double travel = sulfur_vec3d_length(movement);
        if (!isfinite(travel)) return SULFUR_STATUS_INVALID_RANGE;
        const double max_step = fmax(.025,navigation->radius*.5);
        const unsigned steps = (unsigned)fmin(128,ceil(travel/max_step));
        for (unsigned i = 0; i < steps; ++i) {
            const sulfur_vec3d step = sulfur_vec3d_scale(movement,1.0/steps);
            if (navigation_blocked(instance,result.origin,step,right,walk ? vertical : up,navigation,walk,collision)) break;
            sulfur_vec3d candidate = sulfur_vec3d_add(result.origin,step);
            if (walk && instance != NULL) {
                sulfur_scene_ray_hit ground;
                const double above = navigation->step_height;
                const sulfur_vec3d start = sulfur_vec3d_add(candidate,sulfur_vec3d_scale(vertical,above));
                if (sulfur_scene_instance_ray_cast(instance,(sulfur_rayd){start,sulfur_vec3d_scale(vertical,-1)},
                    navigation->eye_height + 2*above,true,&ground) != SULFUR_STATUS_SUCCESS ||
                    ground.occurrence == UINT32_MAX || sulfur_vec3d_dot(ground.normal,vertical) < .5) break;
                candidate = sulfur_vec3d_add(start,sulfur_vec3d_scale(vertical,navigation->eye_height-ground.distance));
            }
            result.origin = candidate;
        }
        result.pivot = sulfur_vec3d_add(result.origin,sulfur_vec3d_scale(forward,
            fmax(1,sulfur_vec3d_length(sulfur_vec3d_sub(pose->origin,pose->pivot)))));
    }
    if (!isfinite(result.origin.x) || !isfinite(result.origin.y) || !isfinite(result.origin.z) ||
        (result.orthographic && (!(result.orthographic_size.x > 0) || !(result.orthographic_size.y > 0) ||
         !isfinite(result.orthographic_size.x) || !isfinite(result.orthographic_size.y)))) return SULFUR_STATUS_INVALID_RANGE;
    *pose = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_camera_navigate(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode, sulfur_scene_navigation_motion motion)
{
    return sulfur_scene_camera_navigate_hit(instance,pose,navigation,mode,motion,NULL);
}

sulfur_status sulfur_scene_camera_focus(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    sulfur_rayd ray, float aspect, bool *found)
{
    if (pose == NULL || found == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *found = false;
    sulfur_scene_ray_hit hit;
    sulfur_status status = sulfur_scene_instance_ray_cast(instance,ray,isinf(pose->far_plane) ? DBL_MAX : pose->far_plane,false,&hit);
    if (status != SULFUR_STATUS_SUCCESS || hit.occurrence == UINT32_MAX) return status;
    sulfur_aabbd bounds;
    status = sulfur_scene_instance_get_bounds(instance,hit.occurrence,&bounds);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_camera_frame(pose,bounds,aspect);
    *found = status == SULFUR_STATUS_SUCCESS;
    return status;
}

/* Decal receiver layers are stored exclusive-or 1, so zero-initialized node state means layer 1. */
sulfur_status sulfur_scene_instance_set_decal_layers(sulfur_scene_instance *instance, uint32_t node, uint64_t layers)
{
    if (!valid_node(instance, node)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((instance->nodes[node].decal_layers ^ 1U) != layers) {
        instance->nodes[node].decal_layers = layers ^ 1U;
        ++instance->revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_get_decal_layers(const sulfur_scene_instance *instance, uint32_t node,
    uint64_t *layers)
{
    if (!valid_node(instance, node) || layers == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *layers = instance->nodes[node].decal_layers ^ 1U;
    return SULFUR_STATUS_SUCCESS;
}

struct sulfur_scene_decal {
    sulfur_scene_instance *instance;
    sulfur_scene_decal *next;
    sulfur_scene_decal_description description;
    sulfur_mesh_material material;
    sulfur_mesh_image *images;
    uint32_t occurrence;
    uint64_t sequence, material_revision, revision;
    uint64_t built_revision, built_instance_revision, geometry_revision;
    bool built;
    sulfur_vec3d origin;
    sulfur_vec3f *positions, *normals;
    sulfur_vec2f *texcoords;
    sulfur_vec4f *colors;
    uint32_t *indices;
    uint32_t vertex_count, index_count, vertex_capacity, index_capacity;
    sulfur_mesh_section section;
    sulfur_mesh_asset asset;
};

sulfur_scene_decal_description sulfur_scene_decal_default(void)
{
    return (sulfur_scene_decal_description){.projection = SULFUR_SCENE_DECAL_ORTHOGRAPHIC, .width = 1, .height = 1,
        .near_distance = -0.5, .far_distance = 0.5, .rotation = {0, 0, 0, 1}, .scale = {1, 1, 1},
        .color = {1, 1, 1, 1}, .angle_fade_start = 1.0471975511965976, .angle_fade_end = 1.3962634015954636,
        .distance_fade_start = 1, .distance_fade_end = 1, .receiver_include = UINT64_MAX, .order = 0,
        .active = true};
}

static bool finite_vec3(sulfur_vec3d v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

sulfur_status sulfur_scene_decal_configure(sulfur_scene_decal *decal, const sulfur_scene_decal_description *description)
{
    if (decal == NULL || description == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_decal_description *d = description;
    const bool perspective = d->projection == SULFUR_SCENE_DECAL_PERSPECTIVE;
    const double q = d->rotation.x * d->rotation.x + d->rotation.y * d->rotation.y + d->rotation.z * d->rotation.z +
        d->rotation.w * d->rotation.w;
    if ((d->projection != SULFUR_SCENE_DECAL_ORTHOGRAPHIC && !perspective) || !(d->width > 0) || !(d->height > 0) ||
        !isfinite(d->width) || !isfinite(d->height) || !isfinite(d->near_distance) || !isfinite(d->far_distance) ||
        !(d->far_distance > d->near_distance) || (perspective && !(d->near_distance > 0)) ||
        !finite_vec3(d->position) || !finite_vec3(d->scale) || d->scale.x == 0 || d->scale.y == 0 || d->scale.z == 0 ||
        !isfinite(q) || q < 1e-12 || !isfinite(d->color.x) || !isfinite(d->color.y) || !isfinite(d->color.z) ||
        !isfinite(d->color.w) || d->color.x < 0 || d->color.y < 0 || d->color.z < 0 || d->color.w < 0 ||
        d->color.w > 1 || !(d->angle_fade_start >= 0) || !(d->angle_fade_end >= d->angle_fade_start) ||
        d->angle_fade_end > 3.141592653589793 || !(d->distance_fade_start >= 0) ||
        !(d->distance_fade_end >= d->distance_fade_start) || d->distance_fade_end > 1 ||
        (d->image_count != 0 && d->images == NULL) || (d->material == NULL && d->image_count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mesh_image *images = NULL;
    if (d->image_count != 0) {
        images = malloc((size_t)d->image_count * sizeof(*images));
        if (images == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(images, d->images, (size_t)d->image_count * sizeof(*images));
    }
    const bool material_changed = d->material != decal->description.material ||
        d->images != decal->description.images || d->image_count != decal->description.image_count ||
        (d->material != NULL && memcmp(d->material, &decal->material, sizeof(decal->material)) != 0) ||
        decal->material_revision == 0;
    free(decal->images);
    decal->images = images;
    decal->description = *d;
    decal->description.images = images;
    decal->material = d->material != NULL ? *d->material : sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    decal->material.coverage = SULFUR_COVERAGE_BLENDED;
    decal->material.coverage_explicit = true;
    if (material_changed) {
        ++decal->material_revision;
    }
    ++decal->revision;
    ++decal->instance->decal_revision;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_decal_create(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_decal_description *description, sulfur_scene_decal **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (instance == NULL || (occurrence != UINT32_MAX && !valid_node(instance, occurrence))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_decal *decal = calloc(1, sizeof(*decal));
    if (decal == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    decal->instance = instance;
    decal->occurrence = occurrence;
    const sulfur_status status = sulfur_scene_decal_configure(decal, description);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(decal);
        return status;
    }
    decal->sequence = ++instance->decal_sequence;
    sulfur_scene_decal **link = &instance->decals;
    while (*link != NULL) {
        link = &(*link)->next;
    }
    *link = decal;
    *out = decal;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_decal_set_active(sulfur_scene_decal *decal, bool active)
{
    if (decal != NULL && decal->description.active != active) {
        decal->description.active = active;
        ++decal->revision;
        ++decal->instance->decal_revision;
    }
}

bool sulfur_scene_decal_is_active(const sulfur_scene_decal *decal)
{
    return decal != NULL && decal->description.active;
}

void sulfur_scene_decal_destroy(sulfur_scene_decal *decal)
{
    if (decal == NULL) {
        return;
    }
    ++decal->instance->decal_revision;
    for (sulfur_scene_decal **link = &decal->instance->decals; *link != NULL; link = &(*link)->next) {
        if (*link == decal) {
            *link = decal->next;
            break;
        }
    }
    free(decal->images);
    free(decal->positions);
    free(decal->normals);
    free(decal->texcoords);
    free(decal->colors);
    free(decal->indices);
    free(decal);
}

const sulfur_scene_decal *sulfur_scene_instance_next_decal(const sulfur_scene_instance *instance,
    const sulfur_scene_decal *previous)
{
    return previous != NULL ? previous->next : instance != NULL ? instance->decals : NULL;
}

uint64_t sulfur_scene_instance_decal_revision(const sulfur_scene_instance *instance)
{
    return instance != NULL ? instance->decal_revision : 0;
}

uint32_t sulfur_scene_decal_occurrence(const sulfur_scene_decal *decal)
{
    return decal != NULL ? decal->occurrence : UINT32_MAX;
}

int32_t sulfur_scene_decal_order(const sulfur_scene_decal *decal)
{
    return decal != NULL ? decal->description.order : 0;
}

uint64_t sulfur_scene_decal_sequence(const sulfur_scene_decal *decal)
{
    return decal != NULL ? decal->sequence : 0;
}

uint64_t sulfur_scene_decal_material_revision(const sulfur_scene_decal *decal)
{
    return decal != NULL ? decal->material_revision : 0;
}

/* The decal frame in scene space: its placement, relative to the occurrence it is attached to. */
static sulfur_status decal_frame(const sulfur_scene_decal *decal, sulfur_mat4d *frame)
{
    const sulfur_scene_decal_description *d = &decal->description;
    sulfur_quatd rotation;
    sulfur_status status = sulfur_quatd_normalize(d->rotation, &rotation);
    sulfur_mat4d turn;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_from_quat_f64(rotation, &turn);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mat4d placement = sulfur_mat4d_multiply(sulfur_transform_translation_f64(d->position),
        sulfur_mat4d_multiply(turn, sulfur_transform_scale_f64(d->scale)));
    if (decal->occurrence != UINT32_MAX) {
        sulfur_mat4d world;
        status = sulfur_scene_instance_get_world_f64(decal->instance, decal->occurrence, &world, NULL);
        placement = sulfur_mat4d_multiply(world, placement);
    }
    *frame = placement;
    return status;
}

/* Maps decal-frame points to the projection volume -w <= x, y <= w, 0 <= z <= w. The decal projects
   along its local -Z axis; distances are measured from the frame origin. */
static sulfur_mat4d decal_projection(const sulfur_scene_decal_description *d)
{
    const double n = d->near_distance, f = d->far_distance;
    if (d->projection == SULFUR_SCENE_DECAL_PERSPECTIVE) {
        const double sx = 2 * f / d->width, sy = 2 * f / d->height;
        return (sulfur_mat4d){{sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, -f / (f - n), -f * n / (f - n), 0, 0, -1, 0}};
    }
    return (sulfur_mat4d){{2 / d->width, 0, 0, 0, 0, 2 / d->height, 0, 0, 0, 0, -1 / (f - n), -n / (f - n),
        0, 0, 0, 1}};
}

static double fade(double value, double start, double end)
{
    if (value <= start) {
        return 1;
    }
    if (value >= end) {
        return end > start ? 0 : 1;
    }
    return (end - value) / (end - start);
}

static sulfur_status decal_reserve(void **data, uint32_t *capacity, uint32_t needed, size_t width)
{
    if (needed <= *capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t grown = *capacity != 0 ? *capacity : 64;
    while (grown < needed) {
        grown = grown > UINT32_MAX / 2 ? UINT32_MAX : grown * 2;
    }
    void *result = realloc(*data, (size_t)grown * width);
    if (result == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *data = result;
    *capacity = grown;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decal_grow(sulfur_scene_decal *decal, uint32_t vertices, uint32_t indices)
{
    if (vertices > UINT32_MAX - decal->vertex_count || indices > UINT32_MAX - decal->index_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t vertex_needed = decal->vertex_count + vertices, index_needed = decal->index_count + indices;
    uint32_t capacity = decal->vertex_capacity;
    sulfur_status status = decal_reserve((void **)&decal->positions, &capacity, vertex_needed, sizeof(sulfur_vec3f));
    capacity = decal->vertex_capacity;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = decal_reserve((void **)&decal->normals, &capacity, vertex_needed, sizeof(sulfur_vec3f));
    }
    capacity = decal->vertex_capacity;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = decal_reserve((void **)&decal->texcoords, &capacity, vertex_needed, sizeof(sulfur_vec2f));
    }
    capacity = decal->vertex_capacity;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = decal_reserve((void **)&decal->colors, &capacity, vertex_needed, sizeof(sulfur_vec4f));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        decal->vertex_capacity = capacity;
        status = decal_reserve((void **)&decal->indices, &decal->index_capacity, index_needed, sizeof(uint32_t));
    }
    return status;
}

/* Projects one receiver triangle, already in scene space, onto the decal. */
static sulfur_status decal_triangle(sulfur_scene_decal *decal, sulfur_mat4d clip, sulfur_vec3d eye,
    sulfur_vec3d forward, const sulfur_vec3d world[3])
{
    const sulfur_scene_decal_description *d = &decal->description;
    const sulfur_vec3d face = sulfur_vec3d_cross(sulfur_vec3d_sub(world[1], world[0]), sulfur_vec3d_sub(world[2], world[0]));
    const double area = sulfur_vec3d_length(face);
    if (!(area > 0)) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_vec3d normal = sulfur_vec3d_scale(face, 1 / area);
    sulfur_vec4d points[3];
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_vec3d p = world[i];
        points[i] = (sulfur_vec4d){clip.m[0] * p.x + clip.m[1] * p.y + clip.m[2] * p.z + clip.m[3],
            clip.m[4] * p.x + clip.m[5] * p.y + clip.m[6] * p.z + clip.m[7],
            clip.m[8] * p.x + clip.m[9] * p.y + clip.m[10] * p.z + clip.m[11],
            clip.m[12] * p.x + clip.m[13] * p.y + clip.m[14] * p.z + clip.m[15]};
    }
    sulfur_clip_vertex polygon[SULFUR_GEOMETRY_CLIP_MAX_VERTICES];
    uint32_t count;
    sulfur_status status = sulfur_geometry_clip_triangle_volume(points, polygon, &count);
    if (status != SULFUR_STATUS_SUCCESS || count == 0) {
        return status;
    }
    const bool perspective = d->projection == SULFUR_SCENE_DECAL_PERSPECTIVE;
    double alpha[SULFUR_GEOMETRY_CLIP_MAX_VERTICES];
    sulfur_vec3d position[SULFUR_GEOMETRY_CLIP_MAX_VERTICES];
    bool visible = false;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec3d b = polygon[i].barycentric;
        position[i] = sulfur_vec3d_add(sulfur_vec3d_add(sulfur_vec3d_scale(world[0], b.x),
            sulfur_vec3d_scale(world[1], b.y)), sulfur_vec3d_scale(world[2], b.z));
        /* The surface faces the projector when its normal opposes the projection direction. */
        sulfur_vec3d direction = forward;
        if (perspective) {
            const sulfur_vec3d ray = sulfur_vec3d_sub(position[i], eye);
            const double length = sulfur_vec3d_length(ray);
            direction = length > 0 ? sulfur_vec3d_scale(ray, 1 / length) : forward;
        }
        const double facing = fmax(-1, fmin(1, -sulfur_vec3d_dot(normal, direction)));
        const double angle = acos(facing);
        const sulfur_vec4d c = polygon[i].position;
        /* Depth along the projection as a fraction of the near-to-far range. */
        const double z = c.z / c.w;
        const double depth = perspective ?
            (d->near_distance * d->far_distance / (d->far_distance - z * (d->far_distance - d->near_distance)) -
                d->near_distance) / (d->far_distance - d->near_distance) : z;
        alpha[i] = facing > 0 ? d->color.w * fade(angle, d->angle_fade_start, d->angle_fade_end) *
            fade(depth, d->distance_fade_start, d->distance_fade_end) : 0;
        visible |= alpha[i] > 0;
    }
    if (!visible) {
        return SULFUR_STATUS_SUCCESS;
    }
    status = decal_grow(decal, count, 3 * (count - 2));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t base = decal->vertex_count;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec4d c = polygon[i].position;
        const sulfur_vec3d local = sulfur_vec3d_sub(position[i], decal->origin);
        decal->positions[base + i] = (sulfur_vec3f){(float)local.x, (float)local.y, (float)local.z};
        decal->normals[base + i] = (sulfur_vec3f){(float)normal.x, (float)normal.y, (float)normal.z};
        decal->texcoords[base + i] = (sulfur_vec2f){(float)(0.5 * (c.x / c.w + 1)), (float)(0.5 * (1 - c.y / c.w))};
        decal->colors[base + i] = (sulfur_vec4f){d->color.x, d->color.y, d->color.z, (float)alpha[i]};
    }
    for (uint32_t i = 1; i + 1 < count; ++i) {
        decal->indices[decal->index_count++] = base;
        decal->indices[decal->index_count++] = base + i;
        decal->indices[decal->index_count++] = base + i + 1;
    }
    decal->vertex_count += count;
    return SULFUR_STATUS_SUCCESS;
}

/* Whether a receiver's bounds, in scene space by `world`, lie entirely outside one projection plane. */
static bool decal_outside(sulfur_mat4d clip, sulfur_mat4d world, sulfur_aabbf box)
{
    const sulfur_mat4d to_clip = sulfur_mat4d_multiply(clip, world);
    unsigned outside[6] = {0};
    for (unsigned corner = 0; corner < 8; ++corner) {
        const double x = corner & 1U ? box.max.x : box.min.x, y = corner & 2U ? box.max.y : box.min.y;
        const double z = corner & 4U ? box.max.z : box.min.z;
        const double c[4] = {to_clip.m[0] * x + to_clip.m[1] * y + to_clip.m[2] * z + to_clip.m[3],
            to_clip.m[4] * x + to_clip.m[5] * y + to_clip.m[6] * z + to_clip.m[7],
            to_clip.m[8] * x + to_clip.m[9] * y + to_clip.m[10] * z + to_clip.m[11],
            to_clip.m[12] * x + to_clip.m[13] * y + to_clip.m[14] * z + to_clip.m[15]};
        outside[0] += c[0] + c[3] < 0;
        outside[1] += c[3] - c[0] < 0;
        outside[2] += c[1] + c[3] < 0;
        outside[3] += c[3] - c[1] < 0;
        outside[4] += c[2] < 0;
        outside[5] += c[3] - c[2] < 0;
    }
    for (unsigned i = 0; i < 6; ++i) {
        if (outside[i] == 8) {
            return true;
        }
    }
    return false;
}

static sulfur_status decal_build(sulfur_scene_decal *decal)
{
    sulfur_scene_instance *instance = decal->instance;
    const sulfur_scene_decal_description *d = &decal->description;
    decal->vertex_count = 0;
    decal->index_count = 0;
    sulfur_mat4d frame, inverse;
    sulfur_status status = decal_frame(decal, &frame);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(frame, &inverse);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4d clip = sulfur_mat4d_multiply(decal_projection(d), inverse);
    decal->origin = (sulfur_vec3d){frame.m[3], frame.m[7], frame.m[11]};
    sulfur_vec3d forward = {-frame.m[2], -frame.m[6], -frame.m[10]};
    status = sulfur_vec3d_normalize(forward, &forward);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t node = 0; d->active && node < instance->asset->node_count; ++node) {
        const uint64_t layers = instance->nodes[node].decal_layers ^ 1U;
        if (!instance->nodes[node].resolved_visible || (layers & d->receiver_include) == 0 ||
            (layers & d->receiver_exclude) != 0) {
            continue;
        }
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
        if (mesh == NULL || mesh->geometry.positions == NULL || mesh->geometry.indices == NULL) {
            continue;
        }
        const sulfur_mesh_asset *asset = &mesh->geometry;
        sulfur_mat4d world, geometry;
        status = sulfur_scene_instance_get_world_f64(instance, node, &world, &geometry);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_aabbf box = asset->bounds.box;
        if (box.min.x <= box.max.x && box.min.y <= box.max.y && box.min.z <= box.max.z &&
            decal_outside(clip, geometry, box)) {
            continue;
        }
        for (uint32_t s = 0; s < asset->section_count; ++s) {
            const sulfur_mesh_section *section = &asset->sections[s];
            if (section->topology != SULFUR_MESH_TRIANGLES || !sulfur_mesh_section_valid(asset, section)) {
                continue;
            }
            for (uint32_t t = 0; t + 2 < section->index_count; t += 3) {
                sulfur_vec3d corners[3];
                for (unsigned c = 0; c < 3; ++c) {
                    const sulfur_vec3f p = asset->positions[asset->indices[section->first_index + t + c]];
                    status = sulfur_transform_point_f64(geometry, (sulfur_vec3d){p.x, p.y, p.z}, &corners[c]);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        return status;
                    }
                }
                /* A reflecting geometry transform reverses the winding; keep faces outward. */
                if (sulfur_mat3d_determinant((sulfur_mat3d){{geometry.m[0], geometry.m[1], geometry.m[2],
                        geometry.m[4], geometry.m[5], geometry.m[6], geometry.m[8], geometry.m[9],
                        geometry.m[10]}}) < 0) {
                    const sulfur_vec3d swap = corners[1];
                    corners[1] = corners[2];
                    corners[2] = swap;
                }
                status = decal_triangle(decal, clip, decal->origin, forward, corners);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    decal->section = (sulfur_mesh_section){.topology = SULFUR_MESH_TRIANGLES, .index_count = decal->index_count,
        .material = 0, .double_sided = true};
    decal->asset = (sulfur_mesh_asset){.positions = decal->positions, .normals = decal->normals,
        .texcoords = decal->texcoords, .colors = decal->colors, .vertex_count = decal->vertex_count,
        .indices = decal->indices, .index_count = decal->index_count, .sections = &decal->section,
        .section_count = 1, .materials = &decal->material, .material_count = 1, .images = decal->images,
        .image_count = decal->description.image_count};
    return SULFUR_STATUS_SUCCESS;
}

/* Builds the decal's projected geometry on demand. It is rebuilt when the decal changes or the
   instance is evaluated with changes, so attached decals follow their occurrences. Positions are
   relative to `origin`, the decal frame's position in scene space. */
sulfur_status sulfur_scene_decal_geometry(const sulfur_scene_decal *decal, const sulfur_mesh_asset **geometry,
    sulfur_vec3d *origin, uint64_t *revision)
{
    if (decal == NULL || geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_decal *state = (sulfur_scene_decal *)decal;
    if (!state->built || state->built_revision != state->revision ||
        state->built_instance_revision != state->instance->revision) {
        const sulfur_status status = decal_build(state);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        state->built = true;
        state->built_revision = state->revision;
        state->built_instance_revision = state->instance->revision;
        ++state->geometry_revision;
    }
    *geometry = &state->asset;
    if (origin != NULL) {
        *origin = state->origin;
    }
    if (revision != NULL) {
        *revision = state->geometry_revision;
    }
    return SULFUR_STATUS_SUCCESS;
}

/* Runtime state capture and restoration. */

struct scene_state_section {
    uint32_t tag, version;
    unsigned char *data;
    size_t size;
};

struct sulfur_scene_state {
    struct scene_state_section *sections;
    size_t section_count;
    char **unsupported;
    size_t unsupported_count;
    unsigned char *serialized;
    size_t serialized_size;
};

enum { SCENE_STATE_BYTE_ORDER = 0x01020304, SCENE_INSTANCE_STATE_VERSION = 1 };
static const char scene_state_magic[8] = {'S', 'U', 'L', 'F', 'S', 'T', 'A', 'T'};

static uint64_t scene_state_hash(uint64_t hash, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t i = 0U; i < size; ++i) {
        hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
    }
    return hash;
}

sulfur_status sulfur_scene_state_create(sulfur_scene_state **state)
{
    if (state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = calloc(1U, sizeof(**state));
    return *state != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
}

void sulfur_scene_state_destroy(sulfur_scene_state *state)
{
    if (state == NULL) return;
    for (size_t i = 0U; i < state->section_count; ++i) free(state->sections[i].data);
    for (size_t i = 0U; i < state->unsupported_count; ++i) free(state->unsupported[i]);
    free(state->sections);
    free(state->unsupported);
    free(state->serialized);
    free(state);
}

static void scene_state_modified(sulfur_scene_state *state)
{
    free(state->serialized);
    state->serialized = NULL;
    state->serialized_size = 0U;
}

sulfur_status sulfur_scene_state_set_section(sulfur_scene_state *state, uint32_t tag, uint32_t version,
    const void *data, size_t size)
{
    if (state == NULL || tag == 0U || (size != 0U && data == NULL) || size > (size_t)UINT32_MAX * 16U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    unsigned char *copy = size != 0U ? malloc(size) : NULL;
    if (size != 0U && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (size != 0U) memcpy(copy, data, size);
    size_t index = 0U;
    while (index < state->section_count && state->sections[index].tag != tag) ++index;
    if (index == state->section_count) {
        struct scene_state_section *sections = realloc(state->sections, (state->section_count + 1U) * sizeof(*sections));
        if (sections == NULL) {
            free(copy);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        state->sections = sections;
        state->sections[state->section_count++] = (struct scene_state_section){0};
    }
    free(state->sections[index].data);
    state->sections[index] = (struct scene_state_section){tag, version, copy, size};
    scene_state_modified(state);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_state_get_section(const sulfur_scene_state *state, uint32_t tag, uint32_t *version,
    const void **data, size_t *size)
{
    if (state == NULL || data == NULL || size == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < state->section_count; ++i) {
        if (state->sections[i].tag == tag) {
            if (version != NULL) *version = state->sections[i].version;
            *data = state->sections[i].data;
            *size = state->sections[i].size;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    *data = NULL;
    *size = 0U;
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_scene_state_add_unsupported(sulfur_scene_state *state, const char *description)
{
    if (state == NULL || description == NULL || description[0] == '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < state->unsupported_count; ++i) {
        if (strcmp(state->unsupported[i], description) == 0) return SULFUR_STATUS_SUCCESS;
    }
    char **list = realloc(state->unsupported, (state->unsupported_count + 1U) * sizeof(*list));
    if (list == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    state->unsupported = list;
    size_t length = 0U;
    while (length < 1023U && description[length] != '\0') ++length;
    char *copy = malloc(length + 1U);
    if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(copy, description, length);
    copy[length] = '\0';
    state->unsupported[state->unsupported_count++] = copy;
    scene_state_modified(state);
    return SULFUR_STATUS_SUCCESS;
}

size_t sulfur_scene_state_unsupported_count(const sulfur_scene_state *state)
{
    return state != NULL ? state->unsupported_count : 0U;
}

const char *sulfur_scene_state_unsupported(const sulfur_scene_state *state, size_t index)
{
    return state != NULL && index < state->unsupported_count ? state->unsupported[index] : NULL;
}

struct scene_state_writer {
    unsigned char *data;
    size_t size, capacity;
    bool failed;
};

static void state_write(struct scene_state_writer *writer, const void *data, size_t size)
{
    if (writer->failed || size == 0U) return;
    if (writer->size + size > writer->capacity) {
        size_t capacity = writer->capacity < 256U ? 256U : writer->capacity;
        while (capacity < writer->size + size) capacity *= 2U;
        unsigned char *grown = realloc(writer->data, capacity);
        if (grown == NULL) {
            writer->failed = true;
            return;
        }
        writer->data = grown;
        writer->capacity = capacity;
    }
    memcpy(writer->data + writer->size, data, size);
    writer->size += size;
}

static void state_write_u32(struct scene_state_writer *writer, uint32_t value)
{
    state_write(writer, &value, sizeof(value));
}

static void state_write_u64(struct scene_state_writer *writer, uint64_t value)
{
    state_write(writer, &value, sizeof(value));
}

struct scene_state_reader {
    const unsigned char *data;
    size_t size, offset;
    bool failed;
};

static bool state_read(struct scene_state_reader *reader, void *out, size_t size)
{
    if (reader->failed || size > reader->size - reader->offset) {
        reader->failed = true;
        if (out != NULL && size != 0U) memset(out, 0, size);
        return false;
    }
    if (out != NULL && size != 0U) memcpy(out, reader->data + reader->offset, size);
    reader->offset += size;
    return true;
}

static uint32_t state_read_u32(struct scene_state_reader *reader)
{
    uint32_t value = 0U;
    (void)state_read(reader, &value, sizeof(value));
    return value;
}

static uint64_t state_read_u64(struct scene_state_reader *reader)
{
    uint64_t value = 0U;
    (void)state_read(reader, &value, sizeof(value));
    return value;
}

sulfur_status sulfur_scene_state_serialize(sulfur_scene_state *state, const void **data, size_t *size)
{
    if (state == NULL || data == NULL || size == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (state->serialized == NULL) {
        struct scene_state_writer writer = {0};
        state_write(&writer, scene_state_magic, sizeof(scene_state_magic));
        state_write_u32(&writer, SULFUR_SCENE_STATE_VERSION);
        state_write_u32(&writer, SCENE_STATE_BYTE_ORDER);
        state_write_u64(&writer, state->section_count);
        state_write_u64(&writer, state->unsupported_count);
        for (size_t i = 0U; i < state->section_count; ++i) {
            const struct scene_state_section *section = &state->sections[i];
            state_write_u32(&writer, section->tag);
            state_write_u32(&writer, section->version);
            state_write_u64(&writer, section->size);
            state_write(&writer, section->data, section->size);
        }
        for (size_t i = 0U; i < state->unsupported_count; ++i) {
            const size_t length = strlen(state->unsupported[i]);
            state_write_u64(&writer, length);
            state_write(&writer, state->unsupported[i], length);
        }
        const uint64_t hash = scene_state_hash(UINT64_C(14695981039346656037), writer.data, writer.size);
        state_write_u64(&writer, hash);
        if (writer.failed) {
            free(writer.data);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        state->serialized = writer.data;
        state->serialized_size = writer.size;
    }
    *data = state->serialized;
    *size = state->serialized_size;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_state_deserialize(const void *data, size_t size, sulfur_scene_state **state)
{
    if (data == NULL || state == NULL || size < sizeof(scene_state_magic) + 32U) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = NULL;
    uint64_t stored;
    memcpy(&stored, (const unsigned char *)data + size - sizeof(stored), sizeof(stored));
    if (memcmp(data, scene_state_magic, sizeof(scene_state_magic)) != 0 ||
        scene_state_hash(UINT64_C(14695981039346656037), data, size - sizeof(stored)) != stored) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_state_reader reader = {data, size - sizeof(stored), sizeof(scene_state_magic), false};
    const uint32_t version = state_read_u32(&reader), order = state_read_u32(&reader);
    if (version != SULFUR_SCENE_STATE_VERSION || order != SCENE_STATE_BYTE_ORDER) return SULFUR_STATUS_UNSUPPORTED;
    const uint64_t sections = state_read_u64(&reader), unsupported = state_read_u64(&reader);
    if (sections > 65536U || unsupported > 65536U) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene_state *result = NULL;
    sulfur_status status = sulfur_scene_state_create(&result);
    for (uint64_t i = 0U; i < sections && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t tag = state_read_u32(&reader), section_version = state_read_u32(&reader);
        const uint64_t length = state_read_u64(&reader);
        const size_t offset = reader.offset;
        if (reader.failed || tag == 0U || length > reader.size - reader.offset || !state_read(&reader, NULL, length)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else {
            status = sulfur_scene_state_set_section(result, tag, section_version, reader.data + offset, length);
        }
    }
    for (uint64_t i = 0U; i < unsupported && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint64_t length = state_read_u64(&reader);
        char text[1024];
        if (reader.failed || length == 0U || length >= sizeof(text) || !state_read(&reader, text, length)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else {
            text[length] = '\0';
            status = sulfur_scene_state_add_unsupported(result, text);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (reader.failed || reader.offset != reader.size)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_state_destroy(result);
        return status;
    }
    *state = result;
    return SULFUR_STATUS_SUCCESS;
}

struct definition_snapshot {
    sulfur_mat4f local;
    sulfur_mat4d local64;
    sulfur_vec3d placement_position;
    uint64_t placement_revision;
    uint32_t mesh, camera, light, material_count, morph_count;
    int32_t switch_choice;
    float camera_fov, background_transparency;
    sulfur_vec3f billboard_axis;
    sulfur_texture_transform texture_transform;
    sulfur_scene_navigation navigation;
    sulfur_fog fog;
    uint8_t overrides;
    bool placement_enabled, precise_local, visible, has_switch, has_texture_transform, has_camera_fov,
        has_navigation, has_fog, has_background_transparency, has_collision_enabled, collision_enabled,
        has_billboard_axis;
};

struct occurrence_snapshot {
    sulfur_mat4f local32;
    sulfur_mat4d local;
    sulfur_vec3d placement_position;
    uint64_t placement_revision, decal_layers;
    uint8_t overrides;
    bool placement_enabled, precise_local, visible, hidden, exclude_from_shadows;
};

static uint64_t scene_instance_signature(const sulfur_scene_instance *instance)
{
    const uint32_t occurrences = instance->asset->node_count;
    const uint32_t definitions = sulfur_scene_definition_slots(instance->asset);
    uint64_t hash = scene_state_hash(UINT64_C(14695981039346656037), &occurrences, sizeof(occurrences));
    hash = scene_state_hash(hash, &definitions, sizeof(definitions));
    const uint32_t counts[] = {instance->asset->material_count, instance->asset->light_count,
        instance->asset->camera_count, instance->resources.morph_offsets[occurrences],
        (uint32_t)instance->resources.material_offsets[occurrences]};
    hash = scene_state_hash(hash, counts, sizeof(counts));
    for (uint32_t i = 0U; i < occurrences; ++i) {
        hash = scene_state_hash(hash, &instance->nodes[i].parent, sizeof(instance->nodes[i].parent));
    }
    return hash;
}

sulfur_status sulfur_scene_instance_capture_state(const sulfur_scene_instance *instance, sulfur_scene_state *state)
{
    if (instance == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_asset *asset = instance->asset;
    const uint32_t occurrences = asset->node_count;
    const uint32_t definitions = sulfur_scene_definition_slots(asset);
    struct scene_state_writer writer = {0};
    state_write_u64(&writer, scene_instance_signature(instance));
    state_write_u32(&writer, (uint32_t)sizeof(struct occurrence_snapshot));
    state_write_u32(&writer, (uint32_t)sizeof(struct definition_snapshot));
    state_write_u32(&writer, (uint32_t)sizeof(sulfur_mesh_material));
    state_write_u32(&writer, (uint32_t)sizeof(sulfur_scene_light));
    state_write_u32(&writer, (uint32_t)sizeof(sulfur_scene_camera));
    state_write(&writer, &instance->time, sizeof(instance->time));
    state_write_u32(&writer, instance->material_variant);
    for (uint32_t i = 0U; i < occurrences; ++i) {
        struct occurrence_snapshot value;
        memset(&value, 0, sizeof(value));
        value.local32 = instance->local[i];
        if (instance->spatial != NULL) {
            const struct spatial_state *spatial = &instance->spatial[i];
            value.local = spatial->local;
            value.placement_enabled = spatial->placement.enabled;
            value.placement_position = spatial->placement.position;
            value.placement_revision = spatial->placement.revision;
            value.precise_local = spatial->precise_local;
        }
        value.overrides = instance->overrides != NULL ? instance->overrides[i] : 0U;
        value.visible = instance->nodes[i].visible;
        value.hidden = instance->nodes[i].hidden;
        value.exclude_from_shadows = instance->nodes[i].exclude_from_shadows;
        value.decal_layers = instance->nodes[i].decal_layers;
        state_write(&writer, &value, sizeof(value));
    }
    uint32_t edited = 0U;
    for (uint32_t i = 0U; instance->definitions != NULL && i < definitions; ++i) edited += instance->definitions[i] != NULL;
    state_write_u32(&writer, edited);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; edited != 0U && i < definitions; ++i) {
        const struct definition_state *edit = instance->definitions[i];
        if (edit == NULL) continue;
        const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, i);
        struct definition_snapshot value;
        memset(&value, 0, sizeof(value));
        value.local = edit->local;
        value.local64 = edit->local64;
        value.placement_enabled = edit->placement.enabled;
        value.placement_position = edit->placement.position;
        value.placement_revision = edit->placement.revision;
        value.mesh = edit->mesh;
        value.camera = edit->camera;
        value.light = edit->light;
        value.overrides = edit->overrides;
        value.precise_local = edit->precise_local;
        value.visible = edit->visible;
        value.has_switch = edit->has_switch;
        value.switch_choice = edit->switch_choice;
        value.has_texture_transform = edit->has_texture_transform;
        value.texture_transform = edit->texture_transform;
        value.has_camera_fov = edit->has_camera_fov;
        value.camera_fov = edit->camera_fov;
        value.has_navigation = edit->has_navigation;
        value.navigation = edit->navigation;
        value.has_fog = edit->has_fog;
        value.fog = edit->fog;
        value.has_background_transparency = edit->has_background_transparency;
        value.background_transparency = edit->background_transparency;
        value.has_collision_enabled = edit->has_collision_enabled;
        value.collision_enabled = edit->collision_enabled;
        value.has_billboard_axis = edit->has_billboard_axis;
        value.billboard_axis = edit->billboard_axis;
        value.material_count = edit->materials != NULL && mesh != NULL ? mesh->geometry.section_count : 0U;
        value.morph_count = edit->morphs != NULL && mesh != NULL ? mesh->morph_count : 0U;
        state_write_u32(&writer, i);
        state_write(&writer, &value, sizeof(value));
        state_write(&writer, edit->materials, value.material_count * sizeof(*edit->materials));
        state_write(&writer, edit->morphs, value.morph_count * sizeof(*edit->morphs));
        if (edit->morph_positions != NULL && status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_state_add_unsupported(state, "Scene: morph target position edits");
        }
        if (edit->textures != NULL && status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_state_add_unsupported(state, "Scene: definition texture image edits");
        }
        if (edit->background != NULL && status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_state_add_unsupported(state, "Scene: background gradient edits");
        }
    }
    for (uint32_t kind = 0U; kind < SULFUR_SCENE_BINDABLE_COUNT; ++kind) {
        state_write_u32(&writer, instance->bindings[kind].count);
        state_write(&writer, instance->bindings[kind].entries,
            instance->bindings[kind].count * sizeof(*instance->bindings[kind].entries));
    }
    const size_t morphs = instance->resources.morph_offsets[occurrences];
    const size_t slots = instance->resources.material_offsets[occurrences];
    state_write(&writer, instance->resources.morphs, morphs * sizeof(*instance->resources.morphs));
    state_write_u32(&writer, instance->resources.morph_overridden != NULL);
    state_write(&writer, instance->resources.morph_overridden,
        instance->resources.morph_overridden != NULL ? morphs * sizeof(*instance->resources.morph_overridden) : 0U);
    state_write(&writer, instance->resources.materials, slots * sizeof(*instance->resources.materials));
    state_write_u32(&writer, instance->resources.material_overridden != NULL);
    state_write(&writer, instance->resources.material_overridden,
        instance->resources.material_overridden != NULL ? slots * sizeof(*instance->resources.material_overridden) : 0U);
    uint32_t count = 0U;
    for (uint32_t i = 0U; instance->materials != NULL && i < asset->material_count; ++i) count += instance->materials[i] != NULL;
    state_write_u32(&writer, count);
    for (uint32_t i = 0U; count != 0U && i < asset->material_count; ++i) {
        if (instance->materials[i] == NULL) continue;
        state_write_u32(&writer, i);
        state_write(&writer, &instance->materials[i]->value, sizeof(instance->materials[i]->value));
    }
    count = 0U;
    for (uint32_t i = 0U; instance->section_materials != NULL && i < occurrences; ++i) {
        for (const struct section_material_edit *edit = instance->section_materials[i]; edit != NULL; edit = edit->next) ++count;
    }
    state_write_u32(&writer, count);
    for (uint32_t i = 0U; count != 0U && i < occurrences; ++i) {
        for (const struct section_material_edit *edit = instance->section_materials[i]; edit != NULL; edit = edit->next) {
            state_write_u32(&writer, i);
            state_write_u32(&writer, edit->section);
            state_write_u32(&writer, edit->back ? 1U : 0U);
            state_write(&writer, &edit->material.value, sizeof(edit->material.value));
        }
    }
    sulfur_scene_light *const *light_sets[2] = {instance->lights, instance->occurrence_lights};
    const uint32_t light_counts[2] = {asset->light_count, occurrences};
    for (uint32_t set = 0U; set < 2U; ++set) {
        count = 0U;
        for (uint32_t i = 0U; light_sets[set] != NULL && i < light_counts[set]; ++i) count += light_sets[set][i] != NULL;
        state_write_u32(&writer, count);
        for (uint32_t i = 0U; count != 0U && i < light_counts[set]; ++i) {
            if (light_sets[set][i] == NULL) continue;
            state_write_u32(&writer, i);
            state_write(&writer, light_sets[set][i], sizeof(sulfur_scene_light));
        }
    }
    sulfur_scene_camera *const *camera_sets[2] = {instance->cameras, instance->occurrence_cameras};
    const uint32_t camera_counts[2] = {asset->camera_count, occurrences};
    for (uint32_t set = 0U; set < 2U; ++set) {
        count = 0U;
        for (uint32_t i = 0U; camera_sets[set] != NULL && i < camera_counts[set]; ++i) count += camera_sets[set][i] != NULL;
        state_write_u32(&writer, count);
        for (uint32_t i = 0U; count != 0U && i < camera_counts[set]; ++i) {
            if (camera_sets[set][i] == NULL) continue;
            state_write_u32(&writer, i);
            state_write(&writer, camera_sets[set][i], sizeof(sulfur_scene_camera));
        }
    }
    state_write_u32(&writer, instance->camera_offset_count);
    state_write(&writer, instance->camera_offsets, instance->camera_offset_count * sizeof(*instance->camera_offsets));
    state_write(&writer, &instance->camera_animation, sizeof(instance->camera_animation));
    if (status == SULFUR_STATUS_SUCCESS && instance->mesh_edits != NULL) {
        for (uint32_t i = 0U; i < occurrences; ++i) {
            if (instance->mesh_edits[i] != NULL) {
                status = sulfur_scene_state_add_unsupported(state, "Scene: mesh attribute edits");
                break;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->environment_edited) {
        status = sulfur_scene_state_add_unsupported(state, "Scene: environment edits");
    }
    for (const sulfur_scene_particle_emitter *emitter = instance->particle_emitters;
         emitter != NULL && status == SULFUR_STATUS_SUCCESS; emitter = emitter->next) {
        if (emitter->count != 0U) status = sulfur_scene_state_add_unsupported(state, "Scene: live particle simulation");
    }
    if (status == SULFUR_STATUS_SUCCESS && instance->decals != NULL) {
        status = sulfur_scene_state_add_unsupported(state, "Scene: projected decals");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = writer.failed ? SULFUR_STATUS_ALLOCATION_FAILED :
            sulfur_scene_state_set_section(state, SULFUR_SCENE_STATE_TAG('S','C','N','I'), SCENE_INSTANCE_STATE_VERSION,
                writer.data, writer.size);
    }
    free(writer.data);
    return status;
}

static sulfur_status restore_light_set(sulfur_scene_instance *instance, sulfur_scene_light ***set, uint32_t count,
    struct scene_state_reader *reader, bool occurrences)
{
    const uint32_t captured = state_read_u32(reader);
    if (captured > count) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (*set != NULL) {
        for (uint32_t i = 0U; i < count; ++i) {
            free((*set)[i]);
            (*set)[i] = NULL;
        }
    }
    if (captured != 0U && *set == NULL) {
        *set = calloc(count, sizeof(**set));
        if (*set == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < captured; ++i) {
        const uint32_t index = state_read_u32(reader);
        sulfur_scene_light value;
        if (!state_read(reader, &value, sizeof(value)) || index >= count) return SULFUR_STATUS_INVALID_ARGUMENT;
        uint32_t light = index;
        if (occurrences && (sulfur_scene_instance_get_associations(instance, index, NULL, NULL, &light) !=
            SULFUR_STATUS_SUCCESS || light >= instance->asset->light_count)) return SULFUR_STATUS_INVALID_ARGUMENT;
        value.name = instance->asset->lights[light].name;
        (*set)[index] = malloc(sizeof(value));
        if ((*set)[index] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *(*set)[index] = value;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status restore_camera_set(sulfur_scene_instance *instance, sulfur_scene_camera ***set, uint32_t count,
    struct scene_state_reader *reader, bool occurrences)
{
    const uint32_t captured = state_read_u32(reader);
    if (captured > count) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (*set != NULL) {
        for (uint32_t i = 0U; i < count; ++i) {
            free((*set)[i]);
            (*set)[i] = NULL;
        }
    }
    if (captured != 0U && *set == NULL) {
        *set = calloc(count, sizeof(**set));
        if (*set == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < captured; ++i) {
        const uint32_t index = state_read_u32(reader);
        sulfur_scene_camera value;
        if (!state_read(reader, &value, sizeof(value)) || index >= count) return SULFUR_STATUS_INVALID_ARGUMENT;
        uint32_t camera = index;
        if (occurrences && (sulfur_scene_instance_get_associations(instance, index, NULL, &camera, NULL) !=
            SULFUR_STATUS_SUCCESS || camera >= instance->asset->camera_count)) return SULFUR_STATUS_INVALID_ARGUMENT;
        value.name = instance->asset->cameras[camera].name;
        (*set)[index] = malloc(sizeof(value));
        if ((*set)[index] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *(*set)[index] = value;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status validate_instance_state(const sulfur_scene_instance *instance, struct scene_state_reader *reader)
{
    const uint64_t signature = state_read_u64(reader);
    const uint32_t sizes[] = {state_read_u32(reader), state_read_u32(reader), state_read_u32(reader),
        state_read_u32(reader), state_read_u32(reader)};
    const uint32_t expected[] = {sizeof(struct occurrence_snapshot), sizeof(struct definition_snapshot),
        sizeof(sulfur_mesh_material), sizeof(sulfur_scene_light), sizeof(sulfur_scene_camera)};
    return !reader->failed && signature == scene_instance_signature(instance) &&
        memcmp(sizes, expected, sizeof(sizes)) == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

/* Checks every record against the instance before anything changes. */
static sulfur_status preflight_instance_state(const sulfur_scene_instance *instance, struct scene_state_reader reader)
{
    sulfur_status status = validate_instance_state(instance, &reader);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_scene_asset *asset = instance->asset;
    const uint32_t occurrences = asset->node_count, definitions = sulfur_scene_definition_slots(asset);
    (void)state_read(&reader, NULL, sizeof(double) + sizeof(uint32_t) +
        (size_t)occurrences * sizeof(struct occurrence_snapshot));
    const uint32_t edited = state_read_u32(&reader);
    if (edited > definitions) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < edited && !reader.failed; ++i) {
        const uint32_t index = state_read_u32(&reader);
        struct definition_snapshot value;
        (void)state_read(&reader, &value, sizeof(value));
        const sulfur_scene_mesh *mesh = index < definitions ? sulfur_scene_definition_mesh(instance, index) : NULL;
        if (index >= definitions || sulfur_scene_get_definition(asset->native_scene, index) == NULL ||
            (value.material_count != 0U && (mesh == NULL || value.material_count != mesh->geometry.section_count)) ||
            (value.morph_count != 0U && (mesh == NULL || value.morph_count != mesh->morph_count))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        (void)state_read(&reader, NULL, value.material_count * sizeof(uint64_t) + value.morph_count * sizeof(float));
    }
    for (uint32_t kind = 0U; kind < SULFUR_SCENE_BINDABLE_COUNT && !reader.failed; ++kind) {
        const uint32_t count = state_read_u32(&reader);
        if (count > occurrences) return SULFUR_STATUS_INVALID_ARGUMENT;
        for (uint32_t i = 0U; i < count; ++i) {
            sulfur_scene_binding binding;
            (void)state_read(&reader, &binding, sizeof(binding));
            if (binding.occurrence >= occurrences) return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return reader.failed ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_instance_restore_state(sulfur_scene_instance *instance, const sulfur_scene_state *state)
{
    const void *data;
    size_t size;
    uint32_t version;
    if (instance == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_scene_state_get_section(state, SULFUR_SCENE_STATE_TAG('S','C','N','I'), &version,
        &data, &size);
    if (status != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (version != SCENE_INSTANCE_STATE_VERSION) return SULFUR_STATUS_UNSUPPORTED;
    struct scene_state_reader reader = {data, size, 0U, false};
    status = preflight_instance_state(instance, reader);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    (void)validate_instance_state(instance, &reader);
    const sulfur_scene_asset *asset = instance->asset;
    const uint32_t occurrences = asset->node_count, definitions = sulfur_scene_definition_slots(asset);
    (void)state_read(&reader, &instance->time, sizeof(instance->time));
    instance->material_variant = state_read_u32(&reader);
    for (uint32_t i = 0U; i < occurrences; ++i) {
        struct occurrence_snapshot value;
        (void)state_read(&reader, &value, sizeof(value));
        if (instance->spatial == NULL && (value.precise_local || value.placement_enabled)) {
            status = enable_spatial(instance);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (instance->spatial != NULL) {
            struct spatial_state *spatial = &instance->spatial[i];
            spatial->local = value.precise_local ? value.local : sulfur_transform_widen_f32(value.local32);
            spatial->placement.enabled = value.placement_enabled;
            spatial->placement.position = value.placement_position;
            spatial->placement.revision = value.placement_revision;
            spatial->precise_local = value.precise_local;
        }
        if (instance->overrides != NULL) instance->overrides[i] = value.overrides;
        instance->nodes[i].visible = value.visible;
        instance->nodes[i].hidden = value.hidden;
        instance->nodes[i].exclude_from_shadows = value.exclude_from_shadows;
        instance->nodes[i].decal_layers = value.decal_layers;
        instance->local[i] = value.local32;
    }
    for (uint32_t i = 0U; instance->definitions != NULL && i < definitions; ++i) {
        struct definition_state *edit = instance->definitions[i];
        if (edit == NULL) continue;
        free(edit->materials);
        free(edit->morphs);
        edit->materials = NULL;
        edit->morphs = NULL;
        edit->overrides = 0U;
        edit->has_switch = edit->has_texture_transform = edit->has_camera_fov = edit->has_navigation = false;
        edit->has_fog = edit->has_background_transparency = edit->has_collision_enabled = false;
        edit->has_billboard_axis = false;
    }
    const uint32_t edited = state_read_u32(&reader);
    for (uint32_t i = 0U; i < edited && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = state_read_u32(&reader);
        struct definition_snapshot value;
        (void)state_read(&reader, &value, sizeof(value));
        struct definition_state *edit;
        status = get_mutable_definition(instance, index, &edit);
        if (status != SULFUR_STATUS_SUCCESS) break;
        edit->local = value.local;
        edit->local64 = value.local64;
        edit->placement.enabled = value.placement_enabled;
        edit->placement.position = value.placement_position;
        edit->placement.revision = value.placement_revision;
        edit->mesh = value.mesh;
        edit->camera = value.camera;
        edit->light = value.light;
        edit->overrides = value.overrides;
        edit->precise_local = value.precise_local;
        edit->visible = value.visible;
        edit->has_switch = value.has_switch;
        edit->switch_choice = value.switch_choice;
        edit->has_texture_transform = value.has_texture_transform;
        edit->texture_transform = value.texture_transform;
        edit->has_camera_fov = value.has_camera_fov;
        edit->camera_fov = value.camera_fov;
        edit->has_navigation = value.has_navigation;
        edit->navigation = value.navigation;
        edit->has_fog = value.has_fog;
        edit->fog = value.fog;
        edit->has_background_transparency = value.has_background_transparency;
        edit->background_transparency = value.background_transparency;
        edit->has_collision_enabled = value.has_collision_enabled;
        edit->collision_enabled = value.collision_enabled;
        edit->has_billboard_axis = value.has_billboard_axis;
        edit->billboard_axis = value.billboard_axis;
        if (value.material_count != 0U) {
            edit->materials = malloc(value.material_count * sizeof(*edit->materials));
            if (edit->materials == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        (void)state_read(&reader, edit->materials, value.material_count * sizeof(*edit->materials));
        if (value.morph_count != 0U && status == SULFUR_STATUS_SUCCESS) {
            edit->morphs = malloc(value.morph_count * sizeof(*edit->morphs));
            if (edit->morphs == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        (void)state_read(&reader, edit->morphs, value.morph_count * sizeof(*edit->morphs));
    }
    for (uint32_t kind = 0U; kind < SULFUR_SCENE_BINDABLE_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
        struct binding_stack *stack = &instance->bindings[kind];
        const uint32_t count = state_read_u32(&reader);
        void *entries = stack->entries;
        status = reserve(stack->entries, sizeof(*stack->entries), count, &stack->capacity, &entries);
        if (status == SULFUR_STATUS_SUCCESS) {
            stack->entries = entries;
            stack->count = count;
            (void)state_read(&reader, stack->entries, count * sizeof(*stack->entries));
        }
    }
    const size_t morphs = instance->resources.morph_offsets[occurrences];
    const size_t slots = instance->resources.material_offsets[occurrences];
    (void)state_read(&reader, instance->resources.morphs, morphs * sizeof(*instance->resources.morphs));
    if (state_read_u32(&reader) != 0U && status == SULFUR_STATUS_SUCCESS) {
        if (instance->resources.morph_overridden == NULL && morphs != 0U) {
            instance->resources.morph_overridden = calloc(morphs, sizeof(*instance->resources.morph_overridden));
            if (instance->resources.morph_overridden == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        (void)state_read(&reader, instance->resources.morph_overridden,
            morphs * sizeof(*instance->resources.morph_overridden));
    } else if (instance->resources.morph_overridden != NULL) {
        memset(instance->resources.morph_overridden, 0, morphs * sizeof(*instance->resources.morph_overridden));
    }
    (void)state_read(&reader, instance->resources.materials, slots * sizeof(*instance->resources.materials));
    if (state_read_u32(&reader) != 0U && status == SULFUR_STATUS_SUCCESS) {
        if (instance->resources.material_overridden == NULL && slots != 0U) {
            instance->resources.material_overridden = calloc(slots, sizeof(*instance->resources.material_overridden));
            if (instance->resources.material_overridden == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        (void)state_read(&reader, instance->resources.material_overridden,
            slots * sizeof(*instance->resources.material_overridden));
    } else if (instance->resources.material_overridden != NULL) {
        memset(instance->resources.material_overridden, 0, slots * sizeof(*instance->resources.material_overridden));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        clear_material_edits(instance);
        const uint32_t count = state_read_u32(&reader);
        for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint32_t index = state_read_u32(&reader);
            sulfur_mesh_material value;
            if (!state_read(&reader, &value, sizeof(value)) || index >= asset->material_count) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            sulfur_mesh_material_copy_references(&value, &asset->materials[index]);
            status = sulfur_scene_instance_set_shared_material(instance, index, &value);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t count = state_read_u32(&reader);
        for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint32_t occurrence = state_read_u32(&reader), section = state_read_u32(&reader);
            const bool back = state_read_u32(&reader) != 0U;
            sulfur_mesh_material value;
            const sulfur_mesh_material *base = NULL;
            uint32_t shared;
            uint64_t revision;
            if (!state_read(&reader, &value, sizeof(value)) || occurrence >= occurrences) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            status = back ? sulfur_scene_instance_resolve_back_material_at_revision(instance, occurrence, section,
                &shared, &base, &revision) : sulfur_scene_instance_resolve_material(instance, occurrence, section,
                &shared, &base);
            if (status == SULFUR_STATUS_SUCCESS && base != NULL) sulfur_mesh_material_copy_references(&value, base);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = back ? sulfur_scene_instance_set_occurrence_back_material(instance, occurrence, section, &value) :
                    sulfur_scene_instance_set_occurrence_material(instance, occurrence, section, &value);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restore_light_set(instance, &instance->lights, asset->light_count, &reader, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restore_light_set(instance, &instance->occurrence_lights, occurrences, &reader, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restore_camera_set(instance, &instance->cameras, asset->camera_count, &reader, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restore_camera_set(instance, &instance->occurrence_cameras, occurrences, &reader, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t count = state_read_u32(&reader);
        void *storage = instance->camera_offsets;
        status = reserve(instance->camera_offsets, sizeof(*instance->camera_offsets), count,
            &instance->camera_offset_capacity, &storage);
        if (status == SULFUR_STATUS_SUCCESS) {
            instance->camera_offsets = storage;
            instance->camera_offset_count = count;
            (void)state_read(&reader, instance->camera_offsets, count * sizeof(*instance->camera_offsets));
            (void)state_read(&reader, &instance->camera_animation, sizeof(instance->camera_animation));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (reader.failed || reader.offset != reader.size)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++instance->revision;
    ++instance->material_revision;
    ++instance->lighting_revision;
    ++instance->backdrop_revision;
    ++instance->mesh_revision;
    dirty_all(instance);
    return status;
}
