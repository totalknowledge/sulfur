#include "gltf_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { POSITION, NORMAL, TEXCOORD, COLOR, TANGENT, STREAM_COUNT };

static unsigned stream_kind(cgltf_attribute_type type)
{
    switch (type) {
    case cgltf_attribute_type_position: return POSITION;
    case cgltf_attribute_type_normal: return NORMAL;
    case cgltf_attribute_type_texcoord: return TEXCOORD;
    case cgltf_attribute_type_color: return COLOR;
    case cgltf_attribute_type_tangent: return TANGENT;
    default: return STREAM_COUNT;
    }
}

static int compare_attribute_sets(const void *left, const void *right)
{
    const sulfur_mesh_input_attribute_set *a = left, *b = right;
    if (a->kind != b->kind) {
        return a->kind < b->kind ? -1 : 1;
    }
    return a->set < b->set ? -1 : a->set > b->set;
}

enum { GLTF_NO_NORMAL_TEXCOORD = -1, GLTF_MULTIPLE_NORMAL_TEXCOORDS = -2 };

static int normal_texcoord(const cgltf_material *material)
{
    if (material == NULL || material->unlit) return GLTF_NO_NORMAL_TEXCOORD;
    if (material->normal_texture.texture != NULL) return gltf_texcoord(&material->normal_texture);
    const cgltf_texture_view *coat = &material->clearcoat.clearcoat_normal_texture;
    return coat->texture != NULL ? gltf_texcoord(coat) : GLTF_NO_NORMAL_TEXCOORD;
}

static int primitive_normal_texcoord(const cgltf_primitive *primitive)
{
    int selected = normal_texcoord(primitive->material);
    for (size_t i = 0; i < primitive->mappings_count; ++i) {
        const int alternative = normal_texcoord(primitive->mappings[i].material);
        if (alternative != GLTF_NO_NORMAL_TEXCOORD) {
            if (selected != GLTF_NO_NORMAL_TEXCOORD && selected != alternative) {
                return GLTF_MULTIPLE_NORMAL_TEXCOORDS;
            }
            selected = alternative;
        }
    }
    return selected;
}

static sulfur_status primitive_batch(const sulfur_gltf_document *document, const cgltf_primitive *primitive,
    size_t temporary_limit, uint32_t position_offset, sulfur_mesh_batch *batch, void **storage, size_t *bytes)
{
    static const sulfur_mesh_input_topology modes[] = {
        [cgltf_primitive_type_points] = SULFUR_MESH_INPUT_POINTS,
        [cgltf_primitive_type_lines] = SULFUR_MESH_INPUT_LINES,
        [cgltf_primitive_type_line_loop] = SULFUR_MESH_INPUT_LINE_LOOP,
        [cgltf_primitive_type_line_strip] = SULFUR_MESH_INPUT_LINE_STRIP,
        [cgltf_primitive_type_triangles] = SULFUR_MESH_INPUT_TRIANGLES,
        [cgltf_primitive_type_triangle_strip] = SULFUR_MESH_INPUT_TRIANGLE_STRIP,
        [cgltf_primitive_type_triangle_fan] = SULFUR_MESH_INPUT_TRIANGLE_FAN,
    };
    if (primitive->type <= cgltf_primitive_type_invalid || primitive->type >= cgltf_primitive_type_max_enum) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_accessor *position = NULL;
    bool has_normal = false, has_joints = false, has_weights = false;
    uint32_t extra_count = 0;
    for (size_t i = 0; i < primitive->attributes_count; ++i) {
        const cgltf_attribute *attribute = &primitive->attributes[i];
        const unsigned kind = stream_kind(attribute->type);
        if (kind == POSITION) {
            if (position != NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            position = attribute->data;
        } else if (kind == NORMAL) {
            has_normal = true;
        } else if (attribute->type == cgltf_attribute_type_joints) {
            has_joints = true;
        } else if (attribute->type == cgltf_attribute_type_weights) {
            has_weights = true;
        } else if (kind == TEXCOORD || kind == COLOR) {
            if (attribute->index < 0 || extra_count == UINT32_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            extra_count += attribute->index != 0;
        }
    }
    if (position == NULL) {
        return primitive->has_draco_mesh_compression ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!position->has_min || !position->has_max) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t count = position->count;
    const bool skin = has_joints && has_weights;
    const bool morph = primitive->targets_count != 0;
    const bool mappings = skin || morph;
    const size_t decoded_indices = primitive->draco_mesh_compression.decoded_indices_count;
    const size_t index_count = decoded_indices != 0 ? decoded_indices : primitive->indices != NULL ? primitive->indices->count : 0;
    if (count > UINT32_MAX || index_count > UINT32_MAX ||
        extra_count > temporary_limit / sizeof(sulfur_mesh_input_attribute_set)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t set_bytes = (size_t)extra_count * sizeof(sulfur_mesh_input_attribute_set);
    if (index_count > (temporary_limit - set_bytes) / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t size = set_bytes + index_count * sizeof(uint32_t);
    size_t mapping_bytes = 0;
    if (mappings) {
        if (count > (temporary_limit - size) / sizeof(sulfur_mesh_vertex_source)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        mapping_bytes = count * sizeof(sulfur_mesh_vertex_source);
        size += mapping_bytes;
    }
    static const unsigned widths[] = {3, 3, 2, 4, 4};
    const int uv = primitive_normal_texcoord(primitive);
    const bool use_tangents = has_normal && uv != GLTF_MULTIPLE_NORMAL_TEXCOORDS &&
        (primitive->mappings_count == 0 || normal_texcoord(primitive->material) >= 0 || uv <= 0);
    for (size_t i = 0; i < primitive->attributes_count; ++i) {
        const cgltf_attribute *attribute = &primitive->attributes[i];
        const unsigned kind = stream_kind(attribute->type);
        if (kind == STREAM_COUNT || (kind == TANGENT && !use_tangents)) {
            continue;
        }
        if (attribute->data->count != count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t width = widths[kind] * sizeof(float);
        if (count > (temporary_limit - size) / width) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        size += count * width;
    }
    *bytes = size;
    if (batch == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    *storage = malloc(size);
    if (*storage == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_mesh_input_attribute_set *sets = *storage;
    unsigned char *next = (unsigned char *)*storage + set_bytes;
    const cgltf_accessor *accessors = document->parsed->accessors;
    if (mappings) {
        if (count > UINT32_MAX - position_offset) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_mesh_vertex_source *sources = (sulfur_mesh_vertex_source *)next;
        for (uint32_t i = 0; i < count; ++i) {
            sources[i] = (sulfur_mesh_vertex_source){.position = position_offset + i, .control_point = i,
                .skin = skin ? i : UINT32_MAX, .morph = morph ? i : UINT32_MAX};
        }
        batch->position_sources = sources;
        batch->position_source_count = (uint32_t)count;
        next += mapping_bytes;
    }
    batch->topology = decoded_indices != 0 ? SULFUR_MESH_INPUT_TRIANGLES : modes[primitive->type];
    batch->corner_count = (uint32_t)(index_count != 0 ? index_count : count);
    if (decoded_indices != 0) {
        batch->vertices = primitive->draco_mesh_compression.decoded_indices;
        next += index_count * sizeof(uint32_t);
    } else if (primitive->indices != NULL) {
        uint32_t *indices = (uint32_t *)next;
        const sulfur_status status = sulfur_gltf_accessor_read_u32(document, (size_t)(primitive->indices - accessors),
            0, index_count, indices, index_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        batch->vertices = indices;
        next += index_count * sizeof(*indices);
    }
    sulfur_mesh_attribute *attributes[] = {&batch->positions, &batch->normals, &batch->texcoords,
        &batch->colors, &batch->tangents};
    uint32_t extra = 0;
    for (size_t i = 0; i < primitive->attributes_count; ++i) {
        const cgltf_attribute *attribute = &primitive->attributes[i];
        const unsigned kind = stream_kind(attribute->type);
        if (kind == STREAM_COUNT || (kind == TANGENT && !use_tangents)) {
            continue;
        }
        const cgltf_accessor *accessor = attribute->data;
        float *values = (float *)next;
        const size_t components = cgltf_num_components(accessor->type);
        const size_t width = widths[kind];
        const sulfur_status status = sulfur_gltf_accessor_read_f32(document, (size_t)(accessor - accessors),
            0, count, values, count * width);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (kind == COLOR && components == 3U) {
            for (size_t j = count; j-- != 0;) {
                const sulfur_vec4f color = {values[3U * j], values[3U * j + 1U], values[3U * j + 2U], 1.f};
                memcpy(values + 4U * j, &color, sizeof(color));
            }
        }
        if (kind == COLOR && attribute->index == 0 && !accessor->normalized) {
            for (size_t j = 0; j < count * width; ++j) {
                values[j] = fminf(1.f, fmaxf(0.f, values[j]));
            }
        }
        const size_t bytes = count * width * sizeof(*values);
        const sulfur_mesh_attribute input = {.data = values, .byte_count = bytes, .count = (uint32_t)count};
        if ((kind == TEXCOORD || kind == COLOR) && attribute->index != 0) {
            sets[extra++] = (sulfur_mesh_input_attribute_set){
                .kind = kind == TEXCOORD ? SULFUR_MESH_TEXCOORD : SULFUR_MESH_COLOR,
                .set = (uint32_t)attribute->index, .attribute = input};
        } else {
            if (attributes[kind]->data != NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            *attributes[kind] = input;
        }
        next += bytes;
    }
    if (extra_count != 0) {
        qsort(sets, extra_count, sizeof(*sets), compare_attribute_sets);
        batch->attribute_sets = sets;
        batch->attribute_set_count = extra_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status generate_tangents(const cgltf_mesh *source, sulfur_mesh *mesh)
{
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    uint32_t count = 0;
    for (uint32_t i = 0; i < asset->section_count; ++i) {
        const cgltf_primitive *primitive = &source->primitives[asset->sections[i].source.primitive];
        count += asset->sections[i].topology == SULFUR_MESH_TRIANGLES && primitive_normal_texcoord(primitive) >= 0;
    }
    if (count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *uv_sets = malloc((size_t)asset->section_count * sizeof(*uv_sets));
    if (uv_sets == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < asset->section_count; ++i) {
        const cgltf_primitive *primitive = &source->primitives[asset->sections[i].source.primitive];
        const int uv = primitive_normal_texcoord(primitive);
        uv_sets[i] = asset->sections[i].topology == SULFUR_MESH_TRIANGLES && uv >= 0 ? (uint32_t)uv : UINT32_MAX;
    }
    const sulfur_status status = sulfur_mesh_generate_tangents(mesh, uv_sets, asset->section_count, true, NULL);
    free(uv_sets);
    return status;
}

sulfur_status gltf_build_geometry(const sulfur_gltf_document *document, size_t index,
    const sulfur_mesh_limits *limits, sulfur_gltf_diagnostic *diagnostic, sulfur_mesh **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_gltf_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_gltf_document_validate(document, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_gltf_document operation;
    if (!document->budget.deadline.running) {
        operation = *document;
        operation.budget.deadline = asset_deadline_start(document->budget.limits.max_duration_ms,
            document->budget.deadline.cancelled, document->budget.deadline.user);
        document = &operation;
    }
    if (diagnostic != NULL) {
        snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s",
            document->source != NULL ? document->source : "");
    }
    const cgltf_data *data = document->parsed;
    if (index >= data->meshes_count || index >= UINT32_MAX || data->materials_count > UINT32_MAX) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, index, "meshes",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_RANGE, "Mesh index is out of range");
    }
    const cgltf_mesh *mesh = &data->meshes[index];
    sulfur_mesh_build_options options = {.limits = limits != NULL ? *limits : (sulfur_mesh_limits){0},
        .deduplication = SULFUR_MESH_DEDUP_SOURCE, .normals = SULFUR_MESH_NORMAL_MISSING_FLAT,
        .preserve_unreferenced_vertices = true};
    const sulfur_asset_limits asset_limits = document->budget.limits;
    if (options.limits.max_retained_bytes == 0 || options.limits.max_retained_bytes > asset_limits.max_retained_bytes) {
        options.limits.max_retained_bytes = asset_limits.max_retained_bytes;
    }
    if (options.limits.max_temporary_bytes == 0 || options.limits.max_temporary_bytes > asset_limits.max_temporary_bytes) {
        options.limits.max_temporary_bytes = asset_limits.max_temporary_bytes;
    }
    const size_t temporary_limit = options.limits.max_temporary_bytes;
    size_t scratch = 0, primitive = 0;
    for (; primitive < mesh->primitives_count; ++primitive) {
        status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = gltf_validate_primitive_textures(&mesh->primitives[primitive]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, index, "primitives.texCoord",
                SULFUR_ASSET_FAILURE_NONE, status, "Material selects a texture coordinate set absent from its primitive");
        }
        size_t bytes = 0;
        status = primitive_batch(document, &mesh->primitives[primitive], temporary_limit, 0, NULL, NULL, &bytes);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (bytes > scratch) {
            scratch = bytes;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (scratch >= temporary_limit || mesh->primitives_count > UINT32_MAX)) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_mesh_builder *builder = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        options.limits.max_temporary_bytes -= scratch;
        status = sulfur_mesh_builder_create(&options, NULL, 0, NULL, 0, &builder);
        primitive = mesh->primitives_count;
        uint32_t position_offset = 0;
        for (size_t i = 0; i < mesh->primitives_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const cgltf_primitive *source = &mesh->primitives[i];
            if (source->targets_count > UINT32_MAX) {
                status = SULFUR_STATUS_INVALID_RANGE;
                primitive = i;
                break;
            }
            sulfur_mesh_batch batch = {.object = mesh->name, .material = UINT32_MAX, .section_identity = (uint32_t)i,
                .source = {.mesh = (uint32_t)index, .primitive = (uint32_t)i, .present = true,
                    .morph_target_count = (uint32_t)source->targets_count, .material = source->material != NULL ? (uint32_t)(source->material - data->materials) : UINT32_MAX}};

            void *storage = NULL;
            size_t bytes;
            status = primitive_batch(document, source, scratch, position_offset, &batch, &storage, &bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_mesh_builder_append(builder, &batch);
                if (status == SULFUR_STATUS_SUCCESS) {
                    position_offset += batch.positions.count;
                }
            }
            free(storage);
            if (status != SULFUR_STATUS_SUCCESS) {
                primitive = i;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_finish(builder, out);
        }
        sulfur_mesh_builder_destroy(builder);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = generate_tangents(mesh, *out);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_mesh_destroy(*out);
            *out = NULL;
        }
    }
    const sulfur_status checkpoint = gltf_checkpoint(document, diagnostic);
    if (checkpoint != SULFUR_STATUS_SUCCESS &&
        (status == SULFUR_STATUS_SUCCESS || status == checkpoint)) {
        sulfur_mesh_destroy(*out);
        *out = NULL;
        return checkpoint;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        char property[48];
        if (primitive < mesh->primitives_count) {
            snprintf(property, sizeof(property), "primitives[%zu]", primitive);
        } else {
            snprintf(property, sizeof(property), "meshes");
        }
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, index, property,
            status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_ASSET_ALLOCATION_FAILED : SULFUR_ASSET_FAILURE_NONE,
            status, "Cannot convert mesh topology or vertex attributes");
    }
    return SULFUR_STATUS_SUCCESS;
}


void gltf_assign_materials(const sulfur_gltf_document *document, sulfur_mesh *mesh)
{
    sulfur_mesh_edit edit;
    (void)sulfur_mesh_get_edit(mesh, &edit);
    const sulfur_mesh_asset *view = sulfur_mesh_view(mesh);
    for (uint32_t i = 0; i < view->section_count; ++i) {
        sulfur_mesh_section *section = &edit.sections[i];
        section->material = section->source.material != UINT32_MAX ? section->source.material :
            (uint32_t)document->parsed->materials_count;
        section->vertex_color_linear = true;
        section->material_sidedness = section->topology == SULFUR_MESH_TRIANGLES;
    }
}

sulfur_status sulfur_gltf_build_mesh(const sulfur_gltf_document *document, size_t index,
    const sulfur_mesh_limits *limits, sulfur_gltf_diagnostic *diagnostic, sulfur_mesh **out)
{
    sulfur_mesh_limits bounded = limits != NULL ? *limits : (sulfur_mesh_limits){0};
    if (document != NULL) {
        const size_t remaining = document->budget.limits.max_retained_bytes - document->budget.retained;
        if (remaining == 0 && out != NULL) {
            *out = NULL;
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, index, "meshes",
                SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "No retained memory budget remains for meshes");
        }
        if (bounded.max_retained_bytes == 0 || bounded.max_retained_bytes > remaining) {
            bounded.max_retained_bytes = remaining;
        }
    }
    sulfur_status status = gltf_build_geometry(document, index, &bounded, diagnostic, out);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    gltf_assign_materials(document, *out);
    gltf_images *resources = document->images;
    status = sulfur_mesh_share_materials(*out, resources->materials, resources->material_count,
        resources->entries, resources->count, resources, gltf_release_images);
    if (status == SULFUR_STATUS_SUCCESS) {
        atomic_fetch_add_explicit(&resources->references, 1, memory_order_relaxed);
    } else {
        sulfur_mesh_destroy(*out);
        *out = NULL;
    }
    return status;
}
