#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

sulfur_status temp_acquire(sulfur_mesh_builder *builder, size_t bytes)
{
    if (bytes > builder->options.limits.max_temporary_bytes - builder->temporary_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    builder->temporary_bytes += bytes;
    if (builder->temporary_bytes > builder->peak_temporary_bytes) {
        builder->peak_temporary_bytes = builder->temporary_bytes;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status mesh_work(sulfur_mesh_builder *builder, uint64_t work)
{
    if (work > builder->options.limits.max_work - builder->work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    builder->work += work;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status grow_array(sulfur_mesh_builder *builder, const void *old, size_t old_count, size_t *capacity,
                                size_t requested, size_t width, void **out)
{
    *out = (void *)old;
    if (requested <= *capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t limit = SIZE_MAX / width;
    if (requested > limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t size = *capacity;
    if (size == 0U) {
        size = requested > 16U ? requested : 16U;
    }
    while (size < requested) {
        size = size > limit / 2U ? requested : size * 2U;
    }
    sulfur_status status = temp_acquire(builder, size * width);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    void *replacement = malloc(size * width);
    if (replacement == NULL) {
        builder->temporary_bytes -= size * width;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (old_count != 0U) {
        memcpy(replacement, old, old_count * width);
    }
    free((void *)old);
    builder->temporary_bytes -= *capacity * width;
    *capacity = size;
    *out = replacement;
    return SULFUR_STATUS_SUCCESS;
}

bool valid_build_options(const sulfur_mesh_build_options *options)
{
    const double pi = acos(-1.0);
    return options->deduplication >= SULFUR_MESH_DEDUP_EXACT && options->deduplication <= SULFUR_MESH_DEDUP_WELD &&
           options->normals >= SULFUR_MESH_NORMAL_KEEP &&
           options->normals <= SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH && options->crease_radians >= 0.0 &&
           options->crease_radians <= pi &&
           isfinite(options->polygon_planarity) && options->polygon_planarity >= 0 && options->polygon_planarity <= 1 &&
           (unsigned)options->polygon_policy <= SULFUR_POLYGON_NONPLANAR &&
           (options->deduplication != SULFUR_MESH_DEDUP_WELD ||
            (isfinite(options->weld_tolerance) && options->weld_tolerance > 0.0));
}

sulfur_status sulfur_mesh_builder_create(const sulfur_mesh_build_options *options,
                                         const sulfur_mesh_material *materials, uint32_t material_count,
                                         const sulfur_mesh_image *images, uint32_t image_count,
                                         sulfur_mesh_builder **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_mesh_build_options settings = options != NULL ? *options : (sulfur_mesh_build_options){0};
    if (!valid_build_options(&settings) || !materials_valid(materials, material_count, images, image_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    settings.limits = mesh_limits(&settings.limits);
    if (settings.limits.max_temporary_bytes < sizeof(sulfur_mesh_builder)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_mesh_builder *builder = calloc(1U, sizeof(*builder));
    if (builder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    builder->options = settings;
    builder->temporary_bytes = sizeof(*builder);
    builder->peak_temporary_bytes = sizeof(*builder);
    const sulfur_status status = mesh_metadata(materials, material_count, images, image_count,
                                               settings.limits.max_retained_bytes, &builder->metadata);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(builder);
        return status;
    }
    *out = builder;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_builder_get_memory(const sulfur_mesh_builder *builder, size_t *temporary_bytes,
    sulfur_mesh_memory *memory)
{
    if (builder == NULL || temporary_bytes == NULL || memory == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *temporary_bytes = builder->temporary_bytes;
    *memory = (sulfur_mesh_memory){.retained_bytes = builder->metadata->memory.retained_bytes,
        .peak_temporary_bytes = builder->peak_temporary_bytes};
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_mesh_builder_destroy(sulfur_mesh_builder *builder)
{
    if (builder == NULL) {
        return;
    }
    sulfur_mesh_destroy(builder->metadata);
    mesh_builder_free_vertices(builder, 0);
    free(builder->sets);
    free(builder->vertices);
    free(builder->corners);
    free(builder->sections);
    free(builder->section_ids);
    free(builder->table);
    free(builder);
}

static sulfur_status builder_section(sulfur_mesh_builder *builder, sulfur_mesh_section section, uint32_t identity)
{
    const uint32_t count = builder->section_count;
    if (builder->options.combine_sections && count != 0U && builder->section_ids[count - 1U] == identity &&
        sulfur_mesh_sections_compatible(&builder->sections[count - 1U], &section)) {
        builder->sections[count - 1U].index_count += section.index_count;
        return SULFUR_STATUS_SUCCESS;
    }
    if (count == builder->options.limits.max_sections) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *array;
    sulfur_status status = grow_array(builder, builder->sections, count, &builder->section_capacity,
                                      (size_t)count + 1U, sizeof(*builder->sections), &array);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    builder->sections = array;
    status = grow_array(builder, builder->section_ids, count, &builder->section_id_capacity, (size_t)count + 1U,
                        sizeof(*builder->section_ids), &array);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    builder->section_ids = array;
    sulfur_mesh *mesh = builder->metadata;
    const size_t old_bytes = mesh->memory.retained_bytes;
    struct mesh_string *old = mesh->strings;
    status = mesh_copy_string(mesh, section.object, &section.object);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_copy_string(mesh, section.group, &section.group);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        while (mesh->strings != old) {
            struct mesh_string *next = mesh->strings->next;
            free(mesh->strings);
            mesh->strings = next;
        }
        mesh->memory.retained_bytes = old_bytes;
        return status;
    }
    builder->sections[count] = section;
    builder->section_ids[count] = identity;
    ++builder->section_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_builder_append(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch)
{
    if (builder == NULL || builder->sealed || batch == NULL || batch->corner_count == 0U ||
        (batch->position_sources != NULL ? batch->position_source_count != batch->positions.count
                                         : batch->position_source_count != 0U) ||
        (batch->material != UINT32_MAX && batch->material >= builder->metadata->asset.material_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (batch->positions.count > builder->options.limits.max_source_vertices - builder->source_count ||
        builder->batch_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t initial_metadata = builder->metadata->memory.retained_bytes;
    struct mesh_string *initial_strings = builder->metadata->strings;
    const uint64_t initial_work = builder->work, initial_polygon_work = builder->polygon_work;
    const uint32_t vertices = builder->vertex_count, indices = builder->index_count, sets = builder->set_count;
    const sulfur_mesh_attribute *attributes[] = {&batch->positions, &batch->normals, &batch->texcoords,
                                                 &batch->colors, &batch->tangents};
    unsigned mask = builder->attributes;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = validate_attribute(builder, attributes[i], i);
        if (attributes[i]->data != NULL) {
            mask |= 1U << i;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_builder_register_sets(builder, batch);
    }
    struct topology_size size;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = size_topology(builder, batch, &size);
    }
    if (status == SULFUR_STATUS_SUCCESS && size.indices != 0) {
        void *array;
        status = grow_array(builder, builder->corners, indices, &builder->corner_capacity,
                            (size_t)indices + size.indices, sizeof(*builder->corners), &array);
        if (status == SULFUR_STATUS_SUCCESS) {
            builder->corners = array;
        }
    }
    const size_t scratch = (size_t)batch->attribute_set_count * sizeof(*builder->corner_attributes);
    if (status == SULFUR_STATUS_SUCCESS && scratch != 0) {
        status = temp_acquire(builder, scratch);
        if (status == SULFUR_STATUS_SUCCESS) {
            builder->corner_attributes = malloc(scratch);
            if (builder->corner_attributes == NULL) {
                builder->temporary_bytes -= scratch;
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = emit_batch(builder, batch, attributes, &size);
    }
    if (status == SULFUR_STATUS_SUCCESS && builder->options.preserve_unreferenced_vertices) {
        status = mesh_builder_retain_unreferenced(builder, batch, attributes, indices);
    }
    if (builder->corner_attributes != NULL) {
        free(builder->corner_attributes);
        builder->corner_attributes = NULL;
        builder->temporary_bytes -= scratch;
    }
    if (status == SULFUR_STATUS_SUCCESS && builder->index_count != indices) {
        const sulfur_mesh_section section = {.object = batch->object,
                                             .group = batch->group,
                                             .material = batch->material,
                                             .source = batch->source,
                                             .first_index = indices,
                                             .index_count = builder->index_count - indices,
                                             .topology = size.output};
        status = builder_section(builder, section, batch->section_identity);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        while (builder->metadata->strings != initial_strings) {
            struct mesh_string *string = builder->metadata->strings;
            builder->metadata->strings = string->next;
            free(string);
        }
        builder->metadata->memory.retained_bytes = initial_metadata;
        builder->work = initial_work;
        builder->polygon_work = initial_polygon_work;
        const bool modified = builder->vertex_count != vertices;
        mesh_builder_free_vertices(builder, vertices);
        builder->vertex_count = vertices;
        builder->set_count = sets;
        builder->index_count = indices;
        if (modified) {
            fill_table(builder);
        }
        return status;
    }
    builder->attributes = mask;
    builder->geometric_faces += size.faces;
    builder->source_count += batch->positions.count;
    ++builder->batch_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_builder_finish(sulfur_mesh_builder *builder, sulfur_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (builder == NULL || builder->sealed || builder->index_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *metadata = &builder->metadata->asset;
    sulfur_mesh *mesh = NULL;
    sulfur_status status = mesh_metadata(metadata->materials, metadata->material_count, metadata->images,
                                         metadata->image_count, builder->options.limits.max_retained_bytes, &mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    mesh->limits = builder->options.limits;
    status = mesh_attributes(mesh, builder->vertex_count, builder->attributes, true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_index_data(mesh, builder->index_count, builder->section_count, true, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_builder_store_sets(builder, mesh);
    }
    const bool origins =
        builder->options.retain_attribute_origins || builder->options.deduplication == SULFUR_MESH_DEDUP_SOURCE;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_mapping_data(mesh, builder->vertex_count, origins, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_copy_sections(mesh, builder->sections, builder->section_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
            unsigned char *output = mesh_attribute_data(&mesh->edit, i);
            if (output == NULL) {
                continue;
            }
            const size_t width = sulfur_geometry_attribute_widths[i];
            for (uint32_t j = 0U; j < builder->vertex_count; ++j) {
                memcpy(output + j * width, builder->vertices[j].values + attribute_offsets[i], width);
            }
        }
        for (uint32_t j = 0U; j < builder->vertex_count; ++j) {
            const struct build_vertex *vertex = &builder->vertices[j];
            mesh->vertices[j] = vertex->source;
            if (mesh->origins != NULL) {
                mesh->origins[j] = (sulfur_mesh_vertex_origin){vertex->batch,
                                                               vertex->attribute_ids[POSITION],
                                                               vertex->attribute_ids[NORMAL],
                                                               vertex->attribute_ids[TEXCOORD],
                                                               vertex->attribute_ids[COLOR],
                                                               vertex->attribute_ids[TANGENT]};
            }
        }
        for (uint32_t i = 0U; i < builder->index_count; ++i) {
            mesh->edit.indices[i] = builder->corners[i].vertex;
            mesh->corners[i] = builder->corners[i].source;
        }
        memcpy(mesh->section_ids, builder->section_ids, builder->section_count * sizeof(*mesh->section_ids));
        if (builder->options.normals != SULFUR_MESH_NORMAL_KEEP) {
            const uint64_t work = builder->work;
            status = generate_mesh_normals(mesh, builder->options.normals, builder->options.crease_radians, NULL,
                                           0U, builder, NULL);
            builder->work = work;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_recalculate_bounds(mesh);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_mesh_destroy(mesh);
        return status;
    }
    builder->sealed = true;
    mesh->memory.peak_temporary_bytes = builder->peak_temporary_bytes;
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_build(const sulfur_mesh_batch *batch, const sulfur_mesh_build_options *options,
                                const sulfur_mesh_material *materials, uint32_t material_count,
                                const sulfur_mesh_image *images, uint32_t image_count, sulfur_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_mesh_builder *builder = NULL;
    sulfur_status status =
        sulfur_mesh_builder_create(options, materials, material_count, images, image_count, &builder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_append(builder, batch);
    }
    if (status == SULFUR_STATUS_SUCCESS && (builder->index_count != 0 || !builder->options.skip_invalid_polygon_faces)) {
        status = sulfur_mesh_builder_finish(builder, out);
    }
    sulfur_mesh_builder_destroy(builder);
    return status;
}
