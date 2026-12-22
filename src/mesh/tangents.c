#include "mesh_internal.h"

#include <stdlib.h>

static uint64_t tangent_hash(uint32_t vertex, sulfur_vec4f tangent)
{
    uint64_t hash = sulfur_mesh_hash_word(vertex, sulfur_mesh_float_key(tangent.x));
    hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(tangent.y));
    hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(tangent.z));
    return hash_finish(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(tangent.w)));
}

static bool equal_tangent(sulfur_vec4f a, sulfur_vec4f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

static bool authored_tangent(const sulfur_mesh *mesh, uint32_t vertex, bool preserve)
{
    return preserve && mesh->edit.tangents != NULL &&
        (mesh->origins == NULL || mesh->origins[vertex].tangent != UINT32_MAX);
}

sulfur_status sulfur_mesh_generate_tangents(sulfur_mesh *mesh, const uint32_t *section_uv_sets,
    uint32_t section_count, bool preserve_authored, uint32_t **new_to_old)
{
    if (new_to_old != NULL) {
        *new_to_old = NULL;
    }
    if (mesh == NULL || (section_uv_sets != NULL ? section_count != mesh->asset.section_count : section_count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *asset = &mesh->asset;
    sulfur_status status = sulfur_mesh_asset_validate(asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t active = 0, largest = 0;
    for (uint32_t i = 0; i < asset->section_count; ++i) {
        const sulfur_mesh_section *section = &asset->sections[i];
        if (section->topology == SULFUR_MESH_TRIANGLES &&
            (section_uv_sets == NULL || section_uv_sets[i] != UINT32_MAX)) {
            active += section->index_count;
            if (largest < section->index_count) {
                largest = section->index_count;
            }
        }
    }
    const uint32_t vertices = asset->vertex_count;
    if (active == 0) {
        if (new_to_old == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        uint32_t *identity = calloc(vertices, sizeof(*identity));
        if (identity == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0; i < vertices; ++i) {
            identity[i] = i;
        }
        *new_to_old = identity;
        return SULFUR_STATUS_SUCCESS;
    }
    if (asset->normals == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t map_count = (uint64_t)vertices + active;
    if (map_count > UINT32_MAX || map_count > SIZE_MAX / (sizeof(uint32_t) + sizeof(sulfur_vec4f))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t slots = hash_capacity(active);
    unsigned sort_levels = 1;
    for (uint32_t size = largest; size > 1; size >>= 1) {
        ++sort_levels;
    }
    const uint64_t work = (uint64_t)active * (8 + 2 * sort_levels);
    const uint64_t scratch = map_count * (sizeof(uint32_t) + sizeof(sulfur_vec4f)) +
        (uint64_t)asset->index_count * sizeof(uint32_t) + (uint64_t)slots * sizeof(struct mesh_slot) +
        (uint64_t)largest * sizeof(sulfur_vec4f);
    if (slots == 0 || scratch >= mesh->limits.max_temporary_bytes ||
        work > mesh->limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *map = calloc((size_t)map_count, sizeof(*map));
    uint32_t *indices = malloc((size_t)asset->index_count * sizeof(*indices));
    sulfur_vec4f *tangents = calloc((size_t)map_count, sizeof(*tangents));
    sulfur_vec4f *corners = calloc(largest, sizeof(*corners));
    struct mesh_slot *table = calloc(slots, sizeof(*table));
    if (map == NULL || indices == NULL || tangents == NULL || corners == NULL || table == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    memcpy(indices, asset->indices, (size_t)asset->index_count * sizeof(*indices));
    for (uint32_t i = 0; i < vertices; ++i) {
        map[i] = i;
        if (authored_tangent(mesh, i, preserve_authored)) {
            tangents[i] = asset->tangents[i];
        }
    }
    const size_t max_temporary = mesh->limits.max_temporary_bytes - (size_t)scratch;
    uint64_t probes = mesh->limits.max_work - work;
    uint32_t count = vertices;
    for (uint32_t i = 0; i < asset->section_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_section *section = &asset->sections[i];
        const uint32_t set = section_uv_sets != NULL ? section_uv_sets[i] : 0;
        if (section->topology != SULFUR_MESH_TRIANGLES || set == UINT32_MAX) {
            continue;
        }
        sulfur_mesh_attribute_set uv;
        status = sulfur_mesh_asset_get_attribute_set(asset, SULFUR_MESH_TEXCOORD, set, &uv);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const sulfur_surface_tangent_description desc = {.positions = asset->positions, .normals = asset->normals,
            .texcoords = uv.data, .vertex_count = vertices, .indices = asset->indices + section->first_index,
            .index_count = section->index_count, .max_temporary_bytes = max_temporary};
        status = sulfur_surface_tangents_generate(&desc, corners);
        for (uint32_t j = 0; j < desc.index_count && status == SULFUR_STATUS_SUCCESS; ++j) {
            const uint32_t vertex = desc.indices[j];
            if (authored_tangent(mesh, vertex, preserve_authored)) {
                continue;
            }
            const sulfur_vec4f tangent = corners[j];
            if (tangents[vertex].w == 0) {
                tangents[vertex] = tangent;
            }
            uint32_t mapped = vertex;
            if (!equal_tangent(tangents[vertex], tangent)) {
                const uint64_t hash = tangent_hash(vertex, tangent);
                size_t slot = (size_t)hash & (slots - 1);
                while (table[slot].entry != 0) {
                    if (probes == 0) {
                        status = SULFUR_STATUS_INVALID_RANGE;
                        break;
                    }
                    --probes;
                    mapped = table[slot].entry - 1;
                    if (table[slot].hash == hash && map[mapped] == vertex && equal_tangent(tangents[mapped], tangent)) {
                        break;
                    }
                    slot = (slot + 1) & (slots - 1);
                }
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                if (table[slot].entry == 0) {
                    if (count >= mesh->limits.max_vertices) {
                        status = SULFUR_STATUS_INVALID_RANGE;
                        break;
                    }
                    mapped = count++;
                    map[mapped] = vertex;
                    tangents[mapped] = tangent;
                    table[slot] = (struct mesh_slot){hash, mapped + 1};
                }
            }
            indices[section->first_index + j] = mapped;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            if (tangents[i].w == 0) {
                tangents[i] = asset->tangents != NULL ? asset->tangents[map[i]] : (sulfur_vec4f){1, 0, 0, 1};
            }
        }
        sulfur_mesh replacement;
        status = remapped_data(mesh, map, count, false, &replacement);
        if (status == SULFUR_STATUS_SUCCESS && replacement.edit.tangents == NULL) {
            void *allocation;
            status = mesh_alloc(&replacement, count, sizeof(*tangents), &allocation);
            replacement.edit.tangents = allocation;
            if (status != SULFUR_STATUS_SUCCESS) {
                mesh_free_vertex_data(&replacement.edit, replacement.vertices);
                mesh_free_sets(&replacement);
                free(replacement.origins);
                free(replacement.normal_domains);
                free(replacement.fog_depths);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(replacement.edit.tangents, tangents, (size_t)count * sizeof(*tangents));
            memcpy(mesh->edit.indices, indices, (size_t)asset->index_count * sizeof(*indices));
            take_vertex_data(mesh, &replacement);
            if (scratch > mesh->memory.peak_temporary_bytes) {
                mesh->memory.peak_temporary_bytes = (size_t)scratch;
            }
            if (new_to_old != NULL) {
                *new_to_old = map;
                map = NULL;
            }
        }
    }

cleanup:
    free(table);
    free(corners);
    free(tangents);
    free(indices);
    free(map);
    return status;
}
