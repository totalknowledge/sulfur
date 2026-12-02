#ifndef SULFUR_MESH_H
#define SULFUR_MESH_H

#include <sulfur/appearance.h>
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
    bool double_sided;
    bool vertex_color_replaces_diffuse;
    bool vertex_alpha_replaces_opacity;
    bool unlit_uses_emissive;
    bool has_back_material;
    uint32_t back_material;
    bool single_sided;
} sulfur_mesh_section;

typedef sulfur_texture_channel sulfur_mesh_map_channel;
#define SULFUR_MESH_MAP_LUMINANCE SULFUR_TEXTURE_LUMINANCE
#define SULFUR_MESH_MAP_RED SULFUR_TEXTURE_RED
#define SULFUR_MESH_MAP_GREEN SULFUR_TEXTURE_GREEN
#define SULFUR_MESH_MAP_BLUE SULFUR_TEXTURE_BLUE
#define SULFUR_MESH_MAP_ALPHA SULFUR_TEXTURE_ALPHA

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
    union {
        sulfur_texture_transform uv_transform;
        struct {
            sulfur_vec2f scale;
            sulfur_vec2f offset;
            sulfur_vec2f center;
            float rotation;
        };
    };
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
    uint32_t texcoord_set;
    sulfur_texture_wrap wrap_u, wrap_v;
    bool replaces_color, replaces_alpha;
} sulfur_mesh_map;

typedef sulfur_shading_model sulfur_mesh_shading;
#define SULFUR_MESH_SHADING_UNLIT SULFUR_SHADING_UNLIT
#define SULFUR_MESH_SHADING_DIFFUSE SULFUR_SHADING_LAMBERT
#define SULFUR_MESH_SHADING_SPECULAR SULFUR_SHADING_TRADITIONAL
#define SULFUR_MESH_SHADING_PBR SULFUR_SHADING_PBR

typedef sulfur_coverage sulfur_mesh_coverage;
#define SULFUR_MESH_COVERAGE_OPAQUE SULFUR_COVERAGE_OPAQUE
#define SULFUR_MESH_COVERAGE_MASKED SULFUR_COVERAGE_MASKED
#define SULFUR_MESH_COVERAGE_BLENDED SULFUR_COVERAGE_BLENDED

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
    sulfur_color_encoding color_encoding;
    sulfur_coverage coverage;
    float alpha_cutoff;
    float ambient_intensity;
    float normalized_shininess;
    bool coverage_explicit;
    bool double_sided;
    bool double_sided_explicit;
    bool ambient_intensity_explicit;
    bool ambient_uses_diffuse;
    bool normalized_shininess_explicit;
    bool ignore_shadows;
    bool unlit_emission_base;
} sulfur_mesh_material;

sulfur_mesh_map sulfur_mesh_map_default(void);
sulfur_mesh_material sulfur_mesh_material_default(sulfur_shading_model shading);
sulfur_status sulfur_mesh_material_validate(const sulfur_mesh_material *material, uint32_t image_count);

typedef struct sulfur_mesh_image {
    const char *path;
    const sulfur_image *image;
    bool has_transparency, backdrop_only;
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
            const float *fog_depths;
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
