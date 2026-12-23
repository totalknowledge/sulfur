#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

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

sulfur_status sulfur_surface_normals_generate(const sulfur_surface_normal_description *desc,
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
