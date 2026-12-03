#ifndef SULFUR_MESH_INTERNAL_H
#define SULFUR_MESH_INTERNAL_H

#include <sulfur/mesh.h>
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
#endif
