#include "mesh_internal.h"

#include <stdlib.h>

sulfur_mesh_map sulfur_mesh_map_default(void)
{
    return (sulfur_mesh_map){
        .image = UINT32_MAX, .scale = {1, 1}, .value_gain = 1.f, .strength = 1.f, .depth_scale = 1.f};
}

sulfur_status sulfur_mesh_map_set_texture(sulfur_mesh_map *map, const sulfur_texture_resource *texture)
{
    if (map == NULL || (texture != NULL &&
        (texture->image == UINT32_MAX || !sulfur_texture_sampler_valid(texture->sampler)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    map->texture = texture;
    map->enabled = texture != NULL;
    map->image = texture != NULL ? texture->image : UINT32_MAX;
    map->sampler = texture != NULL ? texture->sampler : (sulfur_texture_sampler){0};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_mesh_material sulfur_mesh_material_default(sulfur_shading_model shading)
{
    const sulfur_mesh_map empty = sulfur_mesh_map_default();
    sulfur_mesh_material material = {
        .shading = shading, .diffuse = {1.f, 1.f, 1.f}, .opacity = 1.f,
        .coverage_explicit = true, .double_sided_explicit = true, .alpha_cutoff = .5f,
        .diffuse_map = empty, .opacity_map = empty, .bump_map = empty,
        .ambient_map = empty, .specular_map = empty, .shininess_map = empty,
        .emissive_map = empty, .normal_map = empty, .displacement_map = empty,
        .pbr = {.roughness = 1.f, .specular_reflectance = .04f, .emissive_intensity = 1.f,
            .occlusion = 1.f, .normal_strength = 1.f, .alpha_cutoff = .5f,
            .metallic_map = empty, .roughness_map = empty, .occlusion_map = empty,
            .emissive_map = empty, .normal_map = empty},
    };
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        material.reflection_maps[i] = empty;
    }
    material.pbr.layers.clearcoat_normal_strength = 1.f;
    material.pbr.layers.optics = sulfur_pbr_optics_default();
    for (size_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        material.pbr.layer_maps[i] = empty;
    }
    return material;
}

static bool unit_interval(float value)
{
    return value >= 0.f && value <= 1.f;
}

static sulfur_status validate_map(const sulfur_mesh_map *map, uint32_t image_count)
{
    if (map->texture != NULL && (map->texture->image != map->image ||
        (!map->enabled && (map->options & SULFUR_MESH_MAP_DYNAMIC_IMAGE) == 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (map->image == UINT32_MAX) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (map->image >= image_count || map->channel < SULFUR_TEXTURE_LUMINANCE ||
        (unsigned)map->wrap_u > SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT || (unsigned)map->wrap_v > SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT ||
        map->channel > SULFUR_TEXTURE_ALPHA || !sulfur_texture_sampler_valid(map->sampler) || !sulfur_texture_transform_valid(map->uv_transform) ||
        ((map->options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U &&
            (!isfinite(map->value_base) || !isfinite(map->value_gain))) ||
        ((map->options & SULFUR_MESH_MAP_STRENGTH) != 0U && !isfinite(map->strength))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_material_validate(const sulfur_mesh_material *material, uint32_t image_count)
{
    if (material == NULL || material->shading < SULFUR_SHADING_UNLIT || material->shading > SULFUR_SHADING_PBR ||
        material->color_encoding < SULFUR_COLOR_SRGB || material->color_encoding > SULFUR_COLOR_LINEAR ||
        !sulfur_appearance_color_valid(material->ambient) || !sulfur_appearance_color_valid(material->diffuse) ||
        !sulfur_appearance_color_valid(material->specular) || !sulfur_appearance_color_valid(material->emissive) ||
        !isfinite(material->shininess) || material->shininess < 0.f || !unit_interval(material->opacity) ||
        (material->ambient_intensity_explicit && !unit_interval(material->ambient_intensity)) ||
        (material->normalized_shininess_explicit && !unit_interval(material->normalized_shininess))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool pbr = material->shading == SULFUR_SHADING_PBR;
    const sulfur_coverage coverage = material->coverage_explicit ? material->coverage : material->pbr.coverage;
    const float cutoff = material->coverage_explicit ? material->alpha_cutoff : material->pbr.alpha_cutoff;
    if ((pbr || material->coverage_explicit) &&
        (!isfinite(cutoff) || cutoff < 0.f || coverage < SULFUR_COVERAGE_OPAQUE || coverage > SULFUR_COVERAGE_BLENDED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_pbr_material *properties = &material->pbr;
    if (pbr && (!unit_interval(properties->metallic) || !unit_interval(properties->roughness) ||
        !unit_interval(properties->specular_reflectance) || !unit_interval(properties->occlusion) ||
        !isfinite(properties->emissive_intensity) || properties->emissive_intensity < 0.f ||
        !isfinite(properties->normal_strength) || !sulfur_pbr_layers_valid(&properties->layers))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->opacity_map, &material->bump_map,
        &properties->metallic_map, &properties->roughness_map, &properties->occlusion_map,
        &properties->emissive_map, &properties->normal_map,
        &material->ambient_map, &material->specular_map, &material->shininess_map,
        &material->emissive_map, &material->normal_map, &material->displacement_map};
    for (size_t i = 0U; i < sizeof(maps) / sizeof(maps[0]); ++i) {
        const sulfur_mesh_map *map = maps[i];
        if ((i >= 3U && i < 8U && !pbr) ||
            ((i == 2U || i >= 8U) && !map->enabled && map->path == NULL)) {
            continue;
        }
        const sulfur_status status = validate_map(map, image_count);
        if (status != SULFUR_STATUS_SUCCESS && (i != 13U || status != SULFUR_STATUS_UNSUPPORTED)) {
            return status;
        }
    }
    for (size_t i = 0U; pbr && i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        const sulfur_mesh_map *map = &properties->layer_maps[i];
        if (map->enabled || map->path != NULL || map->texture != NULL) {
            const sulfur_status status = validate_map(map, image_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        const sulfur_mesh_map *map = &material->reflection_maps[i];
        if ((map->enabled || map->path != NULL) && map->image != UINT32_MAX && map->image >= image_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool mesh_same_string(const char *a, const char *b)
{
    return a == b || (a != NULL && b != NULL && strcmp(a, b) == 0);
}

bool sulfur_mesh_sections_compatible(const sulfur_mesh_section *first, const sulfur_mesh_section *second)
{
    return first != NULL && second != NULL && first->material == second->material && first->double_sided == second->double_sided &&
           first->vertex_color_replaces_diffuse == second->vertex_color_replaces_diffuse &&
           first->vertex_alpha_replaces_opacity == second->vertex_alpha_replaces_opacity &&
           first->vertex_color_linear == second->vertex_color_linear &&
           first->material_sidedness == second->material_sidedness &&
           first->unlit_uses_emissive == second->unlit_uses_emissive &&
           first->has_back_material == second->has_back_material &&
           (!first->has_back_material || first->back_material == second->back_material) &&
           first->single_sided == second->single_sided &&
           first->source.present == second->source.present &&
           (!first->source.present || (first->source.mesh == second->source.mesh &&
               first->source.primitive == second->source.primitive && first->source.material == second->source.material &&
               first->source.morph_target_count == second->source.morph_target_count)) &&
           first->topology == second->topology && first->first_index <= second->first_index &&
           first->index_count == second->first_index - first->first_index &&
           mesh_same_string(first->object, second->object) && mesh_same_string(first->group, second->group);
}

sulfur_status sulfur_mesh_asset_from_primitive(const sulfur_primitive_mesh *mesh, sulfur_mesh_section *sections,
                                              uint32_t section_capacity, sulfur_mesh_asset *asset)
{
    static const char *const groups[] = {
        [SULFUR_PRIMITIVE_SURFACE] = "Surface",
        [SULFUR_PRIMITIVE_POSITIVE_X] = "+X",
        [SULFUR_PRIMITIVE_NEGATIVE_X] = "-X",
        [SULFUR_PRIMITIVE_POSITIVE_Y] = "+Y",
        [SULFUR_PRIMITIVE_NEGATIVE_Y] = "-Y",
        [SULFUR_PRIMITIVE_POSITIVE_Z] = "+Z",
        [SULFUR_PRIMITIVE_NEGATIVE_Z] = "-Z",
        [SULFUR_PRIMITIVE_FRONT] = "Front",
        [SULFUR_PRIMITIVE_BACK] = "Back",
        [SULFUR_PRIMITIVE_DISK] = "Disk",
        [SULFUR_PRIMITIVE_SIDE] = "Side",
        [SULFUR_PRIMITIVE_TOP] = "Top",
        [SULFUR_PRIMITIVE_BOTTOM] = "Bottom",
        [SULFUR_PRIMITIVE_ELEVATION] = "Elevation",
    };
    if (mesh == NULL || asset == NULL || sections == NULL || mesh->sections == NULL || mesh->section_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (section_capacity < mesh->section_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        const unsigned role = mesh->sections[i].surface;
        sections[i] = (sulfur_mesh_section){.geometry = mesh->sections[i].geometry, .material = UINT32_MAX,
            .group = role < sizeof(groups) / sizeof(*groups) ? groups[role] : NULL};
    }
    *asset = (sulfur_mesh_asset){.geometry = mesh->geometry, .sections = sections, .section_count = mesh->section_count};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_asset_recalculate_bounds(sulfur_mesh_asset *asset)
{
    if (asset == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_mesh_bounds_f32(asset->positions, asset->vertex_count, &asset->bounds);
}

bool sulfur_mesh_section_valid(const sulfur_mesh_asset *asset, const sulfur_mesh_section *section)
{
    if (asset == NULL || section == NULL) {
        return false;
    }
    const uint32_t stride = section_stride(section->topology);
    return stride != 0U && section->first_index < asset->index_count && section->index_count != 0U &&
           section->index_count <= asset->index_count - section->first_index &&
           section->index_count % stride == 0U &&
           (section->material == UINT32_MAX || section->material < asset->material_count) &&
           (!section->single_sided || (section->topology == SULFUR_MESH_TRIANGLES && !section->double_sided)) &&
           (!section->has_back_material ||
            (section->topology == SULFUR_MESH_TRIANGLES && section->back_material < asset->material_count));
}

struct quality_edge {
    uint32_t low, high;
    bool forward;
};

static int compare_edges(const void *left, const void *right)
{
    const struct quality_edge *a = left, *b = right;
    if (a->low != b->low) {
        return a->low < b->low ? -1 : 1;
    }
    return (a->high > b->high) - (a->high < b->high);
}

static uint64_t asset_vertex_hash(const sulfur_mesh_asset *asset, const sulfur_vec4f *tangents, uint32_t index)
{
    const sulfur_vec3f p = asset->positions[index];
    uint64_t hash = sulfur_mesh_hash_word(
        sulfur_mesh_hash_word(sulfur_mesh_hash_word(UINT64_C(0x837d91cf), sulfur_mesh_float_key(p.x)),
                              sulfur_mesh_float_key(p.y)),
        sulfur_mesh_float_key(p.z));
    if (asset->normals != NULL) {
        const sulfur_vec3f n = asset->normals[index];
        hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(n.x)),
                                                           sulfur_mesh_float_key(n.y)),
                                     sulfur_mesh_float_key(n.z));
    }
    if (asset->texcoords != NULL) {
        const sulfur_vec2f uv = asset->texcoords[index];
        hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(uv.x)),
                                     sulfur_mesh_float_key(uv.y));
    }
    if (asset->colors != NULL) {
        const sulfur_vec4f c = asset->colors[index];
        hash = sulfur_mesh_hash_word(
            sulfur_mesh_hash_word(sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(c.x)),
                                                        sulfur_mesh_float_key(c.y)),
                                  sulfur_mesh_float_key(c.z)),
            sulfur_mesh_float_key(c.w));
    }
    if (tangents != NULL) {
        const sulfur_vec4f t = tangents[index];
        hash = sulfur_mesh_hash_word(
            sulfur_mesh_hash_word(sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(t.x)),
                                                        sulfur_mesh_float_key(t.y)),
                                  sulfur_mesh_float_key(t.z)),
            sulfur_mesh_float_key(t.w));
    }
    if (asset->fog_depths != NULL) {
        hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(asset->fog_depths[index]));
    }
    for (uint32_t set = 0; set < asset->attribute_set_count; ++set) {
        const sulfur_mesh_attribute_set *attribute = &asset->attribute_sets[set];
        const size_t width = attribute->kind == SULFUR_MESH_TEXCOORD ? 2 : 4;
        const float *components = (const float *)attribute->data + index * width;
        for (size_t j = 0; j < width; ++j) {
            hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(components[j]));
        }
    }
    return hash_finish(hash);
}

static bool vec4_equal(sulfur_vec4f a, sulfur_vec4f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

static bool asset_vertex_equal(const sulfur_mesh_asset *asset, const sulfur_vec4f *tangents, uint32_t a, uint32_t b)
{
    if (!vec3_equal(asset->positions[a], asset->positions[b]) ||
        (asset->normals != NULL && !vec3_equal(asset->normals[a], asset->normals[b])) ||
        (asset->texcoords != NULL &&
            (asset->texcoords[a].x != asset->texcoords[b].x || asset->texcoords[a].y != asset->texcoords[b].y)) ||
        (asset->colors != NULL && !vec4_equal(asset->colors[a], asset->colors[b])) ||
        (tangents != NULL && !vec4_equal(tangents[a], tangents[b])) ||
        (asset->fog_depths != NULL && asset->fog_depths[a] != asset->fog_depths[b])) {
        return false;
    }
    for (uint32_t i = 0; i < asset->attribute_set_count; ++i) {
        const sulfur_mesh_attribute_set *attribute = &asset->attribute_sets[i];
        const size_t width = attribute->kind == SULFUR_MESH_TEXCOORD ? 2 : 4;
        const float *data = attribute->data;
        for (size_t component = 0; component < width; ++component) {
            if (data[a * width + component] != data[b * width + component]) {
                return false;
            }
        }
    }
    return true;
}

static sulfur_status check_quality(const sulfur_mesh_asset *asset, const sulfur_mesh_mappings *mappings,
                                   sulfur_mesh_quality *quality)
{
    const size_t capacity = hash_capacity(asset->vertex_count);
    if (capacity == 0U || capacity > SIZE_MAX / sizeof(struct mesh_slot) ||
        !allocation_fits(asset->index_count, sizeof(struct quality_edge))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct mesh_slot *table = calloc(capacity, sizeof(*table));
    struct quality_edge *edges = calloc(asset->index_count, sizeof(*edges));
    bool *referenced = calloc(asset->vertex_count, sizeof(*referenced));
    if (table == NULL || edges == NULL || referenced == NULL) {
        free(table);
        free(edges);
        free(referenced);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < asset->index_count; ++i) {
        referenced[asset->indices[i]] = true;
    }
    for (uint32_t i = 0U; i < asset->vertex_count; ++i) {
        quality->unreferenced_vertices += !referenced[i];
    }
    const sulfur_vec4f *tangents = mappings != NULL && mappings->tangents != NULL ? mappings->tangents : asset->tangents;
    for (uint32_t i = 0U; i < asset->vertex_count; ++i) {
        const uint64_t hash = asset_vertex_hash(asset, tangents, i);
        size_t slot = (size_t)hash & (capacity - 1U);
        while (table[slot].entry != 0U &&
               (table[slot].hash != hash || !asset_vertex_equal(asset, tangents, i, table[slot].entry - 1U))) {
            slot = (slot + 1U) & (capacity - 1U);
        }
        if (table[slot].entry == 0U) {
            table[slot] = (struct mesh_slot){hash, i + 1U};
        } else {
            ++quality->duplicate_vertices;
        }
    }
    size_t edge_count = 0U;
    const sulfur_mesh_vertex_source *vertex_sources = mappings != NULL ? mappings->vertices : NULL;
    for (uint32_t i = 0U; i < asset->section_count; ++i) {
        const sulfur_mesh_section section = asset->sections[i];
        if (section.topology == SULFUR_MESH_LINES) {
            for (uint32_t j = 0; j < section.index_count; j += 2) {
                const uint32_t *line = asset->indices + section.first_index + j;
                quality->degenerate_lines += vec3_equal(asset->positions[line[0]], asset->positions[line[1]]);
            }
        }
        if (section.topology != SULFUR_MESH_TRIANGLES) {
            continue;
        }
        for (uint32_t j = 0U; j < section.index_count; j += 3U) {
            const uint32_t *triangle = asset->indices + section.first_index + j;
            if (triangle_degenerate(asset->positions[triangle[0]], asset->positions[triangle[1]],
                                    asset->positions[triangle[2]])) {
                ++quality->degenerate_triangles;
                continue;
            }
            for (unsigned k = 0U; k < 3U; ++k) {
                const uint32_t a = triangle[k], b = triangle[(k + 1U) % 3U];
                const uint32_t x = vertex_sources != NULL ? vertex_sources[a].position : a;
                const uint32_t y = vertex_sources != NULL ? vertex_sources[b].position : b;
                edges[edge_count++] = (struct quality_edge){x < y ? x : y, x < y ? y : x, x < y};
            }
        }
    }
    qsort(edges, edge_count, sizeof(*edges), compare_edges);
    for (size_t i = 0U; i < edge_count;) {
        size_t next = i + 1U;
        while (next < edge_count && edges[next].low == edges[i].low && edges[next].high == edges[i].high) {
            ++next;
        }
        if (next - i == 1U) {
            ++quality->boundary_edges;
        }
        if (next - i > 2U) {
            ++quality->nonmanifold_edges;
        }
        if (next - i == 2U && edges[i].forward == edges[i + 1U].forward) {
            ++quality->inconsistent_edges;
        }
        i = next;
    }
    free(table);
    free(edges);
    free(referenced);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mesh_asset_validate(const sulfur_mesh_asset *asset, const sulfur_mesh_validation *validation,
                                         sulfur_mesh_quality *quality)
{
    if (quality != NULL) {
        *quality = (sulfur_mesh_quality){0};
    }
    const uint32_t checks = validation != NULL ? validation->checks : 0U;
    if ((checks & ~(SULFUR_MESH_CHECK_BOUNDS | SULFUR_MESH_CHECK_GEOMETRY)) != 0U ||
        ((checks & SULFUR_MESH_CHECK_GEOMETRY) != 0U && quality == NULL) || asset == NULL ||
        asset->positions == NULL || asset->vertex_count == 0U || asset->indices == NULL ||
        asset->index_count == 0U || asset->sections == NULL || asset->section_count == 0U ||
        !materials_valid(asset->materials, asset->material_count, asset->images, asset->image_count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status attribute_status = mesh_validate_sets(asset);
    if (attribute_status != SULFUR_STATUS_SUCCESS) {
        return attribute_status;
    }
    const sulfur_mesh_attribute_lengths *lengths = validation != NULL ? validation->lengths : NULL;
    if (lengths != NULL && (lengths->positions != asset->vertex_count ||
                            lengths->normals != (asset->normals != NULL ? asset->vertex_count : 0U) ||
                            lengths->texcoords != (asset->texcoords != NULL ? asset->vertex_count : 0U) ||
                            lengths->colors != (asset->colors != NULL ? asset->vertex_count : 0U) ||
                            (lengths->tangents != 0U && (lengths->tangents != asset->vertex_count ||
                                (asset->tangents == NULL && (validation->mappings == NULL ||
                                    validation->mappings->tangents == NULL)))) ||
                            (lengths->fog_depths != 0U && (asset->fog_depths == NULL || lengths->fog_depths != asset->vertex_count)))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_mesh_mappings *maps = validation != NULL ? validation->mappings : NULL;
    if (maps != NULL && (maps->vertex_count != asset->vertex_count || maps->corner_count != asset->index_count ||
                         maps->section_count != asset->section_count)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    uint32_t previous_end = 0U;
    for (uint32_t i = 0U; i < asset->section_count; ++i) {
        const sulfur_mesh_section *section = &asset->sections[i];
        if (!sulfur_mesh_section_valid(asset, section) || section->first_index < previous_end) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        previous_end = section->first_index + section->index_count;
    }
    for (uint32_t i = 0U; i < asset->index_count; ++i) {
        if (asset->indices[i] >= asset->vertex_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    const sulfur_vec4f *tangents = maps != NULL && maps->tangents != NULL ? maps->tangents : asset->tangents;
    for (uint32_t i = 0U; i < asset->vertex_count; ++i) {
        if (!finite3(asset->positions[i]) || (asset->normals != NULL && !finite3(asset->normals[i])) ||
            (asset->texcoords != NULL && (!isfinite(asset->texcoords[i].x) || !isfinite(asset->texcoords[i].y))) ||
            (asset->colors != NULL && !finite4(asset->colors[i])) ||
            (asset->fog_depths != NULL && !(asset->fog_depths[i] >= 0 && asset->fog_depths[i] <= 1)) ||
            (tangents != NULL && !mesh_valid_tangent(tangents[i])) ||
            (maps != NULL && maps->vertices != NULL && maps->vertices[i].position == UINT32_MAX)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if ((checks & SULFUR_MESH_CHECK_BOUNDS) != 0U) {
        sulfur_mesh_bounds expected;
        sulfur_status status = sulfur_mesh_bounds_f32(asset->positions, asset->vertex_count, &expected);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_mesh_bounds b = asset->bounds;
        if (!vec3_equal(b.box.min, expected.box.min) || !vec3_equal(b.box.max, expected.box.max) ||
            b.center.x != expected.center.x || b.center.y != expected.center.y || b.center.z != expected.center.z ||
            b.dimensions.x != expected.dimensions.x || b.dimensions.y != expected.dimensions.y ||
            b.dimensions.z != expected.dimensions.z || b.radius != expected.radius) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return (checks & SULFUR_MESH_CHECK_GEOMETRY) != 0U ? check_quality(asset, maps, quality)
                                                       : SULFUR_STATUS_SUCCESS;
}


sulfur_status sulfur_mesh_validate_polygon_positions(const sulfur_mesh *mesh, const sulfur_vec3f *positions,
    uint32_t vertex_count, bool reverse_winding)
{
    if (mesh == NULL || positions == NULL || vertex_count != mesh->asset.vertex_count || mesh->corners == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *asset = &mesh->asset;
    enum {LOCAL_CORNERS = 16};
    sulfur_vec3f local_points[LOCAL_CORNERS];
    uint32_t local_indices[3 * LOCAL_CORNERS];
    void *scratch = NULL;
    uint32_t allocated_corners = 0;
    uint64_t work = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t start = 0; start < asset->index_count;) {
        const sulfur_mesh_corner_source identity = mesh->corners[start];
        uint32_t end = start, first = UINT32_MAX, last = 0;
        do {
            const uint32_t corner = mesh->corners[end].corner;
            first = corner < first ? corner : first;
            last = corner > last ? corner : last;
            ++end;
        } while (end < asset->index_count && mesh->corners[end].batch == identity.batch &&
            mesh->corners[end].face == identity.face);
        if (last - first >= mesh->limits.max_polygon_size || end - start < 3 || (end - start) % 3 != 0) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const uint32_t count = last - first + 1U;
        if (count < 3 || 3U * (count - 2U) != end - start) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        sulfur_vec3f *points = local_points;
        uint32_t *indices = local_indices;
        const size_t width = sizeof(*points) + 3U * sizeof(*indices);
        if (count > LOCAL_CORNERS) {
            if (count > mesh->limits.max_temporary_bytes / width) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            if (count > allocated_corners) {
                void *larger = realloc(scratch, count * width);
                if (larger == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                scratch = larger;
                allocated_corners = count;
            }
            points = scratch;
            indices = (void *)(points + allocated_corners);
        }
        for (uint32_t i = 0; i < count; ++i) {
            points[i].x = NAN;
        }
        for (uint32_t i = start; i < end; i += 3) {
            for (uint32_t corner = 0; corner < 3; ++corner) {
                const uint32_t source = i + (reverse_winding && corner != 0 ? 3U - corner : corner);
                const uint32_t offset = mesh->corners[source].corner - first;
                points[offset] = positions[asset->indices[source]];
                indices[i - start + corner] = offset;
            }
        }
        const uint64_t remaining = mesh->limits.max_polygon_work - work;
        const size_t occupied = allocated_corners * width;
        if ((remaining == 0 && count > 3) || occupied == mesh->limits.max_temporary_bytes) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        const sulfur_polygon_options options = {.policy = SULFUR_POLYGON_NONPLANAR,
            .relative_planarity = 1e-5, .max_work = remaining,
            .max_temporary_bytes = mesh->limits.max_temporary_bytes - occupied,
            .existing_indices = indices, .existing_index_count = end - start};
        sulfur_polygon_result result;
        status = sulfur_polygon_triangulate_3d_ex_f32(points, count, &options, indices, end - start, &result);
        work += result.work;
        if (status != SULFUR_STATUS_SUCCESS) {
            if (result.failure != SULFUR_POLYGON_WORK_LIMIT && result.failure != SULFUR_POLYGON_MEMORY_LIMIT &&
                result.failure != SULFUR_POLYGON_ALLOCATION_FAILED && result.failure != SULFUR_POLYGON_NONFINITE) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
            }
            break;
        }
        start = end;
    }
    free(scratch);
    return status;
}

static void relocate_map(sulfur_mesh_map *map, const sulfur_mesh_map *base)
{
    map->path = base->path;
    map->texcoord_name = base->texcoord_name;
    map->texture = base->texture;
}

void sulfur_mesh_material_copy_references(sulfur_mesh_material *material, const sulfur_mesh_material *base)
{
    material->name = base->name;
    sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->opacity_map, &material->bump_map,
        &material->ambient_map, &material->specular_map, &material->shininess_map, &material->emissive_map,
        &material->normal_map, &material->displacement_map, &material->pbr.metallic_map,
        &material->pbr.roughness_map, &material->pbr.occlusion_map, &material->pbr.emissive_map,
        &material->pbr.normal_map};
    const sulfur_mesh_map *bases[] = {&base->diffuse_map, &base->opacity_map, &base->bump_map,
        &base->ambient_map, &base->specular_map, &base->shininess_map, &base->emissive_map,
        &base->normal_map, &base->displacement_map, &base->pbr.metallic_map,
        &base->pbr.roughness_map, &base->pbr.occlusion_map, &base->pbr.emissive_map,
        &base->pbr.normal_map};
    for (size_t i = 0U; i < sizeof(maps) / sizeof(maps[0]); ++i) relocate_map(maps[i], bases[i]);
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        relocate_map(&material->reflection_maps[i], &base->reflection_maps[i]);
    }
    for (size_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        relocate_map(&material->pbr.layer_maps[i], &base->pbr.layer_maps[i]);
    }
}

