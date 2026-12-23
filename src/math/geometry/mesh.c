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

sulfur_status sulfur_geometry_planar_texcoords_f32(const sulfur_vec3f *positions, uint32_t vertex_count,
    const uint32_t *indices, uint32_t index_count, sulfur_vec2f *texcoords)
{
    if (positions == NULL || indices == NULL || index_count == 0 || texcoords == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double low[] = {INFINITY, INFINITY, INFINITY}, high[] = {-INFINITY, -INFINITY, -INFINITY};
    for (uint32_t i = 0; i < index_count; ++i) {
        if (indices[i] >= vertex_count || !finite_position(positions[indices[i]])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const sulfur_vec3f point = positions[indices[i]];
        const double xyz[] = {point.x, point.y, point.z};
        for (unsigned axis = 0; axis < 3; ++axis) {
            low[axis] = fmin(low[axis], xyz[axis]);
            high[axis] = fmax(high[axis], xyz[axis]);
        }
    }
    const double extent[] = {high[0] - low[0], high[1] - low[1], high[2] - low[2]};
    unsigned s_axis = extent[1] > extent[0] ? 1 : 0;
    s_axis = extent[2] > extent[s_axis] ? 2 : s_axis;
    unsigned t_axis = s_axis == 0 ? 1 : 0;
    for (unsigned axis = t_axis + 1; axis < 3; ++axis) {
        if (axis != s_axis && extent[axis] > extent[t_axis]) {
            t_axis = axis;
        }
    }
    const double scale = extent[s_axis] > 0 ? 1. / extent[s_axis] : 0.;
    for (uint32_t i = 0; i < index_count; ++i) {
        const uint32_t vertex = indices[i];
        const sulfur_vec3f point = positions[vertex];
        const double xyz[] = {point.x, point.y, point.z};
        texcoords[vertex] = (sulfur_vec2f){(float)((xyz[s_axis] - low[s_axis]) * scale),
            (float)((xyz[t_axis] - low[t_axis]) * scale)};
    }
    return SULFUR_STATUS_SUCCESS;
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
        const sulfur_polygon_description desc = {.positions = &polygon[0].x, .contour_vertex_counts = &rows, .contour_count = 1};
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
