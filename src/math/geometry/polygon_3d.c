#include "mesh_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { POLYGON_LOCAL_CORNERS = 16 };

typedef struct polygon_workspace {
    sulfur_vec3d *points;
    double *projected;
    uint32_t *ring;
    uint32_t *triangles;
} polygon_workspace;

static sulfur_vec3d point_at(const void *points, uint32_t index, bool single)
{
    if (single) {
        const sulfur_vec3f point = ((const sulfur_vec3f *)points)[index];
        return (sulfur_vec3d){point.x, point.y, point.z};
    }
    return ((const sulfur_vec3d *)points)[index];
}

static bool equal(sulfur_vec3d a, sulfur_vec3d b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static double magnitude(sulfur_vec3d point)
{
    return fmax(fabs(point.x), fmax(fabs(point.y), fabs(point.z)));
}

static double length(sulfur_vec3d point)
{
    const double squared = sulfur_vec3d_length_sq(point);
    return squared > 0 && isfinite(squared) ? sqrt(squared) : hypot(hypot(point.x, point.y), point.z);
}

static sulfur_vec3d scale(sulfur_vec3d point, int exponent)
{
    return (sulfur_vec3d){scalbn(point.x, exponent), scalbn(point.y, exponent), scalbn(point.z, exponent)};
}

static void project(const sulfur_vec3d *points, uint32_t count, unsigned projection, sulfur_vec3d normal,
    double *xy)
{
    if (projection < 3) {
        for (uint32_t i = 0; i < count; ++i) {
            const sulfur_vec3d point = points[i];
            xy[2U * i] = projection == 0 ? point.y : projection == 1 ? point.z : point.x;
            xy[2U * i + 1U] = projection == 0 ? point.z : projection == 1 ? point.x : point.y;
        }
    } else {
        const sulfur_vec3d axis = fabs(normal.x) < 0.8 ? (sulfur_vec3d){1, 0, 0} : (sulfur_vec3d){0, 1, 0};
        sulfur_vec3d first;
        (void)sulfur_vec3d_normalize(sulfur_vec3d_cross(normal, axis), &first);
        const sulfur_vec3d second = sulfur_vec3d_cross(normal, first);
        for (uint32_t i = 0; i < count; ++i) {
            xy[2U * i] = sulfur_vec3d_dot(points[i], first);
            xy[2U * i + 1U] = sulfur_vec3d_dot(points[i], second);
        }
    }
}

static sulfur_vec3d triangle_area(const sulfur_vec3d *points, const uint32_t *triangle)
{
    const sulfur_vec3d a = points[triangle[0]];
    return sulfur_vec3d_cross(sulfur_vec3d_sub(points[triangle[1]], a),
        sulfur_vec3d_sub(points[triangle[2]], a));
}

static double triangle_quality(const sulfur_vec3d *points, const uint32_t *triangle, sulfur_vec3d area)
{
    double squares = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_vec3d edge = sulfur_vec3d_sub(points[triangle[(i + 1U) % 3U]], points[triangle[i]]);
        squares += sulfur_vec3d_length_sq(edge);
    }
    return squares > 0 ? length(area) / squares : 0;
}

static double quad_quality(const sulfur_vec3d *points, const uint32_t *triangles, sulfur_vec3d a, sulfur_vec3d b)
{
    const double agreement = sulfur_vec3d_dot(a, b) / (length(a) * length(b));
    return fmin(triangle_quality(points, triangles, a), triangle_quality(points, triangles + 3, b)) *
        (2.0 + agreement);
}

static const uint32_t quad_diagonals[][6] = {{0, 1, 2, 0, 2, 3}, {1, 2, 3, 1, 3, 0}};

static uint32_t split_quad(const polygon_workspace *work, sulfur_vec3d normal, long double facing)
{
    double best = -1;
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t *triangles = quad_diagonals[i];
        const sulfur_vec3d a = triangle_area(work->points, triangles);
        const sulfur_vec3d b = triangle_area(work->points, triangles + 3);
        if ((polygon_turn(work->projected, triangles[0], triangles[1], triangles[2]) > 0) != (facing > 0) ||
            (polygon_turn(work->projected, triangles[3], triangles[4], triangles[5]) > 0) != (facing > 0) ||
            sulfur_vec3d_dot(a, normal) <= 0 || sulfur_vec3d_dot(b, normal) <= 0) {
            continue;
        }
        if (polygon_turn(work->projected, triangles[0], triangles[1], triangles[2]) == 0 ||
            polygon_turn(work->projected, triangles[3], triangles[4], triangles[5]) == 0) {
            continue;
        }
        const double score = quad_quality(work->points, triangles, a, b);
        if (score > best) {
            best = score;
            memcpy(work->triangles, triangles, sizeof(quad_diagonals[0]));
        }
    }
    return best >= 0 ? 6 : 0;
}

static uint32_t triangulate_projection(const polygon_workspace *work, uint32_t count,
    sulfur_vec3d normal, long double facing, bool nonplanar, polygon_work_meter *meter)
{
    const sulfur_polygon_options *options = meter->options;
    if (options->existing_indices != NULL) {
        const uint32_t *indices = options->existing_indices;
        long double area = 0;
        for (uint32_t i = 0; i < options->existing_index_count; i += 3) {
            const long double part = polygon_turn(work->projected, indices[i], indices[i + 1U], indices[i + 2U]);
            if (part == 0 || (part > 0) != (facing > 0) ||
                sulfur_vec3d_dot(triangle_area(work->points, indices + i), normal) <= 0) {
                return 0;
            }
            area += part;
        }
        if (fabsl(area - facing) > 64 * DBL_EPSILON * count * fabsl(facing)) {
            return 0;
        }
        memcpy(work->triangles, indices, options->existing_index_count * sizeof(*indices));
        return options->existing_index_count;
    }
    if (count == 4 && nonplanar) {
        return split_quad(work, normal, facing);
    }
    if (facing < 0) {
        for (uint32_t i = 0; i < count; ++i) {
            work->ring[i] = count - 1U - i;
        }
    }
    const uint32_t written = polygon_ear_clip(work->projected, work->ring, count, work->triangles, meter);
    for (uint32_t i = 0; i < written; i += 3) {
        if (facing < 0) {
            const uint32_t second = work->triangles[i + 1U];
            work->triangles[i + 1U] = work->triangles[i + 2U];
            work->triangles[i + 2U] = second;
        }
        if (sulfur_vec3d_dot(triangle_area(work->points, work->triangles + i), normal) <= 0) {
            return 0;
        }
    }
    return written;
}

static sulfur_status failure(sulfur_polygon_result *result, sulfur_polygon_failure reason)
{
    result->failure = reason;
    switch (reason) {
    case SULFUR_POLYGON_NONFINITE:
    case SULFUR_POLYGON_TOO_FEW_VERTICES:
    case SULFUR_POLYGON_REPEATED_VERTEX:
    case SULFUR_POLYGON_INTERSECTING_BOUNDARY:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_POLYGON_ALLOCATION_FAILED:
        return SULFUR_STATUS_ALLOCATION_FAILED;
    case SULFUR_POLYGON_CANCELLED:
        return SULFUR_STATUS_RESOURCE_BUSY;
    default:
        return SULFUR_STATUS_INVALID_RANGE;
    }
}

static unsigned dominant_axis(sulfur_vec3d normal)
{
    if (fabs(normal.z) > fmax(fabs(normal.x), fabs(normal.y))) {
        return 2;
    }
    return fabs(normal.y) > fabs(normal.x) ? 1 : 0;
}

bool polygon_convex_quad(const sulfur_vec3d points[4], uint32_t indices[6])
{
    const sulfur_vec3d a = triangle_area(points, quad_diagonals[0]);
    const sulfur_vec3d b = triangle_area(points, quad_diagonals[0] + 3);
    const sulfur_vec3d c = triangle_area(points, quad_diagonals[1]);
    const sulfur_vec3d d = triangle_area(points, quad_diagonals[1] + 3);
    const sulfur_vec3d normal = sulfur_vec3d_add(a, b);
    const unsigned axis = dominant_axis(normal);
    const sulfur_vec3d axes[] = {{1,0,0},{0,1,0},{0,0,1}};
    const sulfur_vec3d projection = sulfur_vec3d_dot(normal, axes[axis]) < 0 ?
        sulfur_vec3d_scale(axes[axis], -1) : axes[axis];
    const sulfur_vec3d areas[] = {a, b, c, d};
    for (unsigned i = 0; i < 4; ++i) {
        if (sulfur_vec3d_dot(areas[i], projection) <= 0 || sulfur_vec3d_dot(areas[i], normal) <= 0) return false;
    }
    const sulfur_vec3d edge = sulfur_vec3d_sub(points[3], points[0]);
    const double scale = sqrt(sulfur_vec3d_length_sq(a) * sulfur_vec3d_length_sq(edge));
    const bool planar = fabs(sulfur_vec3d_dot(a, edge)) <= 32 * DBL_EPSILON * scale;
    const bool alternate = !planar &&
        quad_quality(points, quad_diagonals[1], c, d) > quad_quality(points, quad_diagonals[0], a, b);
    memcpy(indices, quad_diagonals[alternate], sizeof(quad_diagonals[0]));
    return true;
}

bool polygon_spatial_edges_intersect(sulfur_vec3d a, sulfur_vec3d b, sulfur_vec3d c, sulfur_vec3d d,
    double *parameters)
{
    const sulfur_vec3d first = sulfur_vec3d_sub(b, a), second = sulfur_vec3d_sub(d, c);
    const sulfur_vec3d offset = sulfur_vec3d_sub(c, a);
    const sulfur_vec3d normal = sulfur_vec3d_cross(first, second);
    if (magnitude(normal) == 0) {
        if (parameters != NULL || magnitude(sulfur_vec3d_cross(first, offset)) != 0) {
            return false;
        }
        const unsigned axis = dominant_axis(first);
        const double ends[] = {axis == 0 ? a.x : axis == 1 ? a.y : a.z,
            axis == 0 ? b.x : axis == 1 ? b.y : b.z, axis == 0 ? c.x : axis == 1 ? c.y : c.z,
            axis == 0 ? d.x : axis == 1 ? d.y : d.z};
        return fmax(fmin(ends[0], ends[1]), fmin(ends[2], ends[3])) <=
            fmin(fmax(ends[0], ends[1]), fmax(ends[2], ends[3]));
    }
    const long double det = (long double)offset.x * ((long double)first.y * second.z - (long double)first.z * second.y) +
        (long double)offset.y * ((long double)first.z * second.x - (long double)first.x * second.z) +
        (long double)offset.z * ((long double)first.x * second.y - (long double)first.y * second.x);
    if (det != 0) {
        return false;
    }
    if (parameters != NULL) {
        const double length_sq = sulfur_vec3d_length_sq(normal);
        if (!(length_sq > 0) || !isfinite(length_sq)) return false;
        parameters[0] = sulfur_vec3d_dot(sulfur_vec3d_cross(offset, second), normal) / length_sq;
        parameters[1] = sulfur_vec3d_dot(sulfur_vec3d_cross(offset, first), normal) / length_sq;
        return parameters[0] > 0 && parameters[0] < 1 && parameters[1] > 0 && parameters[1] < 1;
    }
    const sulfur_vec3d edge_points[] = {a, b, c, d};
    double plane[8];
    project(edge_points, 4, dominant_axis(normal), normal, plane);
    return polygon_edges_intersect(plane, 0, 1, 2, 3);
}

static sulfur_polygon_failure spatial_boundary(const sulfur_vec3d *points, uint32_t count, polygon_work_meter *meter)
{
    for (uint32_t i = 0; i + 2U < count; ++i) {
        const uint32_t end = i == 0 ? count - 1U : count;
        if (!polygon_charge(meter, end - (i + 2U))) {
            return meter->result->failure;
        }
        for (uint32_t j = i + 2U; j < end; ++j) {
            if (polygon_spatial_edges_intersect(points[i], points[i + 1U], points[j], points[(j + 1U) % count], NULL)) {
                return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
            }
        }
    }
    return SULFUR_POLYGON_VALID;
}

static sulfur_status triangulate(const void *input, uint32_t count, bool single,
    const sulfur_polygon_options *options, uint32_t *indices, uint32_t capacity, sulfur_polygon_result *result)
{
    if (result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *result = (sulfur_polygon_result){0};
    const sulfur_polygon_options defaults = {.relative_planarity = 1e-5};
    if (options == NULL) {
        options = &defaults;
    }
    if (input == NULL || indices == NULL || count > UINT32_MAX / 3U ||
        (unsigned)options->policy > SULFUR_POLYGON_NONPLANAR || !isfinite(options->relative_planarity) ||
        options->relative_planarity < 0 || options->relative_planarity > 1) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count < 3) {
        return failure(result, SULFUR_POLYGON_TOO_FEW_VERTICES);
    }
    if (single && count == 3 && options->existing_indices == NULL) {
        if (options->cancelled != NULL && options->cancelled(options->cancel_user)) {
            return failure(result, SULFUR_POLYGON_CANCELLED);
        }
        if (capacity < 3) {
            return failure(result, SULFUR_POLYGON_INDEX_CAPACITY);
        }
        const sulfur_status status = sulfur_face_area_f32(input, count, &result->area);
        if (status != SULFUR_STATUS_SUCCESS) {
            return failure(result, status == SULFUR_STATUS_INVALID_ARGUMENT ? SULFUR_POLYGON_NONFINITE :
                SULFUR_POLYGON_ZERO_AREA);
        }
        indices[0] = 0;
        indices[1] = 1;
        indices[2] = 2;
        result->index_count = 3;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_vec3d origin = point_at(input, 0, single);
    double offsets = 0, coordinates = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec3d point = point_at(input, i, single);
        if (!isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
            return failure(result, SULFUR_POLYGON_NONFINITE);
        }
        offsets = fmax(offsets, magnitude(sulfur_vec3d_sub(point, origin)));
        coordinates = fmax(coordinates, magnitude(point));
    }
    while (options->remove_closing_vertex && count > 3 && equal(origin, point_at(input, count - 1U, single))) {
        --count;
        result->removed_closing_vertex = true;
    }
    if (capacity < 3U * (count - 2U)) {
        return failure(result, SULFUR_POLYGON_INDEX_CAPACITY);
    }
    if (options->existing_indices != NULL) {
        if (options->existing_index_count != 3U * (count - 2U)) {
            return failure(result, SULFUR_POLYGON_NO_TRIANGULATION);
        }
        for (uint32_t i = 0; i < options->existing_index_count; ++i) {
            if (options->existing_indices[i] >= count) {
                return failure(result, SULFUR_POLYGON_NO_TRIANGULATION);
            }
        }
    }
    const unsigned bytes_per_corner = sizeof(sulfur_vec3d) + 2 * sizeof(double) + 4 * sizeof(uint32_t);
    if (count > SIZE_MAX / bytes_per_corner) {
        return failure(result, SULFUR_POLYGON_MEMORY_LIMIT);
    }
    const size_t scratch = (size_t)count * bytes_per_corner;
    if (options->max_temporary_bytes != 0 && scratch > options->max_temporary_bytes) {
        return failure(result, SULFUR_POLYGON_MEMORY_LIMIT);
    }
    result->peak_temporary_bytes = scratch;
    sulfur_vec3d local_points[POLYGON_LOCAL_CORNERS];
    double local_projection[2 * POLYGON_LOCAL_CORNERS];
    uint32_t local_ring[POLYGON_LOCAL_CORNERS], local_triangles[3 * POLYGON_LOCAL_CORNERS];
    void *allocation = count > POLYGON_LOCAL_CORNERS ? malloc(scratch) : NULL;
    if (count > POLYGON_LOCAL_CORNERS && allocation == NULL) {
        return failure(result, SULFUR_POLYGON_ALLOCATION_FAILED);
    }
    polygon_workspace work = {local_points, local_projection, local_ring, local_triangles};
    if (allocation != NULL) {
        work.points = allocation;
        work.projected = (void *)(work.points + count);
        work.ring = (void *)(work.projected + 2U * count);
        work.triangles = work.ring + count;
    }

    sulfur_polygon_failure reason = SULFUR_POLYGON_VALID;
    int exponent = 0;
    const bool wide = !isfinite(offsets);
    (void)frexp(wide ? coordinates : offsets, &exponent);
    const double factor = exponent >= -1023 && exponent <= 1023 ? scalbn(1, -exponent) : 0;
    const sulfur_vec3d base = wide ? scale(origin, -exponent) : origin;
    double extent_squared = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec3d point = point_at(input, i, single);
        if (wide) {
            work.points[i] = sulfur_vec3d_sub(scale(point, -exponent), base);
        } else {
            const sulfur_vec3d offset = sulfur_vec3d_sub(point, base);
            work.points[i] = factor != 0 ? sulfur_vec3d_scale(offset, factor) : scale(offset, -exponent);
        }
        extent_squared = fmax(extent_squared, sulfur_vec3d_length_sq(work.points[i]));
    }
    const double extent = sqrt(extent_squared);
    sulfur_vec3d area = {0}, strongest = {0};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t next = (i + 1U) % count;
        if (equal(work.points[i], work.points[next])) {
            reason = SULFUR_POLYGON_REPEATED_VERTEX;
            goto done;
        }
        const sulfur_vec3d cross = sulfur_vec3d_cross(work.points[i], work.points[next]);
        area = sulfur_vec3d_add(area, cross);
        if (magnitude(cross) > magnitude(strongest)) {
            strongest = cross;
        }
    }
    const double area_length = length(area);
    const double strongest_length = length(strongest);
    if (strongest_length == 0) {
        reason = SULFUR_POLYGON_ZERO_AREA;
        goto done;
    }
    const sulfur_vec3d reference = area_length != 0 ? area : strongest;
    const double reference_length = area_length != 0 ? area_length : strongest_length;
    const sulfur_vec3d normal = {reference.x / reference_length, reference.y / reference_length,
        reference.z / reference_length};
    result->area = scale(area, 2 * exponent);
    double deviation = 0;
    for (uint32_t i = 1; i < count; ++i) {
        deviation = fmax(deviation, fabs(sulfur_vec3d_dot(work.points[i], normal)));
    }
    result->relative_deviation = deviation / extent;
    result->planarity_deviation = scalbn(deviation, exponent);
    result->nonplanar = count > 3 && result->relative_deviation > options->relative_planarity;
    if (result->nonplanar && options->policy == SULFUR_POLYGON_PLANAR) {
        reason = SULFUR_POLYGON_NONPLANAR_BOUNDARY;
        goto done;
    }
    if (options->cancelled != NULL && options->cancelled(options->cancel_user)) {
        reason = SULFUR_POLYGON_CANCELLED;
        goto done;
    }
    if (count == 3) {
        const uint32_t first = options->existing_indices == NULL ? 0 : options->existing_indices[0];
        if (options->existing_indices != NULL &&
            (options->existing_indices[1] != (first + 1U) % 3U ||
             options->existing_indices[2] != (first + 2U) % 3U)) {
            reason = SULFUR_POLYGON_NO_TRIANGULATION;
            goto done;
        }
        indices[0] = first;
        indices[1] = (first + 1U) % 3U;
        indices[2] = (first + 2U) % 3U;
        result->index_count = 3;
        goto done;
    }

    const unsigned dominant = dominant_axis(normal);
    const unsigned projections[] = {dominant, 3, (dominant + 1U) % 3U, (dominant + 2U) % 3U};
    const unsigned limit = result->nonplanar ? 4 : 1;
    polygon_work_meter meter = {options, result};
    reason = SULFUR_POLYGON_INVALID_PROJECTION;
    for (unsigned j = 0; j < limit; ++j) {
        if (!polygon_charge(&meter, count)) {
            reason = result->failure;
            break;
        }
        ++result->projection_attempts;
        project(work.points, count, projections[j], normal, work.projected);
        for (uint32_t i = 0; i < count; ++i) {
            work.ring[i] = i;
        }
        long double facing;
        const sulfur_polygon_failure projected = polygon_validate_ring(work.projected, work.ring, count, &facing, &meter);
        if (projected != SULFUR_POLYGON_VALID) {
            if (result->failure != SULFUR_POLYGON_VALID) {
                reason = result->failure;
                break;
            }
            if (!result->nonplanar) {
                reason = projected;
            } else if (j == 0) {
                const sulfur_polygon_failure boundary = spatial_boundary(work.points, count, &meter);
                if (boundary != SULFUR_POLYGON_VALID) {
                    reason = boundary;
                    break;
                }
            }
            continue;
        }
        if (area_length == 0) {
            reason = SULFUR_POLYGON_ZERO_AREA;
            break;
        }
        if (!polygon_charge(&meter, count)) {
            reason = result->failure;
            break;
        }
        const uint32_t written = triangulate_projection(&work, count, normal, facing, result->nonplanar, &meter);
        if (written != 3U * (count - 2U)) {
            if (result->failure != SULFUR_POLYGON_VALID) {
                reason = result->failure;
                break;
            }
            reason = SULFUR_POLYGON_NO_TRIANGULATION;
            continue;
        }
        memcpy(indices, work.triangles, written * sizeof(*indices));
        result->index_count = written;
        reason = SULFUR_POLYGON_VALID;
        break;
    }

done:
    free(allocation);
    return reason == SULFUR_POLYGON_VALID ? SULFUR_STATUS_SUCCESS : failure(result, reason);
}

sulfur_status sulfur_polygon_triangulate_3d_ex_f32(const sulfur_vec3f *points, uint32_t count,
    const sulfur_polygon_options *options, uint32_t *indices, uint32_t capacity, sulfur_polygon_result *result)
{
    return triangulate(points, count, true, options, indices, capacity, result);
}

sulfur_status sulfur_polygon_triangulate_3d_ex_f64(const sulfur_vec3d *points, uint32_t count,
    const sulfur_polygon_options *options, uint32_t *indices, uint32_t capacity, sulfur_polygon_result *result)
{
    return triangulate(points, count, false, options, indices, capacity, result);
}

sulfur_status sulfur_polygon_triangulate_3d_f32(const sulfur_vec3f *points, uint32_t count,
    uint32_t *indices, sulfur_vec3d *area)
{
    return sulfur_polygon_triangulate_3d_with_tolerance_f32(points, count, 1e-5, indices, area);
}

sulfur_status sulfur_polygon_triangulate_3d_with_tolerance_f32(const sulfur_vec3f *points, uint32_t count,
    double relative_planarity, uint32_t *indices, sulfur_vec3d *area)
{
    if (area == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_polygon_result result;
    const sulfur_polygon_options options = {.relative_planarity = relative_planarity};
    const sulfur_status status = sulfur_polygon_triangulate_3d_ex_f32(points, count, &options, indices,
        count >= 3 && count <= UINT32_MAX / 3U ? 3U * (count - 2U) : 0, &result);
    *area = result.area;
    return status;
}

const char *sulfur_polygon_failure_string(sulfur_polygon_failure failure)
{
    static const char *const descriptions[] = {
        "valid polygon", "nonfinite coordinate", "insufficient distinct vertices", "repeated boundary vertex",
        "zero polygon area", "self-intersecting boundary", "exceeds strict planarity tolerance",
        "no simple projection", "no valid triangulation", "polygon work limit exceeded", "polygon memory limit exceeded",
        "polygon allocation failed", "insufficient index capacity", "polygon processing cancelled",
        "redundant corner has distinct authored attributes",
    };
    return (unsigned)failure < sizeof(descriptions) / sizeof(descriptions[0]) ?
        descriptions[failure] : "unknown polygon failure";
}
