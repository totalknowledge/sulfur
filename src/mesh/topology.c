#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

static const unsigned char *attribute_item(const sulfur_mesh_attribute *attribute, unsigned kind, uint32_t index)
{
    const size_t stride = attribute->stride != 0U ? attribute->stride : sulfur_geometry_attribute_widths[kind];
    return (const unsigned char *)attribute->data + attribute->offset + index * stride;
}

sulfur_status validate_attribute(sulfur_mesh_builder *builder, const sulfur_mesh_attribute *attribute,
                                        unsigned kind)
{
    if (attribute->data == NULL) {
        return kind == POSITION || attribute->count != 0U || attribute->indices != NULL ||
                       attribute->index_count != 0U
                   ? SULFUR_STATUS_INVALID_ARGUMENT
                   : SULFUR_STATUS_SUCCESS;
    }
    if (attribute->count == 0U || attribute->rate < SULFUR_MESH_ATTRIBUTE_VERTEX ||
        attribute->rate > SULFUR_MESH_ATTRIBUTE_RUN ||
        (attribute->indices == NULL) != (attribute->index_count == 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t width = sulfur_geometry_attribute_widths[kind];
    const size_t stride = attribute->stride != 0U ? attribute->stride : width;
    if (stride < width || attribute->offset > attribute->byte_count ||
        width > attribute->byte_count - attribute->offset ||
        attribute->count - 1U > (attribute->byte_count - attribute->offset - width) / stride) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = mesh_work(builder, (uint64_t)attribute->count + attribute->index_count);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t i = 0U; i < attribute->count; ++i) {
        float values[4];
        memcpy(values, attribute_item(attribute, kind, i), width);
        for (unsigned j = 0U; j < attribute_components[kind]; ++j) {
            if (!isfinite(values[j])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (kind == NORMAL && !nonzero3((sulfur_vec3f){values[0], values[1], values[2]})) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (kind == TANGENT && !mesh_valid_tangent((sulfur_vec4f){values[0], values[1], values[2], values[3]})) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    for (uint32_t i = 0U; i < attribute->index_count; ++i) {
        if (attribute->indices[i] >= attribute->count &&
            (kind == POSITION || attribute->indices[i] != UINT32_MAX)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_attribute(const sulfur_mesh_batch *batch, const sulfur_mesh_attribute *attribute,
                                    unsigned kind, uint32_t corner, uint32_t face, uint32_t run, float *values, uint32_t *source)
{
    *source = UINT32_MAX;
    if (attribute->data == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t rate = attribute->rate;
    uint32_t index = rate == SULFUR_MESH_ATTRIBUTE_VERTEX
                         ? (batch->vertices != NULL ? batch->vertices[corner] : corner)
                     : rate == SULFUR_MESH_ATTRIBUTE_FACE   ? face
                     : rate == SULFUR_MESH_ATTRIBUTE_CORNER ? corner
                     : rate == SULFUR_MESH_ATTRIBUTE_RUN    ? run
                                                            : 0U;
    if (attribute->indices != NULL) {
        if (index >= attribute->index_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        index = attribute->indices[index];
    }
    if (index == UINT32_MAX && kind != POSITION && attribute->indices != NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (index >= attribute->count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *source = index;
    memcpy(values, attribute_item(attribute, kind, index), sulfur_geometry_attribute_widths[kind]);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status read_corner(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                 const sulfur_mesh_attribute *const *attributes, uint32_t corner, uint32_t face, uint32_t run,
                                 struct build_vertex *vertex)
{
    *vertex = (struct build_vertex){.batch = builder->batch_count};
    for (unsigned j = 8U; j < 12U; ++j) {
        vertex->values[j] = 1.f;
    }
    vertex->values[12U] = vertex->values[15U] = 1.f;
    for (unsigned j = 0U; j < ATTRIBUTE_COUNT; ++j) {
        sulfur_status status = read_attribute(batch, attributes[j], j, corner, face, run,
                                              vertex->values + attribute_offsets[j], &vertex->attribute_ids[j]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (vertex->attribute_ids[j] != UINT32_MAX) {
            vertex->present |= 1U << j;
        }
    }
    vertex->extra = builder->corner_attributes;
    sulfur_status status = mesh_work(builder, batch->attribute_set_count);
    for (uint32_t i = 0; i < batch->attribute_set_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_input_attribute_set *set = &batch->attribute_sets[i];
        struct mesh_attribute_value value = {.kind = set->kind, .set = set->set};
        status = read_attribute(batch, &set->attribute, set->kind == SULFUR_MESH_TEXCOORD ? TEXCOORD : COLOR,
            corner, face, run, value.data, &value.source);
        if (status == SULFUR_STATUS_SUCCESS && value.source != UINT32_MAX) {
            builder->corner_attributes[vertex->extra_count++] = value;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t position = vertex->attribute_ids[POSITION];
    vertex->source =
        batch->position_sources != NULL
            ? batch->position_sources[position]
            : (sulfur_mesh_vertex_source){builder->source_count + position, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U};
    return vertex->source.position != UINT32_MAX ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status size_run(sulfur_mesh_input_topology topology, uint32_t count,
    sulfur_mesh_topology *output, uint32_t *faces, uint32_t *stride)
{
    *output = SULFUR_MESH_TRIANGLES;
    *stride = 3;
    switch (topology) {
    case SULFUR_MESH_INPUT_TRIANGLES:
        if (count == 0 || count % 3U != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *faces = count / 3U;
        break;
    case SULFUR_MESH_INPUT_TRIANGLE_STRIP:
    case SULFUR_MESH_INPUT_TRIANGLE_FAN:
        if (count < 3U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *faces = count - 2U;
        break;
    case SULFUR_MESH_INPUT_LINES:
        if (count == 0 || count % 2U != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *output = SULFUR_MESH_LINES;
        *stride = 2;
        *faces = count / 2U;
        break;
    case SULFUR_MESH_INPUT_LINE_STRIP:
    case SULFUR_MESH_INPUT_LINE_LOOP:
        if (count < 2U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *output = SULFUR_MESH_LINES;
        *stride = 2;
        *faces = count - (topology == SULFUR_MESH_INPUT_LINE_STRIP);
        break;
    case SULFUR_MESH_INPUT_POINTS:
        if (count == 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *output = SULFUR_MESH_POINTS;
        *stride = 1;
        *faces = count;
        break;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status size_topology(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                   struct topology_size *size)
{
    const uint32_t count = batch->corner_count;
    uint64_t indices = count;
    uint32_t faces = 0U, largest = 0U;
    sulfur_mesh_topology output = SULFUR_MESH_TRIANGLES;
    if (batch->topology != SULFUR_MESH_INPUT_POLYGONS &&
        (batch->polygon_sizes != NULL || batch->polygon_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool runs = batch->run_sizes != NULL;
    if (runs != (batch->run_count != 0U) || (batch->map_faces_to_runs && (!runs || batch->face_ids != NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (batch->topology == SULFUR_MESH_INPUT_POLYGONS) {
        if (runs) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (batch->polygon_sizes == NULL || batch->polygon_count == 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        uint64_t corners = 0U;
        indices = 0U;
        faces = batch->polygon_count;
        for (uint32_t i = 0U; i < faces; ++i) {
            const uint32_t n = batch->polygon_sizes[i];
            if (n < 3U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (n > builder->options.limits.max_polygon_size || n > UINT32_MAX / 3U) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (n > largest) {
                largest = n;
            }
            corners += n;
            if (corners > count) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
        if (corners != count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else {
        uint32_t remaining = count;
        indices = 0;
        const uint32_t run_count = runs ? batch->run_count : 1U;
        for (uint32_t i = 0; i < run_count; ++i) {
            const uint32_t length = runs ? batch->run_sizes[i] : count;
            if (length > remaining) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            uint32_t run_faces, stride;
            const sulfur_status status = size_run(batch->topology, length, &output, &run_faces, &stride);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            remaining -= length;
            faces += run_faces;
            indices += (uint64_t)run_faces * stride;
        }
        if (remaining != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (faces == 0U || ((batch->face_ids != NULL || batch->smoothing_groups != NULL || batch->face_count != 0U) &&
                        batch->face_count != faces)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (indices > builder->options.limits.max_indices - builder->index_count ||
        faces > UINT32_MAX - builder->geometric_faces) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = mesh_work(builder, indices);
    if (status == SULFUR_STATUS_SUCCESS) {
        *size = (struct topology_size){output, faces, (uint32_t)indices, largest};
    }
    return status;
}

static sulfur_vec3f build_position(const struct build_vertex *vertex)
{
    return (sulfur_vec3f){vertex->values[0], vertex->values[1], vertex->values[2]};
}

static sulfur_status add_primitive(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                   const sulfur_mesh_attribute *const *attributes, const uint32_t *corners,
                                   uint32_t face, uint32_t run, uint32_t stride)
{
    uint32_t rendered[3];
    sulfur_vec3f points[3];
    for (uint32_t j = 0U; j < stride; ++j) {
        struct build_vertex vertex;
        sulfur_status status = read_corner(builder, batch, attributes, corners[j], face, run, &vertex);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = add_vertex(builder, &vertex, &rendered[j]);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (builder->options.reject_degenerate_primitives) {
            points[j] = build_position(&builder->vertices[rendered[j]]);
        }
    }
    if (builder->options.reject_degenerate_primitives &&
        ((stride == 3U && triangle_degenerate(points[0], points[1], points[2])) ||
         (stride == 2U && vec3_equal(points[0], points[1])))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    for (uint32_t j = 0U; j < stride; ++j) {
        const uint32_t k = batch->reverse_winding && stride == 3U && j != 0U ? 3U - j : j;
        builder->corners[builder->index_count++] = (struct build_corner){
            .vertex = rendered[k],
            .geometric_face = builder->geometric_faces + face,
            .smoothing_group = batch->smoothing_groups != NULL ? batch->smoothing_groups[face] : 1U,
            .source = {builder->batch_count, corners[k], batch->face_ids != NULL ? batch->face_ids[face] : batch->map_faces_to_runs ? run : face},
        };
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_runs(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                               const sulfur_mesh_attribute *const *attributes)
{
    uint32_t first = 0, face = 0;
    const uint32_t run_count = batch->run_count != 0U ? batch->run_count : 1U;
    for (uint32_t run = 0; run < run_count; ++run) {
        const uint32_t length = batch->run_sizes != NULL ? batch->run_sizes[run] : batch->corner_count;
        uint32_t faces, stride;
        sulfur_mesh_topology output;
        sulfur_status status = size_run(batch->topology, length, &output, &faces, &stride);
        for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < faces; ++i, ++face) {
            uint32_t corners[3] = {0};
            switch (batch->topology) {
            case SULFUR_MESH_INPUT_TRIANGLE_STRIP:
                corners[0] = i + (i & 1U);
                corners[1] = i + 1U - (i & 1U);
                corners[2] = i + 2U;
                break;
            case SULFUR_MESH_INPUT_TRIANGLE_FAN:
                corners[1] = i + 1U;
                corners[2] = i + 2U;
                break;
            case SULFUR_MESH_INPUT_LINE_STRIP:
            case SULFUR_MESH_INPUT_LINE_LOOP:
                sulfur_mesh_polyline_segment(i, length, corners);
                break;
            default:
                for (uint32_t j = 0; j < stride; ++j) {
                    corners[j] = i * stride + j;
                }
                break;
            }
            for (uint32_t j = 0; j < stride; ++j) {
                corners[j] += first;
            }
            status = add_primitive(builder, batch, attributes, corners, face, run, stride);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        first += length;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status compare_closing_corner(const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, uint32_t face, uint32_t first, uint32_t last,
    unsigned kind, const sulfur_mesh_attribute *attribute)
{
    uint32_t from, to;
    float first_value[4], last_value[4];
    sulfur_status status = read_attribute(batch, attribute == NULL ? attributes[kind] : attribute, kind,
        first, face, face, first_value, &from);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = read_attribute(batch, attribute == NULL ? attributes[kind] : attribute, kind,
        last, face, face, last_value, &to);
    if (status != SULFUR_STATUS_SUCCESS || from == to) {
        return status;
    }
    if (from == UINT32_MAX || to == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t components = sulfur_geometry_attribute_widths[kind] / sizeof(float);
    for (size_t i = 0; i < components; ++i) {
        if (first_value[i] != last_value[i]) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool omittable(sulfur_polygon_failure reason)
{
    return reason == SULFUR_POLYGON_REPEATED_VERTEX || reason == SULFUR_POLYGON_ZERO_AREA ||
        reason == SULFUR_POLYGON_INTERSECTING_BOUNDARY || reason == SULFUR_POLYGON_NONPLANAR_BOUNDARY ||
        reason == SULFUR_POLYGON_INVALID_PROJECTION || reason == SULFUR_POLYGON_NO_TRIANGULATION ||
        reason == SULFUR_POLYGON_TOO_FEW_VERTICES || reason == SULFUR_POLYGON_ATTRIBUTE_CONFLICT;
}

static sulfur_status emit_polygon(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, uint32_t first, uint32_t face,
    sulfur_vec3f *points, uint32_t *triangles)
{
    const uint32_t count = batch->polygon_sizes[face];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < count; ++i) {
        float position[3];
        uint32_t source;
        status = read_attribute(batch, &batch->positions, POSITION, first + i, face, face, position, &source);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        points[i] = (sulfur_vec3f){position[0], position[1], position[2]};
    }
    const sulfur_mesh_build_options *build = &builder->options;
    const uint64_t maximum = build->limits.max_polygon_work - builder->polygon_work;
    const uint64_t remaining = build->limits.max_work - builder->work;
    const uint64_t allowance = maximum < remaining ? maximum : remaining;
    const size_t available = build->limits.max_temporary_bytes - builder->temporary_bytes;
    sulfur_polygon_result result = {0};
    if (count > 3 && allowance == 0) {
        result.failure = SULFUR_POLYGON_WORK_LIMIT;
        status = SULFUR_STATUS_INVALID_RANGE;
    } else if (available == 0) {
        result.failure = SULFUR_POLYGON_MEMORY_LIMIT;
        status = SULFUR_STATUS_INVALID_RANGE;
    } else {
        const sulfur_polygon_options options = {.policy = build->polygon_policy,
            .relative_planarity = build->polygon_planarity > 0 ? build->polygon_planarity : 1e-5,
            .max_work = allowance, .max_temporary_bytes = available,
            .remove_closing_vertex = build->recover_polygon_closure,
            .cancelled = build->polygon_cancelled, .cancel_user = build->polygon_cancel_user};
        status = sulfur_polygon_triangulate_3d_ex_f32(points, count, &options,
            triangles, 3U * (count - 2U), &result);
        builder->work += result.work;
        builder->polygon_work += result.work;
        const size_t peak = builder->temporary_bytes + result.peak_temporary_bytes;
        if (peak > builder->peak_temporary_bytes) {
            builder->peak_temporary_bytes = peak;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && result.removed_closing_vertex) {
        const uint32_t retained = result.index_count / 3U + 2U;
        for (uint32_t corner = retained; corner < count && status == SULFUR_STATUS_SUCCESS; ++corner) {
            for (unsigned kind = 0; kind < ATTRIBUTE_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
                status = compare_closing_corner(batch, attributes, face, first, first + corner, kind, NULL);
            }
            for (uint32_t i = 0; i < batch->attribute_set_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const sulfur_mesh_input_attribute_set *set = &batch->attribute_sets[i];
                status = compare_closing_corner(batch, attributes, face, first, first + corner,
                    set->kind == SULFUR_MESH_TEXCOORD ? TEXCOORD : COLOR, &set->attribute);
            }
        }
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            result.failure = SULFUR_POLYGON_ATTRIBUTE_CONFLICT;
            result.removed_closing_vertex = false;
            result.index_count = 0;
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const bool omit = status != SULFUR_STATUS_SUCCESS && build->skip_invalid_polygon_faces && omittable(result.failure);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (result.index_count > build->limits.max_indices - builder->index_count) {
            result.failure = SULFUR_POLYGON_INDEX_CAPACITY;
            status = SULFUR_STATUS_INVALID_RANGE;
        } else if ((status = mesh_work(builder, result.index_count)) != SULFUR_STATUS_SUCCESS) {
            result.failure = SULFUR_POLYGON_WORK_LIMIT;
        } else {
            void *array;
            status = grow_array(builder, builder->corners, builder->index_count, &builder->corner_capacity,
                (size_t)builder->index_count + result.index_count, sizeof(*builder->corners), &array);
            if (status == SULFUR_STATUS_SUCCESS) {
                builder->corners = array;
            } else {
                result.failure = status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_POLYGON_ALLOCATION_FAILED :
                    SULFUR_POLYGON_MEMORY_LIMIT;
            }
        }
    }
    if (build->report_polygon != NULL) {
        build->report_polygon(batch->face_ids != NULL ? batch->face_ids[face] : face,
            &result, omit, build->polygon_user);
    }
    if (omit || (build->preserve_corner_order && build->deduplication != SULFUR_MESH_DEDUP_NONE)) {
        if (omit) {
            status = SULFUR_STATUS_SUCCESS;
        }
        const uint32_t corners = count - result.removed_closing_vertex;
        for (uint32_t i = 0; i < corners && status == SULFUR_STATUS_SUCCESS; ++i) {
            struct build_vertex vertex;
            status = read_corner(builder, batch, attributes, first + i, face, face, &vertex);
            if (status == SULFUR_STATUS_SUCCESS && !omit) {
                uint32_t rendered;
                status = add_vertex(builder, &vertex, &rendered);
            }
        }
    }
    for (uint32_t i = 0; i < result.index_count && status == SULFUR_STATUS_SUCCESS && !omit; i += 3) {
        const uint32_t corners[] = {first + triangles[i], first + triangles[i + 1U], first + triangles[i + 2U]};
        status = add_primitive(builder, batch, attributes, corners, face, face, 3);
    }
    return status;
}

sulfur_status emit_batch(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, const struct topology_size *size)
{
    if (batch->topology != SULFUR_MESH_INPUT_POLYGONS) {
        return emit_runs(builder, batch, attributes);
    }
    const uint32_t largest = size->largest_polygon;
    const size_t width = sizeof(sulfur_vec3f) + 3U * sizeof(uint32_t);
    if (!allocation_fits(largest, width)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t scratch = largest * width;
    sulfur_status status = temp_acquire(builder, scratch);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_vec3f *points = malloc(scratch);
    if (points == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        uint32_t *triangles = (void *)(points + largest);
        uint32_t first = 0;
        for (uint32_t face = 0; face < size->faces && status == SULFUR_STATUS_SUCCESS; ++face) {
            status = emit_polygon(builder, batch, attributes, first, face, points, triangles);
            first += batch->polygon_sizes[face];
        }
    }
    free(points);
    builder->temporary_bytes -= scratch;
    return status;
}


sulfur_status sulfur_mesh_compact_polygon_runs(uint32_t *vertices, uint32_t *corner_count,
    uint32_t *sizes, uint32_t *run_count, const bool *keep, uint32_t *faces, uint32_t *corners)
{
    if (vertices == NULL || corner_count == NULL || sizes == NULL || run_count == NULL ||
        keep == NULL || faces == NULL || corners == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t source_corner = 0;
    for (uint32_t i = 0; i < *run_count; ++i) {
        if (sizes[i] < 3 || sizes[i] > *corner_count - source_corner) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        source_corner += sizes[i];
    }
    if (source_corner != *corner_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t face = 0, corner = 0;
    source_corner = 0;
    for (uint32_t i = 0; i < *run_count; ++i) {
        const uint32_t size = sizes[i];
        if (keep[i]) {
            sizes[face] = size;
            faces[face++] = i;
            for (uint32_t j = 0; j < size; ++j) {
                corners[corner] = source_corner + j;
                vertices[corner++] = vertices[source_corner + j];
            }
        }
        source_corner += size;
    }
    *run_count = face;
    *corner_count = corner;
    return SULFUR_STATUS_SUCCESS;
}
