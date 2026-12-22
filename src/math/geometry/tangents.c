#include "mesh_internal.h"
#include <sulfur/math/vector.h>

#include <math.h>
#include <stdlib.h>

typedef struct tangent_corner {
    float key[8];
    uint32_t index;
} tangent_corner;

typedef struct tangent_edge {
    uint32_t low, high, from, to;
    bool forward;
} tangent_edge;

typedef struct tangent_frame {
    sulfur_vec3d u;
    double sign;
} tangent_frame;

static sulfur_vec3d widen(sulfur_vec3f value)
{
    return (sulfur_vec3d){value.x, value.y, value.z};
}

static sulfur_vec3d project(sulfur_vec3d value, sulfur_vec3d normal)
{
    return sulfur_vec3d_sub(value, sulfur_vec3d_scale(normal, sulfur_vec3d_dot(normal, value)));
}

static sulfur_vec3d usable_normal(sulfur_vec3f input)
{
    sulfur_vec3d normal;
    return sulfur_vec3d_normalize(widen(input), &normal) == SULFUR_STATUS_SUCCESS ?
        normal : (sulfur_vec3d){0, 0, 1};
}

static int compare_key(const tangent_corner *a, const tangent_corner *b)
{
    for (size_t i = 0; i < sizeof(a->key) / sizeof(a->key[0]); ++i) {
        if (a->key[i] < b->key[i]) {
            return -1;
        }
        if (a->key[i] > b->key[i]) {
            return 1;
        }
    }
    return 0;
}

static int compare_corners(const void *left, const void *right)
{
    const tangent_corner *a = left, *b = right;
    const int order = compare_key(a, b);
    if (order != 0) {
        return order;
    }
    return (a->index > b->index) - (a->index < b->index);
}

static int compare_edges(const void *left, const void *right)
{
    const tangent_edge *a = left, *b = right;
    if (a->low != b->low) {
        return a->low < b->low ? -1 : 1;
    }
    if (a->high != b->high) {
        return a->high < b->high ? -1 : 1;
    }
    return (a->from > b->from) - (a->from < b->from);
}

static tangent_frame triangle_derivatives(const sulfur_vec3d positions[3], const sulfur_vec2f uv[3])
{
    const sulfur_vec3d first = sulfur_vec3d_sub(positions[1], positions[0]);
    const sulfur_vec3d second = sulfur_vec3d_sub(positions[2], positions[0]);
    const double s1 = (double)uv[1].x - uv[0].x, s2 = (double)uv[2].x - uv[0].x;
    const double t1 = (double)uv[1].y - uv[0].y, t2 = (double)uv[2].y - uv[0].y;
    const double determinant = s1 * t2 - s2 * t1;
    if (determinant == 0. || sulfur_vec3d_length_sq(sulfur_vec3d_cross(first, second)) == 0.) {
        return (tangent_frame){0};
    }
    const double sign = copysign(1., determinant);
    return (tangent_frame){
        .u = sulfur_vec3d_scale(sulfur_vec3d_sub(sulfur_vec3d_scale(first, t2), sulfur_vec3d_scale(second, t1)), sign),
        .sign = sign,
    };
}

static sulfur_vec3d fallback_tangent(sulfur_vec3d normal)
{
    const sulfur_vec3d axis = fabs(normal.x) < 0.9 ? (sulfur_vec3d){1, 0, 0} : (sulfur_vec3d){0, 1, 0};
    sulfur_vec3d tangent;
    (void)sulfur_vec3d_normalize(project(axis, normal), &tangent);
    return tangent;
}

static void merge_tangent_edges(tangent_edge *edges, uint32_t count, const tangent_frame *frames, uint32_t *parents)
{
    qsort(edges, count, sizeof(*edges), compare_edges);
    for (uint32_t start = 0; start < count;) {
        uint32_t end = start + 1;
        const tangent_edge *a = &edges[start];
        while (end < count && edges[end].low == a->low && edges[end].high == a->high) {
            ++end;
        }
        if (end - start == 2) {
            const tangent_edge *b = &edges[start + 1];
            const double orientation = frames[a->from / 3].sign;
            if (a->forward != b->forward && orientation != 0. && orientation == frames[b->from / 3].sign) {
                join_surface(parents, a->from, b->to);
                join_surface(parents, a->to, b->from);
            }
        }
        start = end;
    }
}

sulfur_status sulfur_surface_tangents_generate(const sulfur_surface_tangent_description *surface,
    sulfur_vec4f *corner_tangents)
{
    if (surface == NULL || surface->positions == NULL || surface->normals == NULL ||
        surface->texcoords == NULL || surface->indices == NULL || corner_tangents == NULL ||
        surface->vertex_count == 0 || surface->index_count == 0 || surface->index_count % 3 != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t count = surface->index_count;
    const size_t width = sizeof(tangent_corner) + sizeof(tangent_edge) + sizeof(tangent_frame) +
        sizeof(sulfur_vec3d) + 3 * sizeof(uint32_t);
    const size_t limit = surface->max_temporary_bytes != 0 ? surface->max_temporary_bytes : SIZE_MAX;
    if (count > limit / width) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    tangent_corner *corners = malloc((size_t)count * sizeof(*corners));
    tangent_edge *edges = malloc((size_t)count * sizeof(*edges));
    tangent_frame *frames = malloc((size_t)(count / 3) * sizeof(*frames));
    sulfur_vec3d *directions = calloc(count, sizeof(*directions));
    uint32_t *parents = malloc((size_t)count * sizeof(*parents));
    uint32_t *welded = malloc((size_t)count * sizeof(*welded));
    uint32_t *first_valid = calloc(count, sizeof(*first_valid));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (corners == NULL || edges == NULL || frames == NULL || directions == NULL || parents == NULL ||
        welded == NULL || first_valid == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t vertex = surface->indices[i];
        if (vertex >= surface->vertex_count) {
            status = SULFUR_STATUS_INVALID_RANGE;
            goto cleanup;
        }
        const sulfur_vec3f p = surface->positions[vertex], n = surface->normals[vertex];
        const sulfur_vec2f uv = surface->texcoords[vertex];
        corners[i] = (tangent_corner){.index = i, .key = {p.x, p.y, p.z, n.x, n.y, n.z, uv.x, uv.y}};
        for (unsigned component = 0; component < 8; ++component) {
            if (!isfinite(corners[i].key[component])) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                goto cleanup;
            }
        }
        parents[i] = i;
    }
    qsort(corners, count, sizeof(*corners), compare_corners);
    uint32_t identity = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (i != 0 && compare_key(&corners[i - 1], &corners[i]) != 0) {
            identity = i;
        }
        welded[corners[i].index] = identity;
    }
    for (uint32_t i = 0; i < count; i += 3) {
        sulfur_vec3d positions[3];
        sulfur_vec2f uv[3];
        for (unsigned j = 0; j < 3; ++j) {
            const uint32_t vertex = surface->indices[i + j];
            positions[j] = widen(surface->positions[vertex]);
            uv[j] = surface->texcoords[vertex];
            const uint32_t from = i + j, to = i + (j + 1) % 3;
            const uint32_t a = welded[from], b = welded[to];
            const bool forward = a < b;
            edges[from] = (tangent_edge){forward ? a : b, forward ? b : a, from, to, forward};
        }
        frames[i / 3] = triangle_derivatives(positions, uv);
    }
    merge_tangent_edges(edges, count, frames, parents);
    for (uint32_t i = 0; i < count; i += 3) {
        const tangent_frame frame = frames[i / 3];
        if (frame.sign == 0.) {
            continue;
        }
        for (unsigned j = 0; j < 3; ++j) {
            const uint32_t corner = i + j, vertex = surface->indices[corner];
            const sulfur_vec3d normal = usable_normal(surface->normals[vertex]);
            const sulfur_vec3d position = widen(surface->positions[vertex]);
            const sulfur_vec3d left = widen(surface->positions[surface->indices[i + (j + 1) % 3]]);
            const sulfur_vec3d right = widen(surface->positions[surface->indices[i + (j + 2) % 3]]);
            sulfur_vec3d tangent, first, second;
            if (sulfur_vec3d_normalize(project(frame.u, normal), &tangent) != SULFUR_STATUS_SUCCESS ||
                sulfur_vec3d_normalize(project(sulfur_vec3d_sub(left, position), normal), &first) != SULFUR_STATUS_SUCCESS ||
                sulfur_vec3d_normalize(project(sulfur_vec3d_sub(right, position), normal), &second) != SULFUR_STATUS_SUCCESS) {
                continue;
            }
            const double weight = acos(fmin(1., fmax(-1., sulfur_vec3d_dot(first, second))));
            sulfur_vec3d *direction = &directions[surface_root(parents, corner)];
            *direction = sulfur_vec3d_add(*direction, sulfur_vec3d_scale(tangent, weight));
            if (first_valid[welded[corner]] == 0) {
                first_valid[welded[corner]] = corner + 1;
            }
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t alternate = first_valid[welded[i]];
        const uint32_t sample = frames[i / 3].sign == 0. && alternate != 0 ? alternate - 1 : i;
        const tangent_frame frame = frames[sample / 3];
        const sulfur_vec3d normal = usable_normal(surface->normals[surface->indices[i]]);
        sulfur_vec3d tangent;
        if (sulfur_vec3d_normalize(directions[surface_root(parents, sample)], &tangent) != SULFUR_STATUS_SUCCESS &&
            sulfur_vec3d_normalize(project(frame.u, normal), &tangent) != SULFUR_STATUS_SUCCESS) {
            tangent = fallback_tangent(normal);
        }
        const float sign = frame.sign > 0. ? 1.f : -1.f;
        corner_tangents[i] = (sulfur_vec4f){(float)tangent.x, (float)tangent.y, (float)tangent.z, sign};
    }

cleanup:
    free(first_valid);
    free(welded);
    free(parents);
    free(directions);
    free(frames);
    free(edges);
    free(corners);
    return status;
}
