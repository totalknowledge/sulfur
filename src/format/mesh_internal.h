#ifndef SULFUR_FORMAT_MESH_INTERNAL_H
#define SULFUR_FORMAT_MESH_INTERNAL_H

#include <sulfur/format/mesh.h>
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

#endif
