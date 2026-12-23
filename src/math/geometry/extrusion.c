#include "mesh_internal.h"
#include <sulfur/math/arithmetic.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double extrusion_time(const sulfur_extrusion_profile *profile)
{
    struct timespec time;
    return profile != NULL && timespec_get(&time, TIME_UTC) == TIME_UTC ?
        (double)time.tv_sec + 1e-9 * time.tv_nsec : 0;
}

static sulfur_status extrusion_surface(sulfur_primitive_mesh *surface, const sulfur_surface_normal_description *normal_desc,
    const sulfur_primitive_extrusion_description *desc, const sulfur_primitive_options *options, const uint32_t *source,
    const uint32_t *cells, sulfur_primitive_mesh **mesh, sulfur_extrusion_result *diagnostic)
{
    sulfur_surface_normals normals;
    const double start = extrusion_time(desc->profile);
    sulfur_status status = sulfur_surface_normals_generate(normal_desc, &normals);
    if (desc->profile != NULL) {
        desc->profile->normal_seconds = fmax(0, extrusion_time(desc->profile) - start);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        diagnostic->failure = SULFUR_EXTRUSION_NORMALS;
        return status;
    }
    const size_t limit = desc->max_retained_bytes != 0 ? desc->max_retained_bytes : 128U << 20;
    const uint64_t vertex_width = 2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
        (options != NULL && options->vertex_colors ? sizeof(sulfur_vec4f) : 0) +
        (options != NULL && options->tangents ? sizeof(sulfur_vec4f) : 0) +
        (desc->retain_sources ? 2 * sizeof(uint32_t) : 0);
    const uint64_t retained = sizeof(**mesh) + surface->section_count * sizeof(*surface->sections) +
        normals.vertex_count * vertex_width +
        (uint64_t)normals.index_count * sizeof(uint32_t) +
        (desc->retain_sources ? (uint64_t)(normals.index_count / 3U) * sizeof(uint32_t) : 0);
    if (retained > limit) {
        sulfur_surface_normals_destroy(&normals);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const struct primitive_size size = {normals.vertex_count, normals.index_count, surface->section_count};
    status = allocate_primitive(size, options, mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh *result = *mesh;
        if (desc->retain_sources) {
            result->source_vertices = calloc(normals.vertex_count, sizeof(*result->source_vertices));
            result->position_ids = calloc(normals.vertex_count, sizeof(*result->position_ids));
            result->source_cells = calloc(normals.index_count / 3U, sizeof(*result->source_cells));
            if (result->source_vertices == NULL || result->position_ids == NULL || result->source_cells == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < normals.vertex_count; ++i) {
            const uint32_t vertex = normals.source_vertices[i];
            primitive_vertex(result, surface->positions[vertex], normals.normals[i], surface->texcoords[vertex]);
            if (desc->retain_sources) {
                result->source_vertices[i] = source[vertex];
                result->position_ids[i] = normal_desc->position_ids[vertex];
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(result->indices, normals.indices, (size_t)normals.index_count * sizeof(*result->indices));
            result->geometry.index_count = normals.index_count;
            memcpy(result->sections, surface->sections, surface->section_count * sizeof(*result->sections));
            result->section_count = surface->section_count;
            if (desc->retain_sources) {
                memcpy(result->source_cells, cells, (size_t)(normals.index_count / 3U) * sizeof(*cells));
            }
            status = finish_primitive(mesh);
            if (status == SULFUR_STATUS_SUCCESS && desc->profile != NULL) {
                desc->profile->retained_bytes = (size_t)retained;
            }
        } else {
            sulfur_primitive_mesh_destroy(result);
            *mesh = NULL;
        }
    }
    sulfur_surface_normals_destroy(&normals);
    return status;
}

static sulfur_status extrusion_failure(sulfur_extrusion_result *result, sulfur_extrusion_failure failure,
    sulfur_status status)
{
    result->failure = failure;
    return status;
}

static sulfur_status polygon_status(sulfur_polygon_failure failure)
{
    switch (failure) {
        case SULFUR_POLYGON_ALLOCATION_FAILED: return SULFUR_STATUS_ALLOCATION_FAILED;
        case SULFUR_POLYGON_CANCELLED: return SULFUR_STATUS_RESOURCE_BUSY;
        case SULFUR_POLYGON_WORK_LIMIT:
        case SULFUR_POLYGON_MEMORY_LIMIT:
        case SULFUR_POLYGON_INDEX_CAPACITY: return SULFUR_STATUS_INVALID_RANGE;
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_vec3d precise_area(const sulfur_vec3d *points, const uint32_t triangle[3])
{
    const sulfur_vec3d a = points[triangle[0]];
    return sulfur_vec3d_cross(sulfur_vec3d_sub(points[triangle[1]], a),
        sulfur_vec3d_sub(points[triangle[2]], a));
}

static bool representable_triangle(const sulfur_primitive_mesh *surface, const sulfur_vec3d *points,
    const uint32_t triangle[3])
{
    const sulfur_vec3f a = surface->positions[triangle[0]];
    const sulfur_vec3d area = sulfur_vec3d_cross(surface_edge(a, surface->positions[triangle[1]]),
        surface_edge(a, surface->positions[triangle[2]]));
    return sulfur_vec3d_dot(area, precise_area(points, triangle)) > 0;
}

static sulfur_status extrusion_sides(sulfur_primitive_mesh *surface, sulfur_vec3d *points,
    uint32_t rings, uint32_t stride, const sulfur_primitive_extrusion_description *desc,
    uint32_t *faces, uint32_t *cells, uint32_t *position_ids, uint32_t *source,
    polygon_work_meter *meter, sulfur_extrusion_result *result)
{
    for (uint32_t ring = 0; ring + 1 < rings; ++ring) {
        for (uint32_t i = 0; i + 1 < stride; ++i) {
            const uint32_t first = ring * stride + i;
            uint32_t corners[6] = {first, first + 1U, first + stride + 1U, first + stride};
            const sulfur_vec3d boundary[] = {points[corners[0]], points[corners[1]],
                points[corners[2]], points[corners[3]]};
            uint32_t indices[6];
            uint32_t count = extrusion_cell(boundary, indices, meter);
            if (meter->result->failure == SULFUR_POLYGON_INTERSECTING_BOUNDARY &&
                extrusion_split_crossing(surface, points, corners, indices, position_ids, source, meter)) {
                ++result->split_side_cells;
                count = 6;
            }
            if (meter->result->failure != SULFUR_POLYGON_VALID) {
                result->spine_point = ring;
                result->profile_corner = i;
                return extrusion_failure(result, SULFUR_EXTRUSION_SIDE, polygon_status(meter->result->failure));
            }
            const uint32_t cell = ring * (stride - 1) + i;
            sulfur_vec3d area[2];
            for (uint32_t j = 0; j < count; j += 3) {
                const uint32_t triangle[] = {corners[indices[j]], corners[indices[j + 1]], corners[indices[j + 2]]};
                area[j / 3U] = precise_area(points, triangle);
            }
            const bool folded = count == 6 && sulfur_vec3d_dot(area[0], area[1]) < 0;
            for (uint32_t j = 0; j < count; j += 3) {
                const uint32_t index = surface->geometry.index_count / 3U;
                const uint32_t triangle[] = {corners[indices[j]], corners[indices[j + 1]], corners[indices[j + 2]]};
                if (!representable_triangle(surface, points, triangle)) {
                    result->spine_point = ring;
                    result->profile_corner = i;
                    return extrusion_failure(result, SULFUR_EXTRUSION_PRECISION, SULFUR_STATUS_INVALID_RANGE);
                }
                faces[index] = cell * 2U + (folded && j != 0);
                if (cells != NULL) cells[index] = cell;
                primitive_triangle(surface, triangle[0], triangle[1], triangle[2], desc->reverse_winding);
            }
        }
    }
    if (surface->geometry.index_count != 0) primitive_section(surface, 0, SULFUR_PRIMITIVE_SIDE);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_primitive_extrusion_ex(const sulfur_primitive_extrusion_description *desc,
    const sulfur_primitive_options *options, const sulfur_extrusion_options *extrusion_options,
    sulfur_primitive_mesh **mesh, sulfur_extrusion_result *result)
{
    sulfur_extrusion_result ignored;
    if (result == NULL) result = &ignored;
    *result = (sulfur_extrusion_result){.spine_point = UINT32_MAX, .profile_corner = UINT32_MAX};
    if (mesh == NULL) {
        return extrusion_failure(result, SULFUR_EXTRUSION_ARGUMENT, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    *mesh = NULL;
    if (desc != NULL && desc->profile != NULL) {
        *desc->profile = (sulfur_extrusion_profile){0};
    }
    if (desc == NULL || (desc->cross_section_count != 0 && desc->cross_section == NULL) ||
        (desc->spine_count != 0 && desc->spine == NULL) ||
        !finite_extrusion_point(desc->origin) || !isfinite(desc->crease_radians) ||
        desc->crease_radians < 0 || desc->crease_radians > SULFUR_MATH_PI_F64) {
        return extrusion_failure(result, SULFUR_EXTRUSION_ARGUMENT, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    if (desc->scale_count != 0 && (desc->scales == NULL ||
        (desc->scale_count != 1 && desc->scale_count < desc->spine_count))) {
        return extrusion_failure(result, SULFUR_EXTRUSION_SCALE, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    if (desc->orientation_count != 0 && (desc->orientations == NULL ||
        (desc->orientation_count != 1 && desc->orientation_count < desc->spine_count))) {
        return extrusion_failure(result, SULFUR_EXTRUSION_ORIENTATION, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    if (desc->cross_section_count < 2 || desc->spine_count < 2) {
        result->empty = true;
        result->failure = desc->cross_section_count < 2 ? SULFUR_EXTRUSION_CROSS_SECTION : SULFUR_EXTRUSION_SPINE;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_extrusion_options defaults = {0};
    if (extrusion_options == NULL) extrusion_options = &defaults;
    const sulfur_polygon_options polygon_options = {.policy = SULFUR_POLYGON_NONPLANAR, .relative_planarity = 1e-12,
        .max_work = extrusion_options->max_polygon_work != 0 ? extrusion_options->max_polygon_work : 64000000U,
        .cancelled = extrusion_options->cancelled, .cancel_user = extrusion_options->cancel_user};
    sulfur_polygon_result polygon = {0};
    polygon_work_meter meter = {&polygon_options, &polygon};
    if (!polygon_charge(&meter, 1)) {
        return extrusion_failure(result, SULFUR_EXTRUSION_CANCELLED, SULFUR_STATUS_RESOURCE_BUSY);
    }
    const sulfur_vec2d *profile = desc->cross_section;
    const uint32_t profile_limit = desc->max_profile_points != 0 ? desc->max_profile_points : 4096;
    const uint32_t index_limit = desc->max_indices != 0 ? desc->max_indices : 2000000;
    const size_t working_limit = desc->max_working_bytes != 0 ? desc->max_working_bytes : 256U << 20;
    if (desc->cross_section_count > profile_limit || desc->cross_section_count == UINT32_MAX ||
        desc->spine_count == UINT32_MAX) {
        return extrusion_failure(result, SULFUR_EXTRUSION_LIMIT, SULFUR_STATUS_INVALID_RANGE);
    }
    uint32_t profile_count = desc->cross_section_count;
    const bool repeated_profile = profile[0].x == profile[profile_count - 1].x &&
        profile[0].y == profile[profile_count - 1].y;
    const uint32_t stride = profile_count + (desc->closed_profile && !repeated_profile);
    uint32_t seam = stride - 1U;
    while (seam > 1 && profile[seam - 1U].x == profile[0].x && profile[seam - 1U].y == profile[0].y) --seam;
    const bool repeated_spine = desc->closed_spine && same_extrusion_point(desc->spine[0], desc->spine[desc->spine_count - 1]);
    const uint32_t rings = desc->spine_count + (desc->closed_spine && !repeated_spine);
    const unsigned caps = (unsigned)desc->begin_cap + desc->end_cap;
    const uint64_t cell_count = (uint64_t)(stride - 1) * (rings - 1);
    const uint64_t cap_indices = profile_count >= 3 ? 3ULL * caps * (profile_count - 2) : 0;
    if ((uint64_t)desc->cross_section_count * desc->spine_count > UINT32_MAX ||
        cell_count > index_limit / 6U || 6 * cell_count + cap_indices > index_limit) {
        return extrusion_failure(result, SULFUR_EXTRUSION_LIMIT, SULFUR_STATUS_INVALID_RANGE);
    }
    const uint64_t vertices = (uint64_t)stride * rings + (uint64_t)caps * profile_count + 2U * cell_count;
    if (vertices > UINT32_MAX || vertices > SIZE_MAX / sizeof(sulfur_vec3d)) {
        return extrusion_failure(result, SULFUR_EXTRUSION_LIMIT, SULFUR_STATUS_INVALID_RANGE);
    }
    const struct primitive_size size = {vertices, 6 * cell_count + cap_indices, 1U + caps};
    const uint64_t working = sizeof(sulfur_primitive_mesh) * 2U + size.vertices * 88U + size.indices * 256U +
        (uint64_t)rings * (sizeof(struct extrusion_frame) + sizeof(double) + sizeof(uint32_t)) +
        (uint64_t)stride * 144U;
    if (working > working_limit) {
        return extrusion_failure(result, SULFUR_EXTRUSION_LIMIT, SULFUR_STATUS_INVALID_RANGE);
    }

    if (desc->profile != NULL) {
        desc->profile->working_bytes_bound = (size_t)working;
    }

    sulfur_vec2d low = profile[0], high = profile[0];
    for (uint32_t i = 0; i < desc->cross_section_count; ++i) {
        if (!isfinite(profile[i].x) || !isfinite(profile[i].y)) {
            result->profile_corner = i;
            return extrusion_failure(result, SULFUR_EXTRUSION_CROSS_SECTION, SULFUR_STATUS_INVALID_ARGUMENT);
        }
        low = (sulfur_vec2d){fmin(low.x, profile[i].x), fmin(low.y, profile[i].y)};
        high = (sulfur_vec2d){fmax(high.x, profile[i].x), fmax(high.y, profile[i].y)};
    }
    for (uint32_t i = 0; i < desc->spine_count; ++i) {
        if (!finite_extrusion_point(desc->spine[i])) {
            result->spine_point = i;
            return extrusion_failure(result, SULFUR_EXTRUSION_SPINE, SULFUR_STATUS_INVALID_ARGUMENT);
        }
        if (desc->scale_count != 0) {
            const sulfur_vec2d scale = desc->scales[desc->scale_count == 1 ? 0 : i];
            if (!(scale.x >= 0 && scale.y >= 0 && isfinite(scale.x) && isfinite(scale.y))) {
                result->spine_point = i;
                return extrusion_failure(result, SULFUR_EXTRUSION_SCALE, SULFUR_STATUS_INVALID_ARGUMENT);
            }
        }
        if (desc->orientation_count != 0) {
            const sulfur_vec4d rotation = desc->orientations[desc->orientation_count == 1 ? 0 : i];
            const sulfur_vec3d axis = {rotation.x,rotation.y,rotation.z};
            if (!isfinite(rotation.w) || !finite_extrusion_point(axis) ||
                (rotation.w != 0 && same_extrusion_point(axis, (sulfur_vec3d){0}))) {
                result->spine_point = i;
                return extrusion_failure(result, SULFUR_EXTRUSION_ORIENTATION, SULFUR_STATUS_INVALID_ARGUMENT);
            }
        }
    }
    const double extent = fmax(high.x - low.x, high.y - low.y);
    if (extent == 0) {
        result->empty = true;
        result->failure = SULFUR_EXTRUSION_CROSS_SECTION;
        return SULFUR_STATUS_SUCCESS;
    }
    if (!isfinite(extent)) {
        return extrusion_failure(result, SULFUR_EXTRUSION_PRECISION, SULFUR_STATUS_INVALID_RANGE);
    }

    struct extrusion_frame *frames = calloc(desc->spine_count, sizeof(*frames));
    uint32_t *ring_frame = calloc(desc->spine_count, sizeof(*ring_frame));
    double *u = calloc(stride, sizeof(*u)), *v = calloc(rings, sizeof(*v));
    sulfur_primitive_mesh *surface = NULL;
    sulfur_vec3d *precise = NULL;
    uint32_t *position_ids = NULL, *domains = NULL, *faces = NULL, *source = NULL, *cells = NULL, *cap = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (frames == NULL || ring_frame == NULL || u == NULL || v == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto done;
    }
    uint32_t frame_count = 0;
    double phase = extrusion_time(desc->profile);
    status = extrusion_frames(desc, frames, ring_frame, &frame_count);
    if (desc->profile != NULL) {
        desc->profile->frame_seconds = fmax(0, extrusion_time(desc->profile) - phase);
    }
    if (status != SULFUR_STATUS_SUCCESS || frame_count < 2) {
        result->failure = status == SULFUR_STATUS_SUCCESS ? SULFUR_EXTRUSION_SPINE : SULFUR_EXTRUSION_FRAME;
        goto done;
    }
    for (uint32_t i = 1; i < stride; ++i) {
        const sulfur_vec2d a = profile[i - 1], b = profile[i == profile_count ? 0 : i];
        u[i] = u[i - 1] + hypot((b.x - a.x) / extent, (b.y - a.y) / extent);
    }
    for (uint32_t i = 1; i < rings; ++i) {
        const sulfur_vec3d point = desc->spine[i == desc->spine_count ? 0 : i];
        const sulfur_vec3d step = sulfur_vec3d_sub(point, desc->spine[i - 1]);
        v[i] = v[i - 1] + hypot(hypot(step.x, step.y), step.z);
    }
    if (!isfinite(v[rings - 1]) || !(v[rings - 1] > 0)) {
        status = extrusion_failure(result, SULFUR_EXTRUSION_PRECISION, SULFUR_STATUS_INVALID_RANGE);
        goto done;
    }
    for (uint32_t i = 0; i < stride; ++i) {
        u[i] /= u[stride - 1];
    }

    status = allocate_primitive(size, NULL, &surface);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto done;
    }
    precise = calloc((size_t)stride * rings + (size_t)(2U * cell_count), sizeof(*precise));
    position_ids = calloc((size_t)vertices, sizeof(*position_ids));
    domains = calloc((size_t)vertices, sizeof(*domains));
    faces = calloc((size_t)(size.indices / 3U), sizeof(*faces));
    if (desc->retain_sources) {
        source = calloc((size_t)vertices, sizeof(*source));
        cells = calloc((size_t)(size.indices / 3U), sizeof(*cells));
    }
    if (precise == NULL || position_ids == NULL || domains == NULL || faces == NULL ||
        (desc->retain_sources && (source == NULL || cells == NULL))) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto done;
    }

    phase = extrusion_time(desc->profile);
    for (uint32_t ring = 0; ring < rings; ++ring) {
        if (polygon_options.cancelled != NULL && ring % 256U == 0 && polygon_options.cancelled(polygon_options.cancel_user)) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
            goto done;
        }
        const uint32_t spine_index = ring == desc->spine_count ? 0 : ring;
        status = extrusion_ring(desc, &frames[ring_frame[spine_index]], spine_index, profile_count, stride, u,
            (float)(v[ring] / v[rings - 1]), surface, precise);
        if (status != SULFUR_STATUS_SUCCESS) {
            result->failure = SULFUR_EXTRUSION_PRECISION;
            result->spine_point = spine_index;
            goto done;
        }
        for (uint32_t i = 0; i < stride; ++i) {
            const uint32_t vertex = ring * stride + i;
            uint32_t identity = vertex;
            if (desc->closed_profile && i >= seam && same_extrusion_point(precise[vertex], precise[ring * stride])) {
                identity = position_ids[ring * stride];
            } else if (i != 0 && same_extrusion_point(precise[vertex], precise[vertex - 1])) {
                identity = position_ids[vertex - 1];
            } else if (desc->closed_spine && ring + 1 == rings &&
                same_extrusion_point(precise[vertex], precise[i])) {
                identity = position_ids[i];
            } else if (ring != 0 && same_extrusion_point(precise[vertex], precise[vertex - stride])) {
                identity = position_ids[vertex - stride];
            }
            position_ids[vertex] = identity;
            if (source != NULL) {
                const uint32_t section_index = i < profile_count ? i : 0;
                source[vertex] = spine_index * desc->cross_section_count + section_index;
            }
        }
    }

    if (desc->profile != NULL) {
        desc->profile->vertex_seconds = fmax(0, extrusion_time(desc->profile) - phase);
    }
    phase = extrusion_time(desc->profile);
    status = extrusion_sides(surface, precise, rings, stride, desc, faces, cells, position_ids, source, &meter, result);
    if (status != SULFUR_STATUS_SUCCESS) goto done;

    uint32_t cap_count = 0;
    sulfur_polygon_failure cap_failure = SULFUR_POLYGON_VALID;
    bool split = false;
    if (caps != 0) {
        cap = malloc((size_t)(cap_indices == 0 ? 1 : cap_indices) * sizeof(*cap));
        if (cap == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            goto done;
        }
        (void)extrusion_cap(profile, profile_count, extrusion_options->split_touching_caps,
            cap, &meter, &split);
        cap_failure = polygon.failure;
        cap_count = polygon.index_count;
    }
    for (unsigned end = 0; end < 2; ++end) {
        if (!(end != 0 ? desc->end_cap : desc->begin_cap)) continue;
        const uint32_t ring = end != 0 ? (rings - 1) * stride : 0;
        /* A zero scale collapses the cross-section to a line or a point, so the cap has no area to cover. */
        const uint32_t cap_spine = end != 0 && rings - 1 < desc->spine_count ? rings - 1 : 0;
        const sulfur_vec2d cap_scale = desc->scale_count == 0 ? (sulfur_vec2d){1, 1} :
            desc->scales[desc->scale_count == 1 ? 0 : cap_spine];
        if (cap_scale.x == 0 || cap_scale.y == 0) continue;
        result->cap_failure[end] = cap_failure;
        if (cap_failure != SULFUR_POLYGON_VALID) {
            status = polygon_status(cap_failure);
            if (status == SULFUR_STATUS_INVALID_ARGUMENT && extrusion_options->omit_invalid_caps) {
                result->omitted_caps |= 1U << end;
                status = SULFUR_STATUS_SUCCESS;
                continue;
            }
            result->failure = end != 0 ? SULFUR_EXTRUSION_END_CAP : SULFUR_EXTRUSION_BEGIN_CAP;
            goto done;
        }
        for (uint32_t i = 0; i < cap_count; i += 3U) {
            const uint32_t triangle[] = {ring + cap[i], ring + cap[i + 1U], ring + cap[i + 2U]};
            if (representable_triangle(surface, precise, triangle)) continue;
            result->spine_point = end != 0 ? desc->spine_count - 1U : 0;
            result->profile_corner = cap[i];
            status = extrusion_failure(result, SULFUR_EXTRUSION_PRECISION, SULFUR_STATUS_INVALID_RANGE);
            goto done;
        }
        if (split) result->split_caps |= 1U << end;
        const uint32_t start = surface->geometry.index_count, base = surface->geometry.vertex_count;
        for (uint32_t i = 0; i < profile_count; ++i) {
            const sulfur_vec2f uv = {(float)((profile[i].x - low.x) / extent), (float)((profile[i].y - low.y) / extent)};
            primitive_vertex(surface, surface->positions[ring + i], (sulfur_vec3f){0}, uv);
            position_ids[base + i] = position_ids[ring + i];
            domains[base + i] = end + 1;
            if (source != NULL) source[base + i] = source[ring + i];
        }
        const bool reverse = (end == 0) != desc->reverse_winding;
        for (uint32_t i = 0; i < cap_count; i += 3U) {
            const uint32_t index = surface->geometry.index_count / 3U;
            faces[index] = (uint32_t)(cell_count * 2U) + end;
            if (cells != NULL) cells[index] = UINT32_MAX - end;
            primitive_triangle(surface, base + cap[i], base + cap[i + 1], base + cap[i + 2], reverse);
        }
        if (surface->geometry.index_count != start)
            primitive_section(surface, start, end != 0 ? SULFUR_PRIMITIVE_TOP : SULFUR_PRIMITIVE_BOTTOM);
    }

    if (desc->profile != NULL) {
        desc->profile->triangulation_seconds = fmax(0, extrusion_time(desc->profile) - phase);
    }
    if (surface->geometry.index_count != 0) {
        const sulfur_surface_normal_description normals = {.positions = surface->positions,
            .vertex_count = surface->geometry.vertex_count, .indices = surface->indices,
            .index_count = surface->geometry.index_count, .position_ids = position_ids,
            .position_domains = domains, .face_ids = faces, .smooth = desc->crease_radians > 0,
            .crease_radians = desc->crease_radians};
        if (polygon_options.cancelled != NULL && polygon_options.cancelled(polygon_options.cancel_user)) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
            goto done;
        }
        status = extrusion_surface(surface, &normals, desc, options, source, cells, mesh, result);
    }

done:
    result->polygon_work = polygon.work;
    result->polygon_failure = polygon.failure;
    result->empty = status == SULFUR_STATUS_SUCCESS && *mesh == NULL;
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) result->failure = SULFUR_EXTRUSION_ALLOCATION;
    if (status == SULFUR_STATUS_RESOURCE_BUSY) result->failure = SULFUR_EXTRUSION_CANCELLED;
    if (status == SULFUR_STATUS_INVALID_RANGE && result->failure == SULFUR_EXTRUSION_VALID)
        result->failure = SULFUR_EXTRUSION_LIMIT;
    free(precise);
    free(cap);
    free(cells);
    free(source);
    free(faces);
    free(domains);
    free(position_ids);
    sulfur_primitive_mesh_destroy(surface);
    free(v);
    free(u);
    free(ring_frame);
    free(frames);
    return status;
}

sulfur_status sulfur_primitive_extrusion(const sulfur_primitive_extrusion_description *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    return sulfur_primitive_extrusion_ex(desc, options, NULL, mesh, NULL);
}
