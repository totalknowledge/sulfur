#include "fbx_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct fbx_vertex {
    sulfur_vec3f position;
    sulfur_vec3f normal;
    sulfur_vec4f tangent;
    sulfur_vec2f uv;
    sulfur_vec4f color;
    sulfur_mesh_vertex_source source;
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
    out->source = (sulfur_mesh_vertex_source){point, point, UINT32_MAX, UINT32_MAX, 0};
    out->position = fbx_vec3(mesh->vertices.data[point]);
    if (mesh->vertex_normal.exists) {
        out->normal = fbx_vec3(ufbx_get_vertex_vec3(&mesh->vertex_normal, index));
    }
    if (mesh->vertex_tangent.exists) {
        const sulfur_vec3f tangent = fbx_vec3(ufbx_get_vertex_vec3(&mesh->vertex_tangent, index));
        const float sign = mesh->vertex_bitangent.exists && mesh->vertex_normal.exists &&
            sulfur_vec3f_dot(sulfur_vec3f_cross(out->normal, tangent),
                fbx_vec3(ufbx_get_vertex_vec3(&mesh->vertex_bitangent, index))) < 0.f ? -1.f : 1.f;
        out->tangent = (sulfur_vec4f){tangent.x, tangent.y, tangent.z, sign};
    }
    if (uv->exists) {
        out->uv = fbx_vec2(ufbx_get_vertex_vec2(uv, index));
    }
    if (mesh->vertex_color.exists) {
        const ufbx_vec4 color = ufbx_get_vertex_vec4(&mesh->vertex_color, index);
        out->color = (sulfur_vec4f){(float)color.x, (float)color.y, (float)color.z, (float)color.w};
    }
    return fbx_finite3(out->position) && fbx_finite3(out->normal) && fbx_finite3((sulfur_vec3f){out->tangent.x, out->tangent.y, out->tangent.z}) &&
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

sulfur_status fbx_convert_mesh(fbx_import *import, const ufbx_mesh *mesh, sulfur_scene_mesh *result)
{
    result->name = fbx_string(import, mesh->name);
    if (mesh->num_triangles == 0U || import->status != SULFUR_STATUS_SUCCESS) {
        return import->status;
    }
    const sulfur_fbx_config *config = &import->config;
    const size_t scratch_width = sizeof(fbx_vertex) + sizeof(sulfur_mesh_vertex_source);
    if (mesh->num_triangles > (config->max_indices - import->indices) / 3U ||
        mesh->num_vertices > config->max_vertices || mesh->material_parts.count > (size_t)config->max_materials + 1U ||
        mesh->max_face_triangles > config->max_polygon_vertices || mesh->num_indices > UINT32_MAX ||
        mesh->num_faces > UINT32_MAX || mesh->num_indices > config->max_parser_bytes / scratch_width ||
        mesh->num_faces > (config->max_parser_bytes - mesh->num_indices * scratch_width) / (2U * sizeof(uint32_t))) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "geometry limits exceeded");
    }
    size_t scratch = mesh->num_indices * scratch_width + mesh->num_faces * (2U * sizeof(uint32_t));
    if (mesh->uv_sets.count >= UINT32_MAX ||
        mesh->uv_sets.count > (config->max_parser_bytes - scratch) / sizeof(sulfur_mesh_input_attribute_set)) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "UV set limit exceeded");
    }
    scratch += mesh->uv_sets.count * sizeof(sulfur_mesh_input_attribute_set);
    for (size_t i = 0; i < mesh->uv_sets.count; ++i) {
        const ufbx_vertex_vec2 *uv = &mesh->uv_sets.data[i].vertex_uv;
        if (!uv->exists) {
            continue;
        }
        if (mesh->num_indices > (config->max_parser_bytes - scratch) / sizeof(uint32_t)) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "UV index limit exceeded");
        }
        scratch += mesh->num_indices * sizeof(uint32_t);
        if (uv->values.count > UINT32_MAX ||
            uv->values.count > (config->max_parser_bytes - scratch) / sizeof(sulfur_vec2f)) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "UV value limit exceeded");
        }
        scratch += uv->values.count * sizeof(sulfur_vec2f);
    }
    const size_t remaining = config->max_retained_bytes - import->asset->bytes;
    if (scratch >= config->max_parser_bytes || remaining == 0U ||
        import->vertices >= config->max_vertices || import->indices >= config->max_indices) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "geometry limits exceeded");
    }
    fbx_vertex *corners = calloc(mesh->num_indices, sizeof(*corners));
    sulfur_mesh_vertex_source *sources = malloc(mesh->num_indices * sizeof(*sources));
    uint32_t *sizes = malloc(mesh->num_faces * sizeof(*sizes));
    uint32_t *smoothing = malloc(mesh->num_faces * sizeof(*smoothing));
    sulfur_mesh_builder *builder = NULL;
    const sulfur_mesh_build_options options = {.limits = {
        .max_source_vertices = (uint32_t)mesh->num_indices,
        .max_vertices = (uint32_t)(config->max_vertices - import->vertices),
        .max_indices = (uint32_t)(config->max_indices - import->indices),
        .max_polygon_size = config->max_polygon_vertices,
        .max_temporary_bytes = config->max_parser_bytes - scratch, .max_retained_bytes = remaining},
        .normals = mesh->vertex_normal.exists ? SULFUR_MESH_NORMAL_KEEP : SULFUR_MESH_NORMAL_MISSING_SMOOTH,
        .crease_radians = mesh->face_smoothing.count != 0U ? 3.141592653589793 : 1.0471975511965976,
        .polygon_planarity = 1.0};
    sulfur_status status = corners != NULL && sources != NULL && sizes != NULL && smoothing != NULL ?
        sulfur_mesh_builder_create(&options, NULL, 0, NULL, 0, &builder) : SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_mesh_input_attribute_set *sets = mesh->uv_sets.count != 0 ? calloc(mesh->uv_sets.count, sizeof(*sets)) : NULL;
    if (mesh->uv_sets.count != 0 && sets == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t set_count = 0;
    for (size_t i = 0; i < mesh->uv_sets.count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_uv_set *set = &mesh->uv_sets.data[i];
        const ufbx_vertex_vec2 *uv = &set->vertex_uv;
        if (!uv->exists) {
            continue;
        }
        sulfur_vec2f *values = malloc(uv->values.count * sizeof(*values));
        uint32_t *indices = malloc(mesh->num_indices * sizeof(*indices));
        if (values == NULL || indices == NULL) {
            free(values);
            free(indices);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        for (size_t j = 0; j < uv->values.count; ++j) {
            values[j] = fbx_vec2(uv->values.data[j]);
        }
        sets[set_count++] = (sulfur_mesh_input_attribute_set){.kind = SULFUR_MESH_TEXCOORD, .set = (uint32_t)i + 1,
            .name = set->name.data, .attribute = {.data = values, .byte_count = uv->values.count * sizeof(*values),
                .count = (uint32_t)uv->values.count, .rate = SULFUR_MESH_ATTRIBUTE_CORNER, .indices = indices}};
    }
    const sulfur_mesh_asset metadata = result->geometry;
    uint32_t section_count = 0;
    for (size_t i = 0; i < mesh->material_parts.count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_mesh_part *part = &mesh->material_parts.data[i];
        const ufbx_material *material = i < mesh->materials.count ? mesh->materials.data[i] : NULL;
        const ufbx_vertex_vec2 *uv = fbx_section_uv(import, mesh, material);
        uint32_t corner_count = 0, face_count = 0;
        for (size_t j = 0; j < part->face_indices.count && status == SULFUR_STATUS_SUCCESS; ++j) {
            const uint32_t face_index = part->face_indices.data[j];
            const ufbx_face face = mesh->faces.data[face_index];
            if (face.num_indices < 3U || (mesh->face_hole.count != 0U && mesh->face_hole.data[face_index])) {
                continue;
            }
            if (face.num_indices > config->max_polygon_vertices) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            sizes[face_count] = face.num_indices;
            smoothing[face_count++] = mesh->face_smoothing.count == 0U ||
                (face_index < mesh->face_smoothing.count && mesh->face_smoothing.data[face_index]);
            for (uint32_t k = 0; k < face.num_indices; ++k) {
                fbx_vertex *corner = &corners[corner_count];
                *corner = (fbx_vertex){0};
                if (!fbx_corner(mesh, uv, face.index_begin + k, corner)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
                for (uint32_t set = 0; set < set_count; ++set) {
                    const ufbx_vertex_vec2 *source = &mesh->uv_sets.data[sets[set].set - 1].vertex_uv;
                    ((uint32_t *)sets[set].attribute.indices)[corner_count] = source->indices.data[face.index_begin + k];
                }
                sources[corner_count++] = corner->source;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS || corner_count == 0) {
            continue;
        }
        const uint32_t id = metadata.materials != NULL && material != NULL ? material->typed_id : UINT32_MAX;
        const sulfur_mesh_attribute position = {.data = corners, .byte_count = corner_count * sizeof(*corners),
            .stride = sizeof(*corners), .count = corner_count, .rate = SULFUR_MESH_ATTRIBUTE_VERTEX};
        sulfur_mesh_batch batch = {.positions = position, .corner_count = corner_count,
            .polygon_sizes = sizes, .polygon_count = face_count, .smoothing_groups = smoothing, .face_count = face_count,
            .position_sources = sources, .position_source_count = corner_count, .topology = SULFUR_MESH_INPUT_POLYGONS,
            .object = result->name, .group = id == UINT32_MAX ? result->name : metadata.materials[id].name,
            .material = UINT32_MAX, .section_identity = (uint32_t)i};
        if (mesh->vertex_normal.exists) {
            batch.normals = position;
            batch.normals.offset = offsetof(fbx_vertex, normal);
        }
        if (mesh->vertex_tangent.exists) {
            batch.tangents = position;
            batch.tangents.offset = offsetof(fbx_vertex, tangent);
        }
        if (uv->exists) {
            batch.texcoords = position;
            batch.texcoords.offset = offsetof(fbx_vertex, uv);
        }
        if (mesh->vertex_color.exists) {
            batch.colors = position;
            batch.colors.offset = offsetof(fbx_vertex, color);
        }
        for (uint32_t set = 0; set < set_count; ++set) {
            sets[set].attribute.index_count = corner_count;
        }
        batch.attribute_sets = sets;
        batch.attribute_set_count = set_count;
        const double start = config->profile != NULL ? fbx_time() : 0.;
        status = sulfur_mesh_builder_append(builder, &batch);
        if (config->profile != NULL) {
            config->profile->triangulate_seconds += fbx_time() - start;
        }
        ++section_count;
    }
    for (uint32_t set = 0; set < set_count; ++set) {
        free((void *)sets[set].attribute.indices);
        free((void *)sets[set].attribute.data);
    }
    free(sets);
    free(smoothing);
    free(sizes);
    free(sources);
    free(corners);
    sulfur_mesh *owned = NULL;
    if (status == SULFUR_STATUS_SUCCESS && section_count != 0U) {
        const double start = config->profile != NULL ? fbx_time() : 0.;
        status = sulfur_mesh_builder_finish(builder, &owned);
        if (config->profile != NULL && !mesh->vertex_normal.exists) {
            config->profile->deduplicate_seconds += fbx_time() - start;
        }
    }
    sulfur_mesh_builder_destroy(builder);
    if (status != SULFUR_STATUS_SUCCESS) {
        return fbx_fail(import, status, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "cannot construct mesh");
    }
    if (owned == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mesh_memory memory;
    sulfur_mesh_mappings mappings;
    sulfur_mesh_edit edit;
    sulfur_mesh_get_memory(owned, &memory);
    sulfur_mesh_get_mappings(owned, &mappings);
    sulfur_mesh_get_edit(owned, &edit);
    import->asset->meshes[mesh->typed_id] = owned;
    import->asset->bytes += memory.retained_bytes;
    const sulfur_mesh_asset *geometry = sulfur_mesh_view(owned);
    sulfur_mesh_mappings *source_mappings = fbx_alloc(import, 1, sizeof(*source_mappings));
    uint32_t *slots = fbx_alloc(import, geometry->section_count, sizeof(*slots));
    uint32_t *points = fbx_alloc(import, geometry->vertex_count, sizeof(*points));
    sulfur_vec3f *tangents = fbx_alloc(import, geometry->tangents != NULL ? geometry->vertex_count : 0U, sizeof(*tangents));
    if (import->status != SULFUR_STATUS_SUCCESS) {
        return import->status;
    }
    for (uint32_t i = 0; i < geometry->section_count; ++i) {
        const uint32_t slot = mappings.section_identities[i];
        slots[i] = slot;
        if (metadata.materials != NULL && slot < mesh->materials.count) {
            edit.sections[i].material = mesh->materials.data[slot]->typed_id;
        }
    }
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        points[i] = mappings.vertices[i].control_point;
        if (tangents != NULL) {
            const sulfur_vec4f t = geometry->tangents[i];
            tangents[i] = (sulfur_vec3f){t.x, t.y, t.z};
        }
    }
    result->geometry = *geometry;
    result->geometry.materials = metadata.materials;
    result->geometry.material_count = metadata.material_count;
    result->geometry.images = metadata.images;
    result->geometry.image_count = metadata.image_count;
    result->material_slots = slots;
    result->control_points = points;
    result->tangents = tangents;
    *source_mappings = mappings;
    result->source_mappings = source_mappings;
    import->indices += geometry->index_count;
    import->vertices += geometry->vertex_count;
    return SULFUR_STATUS_SUCCESS;
}
