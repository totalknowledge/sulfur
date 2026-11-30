#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/model.h>

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_model {
    sulfur_fbx *fbx;
    sulfur_obj *obj;
    sulfur_scene_asset scene;
    sulfur_scene_node node;
    sulfur_scene_mesh mesh;
};

static sulfur_model_format identify(const void *data, size_t size, const char *path)
{
    const char *bytes = data;
    static const char binary[] = "Kaydara FBX Binary  \0\x1a";
    if (size >= sizeof(binary) && memcmp(bytes, binary, sizeof(binary)) == 0) return SULFUR_MODEL_FBX;
    const char *const fields[] = {"FBXHeaderExtension:", "FBXVersion:", "; FBX "};
    for (size_t i = 0U; i < size; ++i) {
        for (size_t j = 0U; j < sizeof(fields) / sizeof(fields[0]); ++j) {
            const size_t length = strlen(fields[j]);
            if (length <= size - i && memcmp(bytes + i, fields[j], length) == 0) return SULFUR_MODEL_FBX;
        }
    }
    const char *suffix = path != NULL ? strrchr(path, '.') : NULL;
    if (suffix != NULL && (strcmp(suffix, ".fbx") == 0 || strcmp(suffix, ".FBX") == 0)) return SULFUR_MODEL_FBX;
    return SULFUR_MODEL_OBJ;
}

static sulfur_status resolve_obj(const char *path, size_t max_bytes, void *user, sulfur_obj_resource *out)
{
    const sulfur_model_config *config = user;
    sulfur_asset_resource resource = {0};
    const sulfur_status status = config->resolve(path, max_bytes, config->resolve_user, &resource);
    *out = (sulfur_obj_resource){resource.data, resource.size, resource.release, resource.user};
    return status;
}

static sulfur_status load(const void *data, size_t size, const char *name, bool file, sulfur_model_format format,
    const sulfur_model_config *config, sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (format != SULFUR_MODEL_OBJ && format != SULFUR_MODEL_FBX) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (diagnostic != NULL) *diagnostic = (sulfur_model_diagnostic){.format = format};
    sulfur_model *model = calloc(1, sizeof(*model));
    if (model == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status;
    if (format == SULFUR_MODEL_FBX) {
        sulfur_fbx_config opts;
        if (config == NULL || config->fbx == NULL) sulfur_fbx_config_default(&opts);
        else opts = *config->fbx;
        if (config != NULL && config->resolve != NULL) {
            opts.resolve = config->resolve;
            opts.resolve_user = config->resolve_user;
        }
        sulfur_fbx_diagnostic *details = diagnostic != NULL ? &diagnostic->fbx : NULL;
        status = file ? sulfur_fbx_load_file(name, &opts, details, &model->fbx) :
            sulfur_fbx_load_memory(data, size, name, &opts, details, &model->fbx);
    } else {
        sulfur_obj_config opts;
        if (config == NULL || config->obj == NULL) sulfur_obj_config_default(&opts);
        else opts = *config->obj;
        if (config != NULL && config->resolve != NULL) {
            opts.resolve = resolve_obj;
            opts.resolve_user = (void *)config;
        }
        sulfur_obj_diagnostic *details = diagnostic != NULL ? &diagnostic->obj : NULL;
        status = file ? sulfur_obj_load_file(name, &opts, details, &model->obj) :
            sulfur_obj_load_memory(data, size, name, &opts, details, &model->obj);
        if (status == SULFUR_STATUS_SUCCESS) {
            model->mesh = (sulfur_scene_mesh){.name = "Mesh", .geometry = *sulfur_obj_get_mesh(model->obj)};
            const sulfur_mat4f identity = sulfur_mat4f_identity();
            model->node = (sulfur_scene_node){.name = "Mesh", .parent = UINT32_MAX, .camera = UINT32_MAX,
                .light = UINT32_MAX, .visible = true, .local = identity, .geometry_to_node = identity,
                .rest = {.rotation = {0,0,0,1}, .scale = {1,1,1}}};
            model->scene = (sulfur_scene_asset){.nodes = &model->node, .node_count = 1,
                .meshes = &model->mesh, .mesh_count = 1};
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) *out = model;
    else sulfur_model_destroy(model);
    return status;
}

sulfur_status sulfur_model_load_file(const char *path, const sulfur_model_config *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (path == NULL || *path == '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_model_format format = config != NULL ? config->format : SULFUR_MODEL_AUTO;
    if (format == SULFUR_MODEL_AUTO) {
        const int fd = open(path,O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return SULFUR_STATUS_TRANSFER_FAILED;
        struct stat info;
        char prefix[4096];
        ssize_t count = -1;
        if (fstat(fd,&info) == 0 && S_ISREG(info.st_mode)) {
            do {
                count = read(fd,prefix,sizeof(prefix));
            } while (count < 0 && errno == EINTR);
        }
        close(fd);
        if (count <= 0) return SULFUR_STATUS_TRANSFER_FAILED;
        format = identify(prefix,(size_t)count,path);
    }
    return load(NULL, 0U, path, true, format, config, diagnostic, out);
}

sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *name, const sulfur_model_config *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (data == NULL || size == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_model_format format = config != NULL ? config->format : SULFUR_MODEL_AUTO;
    if (format == SULFUR_MODEL_AUTO) format = identify(data, size < 4096U ? size : 4096U, name);
    return load(data, size, name, false, format, config, diagnostic, out);
}

const sulfur_scene_asset *sulfur_model_get_scene(const sulfur_model *model)
{
    return model == NULL ? NULL : model->fbx != NULL ? sulfur_fbx_get_scene(model->fbx) : &model->scene;
}

void sulfur_model_destroy(sulfur_model *model)
{
    if (model != NULL) {
        sulfur_fbx_destroy(model->fbx);
        sulfur_obj_destroy(model->obj);
        free(model);
    }
}

static const double mesh_pi = 3.14159265358979323846;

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
    if (mesh == NULL) return;
    free(mesh->positions);
    free(mesh->normals);
    free(mesh->texcoords);
    free(mesh->colors);
    free(mesh->tangents);
    free(mesh->indices);
    free(mesh->sections);
    free(mesh);
}

sulfur_status sulfur_primitive_mesh_update_bounds(sulfur_primitive_mesh *mesh)
{
    return mesh != NULL ? sulfur_mesh_bounds_f32(mesh->positions, mesh->asset.vertex_count, &mesh->asset.bounds) :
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
    if (mesh == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    mesh->positions = calloc(size.vertices, sizeof(*mesh->positions));
    mesh->normals = calloc(size.vertices, sizeof(*mesh->normals));
    mesh->texcoords = calloc(size.vertices, sizeof(*mesh->texcoords));
    mesh->indices = calloc(size.indices, sizeof(*mesh->indices));
    mesh->sections = calloc(size.sections, sizeof(*mesh->sections));
    if (options != NULL && options->vertex_colors) mesh->colors = calloc(size.vertices, sizeof(*mesh->colors));
    if (options != NULL && options->tangents) mesh->tangents = calloc(size.vertices, sizeof(*mesh->tangents));
    if (mesh->positions == NULL || mesh->normals == NULL || mesh->texcoords == NULL ||
        mesh->indices == NULL || mesh->sections == NULL ||
        (options != NULL && ((options->vertex_colors && mesh->colors == NULL) || (options->tangents && mesh->tangents == NULL)))) {
        sulfur_primitive_mesh_destroy(mesh);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (mesh->colors != NULL) {
        for (uint32_t i = 0U; i < size.vertices; ++i) mesh->colors[i] = options->color;
    }
    mesh->asset = (sulfur_mesh_asset){.positions = mesh->positions, .normals = mesh->normals,
        .texcoords = mesh->texcoords, .colors = mesh->colors, .indices = mesh->indices, .sections = mesh->sections};
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}

static void primitive_vertex(sulfur_primitive_mesh *mesh, sulfur_vec3f position, sulfur_vec3f normal, sulfur_vec2f uv)
{
    const uint32_t index = mesh->asset.vertex_count++;
    mesh->positions[index] = position;
    mesh->normals[index] = normal;
    mesh->texcoords[index] = uv;
}

static void primitive_triangle(sulfur_primitive_mesh *mesh, uint32_t a, uint32_t b, uint32_t c, bool reverse)
{
    uint32_t *next = mesh->indices + mesh->asset.index_count;
    next[0] = a;
    next[1] = reverse ? c : b;
    next[2] = reverse ? b : c;
    mesh->asset.index_count += 3U;
}

static void primitive_section(sulfur_primitive_mesh *mesh, uint32_t first, const char *name)
{
    mesh->sections[mesh->asset.section_count++] = (sulfur_mesh_section){.group = name, .topology = SULFUR_MESH_TRIANGLES,
        .first_index = first, .index_count = mesh->asset.index_count - first, .material = UINT32_MAX};
}

static void primitive_grid_triangles(sulfur_primitive_mesh *mesh, uint32_t first, uint32_t columns, uint32_t rows,
    bool reverse, bool first_pole, bool last_pole, sulfur_elevation_diagonal diagonal, const char *name)
{
    const uint32_t start = mesh->asset.index_count;
    for (uint32_t row = 0U; row < rows; ++row) {
        for (uint32_t column = 0U; column < columns; ++column) {
            const uint32_t a = first + row * (columns + 1U) + column;
            const uint32_t b = a + 1U, c = a + columns + 1U, d = c + 1U;
            const bool alternate = diagonal == SULFUR_ELEVATION_DIAGONAL_BACKWARD ||
                (diagonal == SULFUR_ELEVATION_DIAGONAL_ALTERNATING && ((row ^ column) & 1U) != 0U);
            if (alternate) {
                primitive_triangle(mesh, a,b,d,reverse);
                primitive_triangle(mesh, a,d,c,reverse);
            } else {
                if (!first_pole || row != 0U) primitive_triangle(mesh, a,b,c,reverse);
                if (!last_pole || row + 1U != rows) primitive_triangle(mesh, c,b,d,reverse);
            }
        }
    }
    primitive_section(mesh, start, name);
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
    struct tangent_accumulation *sums = calloc(mesh->asset.vertex_count, sizeof(*sums));
    if (sums == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0U; i < mesh->asset.index_count; i += 3U) {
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
    for (uint32_t i = 0U; i < mesh->asset.vertex_count; ++i) {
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
    sulfur_vec3f normal, float width, float height, uint32_t columns, uint32_t rows, const char *name)
{
    const uint32_t first = mesh->asset.vertex_count;
    for (uint32_t row = 0U; row <= rows; ++row) {
        const float v = (float)row / rows;
        for (uint32_t column = 0U; column <= columns; ++column) {
            const float u = (float)column / columns;
            const sulfur_vec3f p = sulfur_vec3f_add(origin, sulfur_vec3f_add(sulfur_vec3f_scale(right, (u-.5f)*width),
                sulfur_vec3f_scale(up, (v-.5f)*height)));
            primitive_vertex(mesh, p, normal, (sulfur_vec2f){u,v});
        }
    }
    primitive_grid_triangles(mesh, first, columns, rows, false, false, false, SULFUR_ELEVATION_DIAGONAL_FORWARD, name);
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
    const char *names[] = {"+X","-X","+Y","-Y","+Z","-Z"};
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
            segments[horizontal[i]],segments[vertical[i]],names[i]);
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
            face == 0U ? "Front" : "Back");
    }
    return finish_primitive(mesh);
}

static sulfur_vec2f primitive_circle(double angle)
{
    return (sulfur_vec2f){(float)cos(angle), (float)-sin(angle)};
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
    uint32_t rings, uint32_t columns, double start, double span, bool closed, const char *name)
{
    const uint32_t first = mesh->asset.vertex_count;
    for (uint32_t row = 0U; row <= rings; ++row) {
        const double f = (double)row / rings;
        const float r = (float)((1.0-f)*outer + f*inner);
        primitive_ring(mesh, columns, start, span, closed, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){0,bottom ? -1.f : 1.f,0}, y, 0.f, true, outer);
    }
    primitive_grid_triangles(mesh, first, columns, rings, bottom, false, inner == 0.f,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, name);
}

sulfur_status sulfur_primitive_disk(const sulfur_primitive_disk_desc *desc,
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
    if (!isfinite(span) || span < 1e-7 || span > 2.0 * mesh_pi + 1e-6) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool closed = span >= 2.0 * mesh_pi - 1e-6;
    struct primitive_size size = {0};
    add_grid_size(&size, desc->angular_segments, desc->radial_segments, false, desc->inner_radius == 0.f);
    sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    primitive_disk_surface(*mesh, desc->inner_radius, desc->outer_radius, 0.f, false, desc->radial_segments,
        desc->angular_segments, remainder(desc->start_angle, 2.0 * mesh_pi), closed ? 2.0 * mesh_pi : span, closed, "Disk");
    return finish_primitive(mesh);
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
            primitive_ring(*mesh, columns, 0.0, 2.0*mesh_pi, true, (sulfur_vec3f){radius,0,radius},
                (sulfur_vec3f){1,slope,1}, (float)((t-.5)*desc->height), (float)t, false, 0.f);
        }
        primitive_grid_triangles(*mesh, 0U, columns, rows, false, desc->bottom_radius == 0.f, desc->top_radius == 0.f,
            SULFUR_ELEVATION_DIAGONAL_FORWARD, "Side");
    }
    if (top) primitive_disk_surface(*mesh, 0, desc->top_radius, .5f*desc->height, false, 1U, columns, 0, 2*mesh_pi, true, "Top");
    if (bottom) primitive_disk_surface(*mesh, 0, desc->bottom_radius, -.5f*desc->height, true, 1U, columns, 0, 2*mesh_pi, true, "Bottom");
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
    if (!primitive_dimension(radii.x) || !primitive_dimension(radii.y) || !primitive_dimension(radii.z) ||
        !primitive_segments(longitude,3U) || !primitive_segments(latitude,2U)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct primitive_size size = {0};
    add_grid_size(&size, longitude, latitude, true, true);
    const sulfur_status status = allocate_primitive(size, options, mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t row = 0U; row <= latitude; ++row) {
        const double v = (double)row / latitude;
        const double angle = (v - .5) * mesh_pi;
        const float c = row == 0U || row == latitude ? 0.f : (float)cos(angle), s = (float)sin(angle);
        primitive_ring(*mesh, longitude, 0, 2*mesh_pi, true, (sulfur_vec3f){radii.x*c,0,radii.z*c},
            (sulfur_vec3f){c/radii.x,s/radii.y,c/radii.z}, radii.y*s, (float)v, false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, longitude, latitude, false, true, true, SULFUR_ELEVATION_DIAGONAL_FORWARD, "Surface");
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
        const double angle = row == minor_segments ? 0.0 : 2.0 * mesh_pi * row / minor_segments;
        const float c = (float)cos(angle), s = (float)sin(angle);
        const float r = major_radius + minor_radius*c;
        primitive_ring(*mesh, major_segments, 0, 2*mesh_pi, true, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){c,s,c}, minor_radius*s, v, false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, major_segments, minor_segments, false, false, false,
        SULFUR_ELEVATION_DIAGONAL_FORWARD, "Surface");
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
    const double arc_length = radius * mesh_pi;
    for (uint32_t row = 0U; row <= rows; ++row) {
        const bool upper = row > hemisphere_segments;
        const uint32_t hemisphere_row = upper ? row - (rows - hemisphere_segments) : row;
        const double fraction = (double)hemisphere_row / hemisphere_segments;
        const double angle = (fraction - (upper ? 0.0 : 1.0)) * mesh_pi * .5;
        const float c = row == 0U || row == rows ? 0.f : (float)cos(angle), s = (float)sin(angle);
        const float r = c * radius;
        const float y = radius*s + (upper ? .5f : -.5f)*cylinder_height;
        const double length = .5 * arc_length * fraction + (upper ? .5 * arc_length + cylinder_height : 0.0);
        primitive_ring(*mesh, radial_segments, 0, 2*mesh_pi, true, (sulfur_vec3f){r,0,r},
            (sulfur_vec3f){c,s,c}, y, (float)(length / (arc_length+cylinder_height)), false, 0.f);
    }
    primitive_grid_triangles(*mesh, 0U, radial_segments, rows, false, true, true, SULFUR_ELEVATION_DIAGONAL_FORWARD, "Surface");
    return finish_primitive(mesh);
}

sulfur_status sulfur_primitive_elevation_grid(const sulfur_primitive_elevation_desc *desc,
    const sulfur_primitive_options *options, sulfur_primitive_mesh **mesh)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mesh = NULL;
    if (desc == NULL || desc->samples == NULL || !primitive_dimension(desc->spacing_x) ||
        !primitive_dimension(desc->spacing_z) || !isfinite(desc->height_scale) ||
        !primitive_segments(desc->columns,2U) || !primitive_segments(desc->rows,2U) ||
        desc->diagonal < SULFUR_ELEVATION_DIAGONAL_FORWARD || desc->diagonal > SULFUR_ELEVATION_DIAGONAL_ALTERNATING) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t count = (uint64_t)desc->columns * desc->rows;
    if (count != desc->sample_count || (desc->colors != NULL ? count != desc->color_count : desc->color_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t columns = desc->columns - 1U, rows = desc->rows - 1U;
    struct primitive_size size = {0};
    add_grid_size(&size, columns, rows, false, false);
    sulfur_primitive_mesh *grid = NULL;
    sulfur_status status = allocate_primitive(size, NULL, &grid);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t j = 0U; j < desc->rows && status == SULFUR_STATUS_SUCCESS; ++j) {
        for (uint32_t i = 0U; i < desc->columns; ++i) {
            const uint32_t index = j * desc->columns + i;
            const float height = desc->samples[index] * desc->height_scale;
            if (!isfinite(height) || (desc->colors != NULL && !primitive_color(desc->colors[index]))) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            const sulfur_vec3f p = {(float)((i - .5 * columns) * desc->spacing_x),height,
                (float)((.5 * rows - j) * desc->spacing_z)};
            primitive_vertex(grid, p, (sulfur_vec3f){0}, (sulfur_vec2f){(float)i/columns,(float)j/rows});
        }
    }
    sulfur_surface_normals normals = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        primitive_grid_triangles(grid, 0U, columns, rows, false, false, false, desc->diagonal, "Elevation");
        const sulfur_surface_normal_desc surface = {.positions = grid->positions, .vertex_count = grid->asset.vertex_count,
            .indices = grid->indices, .index_count = grid->asset.index_count,
            .smooth = !desc->flat_normals, .crease_radians = mesh_pi};
        status = sulfur_surface_normals_generate(&surface, &normals);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct primitive_size output = {normals.vertex_count,normals.index_count,1U};
        sulfur_primitive_options chosen = options != NULL ? *options : (sulfur_primitive_options){0};
        if (desc->colors != NULL) {
            chosen.vertex_colors = true;
            chosen.color = (sulfur_vec4f){1,1,1,1};
        }
        status = allocate_primitive(output, &chosen, mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh *result = *mesh;
        for (uint32_t i = 0U; i < normals.vertex_count; ++i) {
            const uint32_t source = normals.source_vertices[i];
            primitive_vertex(result, grid->positions[source], normals.normals[i], grid->texcoords[source]);
            if (desc->colors != NULL) result->colors[i] = desc->colors[source];
        }
        memcpy(result->indices, normals.indices, normals.index_count * sizeof(*normals.indices));
        result->asset.index_count = normals.index_count;
        primitive_section(result, 0U, "Elevation");
        status = finish_primitive(mesh);
    }
    sulfur_surface_normals_destroy(&normals);
    sulfur_primitive_mesh_destroy(grid);
    return status;
}
