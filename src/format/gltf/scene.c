#include "gltf_internal.h"
#include "dispatch.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct scene_node_entry {
    uint32_t source, definition;
} scene_node_entry;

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
    node->local = sulfur_mat4f_mul(sulfur_transform_translation_f32(node->rest.translation),
        sulfur_mat4f_mul(rotation, sulfur_transform_scale_f32(node->rest.scale)));
    return sulfur_transform_is_affine_f32(node->local) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

typedef struct scene_mesh_resource {
    sulfur_mesh *mesh;
    sulfur_mesh_mappings mappings;
} scene_mesh_resource;

static void release_mesh(void *owned)
{
    scene_mesh_resource *resource = owned;
    sulfur_mesh_destroy(resource->mesh);
    free(resource);
}

static sulfur_status add_mesh(sulfur_scene *scene, const sulfur_gltf_document *document, size_t source,
    size_t *remaining, size_t temporary, sulfur_gltf_diagnostic *diagnostic, uint32_t *index)
{
    const size_t registration_bytes = sizeof(scene_mesh_resource) + 8 * sizeof(sulfur_scene_mesh);
    if (*remaining <= registration_bytes || temporary == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_mesh_limits limits = {.max_retained_bytes = *remaining - registration_bytes,
        .max_temporary_bytes = temporary};
    sulfur_mesh *mesh = NULL;
    sulfur_status status = gltf_build_geometry(document, source, &limits, diagnostic, &mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    gltf_assign_materials(document, mesh);
    scene_mesh_resource *resource = malloc(sizeof(*resource));
    if (resource == NULL) {
        sulfur_mesh_destroy(mesh);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    resource->mesh = mesh;
    (void)sulfur_mesh_get_mappings(mesh, &resource->mappings);
    status = sulfur_scene_own_resource(scene, resource, release_mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_mesh(resource);
        return status;
    }
    sulfur_mesh_memory memory;
    (void)sulfur_mesh_get_memory(mesh, &memory);
    *remaining -= memory.retained_bytes + registration_bytes;
    sulfur_mesh_asset geometry = *sulfur_mesh_view(mesh);
    geometry.materials = document->images->materials;
    geometry.material_count = document->images->material_count;
    geometry.images = document->images != NULL ? document->images->entries : NULL;
    geometry.image_count = document->images != NULL ? document->images->count : 0;
    const sulfur_scene_mesh descriptor = {.geometry = geometry, .source_mappings = &resource->mappings,
        .name = geometry.section_count != 0 ? geometry.sections[0].object : NULL};
    return sulfur_scene_add_mesh(scene, &descriptor, index);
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
    size_t remaining, sulfur_gltf_diagnostic *diagnostic, const sulfur_gltf_scene_sources **out)
{
    const cgltf_data *data = document->parsed;
    size_t bytes = sizeof(gltf_source_tables), channels = 0, visited = 0;
    if (remaining < bytes || count > (remaining - bytes) / sizeof(sulfur_gltf_scene_source_node)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bytes += count * sizeof(sulfur_gltf_scene_source_node);
    const size_t channel_limit = (remaining - bytes) / sizeof(sulfur_gltf_scene_source_channel);
    for (size_t i = 0; i < data->animations_count; ++i) {
        const cgltf_animation *animation = &data->animations[i];
        for (size_t j = 0; j < animation->channels_count; ++j) {
            const cgltf_node *target = animation->channels[j].target_node;
            if (target != NULL && definitions[target - data->nodes] != UINT32_MAX) {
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
            const cgltf_node *target = animation->channels[j].target_node;
            if (target == NULL || definitions[target - data->nodes] == UINT32_MAX) {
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
        .channels = tables->channels, .channel_count = channel};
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
    if (nodes > GLTF_MAX_NODES || meshes > UINT32_MAX || meshes > SIZE_MAX / sizeof(uint32_t) ||
        !asset_charge(&temporary, nodes * (sizeof(scene_node_entry) + 2 * sizeof(uint32_t)), limits.max_temporary_bytes) ||
        !asset_charge(&temporary, meshes * sizeof(uint32_t), limits.max_temporary_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, selection, "scenes",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Scene exceeds conversion limits");
    }
    scene_node_entry *order = nodes != 0 ? calloc(nodes, sizeof(*order)) : NULL;
    uint32_t *definitions = nodes != 0 ? malloc(nodes * sizeof(*definitions)) : NULL;
    uint32_t *children = nodes != 0 ? malloc(nodes * sizeof(*children)) : NULL;
    uint32_t *mesh_indices = meshes != 0 ? calloc(meshes, sizeof(*mesh_indices)) : NULL;
    sulfur_scene *scene = NULL;
    if ((nodes != 0 && (order == NULL || definitions == NULL || children == NULL)) ||
        (meshes != 0 && mesh_indices == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }

    if (nodes != 0) {
        memset(definitions, 0xff, nodes * sizeof(*definitions));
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
    bool cameras = false, skins = false, morphs = false;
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
        cameras |= source->camera != NULL;
        skins |= source->skin != NULL;
        status = gltf_node_transform(source, &node);
        if (status != SULFUR_STATUS_SUCCESS) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, source_index, "nodes.transform",
                SULFUR_ASSET_FAILURE_NONE, status, "Node transform is not a finite, decomposable affine transform");
            break;
        }
        if (source->mesh != NULL) {
            const size_t mesh = (size_t)(source->mesh - data->meshes);
            if (mesh_indices[mesh] == 0) {
                for (size_t primitive = 0; primitive < source->mesh->primitives_count; ++primitive) {
                    const cgltf_primitive *item = &source->mesh->primitives[primitive];
                    morphs |= item->targets_count != 0;
                }
                size_t remaining = limits.max_retained_bytes - retained;
                uint32_t index;
                status = add_mesh(scene, document, mesh, &remaining, limits.max_temporary_bytes - temporary,
                    diagnostic, &index);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                retained = limits.max_retained_bytes - remaining;
                mesh_indices[mesh] = index + 1;
            }
            node.mesh = mesh_indices[mesh] - 1;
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
    for (size_t i = count; i != 0 && status == SULFUR_STATUS_SUCCESS; --i) {
        const scene_node_entry entry = order[i - 1];
        const cgltf_node *source = &data->nodes[entry.source];
        for (size_t j = 0; j < source->children_count; ++j) {
            children[j] = definitions[source->children[j] - data->nodes];
        }
        status = sulfur_scene_set_definition_children(scene, entry.definition, children, (uint32_t)source->children_count);
    }
    for (size_t i = 0; i < selected->nodes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t root;
        status = sulfur_scene_instantiate(scene, order[i].definition, UINT32_MAX, &root);
    }
    const sulfur_gltf_scene_sources *metadata = NULL;
    if (status == SULFUR_STATUS_SUCCESS && sources != NULL) {
        status = retain_sources(scene, document, selection, order, count, definitions,
            limits.max_retained_bytes - retained, diagnostic, &metadata);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_checkpoint(document, diagnostic);
    }

cleanup:
    free(mesh_indices);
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
        if (warning.kind == SULFUR_GLTF_DIAGNOSTIC_NONE &&
            (cameras || skins || morphs || data->animations_count != 0)) {
            gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, selection, "scenes",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_SUCCESS, "");
            snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s", document->source);
            snprintf(diagnostic->asset.reason, sizeof(diagnostic->asset.reason),
                "Static scene published. Authored data outside static rendering:%s%s%s%s",
                cameras ? " cameras" : "", skins ? " skins" : "",
                morphs ? " morph targets" : "", data->animations_count != 0 ? " animations" : "");
        }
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
