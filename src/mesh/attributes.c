#include "mesh_internal.h"

#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_mesh_map_primitive_sources(const sulfur_primitive_mesh *mesh, size_t limit,
    sulfur_mesh_mappings *mappings, void **storage, size_t *bytes)
{
    if (mappings == NULL || storage == NULL || bytes == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *mappings = (sulfur_mesh_mappings){0};
    *storage = NULL;
    *bytes = 0;
    if (mesh == NULL || mesh->source_vertices == NULL || mesh->position_ids == NULL || mesh->source_cells == NULL ||
        mesh->indices == NULL || mesh->geometry.index_count % 3U != 0)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint64_t vertex_bytes = (uint64_t)mesh->geometry.vertex_count * sizeof(sulfur_mesh_vertex_source);
    const uint64_t size = vertex_bytes + (uint64_t)mesh->geometry.index_count * sizeof(sulfur_mesh_corner_source);
    if (size > limit || size > SIZE_MAX) return SULFUR_STATUS_INVALID_RANGE;
    void *allocation = malloc((size_t)size);
    if (allocation == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_mesh_vertex_source *vertices = allocation;
    sulfur_mesh_corner_source *corners = (void *)((char *)allocation + (size_t)vertex_bytes);
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        vertices[i] = (sulfur_mesh_vertex_source){.position = mesh->source_vertices[i],
            .control_point = UINT32_MAX, .skin = UINT32_MAX, .morph = UINT32_MAX, .boundary = mesh->position_ids[i]};
    }
    for (uint32_t i = 0; i < mesh->geometry.index_count; ++i) {
        if (mesh->indices[i] >= mesh->geometry.vertex_count) {
            free(allocation);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        corners[i] = (sulfur_mesh_corner_source){.corner = mesh->source_vertices[mesh->indices[i]],
            .face = mesh->source_cells[i / 3U]};
    }
    *mappings = (sulfur_mesh_mappings){.vertices = vertices, .corners = corners,
        .vertex_count = mesh->geometry.vertex_count, .corner_count = mesh->geometry.index_count,
        .section_count = mesh->section_count, .tangents = mesh->geometry.tangents};
    *storage = allocation;
    *bytes = (size_t)size;
    return SULFUR_STATUS_SUCCESS;
}

static size_t attribute_width(sulfur_mesh_attribute_kind kind)
{
    return kind == SULFUR_MESH_TEXCOORD ? sizeof(sulfur_vec2f) : sizeof(sulfur_vec4f);
}

int mesh_attribute_compare(sulfur_mesh_attribute_kind left_kind, uint32_t left_set,
                           sulfur_mesh_attribute_kind right_kind, uint32_t right_set)
{
    if (left_kind != right_kind) {
        return left_kind < right_kind ? -1 : 1;
    }
    return left_set < right_set ? -1 : left_set > right_set;
}

static int compare_sets(const void *left, const void *right)
{
    const sulfur_mesh_attribute_set *a = left, *b = right;
    return mesh_attribute_compare(a->kind, a->set, b->kind, b->set);
}

sulfur_status sulfur_mesh_asset_get_attribute_set(const sulfur_mesh_asset *asset, sulfur_mesh_attribute_kind kind,
    uint32_t set, sulfur_mesh_attribute_set *attribute)
{
    if (asset == NULL || attribute == NULL || (unsigned)kind > SULFUR_MESH_COLOR ||
        (asset->attribute_sets == NULL && asset->attribute_set_count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (set == 0) {
        const void *data = kind == SULFUR_MESH_TEXCOORD ? (const void *)asset->texcoords : asset->colors;
        if (data != NULL) {
            *attribute = (sulfur_mesh_attribute_set){.kind = kind, .data = data, .count = asset->vertex_count,
                .name = kind == SULFUR_MESH_TEXCOORD ? asset->texcoord_name : NULL};
            return SULFUR_STATUS_SUCCESS;
        }
    } else if (asset->attribute_set_count != 0) {
        const sulfur_mesh_attribute_set key = {.kind = kind, .set = set};
        const sulfur_mesh_attribute_set *found = bsearch(&key, asset->attribute_sets, asset->attribute_set_count,
            sizeof(key), compare_sets);
        if (found != NULL) {
            *attribute = *found;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    *attribute = (sulfur_mesh_attribute_set){0};
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_mesh_asset_get_named_texcoords(const sulfur_mesh_asset *asset, const char *name,
    sulfur_mesh_attribute_set *attribute)
{
    if (asset == NULL || name == NULL || attribute == NULL ||
        (asset->attribute_set_count != 0 && asset->attribute_sets == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (asset->texcoord_name != NULL && strcmp(asset->texcoord_name, name) == 0) {
        return sulfur_mesh_asset_get_attribute_set(asset, SULFUR_MESH_TEXCOORD, 0, attribute);
    }
    for (uint32_t i = 0; i < asset->attribute_set_count; ++i) {
        const sulfur_mesh_attribute_set *set = &asset->attribute_sets[i];
        if (set->kind == SULFUR_MESH_TEXCOORD && set->name != NULL && strcmp(set->name, name) == 0) {
            *attribute = *set;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    *attribute = (sulfur_mesh_attribute_set){0};
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_mesh_material_validate_texcoords(const sulfur_mesh_material *material, const sulfur_mesh_asset *asset,
    const sulfur_mesh_section *section)
{
    if (material == NULL || asset == NULL || section == NULL ||
        section->first_index > asset->index_count || section->index_count > asset->index_count - section->first_index ||
        (section->index_count != 0 && asset->indices == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->opacity_map, &material->emissive_map,
        &material->bump_map, &material->normal_map, &material->ambient_map, &material->specular_map,
        &material->shininess_map, &material->pbr.normal_map, &material->pbr.occlusion_map, &material->pbr.emissive_map,
        &material->pbr.metallic_map, &material->pbr.roughness_map};
    const size_t base_count = sizeof(maps) / sizeof(*maps);
    const size_t count = material->shading == SULFUR_SHADING_UNLIT ? 3 :
        material->shading == SULFUR_SHADING_PBR ? base_count + SULFUR_PBR_LAYER_MAP_COUNT : 10;
    for (size_t i = 0; i < count; ++i) {
        const sulfur_mesh_map *map = i < base_count ? maps[i] : &material->pbr.layer_maps[i - base_count];
        if (map->image == UINT32_MAX ||
            (((i >= 2 && i < 9) || i >= base_count) && !map->enabled && map->path == NULL)) {
            continue;
        }
        sulfur_mesh_attribute_set set;
        sulfur_status status = map->texcoord_name != NULL ?
            sulfur_mesh_asset_get_named_texcoords(asset, map->texcoord_name, &set) : SULFUR_STATUS_INVALID_RANGE;
        if (status != SULFUR_STATUS_SUCCESS && !map->require_texcoord_name) {
            status = sulfur_mesh_asset_get_attribute_set(asset, SULFUR_MESH_TEXCOORD, map->texcoord_set, &set);
            if (status != SULFUR_STATUS_SUCCESS && map->texcoord_set == 0 && map->texture == NULL &&
                !material->coverage_explicit) {
                continue;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (set.source_indices != NULL) {
            const uint32_t end = section->first_index + section->index_count;
            for (uint32_t j = section->first_index; j < end; ++j) {
                const uint32_t vertex = asset->indices[j];
                if (vertex >= set.count || set.source_indices[vertex] == UINT32_MAX) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status mesh_validate_sets(const sulfur_mesh_asset *asset)
{
    if (asset->attribute_set_count != 0 && asset->attribute_sets == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < asset->attribute_set_count; ++i) {
        const sulfur_mesh_attribute_set *set = &asset->attribute_sets[i];
        if ((unsigned)set->kind > SULFUR_MESH_COLOR || set->set == 0 || set->data == NULL ||
            (i != 0 && compare_sets(set - 1, set) >= 0)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t components = set->kind == SULFUR_MESH_TEXCOORD ? 2 : 4;
        if (set->count != asset->vertex_count || set->count > SIZE_MAX / (components * sizeof(float))) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const float *data = set->data;
        for (size_t j = 0; j < set->count * components; ++j) {
            if (!isfinite(data[j])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void mesh_free_sets(sulfur_mesh *mesh)
{
    for (uint32_t i = 0; i < mesh->asset.attribute_set_count; ++i) {
        free((void *)mesh->sets[i].data);
        free((void *)mesh->sets[i].source_indices);
    }
    free(mesh->sets);
    mesh->sets = NULL;
    mesh->asset.attribute_sets = NULL;
    mesh->asset.attribute_set_count = 0;
}

size_t mesh_set_data_size(const sulfur_mesh_asset *asset)
{
    size_t bytes = 0;
    for (uint32_t i = 0; i < asset->attribute_set_count; ++i) {
        const sulfur_mesh_attribute_set *set = &asset->attribute_sets[i];
        bytes += sizeof(*set) + (size_t)set->count *
            (attribute_width(set->kind) + (set->source_indices != NULL ? sizeof(uint32_t) : 0));
    }
    return bytes;
}

static sulfur_status allocate_sets(sulfur_mesh *mesh, uint32_t count)
{
    if (count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    void *allocation;
    const sulfur_status status = mesh_alloc(mesh, count, sizeof(*mesh->sets), &allocation);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->sets = allocation;
        mesh->asset.attribute_sets = mesh->sets;
        mesh->asset.attribute_set_count = count;
    }
    return status;
}

static sulfur_status allocate_set(sulfur_mesh *mesh, uint32_t slot, sulfur_mesh_attribute_kind kind,
    uint32_t set, bool sources)
{
    const uint32_t count = mesh->asset.vertex_count;
    sulfur_mesh_attribute_set *destination = &mesh->sets[slot];
    *destination = (sulfur_mesh_attribute_set){.kind = kind, .set = set, .count = count};
    void *data;
    sulfur_status status = mesh_alloc(mesh, count, attribute_width(kind), &data);
    destination->data = data;
    if (status == SULFUR_STATUS_SUCCESS && sources) {
        status = mesh_alloc(mesh, count, sizeof(uint32_t), &data);
        destination->source_indices = data;
    }
    return status;
}

sulfur_status mesh_copy_sets(sulfur_mesh *mesh, const sulfur_mesh_asset *asset, const uint32_t *new_to_old)
{
    sulfur_status status = allocate_sets(mesh, asset->attribute_set_count);
    for (uint32_t i = 0; i < asset->attribute_set_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_attribute_set *source = &asset->attribute_sets[i];
        status = allocate_set(mesh, i, source->kind, source->set, source->source_indices != NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_mesh_attribute_set *destination = &mesh->sets[i];
        if (new_to_old == NULL) {
            status = mesh_copy_string(mesh, source->name, &destination->name);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        } else {
            destination->name = source->name;
        }
        const size_t width = attribute_width(source->kind);
        for (uint32_t vertex = 0; vertex < destination->count; ++vertex) {
            const uint32_t original = new_to_old != NULL ? new_to_old[vertex] : vertex;
            memcpy((unsigned char *)destination->data + vertex * width,
                (const unsigned char *)source->data + original * width, width);
            if (source->source_indices != NULL) {
                ((uint32_t *)destination->source_indices)[vertex] = source->source_indices[original];
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        mesh_free_sets(mesh);
    }
    return status;
}

sulfur_status mesh_builder_register_sets(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch)
{
    if (batch->attribute_set_count != 0 && batch->attribute_sets == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < batch->attribute_set_count; ++i) {
        const sulfur_mesh_input_attribute_set *set = &batch->attribute_sets[i];
        if ((unsigned)set->kind > SULFUR_MESH_COLOR || set->set == 0 || set->attribute.data == NULL ||
            (i != 0 && mesh_attribute_compare(set[-1].kind, set[-1].set, set->kind, set->set) >= 0)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = validate_attribute(builder, &set->attribute,
            set->kind == SULFUR_MESH_TEXCOORD ? TEXCOORD : COLOR);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = mesh_work(builder, builder->set_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint32_t existing = 0;
        while (existing < builder->set_count &&
            (builder->sets[existing].kind != set->kind || builder->sets[existing].set != set->set)) {
            ++existing;
        }
        if (existing != builder->set_count) {
            continue;
        }
        void *array;
        status = grow_array(builder, builder->sets, builder->set_count, &builder->set_capacity,
            (size_t)builder->set_count + 1, sizeof(*builder->sets), &array);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        builder->sets = array;
        sulfur_mesh_attribute_set *slot = &builder->sets[builder->set_count];
        *slot = (sulfur_mesh_attribute_set){.kind = set->kind, .set = set->set};
        status = mesh_copy_string(builder->metadata, set->name, &slot->name);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        ++builder->set_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status mesh_builder_store_sets(sulfur_mesh_builder *builder, sulfur_mesh *mesh)
{
    if (builder->set_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint64_t items = (uint64_t)builder->set_count * builder->vertex_count;
    if (items > builder->options.limits.max_work - builder->work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    qsort(builder->sets, builder->set_count, sizeof(*builder->sets), compare_sets);
    sulfur_status status = allocate_sets(mesh, builder->set_count);
    for (uint32_t i = 0; i < builder->set_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_attribute_set *key = &builder->sets[i];
        status = allocate_set(mesh, i, key->kind, key->set, true);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_mesh_attribute_set *set = &mesh->sets[i];
        status = mesh_copy_string(mesh, key->name, &set->name);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        memset((void *)set->source_indices, 0xff, (size_t)set->count * sizeof(uint32_t));
        if (key->kind == SULFUR_MESH_COLOR) {
            sulfur_vec4f *colors = (void *)set->data;
            for (uint32_t j = 0; j < set->count; ++j) {
                colors[j] = (sulfur_vec4f){1, 1, 1, 1};
            }
        }
    }
    for (uint32_t vertex = 0; vertex < builder->vertex_count && status == SULFUR_STATUS_SUCCESS; ++vertex) {
        const struct build_vertex *entry = &builder->vertices[vertex];
        for (uint32_t i = 0; i < entry->extra_count; ++i) {
            const struct mesh_attribute_value *value = &entry->extra[i];
            const sulfur_mesh_attribute_set key = {.kind = value->kind, .set = value->set};
            const sulfur_mesh_attribute_set *set = bsearch(&key, mesh->sets, mesh->asset.attribute_set_count,
                sizeof(key), compare_sets);
            const size_t width = attribute_width(value->kind);
            memcpy((unsigned char *)set->data + vertex * width, value->data, width);
            ((uint32_t *)set->source_indices)[vertex] = value->source;
        }
    }
    return status;
}


sulfur_status mesh_builder_retain_unreferenced(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, uint32_t first)
{
    if (batch->positions.indices != NULL || batch->positions.rate != SULFUR_MESH_ATTRIBUTE_VERTEX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (unsigned i = 0; i < ATTRIBUTE_COUNT; ++i) {
        if (attributes[i]->data != NULL && attributes[i]->rate != SULFUR_MESH_ATTRIBUTE_VERTEX &&
            attributes[i]->rate != SULFUR_MESH_ATTRIBUTE_CONSTANT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    for (uint32_t i = 0; i < batch->attribute_set_count; ++i) {
        const sulfur_mesh_attribute *set = &batch->attribute_sets[i].attribute;
        if (set->rate != SULFUR_MESH_ATTRIBUTE_VERTEX && set->rate != SULFUR_MESH_ATTRIBUTE_CONSTANT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const size_t bytes = batch->positions.count * sizeof(bool);
    sulfur_status status = mesh_work(builder, (uint64_t)batch->positions.count + builder->index_count - first);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = temp_acquire(builder, bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bool *referenced = calloc(batch->positions.count, sizeof(*referenced));
    if (referenced == NULL) {
        builder->temporary_bytes -= bytes;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = first; i < builder->index_count; ++i) {
        const uint32_t corner = builder->corners[i].source.corner;
        const uint32_t position = batch->vertices != NULL ? batch->vertices[corner] : corner;
        referenced[position] = true;
    }
    sulfur_mesh_batch input = *batch;
    input.vertices = NULL;
    for (uint32_t i = 0; i < input.positions.count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (referenced[i]) {
            continue;
        }
        struct build_vertex vertex;
        status = read_corner(builder, &input, attributes, i, 0, 0, &vertex);
        if (status == SULFUR_STATUS_SUCCESS) {
            uint32_t unused;
            status = add_vertex(builder, &vertex, &unused);
        }
    }
    free(referenced);
    builder->temporary_bytes -= bytes;
    return status;
}
