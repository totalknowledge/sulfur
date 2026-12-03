#ifndef SULFUR_MESH_INTERNAL_H
#define SULFUR_MESH_INTERNAL_H

#include <sulfur/mesh.h>
#include "src/math/geometry/mesh_internal.h"
#include <math.h>
#include <string.h>

static inline uint64_t sulfur_mesh_hash_word(uint64_t hash, uint32_t word)
{
    return (hash ^ word) * UINT64_C(0x9e3779b185ebca87);
}

static inline uint32_t sulfur_mesh_float_key(float value)
{
    uint32_t bits = 0U;
    static_assert(sizeof(bits) == sizeof(value));
    if (value != 0.f) {
        memcpy(&bits, &value, sizeof(bits));
    }
    return bits;
}

static inline uint64_t sulfur_mesh_polygon_work(uint32_t corners)
{
    if (corners <= 3U) {
        return 0U;
    }
    const uint64_t pairs = (uint64_t)corners * corners;
    return pairs > UINT64_MAX / corners ? UINT64_MAX : pairs * corners;
}

static inline void sulfur_mesh_polyline_segment(uint32_t segment, uint32_t corner_count, uint32_t corners[2])
{
    corners[0] = segment;
    corners[1] = segment + 1U == corner_count ? 0U : segment + 1U;
}

struct mesh_slot {
    uint64_t hash;
    uint32_t entry;
};

static inline bool finite3(sulfur_vec3f p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}

static inline bool finite4(sulfur_vec4f p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z) && isfinite(p.w);
}

static inline bool nonzero3(sulfur_vec3f p)
{
    return p.x != 0.f || p.y != 0.f || p.z != 0.f;
}

static inline bool mesh_valid_tangent(sulfur_vec4f value)
{
    return finite4(value) && nonzero3((sulfur_vec3f){value.x, value.y, value.z}) &&
           (value.w == -1.f || value.w == 1.f);
}

static inline uint32_t section_stride(sulfur_mesh_topology topology)
{
    if (topology == SULFUR_MESH_TRIANGLES) {
        return 3U;
    }
    if (topology == SULFUR_MESH_LINES) {
        return 2U;
    }
    return topology == SULFUR_MESH_POINTS ? 1U : 0U;
}

static inline bool materials_valid(const sulfur_mesh_material *materials, uint32_t count, const sulfur_mesh_image *images,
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

static inline uint64_t hash_finish(uint64_t hash)
{
    hash ^= hash >> 33U;
    hash *= UINT64_C(0xff51afd7ed558ccd);
    return hash ^ (hash >> 33U);
}

static inline bool allocation_fits(size_t count, size_t stride)
{
    return count <= SIZE_MAX / stride;
}

static inline size_t hash_capacity(uint32_t count)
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

static inline sulfur_vec3d triangle_cross(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f c)
{
    return sulfur_vec3d_cross((sulfur_vec3d){(double)b.x - a.x, (double)b.y - a.y, (double)b.z - a.z},
                              (sulfur_vec3d){(double)c.x - a.x, (double)c.y - a.y, (double)c.z - a.z});
}

static inline bool triangle_degenerate(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f c)
{
    const sulfur_vec3d area = triangle_cross(a, b, c);
    return area.x == 0.0 && area.y == 0.0 && area.z == 0.0;
}

static inline bool vec3_equal(sulfur_vec3f a, sulfur_vec3f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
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
    void *material_resource;
    void (*release_material_resource)(void *);
    struct mesh_string *strings;
    sulfur_mesh_attribute_set *sets;
    sulfur_mesh_memory memory;
    size_t retained_limit;
    sulfur_mesh_limits limits;
};

struct mesh_attribute_value {
    sulfur_mesh_attribute_kind kind;
    uint32_t set, source;
    float data[4];
};

struct build_vertex {
    float values[16], fog_depth;
    sulfur_mesh_vertex_source source;
    uint32_t attribute_ids[ATTRIBUTE_COUNT];
    uint32_t batch;
    uint32_t normal_domain;
    unsigned present;
    const struct mesh_attribute_value *extra;
    uint32_t extra_count;
};

struct build_corner {
    uint32_t vertex;
    uint32_t geometric_face;
    uint32_t smoothing_group;
    sulfur_mesh_corner_source source;
};

struct sulfur_mesh_builder {
    sulfur_mesh_build_options options;
    sulfur_mesh *metadata;
    struct build_vertex *vertices;
    struct build_corner *corners;
    sulfur_mesh_section *sections;
    uint32_t *section_ids;
    struct mesh_slot *table;
    struct mesh_attribute_value *corner_attributes;
    sulfur_mesh_attribute_set *sets;
    size_t set_capacity;
    uint32_t set_count;
    size_t vertex_capacity, corner_capacity, section_capacity, section_id_capacity, table_capacity;
    size_t temporary_bytes, peak_temporary_bytes;
    uint32_t vertex_count, index_count, section_count;
    uint32_t batch_count, source_count, geometric_faces;
    uint64_t work, polygon_work;
    unsigned attributes;
    bool sealed;
};

struct topology_size {
    sulfur_mesh_topology output;
    uint32_t faces, indices, largest_polygon;
};

extern const unsigned attribute_components[ATTRIBUTE_COUNT];
extern const unsigned attribute_offsets[ATTRIBUTE_COUNT];
sulfur_mesh_limits mesh_limits(const sulfur_mesh_limits *limits);
sulfur_status mesh_alloc(sulfur_mesh *mesh, size_t count, size_t width, void **output);
sulfur_status mesh_copy_string(sulfur_mesh *mesh, const char *source, const char **out);
void mesh_free_vertex_data(sulfur_mesh_edit *edit, sulfur_mesh_vertex_source *sources);
void mesh_bind_arrays(sulfur_mesh *mesh);
sulfur_status mesh_attributes(sulfur_mesh *mesh, uint32_t count, unsigned mask, bool mappings);
void *mesh_attribute_data(const sulfur_mesh_edit *edit, unsigned attribute);
unsigned mesh_attribute_mask(const sulfur_mesh_edit *edit);
sulfur_status mesh_metadata(const sulfur_mesh_material *materials, uint32_t material_count,
                                   const sulfur_mesh_image *images, uint32_t image_count, size_t limit,
                                   sulfur_mesh **out);
sulfur_status mesh_index_data(sulfur_mesh *mesh, uint32_t count, uint32_t section_count, bool corner_sources,
                                     bool section_ids);
sulfur_status mesh_copy_sections(sulfur_mesh *mesh, const sulfur_mesh_section *sections, uint32_t count);
sulfur_status mesh_mapping_data(sulfur_mesh *mesh, uint32_t count, bool origins, bool normal_domains);
sulfur_status temp_acquire(sulfur_mesh_builder *builder, size_t bytes);
sulfur_status mesh_work(sulfur_mesh_builder *builder, uint64_t work);
sulfur_status grow_array(sulfur_mesh_builder *builder, const void *old, size_t old_count, size_t *capacity,
                                size_t requested, size_t width, void **out);
bool valid_build_options(const sulfur_mesh_build_options *options);
sulfur_status read_corner(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, uint32_t corner, uint32_t face, uint32_t run,
    struct build_vertex *vertex);
sulfur_status mesh_builder_retain_unreferenced(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
    const sulfur_mesh_attribute *const *attributes, uint32_t first);
sulfur_status validate_attribute(sulfur_mesh_builder *builder, const sulfur_mesh_attribute *attribute,
                                        unsigned kind);
sulfur_status size_topology(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                   struct topology_size *size);
sulfur_status emit_batch(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch,
                                const sulfur_mesh_attribute *const *attributes, const struct topology_size *size);
void fill_table(sulfur_mesh_builder *builder);
sulfur_status add_vertex(sulfur_mesh_builder *builder, const struct build_vertex *vertex, uint32_t *index);
sulfur_status generate_mesh_normals(sulfur_mesh *mesh, sulfur_mesh_normal_mode mode, double crease,
                                           const uint32_t *groups, size_t group_count, sulfur_mesh_builder *builder,
                                           uint32_t **new_to_old);
sulfur_status remapped_data(const sulfur_mesh *mesh, const uint32_t *new_to_old, uint32_t count,
                                   bool regenerate_normals, sulfur_mesh *destination);
void take_vertex_data(sulfur_mesh *mesh, const sulfur_mesh *replacement);
sulfur_status apply_vertex_map(sulfur_mesh *mesh, const uint32_t *old_to_new, const uint32_t *new_to_old,
                                      uint32_t count);
int mesh_attribute_compare(sulfur_mesh_attribute_kind left_kind, uint32_t left_set,
                           sulfur_mesh_attribute_kind right_kind, uint32_t right_set);
sulfur_status mesh_builder_register_sets(sulfur_mesh_builder *builder, const sulfur_mesh_batch *batch);
sulfur_status mesh_builder_store_sets(sulfur_mesh_builder *builder, sulfur_mesh *mesh);
sulfur_status mesh_copy_sets(sulfur_mesh *mesh, const sulfur_mesh_asset *asset, const uint32_t *new_to_old);
sulfur_status mesh_validate_sets(const sulfur_mesh_asset *asset);
size_t mesh_set_data_size(const sulfur_mesh_asset *asset);
void mesh_free_sets(sulfur_mesh *mesh);
void mesh_builder_free_vertices(sulfur_mesh_builder *builder, uint32_t first);

#endif
