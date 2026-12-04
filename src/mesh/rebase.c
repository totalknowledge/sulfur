#include "mesh_internal.h"
#include <sulfur/math/transform.h>

#include <float.h>
#include <stdlib.h>
#include <string.h>

struct rebased_position {
    sulfur_vec3f position;
    uint32_t source;
};

static int compare_packed_position(const void *left, const void *right)
{
    const sulfur_vec3f a = ((const struct rebased_position *)left)->position;
    const sulfur_vec3f b = ((const struct rebased_position *)right)->position;
    if (a.x != b.x) return a.x < b.x ? -1 : 1;
    if (a.y != b.y) return a.y < b.y ? -1 : 1;
    if (a.z != b.z) return a.z < b.z ? -1 : 1;
    return 0;
}

sulfur_status sulfur_mesh_rebase_f64_to_f32(const double *values, uint32_t count,
    const uint32_t *indices, uint32_t index_count, sulfur_vec3d *origin, sulfur_vec3f *positions)
{
    if (values == NULL || count == 0 || origin == NULL || positions == NULL ||
        (indices == NULL) != (index_count == 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((uint64_t)count * sizeof(struct rebased_position) > SIZE_MAX ||
        (uint64_t)count * 3U * sizeof(*values) > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t references = indices != NULL ? index_count : count;
    const uint32_t first_index = indices != NULL ? indices[0] : 0;
    if (first_index >= count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bool *used = calloc(count, sizeof(*used));
    struct rebased_position *packed = malloc(count * sizeof(*packed));
    if (used == NULL || packed == NULL) {
        free(packed);
        free(used);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    double low[3], high[3];
    const double *first = values + (size_t)first_index * 3;
    for (unsigned axis = 0; axis < 3; ++axis) {
        low[axis] = high[axis] = first[axis];
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < references; ++i) {
        const uint32_t source = indices != NULL ? indices[i] : i;
        if (source >= count) {
            status = SULFUR_STATUS_INVALID_RANGE;
            goto finish;
        }
        if (used[source]) {
            continue;
        }
        used[source] = true;
        for (unsigned axis = 0; axis < 3; ++axis) {
            const double v = values[(size_t)source * 3 + axis];
            if (!isfinite(v)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                goto finish;
            }
            low[axis] = fmin(low[axis], v);
            high[axis] = fmax(high[axis], v);
        }
    }
    double center[3];
    for (unsigned axis = 0; axis < 3; ++axis) {
        center[axis] = low[axis] == high[axis] ? low[axis] : .5 * low[axis] + .5 * high[axis];
    }
    const sulfur_vec3d local_origin = {center[0], center[1], center[2]};
    uint32_t used_count = 0;
    bool rounded = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!used[i]) {
            positions[i] = (sulfur_vec3f){0};
            continue;
        }
        const double *xyz = values + (size_t)i * 3;
        const sulfur_vec3d value = {xyz[0], xyz[1], xyz[2]};
        const sulfur_vec3d p = sulfur_vec3d_sub(value, local_origin);
        if (fabs(p.x) > FLT_MAX || fabs(p.y) > FLT_MAX || fabs(p.z) > FLT_MAX) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        positions[i] = (sulfur_vec3f){(float)p.x, (float)p.y, (float)p.z};
        const sulfur_vec3f f = positions[i];
        rounded |= local_origin.x + f.x != value.x || local_origin.y + f.y != value.y || local_origin.z + f.z != value.z;
        packed[used_count++] = (struct rebased_position){f, i};
    }
    if (status == SULFUR_STATUS_SUCCESS && rounded) {
        qsort(packed, used_count, sizeof(*packed), compare_packed_position);
        for (uint32_t i = 1; i < used_count; ++i) {
            if (compare_packed_position(&packed[i - 1], &packed[i]) != 0) {
                continue;
            }
            const double *a = values + (size_t)packed[i - 1].source * 3;
            const double *b = values + (size_t)packed[i].source * 3;
            if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2]) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *origin = local_origin;
    }

finish:
    free(packed);
    free(used);
    return status;
}

sulfur_status sulfur_mesh_map_sparse_offsets(const sulfur_mesh_mappings *mappings, uint32_t source_count,
    const int32_t *indices, size_t index_count, const double *deltas, size_t delta_count,
    sulfur_mat4d to_mesh, sulfur_vec3f *source_scratch, sulfur_vec3f *positions)
{
    if (mappings == NULL || (mappings->vertex_count != 0 &&
        (positions == NULL || mappings->attribute_origins == NULL)) || (source_count != 0 && source_scratch == NULL) ||
        (index_count != 0 && indices == NULL) || (delta_count != 0 && deltas == NULL) ||
        delta_count > SIZE_MAX / sizeof(*deltas) / 3U ||
        !allocation_fits(source_count, sizeof(*source_scratch))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source_count != 0) {
        memset(source_scratch, 0, (size_t)source_count * sizeof(*source_scratch));
    }
    for (size_t i = 0; i < index_count; ++i) {
        const uint32_t source = (uint32_t)indices[i];
        if (indices[i] < 0 || source >= source_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (i < delta_count) {
            const double *d = deltas + 3U * i;
            const sulfur_vec3d offset = sulfur_transform_direction_f64(to_mesh, (sulfur_vec3d){d[0], d[1], d[2]});
            if (!(fabs(offset.x) <= FLT_MAX && fabs(offset.y) <= FLT_MAX && fabs(offset.z) <= FLT_MAX)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const sulfur_vec3f sum = sulfur_vec3f_add(source_scratch[source],
                (sulfur_vec3f){(float)offset.x, (float)offset.y, (float)offset.z});
            if (!isfinite(sum.x) || !isfinite(sum.y) || !isfinite(sum.z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            source_scratch[source] = sum;
        }
    }
    for (uint32_t i = 0; i < mappings->vertex_count; ++i) {
        if (mappings->attribute_origins[i].position >= source_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    for (uint32_t i = 0; i < mappings->vertex_count; ++i) {
        positions[i] = source_scratch[mappings->attribute_origins[i].position];
    }
    return SULFUR_STATUS_SUCCESS;
}
