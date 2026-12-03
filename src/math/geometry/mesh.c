#include "mesh_internal.h"
#include <sulfur/math/coordinate.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

const size_t sulfur_geometry_attribute_widths[ATTRIBUTE_COUNT] = {
    sizeof(sulfur_vec3f), sizeof(sulfur_vec3f), sizeof(sulfur_vec2f), sizeof(sulfur_vec4f), sizeof(sulfur_vec4f),
};

sulfur_status sulfur_aabb_transform_f64(sulfur_aabbd bounds, sulfur_mat4d transform, sulfur_aabbd *result)
{
    if (result == NULL || !sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double lower[] = {bounds.min.x, bounds.min.y, bounds.min.z};
    const double upper[] = {bounds.max.x, bounds.max.y, bounds.max.z};
    for (size_t i = 0U; i < 3U; ++i) {
        if (!isfinite(lower[i]) || !isfinite(upper[i]) || lower[i] > upper[i]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    double minimum[3], maximum[3];
    for (size_t row = 0U; row < 3U; ++row) {
        minimum[row] = transform.m[row * 4U + 3U];
        maximum[row] = minimum[row];
        for (size_t column = 0U; column < 3U; ++column) {
            const double coefficient = transform.m[row * 4U + column];
            minimum[row] += coefficient * (coefficient < 0.0 ? upper[column] : lower[column]);
            maximum[row] += coefficient * (coefficient < 0.0 ? lower[column] : upper[column]);
        }
        if (!isfinite(minimum[row]) || !isfinite(maximum[row])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *result = (sulfur_aabbd){.min = {minimum[0], minimum[1], minimum[2]}, .max = {maximum[0], maximum[1], maximum[2]}};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_geometry_allocate_array(size_t count, size_t width, size_t limit, size_t *allocated,
                                             void **output)
{
    *output = NULL;
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (width == 0U || *allocated > limit || count > (limit - *allocated) / width) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *data = calloc(count, width);
    if (data == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *allocated += count * width;
    *output = data;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_geometry_allocate_vertices(uint32_t count, unsigned mask, size_t limit, size_t *allocated,
                                                sulfur_geometry_vertices *vertices)
{
    void *arrays[ATTRIBUTE_COUNT] = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        if ((mask & (1U << i)) != 0U) {
            status = sulfur_geometry_allocate_array(count, sulfur_geometry_attribute_widths[i], limit, allocated,
                                                    &arrays[i]);
        }
    }
    *vertices = (sulfur_geometry_vertices){.positions = arrays[POSITION], .normals = arrays[NORMAL],
        .texcoords = arrays[TEXCOORD], .colors = arrays[COLOR], .tangents = arrays[TANGENT]};
    return status;
}

void sulfur_geometry_free_vertices(sulfur_geometry_vertices vertices)
{
    free(vertices.positions);
    free(vertices.normals);
    free(vertices.texcoords);
    free(vertices.colors);
    free(vertices.tangents);
}

static double polygon_cross(const float *positions, uint32_t first,
                            uint32_t second, uint32_t third)
{
    double ax = (double)positions[(size_t)second * 2U] - positions[(size_t)first * 2U];
    double ay = (double)positions[(size_t)second * 2U + 1U] - positions[(size_t)first * 2U + 1U];
    double bx = (double)positions[(size_t)third * 2U] - positions[(size_t)first * 2U];
    double by = (double)positions[(size_t)third * 2U + 1U] - positions[(size_t)first * 2U + 1U];
    return ax * by - ay * bx;
}

static bool polygon_same_point(const float *positions, uint32_t first,
                               uint32_t second)
{
    return positions[(size_t)first * 2U] == positions[(size_t)second * 2U] &&
           positions[(size_t)first * 2U + 1U] == positions[(size_t)second * 2U + 1U];
}

bool sulfur_point_on_segment_f32(sulfur_vec2f point, sulfur_vec2f start, sulfur_vec2f end)
{
    double dx = (double)end.x - start.x, dy = (double)end.y - start.y;
    double px = (double)point.x - start.x, py = (double)point.y - start.y;
    return dx * py == dy * px &&
        point.x >= fminf(start.x, end.x) && point.x <= fmaxf(start.x, end.x) &&
        point.y >= fminf(start.y, end.y) && point.y <= fmaxf(start.y, end.y);
}

static bool polygon_on_segment(const float *positions, uint32_t first,
                               uint32_t middle, uint32_t last)
{
    size_t a = (size_t)first * 2U, b = (size_t)middle * 2U, c = (size_t)last * 2U;
    return sulfur_point_on_segment_f32((sulfur_vec2f){positions[b], positions[b + 1U]},
        (sulfur_vec2f){positions[a], positions[a + 1U]},
        (sulfur_vec2f){positions[c], positions[c + 1U]});
}

static bool polygon_edges_intersect(const float *positions, uint32_t a,
                                    uint32_t b, uint32_t c, uint32_t d)
{
    double ab_c = polygon_cross(positions, a, b, c);
    double ab_d = polygon_cross(positions, a, b, d);
    double cd_a = polygon_cross(positions, c, d, a);
    double cd_b = polygon_cross(positions, c, d, b);
    if (((ab_c > 0.0 && ab_d < 0.0) || (ab_c < 0.0 && ab_d > 0.0)) &&
        ((cd_a > 0.0 && cd_b < 0.0) || (cd_a < 0.0 && cd_b > 0.0))) {
        return true;
    }
    return (ab_c == 0.0 && polygon_on_segment(positions, a, c, b)) ||
           (ab_d == 0.0 && polygon_on_segment(positions, a, d, b)) ||
           (cd_a == 0.0 && polygon_on_segment(positions, c, a, d)) ||
           (cd_b == 0.0 && polygon_on_segment(positions, c, b, d));
}

static bool polygon_contains(const float *positions, const uint32_t *contour,
                             uint32_t count, double x, double y)
{
    bool inside = false;
    for (uint32_t i = 0U, previous = count - 1U; i < count; previous = i++) {
        double ax = positions[(size_t)contour[i] * 2U];
        double ay = positions[(size_t)contour[i] * 2U + 1U];
        double bx = positions[(size_t)contour[previous] * 2U];
        double by = positions[(size_t)contour[previous] * 2U + 1U];
        if ((ay > y) != (by > y) &&
            x < ax + (y - ay) * (bx - ax) / (by - ay)) {
            inside = !inside;
        }
    }
    return inside;
}

static bool polygon_bridge_visible(const float *positions,
                                   const uint32_t *ring, uint32_t ring_count,
                                   const uint32_t *offsets,
                                   const sulfur_polygon_desc *desc,
                                   uint32_t outer, uint32_t hole)
{
    for (uint32_t i = 0U; i < ring_count; ++i) {
        uint32_t a = ring[i];
        uint32_t b = ring[(i + 1U) % ring_count];
        if (a != outer && b != outer &&
            polygon_edges_intersect(positions, outer, hole, a, b)) {
            return false;
        }
    }
    for (uint32_t contour = 1U; contour < desc->contour_count; ++contour) {
        for (uint32_t i = offsets[contour]; i < offsets[contour + 1U]; ++i) {
            uint32_t next = i + 1U == offsets[contour + 1U] ? offsets[contour] : i + 1U;
            if (i != hole && next != hole &&
                polygon_edges_intersect(positions, outer, hole, i, next)) {
                return false;
            }
        }
    }
    double midpoint_x = ((double)positions[(size_t)outer * 2U] +
                         positions[(size_t)hole * 2U]) * 0.5;
    double midpoint_y = ((double)positions[(size_t)outer * 2U + 1U] +
                         positions[(size_t)hole * 2U + 1U]) * 0.5;
    if (!polygon_contains(positions, ring, ring_count, midpoint_x, midpoint_y)) {
        return false;
    }
    for (uint32_t contour = 1U; contour < desc->contour_count; ++contour) {
        bool inside = false;
        for (uint32_t i = offsets[contour], previous = offsets[contour + 1U] - 1U;
             i < offsets[contour + 1U]; previous = i++) {
            double ax = positions[(size_t)i * 2U];
            double ay = positions[(size_t)i * 2U + 1U];
            double bx = positions[(size_t)previous * 2U];
            double by = positions[(size_t)previous * 2U + 1U];
            if ((ay > midpoint_y) != (by > midpoint_y) &&
                midpoint_x < ax + (midpoint_y - ay) * (bx - ax) / (by - ay)) {
                inside = !inside;
            }
        }
        if (inside) {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_polygon_triangulate_f32(
    const sulfur_polygon_desc *desc, uint32_t **indices,
    uint32_t *index_count)
{
    if (indices == NULL || index_count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *indices = NULL;
    *index_count = 0U;
    if (desc == NULL || desc->positions == NULL || desc->contour_vertex_counts == NULL ||
        desc->contour_count == 0U ||
        desc->contour_count > (UINT32_MAX - 2U) / 2U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t total = 0U;
    for (uint32_t i = 0U; i < desc->contour_count; ++i) {
        if (desc->contour_vertex_counts[i] < 3U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        total += desc->contour_vertex_counts[i];
    }
    uint64_t ring_size = total + 2U * (desc->contour_count - 1U);
    if (total > UINT32_MAX || ring_size > UINT32_MAX / 3U ||
        ring_size > SIZE_MAX / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const float *positions = desc->positions;
    uint32_t *offsets = calloc((size_t)desc->contour_count + 1U, sizeof(*offsets));
    uint32_t *ring = calloc((size_t)ring_size, sizeof(*ring));
    uint32_t *result = calloc((size_t)(ring_size - 2U) * 3U, sizeof(*result));
    if (offsets == NULL || ring == NULL || result == NULL) {
        free(offsets);
        free(ring);
        free(result);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    double *areas = calloc(desc->contour_count, sizeof(*areas));
    if (areas == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    for (uint32_t contour = 0U; contour < desc->contour_count; ++contour) {
        offsets[contour + 1U] = offsets[contour] + desc->contour_vertex_counts[contour];
        uint32_t start = offsets[contour];
        uint32_t count = desc->contour_vertex_counts[contour];
        for (uint32_t i = 0U; i < count; ++i) {
            uint32_t a = start + i;
            uint32_t b = start + (i + 1U) % count;
            uint32_t c = start + (i + 2U) % count;
            if (!isfinite(positions[(size_t)a * 2U]) ||
                !isfinite(positions[(size_t)a * 2U + 1U]) ||
                polygon_same_point(positions, a, b) ||
                polygon_cross(positions, a, b, c) == 0.0) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                goto cleanup;
            }
            areas[contour] += polygon_cross(positions, start, a, b);
            for (uint32_t j = i + 1U; j < count; ++j) {
                if (j == i + 1U || (i == 0U && j == count - 1U)) {
                    continue;
                }
                uint32_t d = start + j;
                uint32_t e = start + (j + 1U) % count;
                if (polygon_edges_intersect(positions, a, b, d, e)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    goto cleanup;
                }
            }
        }
        if (areas[contour] == 0.0) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    for (uint32_t first = 0U; first < desc->contour_count; ++first) {
        for (uint32_t second = first + 1U; second < desc->contour_count; ++second) {
            for (uint32_t a = offsets[first]; a < offsets[first + 1U]; ++a) {
                uint32_t b = a + 1U == offsets[first + 1U] ? offsets[first] : a + 1U;
                for (uint32_t c = offsets[second]; c < offsets[second + 1U]; ++c) {
                    uint32_t d = c + 1U == offsets[second + 1U] ? offsets[second] : c + 1U;
                    if (polygon_edges_intersect(positions, a, b, c, d)) {
                        status = SULFUR_STATUS_INVALID_ARGUMENT;
                        goto cleanup;
                    }
                }
            }
        }
    }
    uint32_t outer_count = desc->contour_vertex_counts[0];
    for (uint32_t contour = 1U; contour < desc->contour_count; ++contour) {
        double x = positions[(size_t)offsets[contour] * 2U];
        double y = positions[(size_t)offsets[contour] * 2U + 1U];
        for (uint32_t i = 0U; i < outer_count; ++i) {
            ring[i] = i;
        }
        if (!polygon_contains(positions, ring, outer_count, x, y)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            goto cleanup;
        }
        for (uint32_t other = 1U; other < desc->contour_count; ++other) {
            if (other == contour) {
                continue;
            }
            bool inside = false;
            for (uint32_t i = offsets[other], previous = offsets[other + 1U] - 1U;
                 i < offsets[other + 1U]; previous = i++) {
                double ax = positions[(size_t)i * 2U];
                double ay = positions[(size_t)i * 2U + 1U];
                double bx = positions[(size_t)previous * 2U];
                double by = positions[(size_t)previous * 2U + 1U];
                if ((ay > y) != (by > y) &&
                    x < ax + (y - ay) * (bx - ax) / (by - ay)) {
                    inside = !inside;
                }
            }
            if (inside) {
                status = SULFUR_STATUS_UNSUPPORTED;
                goto cleanup;
            }
        }
    }
    uint32_t ring_count = outer_count;
    for (uint32_t i = 0U; i < outer_count; ++i) {
        ring[i] = areas[0] > 0.0 ? i : outer_count - 1U - i;
    }
    for (uint32_t contour = 1U; contour < desc->contour_count; ++contour) {
        uint32_t start = offsets[contour];
        uint32_t count = desc->contour_vertex_counts[contour];
        uint32_t hole = start;
        for (uint32_t i = start + 1U; i < start + count; ++i) {
            if (positions[(size_t)i * 2U] > positions[(size_t)hole * 2U]) {
                hole = i;
            }
        }
        uint32_t bridge = UINT32_MAX;
        double shortest = INFINITY;
        for (uint32_t i = 0U; i < ring_count; ++i) {
            uint32_t candidate = ring[i];
            if (candidate >= outer_count || !polygon_bridge_visible(
                    positions, ring, ring_count, offsets, desc, candidate, hole)) {
                continue;
            }
            double dx = (double)positions[(size_t)candidate * 2U] -
                        positions[(size_t)hole * 2U];
            double dy = (double)positions[(size_t)candidate * 2U + 1U] -
                        positions[(size_t)hole * 2U + 1U];
            double distance = dx * dx + dy * dy;
            if (distance < shortest) {
                shortest = distance;
                bridge = i;
            }
        }
        if (bridge == UINT32_MAX) {
            status = SULFUR_STATUS_UNSUPPORTED;
            goto cleanup;
        }
        memmove(ring + bridge + count + 3U, ring + bridge + 1U,
                (size_t)(ring_count - bridge - 1U) * sizeof(*ring));
        for (uint32_t i = 0U; i < count; ++i) {
            uint32_t local = (hole - start + i) % count;
            if (areas[contour] > 0.0) {
                local = (hole - start + count - i) % count;
            }
            ring[bridge + 1U + i] = start + local;
        }
        ring[bridge + count + 1U] = hole;
        ring[bridge + count + 2U] = ring[bridge];
        ring_count += count + 2U;
    }
    uint32_t written = 0U;
    while (ring_count > 3U) {
        bool clipped = false;
        for (uint32_t i = 0U; i < ring_count; ++i) {
            uint32_t previous = ring[(i + ring_count - 1U) % ring_count];
            uint32_t current = ring[i];
            uint32_t next = ring[(i + 1U) % ring_count];
            if (polygon_cross(positions, previous, current, next) <= 0.0) {
                continue;
            }
            bool contains_vertex = false;
            for (uint32_t j = 0U; j < ring_count; ++j) {
                uint32_t vertex = ring[j];
                if (j == i || j == (i + 1U) % ring_count ||
                    j == (i + ring_count - 1U) % ring_count ||
                    polygon_same_point(positions, vertex, previous) ||
                    polygon_same_point(positions, vertex, current) ||
                    polygon_same_point(positions, vertex, next)) {
                    continue;
                }
                double ab = polygon_cross(positions, previous, current, vertex);
                double bc = polygon_cross(positions, current, next, vertex);
                double ca = polygon_cross(positions, next, previous, vertex);
                if (ab >= 0.0 && bc >= 0.0 && ca >= 0.0) {
                    contains_vertex = true;
                    break;
                }
            }
            if (contains_vertex) {
                continue;
            }
            result[written++] = previous;
            result[written++] = current;
            result[written++] = next;
            memmove(ring + i, ring + i + 1U,
                    (size_t)(ring_count - i - 1U) * sizeof(*ring));
            --ring_count;
            clipped = true;
            break;
        }
        if (!clipped) {
            status = SULFUR_STATUS_UNSUPPORTED;
            goto cleanup;
        }
    }
    if (polygon_cross(positions, ring[0], ring[1], ring[2]) <= 0.0) {
        status = SULFUR_STATUS_UNSUPPORTED;
        goto cleanup;
    }
    result[written++] = ring[0];
    result[written++] = ring[1];
    result[written++] = ring[2];
    *indices = result;
    *index_count = written;
    result = NULL;

cleanup:
    free(areas);
    free(result);
    free(ring);
    free(offsets);
    return status;
}

static sulfur_vec3d surface_edge(sulfur_vec3f from, sulfur_vec3f to)
{
    return (sulfur_vec3d){(double)to.x - from.x, (double)to.y - from.y, (double)to.z - from.z};
}

static bool finite_position(sulfur_vec3f point)
{
    return isfinite(point.x) && isfinite(point.y) && isfinite(point.z);
}

sulfur_status sulfur_face_area_f32(const sulfur_vec3f *points, size_t count,
                                    sulfur_vec3d *area)
{
    if (points == NULL || count < 3U || area == NULL || !finite_position(points[0]) ||
        !finite_position(points[1])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d previous = surface_edge(points[0], points[1]);
    sulfur_vec3d sum = {0};
    for (size_t i = 2U; i < count; ++i) {
        if (!finite_position(points[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_vec3d next = surface_edge(points[0], points[i]);
        sum = sulfur_vec3d_add(sum, sulfur_vec3d_cross(previous, next));
        previous = next;
    }
    if (sulfur_vec3d_length_sq(sum) == 0.0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *area = sum;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_face_normal_f32(const sulfur_vec3f *points, size_t count,
                                      sulfur_vec3f *normal)
{
    if (normal == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d area, unit;
    sulfur_status status = sulfur_face_area_f32(points, count, &area);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_vec3d_normalize(area, &unit);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *normal = (sulfur_vec3f){(float)unit.x, (float)unit.y, (float)unit.z};
    }
    return status;
}

typedef struct surface_face {
    uint32_t id;
    uint32_t triangle;
    sulfur_vec3d area;
    sulfur_vec3d unit;
} surface_face;

typedef struct surface_half_edge {
    uint64_t low;
    uint64_t high;
    uint32_t from;
    uint32_t to;
    bool forward;
} surface_half_edge;

typedef struct surface_corner {
    uint32_t index;
    uint32_t source;
    uint32_t face;
    uint32_t root;
} surface_corner;

static int compare_u32(uint32_t a, uint32_t b)
{
    return (a > b) - (a < b);
}

static int compare_surface_faces(const void *left, const void *right)
{
    const surface_face *a = left, *b = right;
    int order = compare_u32(a->id, b->id);
    return order != 0 ? order : compare_u32(a->triangle, b->triangle);
}

static int compare_surface_edges(const void *left, const void *right)
{
    const surface_half_edge *a = left, *b = right;
    if (a->low != b->low) return a->low < b->low ? -1 : 1;
    if (a->high != b->high) return a->high < b->high ? -1 : 1;
    return compare_u32(a->from,b->from);
}

static int compare_corner_faces(const void *left, const void *right)
{
    const surface_corner *a = left, *b = right;
    int order = compare_u32(a->root, b->root);
    return order != 0 ? order : compare_u32(a->face, b->face);
}

static int compare_corner_vertices(const void *left, const void *right)
{
    const surface_corner *a = left, *b = right;
    int order = compare_u32(a->source, b->source);
    return order != 0 ? order : compare_u32(a->root, b->root);
}

static uint32_t surface_root(uint32_t *parents, uint32_t index)
{
    while (parents[index] != index) {
        parents[index] = parents[parents[index]];
        index = parents[index];
    }
    return index;
}

static void join_surface(uint32_t *parents, uint32_t a, uint32_t b)
{
    a = surface_root(parents, a);
    b = surface_root(parents, b);
    if (a != b) {
        parents[a < b ? b : a] = a < b ? a : b;
    }
}

static bool same_surface_position(sulfur_vec3f a, sulfur_vec3f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

void sulfur_surface_normals_destroy(sulfur_surface_normals *normals)
{
    if (normals != NULL) {
        free(normals->normals);
        free(normals->source_vertices);
        free(normals->indices);
        *normals = (sulfur_surface_normals){0};
    }
}

sulfur_status sulfur_surface_normals_generate(const sulfur_surface_normal_desc *desc,
                                              sulfur_surface_normals *normals)
{
    if (normals == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *normals = (sulfur_surface_normals){0};
    const double pi = acos(-1.0);
    if (desc == NULL || desc->positions == NULL || desc->vertex_count < (desc->allow_degenerate ? 1U : 3U) ||
        (desc->indices == NULL) != (desc->index_count == 0U) ||
        !isfinite(desc->crease_radians) || desc->crease_radians < 0.0 ||
        desc->crease_radians > pi) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t count = desc->indices == NULL ? desc->vertex_count : desc->index_count;
    if (count < 3U || count % 3U != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t triangles = count / 3U;
    surface_face *faces = calloc(triangles, sizeof(*faces));
    surface_half_edge *edges = calloc(count, sizeof(*edges));
    surface_corner *corners = calloc(count, sizeof(*corners));
    uint32_t *parents = calloc(count, sizeof(*parents));
    sulfur_vec3d *sums = calloc(count, sizeof(*sums));
    sulfur_surface_normals result = {
        .normals = calloc(count, sizeof(*result.normals)),
        .source_vertices = calloc(count, sizeof(*result.source_vertices)),
        .indices = calloc(count, sizeof(*result.indices)),
        .index_count = count,
    };
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (faces == NULL || edges == NULL || corners == NULL || parents == NULL || sums == NULL ||
        result.normals == NULL || result.source_vertices == NULL || result.indices == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto finish;
    }

    uint32_t edge_count = 0;
    for (uint32_t i = 0U; i < triangles; ++i) {
        sulfur_vec3f positions[3];
        uint64_t ids[3];
        uint32_t base = i * 3U;
        for (uint32_t j = 0U; j < 3U; ++j) {
            uint32_t index = base + j;
            uint32_t source = desc->indices == NULL ? index : desc->indices[index];
            if (source >= desc->vertex_count || !finite_position(desc->positions[source])) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                goto finish;
            }
            positions[j] = desc->positions[source];
            const uint32_t position = desc->position_ids == NULL ? source : desc->position_ids[source];
            const uint32_t domain = desc->position_domains == NULL ? 0U : desc->position_domains[source];
            ids[j] = (uint64_t)position << 32U | domain;
            corners[index] = (surface_corner){.index = index, .source = source};
            parents[index] = index;
        }
        sulfur_vec3d area = sulfur_vec3d_cross(surface_edge(positions[0], positions[1]),
                                               surface_edge(positions[0], positions[2]));
        const bool degenerate = sulfur_vec3d_dot(area, area) == 0.0 || ids[0] == ids[1] ||
            ids[1] == ids[2] || ids[2] == ids[0];
        if (degenerate && !desc->allow_degenerate) {
            status = SULFUR_STATUS_INVALID_RANGE;
            goto finish;
        }
        if (degenerate) {
            area = (sulfur_vec3d){0};
            for (uint32_t j = 1U; j < 3U; ++j) {
                for (uint32_t k = 0U; k < j; ++k) {
                    if (corners[base + j].source == corners[base + k].source) {
                        join_surface(parents, base + j, base + k);
                    }
                }
            }
        }
        faces[i] = (surface_face){
            .id = desc->face_ids == NULL ? i : desc->face_ids[i], .triangle = i, .area = area,
        };
        const uint32_t group = desc->smoothing_groups != NULL ? desc->smoothing_groups[i] : 1U;
        for (uint32_t j = 0U; j < 3U && !degenerate; ++j) {
            if (desc->smooth_by_position && desc->smooth && group != 0U) {
                edges[edge_count++] = (surface_half_edge){.low = ids[j], .high = group, .from = base + j};
                continue;
            }
            if (desc->smooth_by_position && desc->smooth) {
                edges[edge_count++] = (surface_half_edge){.low = ids[j],
                    .high = UINT64_C(1) << 32U | faces[i].id, .from = base + j};
                continue;
            }
            uint32_t next = (j + 1U) % 3U;
            bool forward = ids[j] < ids[next];
            edges[edge_count++] = (surface_half_edge){
                .low = forward ? ids[j] : ids[next], .high = forward ? ids[next] : ids[j],
                .from = base + j, .to = base + next, .forward = forward,
            };
        }
    }
    qsort(faces, triangles, sizeof(*faces), compare_surface_faces);
    for (uint32_t start = 0U; start < triangles;) {
        uint32_t end = start;
        sulfur_vec3d area = {0};
        do {
            uint32_t base = faces[end].triangle * 3U;
            corners[base].face = corners[base + 1U].face = corners[base + 2U].face = start;
            area = sulfur_vec3d_add(area, faces[end].area);
            ++end;
        } while (end < triangles && faces[end].id == faces[start].id);
        faces[start].area = area;
        if (sulfur_vec3d_normalize(area, &faces[start].unit) != SULFUR_STATUS_SUCCESS) {
            if (!desc->allow_degenerate) {
                status = SULFUR_STATUS_INVALID_RANGE;
                goto finish;
            }
            faces[start].unit = (sulfur_vec3d){0, 0, 1};
        }
        start = end;
    }

    const double crease = cos(desc->crease_radians) - 8.0 * DBL_EPSILON;
    qsort(edges, edge_count, sizeof(*edges), compare_surface_edges);
    for (uint32_t start = 0U; start < edge_count;) {
        uint32_t end = start + 1U;
        const surface_half_edge *a = &edges[start];
        while (end < edge_count && edges[end].low == a->low && edges[end].high == a->high) {
            ++end;
        }
        if (desc->smooth_by_position && desc->smooth) {
            for (uint32_t j = start + 1U; j < end; ++j) {
                join_surface(parents, a->from, edges[j].from);
            }
        } else if (end - start == 2U) {
            const surface_half_edge *b = &edges[start + 1U];
            uint32_t x = corners[a->from].face, y = corners[b->from].face;
            if (a->forward != b->forward &&
                same_surface_position(desc->positions[corners[a->from].source],
                                      desc->positions[corners[b->to].source]) &&
                same_surface_position(desc->positions[corners[a->to].source],
                                      desc->positions[corners[b->from].source]) &&
                (x == y || (desc->smooth &&
                    (desc->smooth_faces == NULL || (desc->smooth_faces[a->from / 3U] && desc->smooth_faces[b->from / 3U])) &&
                    (desc->smoothing_groups == NULL || (desc->smoothing_groups[a->from / 3U] != 0U &&
                        desc->smoothing_groups[a->from / 3U] == desc->smoothing_groups[b->from / 3U])) &&
                    sulfur_vec3d_dot(faces[x].unit, faces[y].unit) >= crease))) {
                join_surface(parents, a->from, b->to);
                join_surface(parents, a->to, b->from);
            }
        }
        start = end;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        corners[i].root = surface_root(parents, i);
    }
    qsort(corners, count, sizeof(*corners), compare_corner_faces);
    for (uint32_t i = 0U; i < count; ++i) {
        const surface_corner *corner = &corners[i];
        if (i == 0U || corners[i - 1U].root != corner->root || corners[i - 1U].face != corner->face) {
            sums[corner->root] = sulfur_vec3d_add(sums[corner->root], faces[corner->face].area);
        }
        parents[corner->index] = corner->face;
    }
    qsort(corners, count, sizeof(*corners), compare_corner_vertices);
    for (uint32_t i = 0U; i < count; ++i) {
        const surface_corner *corner = &corners[i];
        if (i == 0U || corners[i - 1U].root != corner->root || corners[i - 1U].source != corner->source) {
            sulfur_vec3d unit;
            if (sulfur_vec3d_normalize(sums[corner->root], &unit) != SULFUR_STATUS_SUCCESS) {
                if (!desc->allow_degenerate && !desc->smooth_by_position) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    goto finish;
                }
                unit = faces[parents[corner->root]].unit;
            }
            uint32_t vertex = result.vertex_count++;
            result.normals[vertex] = (sulfur_vec3f){(float)unit.x, (float)unit.y, (float)unit.z};
            result.source_vertices[vertex] = corner->source;
        }
        result.indices[corner->index] = result.vertex_count - 1U;
    }

finish:
    free(faces);
    free(edges);
    free(corners);
    free(parents);
    free(sums);
    if (status == SULFUR_STATUS_SUCCESS) {
        *normals = result;
    } else {
        sulfur_surface_normals_destroy(&result);
    }
    return status;
}

sulfur_status sulfur_polygon_triangulate_3d_f32(const sulfur_vec3f *points, uint32_t count,
    uint32_t *indices, sulfur_vec3d *area)
{
    return sulfur_polygon_triangulate_3d_with_tolerance_f32(points,count,1e-5,indices,area);
}

sulfur_status sulfur_polygon_triangulate_3d_with_tolerance_f32(const sulfur_vec3f *points,uint32_t count,
    double relative_planarity,uint32_t *indices,sulfur_vec3d *area)
{
    if (indices == NULL || area == NULL || count > UINT32_MAX / 3U ||
        !isfinite(relative_planarity) || relative_planarity < 0 || relative_planarity > 1) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_face_area_f32(points, count, area);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (count == 3U) {
        indices[0] = 0U;
        indices[1] = 1U;
        indices[2] = 2U;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec3d normal;
    status = sulfur_vec3d_normalize(*area, &normal);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    unsigned axis = 0;
    if (fabs(normal.y) > fabs(normal.x)) {
        axis = 1;
    }
    if (fabs(normal.z) > (axis == 0 ? fabs(normal.x) : fabs(normal.y))) {
        axis = 2;
    }
    double extent = 0.0, deviation = 0.0;
    for (uint32_t i = 1; i < count; ++i) {
        sulfur_vec3d edge = surface_edge(points[0], points[i]);
        extent = fmax(extent, sulfur_vec3d_length(edge));
        deviation = fmax(deviation, fabs(sulfur_vec3d_dot(edge, normal)));
    }
    if (deviation > relative_planarity * extent) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    float (*projected)[2] = calloc(count, sizeof(*projected));
    if (projected == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        sulfur_vec3f p = points[i];
        projected[i][0] = axis == 0 ? p.y : axis == 1 ? p.z : p.x;
        projected[i][1] = axis == 0 ? p.z : axis == 1 ? p.x : p.y;
    }
    const sulfur_polygon_desc polygon = {projected[0], &count, 1U};
    uint32_t *triangles = NULL, written = 0;
    status = sulfur_polygon_triangulate_f32(&polygon, &triangles, &written);
    if (status == SULFUR_STATUS_SUCCESS) {
        double facing = axis == 0 ? normal.x : axis == 1 ? normal.y : normal.z;
        for (uint32_t i = 0; i < written; i += 3) {
            indices[i] = triangles[i];
            indices[i + 1] = triangles[i + (facing > 0.0 ? 1 : 2)];
            indices[i + 2] = triangles[i + (facing > 0.0 ? 2 : 1)];
        }
    }
    free(triangles);
    free(projected);
    return status;
}

sulfur_status sulfur_mesh_bounds_f32(const sulfur_vec3f *positions, uint32_t count,
                                      sulfur_mesh_bounds *bounds)
{
    if (positions == NULL || count == 0 || bounds == NULL || !finite_position(positions[0])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3f min = positions[0], max = positions[0];
    for (uint32_t i = 1; i < count; ++i) {
        sulfur_vec3f p = positions[i];
        if (!finite_position(p)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        min = (sulfur_vec3f){fminf(min.x, p.x), fminf(min.y, p.y), fminf(min.z, p.z)};
        max = (sulfur_vec3f){fmaxf(max.x, p.x), fmaxf(max.y, p.y), fmaxf(max.z, p.z)};
    }
    sulfur_vec3d dimensions = surface_edge(min, max);
    sulfur_vec3d center = {(double)min.x + 0.5 * dimensions.x,
                           (double)min.y + 0.5 * dimensions.y,
                           (double)min.z + 0.5 * dimensions.z};
    double radius = 0.0;
    for (uint32_t i = 0; i < count; ++i) {
        sulfur_vec3f p = positions[i];
        radius = fmax(radius, sulfur_vec3d_length_sq(
            (sulfur_vec3d){p.x - center.x, p.y - center.y, p.z - center.z}));
    }
    *bounds = (sulfur_mesh_bounds){{min, max}, center, dimensions, sqrt(radius)};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_geometry_map_coordinates(const sulfur_geometry_coordinate_map *source,
    sulfur_geometry_vertices output, uint32_t *triangles, sulfur_mesh_bounds *bounds)
{
    if (source == NULL || source->positions == NULL || source->vertex_count == 0U || output.positions == NULL ||
        bounds == NULL || (output.normals != NULL && source->normals == NULL) ||
        (output.tangents != NULL && (source->tangents == NULL || output.normals == NULL)) ||
        (source->index_count != 0U && (source->triangles == NULL || triangles == NULL || source->index_count % 3U != 0U))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_coordinate_system *system = source->coordinates;
    if (sulfur_coordinate_dimensions(system) != 3U || sulfur_coordinate_embedding_dimensions(system) != 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (uint32_t i = 0U; i < source->index_count; ++i) {
        if (source->triangles[i] >= source->vertex_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    int orientation = 0;
    for (uint32_t i = 0U; i < source->vertex_count; ++i) {
        const sulfur_vec3d p = source->positions[i];
        const double point[] = {p.x, p.y, p.z};
        double cartesian[3];
        sulfur_status status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, point, cartesian);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_vec3d position = sulfur_vec3d_sub((sulfur_vec3d){cartesian[0], cartesian[1], cartesian[2]}, source->origin);
        if (!isfinite(position.x) || !isfinite(position.y) || !isfinite(position.z) ||
            fabs(position.x) > FLT_MAX || fabs(position.y) > FLT_MAX || fabs(position.z) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        output.positions[i] = (sulfur_vec3f){(float)position.x, (float)position.y, (float)position.z};
        if (source->index_count != 0U || output.tangents != NULL) {
            sulfur_mat3d jacobian;
            status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_JACOBIAN, point, jacobian.m);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            const double determinant = sulfur_mat3d_determinant(jacobian);
            const int sign = determinant < 0.0 ? -1 : 1;
            if (!isfinite(determinant) || determinant == 0.0 || (orientation != 0 && orientation != sign)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            orientation = sign;
        }
        if (output.normals != NULL) {
            const sulfur_vec3f n = source->normals[i];
            sulfur_vec3d normal;
            status = sulfur_coordinate_vector_f64(system, p, SULFUR_COORDINATE_NORMAL,
                (sulfur_vec3d){n.x, n.y, n.z}, &normal);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            output.normals[i] = (sulfur_vec3f){(float)normal.x, (float)normal.y, (float)normal.z};
            if (output.tangents != NULL) {
                const sulfur_vec4f t = source->tangents[i];
                sulfur_vec3d tangent;
                status = sulfur_coordinate_vector_f64(system, p, SULFUR_COORDINATE_DISPLACEMENT,
                    (sulfur_vec3d){t.x, t.y, t.z}, &tangent);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_vec3d_normalize(sulfur_vec3d_sub(tangent,
                        sulfur_vec3d_scale(normal, sulfur_vec3d_dot(tangent, normal))), &tangent);
                }
                if (status != SULFUR_STATUS_SUCCESS || (t.w != 1.f && t.w != -1.f)) {
                    return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_ARGUMENT;
                }
                output.tangents[i] = (sulfur_vec4f){(float)tangent.x, (float)tangent.y, (float)tangent.z, t.w * orientation};
            }
        }
    }
    for (uint32_t i = 0U; i < source->index_count; i += 3U) {
        const uint32_t a = source->triangles[i], b = source->triangles[i + 1U], c = source->triangles[i + 2U];
        const sulfur_vec3f vertices[] = {output.positions[a], output.positions[b], output.positions[c]};
        sulfur_vec3f normal;
        const sulfur_status status = sulfur_face_normal_f32(vertices, 3U, &normal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        triangles[i] = a;
        triangles[i + 1U] = orientation < 0 ? c : b;
        triangles[i + 2U] = orientation < 0 ? b : c;
    }
    return sulfur_mesh_bounds_f32(output.positions, source->vertex_count, bounds);
}

struct contour_edge {
    sulfur_vec2d low, high;
    int direction;
};

struct contour_crossing {
    double x;
    const struct contour_edge *edge;
};

static int compare_contour_level(const void *first, const void *second)
{
    const double a = *(const double *)first, b = *(const double *)second;
    return (a > b) - (a < b);
}

static int compare_contour_crossing(const void *first, const void *second)
{
    const struct contour_crossing *a = first, *b = second;
    return (a->x > b->x) - (a->x < b->x);
}

static double contour_edge_x(const struct contour_edge *edge, double y)
{
    return edge->low.x + (edge->high.x - edge->low.x) *
        ((y - edge->low.y) / (edge->high.y - edge->low.y));
}

static sulfur_status contour_triangle(sulfur_vec2f a, sulfur_vec2f b, sulfur_vec2f c,
    size_t limit, size_t *capacity, sulfur_vec2f **vertices, size_t *count)
{
    const double cross = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x);
    if (cross == 0) return SULFUR_STATUS_SUCCESS;
    if (*count > limit || limit - *count < 3) return SULFUR_STATUS_INVALID_RANGE;
    if (*capacity < *count + 3) {
        size_t next = *capacity > limit / 2 ? limit : (*capacity != 0 ? 2 * *capacity : 96);
        if (next > limit) next = limit;
        sulfur_vec2f *more = realloc(*vertices, next * sizeof(**vertices));
        if (more == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *vertices = more;
        *capacity = next;
    }
    (*vertices)[(*count)++] = a;
    (*vertices)[(*count)++] = cross > 0 ? b : c;
    (*vertices)[(*count)++] = cross > 0 ? c : b;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_contours_triangulate_f64(const sulfur_contour_f64 *contours, size_t count,
    size_t max_vertices, sulfur_vec2f **vertices, size_t *vertex_count)
{
    if (vertices == NULL || vertex_count == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *vertices = NULL;
    *vertex_count = 0;
    if (count != 0 && contours == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    if (max_vertices < 3 || max_vertices > SIZE_MAX / sizeof(**vertices)) return SULFUR_STATUS_INVALID_RANGE;
    enum { MAX_EDGES = 1024, MAX_LEVELS = 16384 };
    size_t points = 0;
    for (size_t i = 0; i < count; ++i) {
        if (contours[i].points == NULL || !contours[i].closed || contours[i].count < 3) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (contours[i].count > MAX_EDGES - points) return SULFUR_STATUS_INVALID_RANGE;
        points += contours[i].count;
        for (size_t j = 0; j < contours[i].count; ++j) {
            const sulfur_vec2d point = contours[i].points[j];
            if (!isfinite(point.x) || !isfinite(point.y) || fabs(point.x) > FLT_MAX || fabs(point.y) > FLT_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }

    if (count == 1 && max_vertices >= 3 * (points - 2)) {
        sulfur_vec2f polygon[MAX_EDGES];
        for (size_t i = 0; i < points; ++i) {
            polygon[i] = (sulfur_vec2f){(float)contours[0].points[i].x, (float)contours[0].points[i].y};
        }
        const uint32_t rows = (uint32_t)points;
        const sulfur_polygon_desc desc = {.positions = &polygon[0].x, .contour_vertex_counts = &rows, .contour_count = 1};
        uint32_t *indices = NULL, size = 0;
        const sulfur_status status = sulfur_polygon_triangulate_f32(&desc, &indices, &size);
        if (status == SULFUR_STATUS_SUCCESS) {
            *vertices = malloc(size * sizeof(**vertices));
            if (*vertices == NULL) {
                free(indices);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (uint32_t i = 0; i < size; ++i) (*vertices)[i] = polygon[indices[i]];
            *vertex_count = size;
            free(indices);
            return SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
    }

    struct contour_edge *edges = malloc(points * sizeof(*edges));
    struct contour_crossing *crossings = malloc(points * sizeof(*crossings));
    double *levels = malloc(MAX_LEVELS * sizeof(*levels));
    if (edges == NULL || crossings == NULL || levels == NULL) {
        free(edges);
        free(crossings);
        free(levels);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t edge_count = 0, level_count = 0, capacity = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < count; ++i) {
        const sulfur_contour_f64 *contour = &contours[i];
        for (size_t j = 0; j < contour->count; ++j) {
            const sulfur_vec2d a = contour->points[j], b = contour->points[(j + 1) % contour->count];
            levels[level_count++] = a.y;
            if (a.y < b.y) edges[edge_count++] = (struct contour_edge){a,b,1};
            else if (a.y > b.y) edges[edge_count++] = (struct contour_edge){b,a,-1};
        }
    }
    for (size_t i = 0; i < edge_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        for (size_t j = i + 1; j < edge_count; ++j) {
            const struct contour_edge *a = &edges[i], *b = &edges[j];
            const double low = fmax(a->low.y,b->low.y), high = fmin(a->high.y,b->high.y);
            if (low >= high) continue;
            const double left = contour_edge_x(a,low) - contour_edge_x(b,low);
            const double right = contour_edge_x(a,high) - contour_edge_x(b,high);
            if ((left < 0 && right > 0) || (left > 0 && right < 0)) {
                if (level_count == MAX_LEVELS) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
                levels[level_count++] = low + (high - low) * (left / (left - right));
            }
        }
    }
    qsort(levels, level_count, sizeof(*levels), compare_contour_level);
    for (size_t i = 1; i < level_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const double y0 = levels[i-1], y1 = levels[i], middle = y0 + (y1 - y0) * .5;
        if ((float)y0 == (float)y1) continue;
        size_t hits = 0;
        for (size_t j = 0; j < edge_count; ++j) {
            if (edges[j].low.y < middle && middle < edges[j].high.y) {
                crossings[hits++] = (struct contour_crossing){contour_edge_x(&edges[j],middle), &edges[j]};
            }
        }
        qsort(crossings, hits, sizeof(*crossings), compare_contour_crossing);
        const struct contour_edge *left = NULL;
        int winding = 0;
        for (size_t j = 0; j < hits && status == SULFUR_STATUS_SUCCESS;) {
            const struct contour_crossing crossing = crossings[j++];
            const int before = winding;
            winding += crossing.edge->direction;
            while (j < hits && crossings[j].x == crossing.x) winding += crossings[j++].edge->direction;
            if (before == 0 && winding != 0) left = crossing.edge;
            if (before != 0 && winding == 0 && left != NULL) {
                const struct contour_edge *right = crossing.edge;
                const sulfur_vec2f a = {(float)contour_edge_x(left,y0),(float)y0};
                const sulfur_vec2f b = {(float)contour_edge_x(right,y0),(float)y0};
                const sulfur_vec2f c = {(float)contour_edge_x(right,y1),(float)y1};
                const sulfur_vec2f d = {(float)contour_edge_x(left,y1),(float)y1};
                status = contour_triangle(a,b,c,max_vertices,&capacity,vertices,vertex_count);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = contour_triangle(a,c,d,max_vertices,&capacity,vertices,vertex_count);
                }
            }
        }
    }
    free(edges);
    free(crossings);
    free(levels);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(*vertices);
        *vertices = NULL;
        *vertex_count = 0;
    }
    return status;
}
