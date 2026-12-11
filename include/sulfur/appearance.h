#ifndef SULFUR_APPEARANCE_H
#define SULFUR_APPEARANCE_H

#include <sulfur/math/matrix.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_color_encoding {
    SULFUR_COLOR_SRGB,
    SULFUR_COLOR_LINEAR,
} sulfur_color_encoding;

typedef enum sulfur_texture_channel {
    SULFUR_TEXTURE_LUMINANCE,
    SULFUR_TEXTURE_RED,
    SULFUR_TEXTURE_GREEN,
    SULFUR_TEXTURE_BLUE,
    SULFUR_TEXTURE_ALPHA,
} sulfur_texture_channel;

typedef enum sulfur_texture_wrap {
    SULFUR_TEXTURE_WRAP_DEFAULT,
    SULFUR_TEXTURE_WRAP_CLAMP,
    SULFUR_TEXTURE_WRAP_REPEAT,
    SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT,
} sulfur_texture_wrap;

typedef enum sulfur_texture_filter {
    SULFUR_TEXTURE_FILTER_DEFAULT,
    SULFUR_TEXTURE_FILTER_NEAREST,
    SULFUR_TEXTURE_FILTER_LINEAR,
} sulfur_texture_filter;

typedef struct sulfur_texture_sampler {
    sulfur_texture_wrap wrap_u, wrap_v;
    sulfur_texture_filter magnification, minification, mipmap;
    bool mipmapped, lod_limits;
    float min_lod, max_lod;
} sulfur_texture_sampler;

typedef struct sulfur_texture_resource {
    uint32_t image;
    sulfur_texture_sampler sampler;
} sulfur_texture_resource;

bool sulfur_texture_sampler_valid(sulfur_texture_sampler sampler);

typedef enum sulfur_shading_model {
    SULFUR_SHADING_UNLIT,
    SULFUR_SHADING_TRADITIONAL,
    SULFUR_SHADING_LAMBERT,
    SULFUR_SHADING_PBR,
} sulfur_shading_model;

typedef enum sulfur_coverage {
    SULFUR_COVERAGE_OPAQUE,
    SULFUR_COVERAGE_MASKED,
    SULFUR_COVERAGE_BLENDED,
} sulfur_coverage;

typedef enum sulfur_pbr_layer_map {
    SULFUR_PBR_SPECULAR_STRENGTH,
    SULFUR_PBR_SPECULAR_COLOR,
    SULFUR_PBR_CLEARCOAT,
    SULFUR_PBR_CLEARCOAT_ROUGHNESS,
    SULFUR_PBR_CLEARCOAT_NORMAL,
    SULFUR_PBR_SHEEN_COLOR,
    SULFUR_PBR_SHEEN_ROUGHNESS,
    SULFUR_PBR_ANISOTROPY,
    SULFUR_PBR_TRANSMISSION,
    SULFUR_PBR_THICKNESS,
    SULFUR_PBR_IRIDESCENCE,
    SULFUR_PBR_IRIDESCENCE_THICKNESS,
    SULFUR_PBR_DIFFUSE_TRANSMISSION,
    SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR,
    SULFUR_PBR_LAYER_MAP_COUNT,
} sulfur_pbr_layer_map;

typedef struct sulfur_pbr_optics {
    float transmission, ior;
    float thickness, attenuation_distance;
    sulfur_vec3f attenuation_color;
    float iridescence, iridescence_ior;
    float iridescence_thickness_min_nm, iridescence_thickness_max_nm;
    float dispersion;
    float diffuse_transmission;
    sulfur_vec3f diffuse_transmission_color;
    float scatter_strength;
    sulfur_vec3f scatter_color;
    float scatter_anisotropy;
} sulfur_pbr_optics;

sulfur_pbr_optics sulfur_pbr_optics_default(void);

typedef struct sulfur_pbr_layers {
    bool specular_enabled;
    sulfur_vec3f specular_color, sheen_color;
    float specular_strength;
    float clearcoat, clearcoat_roughness, clearcoat_normal_strength;
    float sheen_roughness;
    float anisotropy, anisotropy_rotation;
    sulfur_pbr_optics optics;
} sulfur_pbr_layers;

bool sulfur_pbr_layers_valid(const sulfur_pbr_layers *layers);
bool sulfur_pbr_layer_map_uses_data(sulfur_pbr_layer_map map);

typedef struct sulfur_image sulfur_image;

typedef struct sulfur_texture_transform {
    sulfur_vec2f scale;
    sulfur_vec2f offset;
    sulfur_vec2f center;
    float rotation;
} sulfur_texture_transform;

bool sulfur_texture_transform_valid(sulfur_texture_transform transform);
sulfur_mat3f sulfur_texture_transform_matrix(sulfur_texture_transform transform);

typedef enum sulfur_environment_source_type {
    SULFUR_ENVIRONMENT_UNIFORM,
    SULFUR_ENVIRONMENT_PROCEDURAL,
    SULFUR_ENVIRONMENT_PANORAMA,
    SULFUR_ENVIRONMENT_CUBEMAP,
    SULFUR_ENVIRONMENT_SPHERE,
    SULFUR_ENVIRONMENT_PREPARED,
    SULFUR_ENVIRONMENT_BACKDROP,
} sulfur_environment_source_type;

typedef enum sulfur_environment_encoding {
    SULFUR_ENVIRONMENT_RGBA8_SRGB,
    SULFUR_ENVIRONMENT_RGBA32F_LINEAR,
} sulfur_environment_encoding;

typedef enum sulfur_environment_face {
    SULFUR_ENVIRONMENT_RIGHT, SULFUR_ENVIRONMENT_LEFT, SULFUR_ENVIRONMENT_TOP,
    SULFUR_ENVIRONMENT_BOTTOM, SULFUR_ENVIRONMENT_BACK, SULFUR_ENVIRONMENT_FRONT,
    SULFUR_ENVIRONMENT_FACE_COUNT,
} sulfur_environment_face;

typedef struct sulfur_environment_color_stop {
    sulfur_vec3f color;
    float angle;
} sulfur_environment_color_stop;

typedef struct sulfur_environment_backdrop {
    const sulfur_environment_color_stop *sky, *ground;
    uint32_t sky_count, ground_count;
    const sulfur_image *faces[SULFUR_ENVIRONMENT_FACE_COUNT];
    uint32_t nearest_faces, bottom_up_faces;
    float transparency;
} sulfur_environment_backdrop;

typedef enum sulfur_fog_mode {
    SULFUR_FOG_LINEAR, SULFUR_FOG_EXPONENTIAL,
} sulfur_fog_mode;

typedef struct sulfur_fog {
    sulfur_vec3f color;
    float visibility_range;
    sulfur_fog_mode mode;
    bool enabled;
} sulfur_fog;

bool sulfur_fog_valid(const sulfur_fog *fog);
float sulfur_fog_transmission(const sulfur_fog *fog, float distance);

typedef struct sulfur_environment_source {
    sulfur_environment_source_type type;
    sulfur_environment_encoding encoding;
    const void *pixels;
    size_t byte_count;
    uint32_t width, height;
    const sulfur_image *image;
    sulfur_vec3f color, ground, sun_color, sun_direction;
    float sun_exponent;
    const sulfur_environment_backdrop *backdrop;
} sulfur_environment_source;

typedef struct sulfur_environment_quality {
    uint32_t face_size;
    uint32_t diffuse_size;
    uint32_t diffuse_samples;
    uint32_t specular_samples;
    uint64_t max_gpu_bytes;
    uint64_t max_sample_evaluations;
} sulfur_environment_quality;

typedef enum sulfur_environment_background {
    SULFUR_ENVIRONMENT_BACKGROUND_RADIANCE,
    SULFUR_ENVIRONMENT_BACKGROUND_IRRADIANCE,
    SULFUR_ENVIRONMENT_BACKGROUND_SPECULAR,
} sulfur_environment_background;

typedef struct sulfur_environment_settings {
    sulfur_mat3f orientation;
    sulfur_vec3f color;
    float intensity;
    float diffuse_intensity;
    float specular_intensity;
    float background_intensity;
    bool background_visible;
    bool include_ambient;
    sulfur_environment_background background_map;
    float background_roughness, background_transparency;
} sulfur_environment_settings;

sulfur_environment_settings sulfur_environment_default_settings(void);
sulfur_environment_quality sulfur_environment_resolve_quality(const sulfur_environment_quality *quality);
sulfur_status sulfur_environment_validate_quality(sulfur_environment_quality quality);
bool sulfur_environment_settings_valid(const sulfur_environment_settings *settings);
sulfur_status sulfur_environment_backdrop_quality_validate(sulfur_environment_quality quality);
sulfur_status sulfur_environment_source_validate(const sulfur_environment_source *source);

/*
 * Screen-space ambient occlusion. Radius and bias are view-space distances.
 * Intensity scales the darkening (0 to 8). Samples selects quality (4 to 32).
 * The depth-aware filter blurs the occlusion term without crossing depth edges.
 */
typedef struct sulfur_ambient_occlusion {
    bool enabled;
    float radius, intensity, bias;
    uint32_t samples;
    bool depth_aware_filter;
} sulfur_ambient_occlusion;

/*
 * Bloom extracts scene-linear color brighter than threshold after exposure, with a
 * soft knee, blurs it at half resolution and adds it before tone mapping.
 * Spread is the blur sigma in half-resolution pixels (0.5 to 6). Passes selects
 * quality (1 to 4 blur iterations).
 */
typedef struct sulfur_bloom {
    bool enabled;
    float threshold, knee, intensity, spread;
    uint32_t passes;
} sulfur_bloom;

/*
 * Display-referred color adjustments applied after tone mapping, in sRGB encoding,
 * in this order: contrast pivots at 0.5, saturation mixes with Rec. 709 luma,
 * brightness and tint multiply, then lut_strength blends the grading lookup
 * texture (0 to 1).
 */
typedef struct sulfur_color_adjustment {
    bool enabled;
    float brightness, contrast, saturation;
    sulfur_vec3f tint;
    float lut_strength;
} sulfur_color_adjustment;

typedef struct sulfur_post_process {
    sulfur_ambient_occlusion ambient_occlusion;
    sulfur_bloom bloom;
    sulfur_color_adjustment color;
} sulfur_post_process;

/* Every effect disabled, with neutral defaults ready to enable. */
sulfur_post_process sulfur_post_process_default(void);
sulfur_status sulfur_post_process_validate(const sulfur_post_process *post);
bool sulfur_post_process_active(const sulfur_post_process *post);

typedef enum sulfur_light_type {
    SULFUR_LIGHT_AMBIENT,
    SULFUR_LIGHT_DIRECTIONAL,
    SULFUR_LIGHT_POINT,
    SULFUR_LIGHT_SPOT,
    SULFUR_LIGHT_AREA,
    SULFUR_LIGHT_ENVIRONMENT,
    SULFUR_LIGHT_UNSUPPORTED,
} sulfur_light_type;

typedef enum sulfur_light_area_shape {
    SULFUR_LIGHT_AREA_RECTANGLE,
    SULFUR_LIGHT_AREA_DISK,
    SULFUR_LIGHT_AREA_SPHERE,
} sulfur_light_area_shape;

typedef enum sulfur_light_attenuation {
    SULFUR_LIGHT_INVERSE_SQUARE,
    SULFUR_LIGHT_CONSTANT,
    SULFUR_LIGHT_INVERSE_LINEAR,
    SULFUR_LIGHT_INVERSE_CUBIC,
    SULFUR_LIGHT_POLYNOMIAL,
    SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE,
} sulfur_light_attenuation;

typedef enum sulfur_spot_falloff {
    SULFUR_SPOT_SMOOTH_COSINE,
    SULFUR_SPOT_LINEAR_ANGLE,
    SULFUR_SPOT_SQUARED_COSINE,
} sulfur_spot_falloff;

typedef enum sulfur_light_intensity_unit {
    SULFUR_LIGHT_INTENSITY_LEGACY,
    SULFUR_LIGHT_INTENSITY_RADIANCE,
    SULFUR_LIGHT_INTENSITY_RADIANT,
    SULFUR_LIGHT_INTENSITY_IRRADIANCE,
    SULFUR_LIGHT_INTENSITY_CANDELA,
    SULFUR_LIGHT_INTENSITY_LUX,
    SULFUR_LIGHT_INTENSITY_WATT,
    SULFUR_LIGHT_INTENSITY_LUMEN,
} sulfur_light_intensity_unit;

typedef enum sulfur_light_ambient_mode {
    SULFUR_LIGHT_AMBIENT_RELATIVE,
    SULFUR_LIGHT_AMBIENT_INDEPENDENT,
} sulfur_light_ambient_mode;

typedef struct sulfur_light_profile {
    sulfur_light_attenuation attenuation;
    sulfur_spot_falloff falloff;
    sulfur_light_intensity_unit intensity_unit;
    sulfur_color_encoding color_encoding;
    sulfur_vec3f coefficients;
    float ambient;
    float distance_scale;
    sulfur_light_ambient_mode ambient_mode;
    sulfur_light_intensity_unit physical_material_unit;
} sulfur_light_profile;

typedef enum sulfur_shadow_filter {
    SULFUR_SHADOW_HARD,
    SULFUR_SHADOW_PCF,
} sulfur_shadow_filter;

typedef enum sulfur_shadow_update {
    SULFUR_SHADOW_EVERY_FRAME,
    SULFUR_SHADOW_WHEN_INVALIDATED,
    SULFUR_SHADOW_MANUAL,
} sulfur_shadow_update;

typedef struct sulfur_light_shadow {
    bool requested;
    uint32_t resolution, filter_radius;
    float intensity, depth_bias, normal_bias, distance, near_plane, far_plane;
    sulfur_shadow_filter filter;
    sulfur_shadow_update update;
} sulfur_light_shadow;

sulfur_status sulfur_light_profile_validate(sulfur_light_type type, const sulfur_light_profile *profile);
sulfur_status sulfur_light_shadow_validate(const sulfur_light_shadow *shadow);
bool sulfur_appearance_color_valid(sulfur_vec3f color);
bool sulfur_light_color_valid(sulfur_vec3f color, sulfur_color_encoding encoding);

#ifdef __cplusplus
}
#endif
#endif
