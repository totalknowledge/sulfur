#include "mesh_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

bool polygon_charge(polygon_work_meter *meter, uint64_t units)
{
    if (meter == NULL) {
        return true;
    }
    const uint64_t limit = meter->options->max_work != 0 ? meter->options->max_work : UINT64_MAX;
    if (units > limit - meter->result->work) {
        meter->result->failure = SULFUR_POLYGON_WORK_LIMIT;
        return false;
    }
    if (meter->options->cancelled != NULL &&
        (meter->result->work == 0 || (meter->result->work >> 10U) != ((meter->result->work + units) >> 10U)) &&
        meter->options->cancelled(meter->options->cancel_user)) {
        meter->result->failure = SULFUR_POLYGON_CANCELLED;
        return false;
    }
    meter->result->work += units;
    return true;
}

long double polygon_turn(const double *positions, uint32_t first,
                            uint32_t second, uint32_t third)
{
    double ax = (double)positions[(size_t)second * 2U] - positions[(size_t)first * 2U];
    double ay = (double)positions[(size_t)second * 2U + 1U] - positions[(size_t)first * 2U + 1U];
    double bx = (double)positions[(size_t)third * 2U] - positions[(size_t)first * 2U];
    double by = (double)positions[(size_t)third * 2U + 1U] - positions[(size_t)first * 2U + 1U];
    const double left = ax * by, right = ay * bx;
    const double turn = left - right;
    if (fabs(turn) > 8 * DBL_EPSILON * (fabs(left) + fabs(right))) {
        return turn;
    }
    const size_t a = 2U * (size_t)first, b = 2U * (size_t)second, c = 2U * (size_t)third;
    return ((long double)positions[b] - positions[a]) * ((long double)positions[c + 1U] - positions[a + 1U]) -
        ((long double)positions[b + 1U] - positions[a + 1U]) * ((long double)positions[c] - positions[a]);
}

static bool polygon_same_point(const double *positions, uint32_t first,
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

static bool polygon_on_segment(const double *positions, uint32_t first,
                               uint32_t middle, uint32_t last)
{
    const size_t a = 2U * (size_t)first, b = 2U * (size_t)middle, c = 2U * (size_t)last;
    return polygon_turn(positions, first, last, middle) == 0 &&
        positions[b] >= fmin(positions[a], positions[c]) && positions[b] <= fmax(positions[a], positions[c]) &&
        positions[b + 1U] >= fmin(positions[a + 1U], positions[c + 1U]) &&
        positions[b + 1U] <= fmax(positions[a + 1U], positions[c + 1U]);
}

bool polygon_edges_intersect(const double *positions, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    long double ab_c = polygon_turn(positions, a, b, c);
    long double ab_d = polygon_turn(positions, a, b, d);
    long double cd_a = polygon_turn(positions, c, d, a);
    long double cd_b = polygon_turn(positions, c, d, b);
    if (((ab_c > 0.0 && ab_d < 0.0) || (ab_c < 0.0 && ab_d > 0.0)) &&
        ((cd_a > 0.0 && cd_b < 0.0) || (cd_a < 0.0 && cd_b > 0.0))) {
        return true;
    }
    return (ab_c == 0.0 && polygon_on_segment(positions, a, c, b)) ||
           (ab_d == 0.0 && polygon_on_segment(positions, a, d, b)) ||
           (cd_a == 0.0 && polygon_on_segment(positions, c, a, d)) ||
           (cd_b == 0.0 && polygon_on_segment(positions, c, b, d));
}

static bool polygon_contains(const double *positions, const uint32_t *contour,
                             uint32_t count, double x, double y)
{
    bool inside = false;
    for (uint32_t i = 0U, previous = count - 1U; i < count; previous = i++) {
        double ax = positions[(size_t)contour[i] * 2U];
        double ay = positions[(size_t)contour[i] * 2U + 1U];
        double bx = positions[(size_t)contour[previous] * 2U];
        double by = positions[(size_t)contour[previous] * 2U + 1U];
        if ((ay > y) != (by > y) &&
            x < ax + ((long double)y - ay) / ((long double)by - ay) * ((long double)bx - ax)) {
            inside = !inside;
        }
    }
    return inside;
}

sulfur_polygon_failure polygon_triangulate_touching_rings(const double *positions, uint32_t count,
    uint32_t *ring, uint32_t *indices, polygon_work_meter *meter)
{
    uint32_t touch = count, repeat = count;
    for (uint32_t i = 0; i < count; ++i) {
        if (!polygon_charge(meter, count - i)) return meter->result->failure;
        for (uint32_t j = i + 1; j < count; ++j) {
            if (!polygon_same_point(positions, i, j)) continue;
            if (touch != count) return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
            touch = i;
            repeat = j;
        }
    }
    const uint32_t first = repeat - touch, second = count - first;
    if (first < 3 || second < 3) return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
    for (uint32_t i = 0; i < count; ++i) ring[i] = (touch + i) % count;
    const uint32_t sizes[] = {first, second};
    uint32_t *loops[] = {ring, ring + first};
    long double areas[2];
    for (unsigned i = 0; i < 2; ++i) {
        const sulfur_polygon_failure failure = polygon_validate_ring(positions, loops[i], sizes[i], &areas[i], meter);
        if (failure != SULFUR_POLYGON_VALID) return failure;
    }
    if ((areas[0] > 0) != (areas[1] > 0)) return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
    for (uint32_t i = 0; i < first; ++i) {
        if (!polygon_charge(meter, second)) return meter->result->failure;
        const uint32_t a = ring[i], b = ring[(i + 1U) % first];
        for (uint32_t j = 0; j < second; ++j) {
            const uint32_t c = loops[1][j], d = loops[1][(j + 1U) % second];
            if (!polygon_edges_intersect(positions, a, b, c, d)) continue;
            if ((a != touch && b != touch) || (c != repeat && d != repeat)) {
                return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
            }
            const uint32_t u = a == touch ? b : a, v = c == repeat ? d : c;
            if (polygon_on_segment(positions, touch, u, v) || polygon_on_segment(positions, touch, v, u)) {
                return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
            }
        }
    }
    if (!polygon_charge(meter, count)) return meter->result->failure;
    for (unsigned i = 0; i < 2; ++i) {
        const size_t point = 2U * (size_t)loops[i][1];
        if (polygon_contains(positions, loops[1U - i], sizes[1U - i], positions[point], positions[point + 1])) {
            return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
        }
    }
    uint32_t written = 0;
    for (unsigned i = 0; i < 2; ++i) {
        if (areas[i] < 0) {
            for (uint32_t j = 0; j < sizes[i] / 2U; ++j) {
                const uint32_t mirror = sizes[i] - j - 1U, point = loops[i][j];
                loops[i][j] = loops[i][mirror];
                loops[i][mirror] = point;
            }
        }
        const uint32_t count = polygon_ear_clip(positions, loops[i], sizes[i], indices + written, meter);
        if (count != 3U * (sizes[i] - 2U)) return meter->result->failure != SULFUR_POLYGON_VALID ?
            meter->result->failure : SULFUR_POLYGON_NO_TRIANGULATION;
        if (areas[i] < 0) {
            for (uint32_t j = written; j < written + count; j += 3U) {
                const uint32_t point = indices[j + 1];
                indices[j + 1] = indices[j + 2];
                indices[j + 2] = point;
            }
        }
        written += count;
    }
    meter->result->index_count = written;
    return SULFUR_POLYGON_VALID;
}

static bool polygon_bridge_visible(const double *positions,
                                   const uint32_t *ring, uint32_t ring_count,
                                   const uint32_t *offsets,
                                   const uint32_t *ends, uint32_t contour_count,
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
    for (uint32_t contour = 1U; contour < contour_count; ++contour) {
        for (uint32_t i = offsets[contour]; i < ends[contour]; ++i) {
            uint32_t next = i + 1U == ends[contour] ? offsets[contour] : i + 1U;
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
    for (uint32_t contour = 1U; contour < contour_count; ++contour) {
        bool inside = false;
        for (uint32_t i = offsets[contour], previous = ends[contour] - 1U;
             i < ends[contour]; previous = i++) {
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

sulfur_polygon_failure polygon_validate_ring(const double *positions, const uint32_t *ring,
    uint32_t count, long double *area, polygon_work_meter *meter)
{
    *area = 0;
    if (!polygon_charge(meter, count)) {
        return meter->result->failure;
    }
    bool zero_turns = true;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t a = ring[i], b = ring[(i + 1U) % count], c = ring[(i + 2U) % count];
        if (polygon_same_point(positions, a, b)) {
            return SULFUR_POLYGON_REPEATED_VERTEX;
        }
        *area += polygon_turn(positions, ring[0], a, b);
        zero_turns &= polygon_turn(positions, a, b, c) == 0;
    }
    if (zero_turns) {
        return SULFUR_POLYGON_ZERO_AREA;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t a = ring[i], b = ring[(i + 1U) % count], c = ring[(i + 2U) % count];
        const uint32_t end = i == 0 ? count - 1U : count;
        if (i + 2U < end && !polygon_charge(meter, end - (i + 2U))) {
            return meter->result->failure;
        }
        if (polygon_turn(positions, a, b, c) == 0 && !polygon_on_segment(positions, a, b, c)) {
            return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
        }
        for (uint32_t j = i + 2U; j < count && (i != 0 || j + 1U < count); ++j) {
            if (polygon_edges_intersect(positions, a, b, ring[j], ring[(j + 1U) % count])) {
                return SULFUR_POLYGON_INTERSECTING_BOUNDARY;
            }
        }
    }
    return *area != 0 ? SULFUR_POLYGON_VALID : SULFUR_POLYGON_ZERO_AREA;
}

uint32_t polygon_ear_clip(const double *positions, uint32_t *ring, uint32_t ring_count, uint32_t *result,
    polygon_work_meter *meter)
{
    uint32_t written = 0U;
    if (!polygon_charge(meter, ring_count)) {
        return 0;
    }
    bool convex = true;
    for (uint32_t i = 0; i < ring_count && convex; ++i) {
        convex = polygon_turn(positions, ring[i], ring[(i + 1U) % ring_count], ring[(i + 2U) % ring_count]) > 0;
    }
    if (convex) {
        for (uint32_t i = 0; i + 2U < ring_count; ++i) {
            result[written++] = i + 3U == ring_count ? ring[i] : ring[ring_count - 1U];
            result[written++] = i + 3U == ring_count ? ring[i + 1U] : ring[i];
            result[written++] = i + 3U == ring_count ? ring[i + 2U] : ring[i + 1U];
        }
        return written;
    }
    while (ring_count > 3U) {
        if (!polygon_charge(meter, ring_count)) {
            return 0;
        }
        bool clipped = false;
        for (uint32_t i = 0U; i < ring_count; ++i) {
            uint32_t previous = ring[(i + ring_count - 1U) % ring_count];
            uint32_t current = ring[i];
            uint32_t next = ring[(i + 1U) % ring_count];
            if (polygon_turn(positions, previous, current, next) <= 0.0) {
                continue;
            }
            if (!polygon_charge(meter, ring_count)) {
                return 0;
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
                long double ab = polygon_turn(positions, previous, current, vertex);
                long double bc = polygon_turn(positions, current, next, vertex);
                long double ca = polygon_turn(positions, next, previous, vertex);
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
            return 0;
        }
    }
    if (polygon_turn(positions, ring[0], ring[1], ring[2]) <= 0.0) {
        return 0;
    }
    result[written++] = ring[0];
    result[written++] = ring[1];
    result[written++] = ring[2];
    return written;
}

sulfur_status sulfur_polygon_triangulate_f32(const sulfur_polygon_description *desc,
    uint32_t **indices, uint32_t *index_count)
{
    if (indices == NULL || index_count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *indices = NULL;
    *index_count = 0;
    if (desc == NULL || desc->positions == NULL || desc->contour_vertex_counts == NULL ||
        desc->contour_count == 0 || desc->contour_count > (UINT32_MAX - 2U) / 2U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t total = 0;
    for (uint32_t i = 0; i < desc->contour_count; ++i) {
        if (desc->contour_vertex_counts[i] < 3) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        total += desc->contour_vertex_counts[i];
    }
    const uint64_t ring_size = total + 2U * (desc->contour_count - 1U);
    if (ring_size > UINT32_MAX / 3U || total > SIZE_MAX / (2U * sizeof(double)) ||
        ring_size > SIZE_MAX / (3U * sizeof(uint32_t))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *offsets = calloc((size_t)desc->contour_count + 1U, sizeof(*offsets));
    uint32_t *ends = calloc(desc->contour_count, sizeof(*ends));
    uint32_t *ring = calloc((size_t)ring_size, sizeof(*ring));
    uint32_t *result = calloc((size_t)(ring_size - 2U) * 3U, sizeof(*result));
    long double *areas = calloc(desc->contour_count, sizeof(*areas));
    double *positions = malloc(2U * (size_t)total * sizeof(*positions));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (offsets == NULL || ends == NULL || ring == NULL || result == NULL || areas == NULL || positions == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    for (size_t i = 0; i < 2U * (size_t)total; ++i) {
        positions[i] = desc->positions[i];
        if (!isfinite(positions[i])) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    for (uint32_t contour = 0; contour < desc->contour_count; ++contour) {
        const uint32_t start = offsets[contour];
        uint32_t count = desc->contour_vertex_counts[contour];
        offsets[contour + 1U] = start + count;
        if (polygon_same_point(positions, start, start + count - 1U)) {
            --count;
        }
        ends[contour] = start + count;
        for (uint32_t i = 0; i < count; ++i) {
            ring[i] = start + i;
        }
        if (count < 3 || polygon_validate_ring(positions, ring, count, &areas[contour], NULL) != SULFUR_POLYGON_VALID) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    for (uint32_t first = 0U; first < desc->contour_count; ++first) {
        for (uint32_t second = first + 1U; second < desc->contour_count; ++second) {
            for (uint32_t a = offsets[first]; a < ends[first]; ++a) {
                uint32_t b = a + 1U == ends[first] ? offsets[first] : a + 1U;
                for (uint32_t c = offsets[second]; c < ends[second]; ++c) {
                    uint32_t d = c + 1U == ends[second] ? offsets[second] : c + 1U;
                    if (polygon_edges_intersect(positions, a, b, c, d)) {
                        status = SULFUR_STATUS_INVALID_ARGUMENT;
                        goto cleanup;
                    }
                }
            }
        }
    }
    uint32_t outer_count = ends[0];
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
            for (uint32_t i = offsets[other], previous = ends[other] - 1U;
                 i < ends[other]; previous = i++) {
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
        uint32_t count = ends[contour] - start;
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
                    positions, ring, ring_count, offsets, ends, desc->contour_count, candidate, hole)) {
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
    const uint32_t written = polygon_ear_clip(positions, ring, ring_count, result, NULL);
    if (written == 0) {
        status = SULFUR_STATUS_UNSUPPORTED;
        goto cleanup;
    }
    *indices = result;
    *index_count = written;
    result = NULL;

cleanup:
    free(areas);
    free(result);
    free(ring);
    free(offsets);
    free(ends);
    free(positions);
    return status;
}

