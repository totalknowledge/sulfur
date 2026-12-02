#include "mesh_internal.h"
#include "src/math/geometry/mesh_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const unsigned attribute_components[] = {3U, 3U, 2U, 4U, 4U};
static const unsigned attribute_offsets[] = {0U, 3U, 6U, 8U, 12U};

struct mesh_string {
    struct mesh_string *next;
    char text[];
};

struct sulfur_mesh {
    sulfur_mesh_asset asset;
    sulfur_mesh_edit edit;
    float *fog_depths;
    sulfur_mesh_vertex_source *vertices;
    sulfur_mesh_vertex_origin *origins;
    uint32_t *normal_domains;
    sulfur_mesh_corner_source *corners;
    uint32_t *section_ids;
    sulfur_mesh_material *materials;
    sulfur_mesh_image *images;
    struct mesh_string *strings;
    sulfur_mesh_memory memory;
    size_t retained_limit;
};

struct build_vertex {
    float values[16], fog_depth;
    sulfur_mesh_vertex_source source;
    uint32_t attribute_ids[ATTRIBUTE_COUNT];
    uint32_t batch;
    uint32_t normal_domain;
    unsigned present;
};

struct build_corner {
    uint32_t vertex;
    uint32_t geometric_face;
    uint32_t smoothing_group;
    sulfur_mesh_corner_source source;
};

struct mesh_slot {
    uint64_t hash;
    uint32_t entry;
};

struct sulfur_mesh_builder {
    sulfur_mesh_build_options options;
    sulfur_mesh *metadata;
    struct build_vertex *vertices;
    struct build_corner *corners;
    sulfur_mesh_section *sections;
    uint32_t *section_ids;
    struct mesh_slot *table;
    size_t vertex_capacity, corner_capacity, section_capacity, section_id_capacity, table_capacity;
    size_t temporary_bytes, peak_temporary_bytes;
    uint32_t vertex_count, index_count, section_count;
    uint32_t batch_count, source_count, geometric_faces;
    uint64_t work;
    unsigned attributes;
    bool sealed;
};

static sulfur_mesh_limits mesh_limits(const sulfur_mesh_limits *limits)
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
    return resolved;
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
           first->unlit_uses_emissive == second->unlit_uses_emissive &&
           first->has_back_material == second->has_back_material &&
           (!first->has_back_material || first->back_material == second->back_material) &&
           first->single_sided == second->single_sided &&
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

sulfur_status sulfur_mesh_recalculate_bounds(sulfur_mesh *mesh)
{
    return mesh != NULL ? sulfur_mesh_asset_recalculate_bounds(&mesh->asset) : SULFUR_STATUS_INVALID_ARGUMENT;
}

static bool finite3(sulfur_vec3f p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}

static bool finite4(sulfur_vec4f p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z) && isfinite(p.w);
}

static bool nonzero3(sulfur_vec3f p)
{
    return p.x != 0.f || p.y != 0.f || p.z != 0.f;
}

static bool mesh_valid_tangent(sulfur_vec4f value)
{
    return finite4(value) && nonzero3((sulfur_vec3f){value.x, value.y, value.z}) &&
           (value.w == -1.f || value.w == 1.f);
}

static uint32_t section_stride(sulfur_mesh_topology topology)
{
    if (topology == SULFUR_MESH_TRIANGLES) {
        return 3U;
    }
    if (topology == SULFUR_MESH_LINES) {
        return 2U;
    }
    return topology == SULFUR_MESH_POINTS ? 1U : 0U;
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

static bool materials_valid(const sulfur_mesh_material *materials, uint32_t count, const sulfur_mesh_image *images,
                            uint32_t image_count)
{
    if ((count != 0U && materials == NULL) || (image_count != 0U && images == NULL)) {
        return false;
    }
    for (uint32_t i = 0U; i < image_count; ++i) {
        if (images[i].image == NULL) {
            return false;
        }
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (sulfur_mesh_material_validate(&materials[i], image_count) != SULFUR_STATUS_SUCCESS) {
            return false;
        }
    }
    return true;
}

static uint64_t hash_finish(uint64_t hash)
{
    hash ^= hash >> 33U;
    hash *= UINT64_C(0xff51afd7ed558ccd);
    return hash ^ (hash >> 33U);
}

static sulfur_vec3d triangle_cross(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f c)
{
    return sulfur_vec3d_cross((sulfur_vec3d){(double)b.x - a.x, (double)b.y - a.y, (double)b.z - a.z},
                              (sulfur_vec3d){(double)c.x - a.x, (double)c.y - a.y, (double)c.z - a.z});
}

static bool triangle_degenerate(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f c)
{
    const sulfur_vec3d area = triangle_cross(a, b, c);
    return area.x == 0.0 && area.y == 0.0 && area.z == 0.0;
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

static bool allocation_fits(size_t count, size_t stride)
{
    return count <= SIZE_MAX / stride;
}

static size_t hash_capacity(uint32_t count)
{
    size_t size = 16U;
    while (count > size / 2U) {
        if (size > SIZE_MAX / 2U) {
            return 0U;
        }
        size *= 2U;
    }
    return size;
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
    return hash_finish(hash);
}

static bool vec3_equal(sulfur_vec3f a, sulfur_vec3f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
static bool vec4_equal(sulfur_vec4f a, sulfur_vec4f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

static bool asset_vertex_equal(const sulfur_mesh_asset *asset, const sulfur_vec4f *tangents, uint32_t a, uint32_t b)
{
    return vec3_equal(asset->positions[a], asset->positions[b]) &&
           (asset->normals == NULL || vec3_equal(asset->normals[a], asset->normals[b])) &&
           (asset->texcoords == NULL ||
            (asset->texcoords[a].x == asset->texcoords[b].x && asset->texcoords[a].y == asset->texcoords[b].y)) &&
           (asset->colors == NULL || vec4_equal(asset->colors[a], asset->colors[b])) &&
           (tangents == NULL || vec4_equal(tangents[a], tangents[b]));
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
    const sulfur_mesh_attribute_lengths *lengths = validation != NULL ? validation->lengths : NULL;
    if (lengths != NULL && (lengths->positions != asset->vertex_count ||
                            lengths->normals != (asset->normals != NULL ? asset->vertex_count : 0U) ||
                            lengths->texcoords != (asset->texcoords != NULL ? asset->vertex_count : 0U) ||
                            lengths->colors != (asset->colors != NULL ? asset->vertex_count : 0U))) {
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

static sulfur_status mesh_alloc(sulfur_mesh *mesh, size_t count, size_t width, void **output)
{
    return sulfur_geometry_allocate_array(count, width, mesh->retained_limit, &mesh->memory.retained_bytes, output);
}

static sulfur_status mesh_copy_string(sulfur_mesh *mesh, const char *source, const char **out)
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

static void mesh_free_vertex_data(sulfur_mesh_edit *edit, sulfur_mesh_vertex_source *sources)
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
    free(mesh->fog_depths);
    free(mesh->origins);
    free(mesh->normal_domains);
    free(mesh->edit.indices);
    free(mesh->edit.sections);
    free(mesh->corners);
    free(mesh->section_ids);
    free(mesh->materials);
    free(mesh->images);
    while (mesh->strings != NULL) {
        struct mesh_string *next = mesh->strings->next;
        free(mesh->strings);
        mesh->strings = next;
    }
    free(mesh);
}

static void mesh_bind_arrays(sulfur_mesh *mesh)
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

static sulfur_status mesh_attributes(sulfur_mesh *mesh, uint32_t count, unsigned mask, bool mappings)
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

static void *mesh_attribute_data(const sulfur_mesh_edit *edit, unsigned attribute)
{
    void *attributes[] = {edit->positions, edit->normals, edit->texcoords, edit->colors, edit->tangents};
    return attributes[attribute];
}

static unsigned mesh_attribute_mask(const sulfur_mesh_edit *edit)
{
    unsigned mask = 0U;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        if (mesh_attribute_data(edit, i) != NULL) {
            mask |= 1U << i;
        }
    }
    return mask;
}

static sulfur_status mesh_metadata(const sulfur_mesh_material *materials, uint32_t material_count,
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
        for (unsigned j = 0U; j < sizeof(maps) / sizeof(maps[0]) && status == SULFUR_STATUS_SUCCESS; ++j) {
            status = mesh_copy_string(mesh, maps[j]->path, &maps[j]->path);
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

static sulfur_status temp_acquire(sulfur_mesh_builder *builder, size_t bytes)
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

static sulfur_status mesh_work(sulfur_mesh_builder *builder, uint64_t work)
{
    if (work > builder->options.limits.max_work - builder->work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    builder->work += work;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status grow_array(sulfur_mesh_builder *builder, const void *old, size_t old_count, size_t *capacity,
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

static bool source_attributes_equal(sulfur_mesh_vertex_source a, sulfur_mesh_vertex_source b)
{
    return a.control_point == b.control_point && a.skin == b.skin && a.morph == b.morph && a.boundary == b.boundary;
}

static bool weld_cell(const struct build_vertex *vertex, double tolerance, int64_t cell[3])
{
    for (unsigned i = 0U; i < 3U; ++i) {
        const double value = floor((double)vertex->values[i] / tolerance);
        if (!(value > -0x1p62 && value < 0x1p62)) {
            return false;
        }
        cell[i] = (int64_t)value;
    }
    return true;
}

static uint64_t vertex_hash(const struct build_vertex *vertex, sulfur_mesh_deduplication policy,
                            bool preserve_position, const int64_t *cell)
{
    const sulfur_mesh_vertex_source s = vertex->source;
    uint64_t hash = sulfur_mesh_hash_word(
        sulfur_mesh_hash_word(
            sulfur_mesh_hash_word(sulfur_mesh_hash_word(UINT64_C(0x837d91cf), s.control_point), s.skin), s.morph),
        s.boundary);
    hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, vertex->present), vertex->normal_domain);
    if (vertex->fog_depth != 0) hash = sulfur_mesh_hash_word(hash,sulfur_mesh_float_key(vertex->fog_depth));
    if (preserve_position) {
        hash = sulfur_mesh_hash_word(hash, s.position);
    }
    if (policy == SULFUR_MESH_DEDUP_SOURCE) {
        hash = sulfur_mesh_hash_word(hash, vertex->batch);
        for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
            hash = sulfur_mesh_hash_word(hash, vertex->attribute_ids[i]);
        }
    } else {
        if (cell != NULL) {
            for (unsigned i = 0U; i < 3U; ++i) {
                const uint64_t coord = (uint64_t)cell[i];
                hash =
                    sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, (uint32_t)coord), (uint32_t)(coord >> 32U));
            }
        }
        for (unsigned i = cell != NULL ? 3U : 0U; i < 16U; ++i) {
            hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(vertex->values[i]));
        }
    }
    return hash_finish(hash);
}

static bool dedup_equal(const struct build_vertex *a, const struct build_vertex *b,
                        sulfur_mesh_deduplication policy, bool preserve_position, double tolerance)
{
    if (a->present != b->present || a->normal_domain != b->normal_domain || a->fog_depth != b->fog_depth ||
        !source_attributes_equal(a->source, b->source) ||
        (preserve_position && a->source.position != b->source.position)) {
        return false;
    }
    if (policy == SULFUR_MESH_DEDUP_SOURCE &&
        (a->batch != b->batch || memcmp(a->attribute_ids, b->attribute_ids, sizeof(a->attribute_ids)) != 0)) {
        return false;
    }
    if (policy == SULFUR_MESH_DEDUP_WELD) {
        double distance = 0.0;
        for (unsigned i = 0U; i < 3U; ++i) {
            const double difference = ((double)a->values[i] - b->values[i]) / tolerance;
            distance += difference * difference;
        }
        if (distance > 1.0) {
            return false;
        }
    }
    for (unsigned i = policy == SULFUR_MESH_DEDUP_WELD ? 3U : 0U; i < 16U; ++i) {
        if (a->values[i] != b->values[i]) {
            return false;
        }
    }
    return true;
}

static bool keep_position(const sulfur_mesh_builder *builder)
{
    return builder->options.preserve_position_ids || builder->options.normals != SULFUR_MESH_NORMAL_KEEP;
}

static void slot_insert(struct mesh_slot *table, size_t capacity, uint64_t hash, uint32_t index)
{
    size_t slot = (size_t)hash & (capacity - 1U);
    while (table[slot].entry != 0U) {
        slot = (slot + 1U) & (capacity - 1U);
    }
    table[slot] = (struct mesh_slot){hash, index + 1U};
}

static void fill_table(sulfur_mesh_builder *builder)
{
    if (builder->table == NULL) {
        return;
    }
    memset(builder->table, 0, builder->table_capacity * sizeof(*builder->table));
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    for (uint32_t i = 0U; i < builder->vertex_count; ++i) {
        int64_t cell[3];
        const bool weld = policy == SULFUR_MESH_DEDUP_WELD &&
                          weld_cell(&builder->vertices[i], builder->options.weld_tolerance, cell);
        slot_insert(builder->table, builder->table_capacity,
                    vertex_hash(&builder->vertices[i], policy, keep_position(builder), weld ? cell : NULL), i);
    }
}

static sulfur_status prepare_table(sulfur_mesh_builder *builder)
{
    if (builder->table_capacity / 2U > builder->vertex_count) {
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t capacity = hash_capacity(builder->vertex_count + 1U);
    if (capacity == 0U || capacity > SIZE_MAX / sizeof(*builder->table)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = temp_acquire(builder, capacity * sizeof(*builder->table));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct mesh_slot *table = malloc(capacity * sizeof(*table));
    if (table == NULL) {
        builder->temporary_bytes -= capacity * sizeof(*table);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    free(builder->table);
    builder->temporary_bytes -= builder->table_capacity * sizeof(*table);
    builder->table = table;
    builder->table_capacity = capacity;
    fill_table(builder);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status find_vertex(sulfur_mesh_builder *builder, const struct build_vertex *vertex,
                                 const int64_t *cell, uint32_t *found)
{
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    const bool preserve = keep_position(builder);
    const uint64_t hash = vertex_hash(vertex, policy, preserve, cell);
    const size_t mask = builder->table_capacity - 1U;
    for (size_t slot = (size_t)hash & mask; builder->table[slot].entry != 0U; slot = (slot + 1U) & mask) {
        sulfur_status status = mesh_work(builder, 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const uint32_t index = builder->table[slot].entry - 1U;
        if (index < *found && builder->table[slot].hash == hash &&
            dedup_equal(vertex, &builder->vertices[index], policy, preserve, builder->options.weld_tolerance)) {
            *found = index;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_vertex(sulfur_mesh_builder *builder, const struct build_vertex *vertex, uint32_t *index)
{
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    int64_t cell[3];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *index = UINT32_MAX;
    if (policy != SULFUR_MESH_DEDUP_NONE) {
        if (policy == SULFUR_MESH_DEDUP_WELD && !weld_cell(vertex, builder->options.weld_tolerance, cell)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        status = prepare_table(builder);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (policy == SULFUR_MESH_DEDUP_WELD) {
            for (int z = -1; z <= 1 && status == SULFUR_STATUS_SUCCESS; ++z) {
                for (int y = -1; y <= 1 && status == SULFUR_STATUS_SUCCESS; ++y) {
                    for (int x = -1; x <= 1 && status == SULFUR_STATUS_SUCCESS; ++x) {
                        const int64_t neighbor[] = {cell[0] + x, cell[1] + y, cell[2] + z};
                        status = find_vertex(builder, vertex, neighbor, index);
                    }
                }
            }
        } else {
            status = find_vertex(builder, vertex, NULL, index);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || *index != UINT32_MAX) {
        return status;
    }
    if (builder->vertex_count == builder->options.limits.max_vertices) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *array;
    status = grow_array(builder, builder->vertices, builder->vertex_count, &builder->vertex_capacity,
                        (size_t)builder->vertex_count + 1U, sizeof(*builder->vertices), &array);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    builder->vertices = array;
    *index = builder->vertex_count++;
    builder->vertices[*index] = *vertex;
    if (policy != SULFUR_MESH_DEDUP_NONE) {
        const uint64_t hash =
            vertex_hash(vertex, policy, keep_position(builder), policy == SULFUR_MESH_DEDUP_WELD ? cell : NULL);
        slot_insert(builder->table, builder->table_capacity, hash, *index);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_build_options(const sulfur_mesh_build_options *options)
{
    const double pi = acos(-1.0);
    return options->deduplication >= SULFUR_MESH_DEDUP_EXACT && options->deduplication <= SULFUR_MESH_DEDUP_WELD &&
           options->normals >= SULFUR_MESH_NORMAL_KEEP &&
           options->normals <= SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH && options->crease_radians >= 0.0 &&
           options->crease_radians <= pi &&
           isfinite(options->polygon_planarity) && options->polygon_planarity >= 0 && options->polygon_planarity <= 1 &&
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

void sulfur_mesh_builder_destroy(sulfur_mesh_builder *builder)
{
    if (builder == NULL) {
        return;
    }
    sulfur_mesh_destroy(builder->metadata);
    free(builder->vertices);
    free(builder->corners);
    free(builder->sections);
    free(builder->section_ids);
    free(builder->table);
    free(builder);
}

static const unsigned char *attribute_item(const sulfur_mesh_attribute *attribute, unsigned kind, uint32_t index)
{
    const size_t stride = attribute->stride != 0U ? attribute->stride : sulfur_geometry_attribute_widths[kind];
    return (const unsigned char *)attribute->data + attribute->offset + index * stride;
}

static sulfur_status validate_attribute(sulfur_mesh_builder *builder, const sulfur_mesh_attribute *attribute,
                                        unsigned kind)
{
    if (attribute->data == NULL) {
        return kind == POSITION || attribute->count != 0U || attribute->indices != NULL ||
                       attribute->index_count != 0U
                   ? SULFUR_STATUS_INVALID_ARGUMENT
                   : SULFUR_STATUS_SUCCESS;
    }
    if (attribute->count == 0U || attribute->rate < SULFUR_MESH_ATTRIBUTE_VERTEX ||
        attribute->rate > SULFUR_MESH_ATTRIBUTE_CONSTANT ||
        (attribute->indices == NULL) != (attribute->index_count == 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t width = sulfur_geometry_attribute_widths[kind];
    const size_t stride = attribute->stride != 0U ? attribute->stride : width;
    if (stride < width || attribute->offset > attribute->byte_count ||
        width > attribute->byte_count - attribute->offset ||
        attribute->count - 1U > (attribute->byte_count - attribute->offset - width) / stride) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = mesh_work(builder, (uint64_t)attribute->count + attribute->index_count);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t i = 0U; i < attribute->count; ++i) {
        float values[4];
        memcpy(values, attribute_item(attribute, kind, i), width);
        for (unsigned j = 0U; j < attribute_components[kind]; ++j) {
            if (!isfinite(values[j])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (kind == NORMAL && !nonzero3((sulfur_vec3f){values[0], values[1], values[2]})) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (kind == TANGENT && !mesh_valid_tangent((sulfur_vec4f){values[0], values[1], values[2], values[3]})) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    for (uint32_t i = 0U; i < attribute->index_count; ++i) {
        if (attribute->indices[i] >= attribute->count &&
            (kind == POSITION || attribute->indices[i] != UINT32_MAX)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_attribute(const sulfur_mesh_batch *batch, const sulfur_mesh_attribute *attribute,
                                    unsigned kind, uint32_t corner, uint32_t face, float *values, uint32_t *source)
{
    *source = UINT32_MAX;
    if (attribute->data == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t rate = attribute->rate;
    uint32_t index = rate == SULFUR_MESH_ATTRIBUTE_VERTEX
                         ? (batch->vertices != NULL ? batch->vertices[corner] : corner)
                     : rate == SULFUR_MESH_ATTRIBUTE_FACE   ? face
                     : rate == SULFUR_MESH_ATTRIBUTE_CORNER ? corner
                                                            : 0U;
    if (attribute->indices != NULL) {
        if (index >= attribute->index_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        index = attribute->indices[index];
    }
    if (index == UINT32_MAX && kind != POSITION && attribute->indices != NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (index >= attribute->count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *source = index;
    memcpy(values, attribute_item(attribute, kind, index), sulfur_geometry_attribute_widths[kind]);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_corner(const sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                 const sulfur_mesh_attribute *const *attributes, uint32_t corner, uint32_t face,
                                 struct build_vertex *vertex)
{
    *vertex = (struct build_vertex){.batch = builder->batch_count};
    for (unsigned j = 8U; j < 12U; ++j) {
        vertex->values[j] = 1.f;
    }
    vertex->values[12U] = vertex->values[15U] = 1.f;
    for (unsigned j = 0U; j < ATTRIBUTE_COUNT; ++j) {
        sulfur_status status = read_attribute(batch, attributes[j], j, corner, face,
                                              vertex->values + attribute_offsets[j], &vertex->attribute_ids[j]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (vertex->attribute_ids[j] != UINT32_MAX) {
            vertex->present |= 1U << j;
        }
    }
    const uint32_t position = vertex->attribute_ids[POSITION];
    vertex->source =
        batch->position_sources != NULL
            ? batch->position_sources[position]
            : (sulfur_mesh_vertex_source){builder->source_count + position, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U};
    return vertex->source.position != UINT32_MAX ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

struct topology_size {
    sulfur_mesh_topology output;
    uint32_t faces, indices, largest_polygon;
};

static sulfur_status size_topology(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                   struct topology_size *size)
{
    const uint32_t count = batch->corner_count;
    uint64_t indices = count;
    uint32_t faces = 0U, largest = 0U;
    sulfur_mesh_topology output = SULFUR_MESH_TRIANGLES;
    if (batch->topology != SULFUR_MESH_INPUT_POLYGONS &&
        (batch->polygon_sizes != NULL || batch->polygon_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (batch->topology) {
    case SULFUR_MESH_INPUT_TRIANGLES:
        if (count % 3U != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        faces = count / 3U;
        break;
    case SULFUR_MESH_INPUT_TRIANGLE_STRIP:
    case SULFUR_MESH_INPUT_TRIANGLE_FAN:
        if (count < 3U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        faces = count - 2U;
        indices = 3ULL * faces;
        break;
    case SULFUR_MESH_INPUT_POLYGONS: {
        if (batch->polygon_sizes == NULL || batch->polygon_count == 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        uint64_t corners = 0U;
        indices = 0U;
        faces = batch->polygon_count;
        for (uint32_t i = 0U; i < faces; ++i) {
            const uint32_t n = batch->polygon_sizes[i];
            if (n < 3U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (n > builder->options.limits.max_polygon_size || n > UINT32_MAX / 3U) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_status status = mesh_work(builder, sulfur_mesh_polygon_work(n));
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (n > largest) {
                largest = n;
            }
            corners += n;
            indices += 3ULL * (n - 2U);
            if (corners > count) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
        if (corners != count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        break;
    }
    case SULFUR_MESH_INPUT_LINES:
        if (count % 2U != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        faces = count / 2U;
        output = SULFUR_MESH_LINES;
        break;
    case SULFUR_MESH_INPUT_LINE_STRIP:
    case SULFUR_MESH_INPUT_LINE_LOOP:
        if (count < (batch->topology == SULFUR_MESH_INPUT_LINE_LOOP ? 3U : 2U)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        faces = count - (batch->topology == SULFUR_MESH_INPUT_LINE_STRIP);
        indices = 2ULL * faces;
        output = SULFUR_MESH_LINES;
        break;
    case SULFUR_MESH_INPUT_POINTS:
        output = SULFUR_MESH_POINTS;
        faces = count;
        break;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (faces == 0U || ((batch->face_ids != NULL || batch->smoothing_groups != NULL || batch->face_count != 0U) &&
                        batch->face_count != faces)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (indices > builder->options.limits.max_indices - builder->index_count ||
        faces > UINT32_MAX - builder->geometric_faces) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = mesh_work(builder, indices);
    if (status == SULFUR_STATUS_SUCCESS) {
        *size = (struct topology_size){output, faces, (uint32_t)indices, largest};
    }
    return status;
}

static sulfur_vec3f build_position(const struct build_vertex *vertex)
{
    return (sulfur_vec3f){vertex->values[0], vertex->values[1], vertex->values[2]};
}

static sulfur_status add_primitive(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                   const sulfur_mesh_attribute *const *attributes, const uint32_t *corners,
                                   uint32_t face, uint32_t stride)
{
    uint32_t rendered[3];
    sulfur_vec3f points[3];
    for (uint32_t j = 0U; j < stride; ++j) {
        struct build_vertex vertex;
        sulfur_status status = read_corner(builder, batch, attributes, corners[j], face, &vertex);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = add_vertex(builder, &vertex, &rendered[j]);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        points[j] = build_position(&builder->vertices[rendered[j]]);
    }
    if ((stride == 3U && triangle_degenerate(points[0], points[1], points[2])) ||
        (stride == 2U && vec3_equal(points[0], points[1]))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    for (uint32_t j = 0U; j < stride; ++j) {
        const uint32_t k = batch->reverse_winding && stride == 3U && j != 0U ? 3U - j : j;
        builder->corners[builder->index_count++] = (struct build_corner){
            .vertex = rendered[k],
            .geometric_face = builder->geometric_faces + face,
            .smoothing_group = batch->smoothing_groups != NULL ? batch->smoothing_groups[face] : 1U,
            .source = {builder->batch_count, corners[k], batch->face_ids != NULL ? batch->face_ids[face] : face},
        };
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_batch(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                const sulfur_mesh_attribute *const *attributes, const struct topology_size *size)
{
    const uint32_t largest = size->largest_polygon;
    if (!allocation_fits(largest, sizeof(sulfur_vec3f) + 3U * sizeof(uint32_t))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t scratch_per_corner = 128U;
    if (!allocation_fits(largest, scratch_per_corner)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t scratch = largest * scratch_per_corner;
    sulfur_status status = temp_acquire(builder, scratch);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_vec3f *points = largest != 0U ? malloc(largest * sizeof(*points)) : NULL;
    uint32_t *triangles = largest != 0U ? malloc(3U * largest * sizeof(*triangles)) : NULL;
    if (largest != 0U && (points == NULL || triangles == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const uint32_t stride = section_stride(size->output);
    uint32_t first = 0U;
    for (uint32_t face = 0U; face < size->faces && status == SULFUR_STATUS_SUCCESS; ++face) {
        uint32_t corners[3] = {0};
        switch (batch->topology) {
        case SULFUR_MESH_INPUT_POLYGONS: {
            const uint32_t n = batch->polygon_sizes[face];
            for (uint32_t j = 0U; j < n && status == SULFUR_STATUS_SUCCESS; ++j) {
                float position[3];
                uint32_t source;
                status = read_attribute(batch, &batch->positions, POSITION, first + j, face, position, &source);
                if (status == SULFUR_STATUS_SUCCESS) {
                    points[j] = (sulfur_vec3f){position[0], position[1], position[2]};
                }
            }
            sulfur_vec3d area;
            if (status == SULFUR_STATUS_SUCCESS) {
                const double planarity = builder->options.polygon_planarity > 0 ? builder->options.polygon_planarity : 1e-5;
                status = sulfur_polygon_triangulate_3d_with_tolerance_f32(points,n,planarity,triangles,&area);
            }
            for (uint32_t j = 0U; j < n - 2U && status == SULFUR_STATUS_SUCCESS; ++j) {
                for (unsigned k = 0U; k < 3U; ++k) {
                    corners[k] = first + triangles[3U * j + k];
                }
                status = add_primitive(builder, batch, attributes, corners, face, 3U);
            }
            first += n;
            continue;
        }
        case SULFUR_MESH_INPUT_TRIANGLE_STRIP:
            corners[0] = face + (face & 1U);
            corners[1] = face + 1U - (face & 1U);
            corners[2] = face + 2U;
            break;
        case SULFUR_MESH_INPUT_TRIANGLE_FAN:
            corners[1] = face + 1U;
            corners[2] = face + 2U;
            break;
        case SULFUR_MESH_INPUT_LINE_STRIP:
        case SULFUR_MESH_INPUT_LINE_LOOP:
            sulfur_mesh_polyline_segment(face, batch->corner_count, corners);
            break;
        default:
            for (uint32_t j = 0U; j < stride; ++j) {
                corners[j] = face * stride + j;
            }
            break;
        }
        status = add_primitive(builder, batch, attributes, corners, face, stride);
    }
    free(points);
    free(triangles);
    builder->temporary_bytes -= scratch;
    return status;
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
    const uint64_t initial_work = builder->work;
    const uint32_t vertices = builder->vertex_count, indices = builder->index_count;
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
    struct topology_size size;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = size_topology(builder, batch, &size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        void *array;
        status = grow_array(builder, builder->corners, indices, &builder->corner_capacity,
                            (size_t)indices + size.indices, sizeof(*builder->corners), &array);
        if (status == SULFUR_STATUS_SUCCESS) {
            builder->corners = array;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = emit_batch(builder, batch, attributes, &size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_section section = {.object = batch->object,
                                             .group = batch->group,
                                             .material = batch->material,
                                             .first_index = indices,
                                             .index_count = size.indices,
                                             .topology = size.output};
        status = builder_section(builder, section, batch->section_identity);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        builder->work = initial_work;
        const bool modified = builder->vertex_count != vertices;
        builder->vertex_count = vertices;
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

static sulfur_status mesh_index_data(sulfur_mesh *mesh, uint32_t count, uint32_t section_count, bool corner_sources,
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

static sulfur_status mesh_copy_sections(sulfur_mesh *mesh, const sulfur_mesh_section *sections, uint32_t count)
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

static sulfur_status mesh_mapping_data(sulfur_mesh *mesh, uint32_t count, bool origins, bool normal_domains)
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
    const void *inputs[] = {asset->positions, asset->normals, asset->texcoords, asset->colors,
                            mappings != NULL && mappings->tangents != NULL ? mappings->tangents : asset->tangents};
    unsigned mask = 0U;
    for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
        if (inputs[i] != NULL) {
            mask |= 1U << i;
        }
    }
    status = mesh_attributes(mesh, asset->vertex_count, mask, mappings != NULL && mappings->vertices != NULL);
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
    return mesh->asset.vertex_count * stride;
}

static sulfur_status remapped_data(const sulfur_mesh *mesh, const uint32_t *new_to_old, uint32_t count,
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
    if (status != SULFUR_STATUS_SUCCESS) {
        mesh_free_vertex_data(&destination->edit, destination->vertices);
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

static void take_vertex_data(sulfur_mesh *mesh, const sulfur_mesh *replacement)
{
    mesh_free_vertex_data(&mesh->edit, mesh->vertices);
    free(mesh->fog_depths);
    mesh->fog_depths = replacement->fog_depths;
    free(mesh->origins);
    free(mesh->normal_domains);
    mesh->edit = replacement->edit;
    mesh->vertices = replacement->vertices;
    mesh->origins = replacement->origins;
    mesh->normal_domains = replacement->normal_domains;
    mesh->asset.vertex_count = replacement->asset.vertex_count;
    mesh->memory.retained_bytes = replacement->memory.retained_bytes;
    mesh_bind_arrays(mesh);
}

static sulfur_status generate_mesh_normals(sulfur_mesh *mesh, sulfur_mesh_normal_mode mode, double crease,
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
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (builder != NULL) {
        unsigned log = 1U;
        for (uint32_t n = triangle_indices; n > 1U; n >>= 1U) {
            ++log;
        }
        status = mesh_work(builder, (uint64_t)triangle_indices * (8U + 4U * log));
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

    const sulfur_surface_normal_desc description = {.positions = asset->positions,
                                                    .vertex_count = asset->vertex_count,
                                                    .indices = indices,
                                                    .index_count = triangle_indices,
                                                    .position_ids = positions,
                                                    .face_ids = face_ids,
                                                    .smooth = smooth,
                                                    .crease_radians = crease,
                                                    .smoothing_groups = builder != NULL ? smoothing : groups,
                                                    .position_domains = domains};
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
    if (builder != NULL && vertex_count > builder->options.limits.max_vertices) {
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
            if (!nonzero3(replacement.edit.normals[i])) {
                replacement.edit.normals[i] = (sulfur_vec3f){0, 0, 1};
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
    status = mesh_attributes(mesh, builder->vertex_count, builder->attributes, true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = mesh_index_data(mesh, builder->index_count, builder->section_count, true, true);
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
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_finish(builder, out);
    }
    sulfur_mesh_builder_destroy(builder);
    return status;
}

static sulfur_status apply_vertex_map(sulfur_mesh *mesh, const uint32_t *old_to_new, const uint32_t *new_to_old,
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

sulfur_status sulfur_mesh_deduplicate(sulfur_mesh *mesh, sulfur_mesh_deduplication policy, double tolerance,
                                      uint32_t **out_map)
{
    if (out_map != NULL) {
        *out_map = NULL;
    }
    if (mesh == NULL || policy < SULFUR_MESH_DEDUP_EXACT || policy > SULFUR_MESH_DEDUP_WELD) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t count = mesh->asset.vertex_count;
    sulfur_mesh_builder lookup = {
        .options = {.deduplication = policy, .weld_tolerance = tolerance, .limits = mesh_limits(NULL)}};
    if (!valid_build_options(&lookup.options)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (policy == SULFUR_MESH_DEDUP_NONE || (policy == SULFUR_MESH_DEDUP_SOURCE && mesh->origins == NULL)) {
        if (out_map == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        uint32_t *identity = calloc(count, sizeof(*identity));
        if (identity == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            identity[i] = i;
        }
        *out_map = identity;
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *old_to_new = calloc(count, sizeof(*old_to_new)), *new_to_old = calloc(count, sizeof(*new_to_old));
    if (old_to_new == NULL || new_to_old == NULL) {
        free(old_to_new);
        free(new_to_old);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const unsigned mask = mesh_attribute_mask(&mesh->edit);
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct build_vertex vertex = {.present = mask, .source = {i, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            .fog_depth = mesh->fog_depths != NULL ? mesh->fog_depths[i] : 0};
        if (mesh->vertices != NULL) {
            vertex.source = mesh->vertices[i];
        }
        if (mesh->normal_domains != NULL) {
            vertex.normal_domain = mesh->normal_domains[i];
        }
        if (policy == SULFUR_MESH_DEDUP_SOURCE) {
            const sulfur_mesh_vertex_origin origin = mesh->origins[i];
            vertex.batch = origin.batch;
            vertex.attribute_ids[POSITION] = origin.position;
            vertex.attribute_ids[NORMAL] = origin.normal;
            vertex.attribute_ids[TEXCOORD] = origin.texcoord;
            vertex.attribute_ids[COLOR] = origin.color;
            vertex.attribute_ids[TANGENT] = origin.tangent;
        }
        for (unsigned attribute = 0U; attribute < ATTRIBUTE_COUNT; ++attribute) {
            const unsigned char *data = mesh_attribute_data(&mesh->edit, attribute);
            const size_t width = sulfur_geometry_attribute_widths[attribute];
            if (data != NULL) {
                memcpy(vertex.values + attribute_offsets[attribute], data + i * width, width);
            }
        }
        const uint32_t before = lookup.vertex_count;
        status = add_vertex(&lookup, &vertex, &old_to_new[i]);
        if (status == SULFUR_STATUS_SUCCESS && lookup.vertex_count != before) {
            new_to_old[before] = i;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && lookup.vertex_count != count) {
        status = apply_vertex_map(mesh, old_to_new, new_to_old, lookup.vertex_count);
    }
    if (status == SULFUR_STATUS_SUCCESS && out_map != NULL) {
        *out_map = old_to_new;
        old_to_new = NULL;
    }
    free(lookup.vertices);
    free(lookup.table);
    free(old_to_new);
    free(new_to_old);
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
