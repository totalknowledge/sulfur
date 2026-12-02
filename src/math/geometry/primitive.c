#include "mesh_internal.h"
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct primitive_size {
    uint64_t vertices, indices;
    uint32_t sections;
};

static bool primitive_dimension(float value)
{
    return isfinite(value) && value >= 1e-12f && value <= 1e12f;
}

static bool primitive_segments(uint32_t value, uint32_t minimum)
{
    return value >= minimum && value <= 65535U;
}

static bool primitive_color(sulfur_vec4f color)
{
    return color.x >= 0.f && color.x <= 1.f && color.y >= 0.f && color.y <= 1.f &&
        color.z >= 0.f && color.z <= 1.f && color.w >= 0.f && color.w <= 1.f;
}

static void add_grid_size(struct primitive_size *size, uint32_t columns, uint32_t rows,
    bool first_pole, bool last_pole)
{
    size->vertices += ((uint64_t)columns + 1U) * (rows + 1U);
    size->indices += 3ULL * columns * (2ULL * rows - first_pole - last_pole);
    ++size->sections;
}

void sulfur_primitive_mesh_destroy(sulfur_primitive_mesh *mesh)
{
    if (mesh == NULL) {
        return;
    }
    sulfur_geometry_free_vertices(mesh->vertices);
    free(mesh->indices);
    free(mesh->sections);
    free(mesh->source_vertices);
    free(mesh->source_cells);
    free(mesh->position_ids);
    free(mesh);
}

sulfur_status sulfur_primitive_mesh_update_bounds(sulfur_primitive_mesh *mesh)
{
    return mesh != NULL ? sulfur_mesh_bounds_f32(mesh->positions, mesh->geometry.vertex_count, &mesh->geometry.bounds) :
        SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status allocate_primitive(struct primitive_size size, const sulfur_primitive_options *options,
    sulfur_primitive_mesh **out)
{
    if (size.vertices == 0U || size.indices == 0U || size.vertices > UINT32_MAX || size.indices > UINT32_MAX ||
        size.vertices > SIZE_MAX / sizeof(sulfur_vec4f) || size.indices > SIZE_MAX / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (options != NULL && options->vertex_colors && !primitive_color(options->color)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_primitive_mesh *mesh = calloc(1U, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const unsigned mask = (1U << POSITION) | (1U << NORMAL) | (1U << TEXCOORD) |
        (options != NULL && options->vertex_colors ? 1U << COLOR : 0U) |
        (options != NULL && options->tangents ? 1U << TANGENT : 0U);
    size_t allocated = sizeof(*mesh);
    sulfur_status status = sulfur_geometry_allocate_vertices((uint32_t)size.vertices, mask, SIZE_MAX, &allocated,
        &mesh->vertices);
    void *array = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_geometry_allocate_array(size.indices, sizeof(*mesh->indices), SIZE_MAX, &allocated, &array);
        mesh->indices = array;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_geometry_allocate_array(size.sections, sizeof(*mesh->sections), SIZE_MAX, &allocated, &array);
        mesh->sections = array;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh_destroy(mesh);
        return status;
    }
    if (mesh->colors != NULL) {
        for (uint32_t i = 0U; i < size.vertices; ++i) {
            mesh->colors[i] = options->color;
        }
    }
    mesh->geometry = (sulfur_geometry_view){.positions = mesh->positions, .normals = mesh->normals,
        .texcoords = mesh->texcoords, .colors = mesh->colors, .indices = mesh->indices, .tangents = mesh->tangents};
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}

static void primitive_vertex(sulfur_primitive_mesh *mesh, sulfur_vec3f position, sulfur_vec3f normal, sulfur_vec2f uv)
{
    const uint32_t index = mesh->geometry.vertex_count++;
    mesh->positions[index] = position;
    mesh->normals[index] = normal;
    mesh->texcoords[index] = uv;
}

static void primitive_triangle(sulfur_primitive_mesh *mesh, uint32_t a, uint32_t b, uint32_t c, bool reverse)
{
    uint32_t *next = mesh->indices + mesh->geometry.index_count;
    next[0] = a;
    next[1] = reverse ? c : b;
    next[2] = reverse ? b : c;
    mesh->geometry.index_count += 3U;
}

static void primitive_section(sulfur_primitive_mesh *mesh, uint32_t first, sulfur_primitive_surface surface)
{
    mesh->sections[mesh->section_count++] = (sulfur_primitive_section){
        .geometry = {SULFUR_MESH_TRIANGLES, first, mesh->geometry.index_count - first}, .surface = surface};
}

static void primitive_grid_cell(uint32_t first, uint32_t stride, bool alternate, uint32_t corners[static 6])
{
    const uint32_t a = first, b = a + 1U, c = a + stride, d = c + 1U;
    const uint32_t forward[6] = {a, b, c, c, b, d}, backward[6] = {a, b, d, a, d, c};
    memcpy(corners, alternate ? backward : forward, sizeof(forward));
}

static void primitive_grid_triangles(sulfur_primitive_mesh *mesh, uint32_t first, uint32_t columns, uint32_t rows,
    bool reverse, bool first_pole, bool last_pole, sulfur_elevation_diagonal diagonal, sulfur_primitive_surface surface)
{
    const uint32_t start = mesh->geometry.index_count;
    for (uint32_t row = 0U; row < rows; ++row) {
        for (uint32_t column = 0U; column < columns; ++column) {
            const uint32_t a = first + row * (columns + 1U) + column;
            const bool alternate = diagonal == SULFUR_ELEVATION_DIAGONAL_BACKWARD ||
                (diagonal == SULFUR_ELEVATION_DIAGONAL_ALTERNATING && ((row ^ column) & 1U) != 0U);
            uint32_t corners[6];
            primitive_grid_cell(a, columns + 1U, alternate, corners);
            if (alternate || !first_pole || row != 0U) {
                primitive_triangle(mesh, corners[0], corners[1], corners[2], reverse);
            }
            if (alternate || !last_pole || row + 1U != rows) {
                primitive_triangle(mesh, corners[3], corners[4], corners[5], reverse);
            }
        }
    }
    primitive_section(mesh, start, surface);
}

static sulfur_vec3d primitive_double(sulfur_vec3f v)
{
    return (sulfur_vec3d){v.x,v.y,v.z};
}

static sulfur_vec3f primitive_float(sulfur_vec3d v)
{
    return (sulfur_vec3f){(float)v.x,(float)v.y,(float)v.z};
}

static sulfur_status primitive_tangents(sulfur_primitive_mesh *mesh)
{
    struct tangent_accumulation {sulfur_vec3d tangent, bitangent;};
    struct tangent_accumulation *sums = calloc(mesh->geometry.vertex_count, sizeof(*sums));
    if (sums == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0U; i < mesh->geometry.index_count; i += 3U) {
        const uint32_t *index = mesh->indices + i;
        const sulfur_vec2f a = mesh->texcoords[index[0]], b = mesh->texcoords[index[1]], c = mesh->texcoords[index[2]];
        const double u = b.x - a.x, v = b.y - a.y, s = c.x - a.x, t = c.y - a.y;
        const double determinant = u * t - s * v;
        if (determinant == 0.0) continue;
        const sulfur_vec3d p = primitive_double(mesh->positions[index[0]]);
        const sulfur_vec3d e = sulfur_vec3d_sub(primitive_double(mesh->positions[index[1]]), p);
        const sulfur_vec3d f = sulfur_vec3d_sub(primitive_double(mesh->positions[index[2]]), p);
        const sulfur_vec3d tangent = sulfur_vec3d_scale(sulfur_vec3d_sub(sulfur_vec3d_scale(e,t), sulfur_vec3d_scale(f,v)),
            1.0 / determinant);
        const sulfur_vec3d bitangent = sulfur_vec3d_scale(sulfur_vec3d_sub(sulfur_vec3d_scale(f,u), sulfur_vec3d_scale(e,s)),
            1.0 / determinant);
        for (size_t j = 0U; j < 3U; ++j) {
            struct tangent_accumulation *sum = &sums[index[j]];
            sum->tangent = sulfur_vec3d_add(sum->tangent, tangent);
            sum->bitangent = sulfur_vec3d_add(sum->bitangent, bitangent);
        }
    }
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        const sulfur_vec3d n = primitive_double(mesh->normals[i]);
        const sulfur_vec3d tangent = sums[i].tangent;
        sulfur_vec3d unit;
        if (sulfur_vec3d_normalize(sulfur_vec3d_sub(tangent, sulfur_vec3d_scale(n, sulfur_vec3d_dot(n,tangent))),
            &unit) != SULFUR_STATUS_SUCCESS) {
            const sulfur_vec3d axis = fabs(n.x) < .5 ? (sulfur_vec3d){1,0,0} : (sulfur_vec3d){0,1,0};
            (void)sulfur_vec3d_normalize(sulfur_vec3d_cross(axis, n), &unit);
        }
        const float w = sulfur_vec3d_dot(sulfur_vec3d_cross(n,unit), sums[i].bitangent) < 0.0 ? -1.f : 1.f;
        mesh->tangents[i] = (sulfur_vec4f){(float)unit.x,(float)unit.y,(float)unit.z,w};
    }
    free(sums);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status finish_primitive(sulfur_primitive_mesh **mesh)
{
    sulfur_status status = sulfur_primitive_mesh_update_bounds(*mesh);
    if (status == SULFUR_STATUS_SUCCESS && (*mesh)->tangents != NULL) status = primitive_tangents(*mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh_destroy(*mesh);
        *mesh = NULL;
    }
    return status;
}

static void primitive_rectangle(sulfur_primitive_mesh *mesh, sulfur_vec3f origin, sulfur_vec3f right, sulfur_vec3f up,
    sulfur_vec3f normal, float width, float height, uint32_t columns, uint32_t rows, sulfur_primitive_surface surface)
{
    const uint32_t first = mesh->geometry.vertex_count;
    for (uint32_t row = 0U; row <= rows; ++row) {
        const float v = (float)row / rows;
        for (uint32_t column = 0U; column <= columns; ++column) {
            const float u = (float)column / columns;
            const sulfur_vec3f p = sulfur_vec3f_add(origin, sulfur_vec3f_add(sulfur_vec3f_scale(right, (u-.5f)*width),
                sulfur_vec3f_scale(up, (v-.5f)*height)));
            primitive_vertex(mesh, p, normal, (sulfur_vec2f){u,v});
        }
    }
    primitive_grid_triangles(mesh, first, columns, rows, false, false, false, SULFUR_ELEVATION_DIAGONAL_FORWARD, surface);
}

sulfur_status sulfur_primitive_box(const sulfur_primitive_box_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || !primitive_dimension(desc->width) || !primitive_dimension(desc->height) ||
        !primitive_dimension(desc->depth) || !primitive_segments(desc->x_segments,1U) ||
        !primitive_segments(desc->y_segments,1U) || !primitive_segments(desc->z_segments,1U) ||
        desc->faces == 0U || (desc->faces & ~SULFUR_BOX_ALL_FACES) != 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    const float dimensions[] = {desc->width,desc->height,desc->depth};
    const uint32_t segments[] = {desc->x_segments,desc->y_segments,desc->z_segments};
    const sulfur_vec3f normals[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    const sulfur_vec3f ups[] = {{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
    const uint32_t horizontal[] = {2,2,0,0,0,0}, vertical[] = {1,1,2,2,1,1};
    const sulfur_primitive_surface surfaces[] = {SULFUR_PRIMITIVE_POSITIVE_X, SULFUR_PRIMITIVE_NEGATIVE_X,
        SULFUR_PRIMITIVE_POSITIVE_Y, SULFUR_PRIMITIVE_NEGATIVE_Y, SULFUR_PRIMITIVE_POSITIVE_Z,
        SULFUR_PRIMITIVE_NEGATIVE_Z};
    struct primitive_size size = {0};
    for (unsigned i = 0U; i < 6U; ++i) {
        if ((desc->faces & (1U << i)) != 0U) add_grid_size(&size, segments[horizontal[i]], segments[vertical[i]], false, false);
    }
    sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (unsigned i = 0U; i < 6U; ++i) {
        if ((desc->faces & (1U << i)) == 0U) continue;
        primitive_rectangle(*mesh, sulfur_vec3f_scale(normals[i], .5f * dimensions[i/2U]),
            sulfur_vec3f_cross(ups[i],normals[i]), ups[i], normals[i], dimensions[horizontal[i]], dimensions[vertical[i]],
            segments[horizontal[i]],segments[vertical[i]],surfaces[i]);
    }
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_plane(const sulfur_primitive_plane_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || !primitive_dimension(desc->width) || !primitive_dimension(desc->height) ||
        !primitive_segments(desc->x_segments,1U) || !primitive_segments(desc->y_segments,1U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d n, up, right;
    if (sulfur_vec3d_normalize(primitive_double(desc->normal), &n) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize(primitive_double(desc->up), &up) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    right = sulfur_vec3d_cross(up,n);
    if (sulfur_vec3d_length_sq(right) < 1e-10 ||
        sulfur_vec3d_normalize(right,&right) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    up = sulfur_vec3d_cross(n,right);
    struct primitive_size size = {0};
    add_grid_size(&size, desc->x_segments, desc->y_segments, false, false);
    if (desc->double_sided) add_grid_size(&size, desc->x_segments, desc->y_segments, false, false);
    sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t face = 0U; face < size.sections; ++face) {
        const double side = face == 0U ? 1.0 : -1.0;
        primitive_rectangle(*mesh, (sulfur_vec3f){0}, primitive_float(sulfur_vec3d_scale(right,side)), primitive_float(up),
            primitive_float(sulfur_vec3d_scale(n,side)), desc->width, desc->height, desc->x_segments, desc->y_segments,
            face == 0U ? SULFUR_PRIMITIVE_FRONT : SULFUR_PRIMITIVE_BACK);
    }
    return finish_primitive(mesh);
}

static sulfur_vec2f primitive_circle(double angle)
{
    return (sulfur_vec2f){(float)cos(angle), (float)-sin(angle)};
}

sulfur_status sulfur_circle_arc_sample_f32(float radius, double start, double sweep,
    uint32_t segments, sulfur_vec2f *points)
{
    const double turn = 2 * SULFUR_MATH_PI_F64;
    if (points == NULL || !primitive_dimension(radius) || !primitive_segments(segments, 1) ||
        !isfinite(start) || !(isfinite(sweep) && sweep > 0 && sweep <= turn)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    start = remainder(start, turn);
    for (uint32_t i = 0; i <= segments; ++i) {
        const double offset = i == segments && sweep == turn ? 0 : sweep * i / segments;
        const sulfur_vec2f p = primitive_circle(start + offset);
        points[i] = (sulfur_vec2f){radius * p.x, -radius * p.y};
    }
    return SULFUR_STATUS_SUCCESS;
}

static void primitive_ring(sulfur_primitive_mesh *mesh, uint32_t columns, double start, double span, bool closed,
    sulfur_vec3f radii, sulfur_vec3f normal_scale, float y, float v, bool plane, float outer)
{
    for (uint32_t column = 0U; column <= columns; ++column) {
        const float u = (float)column / columns;
        const sulfur_vec2f p = primitive_circle(start + (column == columns && closed ? 0.0 : span * (double)column / columns));
        const sulfur_vec3f position = {p.x * radii.x, y, p.y * radii.z};
        sulfur_vec3d normal;
        (void)sulfur_vec3d_normalize((sulfur_vec3d){p.x * (double)normal_scale.x, normal_scale.y,
            p.y * (double)normal_scale.z}, &normal);
        const sulfur_vec2f uv = plane ? (sulfur_vec2f){.5f + .5f * position.x/outer, .5f - .5f*position.z/outer} :
            (sulfur_vec2f){u,v};
        primitive_vertex(mesh, position, primitive_float(normal), uv);
    }
}

static void primitive_disk_surface(sulfur_primitive_mesh *mesh, float inner, float outer, float y, bool bottom,
    uint32_t rings, uint32_t columns, double start, double span, bool closed, sulfur_primitive_surface surface)
{
    const uint32_t first = mesh->geometry.vertex_count;
    for (uint32_t row = 0U; row <= rings; ++row) {
        const double f = (double)row / rings;
        const float r = (float)((1.0-f)*outer + f*inner);
        primitive_ring(mesh, columns, start, span, closed, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){0,bottom ? -1.f : 1.f,0}, y, 0.f, true, outer);
    }
    primitive_grid_triangles(mesh, first, columns, rings, bottom, false, inner == 0.f,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, surface);
}

static sulfur_status primitive_disk(const sulfur_primitive_disk_desc *desc, bool xy_plane,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || !primitive_dimension(desc->outer_radius) ||
        (desc->inner_radius != 0.f && !primitive_dimension(desc->inner_radius)) || desc->inner_radius >= desc->outer_radius ||
        !primitive_segments(desc->radial_segments,1U) || !primitive_segments(desc->angular_segments,3U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double span = desc->end_angle - desc->start_angle;
    if (!isfinite(span) || span < 1e-7 || span > 2.0 * SULFUR_MATH_PI_F64 + 1e-6) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool closed = span >= 2.0 * SULFUR_MATH_PI_F64 - 1e-6;
    struct primitive_size size = {0};
    add_grid_size(&size, desc->angular_segments, desc->radial_segments, false, desc->inner_radius == 0.f);
    sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    primitive_disk_surface(*mesh, desc->inner_radius, desc->outer_radius, 0.f, false, desc->radial_segments,
        desc->angular_segments, remainder(desc->start_angle, 2.0 * SULFUR_MATH_PI_F64),
        closed ? 2.0 * SULFUR_MATH_PI_F64 : span, closed, SULFUR_PRIMITIVE_DISK);
    if (xy_plane) {
        for (uint32_t i = 0; i < (*mesh)->geometry.vertex_count; ++i) {
            sulfur_vec3f *position = &(*mesh)->positions[i];
            *position = (sulfur_vec3f){position->x, -position->z, 0};
            (*mesh)->normals[i] = (sulfur_vec3f){0, 0, 1};
        }
    }
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_disk(const sulfur_primitive_disk_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    return primitive_disk(desc, false, options, mesh);
}

sulfur_status sulfur_primitive_disk_xy(const sulfur_primitive_disk_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    return primitive_disk(desc, true, options, mesh);
}

sulfur_status sulfur_primitive_frustum(const sulfur_primitive_frustum_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || !primitive_dimension(desc->height) ||
        (desc->top_radius != 0.f && !primitive_dimension(desc->top_radius)) ||
        (desc->bottom_radius != 0.f && !primitive_dimension(desc->bottom_radius)) ||
        !primitive_segments(desc->radial_segments, 3U) || !primitive_segments(desc->vertical_segments, 1U) ||
        desc->surfaces == 0U || (desc->surfaces & ~SULFUR_REVOLVED_ALL_SURFACES) != 0U ||
        (desc->top_radius == 0.f && desc->bottom_radius == 0.f)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool top = (desc->surfaces & SULFUR_REVOLVED_TOP) != 0U && desc->top_radius > 0.f;
    const bool bottom = (desc->surfaces & SULFUR_REVOLVED_BOTTOM) != 0U && desc->bottom_radius > 0.f;
    const bool side = (desc->surfaces & SULFUR_REVOLVED_SIDE) != 0U;
    const double start = options != NULL ? options->azimuth_start : 0.0;
    if (!isfinite(start)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t columns = desc->radial_segments, rows = desc->vertical_segments;
    if (!top && !bottom && !side) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct primitive_size size = {0};
    if (side) add_grid_size(&size, columns, rows, desc->bottom_radius == 0.f, desc->top_radius == 0.f);
    if (top) add_grid_size(&size, columns, 1U, false, true);
    if (bottom) add_grid_size(&size, columns, 1U, false, true);
    sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (side) {
        const float slope = (desc->bottom_radius - desc->top_radius) / desc->height;
        for (uint32_t row = 0U; row <= rows; ++row) {
            const double t = (double)row / rows;
            const float radius = (float)((1.0-t)*desc->bottom_radius + t*desc->top_radius);
            primitive_ring(*mesh, columns, remainder(start, 2*SULFUR_MATH_PI_F64), 2.0*SULFUR_MATH_PI_F64,
                true, (sulfur_vec3f){radius,0,radius},
                (sulfur_vec3f){1,slope,1}, (float)((t-.5)*desc->height), (float)t, false, 0.f);
        }
        primitive_grid_triangles(*mesh, 0U, columns, rows, false, desc->bottom_radius == 0.f, desc->top_radius == 0.f,
            SULFUR_ELEVATION_DIAGONAL_FORWARD, SULFUR_PRIMITIVE_SIDE);
    }
    if (top) {
        primitive_disk_surface(*mesh, 0, desc->top_radius, .5f*desc->height, false, 1U, columns, 0,
            2*SULFUR_MATH_PI_F64, true, SULFUR_PRIMITIVE_TOP);
    }
    if (bottom) {
        const uint32_t first = (*mesh)->geometry.vertex_count;
        primitive_disk_surface(*mesh, 0, desc->bottom_radius, -.5f*desc->height, true, 1U, columns, 0,
            2*SULFUR_MATH_PI_F64, true, SULFUR_PRIMITIVE_BOTTOM);
        if (options != NULL && options->mirror_bottom_cap_v) {
            for (uint32_t i = first; i < (*mesh)->geometry.vertex_count; ++i) {
                (*mesh)->texcoords[i].y = 1.f - (*mesh)->texcoords[i].y;
            }
        }
    }
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_cylinder(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    const sulfur_primitive_frustum_desc desc = {radius,radius,height,radial_segments,vertical_segments,surfaces};
    return sulfur_primitive_frustum(&desc, options, mesh);
}

sulfur_status sulfur_primitive_cone(float radius, float height, uint32_t radial_segments,
    uint32_t vertical_segments, uint32_t surfaces, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    const sulfur_primitive_frustum_desc desc = {radius,0.f,height,radial_segments,vertical_segments,surfaces};
    return sulfur_primitive_frustum(&desc, options, mesh);
}

sulfur_status sulfur_primitive_ellipsoid(sulfur_vec3f radii, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    const double start = options != NULL ? options->azimuth_start : 0.0;
    if (!primitive_dimension(radii.x) || !primitive_dimension(radii.y) || !primitive_dimension(radii.z) ||
        !primitive_segments(longitude,3U) || !primitive_segments(latitude,2U) ||
        !isfinite(start)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct primitive_size size = {0};
    add_grid_size(&size, longitude, latitude, true, true);
    const sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t row = 0U; row <= latitude; ++row) {
        const double v = (double)row / latitude;
        const double angle = (v - .5) * SULFUR_MATH_PI_F64;
        const float c = row == 0U || row == latitude ? 0.f : (float)cos(angle), s = (float)sin(angle);
        primitive_ring(*mesh, longitude, remainder(start, 2*SULFUR_MATH_PI_F64), 2*SULFUR_MATH_PI_F64,
            true, (sulfur_vec3f){radii.x*c,0,radii.z*c},
            (sulfur_vec3f){c/radii.x,s/radii.y,c/radii.z}, radii.y*s, (float)v, false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, longitude, latitude, false, true, true,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, SULFUR_PRIMITIVE_SURFACE);
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_sphere(float radius, uint32_t longitude, uint32_t latitude,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    return sulfur_primitive_ellipsoid((sulfur_vec3f){radius,radius,radius}, longitude, latitude, options, mesh);
}

sulfur_status sulfur_primitive_torus(float major_radius, float minor_radius, uint32_t major_segments,
    uint32_t minor_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (!primitive_dimension(major_radius) || !primitive_dimension(minor_radius) || minor_radius >= major_radius ||
        !primitive_segments(major_segments,3U) || !primitive_segments(minor_segments,3U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct primitive_size size = {0};
    add_grid_size(&size, major_segments, minor_segments, false, false);
    const sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t row = 0U; row <= minor_segments; ++row) {
        const float v = (float)row / minor_segments;
        const double angle = row == minor_segments ? 0.0 : 2.0 * SULFUR_MATH_PI_F64 * row / minor_segments;
        const float c = (float)cos(angle), s = (float)sin(angle);
        const float r = major_radius + minor_radius*c;
        primitive_ring(*mesh, major_segments, 0, 2*SULFUR_MATH_PI_F64, true, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){c,s,c}, minor_radius*s, v, false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, major_segments, minor_segments, false, false, false,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, SULFUR_PRIMITIVE_SURFACE);
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_capsule(float radius, float cylinder_height, uint32_t radial_segments,
    uint32_t hemisphere_segments, const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (!primitive_dimension(radius) || (cylinder_height != 0.f && !primitive_dimension(cylinder_height)) ||
        !primitive_segments(radial_segments,3U) || !primitive_segments(hemisphere_segments,1U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t rows = 2U * hemisphere_segments + (cylinder_height > 0.f ? 1U : 0U);
    struct primitive_size size = {0};
    add_grid_size(&size, radial_segments, rows, true, true);
    const sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const double arc_length = radius * SULFUR_MATH_PI_F64;
    for (uint32_t row = 0U; row <= rows; ++row) {
        const bool upper = row > hemisphere_segments;
        const uint32_t hemisphere_row = upper ? row - (rows - hemisphere_segments) : row;
        const double fraction = (double)hemisphere_row / hemisphere_segments;
        const double angle = (fraction - (upper ? 0.0 : 1.0)) * SULFUR_MATH_PI_F64 * .5;
        const float c = row == 0U || row == rows ? 0.f : (float)cos(angle), s = (float)sin(angle);
        const float r = c * radius;
        const float y = radius*s + (upper ? .5f : -.5f)*cylinder_height;
        const double length = .5 * arc_length * fraction + (upper ? .5 * arc_length + cylinder_height : 0.0);
        primitive_ring(*mesh, radial_segments, 0, 2*SULFUR_MATH_PI_F64, true, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){c,s,c}, y, (float)(length / (arc_length+cylinder_height)), false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, radial_segments, rows, false, true, true,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, SULFUR_PRIMITIVE_SURFACE);
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_elevation_grid(const sulfur_primitive_elevation_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || desc->samples == NULL || !isfinite(desc->spacing_x) || desc->spacing_x <= 0 ||
        !isfinite(desc->spacing_z) || desc->spacing_z <= 0 || !isfinite(desc->height_scale) ||
        desc->columns < 2 || desc->rows < 2 ||
        desc->diagonal < SULFUR_ELEVATION_DIAGONAL_FORWARD || desc->diagonal > SULFUR_ELEVATION_DIAGONAL_ALTERNATING) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (desc->frame == NULL && (!primitive_dimension(desc->spacing_x) || !primitive_dimension(desc->spacing_z) ||
        !primitive_segments(desc->columns, 2) || !primitive_segments(desc->rows, 2))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t count = (uint64_t)desc->columns * desc->rows;
    if (count != desc->sample_count || (desc->colors != NULL ? count != desc->color_count : desc->color_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t columns = desc->columns - 1U, rows = desc->rows - 1U;
    const double crease = desc->use_crease_angle ? desc->crease_radians : SULFUR_MATH_PI_F64;
    if (!isfinite(crease) || crease < 0.0 || crease > SULFUR_MATH_PI_F64 ||
        (desc->topology_only && options != NULL && options->tangents)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d origin = {-.5 * columns * desc->spacing_x, 0, .5 * rows * desc->spacing_z};
    sulfur_vec3d column = {1,0,0}, row = {0,0,-1}, up = {0,1,0};
    if (desc->frame != NULL) {
        const sulfur_elevation_frame *frame = desc->frame;
        origin = primitive_double(frame->origin);
        if (!isfinite(origin.x) || !isfinite(origin.y) || !isfinite(origin.z) ||
            sulfur_vec3d_normalize(primitive_double(frame->column), &column) != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3d_normalize(primitive_double(frame->row), &row) != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3d_normalize(primitive_double(frame->up), &up) != SULFUR_STATUS_SUCCESS ||
            fabs(sulfur_vec3d_dot(column, row)) > 1e-6 || fabs(sulfur_vec3d_dot(column, up)) > 1e-6 ||
            fabs(sulfur_vec3d_dot(row, up)) > 1e-6) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const bool reversed_frame = sulfur_vec3d_dot(sulfur_vec3d_cross(column, row), up) < 0;
    if (count > UINT32_MAX || (uint64_t)columns * rows > UINT32_MAX / 6U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct primitive_size size = {0};
    add_grid_size(&size, columns, rows, false, false);
    if (desc->max_working_bytes != 0) {
        const uint64_t vertex_bytes = 2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
            sizeof(sulfur_vec4f) + sizeof(uint32_t);
        const uint64_t index_bytes = desc->topology_only ? 2 * sizeof(uint32_t) : 256;
        const uint64_t bound = 2 * sizeof(sulfur_primitive_mesh) + 2 * sizeof(sulfur_primitive_section) +
            size.vertices * vertex_bytes + size.indices * index_bytes;
        if (bound > desc->max_working_bytes) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_primitive_options chosen = options != NULL ? *options : (sulfur_primitive_options){0};
    if (desc->colors != NULL) {
        chosen.vertex_colors = true;
        chosen.color = (sulfur_vec4f){1,1,1,1};
    }
    sulfur_primitive_mesh *grid = NULL;
    sulfur_status status = allocate_primitive(size, desc->topology_only ? &chosen : NULL, &grid);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t j = 0U; j < desc->rows && status == SULFUR_STATUS_SUCCESS; ++j) {
        for (uint32_t i = 0U; i < desc->columns; ++i) {
            const uint32_t index = j * desc->columns + i;
            const float height = desc->samples[index] * desc->height_scale;
            if (!isfinite(height) || (desc->colors != NULL && !primitive_color(desc->colors[index]))) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            const sulfur_vec3d horizontal = sulfur_vec3d_add(sulfur_vec3d_scale(column, (double)i * desc->spacing_x),
                sulfur_vec3d_scale(row, (double)j * desc->spacing_z));
            const sulfur_vec3d position = sulfur_vec3d_add(origin,
                sulfur_vec3d_add(horizontal, sulfur_vec3d_scale(up, height)));
            if (fabs(position.x) > FLT_MAX || fabs(position.y) > FLT_MAX || fabs(position.z) > FLT_MAX) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            const sulfur_vec3f point = primitive_float(position);
            if (desc->frame != NULL && (i != 0 || j != 0)) {
                const sulfur_vec3d vertex = primitive_double(point);
                if ((i != 0 && sulfur_vec3d_dot(sulfur_vec3d_sub(vertex,
                        primitive_double(grid->positions[index - 1])), column) <= 0) ||
                    (j != 0 && sulfur_vec3d_dot(sulfur_vec3d_sub(vertex,
                        primitive_double(grid->positions[index - desc->columns])), row) <= 0)) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
            }
            primitive_vertex(grid, point, (sulfur_vec3f){0}, (sulfur_vec2f){(float)i/columns,(float)j/rows});
            if (desc->topology_only && desc->colors != NULL) {
                grid->colors[index] = desc->colors[index];
            }
        }
    }
    sulfur_surface_normals normals = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        primitive_grid_triangles(grid, 0U, columns, rows, reversed_frame != desc->reverse_winding, false, false,
            desc->diagonal, SULFUR_PRIMITIVE_ELEVATION);
        if (desc->topology_only) {
            free(grid->normals);
            grid->normals = NULL;
            grid->geometry.normals = NULL;
            *mesh = grid;
            grid = NULL;
        } else {
            const sulfur_surface_normal_desc surface = {.positions = grid->positions,
                .vertex_count = grid->geometry.vertex_count, .indices = grid->indices,
                .index_count = grid->geometry.index_count, .smooth = !desc->flat_normals && crease > 0,
                .crease_radians = crease};
            status = sulfur_surface_normals_generate(&surface, &normals);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !desc->topology_only) {
        const struct primitive_size output = {normals.vertex_count,normals.index_count,1U};
        status = allocate_primitive(output, &chosen, mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_primitive_mesh *result = *mesh;
            for (uint32_t i = 0; i < normals.vertex_count; ++i) {
                const uint32_t source = normals.source_vertices[i];
                primitive_vertex(result, grid->positions[source], normals.normals[i], grid->texcoords[source]);
                if (desc->colors != NULL) {
                    result->colors[i] = desc->colors[source];
                }
            }
            memcpy(result->indices, normals.indices, normals.index_count * sizeof(*normals.indices));
            result->geometry.index_count = normals.index_count;
            primitive_section(result, 0U, SULFUR_PRIMITIVE_ELEVATION);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && desc->retain_sources) {
        sulfur_primitive_mesh *result = *mesh;
        const uint32_t vertices = result->geometry.vertex_count, triangles = result->geometry.index_count / 3U;
        result->source_cells = calloc(triangles, sizeof(*result->source_cells));
        if (desc->topology_only) {
            result->source_vertices = calloc(vertices, sizeof(*result->source_vertices));
            if (result->source_vertices != NULL) {
                for (uint32_t i = 0; i < vertices; ++i) {
                    result->source_vertices[i] = i;
                }
            }
        } else {
            result->source_vertices = normals.source_vertices;
            normals.source_vertices = NULL;
        }
        if (result->source_cells == NULL || result->source_vertices == NULL) {
            sulfur_primitive_mesh_destroy(result);
            *mesh = NULL;
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            for (uint32_t i = 0; i < triangles; ++i) {
                result->source_cells[i] = i / 2U;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = finish_primitive(mesh);
    }
    sulfur_surface_normals_destroy(&normals);
    sulfur_primitive_mesh_destroy(grid);
    return status;
}

struct extrusion_frame {
    uint32_t source;
    sulfur_vec3d y, z;
};

static bool same_extrusion_point(sulfur_vec3d a, sulfur_vec3d b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static bool finite_extrusion_point(sulfur_vec3d p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}

static sulfur_status extrusion_frames(const sulfur_primitive_extrusion_desc *desc, struct extrusion_frame *frames,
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
        const sulfur_vec3d cross = sulfur_vec3d_cross(outgoing, incoming);
        if (sulfur_vec3d_normalize(cross, &frames[i].z) == SULFUR_STATUS_SUCCESS && first_bend == UINT32_MAX) {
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
        const double sine = sulfur_vec3d_length(axis);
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

static sulfur_status extrusion_cap(const sulfur_vec2d *profile, uint32_t count, sulfur_vec2d low, double extent,
    uint32_t **indices, uint32_t *index_count)
{
    *index_count = 0;
    *indices = NULL;
    if (count < 3) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *vertices = calloc(count, sizeof(*vertices));
    float *uv = calloc((size_t)count * 2, sizeof(*uv));
    if (vertices == NULL || uv == NULL) {
        free(vertices);
        free(uv);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec2d previous = profile[i != 0 ? i - 1 : count - 1], point = profile[i];
        if (point.x != previous.x || point.y != previous.y) {
            vertices[used++] = i;
        }
    }
    uint32_t remaining = 0;
    if (used >= 3) {
        const sulfur_vec2d first = profile[vertices[0]];
        sulfur_vec2d previous = profile[vertices[used - 1]];
        for (uint32_t i = 0; i < used; ++i) {
            const uint32_t vertex = vertices[i];
            const sulfur_vec2d point = profile[vertex];
            const sulfur_vec2d after = i + 1 < used ? profile[vertices[i + 1]] : first;
            const sulfur_vec2d edge = {(point.x - previous.x) / extent, (point.y - previous.y) / extent};
            const sulfur_vec2d next = {(after.x - point.x) / extent, (after.y - point.y) / extent};
            if (edge.x * next.y != edge.y * next.x || edge.x * next.x + edge.y * next.y < 0) {
                uv[(size_t)remaining * 2] = (float)((point.x - low.x) / extent);
                uv[(size_t)remaining * 2 + 1] = (float)((point.y - low.y) / extent);
                vertices[remaining++] = vertex;
            }
            previous = point;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (remaining >= 3) {
        const sulfur_polygon_desc polygon = {.positions = uv, .contour_vertex_counts = &remaining, .contour_count = 1};
        status = sulfur_polygon_triangulate_f32(&polygon, indices, index_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < *index_count; ++i) {
            (*indices)[i] = vertices[(*indices)[i]];
        }
    }
    free(vertices);
    free(uv);
    return status;
}

static sulfur_vec3d extrusion_area(const sulfur_primitive_mesh *mesh, const uint32_t corners[static 3])
{
    const sulfur_vec3d a = primitive_double(mesh->positions[corners[0]]);
    const sulfur_vec3d b = primitive_double(mesh->positions[corners[1]]);
    const sulfur_vec3d c = primitive_double(mesh->positions[corners[2]]);
    return sulfur_vec3d_cross(sulfur_vec3d_sub(b, a), sulfur_vec3d_sub(c, a));
}

static double extrusion_time(const sulfur_extrusion_profile *profile)
{
    struct timespec time;
    return profile != NULL && timespec_get(&time, TIME_UTC) == TIME_UTC ?
        (double)time.tv_sec + 1e-9 * time.tv_nsec : 0;
}

static sulfur_status extrusion_surface(sulfur_primitive_mesh *surface, const sulfur_surface_normal_desc *normal_desc,
    const sulfur_primitive_extrusion_desc *desc, const sulfur_primitive_options *options, const uint32_t *source,
    const uint32_t *cells, sulfur_primitive_mesh **mesh)
{
    sulfur_surface_normals normals;
    const double start = extrusion_time(desc->profile);
    sulfur_status status = sulfur_surface_normals_generate(normal_desc, &normals);
    if (desc->profile != NULL) {
        desc->profile->normal_seconds = fmax(0, extrusion_time(desc->profile) - start);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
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

static sulfur_status extrusion_ring(const sulfur_primitive_extrusion_desc *desc, const struct extrusion_frame *frame,
    uint32_t spine_index, uint32_t profile_count, uint32_t stride, const double *u, float v, sulfur_primitive_mesh *surface)
{
    const sulfur_vec2d scale = desc->scale_count == 0 ? (sulfur_vec2d){1,1} :
        desc->scales[desc->scale_count == 1 ? 0 : spine_index];
    const sulfur_vec4d orientation = desc->orientation_count == 0 ? (sulfur_vec4d){0} :
        desc->orientations[desc->orientation_count == 1 ? 0 : spine_index];
    sulfur_mat4d rotation = sulfur_mat4d_identity();
    if (orientation.w != 0) {
        const sulfur_status status = sulfur_transform_rotate_axis_f64(
            (sulfur_vec3d){orientation.x,orientation.y,orientation.z}, orientation.w, &rotation);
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
        primitive_vertex(surface, primitive_float(p), (sulfur_vec3f){0}, (sulfur_vec2f){(float)u[i],v});
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_primitive_extrusion(const sulfur_primitive_extrusion_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *mesh = NULL;
    if (desc != NULL && desc->profile != NULL) {
        *desc->profile = (sulfur_extrusion_profile){0};
    }
    if (desc == NULL || (desc->cross_section_count != 0 && desc->cross_section == NULL) ||
        (desc->spine_count != 0 && desc->spine == NULL) ||
        (desc->scale_count != 0 && (desc->scales == NULL ||
            (desc->scale_count != 1 && desc->scale_count < desc->spine_count))) ||
        (desc->orientation_count != 0 && (desc->orientations == NULL ||
            (desc->orientation_count != 1 && desc->orientation_count < desc->spine_count))) ||
        !finite_extrusion_point(desc->origin) || !isfinite(desc->crease_radians) ||
        desc->crease_radians < 0 || desc->crease_radians > SULFUR_MATH_PI_F64) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (desc->cross_section_count < 2 || desc->spine_count < 2) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_vec2d *profile = desc->cross_section;
    const uint32_t profile_limit = desc->max_profile_points != 0 ? desc->max_profile_points : 4096;
    const uint32_t index_limit = desc->max_indices != 0 ? desc->max_indices : 2000000;
    const size_t working_limit = desc->max_working_bytes != 0 ? desc->max_working_bytes : 256U << 20;
    if (desc->cross_section_count > profile_limit || desc->cross_section_count == UINT32_MAX ||
        desc->spine_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t profile_count = desc->cross_section_count;
    while (desc->closed_profile && profile_count > 1 &&
        profile[0].x == profile[profile_count - 1].x && profile[0].y == profile[profile_count - 1].y) {
        --profile_count;
    }
    if (profile_count < 2) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t stride = profile_count + desc->closed_profile;
    const bool repeated_spine = desc->closed_spine && same_extrusion_point(desc->spine[0], desc->spine[desc->spine_count - 1]);
    const uint32_t rings = desc->spine_count + (desc->closed_spine && !repeated_spine);
    const unsigned caps = (unsigned)desc->begin_cap + desc->end_cap;
    const uint64_t cell_count = (uint64_t)(stride - 1) * (rings - 1);
    const uint64_t vertices = (uint64_t)stride * rings + (uint64_t)caps * profile_count;
    const uint64_t cap_indices = profile_count >= 3 ? 3ULL * caps * (profile_count - 2) : 0;
    if (vertices > UINT32_MAX || (uint64_t)desc->cross_section_count * desc->spine_count > UINT32_MAX ||
        cell_count > index_limit / 6U || 6 * cell_count + cap_indices > index_limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const struct primitive_size size = {vertices, 6 * cell_count + cap_indices, 1U + caps};
    const uint64_t working = sizeof(sulfur_primitive_mesh) * 2U + size.vertices * 64U + size.indices * 256U +
        (uint64_t)rings * (sizeof(struct extrusion_frame) + sizeof(double) + sizeof(uint32_t)) +
        (uint64_t)stride * 48U;
    if (working > working_limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (desc->profile != NULL) {
        desc->profile->working_bytes_bound = (size_t)working;
    }

    sulfur_vec2d low = profile[0], high = profile[0];
    for (uint32_t i = 0; i < desc->cross_section_count; ++i) {
        if (!isfinite(profile[i].x) || !isfinite(profile[i].y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        low = (sulfur_vec2d){fmin(low.x, profile[i].x), fmin(low.y, profile[i].y)};
        high = (sulfur_vec2d){fmax(high.x, profile[i].x), fmax(high.y, profile[i].y)};
    }
    for (uint32_t i = 0; i < desc->spine_count; ++i) {
        if (!finite_extrusion_point(desc->spine[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (desc->scale_count != 0) {
            const sulfur_vec2d scale = desc->scales[desc->scale_count == 1 ? 0 : i];
            if (!(scale.x > 0 && scale.y > 0 && isfinite(scale.x) && isfinite(scale.y))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (desc->orientation_count != 0) {
            const sulfur_vec4d rotation = desc->orientations[desc->orientation_count == 1 ? 0 : i];
            const sulfur_vec3d axis = {rotation.x,rotation.y,rotation.z};
            if (!isfinite(rotation.w) || !finite_extrusion_point(axis) ||
                (rotation.w != 0 && same_extrusion_point(axis, (sulfur_vec3d){0}))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    const double extent = fmax(high.x - low.x, high.y - low.y);
    if (extent == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!isfinite(extent)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    struct extrusion_frame *frames = calloc(desc->spine_count, sizeof(*frames));
    uint32_t *ring_frame = calloc(desc->spine_count, sizeof(*ring_frame));
    double *u = calloc(stride, sizeof(*u)), *v = calloc(rings, sizeof(*v));
    sulfur_primitive_mesh *surface = NULL;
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
        goto done;
    }
    for (uint32_t i = 1; i < stride; ++i) {
        const sulfur_vec2d a = profile[i - 1], b = profile[i == profile_count ? 0 : i];
        u[i] = u[i - 1] + hypot((b.x - a.x) / extent, (b.y - a.y) / extent);
    }
    for (uint32_t i = 1; i < rings; ++i) {
        const sulfur_vec3d point = desc->spine[i == desc->spine_count ? 0 : i];
        v[i] = v[i - 1] + sulfur_vec3d_length(sulfur_vec3d_sub(point, desc->spine[i - 1]));
    }
    if (!isfinite(v[rings - 1]) || !(v[rings - 1] > 0)) {
        status = SULFUR_STATUS_INVALID_RANGE;
        goto done;
    }
    for (uint32_t i = 0; i < stride; ++i) {
        u[i] /= u[stride - 1];
    }

    status = allocate_primitive(size, NULL, &surface);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto done;
    }
    position_ids = calloc((size_t)vertices, sizeof(*position_ids));
    domains = calloc((size_t)vertices, sizeof(*domains));
    faces = calloc((size_t)(size.indices / 3U), sizeof(*faces));
    if (desc->retain_sources) {
        source = calloc((size_t)vertices, sizeof(*source));
        cells = calloc((size_t)(size.indices / 3U), sizeof(*cells));
    }
    if (position_ids == NULL || domains == NULL || faces == NULL ||
        (desc->retain_sources && (source == NULL || cells == NULL))) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto done;
    }

    phase = extrusion_time(desc->profile);
    for (uint32_t ring = 0; ring < rings; ++ring) {
        const uint32_t spine_index = ring == desc->spine_count ? 0 : ring;
        status = extrusion_ring(desc, &frames[ring_frame[spine_index]], spine_index, profile_count, stride, u,
            (float)(v[ring] / v[rings - 1]), surface);
        if (status != SULFUR_STATUS_SUCCESS) {
            goto done;
        }
        for (uint32_t i = 0; i < stride; ++i) {
            const uint32_t vertex = ring * stride + i;
            uint32_t identity = vertex;
            if (i == profile_count) {
                identity = position_ids[ring * stride];
            } else if (i != 0 && same_extrusion_point(primitive_double(surface->positions[vertex]),
                primitive_double(surface->positions[vertex - 1]))) {
                identity = position_ids[vertex - 1];
            } else if (desc->closed_spine && ring + 1 == rings &&
                same_extrusion_point(primitive_double(surface->positions[vertex]), primitive_double(surface->positions[i]))) {
                identity = position_ids[i];
            } else if (ring != 0 && same_extrusion_point(primitive_double(surface->positions[vertex]),
                primitive_double(surface->positions[vertex - stride]))) {
                identity = position_ids[vertex - stride];
            }
            position_ids[vertex] = identity;
            if (source != NULL) {
                const uint32_t section_index = i < profile_count ? i :
                    profile_count < desc->cross_section_count ? desc->cross_section_count - 1 : 0;
                source[vertex] = spine_index * desc->cross_section_count + section_index;
            }
        }
    }

    if (desc->profile != NULL) {
        desc->profile->vertex_seconds = fmax(0, extrusion_time(desc->profile) - phase);
    }
    phase = extrusion_time(desc->profile);
    for (uint32_t ring = 0; ring + 1 < rings; ++ring) {
        for (uint32_t i = 0; i + 1 < stride; ++i) {
            uint32_t corners[6];
            primitive_grid_cell(ring * stride + i, stride, true, corners);
            const sulfur_vec3d area_a = extrusion_area(surface, corners);
            const sulfur_vec3d area_b = extrusion_area(surface, corners + 3);
            const bool folded = sulfur_vec3d_dot(area_a, area_b) < 0;
            const uint32_t cell = ring * (stride - 1) + i;
            for (uint32_t side = 0; side < 2; ++side) {
                const uint32_t *triangle = corners + side * 3;
                const sulfur_vec3d area = side == 0 ? area_a : area_b;
                if (same_extrusion_point(area, (sulfur_vec3d){0}) ||
                    position_ids[triangle[0]] == position_ids[triangle[1]] ||
                    position_ids[triangle[0]] == position_ids[triangle[2]] ||
                    position_ids[triangle[1]] == position_ids[triangle[2]]) {
                    continue;
                }
                const uint32_t index = surface->geometry.index_count / 3U;
                faces[index] = cell * 2U + (folded ? side : 0);
                if (cells != NULL) {
                    cells[index] = cell;
                }
                primitive_triangle(surface, triangle[0], triangle[1], triangle[2], desc->reverse_winding);
            }
        }
    }
    if (surface->geometry.index_count != 0) {
        primitive_section(surface, 0, SULFUR_PRIMITIVE_SIDE);
    }

    uint32_t cap_count = 0;
    if (caps != 0) {
        status = extrusion_cap(profile, profile_count, low, extent, &cap, &cap_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            goto done;
        }
    }
    if (cap_count != 0) {
        double signed_area = 0;
        for (uint32_t i = 1; i + 1 < profile_count; ++i) {
            const sulfur_vec2d a = {(profile[i].x - profile[0].x) / extent, (profile[i].y - profile[0].y) / extent};
            const sulfur_vec2d b = {(profile[i + 1].x - profile[0].x) / extent, (profile[i + 1].y - profile[0].y) / extent};
            signed_area += a.x * b.y - a.y * b.x;
        }
        for (unsigned end = 0; end < 2; ++end) {
            if ((end == 0 && !desc->begin_cap) || (end != 0 && !desc->end_cap)) {
                continue;
            }
            const uint32_t ring = end ? (rings - 1) * stride : 0;
            const uint32_t start = surface->geometry.index_count, base = surface->geometry.vertex_count;
            for (uint32_t i = 0; i < profile_count; ++i) {
                const sulfur_vec2f uv = {(float)((profile[i].x - low.x) / extent), (float)((profile[i].y - low.y) / extent)};
                primitive_vertex(surface, surface->positions[ring + i], (sulfur_vec3f){0}, uv);
                position_ids[base + i] = position_ids[ring + i];
                domains[base + i] = end + 1;
                if (source != NULL) {
                    source[base + i] = source[ring + i];
                }
            }
            const bool reverse = ((end != 0) != (signed_area > 0)) != desc->reverse_winding;
            for (uint32_t i = 0; i < cap_count; i += 3U) {
                const uint32_t triangle[3] = {base + cap[i], base + cap[i + 1], base + cap[i + 2]};
                if (same_extrusion_point(extrusion_area(surface, triangle), (sulfur_vec3d){0})) {
                    continue;
                }
                const uint32_t index = surface->geometry.index_count / 3U;
                faces[index] = (uint32_t)(cell_count * 2U) + end;
                if (cells != NULL) {
                    cells[index] = UINT32_MAX - end;
                }
                primitive_triangle(surface, triangle[0], triangle[1], triangle[2], reverse);
            }
            if (surface->geometry.index_count != start) {
                primitive_section(surface, start, end ? SULFUR_PRIMITIVE_TOP : SULFUR_PRIMITIVE_BOTTOM);
            }
        }
    }

    if (desc->profile != NULL) {
        desc->profile->triangulation_seconds = fmax(0, extrusion_time(desc->profile) - phase);
    }
    if (surface->geometry.index_count != 0) {
        const sulfur_surface_normal_desc normals = {.positions = surface->positions,
            .vertex_count = surface->geometry.vertex_count, .indices = surface->indices,
            .index_count = surface->geometry.index_count, .position_ids = position_ids,
            .position_domains = domains, .face_ids = faces, .smooth = desc->crease_radians > 0,
            .crease_radians = desc->crease_radians};
        status = extrusion_surface(surface, &normals, desc, options, source, cells, mesh);
    }

done:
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

static sulfur_status nurbs_tessellation_size(struct primitive_size size, size_t scratch, const sulfur_nurbs_limits *limits)
{
    const uint32_t max_vertices = limits->max_vertices ? limits->max_vertices : 1048576;
    const uint32_t max_indices = limits->max_indices ? limits->max_indices : 2000000;
    const size_t max_working = limits->max_working_bytes ? limits->max_working_bytes : 256U << 20;
    const size_t max_retained = limits->max_retained_bytes ? limits->max_retained_bytes : 128U << 20;
    if (size.vertices > max_vertices || size.indices > max_indices || scratch > max_working) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t bytes = sizeof(sulfur_primitive_mesh) + sizeof(sulfur_primitive_section) +
        size.vertices * (2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f)) + size.indices * sizeof(uint32_t);
    return bytes > max_retained || bytes > max_working - scratch ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_SUCCESS;
}

static bool nurbs_tessellation_point(sulfur_primitive_mesh *mesh, sulfur_vec3d position, sulfur_vec3d origin,
    sulfur_vec3d normal, sulfur_vec2d uv)
{
    const sulfur_vec3d p = sulfur_vec3d_sub(position, origin);
    if (!(fabs(p.x) <= FLT_MAX && fabs(p.y) <= FLT_MAX && fabs(p.z) <= FLT_MAX &&
        fabs(uv.x) <= FLT_MAX && fabs(uv.y) <= FLT_MAX)) return false;
    primitive_vertex(mesh, primitive_float(p), primitive_float(normal), (sulfur_vec2f){(float)uv.x, (float)uv.y});
    return true;
}

static sulfur_status nurbs_finish(sulfur_status status, sulfur_primitive_mesh **mesh)
{
    if (status == SULFUR_STATUS_SUCCESS && (*mesh)->geometry.index_count != 0) return finish_primitive(mesh);
    sulfur_primitive_mesh_destroy(*mesh);
    *mesh = NULL;
    return status;
}

sulfur_status sulfur_nurbs_curve_tessellate(const sulfur_nurbs_curve *curve, const sulfur_nurbs_tessellation *settings,
    sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (curve == NULL || settings == NULL || !finite_extrusion_point(settings->origin)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_nurbs_parameter *samples;
    uint32_t count;
    sulfur_status status = sulfur_nurbs_axis_sample(&curve->axis, settings->u_subdivisions, &settings->limits, &samples, &count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const struct primitive_size size = {count, 2ULL * (count - 1), 1};
    status = nurbs_tessellation_size(size, (size_t)count * (sizeof(*samples) + sizeof(double) +
        sizeof(sulfur_nurbs_curve_result)), &settings->limits);
    double *parameters = NULL;
    sulfur_nurbs_curve_result *values = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        parameters = calloc(count, sizeof(*parameters));
        values = calloc(count, sizeof(*values));
        if (parameters == NULL || values == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) parameters[i] = samples[i].value;
        status = sulfur_nurbs_curve_evaluate_many_f64(curve, parameters, count, &settings->limits, values);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = allocate_primitive(size, NULL, mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh *output = *mesh;
        for (uint32_t i = 0; i < count; ++i) {
            const double u = (parameters[i] - parameters[0]) / (parameters[count - 1] - parameters[0]);
            if (!nurbs_tessellation_point(output, values[i].position, settings->origin,
                (sulfur_vec3d){0, 0, 1}, (sulfur_vec2d){u, 0})) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            if (i > 0 && !samples[i].break_before &&
                !same_extrusion_point(primitive_double(output->positions[i]), primitive_double(output->positions[i - 1]))) {
                output->indices[output->geometry.index_count++] = i - 1;
                output->indices[output->geometry.index_count++] = i;
            }
        }
        output->sections[output->section_count++] = (sulfur_primitive_section){
            .geometry = {SULFUR_MESH_LINES, 0, output->geometry.index_count}, .surface = SULFUR_PRIMITIVE_SURFACE};
        status = nurbs_finish(status, mesh);
    }
    free(values);
    free(parameters);
    free(samples);
    return status;
}

static sulfur_status nurbs_surface_vertices(const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings,
    const sulfur_vec2d *parameters, uint32_t count, sulfur_primitive_mesh *mesh)
{
    sulfur_nurbs_surface_result *values = calloc(count, sizeof(*values));
    sulfur_nurbs_surface_result *texture = settings->texture != NULL ? calloc(count, sizeof(*texture)) : NULL;
    sulfur_vec2d *mapped_uv = texture != NULL ? calloc(count, sizeof(*mapped_uv)) : NULL;
    if (values == NULL || (settings->texture != NULL && (texture == NULL || mapped_uv == NULL))) {
        free(mapped_uv);
        free(texture);
        free(values);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_vec2d u, v;
    sulfur_status status = sulfur_nurbs_axis_domain(&surface->u, &u);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_domain(&surface->v, &v);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_nurbs_surface_evaluate_many_f64(surface, parameters, count, &settings->limits, values);
    }
    if (status == SULFUR_STATUS_SUCCESS && texture != NULL) {
        sulfur_vec2d tu, tv;
        status = sulfur_nurbs_axis_domain(&settings->texture->u, &tu);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_domain(&settings->texture->v, &tv);
        if (status == SULFUR_STATUS_SUCCESS) {
            for (uint32_t i = 0; i < count; ++i) {
                const double s = (parameters[i].x - u.x) / (u.y - u.x);
                const double t = (parameters[i].y - v.x) / (v.y - v.x);
                mapped_uv[i] = (sulfur_vec2d){s == 1 ? tu.y : tu.x + s * (tu.y - tu.x),
                    t == 1 ? tv.y : tv.x + t * (tv.y - tv.x)};
            }
            status = sulfur_nurbs_surface_evaluate_many_f64(settings->texture, mapped_uv, count, &settings->limits, texture);
        }
    }
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        const sulfur_vec2d uv = texture != NULL ? (sulfur_vec2d){texture[i].position.x, texture[i].position.y} :
            (sulfur_vec2d){(parameters[i].x - u.x) / (u.y - u.x), (parameters[i].y - v.x) / (v.y - v.x)};
        if (!nurbs_tessellation_point(mesh, values[i].position, settings->origin, values[i].normal, uv)) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    }
    free(mapped_uv);
    free(texture);
    free(values);
    return status;
}

static void nurbs_triangle(sulfur_primitive_mesh *mesh, const uint32_t triangle[static 3])
{
    const uint32_t a = triangle[0], b = triangle[1], c = triangle[2];
    const sulfur_vec3f points[] = {mesh->positions[a], mesh->positions[b], mesh->positions[c]};
    sulfur_vec3f normal;
    if (sulfur_face_normal_f32(points, 3, &normal) != SULFUR_STATUS_SUCCESS) return;
    for (unsigned i = 0; i < 3; ++i) {
        sulfur_vec3f *n = &mesh->normals[triangle[i]];
        if (n->x == 0 && n->y == 0 && n->z == 0) *n = normal;
    }
    primitive_triangle(mesh, a, b, c, false);
}

sulfur_status sulfur_nurbs_surface_tessellate(const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings,
    sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (surface == NULL || settings == NULL || !finite_extrusion_point(settings->origin)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_nurbs_parameter *u = NULL, *v = NULL;
    uint32_t columns, rows;
    sulfur_status status = sulfur_nurbs_axis_sample(&surface->u, settings->u_subdivisions, &settings->limits, &u, &columns);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_nurbs_axis_sample(&surface->v, settings->v_subdivisions, &settings->limits, &v, &rows);
    }
    sulfur_vec2d *parameters = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct primitive_size size = {(uint64_t)columns * rows, 6ULL * (columns - 1) * (rows - 1), 1};
        const uint64_t scratch = ((uint64_t)columns + rows) * sizeof(*u) +
            size.vertices * (sizeof(*parameters) + sizeof(sulfur_nurbs_surface_result)) * (settings->texture != NULL ? 2 : 1);
        status = scratch > SIZE_MAX ? SULFUR_STATUS_INVALID_RANGE :
            nurbs_tessellation_size(size, (size_t)scratch, &settings->limits);
        if (status == SULFUR_STATUS_SUCCESS && settings->limits.max_samples != 0 &&
            size.vertices > settings->limits.max_samples) status = SULFUR_STATUS_INVALID_RANGE;
        if (status == SULFUR_STATUS_SUCCESS) {
            parameters = calloc((size_t)size.vertices, sizeof(*parameters));
            status = parameters == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : allocate_primitive(size, NULL, mesh);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t j = 0; j < rows; ++j) {
            for (uint32_t i = 0; i < columns; ++i) {
                parameters[j * columns + i] = (sulfur_vec2d){u[i].value, v[j].value};
            }
        }
        status = nurbs_surface_vertices(surface, settings, parameters, rows * columns, *mesh);
        for (uint32_t j = 0; status == SULFUR_STATUS_SUCCESS && j + 1 < rows; ++j) {
            if (v[j + 1].break_before) continue;
            for (uint32_t i = 0; i + 1 < columns; ++i) {
                if (u[i + 1].break_before) continue;
                uint32_t corners[6];
                primitive_grid_cell(j * columns + i, columns, false, corners);
                nurbs_triangle(*mesh, corners);
                nurbs_triangle(*mesh, corners + 3);
            }
        }
        primitive_section(*mesh, 0, SULFUR_PRIMITIVE_SURFACE);
        status = nurbs_finish(status, mesh);
    }
    free(parameters);
    free(v);
    free(u);
    return status;
}

enum { NURBS_TRIM_POINTS = 1024 };

static double trim_turn(sulfur_vec2d a, sulfur_vec2d b, sulfur_vec2d c)
{
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static bool trim_intersects(sulfur_vec2d a, sulfur_vec2d b, sulfur_vec2d c, sulfur_vec2d d)
{
    if (fmax(a.x,b.x) < fmin(c.x,d.x) || fmax(c.x,d.x) < fmin(a.x,b.x) ||
        fmax(a.y,b.y) < fmin(c.y,d.y) || fmax(c.y,d.y) < fmin(a.y,b.y)) return false;
    const double ac = trim_turn(a,b,c), ad = trim_turn(a,b,d);
    const double ca = trim_turn(c,d,a), cb = trim_turn(c,d,b);
    return ((ac <= 0 && ad >= 0) || (ad <= 0 && ac >= 0)) && ((ca <= 0 && cb >= 0) || (cb <= 0 && ca >= 0));
}

static sulfur_status nurbs_trim_contours(const sulfur_contour_f64 *contours, size_t count, sulfur_vec2d u, sulfur_vec2d v,
    sulfur_vec2f **triangles, size_t *triangle_vertices)
{
    sulfur_vec2d points[NURBS_TRIM_POINTS];
    sulfur_contour_f64 loops[NURBS_TRIM_POINTS / 3];
    double areas[NURBS_TRIM_POINTS / 3];
    if (count > sizeof(loops) / sizeof(*loops)) return SULFUR_STATUS_INVALID_RANGE;
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        const sulfur_contour_f64 *input = &contours[i];
        if (!input->closed || input->count < 3 || input->points == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (input->count > NURBS_TRIM_POINTS - used) return SULFUR_STATUS_INVALID_RANGE;
        sulfur_vec2d *loop = points + used;
        for (size_t j = 0; j < input->count; ++j) {
            const sulfur_vec2d p = {(input->points[j].x - u.x) / (u.y-u.x), (input->points[j].y-v.x) / (v.y-v.x)};
            if (!(p.x >= -2e-6 && p.x <= 1 + 2e-6 && p.y >= -2e-6 && p.y <= 1 + 2e-6)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            loop[j] = (sulfur_vec2d){fmax(0, fmin(1,p.x)), fmax(0, fmin(1,p.y))};
        }
        size_t length = input->count;
        if (loop[length-1].x == loop[0].x && loop[length-1].y == loop[0].y) --length;
        if (length < 3) return SULFUR_STATUS_INVALID_ARGUMENT;
        loops[i] = (sulfur_contour_f64){loop, length, true};
        used += length;
        double area = 0;
        for (size_t j = 0; j < length; ++j) {
            const sulfur_vec2d a = loop[j], b = loop[(j+1) % length];
            if (a.x == b.x && a.y == b.y) return SULFUR_STATUS_INVALID_ARGUMENT;
            area += a.x * b.y - a.y * b.x;
        }
        if (area == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
        areas[i] = area;
    }
    for (size_t i = 0; i < count; ++i) {
        const sulfur_contour_f64 a = loops[i];
        unsigned parents = 0;
        for (size_t j = 0; j < count; ++j) {
            const sulfur_contour_f64 b = loops[j];
            if (i != j && sulfur_point_in_contours_f64(a.points[0], &b, 1, false)) ++parents;
            if (j < i) continue;
            for (size_t p = 0; p < a.count; ++p) {
                const size_t p_next = (p+1) % a.count;
                for (size_t q = i == j ? p + 1 : 0; q < b.count; ++q) {
                    const size_t q_next = (q+1) % b.count;
                    if (i == j && (p_next == q || q_next == p)) continue;
                    if (trim_intersects(a.points[p], a.points[p_next], b.points[q], b.points[q_next])) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                }
            }
        }
        if ((areas[i] > 0) != (parents % 2 == 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_contours_triangulate_f64(loops, count, 65536, triangles, triangle_vertices);
}

static double trim_axis(sulfur_vec2d p, unsigned axis)
{
    return axis == 0 ? p.x : p.y;
}

static unsigned trim_clip(const sulfur_vec2d *input, unsigned count, unsigned axis, double boundary, bool lower,
    sulfur_vec2d *output)
{
    if (count == 0) return 0;
    unsigned written = 0;
    sulfur_vec2d a = input[count-1];
    double da = trim_axis(a,axis) - boundary;
    for (unsigned i = 0; i < count; ++i) {
        const sulfur_vec2d b = input[i];
        const double db = trim_axis(b,axis) - boundary;
        const bool in_a = lower ? da >= 0 : da <= 0, in_b = lower ? db >= 0 : db <= 0;
        if (in_a != in_b && da != 0 && db != 0) {
            const double fraction = da / (da - db);
            output[written++] = axis == 0 ? (sulfur_vec2d){boundary, a.y + (b.y - a.y) * fraction} :
                (sulfur_vec2d){a.x + (b.x - a.x) * fraction, boundary};
        }
        if (in_b) output[written++] = b;
        a = b;
        da = db;
    }
    return written;
}

struct trim_corners {
    sulfur_vec2f *points;
    size_t count, capacity, limit;
};

static sulfur_status trim_add(struct trim_corners *corners, const sulfur_vec2d *polygon, unsigned count)
{
    for (unsigned i = 1; i+1 < count; ++i) {
        const sulfur_vec2d a = polygon[0], b = polygon[i], c = polygon[i+1];
        if (trim_turn(a,b,c) <= 1e-15) continue;
        if (corners->count + 3 > corners->limit) return SULFUR_STATUS_INVALID_RANGE;
        if (corners->count + 3 > corners->capacity) {
            const size_t capacity = corners->capacity > corners->limit / 2 ? corners->limit :
                corners->capacity != 0 ? corners->capacity * 2 : corners->limit < 64 ? corners->limit : 64;
            sulfur_vec2f *points = realloc(corners->points, capacity * sizeof(*points));
            if (points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            corners->points = points;
            corners->capacity = capacity;
        }
        corners->points[corners->count++] = (sulfur_vec2f){(float)a.x,(float)a.y};
        corners->points[corners->count++] = (sulfur_vec2f){(float)b.x,(float)b.y};
        corners->points[corners->count++] = (sulfur_vec2f){(float)c.x,(float)c.y};
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t trim_first_cell(const sulfur_nurbs_parameter *samples, uint32_t count, double parameter)
{
    uint32_t first = 0, end = count - 1;
    while (first + 1 < end) {
        const uint32_t middle = first + (end - first) / 2;
        if (samples[middle].value <= parameter) first = middle;
        else end = middle;
    }
    return first;
}

static sulfur_status trim_subdivide(const sulfur_vec2f *source, size_t length, sulfur_nurbs_parameter *u, uint32_t columns,
    sulfur_nurbs_parameter *v, uint32_t rows, const sulfur_nurbs_limits *limits, struct trim_corners *corners)
{
    uint64_t visits = limits->max_work ? limits->max_work / 32 : 1ULL << 22;
    for (size_t i = 0; i < length; i += 3) {
        if ((i & 63) == 0 && limits->cancelled != NULL && limits->cancelled(limits->user)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        const sulfur_vec2d triangle[] = {{source[i].x,source[i].y},{source[i+1].x,source[i+1].y},{source[i+2].x,source[i+2].y}};
        const double min_u = fmin(triangle[0].x,fmin(triangle[1].x,triangle[2].x));
        const double max_u = fmax(triangle[0].x,fmax(triangle[1].x,triangle[2].x));
        const double min_v = fmin(triangle[0].y,fmin(triangle[1].y,triangle[2].y));
        const double max_v = fmax(triangle[0].y,fmax(triangle[1].y,triangle[2].y));
        const uint32_t begin_u = trim_first_cell(u,columns,min_u), end_u = trim_first_cell(u,columns,max_u);
        const uint32_t begin_v = trim_first_cell(v,rows,min_v), end_v = trim_first_cell(v,rows,max_v);
        const uint64_t cells = (uint64_t)(end_u-begin_u+1) * (end_v-begin_v+1);
        if (cells > visits) return SULFUR_STATUS_INVALID_RANGE;
        visits -= cells;
        for (uint32_t y = begin_v; y <= end_v; ++y) {
            if (v[y+1].break_before) continue;
            sulfur_vec2d vertical[8], work[8], horizontal[8];
            unsigned count = trim_clip(triangle,3,1,v[y].value,true,work);
            count = trim_clip(work,count,1,v[y+1].value,false,vertical);
            for (uint32_t x = begin_u; x <= end_u; ++x) {
                if (u[x+1].break_before) continue;
                unsigned size = trim_clip(vertical,count,0,u[x].value,true,work);
                size = trim_clip(work,size,0,u[x+1].value,false,horizontal);
                const sulfur_status status = trim_add(corners,horizontal,size);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct trim_vertex {
    sulfur_vec2f point;
    uint32_t index;
};

static int trim_vertex_compare(const void *left, const void *right)
{
    const sulfur_vec2f a = ((const struct trim_vertex *)left)->point, b = ((const struct trim_vertex *)right)->point;
    if (a.x != b.x) return a.x > b.x ? 1 : -1;
    return a.y == b.y ? 0 : a.y > b.y ? 1 : -1;
}

static sulfur_status trim_build(const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings,
    const struct trim_corners *corners, sulfur_vec2d u, sulfur_vec2d v, sulfur_primitive_mesh **mesh)
{
    const uint32_t count = (uint32_t)corners->count;
    const uint64_t scratch = (uint64_t)count * (sizeof(struct trim_vertex) + sizeof(uint32_t) +
        (sizeof(sulfur_vec2d) + sizeof(sulfur_nurbs_surface_result)) * (settings->texture != NULL ? 2 : 1)) +
        corners->capacity * sizeof(*corners->points);
    const size_t max_working = settings->limits.max_working_bytes ? settings->limits.max_working_bytes : 256U << 20;
    if (scratch > max_working) return SULFUR_STATUS_INVALID_RANGE;
    struct trim_vertex *vertices = calloc(count, sizeof(*vertices));
    uint32_t *indices = calloc(count, sizeof(*indices));
    sulfur_vec2d *parameters = calloc(count, sizeof(*parameters));
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (vertices != NULL && indices != NULL && parameters != NULL) {
        for (uint32_t i = 0; i < count; ++i) vertices[i] = (struct trim_vertex){corners->points[i],i};
        qsort(vertices,count,sizeof(*vertices),trim_vertex_compare);
        uint32_t used = 0;
        for (uint32_t i = 0; i < count; ++i) {
            if (i == 0 || trim_vertex_compare(&vertices[i-1],&vertices[i]) != 0) {
                const sulfur_vec2f p = vertices[i].point;
                parameters[used++] = (sulfur_vec2d){p.x == 1 ? u.y : u.x + p.x*(u.y-u.x),
                    p.y == 1 ? v.y : v.x + p.y*(v.y-v.x)};
            }
            indices[vertices[i].index] = used - 1;
        }
        const struct primitive_size size = {used,count,1};
        status = nurbs_tessellation_size(size,(size_t)scratch,&settings->limits);
        if (status == SULFUR_STATUS_SUCCESS) status = allocate_primitive(size,NULL,mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = nurbs_surface_vertices(surface,settings,parameters,used,*mesh);
            if (status == SULFUR_STATUS_SUCCESS) {
                for (uint32_t i = 0; i < count; i += 3) nurbs_triangle(*mesh,indices+i);
                primitive_section(*mesh,0,SULFUR_PRIMITIVE_SURFACE);
            }
            status = nurbs_finish(status,mesh);
        }
    }
    free(parameters);
    free(indices);
    free(vertices);
    return status;
}

sulfur_status sulfur_nurbs_trimmed_surface_tessellate(const sulfur_nurbs_surface *surface,
    const sulfur_nurbs_tessellation *settings, const sulfur_contour_f64 *contours, size_t contour_count,
    sulfur_primitive_mesh **mesh)
{
    if (contour_count == 0) return sulfur_nurbs_surface_tessellate(surface,settings,mesh);
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (surface == NULL || settings == NULL || contours == NULL || !finite_extrusion_point(settings->origin)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec2d ud, vd;
    sulfur_status status = sulfur_nurbs_axis_domain(&surface->u,&ud);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_domain(&surface->v,&vd);
    sulfur_nurbs_parameter *u = NULL, *v = NULL;
    uint32_t cols, rows;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_sample(&surface->u,settings->u_subdivisions,&settings->limits,&u,&cols);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_sample(&surface->v,settings->v_subdivisions,&settings->limits,&v,&rows);
    sulfur_vec2f *triangles = NULL;
    size_t count = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = nurbs_trim_contours(contours,contour_count,ud,vd,&triangles,&count);
    const uint32_t max_indices = settings->limits.max_indices ? settings->limits.max_indices : 2000000;
    const size_t max_working = settings->limits.max_working_bytes ? settings->limits.max_working_bytes : 256U << 20;
    size_t max_corners = max_working / (sizeof(sulfur_vec2f) + sizeof(struct trim_vertex) + sizeof(sulfur_vec2d));
    if (max_corners > max_indices) max_corners = max_indices;
    struct trim_corners corners = {.limit = max_corners};
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < cols; ++i) u[i].value = (u[i].value-ud.x)/(ud.y-ud.x);
        for (uint32_t i = 0; i < rows; ++i) v[i].value = (v[i].value-vd.x)/(vd.y-vd.x);
        status = trim_subdivide(triangles,count,u,cols,v,rows,&settings->limits,&corners);
    }
    free(triangles);
    free(v);
    free(u);
    if (status == SULFUR_STATUS_SUCCESS && corners.count != 0) status = trim_build(surface,settings,&corners,ud,vd,mesh);
    free(corners.points);
    return status;
}
