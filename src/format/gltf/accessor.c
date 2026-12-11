#include "gltf_internal.h"

#include <float.h>
#include <math.h>
#include <string.h>

static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128);

typedef struct accessor_layout {
    size_t component, rows, columns, column_stride, stride, span;
} accessor_layout;

sulfur_gltf_component_type gltf_component(cgltf_component_type type)
{
    static const sulfur_gltf_component_type types[] = {0, SULFUR_GLTF_I8, SULFUR_GLTF_U8,
        SULFUR_GLTF_I16, SULFUR_GLTF_U16, SULFUR_GLTF_U32, SULFUR_GLTF_F32};
    return (unsigned)type < sizeof(types) / sizeof(types[0]) ? types[type] : 0;
}

static accessor_layout layout_for(const cgltf_accessor *a)
{
    const size_t component = cgltf_component_size(a->component_type);
    const size_t columns = a->type >= cgltf_type_mat2 ? (size_t)(a->type - cgltf_type_mat2) + 2 : 1;
    const size_t rows = cgltf_num_components(a->type) / columns;
    const size_t column_bytes = component * rows;
    const size_t column_stride = columns == 1 ? column_bytes : (column_bytes + 3) & ~(size_t)3;
    return (accessor_layout){component, rows, columns, column_stride, columns * column_stride,
        (columns - 1) * column_stride + column_bytes};
}

static bool range_fits(size_t size, size_t offset, size_t count, size_t stride, size_t span)
{
    return count != 0 && offset <= size && span <= size - offset && stride != 0 &&
        count - 1 <= (size - offset - span) / stride;
}

static bool aligned(const cgltf_buffer_view *view, size_t offset, size_t alignment)
{
    return offset % alignment == 0 && view->offset % alignment == 0;
}

static bool compressed_only(const cgltf_buffer_view *view)
{
    return view != NULL && view->has_meshopt_compression && cgltf_buffer_view_data(view) == NULL;
}

static bool unsigned_component(cgltf_component_type type)
{
    return type == cgltf_component_type_r_8u || type == cgltf_component_type_r_16u ||
        type == cgltf_component_type_r_32u;
}

static sulfur_status invalid_accessor(sulfur_gltf_diagnostic *diagnostic, size_t index, const char *reason)
{
    return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_ACCESSOR, index, "accessors",
        SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, reason);
}

static bool valid_attribute(const cgltf_attribute *attribute, bool quantized, bool morph)
{
    const cgltf_accessor *a = attribute->data;
    if (a == NULL || (a->buffer_view != NULL &&
        (a->buffer_view->type == cgltf_buffer_view_type_indices ||
        !aligned(a->buffer_view, a->offset, 4) || (a->count > 1 && a->stride % 4 != 0)))) {
        return false;
    }
    const bool real = a->component_type == cgltf_component_type_r_32f;
    const bool small_unsigned = unsigned_component(a->component_type) && a->component_type != cgltf_component_type_r_32u;
    const bool small_signed = a->component_type == cgltf_component_type_r_8 || a->component_type == cgltf_component_type_r_16;
    switch (attribute->type) {
    case cgltf_attribute_type_position:
        return a->type == cgltf_type_vec3 && (real || (quantized && (small_signed || (!morph && small_unsigned))));
    case cgltf_attribute_type_normal:
    case cgltf_attribute_type_tangent:
        return a->type == (attribute->type == cgltf_attribute_type_tangent && !morph ? cgltf_type_vec4 : cgltf_type_vec3) &&
            (real || (quantized && a->normalized && small_signed));
    case cgltf_attribute_type_texcoord:
        return a->type == cgltf_type_vec2 && (real || (small_unsigned && a->normalized) ||
            (quantized && (small_signed || (!morph && small_unsigned))));
    case cgltf_attribute_type_color:
        return (a->type == cgltf_type_vec3 || a->type == cgltf_type_vec4) &&
            (real || (small_unsigned && a->normalized));
    case cgltf_attribute_type_joints:
        return a->type == cgltf_type_vec4 && small_unsigned && !a->normalized;
    case cgltf_attribute_type_weights:
        return a->type == cgltf_type_vec4 && (real || (small_unsigned && a->normalized));
    case cgltf_attribute_type_custom:
        return a->component_type != cgltf_component_type_r_32u;
    default:
        return false;
    }
}

static sulfur_status validate_usage(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    bool quantized = false;
    for (size_t i = 0; i < data->extensions_used_count; ++i) {
        if (strcmp(data->extensions_used[i], "KHR_mesh_quantization") == 0) {
            quantized = true;
        }
    }
    for (size_t i = 0; i < data->meshes_count; ++i) {
        const cgltf_mesh *mesh = &data->meshes[i];
        if (mesh->primitives_count == 0) {
            return invalid_accessor(diagnostic, SULFUR_GLTF_NO_INDEX, "Mesh lacks required primitives");
        }
        for (size_t j = 0; j < mesh->primitives_count; ++j) {
            const cgltf_primitive *primitive = &mesh->primitives[j];
            const cgltf_accessor *indices = primitive->indices;
            if (indices != NULL && (indices->type != cgltf_type_scalar || indices->normalized ||
                !unsigned_component(indices->component_type) ||
                (indices->buffer_view != NULL && (indices->buffer_view->stride != 0 ||
                indices->buffer_view->type == cgltf_buffer_view_type_vertices)))) {
                return invalid_accessor(diagnostic, (size_t)(indices - data->accessors), "Invalid primitive index accessor");
            }
            for (size_t k = 0; k < primitive->attributes_count; ++k) {
                const cgltf_attribute *attribute = &primitive->attributes[k];
                if (!valid_attribute(attribute, quantized, false)) {
                    return invalid_accessor(diagnostic, attribute->data ? (size_t)(attribute->data - data->accessors) :
                        SULFUR_GLTF_NO_INDEX, "Invalid vertex attribute layout or component type");
                }
            }
            for (size_t k = 0; k < primitive->targets_count; ++k) {
                for (size_t m = 0; m < primitive->targets[k].attributes_count; ++m) {
                    if (!valid_attribute(&primitive->targets[k].attributes[m], quantized, true)) {
                        return invalid_accessor(diagnostic, SULFUR_GLTF_NO_INDEX, "Invalid morph target attribute");
                    }
                }
            }
        }
        if (i % 256 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
            return diagnostic->asset.status;
        }
    }
    for (size_t i = 0; i < data->skins_count; ++i) {
        const cgltf_skin *skin = &data->skins[i];
        const cgltf_accessor *a = skin->inverse_bind_matrices;
        if (skin->joints_count == 0 || (a != NULL && (a->component_type != cgltf_component_type_r_32f ||
            a->type != cgltf_type_mat4 || a->count < skin->joints_count))) {
            return invalid_accessor(diagnostic, a ? (size_t)(a - data->accessors) : SULFUR_GLTF_NO_INDEX,
                "Invalid skin joints or inverse bind matrices");
        }
    }
    for (size_t i = 0; i < data->animations_count; ++i) {
        const cgltf_animation *animation = &data->animations[i];
        if (animation->channels_count == 0 || animation->samplers_count == 0) {
            return invalid_accessor(diagnostic, SULFUR_GLTF_NO_INDEX, "Animation lacks its channels or samplers");
        }
        for (size_t j = 0; j < animation->samplers_count; ++j) {
            const cgltf_animation_sampler *sampler = &animation->samplers[j];
            if (sampler->input == NULL || sampler->output == NULL ||
                sampler->input->type != cgltf_type_scalar || sampler->input->component_type != cgltf_component_type_r_32f) {
                return invalid_accessor(diagnostic, SULFUR_GLTF_NO_INDEX, "Invalid animation sampler accessors");
            }
        }
        for (size_t j = 0; j < animation->channels_count; ++j) {
            const cgltf_animation_channel *channel = &animation->channels[j];
            if (channel->sampler == NULL) {
                return invalid_accessor(diagnostic, SULFUR_GLTF_NO_INDEX, "Missing animation channel sampler");
            }
            const cgltf_accessor *input = channel->sampler->input;
            const cgltf_accessor *a = channel->sampler->output;
            const cgltf_animation_path_type path = channel->target_path;
            const bool has_pointer = gltf_channel_has_pointer_extension(channel);
            if (path == cgltf_animation_path_type_pointer || has_pointer) {
                gltf_pointer_target resolved;
                const sulfur_status status = gltf_resolve_animation_pointer(data, channel, &resolved);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_animation_pointer",
                        SULFUR_ASSET_FAILURE_NONE, status, status == SULFUR_STATUS_UNSUPPORTED ?
                            "Animation pointer targets an unsupported property" :
                            "Invalid KHR_animation_pointer target or property");
                }
                const bool quantizable = resolved.kind == GLTF_POINTER_NODE_ROTATION ||
                    resolved.kind == GLTF_POINTER_NODE_WEIGHTS;
                const bool small_integer = a->component_type == cgltf_component_type_r_8 ||
                    a->component_type == cgltf_component_type_r_8u || a->component_type == cgltf_component_type_r_16 ||
                    a->component_type == cgltf_component_type_r_16u;
                const bool boolean_scalar = resolved.kind == GLTF_POINTER_NODE_VISIBILITY &&
                    resolved.expected_type == cgltf_type_scalar && small_integer;
                const size_t width = resolved.kind == GLTF_POINTER_NODE_WEIGHTS ?
                    data->nodes[resolved.index].mesh->primitives[0].targets_count : 1U;
                const size_t parts = channel->sampler->interpolation == cgltf_interpolation_type_cubic_spline ? 3U : 1U;
                if (input->count < (parts == 3U ? 2U : 1U) || a->type != resolved.expected_type ||
                    (a->component_type != cgltf_component_type_r_32f &&
                        !(quantizable && small_integer && a->normalized) && !boolean_scalar) ||
                    a->count % parts != 0 || (a->count / parts) % width != 0 ||
                    a->count / parts / width != input->count) {
                    return invalid_accessor(diagnostic, (size_t)(a - data->accessors),
                        "Invalid KHR_animation_pointer output accessor");
                }
                continue;
            }
            if (channel->target_node == NULL) {
                continue;
            }
            const cgltf_type type = path == cgltf_animation_path_type_rotation ? cgltf_type_vec4 :
                path == cgltf_animation_path_type_weights ? cgltf_type_scalar : cgltf_type_vec3;
            const bool quantizable = path == cgltf_animation_path_type_rotation || path == cgltf_animation_path_type_weights;
            const bool small_integer = a->component_type == cgltf_component_type_r_8 ||
                a->component_type == cgltf_component_type_r_8u || a->component_type == cgltf_component_type_r_16 ||
                a->component_type == cgltf_component_type_r_16u;
            if (path == cgltf_animation_path_type_invalid || a->type != type ||
                (a->component_type != cgltf_component_type_r_32f && !(quantizable && small_integer && a->normalized))) {
                return invalid_accessor(diagnostic, (size_t)(a - data->accessors), "Invalid animation output accessor");
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_validate_layout(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    cgltf_data *data = document->parsed;
    for (size_t i = 0; i < data->buffers_count; ++i) {
        if (data->buffers[i].size == 0 || data->buffers[i].size == SIZE_MAX) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "buffers.byteLength",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Buffer byte length must be positive");
        }
    }
    for (size_t i = 0; i < data->buffer_views_count; ++i) {
        const cgltf_buffer_view *v = &data->buffer_views[i];
        if (v->buffer == NULL || v->size == 0 || v->size == SIZE_MAX || v->offset > v->buffer->size ||
            v->size > v->buffer->size - v->offset || (v->stride != 0 &&
            (v->stride < 4 || v->stride > 252 || v->stride % 4 != 0 || v->type == cgltf_buffer_view_type_indices))) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i, "bufferViews",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid buffer view range, stride or target");
        }
        if (v->has_meshopt_compression) {
            const cgltf_meshopt_compression *m = &v->meshopt_compression;
            if (m->buffer == NULL || m->offset > m->buffer->size || m->size > m->buffer->size - m->offset ||
                m->stride == 0 || m->count > SIZE_MAX / m->stride) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i,
                    v->khr_meshopt_compression ? "KHR_meshopt_compression" : "EXT_meshopt_compression",
                    SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid compressed buffer range");
            }
        }
    }
    for (size_t i = 0; i < data->accessors_count; ++i) {
        if (i % 512 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
            return diagnostic->asset.status;
        }
        const cgltf_accessor *a = &data->accessors[i];
        if (a->count == 0 || a->count == SIZE_MAX || !gltf_component(a->component_type) || a->type <= cgltf_type_invalid ||
            a->type >= cgltf_type_max_enum || (a->normalized &&
            (a->component_type == cgltf_component_type_r_32f || a->component_type == cgltf_component_type_r_32u))) {
            return invalid_accessor(diagnostic, i, "Invalid accessor type, normalization or element count");
        }
        const accessor_layout l = layout_for(a);
        const size_t alignment = l.columns == 1 || l.component >= 4 ? l.component : 4;
        const cgltf_buffer_view *view = a->buffer_view;
        if (view != NULL) {
            if (!aligned(view, a->offset, l.component) ||
                a->stride < l.stride || !range_fits(view->size, a->offset, a->count, a->stride, l.span) ||
                (view->offset + a->offset) % alignment != 0) {
                return invalid_accessor(diagnostic, i, "Accessor base range or alignment is invalid");
            }
        } else if (a->offset != 0) {
            return invalid_accessor(diagnostic, i, "A zero-initialized accessor cannot have an offset");
        }
        if (a->is_sparse) {
            const cgltf_accessor_sparse *s = &a->sparse;
            const cgltf_buffer_view *indices = s->indices_buffer_view, *values = s->values_buffer_view;
            const size_t index_size = cgltf_component_size(s->indices_component_type);
            if (indices == NULL || values == NULL || s->count > a->count || !unsigned_component(s->indices_component_type) ||
                indices->type != cgltf_buffer_view_type_invalid || values->type != cgltf_buffer_view_type_invalid ||
                indices->stride != 0 || values->stride != 0 || !aligned(indices, s->indices_byte_offset, index_size) ||
                !aligned(values, s->values_byte_offset, l.component) ||
                !range_fits(indices->size, s->indices_byte_offset, s->count, index_size, index_size) ||
                !range_fits(values->size, s->values_byte_offset, s->count, l.stride, l.span) ||
                (values->offset + s->values_byte_offset) % alignment != 0) {
                return invalid_accessor(diagnostic, i, "Invalid sparse accessor layout, alignment or range");
            }
        }
    }
    sulfur_status status = validate_usage(document, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS && cgltf_validate(data) != cgltf_result_success) {
        status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "glTF structural validation failed");
    }
    return status;
}

static const uint8_t *view_bytes(const cgltf_buffer_view *view, size_t offset)
{
    return cgltf_buffer_view_data(view) + offset;
}

static const uint8_t *component_at(const uint8_t *element, accessor_layout l, size_t component)
{
    return element + (component / l.rows) * l.column_stride + (component % l.rows) * l.component;
}

static double component_value(const uint8_t *bytes, size_t size, cgltf_component_type type)
{
    const uint32_t bits = asset_read_le(bytes, size);
    switch (type) {
    case cgltf_component_type_r_8: return bits < 128 ? (double)bits : (double)bits - 256;
    case cgltf_component_type_r_16: return bits < 32768 ? (double)bits : (double)bits - 65536;
    case cgltf_component_type_r_32f: {
        float value;
        memcpy(&value, &bits, sizeof(value));
        return value;
    }
    default: return bits;
    }
}

static double normalized_value(double value, cgltf_component_type type)
{
    switch (type) {
    case cgltf_component_type_r_8: return fmax(-1, value / 127);
    case cgltf_component_type_r_16: return fmax(-1, value / 32767);
    case cgltf_component_type_r_8u: return value / 255;
    case cgltf_component_type_r_16u: return value / 65535;
    default: return value;
    }
}

typedef enum read_mode { READ_F32, READ_U32, READ_RAW, READ_VALIDATE } read_mode;

static sulfur_status read_values(const sulfur_gltf_document *document, const cgltf_accessor *a,
    size_t first, size_t count, void *output, read_mode mode, size_t index_limit)
{
    const gltf_decoded_accessor *entry = document->decoded_accessors != NULL ?
        &document->decoded_accessors[a - document->parsed->accessors] : NULL;
    if (entry != NULL && entry->unavailable) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint8_t *decoded = entry != NULL ? entry->data : NULL;
    if ((decoded == NULL && compressed_only(a->buffer_view)) || (a->is_sparse &&
        (compressed_only(a->sparse.indices_buffer_view) || compressed_only(a->sparse.values_buffer_view)))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const accessor_layout l = layout_for(a);
    const size_t components = l.rows * l.columns;
    const cgltf_accessor_sparse *s = &a->sparse;
    const size_t sparse_stride = cgltf_component_size(s->indices_component_type);
    const uint8_t *sparse_indices = a->is_sparse ? view_bytes(s->indices_buffer_view, s->indices_byte_offset) : NULL;
    size_t sparse = 0, remaining = a->is_sparse ? s->count : 0;
    while (remaining != 0) {
        const size_t step = remaining / 2;
        const size_t mid = sparse + step;
        if (asset_read_le(sparse_indices + mid * sparse_stride, sparse_stride) < first) {
            sparse = mid + 1;
            remaining -= step + 1;
        } else {
            remaining = step;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        if (mode == READ_VALIDATE && i % 4096 == 0) {
            const sulfur_status status = gltf_checkpoint(document, NULL);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        const size_t element = first + i;
        const uint8_t *bytes = NULL;
        if (a->is_sparse && sparse < s->count && asset_read_le(sparse_indices + sparse * sparse_stride, sparse_stride) == element) {
            bytes = view_bytes(s->values_buffer_view, s->values_byte_offset + sparse * l.stride);
            ++sparse;
        } else if (decoded != NULL) {
            bytes = decoded + element * l.stride;
        } else if (a->buffer_view != NULL) {
            bytes = view_bytes(a->buffer_view, a->offset + element * a->stride);
        }
        for (size_t j = 0; j < components; ++j) {
            const double value = bytes == NULL ? 0 : component_value(component_at(bytes, l, j), l.component, a->component_type);
            const size_t at = i * components + j;
            if (mode == READ_F32) {
                ((float *)output)[at] = (float)(a->normalized ? normalized_value(value, a->component_type) : value);
            } else if (mode == READ_U32) {
                ((uint32_t *)output)[at] = (uint32_t)value;
            } else if (mode == READ_RAW) {
                ((double *)output)[at] = value;
            } else if (!isfinite(value) || (index_limit != SIZE_MAX &&
                (value >= (double)index_limit || value == (l.component == 1 ? UINT8_MAX :
                    l.component == 2 ? UINT16_MAX : UINT32_MAX)))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_validate_values(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    for (size_t i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor *a = &data->accessors[i];
        if (a->is_sparse && !compressed_only(a->sparse.indices_buffer_view)) {
            const cgltf_accessor_sparse *s = &a->sparse;
            const size_t width = cgltf_component_size(s->indices_component_type);
            const uint8_t *indices = view_bytes(s->indices_buffer_view, s->indices_byte_offset);
            uint32_t previous = 0;
            for (size_t j = 0; j < s->count; ++j) {
                if (j % 4096 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
                    return diagnostic->asset.status;
                }
                const uint32_t index = asset_read_le(indices + j * width, width);
                if (index >= a->count || (j != 0 && index <= previous)) {
                    return invalid_accessor(diagnostic, i, "Sparse indices must increase strictly and remain within the accessor");
                }
                previous = index;
            }
        }
        if (a->component_type == cgltf_component_type_r_32f && (a->buffer_view != NULL || a->is_sparse ||
            (document->decoded_accessors != NULL && document->decoded_accessors[i].data != NULL))) {
            const sulfur_status status = read_values(document, a, 0, a->count, NULL, READ_VALIDATE, SIZE_MAX);
            if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
                return invalid_accessor(diagnostic, i, "Accessor contains NaN or infinity");
            }
            if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_UNSUPPORTED) {
                return gltf_checkpoint(document, diagnostic);
            }
        }
    }
    for (size_t i = 0; i < data->meshes_count; ++i) {
        for (size_t j = 0; j < data->meshes[i].primitives_count; ++j) {
            const cgltf_primitive *p = &data->meshes[i].primitives[j];
            if (p->indices != NULL && p->attributes_count != 0) {
                const sulfur_status status = read_values(document, p->indices, 0, p->indices->count, NULL,
                    READ_VALIDATE, p->attributes[0].data->count);
                if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
                    return invalid_accessor(diagnostic, (size_t)(p->indices - data->accessors), "Primitive index is out of range");
                }
                if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_UNSUPPORTED) {
                    return gltf_checkpoint(document, diagnostic);
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_range(const sulfur_gltf_document *document, size_t index, size_t first, size_t count,
    void *output, size_t capacity, read_mode mode)
{
    if (document == NULL || (count != 0 && output == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->parsed->accessors_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_accessor *a = &document->parsed->accessors[index];
    const size_t components = cgltf_num_components(a->type);
    const size_t width = mode == READ_RAW ? sizeof(double) : mode == READ_U32 ? sizeof(uint32_t) : sizeof(float);
    if (first > a->count || count > a->count - first || count > capacity / components ||
        count > SIZE_MAX / width / components) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (mode == READ_U32 && !unsigned_component(a->component_type)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return read_values(document, a, first, count, output, mode, SIZE_MAX);
}

sulfur_status sulfur_gltf_accessor_read_f32(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, float *output, size_t capacity)
{
    return read_range(document, accessor, first, count, output, capacity, READ_F32);
}

sulfur_status sulfur_gltf_accessor_read_u32(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, uint32_t *output, size_t capacity)
{
    return read_range(document, accessor, first, count, output, capacity, READ_U32);
}

sulfur_status sulfur_gltf_accessor_read_raw(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, double *output, size_t capacity)
{
    return read_range(document, accessor, first, count, output, capacity, READ_RAW);
}
