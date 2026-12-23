#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

sulfur_status generate_mesh_normals(sulfur_mesh *mesh, sulfur_mesh_normal_mode mode, double crease,
                                           const uint32_t *groups, size_t group_count, sulfur_mesh_builder *builder,
                                           uint32_t **new_to_old)
{
    const bool missing = mode == SULFUR_MESH_NORMAL_MISSING_FLAT || mode == SULFUR_MESH_NORMAL_MISSING_SMOOTH;
    const bool smooth = mode == SULFUR_MESH_NORMAL_MISSING_SMOOTH || mode == SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH;
    if (new_to_old != NULL) {
        *new_to_old = NULL;
    }
    if (mode < SULFUR_MESH_NORMAL_MISSING_FLAT || mode > SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH ||
        !(crease >= 0.0 && crease <= acos(-1.0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *asset = &mesh->asset;
    uint32_t triangle_indices = 0U;
    for (uint32_t i = 0U; i < asset->section_count; ++i) {
        if (asset->sections[i].topology == SULFUR_MESH_TRIANGLES) {
            triangle_indices += asset->sections[i].index_count;
        }
    }
    if ((groups != NULL ? group_count != triangle_indices / 3U : group_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (triangle_indices == 0U || (missing && asset->normals != NULL)) {
        bool needs = false;
        for (uint32_t i = 0U; missing && triangle_indices != 0U && i < asset->vertex_count && !needs; ++i) {
            needs = !nonzero3(asset->normals[i]);
        }
        if (!needs) {
            if (new_to_old == NULL) {
                return SULFUR_STATUS_SUCCESS;
            }
            uint32_t *identity = calloc(asset->vertex_count, sizeof(*identity));
            if (identity == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (uint32_t i = 0U; i < asset->vertex_count; ++i) {
                identity[i] = i;
            }
            *new_to_old = identity;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    const uint64_t map_count = (uint64_t)asset->vertex_count + triangle_indices;
    if (map_count > UINT32_MAX || map_count > SIZE_MAX / (sizeof(uint32_t) + sizeof(sulfur_vec3f)) ||
        !allocation_fits(triangle_indices, 192U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t vertex_scratch = (size_t)map_count * (sizeof(uint32_t) + sizeof(sulfur_vec3f));
    const size_t triangle_scratch = (size_t)triangle_indices * 192U;
    if (vertex_scratch > SIZE_MAX - triangle_scratch) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t scratch = vertex_scratch + triangle_scratch;
    unsigned log = 1U;
    for (uint32_t n = triangle_indices; n > 1U; n >>= 1U) {
        ++log;
    }
    const uint64_t work = (uint64_t)triangle_indices * (8U + 4U * log);
    if (scratch > mesh->limits.max_temporary_bytes || work > mesh->limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (builder != NULL) {
        status = mesh_work(builder, work);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = temp_acquire(builder, scratch);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    uint32_t *indices = calloc(triangle_indices, sizeof(*indices));
    uint32_t *face_ids = builder != NULL ? calloc(triangle_indices / 3U, sizeof(*face_ids)) : NULL;
    uint32_t *smoothing = builder != NULL ? calloc(triangle_indices / 3U, sizeof(*smoothing)) : NULL;
    uint32_t *positions = mesh->vertices != NULL ? calloc(asset->vertex_count, sizeof(*positions)) : NULL;
    uint32_t *domains = mesh->vertices != NULL ? calloc(asset->vertex_count, sizeof(*domains)) : NULL;
    uint32_t *choices = calloc(map_count, sizeof(*choices));
    sulfur_vec3f *normals = calloc(map_count, sizeof(*normals));
    sulfur_surface_normals generated = {0};
    uint32_t *islands = NULL;
    if (indices == NULL || (builder != NULL && (face_ids == NULL || smoothing == NULL)) ||
        (mesh->vertices != NULL && (positions == NULL || domains == NULL)) || choices == NULL || normals == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto finish_normals;
    }
    for (uint32_t i = 0U; i < asset->vertex_count; ++i) {
        choices[i] = i;
        if (positions != NULL) {
            positions[i] = mesh->vertices[i].position;
            domains[i] = mesh->vertices[i].boundary;
        }
    }
    uint32_t cursor = 0U;
    for (uint32_t i = 0U; i < asset->section_count; ++i) {
        const sulfur_mesh_section section = asset->sections[i];
        if (section.topology != SULFUR_MESH_TRIANGLES) {
            continue;
        }
        memcpy(indices + cursor, asset->indices + section.first_index, section.index_count * sizeof(*indices));
        if (builder != NULL) {
            for (uint32_t j = 0U; j < section.index_count; j += 3U) {
                const struct build_corner *corner = &builder->corners[section.first_index + j];
                face_ids[(cursor + j) / 3U] = corner->geometric_face;
                smoothing[(cursor + j) / 3U] = corner->smoothing_group;
            }
        }
        cursor += section.index_count;
    }

    const sulfur_surface_normal_description description = {.positions = asset->positions,
                                                    .vertex_count = asset->vertex_count,
                                                    .indices = indices,
                                                    .index_count = triangle_indices,
                                                    .position_ids = positions,
                                                    .face_ids = face_ids,
                                                    .smooth = smooth,
                                                    .crease_radians = crease,
                                                    .smoothing_groups = builder != NULL ? smoothing : groups,
                                                    .position_domains = domains,
                                                    .allow_degenerate = builder == NULL ||
                                                        !builder->options.reject_degenerate_primitives,
                                                    .smooth_by_position = builder != NULL &&
                                                        builder->options.smooth_by_position};
    status = sulfur_surface_normals_generate(&description, &generated);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto finish_normals;
    }
    islands = calloc(generated.vertex_count, sizeof(*islands));
    if (islands == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto finish_normals;
    }

    uint32_t vertex_count = asset->vertex_count;
    for (uint32_t i = 0U; i < generated.vertex_count; ++i) {
        const uint32_t original = generated.source_vertices[i];
        const bool explicit_normal = missing && asset->normals != NULL && nonzero3(asset->normals[original]);
        uint32_t output = original;
        if (!explicit_normal) {
            if (nonzero3(normals[original])) {
                output = vertex_count++;
            }
            choices[output] = original;
            normals[output] = generated.normals[i];
        }
        islands[i] = output;
    }
    if (vertex_count > mesh->limits.max_vertices) {
        status = SULFUR_STATUS_INVALID_RANGE;
        goto finish_normals;
    }
    sulfur_mesh replacement;
    status = remapped_data(mesh, choices, vertex_count, true, &replacement);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0U; i < generated.vertex_count; ++i) {
            const uint32_t output = islands[i];
            if (nonzero3(normals[output])) {
                replacement.normal_domains[output] = i + 1U;
            }
        }
        for (uint32_t i = 0U; i < vertex_count; ++i) {
            if (nonzero3(normals[i])) {
                replacement.edit.normals[i] = normals[i];
            }
        }
        cursor = 0U;
        for (uint32_t i = 0U; i < asset->section_count; ++i) {
            const sulfur_mesh_section section = asset->sections[i];
            if (section.topology != SULFUR_MESH_TRIANGLES) {
                continue;
            }
            for (uint32_t j = 0U; j < section.index_count; ++j) {
                mesh->edit.indices[section.first_index + j] = islands[generated.indices[cursor++]];
            }
        }
        take_vertex_data(mesh, &replacement);
        if (new_to_old != NULL) {
            *new_to_old = choices;
            choices = NULL;
        }
    }

finish_normals:
    sulfur_surface_normals_destroy(&generated);
    free(indices);
    free(face_ids);
    free(smoothing);
    free(positions);
    free(domains);
    free(choices);
    free(normals);
    free(islands);
    if (builder != NULL) {
        builder->temporary_bytes -= scratch;
    }
    return status;
}

sulfur_status sulfur_mesh_generate_normals(sulfur_mesh *mesh, sulfur_mesh_normal_mode mode, double crease,
                                           const uint32_t *smoothing_groups, size_t group_count,
                                           uint32_t **new_to_old)
{
    if (new_to_old != NULL) {
        *new_to_old = NULL;
    }
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return generate_mesh_normals(mesh, mode, crease, smoothing_groups, group_count, NULL, new_to_old);
}

static sulfur_status deformed_normals(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    const sulfur_vec3f *current_normals, sulfur_vec3f *normals, uint32_t count, bool polygons)
{
    if (mesh == NULL || positions == NULL || current_normals == NULL || normals == NULL ||
        count != mesh->asset.vertex_count || (polygons && mesh->corners == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t *domains = mesh->normal_domains;
    const uint32_t *vertices = mesh->asset.indices;
    if (domains == NULL) {
        memmove(normals, current_normals, count * sizeof(*normals));
        return SULFUR_STATUS_SUCCESS;
    }
    enum {LOCAL_DOMAINS = 256};
    const size_t entries = (size_t)count + 1U;
    const size_t width = sizeof(sulfur_vec3d) + sizeof(uint32_t);
    if (entries > mesh->limits.max_temporary_bytes / width) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3d local_sums[LOCAL_DOMAINS] = {0};
    uint32_t local_marks[LOCAL_DOMAINS] = {0};
    void *scratch = entries > LOCAL_DOMAINS ? calloc(entries, width) : NULL;
    if (entries > LOCAL_DOMAINS && scratch == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_vec3d *sums = scratch != NULL ? scratch : local_sums;
    uint32_t *marks = scratch != NULL ? (void *)(sums + entries) : local_marks;
    for (uint32_t s = 0; s < mesh->asset.section_count; ++s) {
        const sulfur_mesh_section *section = &mesh->asset.sections[s];
        if (section->topology != SULFUR_MESH_TRIANGLES) continue;
        const uint32_t limit = section->first_index + section->index_count;
        for (uint32_t first = section->first_index; first < limit;) {
            const sulfur_mesh_corner_source identity = polygons ? mesh->corners[first] : (sulfur_mesh_corner_source){0};
            uint32_t end = first;
            sulfur_vec3d area = {0};
            do {
                const sulfur_vec3f points[] = {positions[vertices[end]], positions[vertices[end + 1U]],
                    positions[vertices[end + 2U]]};
                sulfur_vec3d triangle;
                if (sulfur_face_area_f32(points, 3, &triangle) == SULFUR_STATUS_SUCCESS) {
                    area = sulfur_vec3d_add(area, triangle);
                }
                end += 3;
            } while (polygons && end < limit && mesh->corners[end].batch == identity.batch &&
                mesh->corners[end].face == identity.face);
            for (uint32_t i = first; i < end; ++i) {
                const uint32_t domain = domains[vertices[i]];
                if (domain != 0 && (!polygons || marks[domain] != first + 1U)) {
                    marks[domain] = first + 1U;
                    sums[domain] = sulfur_vec3d_add(sums[domain], area);
                }
            }
            first = end;
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        sulfur_vec3d unit;
        normals[i] = domains[i] != 0 && sulfur_vec3d_normalize(sums[domains[i]], &unit) == SULFUR_STATUS_SUCCESS ?
            (sulfur_vec3f){(float)unit.x, (float)unit.y, (float)unit.z} : current_normals[i];
    }
    free(scratch);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_deformed_polygon_normals(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    const sulfur_vec3f *current_normals, sulfur_vec3f *normals, uint32_t count)
{
    return deformed_normals(mesh, positions, current_normals, normals, count, true);
}

sulfur_status sulfur_mesh_deformed_normals(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    const sulfur_vec3f *current_normals, sulfur_vec3f *normals, uint32_t count)
{
    return deformed_normals(mesh, positions, current_normals, normals, count, false);
}

sulfur_status sulfur_mesh_map_vertex_vectors_ex(const sulfur_mesh_mappings *mappings, const double *source,
    size_t source_count, sulfur_mesh_vector_mapping kind, sulfur_vec3d origin, const sulfur_vec3f *fallback,
    sulfur_vec3f *output, uint32_t count)
{
    if (mappings == NULL || source == NULL || output == NULL || source_count > SIZE_MAX / (3U * sizeof(*source)) ||
        count != mappings->vertex_count || kind < SULFUR_MESH_VECTOR_POSITION || kind > SULFUR_MESH_VECTOR_UNIT_NORMAL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (mappings->attribute_origins == NULL) return SULFUR_STATUS_UNSUPPORTED;
    const bool normal = kind != SULFUR_MESH_VECTOR_POSITION;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_mesh_vertex_origin mapping = mappings->attribute_origins[i];
        const size_t index = normal ? mapping.normal : mapping.position;
        if (index == UINT32_MAX && fallback != NULL) {
            output[i] = fallback[i];
            continue;
        }
        if (index >= source_count) return SULFUR_STATUS_INVALID_RANGE;
        const double *v = source + 3U * index;
        const sulfur_vec3d value = normal ? (sulfur_vec3d){v[0],v[1],v[2]} :
            (sulfur_vec3d){v[0]-origin.x,v[1]-origin.y,v[2]-origin.z};
        if (!(fabs(value.x) <= FLT_MAX && fabs(value.y) <= FLT_MAX && fabs(value.z) <= FLT_MAX)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const sulfur_vec3f converted = {(float)value.x, (float)value.y, (float)value.z};
        if (kind == SULFUR_MESH_VECTOR_UNIT_NORMAL) {
            const sulfur_status status = sulfur_vec3f_normalize(converted,&output[i]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else {
            output[i] = converted;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_map_vertex_vectors(const sulfur_mesh *mesh, const double *source, size_t source_count,
    bool normal, sulfur_vec3d origin, sulfur_vec3f *output, uint32_t count)
{
    if (mesh == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_mesh_mappings mappings = {.vertex_count = mesh->asset.vertex_count, .attribute_origins = mesh->origins};
    return sulfur_mesh_map_vertex_vectors_ex(&mappings,source,source_count,
        normal ? SULFUR_MESH_VECTOR_UNIT_NORMAL : SULFUR_MESH_VECTOR_POSITION,origin,NULL,output,count);
}
