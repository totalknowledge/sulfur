#include "mesh_internal.h"
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

sulfur_status extrusion_frames(const sulfur_primitive_extrusion_description *desc, struct extrusion_frame *frames,
    uint32_t *ring_frame, uint32_t *frame_count)
{
    const sulfur_vec3d *spine = desc->spine;
    uint32_t count = 0;
    for (uint32_t i = 0; i < desc->spine_count; ++i) {
        if (i == 0 || !same_extrusion_point(spine[i], spine[i - 1])) {
            frames[count++].source = i;
        }
        ring_frame[i] = count - 1;
    }
    if (desc->closed_spine && count > 1 &&
        same_extrusion_point(spine[0], spine[frames[count - 1].source])) {
        for (uint32_t i = frames[count - 1].source; i < desc->spine_count; ++i) {
            ring_frame[i] = 0;
        }
        --count;
    }
    *frame_count = count;
    if (count < 2) {
        return SULFUR_STATUS_SUCCESS;
    }

    uint32_t first_bend = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t before = i > 0 ? i - 1 : desc->closed_spine ? count - 1 : i;
        const uint32_t after = i + 1 < count ? i + 1 : desc->closed_spine ? 0 : i;
        const sulfur_vec3d p = spine[frames[i].source];
        const sulfur_vec3d previous = spine[frames[before].source], next = spine[frames[after].source];
        const sulfur_vec3d incoming = sulfur_vec3d_sub(previous, p), outgoing = sulfur_vec3d_sub(next, p);
        if (sulfur_vec3d_normalize(sulfur_vec3d_sub(next, previous), &frames[i].y) != SULFUR_STATUS_SUCCESS &&
            sulfur_vec3d_normalize(outgoing, &frames[i].y) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_vec3d in, out;
        if (sulfur_vec3d_normalize(incoming, &in) != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3d_normalize(outgoing, &out) != SULFUR_STATUS_SUCCESS) continue;
        const sulfur_vec3d cross = sulfur_vec3d_cross(out, in);
        if (sulfur_vec3d_length_sq(cross) > 64 * DBL_EPSILON * DBL_EPSILON &&
            sulfur_vec3d_normalize(cross, &frames[i].z) == SULFUR_STATUS_SUCCESS && first_bend == UINT32_MAX) {
            first_bend = i;
        }
    }
    if (first_bend == UINT32_MAX) {
        sulfur_vec3d direction;
        if (sulfur_vec3d_normalize(sulfur_vec3d_sub(spine[frames[1].source], spine[0]), &direction) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const sulfur_vec3d up = {0, 1, 0};
        const sulfur_vec3d axis = sulfur_vec3d_cross(up, direction);
        const double sine = hypot(axis.x, axis.z);
        sulfur_mat4d rotation;
        const sulfur_status status = sulfur_transform_rotate_axis_f64(sine > 0 ? axis : (sulfur_vec3d){0, 0, 1},
            atan2(sine, direction.y), &rotation);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_vec3d z = sulfur_transform_direction_f64(rotation, (sulfur_vec3d){0,0,1});
        for (uint32_t i = 0; i < count; ++i) {
            frames[i].y = direction;
            frames[i].z = z;
        }
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_vec3d z = frames[first_bend].z;
    for (uint32_t i = 0; i < count; ++i) {
        if (frames[i].z.x != 0 || frames[i].z.y != 0 || frames[i].z.z != 0) {
            z = sulfur_vec3d_dot(z, frames[i].z) < 0 ? sulfur_vec3d_scale(frames[i].z, -1) : frames[i].z;
        }
        frames[i].z = z;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status extrusion_ring(const sulfur_primitive_extrusion_description *desc, const struct extrusion_frame *frame,
    uint32_t spine_index, uint32_t profile_count, uint32_t stride, const double *u, float v,
    sulfur_primitive_mesh *surface, sulfur_vec3d *precise)
{
    const sulfur_vec2d scale = desc->scale_count == 0 ? (sulfur_vec2d){1,1} :
        desc->scales[desc->scale_count == 1 ? 0 : spine_index];
    const sulfur_vec4d orientation = desc->orientation_count == 0 ? (sulfur_vec4d){0} :
        desc->orientations[desc->orientation_count == 1 ? 0 : spine_index];
    sulfur_mat4d rotation = sulfur_mat4d_identity();
    if (orientation.w != 0) {
        const double axis_scale = fmax(fabs(orientation.x), fmax(fabs(orientation.y), fabs(orientation.z)));
        const sulfur_status status = sulfur_transform_rotate_axis_f64(
            (sulfur_vec3d){orientation.x / axis_scale,orientation.y / axis_scale,orientation.z / axis_scale},
            orientation.w, &rotation);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_vec3d x;
    if (sulfur_vec3d_normalize(sulfur_vec3d_cross(frame->y, frame->z), &x) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_vec3d z = sulfur_vec3d_cross(x, frame->y);
    const sulfur_vec3d spine = sulfur_vec3d_sub(desc->spine[spine_index], desc->origin);
    for (uint32_t i = 0; i < stride; ++i) {
        const sulfur_vec2d point = desc->cross_section[i == profile_count ? 0 : i];
        const sulfur_vec3d local = sulfur_transform_direction_f64(rotation,
            (sulfur_vec3d){point.x * scale.x, 0, point.y * scale.y});
        const sulfur_vec3d offset = sulfur_vec3d_add(sulfur_vec3d_scale(x, local.x),
            sulfur_vec3d_add(sulfur_vec3d_scale(frame->y, local.y), sulfur_vec3d_scale(z, local.z)));
        const sulfur_vec3d p = sulfur_vec3d_add(spine, offset);
        if (!finite_extrusion_point(p) || fabs(p.x) > FLT_MAX || fabs(p.y) > FLT_MAX || fabs(p.z) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        precise[surface->geometry.vertex_count] = p;
        primitive_vertex(surface, (sulfur_vec3f){(float)p.x,(float)p.y,(float)p.z},
            (sulfur_vec3f){0}, (sulfur_vec2f){(float)u[i],v});
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d cell_area(const sulfur_vec3d *points, unsigned a, unsigned b, unsigned c)
{
    return sulfur_vec3d_cross(sulfur_vec3d_sub(points[b], points[a]), sulfur_vec3d_sub(points[c], points[a]));
}

uint32_t extrusion_cell(const sulfur_vec3d points[4], uint32_t indices[6], polygon_work_meter *meter)
{
    sulfur_vec3d boundary[4];
    uint32_t corners[4], count = 0;
    if (!polygon_charge(meter, 1)) return 0;
    for (uint32_t i = 0; i < 4; ++i) {
        if (same_extrusion_point(points[i], points[(i + 3U) % 4U])) continue;
        corners[count] = i;
        boundary[count++] = points[i];
    }
    if (count < 3) return 0;
    if (count == 3) {
        if (same_extrusion_point(cell_area(boundary, 0, 1, 2), (sulfur_vec3d){0})) return 0;
        memcpy(indices, corners, count * sizeof(*indices));
        return count;
    }
    if (polygon_convex_quad(points, indices)) return 6;
    const sulfur_vec3d opposite = sulfur_vec3d_sub(points[2], points[0]);
    if (same_extrusion_point(cell_area(points, 0, 1, 2), (sulfur_vec3d){0}) &&
        same_extrusion_point(cell_area(points, 0, 2, 3), (sulfur_vec3d){0}) &&
        same_extrusion_point(cell_area(points, 0, 1, 3), (sulfur_vec3d){0})) {
        if (same_extrusion_point(opposite, (sulfur_vec3d){0})) {
            meter->result->failure = SULFUR_POLYGON_REPEATED_VERTEX;
        }
        return 0;
    }
    sulfur_polygon_options options = *meter->options;
    const uint64_t limit = options.max_work == 0 ? UINT64_MAX : options.max_work;
    if (limit == meter->result->work) {
        meter->result->failure = SULFUR_POLYGON_WORK_LIMIT;
        return 0;
    }
    options.max_work = limit - meter->result->work;
    sulfur_polygon_result result;
    (void)sulfur_polygon_triangulate_3d_ex_f64(points, 4, &options, indices, 6, &result);
    meter->result->work += result.work;
    meter->result->failure = result.failure;
    return result.index_count;
}

sulfur_status extrusion_cap(const sulfur_vec2d *profile, uint32_t count,
    bool split_touching, uint32_t *indices, polygon_work_meter *meter, bool *split)
{
    if (!polygon_charge(meter, count)) return meter->result->failure == SULFUR_POLYGON_CANCELLED ?
        SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_RANGE;
    sulfur_vec3d *points = malloc((size_t)count * sizeof(*points));
    uint32_t *map = malloc((size_t)count * sizeof(*map));
    if (points == NULL || map == NULL) {
        free(points);
        free(map);
        meter->result->failure = SULFUR_POLYGON_ALLOCATION_FAILED;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec2d point = profile[i];
        const sulfur_vec2d previous = profile[i != 0 ? i - 1 : count - 1];
        if (i != 0 && point.x == previous.x && point.y == previous.y) continue;
        map[used] = i;
        points[used++] = (sulfur_vec3d){point.x, 0, point.y};
    }
    if (used > 1 && same_extrusion_point(points[0], points[used - 1])) --used;
    sulfur_polygon_options options = *meter->options;
    options.policy = SULFUR_POLYGON_PLANAR;
    options.relative_planarity = 0;
    const uint64_t limit = options.max_work == 0 ? UINT64_MAX : options.max_work;
    sulfur_polygon_result result = {0};
    sulfur_status status = SULFUR_STATUS_INVALID_RANGE;
    if (limit == meter->result->work) {
        result.failure = SULFUR_POLYGON_WORK_LIMIT;
    } else {
        options.max_work = limit - meter->result->work;
        status = sulfur_polygon_triangulate_3d_ex_f64(points, used, &options, indices, 3U * (count > 2 ? count - 2 : 0), &result);
        if (split_touching && result.failure == SULFUR_POLYGON_INTERSECTING_BOUNDARY) {
            double *xy = malloc(2U * (size_t)used * sizeof(*xy));
            uint32_t *ring = malloc((size_t)used * sizeof(*ring));
            if (xy == NULL || ring == NULL) {
                result.failure = SULFUR_POLYGON_ALLOCATION_FAILED;
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                for (uint32_t i = 0; i < used; ++i) {
                    xy[2U * i] = points[i].x;
                    xy[2U * i + 1U] = points[i].z;
                }
                polygon_work_meter recovery = {&options, &result};
                result.failure = SULFUR_POLYGON_VALID;
                result.failure = polygon_triangulate_touching_rings(xy, used, ring, indices, &recovery);
                *split = result.failure == SULFUR_POLYGON_VALID;
                if (*split) status = SULFUR_STATUS_SUCCESS;
            }
            free(ring);
            free(xy);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < result.index_count; ++i) indices[i] = map[indices[i]];
    }
    free(map);
    free(points);
    meter->result->work += result.work;
    meter->result->failure = result.failure;
    meter->result->index_count = result.index_count;
    return status;
}

bool extrusion_split_crossing(sulfur_primitive_mesh *surface, sulfur_vec3d *points, uint32_t corners[6],
    uint32_t indices[6], uint32_t *position_ids, uint32_t *source, polygon_work_meter *meter)
{
    if (!polygon_charge(meter, 2)) return false;
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t edge[] = {i, (i + 1U) % 4U, (i + 2U) % 4U, (i + 3U) % 4U};
        const sulfur_vec3d a = points[corners[edge[0]]], b = points[corners[edge[1]]];
        const sulfur_vec3d c = points[corners[edge[2]]], d = points[corners[edge[3]]];
        double parameters[2];
        if (!polygon_spatial_edges_intersect(a, b, c, d, parameters)) continue;
        const sulfur_vec3d p = sulfur_vec3d_add(a, sulfur_vec3d_scale(sulfur_vec3d_sub(b, a), parameters[0]));
        for (uint32_t j = 0; j < 2; ++j) {
            const sulfur_vec2f start = surface->texcoords[corners[edge[2U * j]]];
            const sulfur_vec2f end = surface->texcoords[corners[edge[2U * j + 1U]]];
            const sulfur_vec2f uv = {(float)(start.x + ((double)end.x - start.x) * parameters[j]),
                (float)(start.y + ((double)end.y - start.y) * parameters[j])};
            const uint32_t vertex = surface->geometry.vertex_count;
            corners[4U + j] = vertex;
            points[vertex] = p;
            position_ids[vertex] = corners[4];
            if (source != NULL) source[vertex] = UINT32_MAX;
            primitive_vertex(surface, (sulfur_vec3f){(float)p.x,(float)p.y,(float)p.z}, (sulfur_vec3f){0}, uv);
        }
        const uint32_t split[] = {4, edge[1], edge[2], 5, edge[3], edge[0]};
        memcpy(indices, split, sizeof(split));
        meter->result->failure = SULFUR_POLYGON_VALID;
        return true;
    }
    return false;
}

