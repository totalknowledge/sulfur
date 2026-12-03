#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

static size_t vertex_data_size(const sulfur_mesh *mesh)
{
    const sulfur_mesh_edit *edit = &mesh->edit;
    size_t stride = (mesh->fog_depths != NULL ? sizeof(*mesh->fog_depths) : 0U) +
                    (mesh->vertices != NULL ? sizeof(*mesh->vertices) : 0U) +
                    (mesh->origins != NULL ? sizeof(*mesh->origins) : 0U) +
                    (mesh->normal_domains != NULL ? sizeof(*mesh->normal_domains) : 0U);
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        if (mesh_attribute_data(edit, i) != NULL) {
            stride += sulfur_geometry_attribute_widths[i];
        }
    }
    return mesh->asset.vertex_count * stride + mesh_set_data_size(&mesh->asset);
}

sulfur_status remapped_data(const sulfur_mesh *mesh, const uint32_t *new_to_old, uint32_t count,
                                   bool regenerate_normals, sulfur_mesh *destination)
{
    *destination = (sulfur_mesh){.retained_limit = mesh->retained_limit,
                                 .memory.retained_bytes = mesh->memory.retained_bytes - vertex_data_size(mesh),
                                 .edit.indices = mesh->edit.indices,
                                 .edit.sections = mesh->edit.sections};
    sulfur_status status = mesh_attributes(
        destination, count, mesh_attribute_mask(&mesh->edit) | (regenerate_normals ? 1U << NORMAL : 0U),
        mesh->vertices != NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_mapping_data(destination, count, mesh->origins != NULL,
                                   regenerate_normals || mesh->normal_domains != NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && mesh->fog_depths != NULL) {
        void *allocation;
        status = mesh_alloc(destination,count,sizeof(*mesh->fog_depths),&allocation);
        if (status == SULFUR_STATUS_SUCCESS) destination->fog_depths = allocation;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_copy_sets(destination, &mesh->asset, new_to_old);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        mesh_free_vertex_data(&destination->edit, destination->vertices);
        free(destination->fog_depths);
        free(destination->origins);
        free(destination->normal_domains);
        return status;
    }
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        const unsigned char *input = mesh_attribute_data(&mesh->edit, i);
        unsigned char *output = mesh_attribute_data(&destination->edit, i);
        if (input == NULL) {
            continue;
        }
        const size_t width = sulfur_geometry_attribute_widths[i];
        for (uint32_t j = 0U; j < count; ++j) {
            memcpy(output + j * width, input + new_to_old[j] * width, width);
        }
    }
    for (uint32_t j = 0U; j < count; ++j) {
        const uint32_t original = new_to_old[j];
        if (mesh->fog_depths != NULL) destination->fog_depths[j] = mesh->fog_depths[original];
        if (mesh->vertices != NULL) {
            destination->vertices[j] = mesh->vertices[original];
        }
        if (mesh->origins != NULL) {
            destination->origins[j] = mesh->origins[original];
        }
        if (mesh->normal_domains != NULL) {
            destination->normal_domains[j] = mesh->normal_domains[original];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void take_vertex_data(sulfur_mesh *mesh, const sulfur_mesh *replacement)
{
    mesh_free_vertex_data(&mesh->edit, mesh->vertices);
    free(mesh->fog_depths);
    mesh->fog_depths = replacement->fog_depths;
    free(mesh->origins);
    free(mesh->normal_domains);
    mesh_free_sets(mesh);
    mesh->sets = replacement->sets;
    mesh->asset.attribute_sets = replacement->asset.attribute_sets;
    mesh->asset.attribute_set_count = replacement->asset.attribute_set_count;
    mesh->edit = replacement->edit;
    mesh->vertices = replacement->vertices;
    mesh->origins = replacement->origins;
    mesh->normal_domains = replacement->normal_domains;
    mesh->asset.vertex_count = replacement->asset.vertex_count;
    mesh->memory.retained_bytes = replacement->memory.retained_bytes;
    mesh_bind_arrays(mesh);
}

sulfur_status apply_vertex_map(sulfur_mesh *mesh, const uint32_t *old_to_new, const uint32_t *new_to_old,
                                      uint32_t count)
{
    sulfur_mesh replacement;
    sulfur_status status = remapped_data(mesh, new_to_old, count, false, &replacement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mesh_bounds bounds;
    status = sulfur_mesh_bounds_f32(replacement.edit.positions, count, &bounds);
    if (status != SULFUR_STATUS_SUCCESS) {
        mesh_free_vertex_data(&replacement.edit, replacement.vertices);
        mesh_free_sets(&replacement);
        free(replacement.fog_depths);
        free(replacement.origins);
        free(replacement.normal_domains);
        return status;
    }
    for (uint32_t i = 0U; i < mesh->asset.index_count; ++i) {
        mesh->edit.indices[i] = old_to_new[mesh->edit.indices[i]];
    }
    take_vertex_data(mesh, &replacement);
    mesh->asset.bounds = bounds;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_remove_unreferenced(sulfur_mesh *mesh, uint32_t **out_map)
{
    if (out_map != NULL) {
        *out_map = NULL;
    }
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t count = mesh->asset.vertex_count;
    if (count > mesh->limits.max_temporary_bytes / (2 * sizeof(uint32_t) + sizeof(bool)) ||
        (uint64_t)count + mesh->asset.index_count > mesh->limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *old_to_new = calloc(count, sizeof(*old_to_new)), *new_to_old = calloc(count, sizeof(*new_to_old));
    bool *referenced = calloc(count, sizeof(*referenced));
    if (old_to_new == NULL || new_to_old == NULL || referenced == NULL) {
        free(old_to_new);
        free(new_to_old);
        free(referenced);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < mesh->asset.index_count; ++i) {
        referenced[mesh->asset.indices[i]] = true;
    }
    uint32_t remaining = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        old_to_new[i] = referenced[i] ? remaining : UINT32_MAX;
        if (referenced[i]) {
            new_to_old[remaining++] = i;
        }
    }
    if (remaining != count) {
        status = apply_vertex_map(mesh, old_to_new, new_to_old, remaining);
    }
    if (status == SULFUR_STATUS_SUCCESS && out_map != NULL) {
        *out_map = old_to_new;
        old_to_new = NULL;
    }
    free(old_to_new);
    free(new_to_old);
    free(referenced);
    return status;
}

sulfur_status sulfur_mesh_remap_vertices(sulfur_mesh *mesh, const uint32_t *new_to_old, uint32_t count)
{
    if (mesh == NULL || new_to_old == NULL || count != mesh->asset.vertex_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (count > mesh->limits.max_temporary_bytes / sizeof(uint32_t) ||
        (uint64_t)count + mesh->asset.index_count > mesh->limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *old_to_new = calloc(count, sizeof(*old_to_new));
    if (old_to_new == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        old_to_new[i] = UINT32_MAX;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        const uint32_t original = new_to_old[i];
        if (original >= count || old_to_new[original] != UINT32_MAX) {
            free(old_to_new);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        old_to_new[original] = i;
    }
    status = apply_vertex_map(mesh, old_to_new, new_to_old, count);
    free(old_to_new);
    return status;
}

sulfur_status sulfur_mesh_combine_sections(sulfur_mesh *mesh)
{
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t output = 0U;
    for (uint32_t i = 0U; i < mesh->asset.section_count; ++i) {
        const sulfur_mesh_section section = mesh->edit.sections[i];
        const uint32_t identity = mesh->section_ids != NULL ? mesh->section_ids[i] : 0U;
        if (output != 0U && (mesh->section_ids == NULL || mesh->section_ids[output - 1U] == identity) &&
            sulfur_mesh_sections_compatible(&mesh->edit.sections[output - 1U], &section)) {
            mesh->edit.sections[output - 1U].index_count += section.index_count;
        } else {
            mesh->edit.sections[output] = section;
            if (mesh->section_ids != NULL) {
                mesh->section_ids[output] = identity;
            }
            ++output;
        }
    }
    mesh->asset.section_count = output;
    return SULFUR_STATUS_SUCCESS;
}

static void reverse_indices(sulfur_mesh *mesh)
{
    for (uint32_t i = 0U; i < mesh->asset.section_count; ++i) {
        const sulfur_mesh_section section = mesh->edit.sections[i];
        if (section.topology != SULFUR_MESH_TRIANGLES) {
            continue;
        }
        for (uint32_t j = 0U; j < section.index_count; j += 3U) {
            const uint32_t start = section.first_index + j;
            const uint32_t next = mesh->edit.indices[start + 1U];
            mesh->edit.indices[start + 1U] = mesh->edit.indices[start + 2U];
            mesh->edit.indices[start + 2U] = next;
            if (mesh->corners != NULL) {
                const sulfur_mesh_corner_source source = mesh->corners[start + 1U];
                mesh->corners[start + 1U] = mesh->corners[start + 2U];
                mesh->corners[start + 2U] = source;
            }
        }
    }
}

sulfur_status sulfur_mesh_reverse_winding(sulfur_mesh *mesh)
{
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        reverse_indices(mesh);
    }
    return status;
}

sulfur_status sulfur_mesh_transform(sulfur_mesh *mesh, sulfur_mat4f transform)
{
    if (mesh == NULL || transform.m[12] != 0.f || transform.m[13] != 0.f || transform.m[14] != 0.f ||
        transform.m[15] != 1.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(transform.m[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_mat3f normal_matrix;
    status = sulfur_transform_normal_matrix_f32(transform, &normal_matrix);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float *m = transform.m;
    const sulfur_vec3d x = {m[0], m[4], m[8]}, y = {m[1], m[5], m[9]}, z = {m[2], m[6], m[10]};
    const bool reflection = sulfur_vec3d_dot(x, sulfur_vec3d_cross(y, z)) < 0.0;
    const uint32_t count = mesh->asset.vertex_count;
    const size_t stride = sizeof(sulfur_vec3f) + (mesh->edit.normals != NULL ? sizeof(sulfur_vec3f) : 0) +
        (mesh->edit.tangents != NULL ? sizeof(sulfur_vec4f) : 0);
    if (count > mesh->limits.max_temporary_bytes / stride || count > mesh->limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3f *positions = calloc(count, sizeof(*positions));
    sulfur_vec3f *normals = mesh->edit.normals != NULL ? calloc(count, sizeof(*normals)) : NULL;
    sulfur_vec4f *tangents = mesh->edit.tangents != NULL ? calloc(count, sizeof(*tangents)) : NULL;
    if (positions == NULL || (mesh->edit.normals != NULL && normals == NULL) ||
        (mesh->edit.tangents != NULL && tangents == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_vec3f point = mesh->edit.positions[i];
        const sulfur_vec4f transformed =
            sulfur_mat4f_mul_vec(transform, (sulfur_vec4f){point.x, point.y, point.z, 1.f});
        positions[i] = (sulfur_vec3f){transformed.x, transformed.y, transformed.z};
        if (!finite3(positions[i])) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        if (normals != NULL && nonzero3(mesh->edit.normals[i])) {
            const sulfur_vec3f n = mesh->edit.normals[i];
            const float *matrix = normal_matrix.m;
            const sulfur_vec3d v = {(double)matrix[0] * n.x + (double)matrix[1] * n.y + (double)matrix[2] * n.z,
                                    (double)matrix[3] * n.x + (double)matrix[4] * n.y + (double)matrix[5] * n.z,
                                    (double)matrix[6] * n.x + (double)matrix[7] * n.y + (double)matrix[8] * n.z};
            sulfur_vec3d unit;
            status = sulfur_vec3d_normalize(v, &unit);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            normals[i] = (sulfur_vec3f){(float)unit.x, (float)unit.y, (float)unit.z};
        }
        if (tangents != NULL) {
            const sulfur_vec4f t = mesh->edit.tangents[i];
            sulfur_vec3d v =
                sulfur_vec3d_add(sulfur_vec3d_scale(x, t.x),
                                 sulfur_vec3d_add(sulfur_vec3d_scale(y, t.y), sulfur_vec3d_scale(z, t.z)));
            if (normals != NULL) {
                const sulfur_vec3d n = {normals[i].x, normals[i].y, normals[i].z};
                v = sulfur_vec3d_sub(v, sulfur_vec3d_scale(n, sulfur_vec3d_dot(n, v)));
            }
            sulfur_vec3d unit;
            status = sulfur_vec3d_normalize(v, &unit);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            tangents[i] = (sulfur_vec4f){(float)unit.x, (float)unit.y, (float)unit.z, reflection ? -t.w : t.w};
        }
    }
    sulfur_mesh_bounds bounds;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_bounds_f32(positions, count, &bounds);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(mesh->edit.positions, positions, count * sizeof(*positions));
        if (normals != NULL) {
            memcpy(mesh->edit.normals, normals, count * sizeof(*normals));
        }
        if (tangents != NULL) {
            memcpy(mesh->edit.tangents, tangents, count * sizeof(*tangents));
        }
        mesh->asset.bounds = bounds;
        if (reflection) {
            reverse_indices(mesh);
        }
    }
    free(positions);
    free(normals);
    free(tangents);
    return status;
}
