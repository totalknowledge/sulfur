#include "fbx_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct fbx_vertex {
    sulfur_vec3f position;
    sulfur_vec3f normal;
    sulfur_vec3f tangent;
    sulfur_vec2f uv;
    sulfur_vec4f color;
    uint32_t point;
} fbx_vertex;

static bool fbx_corner(const ufbx_mesh *mesh, const ufbx_vertex_vec2 *uv, uint32_t index, fbx_vertex *out)
{
    if (index >= mesh->num_indices) {
        return false;
    }
    const uint32_t point = mesh->vertex_indices.data[index];
    if (point >= mesh->vertices.count) {
        return false;
    }
    out->point = point;
    out->position = fbx_vec3(mesh->vertices.data[point]);
    if (mesh->vertex_normal.exists) {
        out->normal = fbx_vec3(ufbx_get_vertex_vec3(&mesh->vertex_normal, index));
    }
    if (mesh->vertex_tangent.exists) {
        out->tangent = fbx_vec3(ufbx_get_vertex_vec3(&mesh->vertex_tangent, index));
    }
    if (uv->exists) {
        out->uv = fbx_vec2(ufbx_get_vertex_vec2(uv, index));
    }
    if (mesh->vertex_color.exists) {
        const ufbx_vec4 color = ufbx_get_vertex_vec4(&mesh->vertex_color, index);
        out->color = (sulfur_vec4f){(float)color.x, (float)color.y, (float)color.z, (float)color.w};
    }
    return fbx_finite3(out->position) && fbx_finite3(out->normal) && fbx_finite3(out->tangent) &&
        isfinite(out->uv.x) && isfinite(out->uv.y) && isfinite(out->color.x) && isfinite(out->color.y) &&
        isfinite(out->color.z) && isfinite(out->color.w);
}

static const ufbx_vertex_vec2 *fbx_section_uv(fbx_import *import, const ufbx_mesh *mesh, const ufbx_material *material)
{
    if (material == NULL || !import->config.load_textures || !import->config.load_materials) return &mesh->vertex_uv;
    const char *name = NULL;
    for (size_t i = 0U; i < material->textures.count; ++i) {
        const ufbx_texture *texture = material->textures.data[i].texture;
        if (texture == NULL || texture->uv_set.length == 0U || strcmp(texture->uv_set.data,"default") == 0) continue;
        if (name != NULL && strcmp(name,texture->uv_set.data) != 0) {
            fbx_warn(import,SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED,"material textures use conflicting UV sets");
            return &mesh->vertex_uv;
        }
        name = texture->uv_set.data;
    }
    if (name == NULL) return &mesh->vertex_uv;
    for (size_t i = 0U; i < mesh->uv_sets.count; ++i) {
        const ufbx_uv_set *candidate = &mesh->uv_sets.data[i];
        if (candidate->vertex_uv.exists && strcmp(candidate->name.data,name) == 0) return &candidate->vertex_uv;
    }
    fbx_warn(import,SULFUR_FBX_DIAGNOSTIC_RESOURCE,"material texture UV set was not found");
    return &mesh->vertex_uv;
}

static sulfur_status fbx_generate_normals(fbx_import *import, const ufbx_mesh *mesh,
    fbx_vertex *vertices, uint32_t count, const uint32_t *faces)
{
    sulfur_vec3f *positions = malloc((size_t)count * sizeof(*positions));
    uint32_t *points = malloc((size_t)count * sizeof(*points));
    if (positions == NULL || points == NULL) {
        free(positions);
        free(points);
        return fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "cannot allocate normal input");
    }
    for (uint32_t i = 0; i < count; ++i) {
        positions[i] = vertices[i].position;
        points[i] = vertices[i].point;
    }
    bool *smooth_faces = NULL;
    if (mesh->face_smoothing.count != 0U) {
        const uint32_t triangles = count / 3U;
        smooth_faces = calloc(triangles, sizeof(*smooth_faces));
        if (smooth_faces == NULL) {
            free(points);
            free(positions);
            return fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_GEOMETRY,
                "cannot allocate face smoothing flags");
        }
        for (uint32_t i = 0U; i < triangles; ++i) {
            smooth_faces[i] = faces[i] < mesh->face_smoothing.count && mesh->face_smoothing.data[faces[i]];
        }
    }
    sulfur_surface_normals result = {0};
    const sulfur_surface_normal_desc desc = {.positions = positions, .vertex_count = count,
        .position_ids = points, .face_ids = faces, .smooth = true,
        .crease_radians = mesh->face_smoothing.count != 0U ? 3.141592653589793 : 1.0471975511965976,
        .smooth_faces = smooth_faces};
    const sulfur_status status = sulfur_surface_normals_generate(&desc, &result);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            vertices[i].normal = result.normals[result.indices[i]];
        }
    } else {
        fbx_fail(import, status, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "cannot generate missing surface normals");
    }
    sulfur_surface_normals_destroy(&result);
    free(smooth_faces);
    free(points);
    free(positions);
    return status;
}

static void fbx_store_vertices(fbx_import *import, const ufbx_mesh *source, const fbx_vertex *vertices,
    size_t count, sulfur_scene_mesh *result)
{
    sulfur_vec3f *positions = fbx_alloc(import, count, sizeof(*positions));
    sulfur_vec3f *normals = fbx_alloc(import, count, sizeof(*normals));
    sulfur_vec3f *tangents = fbx_alloc(import, source->vertex_tangent.exists ? count : 0U, sizeof(*tangents));
    sulfur_vec2f *uvs = fbx_alloc(import, source->vertex_uv.exists ? count : 0U, sizeof(*uvs));
    sulfur_vec4f *colors = fbx_alloc(import, source->vertex_color.exists ? count : 0U, sizeof(*colors));
    uint32_t *points = fbx_alloc(import, count, sizeof(*points));
    if (import->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        positions[i] = vertices[i].position;
        normals[i] = vertices[i].normal;
        points[i] = vertices[i].point;
        if (tangents != NULL) tangents[i] = vertices[i].tangent;
        if (uvs != NULL) uvs[i] = vertices[i].uv;
        if (colors != NULL) colors[i] = vertices[i].color;
    }
    result->geometry.positions = positions;
    result->geometry.normals = normals;
    result->geometry.texcoords = uvs;
    result->geometry.colors = colors;
    result->geometry.vertex_count = (uint32_t)count;
    result->tangents = tangents;
    result->control_points = points;
    const sulfur_status status = sulfur_mesh_bounds_f32(positions, (uint32_t)count, &result->geometry.bounds);
    if (status != SULFUR_STATUS_SUCCESS) {
        fbx_fail(import, status, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid mesh bounds");
    }
}

sulfur_status fbx_convert_mesh(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result)
{
    result->name = fbx_string(import, mesh->name);
    if (mesh->num_triangles == 0U || import->status != SULFUR_STATUS_SUCCESS) {
        return import->status;
    }
    const sulfur_fbx_config *config = &import->config;
    const size_t scratch_per_corner = sizeof(fbx_vertex) + sizeof(uint32_t) + sizeof(sulfur_vec3f);
    if (mesh->num_triangles > (config->max_indices - import->indices) / 3U ||
        mesh->num_vertices > config->max_vertices || mesh->material_parts.count > (size_t)config->max_materials + 1U ||
        mesh->max_face_triangles > config->max_polygon_vertices ||
        mesh->num_triangles > config->max_parser_bytes / scratch_per_corner / 3U) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "geometry limits exceeded");
    }
    const size_t capacity = 3U * mesh->num_triangles;
    sulfur_mesh_section *sections = fbx_alloc(import, mesh->material_parts.count, sizeof(*sections));
    uint32_t *slots = fbx_alloc(import, mesh->material_parts.count, sizeof(*slots));
    uint32_t *indices = fbx_alloc(import, capacity, sizeof(*indices));
    if (import->status != SULFUR_STATUS_SUCCESS) {
        return import->status;
    }
    fbx_vertex *corners = calloc(capacity, sizeof(*corners));
    uint32_t *faces = mesh->vertex_normal.exists ? NULL : malloc(mesh->num_triangles * sizeof(*faces));
    const size_t face_capacity = 3U * mesh->max_face_triangles;
    uint32_t *triangle = malloc(face_capacity * sizeof(*triangle));
    if (corners == NULL || triangle == NULL || (!mesh->vertex_normal.exists && faces == NULL)) {
        fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "cannot allocate triangle input");
    }
    size_t count = 0U;
    size_t section_count = 0U;
    for (size_t i = 0; i < mesh->material_parts.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_mesh_part *part = &mesh->material_parts.data[i];
        const ufbx_material *material = i < mesh->materials.count ? mesh->materials.data[i] : NULL;
        const ufbx_vertex_vec2 *uv = fbx_section_uv(import,mesh,material);
        const size_t first = count;
        for (size_t j = 0; j < part->face_indices.count && import->status == SULFUR_STATUS_SUCCESS; ++j) {
            const uint32_t face_index = part->face_indices.data[j];
            const ufbx_face face = mesh->faces.data[face_index];
            if (face.num_indices < 3U || (mesh->face_hole.count != 0U && mesh->face_hole.data[face_index])) {
                continue;
            }
            if (face.num_indices > config->max_polygon_vertices) {
                fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "polygon vertex limit exceeded");
                break;
            }
            const double start = config->profile != NULL ? fbx_time() : 0.;
            const size_t n = ufbx_triangulate_face(triangle, face_capacity, mesh, face);
            if (config->profile != NULL) config->profile->triangulate_seconds += fbx_time() - start;
            if (n == 0U || n > (capacity - count) / 3U) {
                fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid polygon triangulation");
                break;
            }
            for (size_t k = 0; k < n * 3U; ++k) {
                if (!fbx_corner(mesh, uv, triangle[k], &corners[count])) {
                    fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid polygon corner");
                    break;
                }
                if (faces != NULL && k % 3U == 0U) faces[count / 3U] = face_index;
                ++count;
            }
        }
        if (count != first) {
            const uint32_t id = result->geometry.materials != NULL && material != NULL ? material->typed_id : UINT32_MAX;
            slots[section_count] = (uint32_t)i;
            sections[section_count++] = (sulfur_mesh_section){.object = result->name,
                .group = id != UINT32_MAX ? result->geometry.materials[id].name : result->name,
                .topology = SULFUR_MESH_TRIANGLES, .first_index = (uint32_t)first,
                .index_count = (uint32_t)(count - first), .material = id};
        }
    }
    if (import->status == SULFUR_STATUS_SUCCESS && count != 0U && faces != NULL) {
        fbx_generate_normals(import, mesh, corners, (uint32_t)count, faces);
    }
    if (import->status == SULFUR_STATUS_SUCCESS && count != 0U) {
        const ufbx_vertex_stream stream = {corners, count, sizeof(*corners)};
        const ufbx_allocator_opts memory = {.memory_limit = config->max_parser_bytes / 2U,
            .allocation_limit = config->max_parser_allocations};
        ufbx_error error;
        const double start = config->profile != NULL ? fbx_time() : 0.;
        const size_t unique = ufbx_generate_indices(&stream, 1, indices, count, &memory, &error);
        if (config->profile != NULL) config->profile->deduplicate_seconds += fbx_time() - start;
        if (unique == 0U) {
            fbx_ufbx_error(import, &error, SULFUR_FBX_DIAGNOSTIC_GEOMETRY);
        } else if (unique > config->max_vertices - import->vertices) {
            fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "mesh vertex limit exceeded");
        } else {
            result->geometry.indices = indices;
            result->geometry.index_count = (uint32_t)count;
            result->geometry.sections = sections;
            result->geometry.section_count = (uint32_t)section_count;
            result->material_slots = slots;
            fbx_store_vertices(import, mesh, corners, unique, result);
            import->vertices += unique;
            import->indices += count;
        }
    }
    free(triangle);
    free(faces);
    free(corners);
    return import->status;
}
