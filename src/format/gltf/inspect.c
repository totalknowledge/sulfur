#include "gltf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gltf_inspect(sulfur_gltf_document *document, sulfur_gltf_format format)
{
    const cgltf_data *p = document->parsed;
    document->info = (sulfur_gltf_information){
        .format = format, .version = p->asset.version, .min_version = p->asset.min_version,
        .generator = p->asset.generator, .copyright = p->asset.copyright,
        .extras = p->extras.data, .asset_extras = p->asset.extras.data,
        .default_scene = p->scene != NULL ? (size_t)(p->scene - p->scenes) : SULFUR_GLTF_NO_INDEX,
        .extensions_used_count = p->extensions_used_count, .extensions_required_count = p->extensions_required_count,
        .counts = {
            [SULFUR_GLTF_SCENE] = p->scenes_count, [SULFUR_GLTF_NODE] = p->nodes_count,
            [SULFUR_GLTF_MESH] = p->meshes_count, [SULFUR_GLTF_MATERIAL] = p->materials_count,
            [SULFUR_GLTF_TEXTURE] = p->textures_count, [SULFUR_GLTF_IMAGE] = p->images_count,
            [SULFUR_GLTF_SAMPLER] = p->samplers_count, [SULFUR_GLTF_CAMERA] = p->cameras_count,
            [SULFUR_GLTF_SKIN] = p->skins_count, [SULFUR_GLTF_ANIMATION] = p->animations_count,
            [SULFUR_GLTF_BUFFER] = p->buffers_count, [SULFUR_GLTF_BUFFER_VIEW] = p->buffer_views_count,
            [SULFUR_GLTF_ACCESSOR] = p->accessors_count,
            [SULFUR_GLTF_MATERIAL_VARIANT] = p->variants_count,
        },
    };
    for (size_t pass = 0; pass < 2; ++pass) {
        const bool required = pass == 0;
        const size_t count = required ? p->extensions_required_count : p->extensions_used_count;
        char **extensions = required ? p->extensions_required : p->extensions_used;
        for (size_t i = 0; i < count; ++i) {
            const char *extension = extensions[i];
            if (strcmp(extension, "KHR_mesh_quantization") == 0 ||
                strcmp(extension, "KHR_meshopt_compression") == 0 ||
                strcmp(extension, "EXT_meshopt_compression") == 0 ||
                strcmp(extension, "EXT_mesh_gpu_instancing") == 0 ||
                strcmp(extension, "EXT_texture_webp") == 0 ||
                strcmp(extension, "KHR_texture_basisu") == 0 ||
                strcmp(extension, "KHR_draco_mesh_compression") == 0 ||
                strcmp(extension, "KHR_texture_transform") == 0 || strcmp(extension, "KHR_materials_unlit") == 0 ||
                strcmp(extension, "KHR_lights_punctual") == 0 ||
                strcmp(extension, "KHR_materials_emissive_strength") == 0 ||
                strcmp(extension, "KHR_materials_ior") == 0 ||
                strcmp(extension, "KHR_materials_specular") == 0 ||
                strcmp(extension, "KHR_materials_clearcoat") == 0 ||
                strcmp(extension, "KHR_materials_sheen") == 0 ||
                strcmp(extension, "KHR_materials_anisotropy") == 0 ||
                strcmp(extension, "KHR_materials_transmission") == 0 ||
                strcmp(extension, "KHR_materials_volume") == 0 ||
                strcmp(extension, "KHR_materials_iridescence") == 0 ||
                strcmp(extension, "KHR_materials_dispersion") == 0 ||
                strcmp(extension, "KHR_materials_variants") == 0 ||
                strcmp(extension, "KHR_animation_pointer") == 0 ||
                strcmp(extension, "KHR_materials_pbrSpecularGlossiness") == 0 ||
                strcmp(extension, "KHR_node_visibility") == 0 ||
                strcmp(extension, "KHR_materials_diffuse_transmission") == 0 ||
                strcmp(extension, "KHR_materials_scatter") == 0 ||
                strcmp(extension, "KHR_xmp_json_ld") == 0) {
                continue;
            }
            gltf_failure(&document->warning, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i,
                required ? "extensionsRequired" : "extensionsUsed", SULFUR_ASSET_FAILURE_NONE,
                required ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_SUCCESS,
                required ? "Required glTF extension is unsupported" : "Optional glTF extension is outside core support");
            snprintf(document->warning.asset.reference, sizeof(document->warning.asset.reference), "%s", extension);
            snprintf(document->warning.asset.source, sizeof(document->warning.asset.source), "%s",
                document->source != NULL ? document->source : "");
            return;
        }
    }
}

sulfur_status gltf_validate_material_variants(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    const size_t count = data->variants_count;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    if (count > UINT32_MAX || count > document->budget.limits.max_temporary_bytes - document->budget.temporary) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, SULFUR_GLTF_NO_INDEX, "KHR_materials_variants",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Material variant table exceeds conversion limits");
    }
    uint8_t *seen = calloc(count, sizeof(*seen));
    if (seen == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < data->meshes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_mesh *mesh = &data->meshes[i];
        for (size_t j = 0; j < mesh->primitives_count && status == SULFUR_STATUS_SUCCESS; ++j) {
            const cgltf_primitive *primitive = &mesh->primitives[j];
            for (size_t k = 0; k < primitive->mappings_count; ++k) {
                if ((k & 1023U) == 0U) {
                    status = gltf_checkpoint(document, diagnostic);
                    if (status != SULFUR_STATUS_SUCCESS) break;
                }
                const cgltf_material_mapping *mapping = &primitive->mappings[k];
                if (mapping->material == NULL || mapping->variant >= count || seen[mapping->variant]) {
                    status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_variants",
                        SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                        "A primitive must map each variant to at most one valid material");
                    break;
                }
                seen[mapping->variant] = 1;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                for (size_t k = 0; k < primitive->mappings_count; ++k) {
                    seen[primitive->mappings[k].variant] = 0;
                }
            }
        }
    }
    free(seen);
    return status;
}

sulfur_status sulfur_gltf_document_validate(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    if (diagnostic != NULL) {
        *diagnostic = document != NULL ? document->warning : (sulfur_gltf_diagnostic){0};
    }
    return document == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : document->warning.asset.status;
}

const sulfur_gltf_diagnostic *sulfur_gltf_get_diagnostic(const sulfur_gltf_document *document)
{
    return document != NULL && document->warning.kind != SULFUR_GLTF_DIAGNOSTIC_NONE ? &document->warning : NULL;
}

const sulfur_gltf_information *sulfur_gltf_get_information(const sulfur_gltf_document *document)
{
    return document != NULL ? &document->info : NULL;
}

const char *sulfur_gltf_get_json(const sulfur_gltf_document *document, size_t *size)
{
    if (size != NULL) {
        *size = document != NULL ? document->parsed->json_size : 0;
    }
    return document != NULL ? document->parsed->json : NULL;
}

const char *sulfur_gltf_get_extension(const sulfur_gltf_document *document, bool required, size_t index)
{
    if (document == NULL) {
        return NULL;
    }
    const cgltf_data *p = document->parsed;
    return required ? (index < p->extensions_required_count ? p->extensions_required[index] : NULL) :
        (index < p->extensions_used_count ? p->extensions_used[index] : NULL);
}

sulfur_status sulfur_gltf_get_object(const sulfur_gltf_document *document, sulfur_gltf_object_kind kind,
    size_t index, sulfur_gltf_object_information *info)
{
    if (document == NULL || info == NULL || (unsigned)kind >= SULFUR_GLTF_OBJECT_COUNT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->info.counts[kind]) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_data *p = document->parsed;
#define OBJECT(objects, count) (sulfur_gltf_object_information){p->objects[index].name, p->objects[index].extras.data, count}
    switch (kind) {
    case SULFUR_GLTF_SCENE: *info = OBJECT(scenes, p->scenes[index].nodes_count); break;
    case SULFUR_GLTF_NODE: *info = OBJECT(nodes, p->nodes[index].children_count); break;
    case SULFUR_GLTF_MESH: *info = OBJECT(meshes, p->meshes[index].primitives_count); break;
    case SULFUR_GLTF_MATERIAL_VARIANT: *info = OBJECT(variants, 0); break;
    case SULFUR_GLTF_MATERIAL: *info = OBJECT(materials, 0); break;
    case SULFUR_GLTF_TEXTURE: *info = OBJECT(textures, 0); break;
    case SULFUR_GLTF_IMAGE: *info = OBJECT(images, 0); break;
    case SULFUR_GLTF_SAMPLER: *info = OBJECT(samplers, 0); break;
    case SULFUR_GLTF_CAMERA: *info = OBJECT(cameras, 0); break;
    case SULFUR_GLTF_SKIN: *info = OBJECT(skins, p->skins[index].joints_count); break;
    case SULFUR_GLTF_ANIMATION: *info = OBJECT(animations, p->animations[index].channels_count); break;
    case SULFUR_GLTF_BUFFER: *info = OBJECT(buffers, 0); break;
    case SULFUR_GLTF_BUFFER_VIEW: *info = OBJECT(buffer_views, 0); break;
    case SULFUR_GLTF_ACCESSOR: *info = OBJECT(accessors, 0); break;
    case SULFUR_GLTF_OBJECT_COUNT: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
#undef OBJECT
    return SULFUR_STATUS_SUCCESS;
}

static const cgltf_primitive *find_primitive(const cgltf_data *p, size_t mesh, size_t primitive)
{
    if (mesh >= p->meshes_count || primitive >= p->meshes[mesh].primitives_count) {
        return NULL;
    }
    return &p->meshes[mesh].primitives[primitive];
}

sulfur_status sulfur_gltf_get_node_links(const sulfur_gltf_document *document, size_t index,
    sulfur_gltf_node_links *links)
{
    if (document == NULL || links == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_data *data = document->parsed;
    if (index >= data->nodes_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_node *node = &data->nodes[index];
    *links = (sulfur_gltf_node_links){
        .mesh = node->mesh != NULL ? (size_t)(node->mesh - data->meshes) : SULFUR_GLTF_NO_INDEX,
        .camera = node->camera != NULL ? (size_t)(node->camera - data->cameras) : SULFUR_GLTF_NO_INDEX,
        .skin = node->skin != NULL ? (size_t)(node->skin - data->skins) : SULFUR_GLTF_NO_INDEX};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_animation_channel(const sulfur_gltf_document *document, size_t animation,
    size_t channel, sulfur_gltf_animation_channel *target)
{
    if (document == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_data *data = document->parsed;
    if (animation >= data->animations_count || channel >= data->animations[animation].channels_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_animation_channel *source = &data->animations[animation].channels[channel];
    sulfur_gltf_animation_path path;
    switch (source->target_path) {
    case cgltf_animation_path_type_translation: path = SULFUR_GLTF_TRANSLATION; break;
    case cgltf_animation_path_type_rotation: path = SULFUR_GLTF_ROTATION; break;
    case cgltf_animation_path_type_scale: path = SULFUR_GLTF_SCALE; break;
    case cgltf_animation_path_type_weights: path = SULFUR_GLTF_WEIGHTS; break;
    case cgltf_animation_path_type_pointer: path = SULFUR_GLTF_POINTER; break;
    default: return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->sampler == NULL || source->sampler->input == NULL || source->sampler->output == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = (sulfur_gltf_animation_channel){
        .node = source->target_node != NULL ? (size_t)(source->target_node - data->nodes) : SULFUR_GLTF_NO_INDEX,
        .input_accessor = (size_t)(source->sampler->input - data->accessors),
        .output_accessor = (size_t)(source->sampler->output - data->accessors), .path = path};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_primitive(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    sulfur_gltf_primitive_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_data *p = document->parsed;
    const cgltf_primitive *entry = find_primitive(p, mesh, primitive);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *info = (sulfur_gltf_primitive_information){.mode = (unsigned)(entry->type - cgltf_primitive_type_points),
        .indices = entry->indices != NULL ? (size_t)(entry->indices - p->accessors) : SULFUR_GLTF_NO_INDEX,
        .material = entry->material != NULL ? (size_t)(entry->material - p->materials) : SULFUR_GLTF_NO_INDEX,
        .attribute_count = entry->attributes_count, .morph_target_count = entry->targets_count,
        .extras = entry->extras.data};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_attribute(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    size_t attribute, const char **semantic, size_t *accessor)
{
    if (document == NULL || semantic == NULL || accessor == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_primitive *entry = find_primitive(document->parsed, mesh, primitive);
    if (entry == NULL || attribute >= entry->attributes_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *semantic = entry->attributes[attribute].name;
    *accessor = (size_t)(entry->attributes[attribute].data - document->parsed->accessors);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_morph_attribute(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    size_t target, size_t attribute, const char **semantic, size_t *accessor)
{
    if (document == NULL || semantic == NULL || accessor == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_primitive *source = find_primitive(document->parsed, mesh, primitive);
    if (source == NULL || target >= source->targets_count || attribute >= source->targets[target].attributes_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_attribute *value = &source->targets[target].attributes[attribute];
    *semantic = value->name;
    *accessor = (size_t)(value->data - document->parsed->accessors);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_buffer(const sulfur_gltf_document *document, size_t index, sulfur_gltf_buffer_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->parsed->buffers_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_buffer *p = &document->parsed->buffers[index];
    const gltf_buffer *buffer = &document->buffers[index];
    *info = (sulfur_gltf_buffer_information){p->name, p->uri, buffer->resource.data, p->size, buffer->resolved, buffer->effective};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_buffer_view(const sulfur_gltf_document *document, size_t index, sulfur_gltf_buffer_view_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->parsed->buffer_views_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_buffer_view *p = &document->parsed->buffer_views[index];
    *info = (sulfur_gltf_buffer_view_information){
        .name = p->name, .buffer = (size_t)(p->buffer - document->parsed->buffers),
        .offset = p->offset, .size = p->size, .stride = p->stride, .compressed = p->has_meshopt_compression,
        .target = p->type == cgltf_buffer_view_type_indices ? SULFUR_GLTF_BUFFER_INDICES :
            p->type == cgltf_buffer_view_type_vertices ? SULFUR_GLTF_BUFFER_ATTRIBUTES : SULFUR_GLTF_BUFFER_GENERIC,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_get_accessor(const sulfur_gltf_document *document, size_t index, sulfur_gltf_accessor_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->parsed->accessors_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_accessor *p = &document->parsed->accessors[index];
    *info = (sulfur_gltf_accessor_information){.name = p->name, .component_type = gltf_component(p->component_type),
        .element_type = (sulfur_gltf_element_type)(p->type - cgltf_type_scalar),
        .view = p->buffer_view != NULL ? (size_t)(p->buffer_view - document->parsed->buffer_views) : SULFUR_GLTF_NO_INDEX,
        .offset = p->offset, .count = p->count, .components = cgltf_num_components(p->type), .stride = p->stride,
        .sparse_count = p->is_sparse ? p->sparse.count : 0, .normalized = p->normalized};
    return SULFUR_STATUS_SUCCESS;
}
