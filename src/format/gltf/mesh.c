#include "gltf_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct gltf_mesh_stream {
    const cgltf_accessor *accessor;
    unsigned width;
} gltf_mesh_stream;

enum { POSITION, NORMAL, TEXCOORD, COLOR, TANGENT, STREAM_COUNT };

static sulfur_status primitive_batch(const sulfur_gltf_document *document, const cgltf_primitive *primitive,
    size_t temporary_limit, sulfur_mesh_batch *batch, void **storage, size_t *bytes)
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
    gltf_mesh_stream streams[STREAM_COUNT] = {{.width = 3}, {.width = 3}, {.width = 2}, {.width = 4}, {.width = 4}};
    for (size_t i = 0; i < primitive->attributes_count; ++i) {
        const cgltf_attribute *attribute = &primitive->attributes[i];
        unsigned stream = STREAM_COUNT;
        switch (attribute->type) {
        case cgltf_attribute_type_position: stream = POSITION; break;
        case cgltf_attribute_type_normal: stream = NORMAL; break;
        case cgltf_attribute_type_tangent: stream = TANGENT; break;
        case cgltf_attribute_type_texcoord:
            if (attribute->index == 0) {
                stream = TEXCOORD;
            }
            break;
        case cgltf_attribute_type_color:
            if (attribute->index == 0) {
                stream = COLOR;
            }
            break;
        default: break;
        }
        if (stream != STREAM_COUNT) {
            if (streams[stream].accessor != NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            streams[stream].accessor = attribute->data;
        }
    }
    const cgltf_accessor *position = streams[POSITION].accessor;
    if (position == NULL) {
        return primitive->has_draco_mesh_compression ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!position->has_min || !position->has_max) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (streams[NORMAL].accessor == NULL) {
        streams[TANGENT].accessor = NULL;
    }
    if (primitive->has_draco_mesh_compression && primitive->indices != NULL &&
        primitive->indices->buffer_view == NULL && !primitive->indices->is_sparse) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t count = position->count;
    const size_t index_count = primitive->indices != NULL ? primitive->indices->count : 0;
    if (count > UINT32_MAX || index_count > UINT32_MAX || index_count > temporary_limit / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t size = index_count * sizeof(uint32_t);
    for (unsigned i = 0; i < STREAM_COUNT; ++i) {
        const gltf_mesh_stream stream = streams[i];
        if (stream.accessor == NULL) {
            continue;
        }
        if (stream.accessor->count != count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (primitive->has_draco_mesh_compression && stream.accessor->buffer_view == NULL &&
            !stream.accessor->is_sparse) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const size_t width = stream.width * sizeof(float);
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
    unsigned char *next = *storage;
    const cgltf_accessor *accessors = document->parsed->accessors;
    batch->topology = modes[primitive->type];
    batch->corner_count = (uint32_t)(primitive->indices != NULL ? index_count : count);
    if (primitive->indices != NULL) {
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
    for (unsigned i = 0; i < STREAM_COUNT; ++i) {
        const gltf_mesh_stream stream = streams[i];
        if (stream.accessor == NULL) {
            continue;
        }
        float *values = (float *)next;
        const size_t components = cgltf_num_components(stream.accessor->type);
        const sulfur_status status = sulfur_gltf_accessor_read_f32(document, (size_t)(stream.accessor - accessors),
            0, count, values, count * stream.width);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (i == COLOR && components == 3U) {
            for (size_t j = count; j-- != 0;) {
                const sulfur_vec4f color = {values[3U * j], values[3U * j + 1U], values[3U * j + 2U], 1.f};
                values[4U * j] = color.x;
                values[4U * j + 1U] = color.y;
                values[4U * j + 2U] = color.z;
                values[4U * j + 3U] = color.w;
            }
        }
        if (i == COLOR && !stream.accessor->normalized) {
            for (size_t j = 0; j < count * stream.width; ++j) {
                values[j] = fminf(1.f, fmaxf(0.f, values[j]));
            }
        }
        const size_t width = stream.width * sizeof(*values);
        *attributes[i] = (sulfur_mesh_attribute){.data = values, .byte_count = count * width, .count = (uint32_t)count};
        next += count * width;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_build_mesh(const sulfur_gltf_document *document, size_t index,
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
    if (diagnostic != NULL) {
        snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s",
            document->source != NULL ? document->source : "");
    }
    const cgltf_data *data = document->parsed;
    if (index >= data->meshes_count) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, index, "meshes",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_RANGE, "Mesh index is out of range");
    }
    const cgltf_mesh *mesh = &data->meshes[index];
    sulfur_mesh_build_options options = {.limits = limits != NULL ? *limits : (sulfur_mesh_limits){0},
        .deduplication = SULFUR_MESH_DEDUP_SOURCE, .normals = SULFUR_MESH_NORMAL_MISSING_FLAT};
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
        size_t bytes = 0;
        status = primitive_batch(document, &mesh->primitives[primitive], temporary_limit, NULL, NULL, &bytes);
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
        for (size_t i = 0; i < mesh->primitives_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_mesh_batch batch = {.object = mesh->name, .material = UINT32_MAX, .section_identity = (uint32_t)i};
            void *storage = NULL;
            size_t bytes;
            status = primitive_batch(document, &mesh->primitives[i], scratch, &batch, &storage, &bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_mesh_builder_append(builder, &batch);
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
