#ifndef SULFUR_MESH_H
#define SULFUR_MESH_H

#include <sulfur/math/geometry.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_image sulfur_image;

typedef struct sulfur_mesh_section {
    const char *object;
    const char *group;
    union {
        sulfur_geometry_section geometry;
        struct {
            sulfur_mesh_topology topology;
            uint32_t first_index;
            uint32_t index_count;
        };
    };
    uint32_t material;
} sulfur_mesh_section;

typedef enum sulfur_mesh_map_channel {
    SULFUR_MESH_MAP_LUMINANCE,
    SULFUR_MESH_MAP_RED,
    SULFUR_MESH_MAP_GREEN,
    SULFUR_MESH_MAP_BLUE,
    SULFUR_MESH_MAP_ALPHA,
} sulfur_mesh_map_channel;

typedef enum sulfur_mesh_map_option {
    SULFUR_MESH_MAP_VALUE_RANGE = 1U,
    SULFUR_MESH_MAP_STRENGTH = 2U,
    SULFUR_MESH_MAP_NEAREST_U = 4U,
    SULFUR_MESH_MAP_NEAREST_V = 8U,
    SULFUR_MESH_MAP_REQUEST_RESOLUTION = 16U,
} sulfur_mesh_map_option;

typedef enum sulfur_mesh_reflection_type {
    SULFUR_MESH_REFLECTION_SPHERE,
    SULFUR_MESH_REFLECTION_CUBE_RIGHT,
    SULFUR_MESH_REFLECTION_CUBE_LEFT,
    SULFUR_MESH_REFLECTION_CUBE_TOP,
    SULFUR_MESH_REFLECTION_CUBE_BOTTOM,
    SULFUR_MESH_REFLECTION_CUBE_FRONT,
    SULFUR_MESH_REFLECTION_CUBE_BACK,
    SULFUR_MESH_REFLECTION_COUNT,
} sulfur_mesh_reflection_type;

typedef struct sulfur_mesh_map {
    const char *path;
    uint32_t image;
    sulfur_vec2f offset;
    sulfur_vec2f scale;
    bool clamp;
    bool flip_v;
    sulfur_mesh_map_channel channel;
    float value_base;
    float value_gain;
    float strength;
    float depth_scale;
    float depth_offset;
    uint32_t options;
    uint32_t requested_resolution;
    bool enabled;
} sulfur_mesh_map;

typedef enum sulfur_mesh_shading {
    SULFUR_MESH_SHADING_UNLIT,
    SULFUR_MESH_SHADING_DIFFUSE,
    SULFUR_MESH_SHADING_SPECULAR,
    SULFUR_MESH_SHADING_PBR,
} sulfur_mesh_shading;

typedef enum sulfur_mesh_coverage {
    SULFUR_MESH_COVERAGE_OPAQUE,
    SULFUR_MESH_COVERAGE_MASKED,
    SULFUR_MESH_COVERAGE_BLENDED,
} sulfur_mesh_coverage;

typedef struct sulfur_mesh_pbr_material {
    float metallic;
    float roughness;
    float specular_reflectance;
    float emissive_intensity;
    float occlusion;
    float normal_strength;
    sulfur_mesh_coverage coverage;
    float alpha_cutoff;
    bool double_sided;
    sulfur_mesh_map metallic_map;
    sulfur_mesh_map roughness_map;
    sulfur_mesh_map occlusion_map;
    sulfur_mesh_map emissive_map;
    sulfur_mesh_map normal_map;
} sulfur_mesh_pbr_material;

typedef struct sulfur_mesh_material {
    const char *name;
    sulfur_vec3f ambient;
    sulfur_vec3f diffuse;
    sulfur_vec3f specular;
    sulfur_vec3f emissive;
    float shininess;
    float opacity;
    sulfur_mesh_shading shading;
    /* Source illumination code when supplied by the importer. */
    uint32_t illumination;
    sulfur_mesh_map diffuse_map;
    sulfur_mesh_map opacity_map;
    sulfur_mesh_map bump_map;
    sulfur_mesh_pbr_material pbr;
    sulfur_mesh_map ambient_map;
    sulfur_mesh_map specular_map;
    sulfur_mesh_map shininess_map;
    sulfur_mesh_map emissive_map;
    sulfur_mesh_map normal_map;
    sulfur_mesh_map displacement_map;
    sulfur_mesh_map reflection_maps[SULFUR_MESH_REFLECTION_COUNT];
} sulfur_mesh_material;

typedef struct sulfur_mesh_image {
    const char *path;
    const sulfur_image *image;
    bool has_transparency;
} sulfur_mesh_image;

/* All arrays are borrowed. Optional vertex arrays may be NULL. A section or
 * map uses UINT32_MAX for the default material or an absent image. */
typedef struct sulfur_mesh_asset {
    union {
        sulfur_geometry_view geometry;
        struct {
            const sulfur_vec3f *positions;
            const sulfur_vec3f *normals;
            const sulfur_vec2f *texcoords;
            const sulfur_vec4f *colors;
            uint32_t vertex_count;
            const uint32_t *indices;
            uint32_t index_count;
            sulfur_mesh_bounds bounds;
            const sulfur_vec4f *tangents;
        };
    };
    const sulfur_mesh_section *sections;
    uint32_t section_count;
    const sulfur_mesh_material *materials;
    uint32_t material_count;
    const sulfur_mesh_image *images;
    uint32_t image_count;
} sulfur_mesh_asset;

#ifdef __cplusplus
}
#endif
#endif
