#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

const unsigned attribute_components[] = {3U, 3U, 2U, 4U, 4U};
const unsigned attribute_offsets[] = {0U, 3U, 6U, 8U, 12U};

const sulfur_image *sulfur_mesh_image_at(uint32_t index, const void *images)
{
    const sulfur_mesh_image *entries = images;
    return entries != NULL ? entries[index].image : NULL;
}

sulfur_mesh_limits mesh_limits(const sulfur_mesh_limits *limits)
{
    sulfur_mesh_limits resolved = limits != NULL ? *limits : (sulfur_mesh_limits){0};
    if (resolved.max_source_vertices == 0U) {
        resolved.max_source_vertices = 16777216U;
    }
    if (resolved.max_vertices == 0U) {
        resolved.max_vertices = 16777216U;
    }
    if (resolved.max_indices == 0U) {
        resolved.max_indices = 50331648U;
    }
    if (resolved.max_polygon_size == 0U) {
        resolved.max_polygon_size = 65536U;
    }
    if (resolved.max_sections == 0U) {
        resolved.max_sections = 1048576U;
    }
    if (resolved.max_temporary_bytes == 0U) {
        resolved.max_temporary_bytes = (size_t)1024U * 1024U * 1024U;
    }
    if (resolved.max_retained_bytes == 0U) {
        resolved.max_retained_bytes = (size_t)1024U * 1024U * 1024U;
    }
    if (resolved.max_work == 0U) {
        resolved.max_work = UINT64_C(1000000000);
    }
    if (resolved.max_polygon_work == 0U) {
        resolved.max_polygon_work = resolved.max_work;
    }
    return resolved;
}

sulfur_status sulfur_mesh_recalculate_bounds(sulfur_mesh *mesh)
{
    return mesh != NULL ? sulfur_mesh_asset_recalculate_bounds(&mesh->asset) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status mesh_alloc(sulfur_mesh *mesh, size_t count, size_t width, void **output)
{
    return sulfur_geometry_allocate_array(count, width, mesh->retained_limit, &mesh->memory.retained_bytes, output);
}

sulfur_status mesh_copy_string(sulfur_mesh *mesh, const char *source, const char **out)
{
    *out = NULL;
    if (source == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t length = strlen(source);
    if (length > SIZE_MAX - sizeof(struct mesh_string) - 1U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *data;
    sulfur_status status = mesh_alloc(mesh, 1U, sizeof(struct mesh_string) + length + 1U, &data);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct mesh_string *string = data;
    memcpy(string->text, source, length + 1U);
    string->next = mesh->strings;
    mesh->strings = string;
    *out = string->text;
    return SULFUR_STATUS_SUCCESS;
}

void mesh_free_vertex_data(sulfur_mesh_edit *edit, sulfur_mesh_vertex_source *sources)
{
    sulfur_geometry_free_vertices(edit->vertices);
    free(sources);
}

void sulfur_mesh_destroy(sulfur_mesh *mesh)
{
    if (mesh == NULL) {
        return;
    }
    mesh_free_vertex_data(&mesh->edit, mesh->vertices);
    mesh_free_sets(mesh);
    free(mesh->fog_depths);
    free(mesh->origins);
    free(mesh->normal_domains);
    free(mesh->edit.indices);
    free(mesh->edit.sections);
    free(mesh->corners);
    free(mesh->section_ids);
    free(mesh->materials);
    free(mesh->images);
    if (mesh->release_material_resource != NULL) mesh->release_material_resource(mesh->material_resource);
    while (mesh->strings != NULL) {
        struct mesh_string *next = mesh->strings->next;
        free(mesh->strings);
        mesh->strings = next;
    }
    free(mesh);
}

void mesh_bind_arrays(sulfur_mesh *mesh)
{
    mesh->asset.positions = mesh->edit.positions;
    mesh->asset.normals = mesh->edit.normals;
    mesh->asset.texcoords = mesh->edit.texcoords;
    mesh->asset.colors = mesh->edit.colors;
    mesh->asset.tangents = mesh->edit.tangents;
    mesh->asset.fog_depths = mesh->fog_depths;
    mesh->asset.indices = mesh->edit.indices;
    mesh->asset.sections = mesh->edit.sections;
}

sulfur_status mesh_attributes(sulfur_mesh *mesh, uint32_t count, unsigned mask, bool mappings)
{
    sulfur_status status = sulfur_geometry_allocate_vertices(count, mask, mesh->retained_limit,
        &mesh->memory.retained_bytes, &mesh->edit.vertices);
    if (status == SULFUR_STATUS_SUCCESS && mappings) {
        void *sources = NULL;
        status = mesh_alloc(mesh, count, sizeof(sulfur_mesh_vertex_source), &sources);
        mesh->vertices = sources;
    }
    mesh->asset.vertex_count = count;
    mesh_bind_arrays(mesh);
    return status;
}

void *mesh_attribute_data(const sulfur_mesh_edit *edit, unsigned attribute)
{
    void *attributes[] = {edit->positions, edit->normals, edit->texcoords, edit->colors, edit->tangents};
    return attributes[attribute];
}

unsigned mesh_attribute_mask(const sulfur_mesh_edit *edit)
{
    unsigned mask = 0U;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        if (mesh_attribute_data(edit, i) != NULL) {
            mask |= 1U << i;
        }
    }
    return mask;
}

sulfur_status mesh_metadata(const sulfur_mesh_material *materials, uint32_t material_count,
                                   const sulfur_mesh_image *images, uint32_t image_count, size_t limit,
                                   sulfur_mesh **out)
{
    *out = NULL;
    if (limit < sizeof(sulfur_mesh)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_mesh *mesh = calloc(1U, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    mesh->memory.retained_bytes = sizeof(*mesh);
    mesh->retained_limit = limit;
    void *data;
    sulfur_status status = mesh_alloc(mesh, material_count, sizeof(*materials), &data);
    mesh->materials = data;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_alloc(mesh, image_count, sizeof(*images), &data);
        mesh->images = data;
    }
    for (uint32_t i = 0U; i < material_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mesh_material *material = &mesh->materials[i];
        *material = materials[i];
        status = mesh_copy_string(mesh, materials[i].name, &material->name);
        sulfur_mesh_map *maps[] = {
            &material->diffuse_map,      &material->opacity_map,       &material->bump_map,
            &material->pbr.metallic_map, &material->pbr.roughness_map, &material->pbr.occlusion_map,
            &material->pbr.emissive_map, &material->pbr.normal_map,    &material->ambient_map,
            &material->specular_map,     &material->shininess_map,     &material->emissive_map,
            &material->normal_map,       &material->displacement_map};
        const size_t base_count = sizeof(maps) / sizeof(*maps);
        for (size_t j = 0U; j < base_count + SULFUR_PBR_LAYER_MAP_COUNT && status == SULFUR_STATUS_SUCCESS; ++j) {
            sulfur_mesh_map *map = j < base_count ? maps[j] : &material->pbr.layer_maps[j - base_count];
            status = mesh_copy_string(mesh, map->path, &map->path);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = mesh_copy_string(mesh, map->texcoord_name, &map->texcoord_name);
            }
        }
        for (unsigned j = 0U; j < SULFUR_MESH_REFLECTION_COUNT && status == SULFUR_STATUS_SUCCESS; ++j) {
            sulfur_mesh_map *map = &material->reflection_maps[j];
            status = mesh_copy_string(mesh, map->path, &map->path);
        }
    }
    for (uint32_t i = 0U; i < image_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        mesh->images[i] = images[i];
        status = mesh_copy_string(mesh, images[i].path, &mesh->images[i].path);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_mesh_destroy(mesh);
        return status;
    }
    mesh->asset.materials = mesh->materials;
    mesh->asset.material_count = material_count;
    mesh->asset.images = mesh->images;
    mesh->asset.image_count = image_count;
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_share_materials(sulfur_mesh *mesh, const sulfur_mesh_material *materials,
    uint32_t material_count, const sulfur_mesh_image *images, uint32_t image_count,
    void *resource, void (*release)(void *))
{
    if (mesh == NULL || mesh->asset.material_count != 0 || mesh->asset.image_count != 0 ||
        mesh->release_material_resource != NULL || (resource == NULL) != (release == NULL) ||
        !materials_valid(materials, material_count, images, image_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mesh_asset asset = mesh->asset;
    asset.materials = materials;
    asset.material_count = material_count;
    asset.images = images;
    asset.image_count = image_count;
    for (uint32_t i = 0; i < asset.section_count; ++i) {
        if (!sulfur_mesh_section_valid(&asset, &asset.sections[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    mesh->asset = asset;
    mesh->material_resource = resource;
    mesh->release_material_resource = release;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_mesh_asset *sulfur_mesh_view(const sulfur_mesh *mesh)
{
    return mesh != NULL ? &mesh->asset : NULL;
}

sulfur_status sulfur_mesh_set_fog_depths(sulfur_mesh *mesh, const float *depths, uint32_t count)
{
    if (mesh == NULL || (depths == NULL ? count != 0 : count != mesh->asset.vertex_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (!(depths[i] >= 0 && depths[i] <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 0 && mesh->fog_depths != NULL) {
        mesh->memory.retained_bytes -= (size_t)mesh->asset.vertex_count*sizeof(*depths);
        free(mesh->fog_depths);
        mesh->fog_depths = NULL;
    } else if (count != 0) {
        if (mesh->fog_depths == NULL) {
            void *allocation;
            const sulfur_status status = mesh_alloc(mesh,count,sizeof(*depths),&allocation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            mesh->fog_depths = allocation;
        }
        memmove(mesh->fog_depths,depths,(size_t)count*sizeof(*depths));
    }
    mesh->asset.fog_depths = mesh->fog_depths;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_get_mappings(const sulfur_mesh *mesh, sulfur_mesh_mappings *mappings)
{
    if (mesh == NULL || mappings == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *mappings = (sulfur_mesh_mappings){.vertices = mesh->vertices,
                                       .corners = mesh->corners,
                                       .section_identities = mesh->section_ids,
                                       .tangents = mesh->edit.tangents,
                                       .vertex_count = mesh->asset.vertex_count,
                                       .corner_count = mesh->asset.index_count,
                                       .section_count = mesh->asset.section_count,
                                       .attribute_origins = mesh->origins,
                                       .normal_domains = mesh->normal_domains};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_get_edit(sulfur_mesh *mesh, sulfur_mesh_edit *edit)
{
    if (mesh == NULL || edit == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *edit = mesh->edit;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_get_memory(const sulfur_mesh *mesh, sulfur_mesh_memory *memory)
{
    if (mesh == NULL || memory == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *memory = mesh->memory;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status mesh_index_data(sulfur_mesh *mesh, uint32_t count, uint32_t section_count, bool corner_sources,
                                     bool section_ids)
{
    void *data;
    sulfur_status status = mesh_alloc(mesh, count, sizeof(uint32_t), &data);
    mesh->edit.indices = data;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_alloc(mesh, section_count, sizeof(sulfur_mesh_section), &data);
        mesh->edit.sections = data;
    }
    if (status == SULFUR_STATUS_SUCCESS && corner_sources) {
        status = mesh_alloc(mesh, count, sizeof(sulfur_mesh_corner_source), &data);
        mesh->corners = data;
    }
    if (status == SULFUR_STATUS_SUCCESS && section_ids) {
        status = mesh_alloc(mesh, section_count, sizeof(uint32_t), &data);
        mesh->section_ids = data;
    }
    mesh->asset.index_count = count;
    mesh->asset.section_count = section_count;
    mesh_bind_arrays(mesh);
    return status;
}

sulfur_status mesh_copy_sections(sulfur_mesh *mesh, const sulfur_mesh_section *sections, uint32_t count)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mesh_section *destination = &mesh->edit.sections[i];
        *destination = sections[i];
        status = mesh_copy_string(mesh, sections[i].object, &destination->object);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = mesh_copy_string(mesh, sections[i].group, &destination->group);
        }
    }
    return status;
}

sulfur_status mesh_mapping_data(sulfur_mesh *mesh, uint32_t count, bool origins, bool normal_domains)
{
    void *storage;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (origins) {
        status = mesh_alloc(mesh, count, sizeof(*mesh->origins), &storage);
        mesh->origins = storage;
    }
    if (status == SULFUR_STATUS_SUCCESS && normal_domains) {
        status = mesh_alloc(mesh, count, sizeof(*mesh->normal_domains), &storage);
        mesh->normal_domains = storage;
    }
    return status;
}

sulfur_status sulfur_mesh_copy(const sulfur_mesh_asset *asset, const sulfur_mesh_mappings *mappings,
                               const sulfur_mesh_limits *limits, sulfur_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    const sulfur_mesh_limits restriction = mesh_limits(limits);
    const sulfur_mesh_validation validation = {.mappings = mappings};
    sulfur_status status = sulfur_mesh_asset_validate(asset, &validation, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (asset->vertex_count > restriction.max_vertices || asset->vertex_count > restriction.max_source_vertices ||
        asset->index_count > restriction.max_indices || asset->section_count > restriction.max_sections) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_mesh *mesh = NULL;
    status = mesh_metadata(asset->materials, asset->material_count, asset->images, asset->image_count,
                           restriction.max_retained_bytes, &mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    mesh->limits = restriction;
    const void *inputs[] = {asset->positions, asset->normals, asset->texcoords, asset->colors,
                            mappings != NULL && mappings->tangents != NULL ? mappings->tangents : asset->tangents};
    unsigned mask = 0U;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        if (inputs[i] != NULL) {
            mask |= 1U << i;
        }
    }
    status = mesh_copy_string(mesh, asset->texcoord_name, &mesh->asset.texcoord_name);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_attributes(mesh, asset->vertex_count, mask, mappings != NULL && mappings->vertices != NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_index_data(mesh, asset->index_count, asset->section_count,
                                 mappings != NULL && mappings->corners != NULL,
                                 mappings != NULL && mappings->section_identities != NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && mappings != NULL) {
        status = mesh_mapping_data(mesh, asset->vertex_count, mappings->attribute_origins != NULL,
                                   mappings->normal_domains != NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_copy_sections(mesh, asset->sections, asset->section_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
            if (inputs[i] != NULL) {
                memcpy(mesh_attribute_data(&mesh->edit, i), inputs[i], asset->vertex_count * sulfur_geometry_attribute_widths[i]);
            }
        }
        memcpy(mesh->edit.indices, asset->indices, asset->index_count * sizeof(uint32_t));
        if (mesh->vertices != NULL) {
            memcpy(mesh->vertices, mappings->vertices, asset->vertex_count * sizeof(*mesh->vertices));
        }
        if (mesh->origins != NULL) {
            memcpy(mesh->origins, mappings->attribute_origins, asset->vertex_count * sizeof(*mesh->origins));
        }
        if (mesh->normal_domains != NULL) {
            memcpy(mesh->normal_domains, mappings->normal_domains,
                   asset->vertex_count * sizeof(*mesh->normal_domains));
        }
        if (mesh->corners != NULL) {
            memcpy(mesh->corners, mappings->corners, asset->index_count * sizeof(*mesh->corners));
        }
        if (mesh->section_ids != NULL) {
            memcpy(mesh->section_ids, mappings->section_identities,
                   asset->section_count * sizeof(*mesh->section_ids));
        }
        status = sulfur_mesh_recalculate_bounds(mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_copy_sets(mesh, asset, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && asset->fog_depths != NULL) {
        status = sulfur_mesh_set_fog_depths(mesh,asset->fog_depths,asset->vertex_count);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_mesh_destroy(mesh);
        return status;
    }
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}
