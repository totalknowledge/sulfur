#ifndef SULFUR_GRAPHICS_H
#define SULFUR_GRAPHICS_H

#include <sulfur/appearance.h>
#include <sulfur/mesh.h>
#include <sulfur/device.h>
#include <sulfur/format/image.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/transform.h>
#include <sulfur/memory.h>

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_visual sulfur_visual;
typedef struct sulfur_graphics_context sulfur_graphics_context;
typedef struct sulfur_graphics_target sulfur_graphics_target;
typedef struct sulfur_graphics_geometry sulfur_graphics_geometry;
typedef struct sulfur_graphics_texture sulfur_graphics_texture;
typedef struct sulfur_graphics_shader sulfur_graphics_shader;
typedef struct sulfur_graphics_sprite_geometry sulfur_graphics_sprite_geometry;
typedef struct sulfur_graphics_font sulfur_graphics_font;
typedef struct sulfur_graphics_environment sulfur_graphics_environment;

typedef enum sulfur_graphics_text_alignment {
    SULFUR_GRAPHICS_TEXT_LEFT,
    SULFUR_GRAPHICS_TEXT_CENTER,
    SULFUR_GRAPHICS_TEXT_RIGHT,
} sulfur_graphics_text_alignment;

typedef struct sulfur_graphics_font_metrics {
    float ascent;
    float descent;
    float line_gap;
    float line_height;
} sulfur_graphics_font_metrics;

typedef enum sulfur_graphics_filter {
    SULFUR_GRAPHICS_FILTER_NEAREST,
    SULFUR_GRAPHICS_FILTER_LINEAR,
} sulfur_graphics_filter;

typedef struct sulfur_graphics_image_region {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} sulfur_graphics_image_region;

typedef enum sulfur_graphics_topology {
    SULFUR_GRAPHICS_TRIANGLES,
    SULFUR_GRAPHICS_TRIANGLE_STRIP,
    SULFUR_GRAPHICS_LINES,
    SULFUR_GRAPHICS_LINE_STRIP,
    SULFUR_GRAPHICS_POINTS,
} sulfur_graphics_topology;

typedef struct sulfur_graphics_geometry_description {
    const float *positions;
    uint32_t position_components;
    uint32_t vertex_count;
    const float *colors;
    const float *texcoords;
    const uint32_t *indices;
    uint32_t index_count;
    sulfur_graphics_topology topology;
    const float *normals;
    const float *fog_depths;
    const sulfur_mesh_attribute_set *attribute_sets;
    uint32_t attribute_set_count;
    const sulfur_vec4f *tangents;
} sulfur_graphics_geometry_description;

typedef struct sulfur_graphics_geometry_buffers {
    sulfur_buffer *vertices;
    sulfur_buffer *indices;
    sulfur_buffer *indirect;
    uint64_t vertex_offset, index_offset, indirect_offset;
    uint32_t vertex_count, index_count;
    sulfur_graphics_topology topology;
    sulfur_aabbf bounds;
    bool has_texcoords, has_normals;
} sulfur_graphics_geometry_buffers;

typedef enum sulfur_graphics_cull_mode {
    SULFUR_GRAPHICS_CULL_NONE,
    SULFUR_GRAPHICS_CULL_FRONT,
    SULFUR_GRAPHICS_CULL_BACK,
} sulfur_graphics_cull_mode;

typedef struct sulfur_graphics_depth_state {
    bool test;
    bool write;
    sulfur_graphics_cull_mode cull;
    bool clockwise_front;
} sulfur_graphics_depth_state;

/*
 * Soft (depth-proximity) fading for blended material draws. Opacity is multiplied by
 * clamp((distance - min_distance) / (max_distance - min_distance), 0, 1), where distance is the
 * view-axis distance between the fragment and the opaque scene depth already drawn to the target.
 * The fade distance is max_distance - min_distance; fragments closer than min_distance vanish.
 * max_distance == 0 disables fading. Works with perspective and orthographic projections.
 */
typedef struct sulfur_graphics_soft_fade {
    float min_distance;
    float max_distance;
} sulfur_graphics_soft_fade;

typedef sulfur_shading_model sulfur_graphics_shading_model;
#define SULFUR_GRAPHICS_SHADING_UNLIT SULFUR_SHADING_UNLIT
#define SULFUR_GRAPHICS_SHADING_TRADITIONAL SULFUR_SHADING_TRADITIONAL
#define SULFUR_GRAPHICS_SHADING_LAMBERT SULFUR_SHADING_LAMBERT
#define SULFUR_GRAPHICS_SHADING_PBR SULFUR_SHADING_PBR

typedef sulfur_coverage sulfur_graphics_coverage;
#define SULFUR_GRAPHICS_COVERAGE_OPAQUE SULFUR_COVERAGE_OPAQUE
#define SULFUR_GRAPHICS_COVERAGE_MASKED SULFUR_COVERAGE_MASKED
#define SULFUR_GRAPHICS_COVERAGE_BLENDED SULFUR_COVERAGE_BLENDED

typedef struct sulfur_graphics_material_map {
    sulfur_graphics_texture *texture;
    sulfur_graphics_filter filter;
} sulfur_graphics_material_map;

typedef struct sulfur_graphics_map_sampling {
    union {
        sulfur_texture_transform uv_transform;
        struct {
            sulfur_vec2f scale;
            sulfur_vec2f offset;
            sulfur_vec2f center;
            float rotation;
        };
    };
    bool transform;
    bool flip_v;
    bool repeat;
    bool value_range;
    float value_base;
    float value_gain;
    bool nearest_u;
    bool nearest_v;
    sulfur_texture_wrap wrap_u, wrap_v;
    sulfur_texture_sampler sampler;
    uint32_t texcoord_set;
    sulfur_texture_transform appearance_transform;
    bool apply_appearance_transform;
} sulfur_graphics_map_sampling;

typedef sulfur_texture_channel sulfur_graphics_opacity_channel;
#define SULFUR_GRAPHICS_OPACITY_LUMINANCE SULFUR_TEXTURE_LUMINANCE
#define SULFUR_GRAPHICS_OPACITY_RED SULFUR_TEXTURE_RED
#define SULFUR_GRAPHICS_OPACITY_GREEN SULFUR_TEXTURE_GREEN
#define SULFUR_GRAPHICS_OPACITY_BLUE SULFUR_TEXTURE_BLUE
#define SULFUR_GRAPHICS_OPACITY_ALPHA SULFUR_TEXTURE_ALPHA

typedef struct sulfur_graphics_traditional_material {
    sulfur_vec3f specular;
    float ambient_intensity;
    float shininess;
    sulfur_graphics_material_map specular_map;
    sulfur_graphics_material_map shininess_map;
    float specular_exponent;
    sulfur_vec3f ambient_color;
    bool use_ambient_color;
    bool scale_ambient_color;
    sulfur_graphics_material_map ambient_map;
    sulfur_graphics_material_map normal_map;
    sulfur_graphics_map_sampling ambient_sampling;
    sulfur_graphics_map_sampling specular_sampling;
    sulfur_graphics_map_sampling shininess_sampling;
    sulfur_graphics_map_sampling normal_sampling;
    sulfur_graphics_opacity_channel shininess_channel;
    float normal_strength;
    bool shininess_channel_set;
    sulfur_graphics_material_map occlusion_map;
    sulfur_graphics_map_sampling occlusion_sampling;
} sulfur_graphics_traditional_material;

typedef struct sulfur_graphics_material {
    sulfur_graphics_shading_model shading;
    sulfur_graphics_coverage coverage;
    sulfur_vec3f diffuse;
    sulfur_vec3f emissive;
    float opacity;
    float alpha_cutoff;
    bool double_sided;
    sulfur_graphics_material_map diffuse_map;
    sulfur_graphics_material_map emissive_map;
    union {
        sulfur_graphics_traditional_material traditional;
    } properties;
    sulfur_graphics_map_sampling diffuse_sampling;
    sulfur_graphics_material_map opacity_map;
    sulfur_graphics_map_sampling opacity_sampling;
    sulfur_graphics_opacity_channel opacity_channel;
    sulfur_graphics_map_sampling emissive_sampling;
    sulfur_graphics_material_map bump_map;
    sulfur_graphics_map_sampling bump_sampling;
    sulfur_graphics_opacity_channel bump_channel;
    float bump_strength;
    sulfur_graphics_environment *reflection_environment;
    sulfur_color_encoding color_encoding;
    bool diffuse_map_replaces_color, diffuse_map_replaces_alpha;
    bool vertex_color_linear;
} sulfur_graphics_material;

typedef struct sulfur_graphics_directional_light {
    sulfur_vec3f direction;
    sulfur_vec3f color;
    float diffuse_intensity;
    float ambient_intensity;
    bool enabled;
} sulfur_graphics_directional_light;

typedef sulfur_light_type sulfur_graphics_light_type;
#define SULFUR_GRAPHICS_LIGHT_AMBIENT SULFUR_LIGHT_AMBIENT
#define SULFUR_GRAPHICS_LIGHT_DIRECTIONAL SULFUR_LIGHT_DIRECTIONAL
#define SULFUR_GRAPHICS_LIGHT_POINT SULFUR_LIGHT_POINT
#define SULFUR_GRAPHICS_LIGHT_SPOT SULFUR_LIGHT_SPOT
#define SULFUR_GRAPHICS_LIGHT_AREA SULFUR_LIGHT_AREA
#define SULFUR_GRAPHICS_LIGHT_ENVIRONMENT SULFUR_LIGHT_ENVIRONMENT

typedef sulfur_light_area_shape sulfur_graphics_area_shape;
#define SULFUR_GRAPHICS_AREA_RECTANGLE SULFUR_LIGHT_AREA_RECTANGLE
#define SULFUR_GRAPHICS_AREA_DISK SULFUR_LIGHT_AREA_DISK
#define SULFUR_GRAPHICS_AREA_SPHERE SULFUR_LIGHT_AREA_SPHERE

typedef sulfur_shadow_filter sulfur_graphics_shadow_filter;
#define SULFUR_GRAPHICS_SHADOW_HARD SULFUR_SHADOW_HARD
#define SULFUR_GRAPHICS_SHADOW_PCF SULFUR_SHADOW_PCF

typedef sulfur_shadow_update sulfur_graphics_shadow_update;
#define SULFUR_GRAPHICS_SHADOW_EVERY_FRAME SULFUR_SHADOW_EVERY_FRAME
#define SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED SULFUR_SHADOW_WHEN_INVALIDATED
#define SULFUR_GRAPHICS_SHADOW_MANUAL SULFUR_SHADOW_MANUAL

typedef struct sulfur_graphics_light {
    sulfur_graphics_light_type type;
    sulfur_vec3f color;
    sulfur_vec3f position;
    sulfur_vec3f direction;
    sulfur_vec3f up;
    float intensity;
    float range;
    float minimum_distance;
    float inner_cone;
    float outer_cone;
    float width;
    float height;
    uint32_t first_shadow_view;
    uint32_t shadow_view_count;
    float shadow_depth_bias;
    float shadow_normal_bias;
    uint32_t shadow_filter_radius;
    bool enabled;
    uint32_t shadow_resolution;
    float shadow_distance;
    float shadow_near;
    float shadow_far;
    float shadow_intensity;
    sulfur_graphics_shadow_filter shadow_filter;
    sulfur_graphics_shadow_update shadow_update;
    sulfur_graphics_area_shape area_shape;
    float radius;
    uint32_t area_samples;
    bool area_double_sided;
    sulfur_light_profile profile;
    bool shadow_requested;
    bool range_limited, has_light_space;
    sulfur_mat3f world_to_light;
    float local_range, local_minimum_distance;
} sulfur_graphics_light;

typedef struct sulfur_graphics_lit_material {
    sulfur_graphics_material surface;
    float metallic;
    float roughness;
    float specular_reflectance;
    float emissive_intensity;
    float occlusion;
    float normal_strength;
    sulfur_graphics_material_map metallic_map;
    sulfur_graphics_material_map roughness_map;
    sulfur_graphics_material_map occlusion_map;
    sulfur_graphics_material_map normal_map;
    bool receive_shadows;
    sulfur_graphics_opacity_channel metallic_channel;
    sulfur_graphics_opacity_channel roughness_channel;
    sulfur_graphics_opacity_channel occlusion_channel;
    sulfur_graphics_map_sampling emissive_sampling;
    sulfur_graphics_map_sampling metallic_sampling;
    sulfur_graphics_map_sampling roughness_sampling;
    sulfur_graphics_map_sampling occlusion_sampling;
    sulfur_graphics_map_sampling normal_sampling;
    sulfur_pbr_layers layers;
    sulfur_graphics_material_map layer_maps[SULFUR_PBR_LAYER_MAP_COUNT];
    sulfur_graphics_map_sampling layer_sampling[SULFUR_PBR_LAYER_MAP_COUNT];
    sulfur_texture_channel transmission_channel, thickness_channel;
    sulfur_texture_channel iridescence_channel, iridescence_thickness_channel;
} sulfur_graphics_lit_material;

typedef enum sulfur_graphics_tone_map {
    SULFUR_GRAPHICS_TONE_MAP_NONE,
    SULFUR_GRAPHICS_TONE_MAP_REINHARD,
    SULFUR_GRAPHICS_TONE_MAP_ACES,
} sulfur_graphics_tone_map;

typedef struct sulfur_graphics_shadow_view {
    sulfur_mat4f view;
    sulfur_mat4f projection;
    sulfur_graphics_image_region region;
    float split_near;
    float split_far;
    float transition;
    sulfur_graphics_shadow_update update;
    sulfur_vec3f caster_origin;
    float caster_distance;
} sulfur_graphics_shadow_view;

typedef struct sulfur_graphics_shadow_camera {
    sulfur_mat4f view;
    sulfur_mat4f projection;
    float near_plane;
    float far_plane;
    const float *cascade_splits;
    const float *cascade_padding;
    float split_balance;
    float transition_fraction;
} sulfur_graphics_shadow_camera;

typedef struct sulfur_graphics_shadow_bounds {
    sulfur_vec3f min;
    sulfur_vec3f max;
} sulfur_graphics_shadow_bounds;

typedef struct sulfur_graphics_shadow_caster {
    sulfur_graphics_geometry *geometry;
    sulfur_mat4f model;
    sulfur_graphics_cull_mode cull;
    bool clockwise_front;
    const sulfur_graphics_material *material;
    uint32_t first_index;
    uint32_t index_count;
    bool skip;
    bool cull_explicit;
} sulfur_graphics_shadow_caster;

typedef sulfur_environment_source_type sulfur_graphics_environment_source_type;
#define SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM SULFUR_ENVIRONMENT_UNIFORM
#define SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL SULFUR_ENVIRONMENT_PROCEDURAL
#define SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA SULFUR_ENVIRONMENT_PANORAMA
#define SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP SULFUR_ENVIRONMENT_CUBEMAP
#define SULFUR_GRAPHICS_ENVIRONMENT_SPHERE SULFUR_ENVIRONMENT_SPHERE

typedef sulfur_environment_encoding sulfur_graphics_environment_encoding;
#define SULFUR_GRAPHICS_ENVIRONMENT_RGBA8_SRGB SULFUR_ENVIRONMENT_RGBA8_SRGB
#define SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR SULFUR_ENVIRONMENT_RGBA32F_LINEAR

typedef struct sulfur_graphics_environment_source {
    sulfur_graphics_environment_source_type type;
    sulfur_graphics_environment_encoding encoding;
    const void *pixels;
    size_t byte_count;
    uint32_t width;
    uint32_t height;
    const sulfur_image *image;
    sulfur_graphics_texture *texture;
    sulfur_vec3f color;
    sulfur_vec3f ground;
    sulfur_vec3f sun_color;
    sulfur_vec3f sun_direction;
    float sun_exponent;
    const sulfur_graphics_map_sampling *source_sampling;
    const sulfur_environment_backdrop *backdrop;
} sulfur_graphics_environment_source;

typedef sulfur_environment_quality sulfur_graphics_environment_quality;

typedef sulfur_environment_background sulfur_graphics_environment_background;
#define SULFUR_GRAPHICS_ENVIRONMENT_BACKGROUND_RADIANCE SULFUR_ENVIRONMENT_BACKGROUND_RADIANCE
#define SULFUR_GRAPHICS_ENVIRONMENT_BACKGROUND_IRRADIANCE SULFUR_ENVIRONMENT_BACKGROUND_IRRADIANCE
#define SULFUR_GRAPHICS_ENVIRONMENT_BACKGROUND_SPECULAR SULFUR_ENVIRONMENT_BACKGROUND_SPECULAR

typedef sulfur_environment_settings sulfur_graphics_environment_settings;

typedef struct sulfur_graphics_environment_stats {
    uint64_t image_bytes;
    uint64_t shared_brdf_bytes;
    double conversion_ms;
    double diffuse_ms;
    double specular_ms;
    double brdf_ms;
} sulfur_graphics_environment_stats;

typedef struct sulfur_graphics_fog {
    sulfur_fog fog;
    sulfur_mat3f world_to_fog;
} sulfur_graphics_fog;

typedef struct sulfur_graphics_lighting {
    const sulfur_graphics_light *lights;
    size_t light_count;
    sulfur_graphics_texture *environment;
    uint32_t environment_specular_levels;
    sulfur_graphics_texture *environment_brdf;
    sulfur_graphics_texture *shadow_atlas;
    const sulfur_graphics_shadow_view *shadow_views;
    size_t shadow_view_count;
    float exposure_ev;
    sulfur_graphics_tone_map tone_map;
    sulfur_graphics_environment *environment_map;
    const sulfur_graphics_environment_settings *environment_settings;
    const sulfur_graphics_fog *fog;
} sulfur_graphics_lighting;

sulfur_graphics_environment_settings sulfur_graphics_environment_default_settings(void);
sulfur_status sulfur_graphics_environment_validate(const sulfur_graphics_environment_source *source,
    const sulfur_graphics_environment_quality *quality);
sulfur_status sulfur_graphics_environment_create(sulfur_graphics_context *context,
    const sulfur_graphics_environment_source *source, const sulfur_graphics_environment_quality *quality,
    sulfur_graphics_environment **environment);
sulfur_status sulfur_graphics_environment_replace(sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_source *source, const sulfur_graphics_environment_quality *quality);
sulfur_status sulfur_graphics_environment_destroy(sulfur_graphics_environment *environment);
sulfur_status sulfur_graphics_environment_get_stats(const sulfur_graphics_environment *environment,
    sulfur_graphics_environment_stats *stats);
sulfur_status sulfur_graphics_draw_environment(sulfur_graphics_target *target,
    sulfur_graphics_environment *environment, const sulfur_graphics_environment_settings *settings,
    sulfur_mat4f view, sulfur_mat4f projection, float exposure_ev, sulfur_graphics_tone_map tone_map);

typedef struct sulfur_graphics_polygon_description {
    const float *positions;
    const uint32_t *contour_vertex_counts;
    uint32_t contour_count;
    const float *colors;
    const float *texcoords;
    bool generate_texcoords;
} sulfur_graphics_polygon_description;

typedef struct sulfur_graphics_sprite_settings {
    uint8_t alpha_threshold;
    float max_error;
    uint32_t max_vertices;
    float edge_padding;
} sulfur_graphics_sprite_settings;

typedef struct sulfur_graphics_sprite_mesh_view {
    const float *positions;
    const uint32_t *indices;
    uint32_t vertex_count;
    uint32_t index_count;
} sulfur_graphics_sprite_mesh_view;

typedef struct sulfur_graphics_color {
    float red;
    float green;
    float blue;
    float alpha;
} sulfur_graphics_color;

typedef enum sulfur_graphics_chart_kind {
    SULFUR_GRAPHICS_CHART_LINE,
    SULFUR_GRAPHICS_CHART_STEP,
    SULFUR_GRAPHICS_CHART_SCATTER,
    SULFUR_GRAPHICS_CHART_BAR,
} sulfur_graphics_chart_kind;

typedef struct sulfur_graphics_chart_series {
    sulfur_graphics_chart_kind kind;
    const sulfur_vec2d *points;
    size_t point_count;
    sulfur_graphics_color color;
    /* Line thickness or marker diameter in drawing units, or full bar width
       in X data units. Zero selects 2, 6 or 0.75 respectively. */
    float size;
} sulfur_graphics_chart_series;

typedef struct sulfur_graphics_chart {
    const sulfur_graphics_chart_series *series;
    size_t series_count;
    /* A zero pair fits that axis to all series. Explicit increasing limits
       must include the data, including bar edges and the zero baseline. */
    double x_min, x_max, y_min, y_max;
    /* Positive size adds numeric labels and a grid inside the rectangle.
       Zero draws only the data. */
    float label_size;
    sulfur_graphics_color axis_color;
} sulfur_graphics_chart;

typedef enum sulfur_graphics_fill_rule {
    SULFUR_GRAPHICS_FILL_NONZERO,
    SULFUR_GRAPHICS_FILL_EVEN_ODD,
} sulfur_graphics_fill_rule;

typedef struct sulfur_graphics_path_contour {
    const float *points;
    uint32_t point_count;
} sulfur_graphics_path_contour;

typedef enum sulfur_graphics_gradient_type {
    SULFUR_GRAPHICS_GRADIENT_LINEAR = 0,
    SULFUR_GRAPHICS_GRADIENT_RADIAL = 1,
    /* Four colors in row order (top left, top right, bottom left, bottom right).
       p0 and p1 are opposite corners. Uses pad spread and ignores stop offsets. */
    SULFUR_GRAPHICS_GRADIENT_BILINEAR = 2,
} sulfur_graphics_gradient_type;

typedef enum sulfur_graphics_spread_mode {
    SULFUR_GRAPHICS_SPREAD_PAD = 0,
    SULFUR_GRAPHICS_SPREAD_REPEAT = 1,
    SULFUR_GRAPHICS_SPREAD_REFLECT = 2,
} sulfur_graphics_spread_mode;

typedef struct sulfur_graphics_gradient_stop {
    float offset;
    sulfur_graphics_color color;
} sulfur_graphics_gradient_stop;

typedef struct sulfur_graphics_gradient_description {
    sulfur_graphics_gradient_type type;
    sulfur_graphics_spread_mode spread;
    bool linear_interpolation;
    float p0[2];
    float p1[2];
    float r0;
    float r1;
    float opacity;
    sulfur_mat3d gradient_to_geometry;
    const sulfur_graphics_gradient_stop *stops;
    size_t stop_count;
} sulfur_graphics_gradient_description;

typedef enum sulfur_graphics_mask_mode {
    SULFUR_GRAPHICS_MASK_ALPHA = 0,
    SULFUR_GRAPHICS_MASK_LUMINANCE = 1,
} sulfur_graphics_mask_mode;

typedef enum sulfur_graphics_filter_op {
    SULFUR_GRAPHICS_FILTER_FLOOD = 0,
    SULFUR_GRAPHICS_FILTER_OFFSET = 1,
    SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_H = 2,
    SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_V = 3,
    SULFUR_GRAPHICS_FILTER_COLOR_MATRIX = 4,
    SULFUR_GRAPHICS_FILTER_COMPONENT_TRANSFER = 5,
    SULFUR_GRAPHICS_FILTER_BLEND = 6,
    SULFUR_GRAPHICS_FILTER_COMPOSITE = 7,
    SULFUR_GRAPHICS_FILTER_MORPHOLOGY = 8,
    SULFUR_GRAPHICS_FILTER_CONVOLVE_MATRIX = 9,
    SULFUR_GRAPHICS_FILTER_DISPLACEMENT_MAP = 10,
    SULFUR_GRAPHICS_FILTER_LIGHTING = 11,
} sulfur_graphics_filter_op;

typedef struct sulfur_graphics_filter_description {
    sulfur_graphics_filter_op op;
    sulfur_graphics_texture *in1;
    sulfur_graphics_texture *in2;
    sulfur_graphics_filter sampler_filter;
    bool linear_color_space;
    float subregion[4];
    float scalar_params[4];
    const float *params;
    size_t param_count;
} sulfur_graphics_filter_description;

enum { SULFUR_GRAPHICS_SHADER_TEXTURES = 4 };

typedef struct sulfur_graphics_spirv {
    const void *bytes;
    size_t size;
    const char *entry_point;
} sulfur_graphics_spirv;

typedef enum sulfur_graphics_shader_kind {
    SULFUR_GRAPHICS_SHADER_GEOMETRY,
    SULFUR_GRAPHICS_SHADER_POST_PROCESS,
    SULFUR_GRAPHICS_SHADER_COMPUTE,
} sulfur_graphics_shader_kind;

typedef struct sulfur_graphics_shader_description {
    sulfur_graphics_shader_kind kind;
    sulfur_graphics_spirv vertex;
    sulfur_graphics_spirv fragment;
    uint32_t texture_count;
} sulfur_graphics_shader_description;

typedef struct sulfur_graphics_shader_inputs {
    sulfur_graphics_material_map textures[SULFUR_GRAPHICS_SHADER_TEXTURES];
    float parameters[4];
} sulfur_graphics_shader_inputs;

typedef struct sulfur_graphics_shader_material {
    sulfur_graphics_shader *shader;
    sulfur_graphics_color color;
    sulfur_graphics_shader_inputs inputs;
} sulfur_graphics_shader_material;

typedef enum sulfur_graphics_shader_access {
    SULFUR_GRAPHICS_SHADER_READ = 1U,
    SULFUR_GRAPHICS_SHADER_WRITE = 2U,
    SULFUR_GRAPHICS_SHADER_READ_WRITE = 3U,
} sulfur_graphics_shader_access;

typedef struct sulfur_graphics_shader_buffer_layout {
    uint32_t binding;
    sulfur_buffer_usage usage;
    sulfur_graphics_shader_access access;
} sulfur_graphics_shader_buffer_layout;

typedef struct sulfur_graphics_shader_image_layout {
    uint32_t binding;
    sulfur_graphics_shader_access access;
    bool storage;
} sulfur_graphics_shader_image_layout;

typedef struct sulfur_graphics_shader_image_binding {
    uint32_t binding;
    sulfur_graphics_texture *texture;
    sulfur_graphics_filter filter;
} sulfur_graphics_shader_image_binding;

typedef struct sulfur_graphics_compute_shader_description {
    sulfur_graphics_spirv shader;
    const sulfur_graphics_shader_buffer_layout *buffers;
    uint32_t buffer_count;
    const sulfur_graphics_shader_image_layout *images;
    uint32_t image_count;
    uint32_t workgroup_size[3];
    uint32_t push_constant_size;
    uint32_t shared_memory_bytes;
    sulfur_compute_capabilities requirements;
} sulfur_graphics_compute_shader_description;

typedef struct sulfur_graphics_shader_buffer_binding {
    uint32_t binding;
    sulfur_buffer *buffer;
    uint64_t offset, size;
    sulfur_buffer_usage usage;
} sulfur_graphics_shader_buffer_binding;

typedef struct sulfur_graphics_shader_dispatch {
    const sulfur_graphics_shader_buffer_binding *buffers;
    uint32_t buffer_count;
    const sulfur_graphics_shader_image_binding *images;
    uint32_t image_count;
    uint32_t workgroup_count[3];
    const void *push_constants;
    uint32_t push_constant_size;
} sulfur_graphics_shader_dispatch;

typedef struct sulfur_graphics_compute_stage {
    sulfur_graphics_shader *shader;
    sulfur_graphics_shader_dispatch dispatch;
    uint32_t dependencies;
} sulfur_graphics_compute_stage;

sulfur_status sulfur_graphics_shader_create(sulfur_graphics_context *context,
    const sulfur_graphics_shader_description *desc, sulfur_graphics_shader **shader);
sulfur_status sulfur_graphics_shader_create_with_buffers(sulfur_graphics_context *context,
    const sulfur_graphics_shader_description *desc, const sulfur_graphics_shader_buffer_binding *bindings,
    uint32_t binding_count, sulfur_graphics_shader **shader);
sulfur_status sulfur_graphics_compute_shader_create(sulfur_graphics_context *context,
    const sulfur_graphics_compute_shader_description *desc, sulfur_graphics_shader **shader);
sulfur_status sulfur_graphics_shader_dispatch_compute(sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_dispatch *dispatch);
sulfur_status sulfur_graphics_shader_dispatch_compute_batch(sulfur_graphics_context *context,
    const sulfur_graphics_compute_stage *stages, size_t stage_count);
sulfur_status sulfur_graphics_shader_wait(sulfur_graphics_shader *shader);
sulfur_status sulfur_graphics_shader_destroy(sulfur_graphics_shader *shader);
sulfur_status sulfur_graphics_draw_shader(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material);
sulfur_status sulfur_graphics_draw_spatial_shader(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_draw_post_process(sulfur_graphics_target *target, sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_inputs *inputs);

typedef struct sulfur_graphics_native {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
} sulfur_graphics_native;

enum {
    SULFUR_GRAPHICS_VERTEX_POSITION_OFFSET = 0U,
    SULFUR_GRAPHICS_VERTEX_COLOR_OFFSET = 12U,
    SULFUR_GRAPHICS_VERTEX_TEXCOORD_OFFSET = 28U,
    SULFUR_GRAPHICS_VERTEX_NORMAL_OFFSET = 36U,
    SULFUR_GRAPHICS_VERTEX_STRIDE = 48U,
    SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS = 36U,
};

typedef struct sulfur_graphics_native_geometry {
    VkBuffer vertices;
    VkBuffer indices;
    uint32_t vertex_count;
    uint32_t index_count;
    VkPrimitiveTopology topology;
    VkIndexType index_type;
    uint32_t vertex_stride;
    bool has_normals;
} sulfur_graphics_native_geometry;

typedef struct sulfur_graphics_recording {
    VkCommandBuffer command_buffer;
    VkRenderPass render_pass;
    VkFormat color_format;
    VkFormat depth_format;
    VkExtent2D extent;
    VkViewport viewport;
    VkRect2D scissor;
} sulfur_graphics_recording;

typedef void (*sulfur_graphics_record_function)(
    const sulfur_graphics_recording *recording, void *user);

typedef enum sulfur_graphics_space {
    SULFUR_GRAPHICS_GEOMETRY_SPACE,
    SULFUR_GRAPHICS_PANE_SPACE,
    SULFUR_GRAPHICS_WINDOW_SPACE,
    SULFUR_GRAPHICS_FRAMEBUFFER_SPACE,
} sulfur_graphics_space;

sulfur_status sulfur_graphics_context_create(sulfur_graphics_context **context);
sulfur_status sulfur_graphics_context_destroy(sulfur_graphics_context *context);
sulfur_status sulfur_graphics_get_native(const sulfur_graphics_context *context,
                                         sulfur_graphics_native *native);
sulfur_status sulfur_graphics_get_device(sulfur_graphics_context *context,
                                         sulfur_device **borrowed_device);
sulfur_status sulfur_graphics_set_retention_preference(sulfur_graphics_context *context,
                                                       float preference);
sulfur_status sulfur_graphics_get_retention_preference(
    const sulfur_graphics_context *context, float *preference);
sulfur_status sulfur_graphics_geometry_create(sulfur_graphics_context *context,
                                              const sulfur_graphics_geometry_description *desc,
                                              sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_buffer_create(sulfur_graphics_context *context,
    const sulfur_buffer_description *desc, sulfur_buffer **buffer);
sulfur_status sulfur_graphics_geometry_create_from_buffers(sulfur_graphics_context *context,
    const sulfur_graphics_geometry_buffers *buffers, sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_polygon_create(sulfur_graphics_context *context,
                                             const sulfur_graphics_polygon_description *desc,
                                             sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_sprite_geometry_create(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    const uint8_t *rgba, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite);
sulfur_status sulfur_graphics_sprite_geometry_create_from_image(sulfur_graphics_context *context,
    const sulfur_image *image, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite);
sulfur_status sulfur_graphics_sprite_geometry_update(
    sulfur_graphics_sprite_geometry *sprite, uint32_t width, uint32_t height,
    const uint8_t *rgba, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, bool *regenerated);
sulfur_status sulfur_graphics_sprite_geometry_get_mesh(
    const sulfur_graphics_sprite_geometry *sprite,
    sulfur_graphics_sprite_mesh_view *view);
sulfur_status sulfur_graphics_sprite_geometry_get_geometry(
    sulfur_graphics_sprite_geometry *sprite,
    sulfur_graphics_geometry **borrowed_geometry);
sulfur_status sulfur_graphics_sprite_geometry_destroy(
    sulfur_graphics_sprite_geometry *sprite);
sulfur_status sulfur_graphics_font_load(sulfur_graphics_context *context,
    const char *location, sulfur_graphics_font **font);
sulfur_status sulfur_graphics_font_create(sulfur_graphics_context *context,
                                          const uint8_t *ttf_data, size_t byte_count,
                                          sulfur_graphics_font **font);
sulfur_status sulfur_graphics_font_destroy(sulfur_graphics_font *font);
sulfur_status sulfur_graphics_get_default_font(sulfur_graphics_context *context,
                                               sulfur_graphics_font **borrowed_font);
sulfur_status sulfur_graphics_font_get_metrics(const sulfur_graphics_font *font,
                                               float size,
                                               sulfur_graphics_font_metrics *metrics);
sulfur_status sulfur_graphics_set_text_preferences(sulfur_graphics_context *context,
    sulfur_graphics_font *const *fonts, size_t count, bool rtl);
typedef struct sulfur_graphics_text_position {
    size_t byte_offset;
    float leading, trailing;
} sulfur_graphics_text_position;

sulfur_status sulfur_graphics_font_positions(const sulfur_graphics_font *font, const char *utf8,
    float size, sulfur_graphics_text_position *positions, size_t count);
sulfur_status sulfur_graphics_font_measure(const sulfur_graphics_font *font,
                                           const char *utf8, float size,
                                           float *width);
sulfur_status sulfur_graphics_font_has_glyph(const sulfur_graphics_font *font,
                                             uint32_t codepoint, bool *supported);
sulfur_status sulfur_graphics_draw_font_text(
    sulfur_graphics_target *target, sulfur_graphics_font *font,
    const char *utf8, float x, float baseline, float size, float max_width,
    sulfur_graphics_text_alignment alignment, sulfur_graphics_color color);
typedef struct sulfur_graphics_text_shadow {
    sulfur_graphics_color color;
    float offset_x;
    float offset_y;
    float blur;
} sulfur_graphics_text_shadow;

/* Draws the shadow of text laid out exactly as sulfur_graphics_draw_font_text
   lays it out, or as sulfur_graphics_draw_text does when font is NULL. Draw the
   shadow before the text. Offsets and blur are in the target's current
   coordinate units; blur is the shadow's blur radius, rendered as a Gaussian
   with a standard deviation of half the radius at the target's pixel scale. A
   shadow with zero alpha draws nothing. */
sulfur_status sulfur_graphics_draw_text_shadow(sulfur_graphics_target *target, sulfur_graphics_font *font,
    const char *utf8, float x, float baseline, float size, float max_width,
    sulfur_graphics_text_alignment alignment, const sulfur_graphics_text_shadow *shadow);
sulfur_status sulfur_graphics_font_text_contours(
    sulfur_graphics_font *font, const char *utf8, float x, float baseline,
    float size, sulfur_contour_f64 **contours_out, size_t *count_out,
    float *advance_out);
sulfur_status sulfur_graphics_geometry_destroy(sulfur_graphics_geometry *geometry);
void sulfur_graphics_geometry_release(sulfur_graphics_geometry *geometry);
sulfur_status sulfur_graphics_geometry_get_native(
    const sulfur_graphics_geometry *geometry,
    sulfur_graphics_native_geometry *native);
sulfur_status sulfur_graphics_texture_create(sulfur_graphics_context *context,
                                             uint32_t width, uint32_t height,
                                             const uint8_t *rgba,
                                             sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_update(sulfur_graphics_texture *texture,
                                             sulfur_graphics_image_region region,
                                             const uint8_t *rgba);
sulfur_status sulfur_graphics_storage_texture_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_image_pixel_format format, sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_create_material(sulfur_graphics_context *context,
    const sulfur_image *image, bool mipmaps, bool numeric_mipmaps, sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_create_from_image(sulfur_graphics_context *context,
    const sulfur_image *image, sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_get_native(const sulfur_graphics_texture *texture,
    VkImageViewType *view_type, VkDescriptorImageInfo *descriptor);
sulfur_status sulfur_graphics_texture_update_from_image(sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, const sulfur_image *image);
sulfur_status sulfur_graphics_texture_update_image_frame(sulfur_graphics_texture *texture,
    const sulfur_image *image, uint32_t frame_index);
sulfur_status sulfur_graphics_texture_destroy(sulfur_graphics_texture *texture);
void sulfur_graphics_texture_release(sulfur_graphics_texture *texture);

typedef enum sulfur_graphics_texture_dimension {
    SULFUR_GRAPHICS_TEXTURE_1D,
    SULFUR_GRAPHICS_TEXTURE_2D,
    SULFUR_GRAPHICS_TEXTURE_3D,
    SULFUR_GRAPHICS_TEXTURE_CUBE,
} sulfur_graphics_texture_dimension;

typedef enum sulfur_graphics_texture_usage {
    SULFUR_GRAPHICS_TEXTURE_USAGE_SAMPLED = 1U,
    SULFUR_GRAPHICS_TEXTURE_USAGE_STORAGE = 2U,
    SULFUR_GRAPHICS_TEXTURE_USAGE_RENDER_TARGET = 4U,
    SULFUR_GRAPHICS_TEXTURE_USAGE_UPLOAD = 8U,
    SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK = 16U,
    SULFUR_GRAPHICS_TEXTURE_USAGE_DEPTH = 32U,
} sulfur_graphics_texture_usage;

typedef struct sulfur_graphics_texture_information {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t array_layers;
    sulfur_graphics_texture_dimension dimension;
    bool array;
    sulfur_image_pixel_format pixel_format;
    sulfur_image_color_encoding color_encoding;
    bool premultiplied;
    bool initialized;
    uint32_t usage;
    uint64_t allocated_size;
    uint64_t revision;
} sulfur_graphics_texture_information;

typedef struct sulfur_graphics_texture_region {
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_level;
    uint32_t first_layer;
    uint32_t layer_count;
} sulfur_graphics_texture_region;

typedef struct sulfur_graphics_texture_read_layout {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t layer_count;
    sulfur_image_pixel_format pixel_format;
    sulfur_image_color_encoding color_encoding;
    bool premultiplied;
    size_t pixel_size;
    size_t row_stride;
    size_t slice_stride;
    size_t layer_stride;
    size_t byte_count;
} sulfur_graphics_texture_read_layout;

/* A NULL region, or a region with zero width, height, depth or layer_count,
   selects the full extent of that axis in region->mip_level. Pixels are
   returned tightly packed in the texture's native format, layer-major, then
   slice, then row. Readback waits for pending Sulfur GPU work that writes the
   texture and restores the texture for sampling before returning. */
sulfur_status sulfur_graphics_texture_get_information(const sulfur_graphics_texture *texture,
    sulfur_graphics_texture_information *info);
sulfur_status sulfur_graphics_texture_get_read_layout(const sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, sulfur_graphics_texture_read_layout *layout);
sulfur_status sulfur_graphics_texture_read(sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, void *pixels, size_t byte_count);
/* Reads one 2D slice into a new straight-alpha image. Premultiplied render
   output is converted to straight alpha. Pass the texture's native format to
   preserve precision, or another format supported by sulfur_image_convert. */
sulfur_status sulfur_graphics_texture_read_image(sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, sulfur_image_pixel_format format,
    sulfur_image_color_encoding color_encoding, sulfur_image **image);

typedef enum sulfur_graphics_presentation_preference {
    SULFUR_PRESENTATION_VSYNC,
    SULFUR_PRESENTATION_LOW_LATENCY,
    SULFUR_PRESENTATION_ALLOW_TEARING,
} sulfur_graphics_presentation_preference;

typedef enum sulfur_graphics_presentation_mode {
    SULFUR_PRESENTATION_UNCONFIGURED,
    SULFUR_PRESENTATION_QUEUED,
    SULFUR_PRESENTATION_LATEST,
    SULFUR_PRESENTATION_IMMEDIATE,
} sulfur_graphics_presentation_mode;

typedef struct sulfur_graphics_presentation_information {
    sulfur_graphics_presentation_preference requested;
    sulfur_graphics_presentation_mode effective;
    bool change_pending;
} sulfur_graphics_presentation_information;

sulfur_status sulfur_graphics_target_create(sulfur_graphics_context *context,
                                            VkSurfaceKHR borrowed_surface,
                                            sulfur_graphics_target **target);
sulfur_status sulfur_graphics_target_set_presentation_preference(sulfur_graphics_target *target,
    sulfur_graphics_presentation_preference preference);
sulfur_status sulfur_graphics_target_get_presentation_information(const sulfur_graphics_target *target,
    sulfur_graphics_presentation_information *info);
/*
 * Per-target post-processing (ambient occlusion, bloom, color adjustments and LUT
 * grading), applied by Vulkan when the frame is presented, for windowed and offscreen
 * targets. Intermediates are allocated only for enabled effects and are retired when
 * effects are disabled or the target resizes. NULL disables every effect. The settings
 * apply to the next presented frame and may be changed at any time.
 *
 * grading_lut is an optional 2D strip of N slices (width N*N, height N, 2 <= N <= 256),
 * red along each slice, green vertically and blue selecting the slice, holding sRGB
 * encoded output for sRGB encoded input. The target keeps a reference to it until it is
 * replaced; destroying it while referenced returns SULFUR_STATUS_RESOURCE_BUSY.
 * Ambient occlusion reconstructs positions from the depth and projection of the frame's
 * depth-writing spatial draws and attenuates the scene before tone mapping.
 */
sulfur_status sulfur_graphics_target_set_post_process(sulfur_graphics_target *target,
    const sulfur_post_process *post, sulfur_graphics_texture *grading_lut);
sulfur_status sulfur_graphics_target_get_post_process(const sulfur_graphics_target *target,
    sulfur_post_process *post, sulfur_graphics_texture **grading_lut);
sulfur_status sulfur_graphics_offscreen_target_create(sulfur_graphics_context *context,
                                                      uint32_t width, uint32_t height,
                                                      sulfur_graphics_target **target);
sulfur_status sulfur_graphics_offscreen_target_create_hdr(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_graphics_target **target);
sulfur_status sulfur_graphics_target_get_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **borrowed_texture);
sulfur_status sulfur_graphics_target_take_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_target_read_rgba8(sulfur_graphics_target *target,
                                                uint8_t *pixels, size_t byte_count);
sulfur_status sulfur_graphics_target_read_rgba32f(sulfur_graphics_target *target,
    float *pixels, size_t value_count);
sulfur_status sulfur_graphics_draw_tone_mapped(sulfur_graphics_target *target,
    float x, float y, float width, float height, sulfur_graphics_texture *source,
    sulfur_graphics_filter filter, float exposure_ev, sulfur_graphics_tone_map tone_map);
sulfur_status sulfur_graphics_texture_copy_from_target(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    sulfur_graphics_target *source);
sulfur_status sulfur_graphics_target_resize(sulfur_graphics_target *target,
                                            uint32_t width, uint32_t height);
void sulfur_graphics_target_destroy(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_target_wait(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_begin(sulfur_graphics_target *target,
                                    uint32_t width, uint32_t height, float scale);
sulfur_status sulfur_graphics_clear(sulfur_graphics_target *target,
                                    sulfur_graphics_color color);
sulfur_status sulfur_graphics_draw(sulfur_graphics_target *target,
                                   sulfur_graphics_geometry *geometry,
                                   sulfur_graphics_color color);
sulfur_status sulfur_graphics_draw_native(sulfur_graphics_target *target,
                                          sulfur_graphics_record_function record,
                                          void *user);
sulfur_status sulfur_graphics_draw_spatial(sulfur_graphics_target *target,
                                           sulfur_graphics_geometry *geometry,
                                           sulfur_graphics_color color,
                                           sulfur_mat4f model, sulfur_mat4f view,
                                           sulfur_mat4f projection,
                                           sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_draw_spatial_normals(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_material_init(sulfur_graphics_material *material,
    sulfur_graphics_shading_model shading);
sulfur_status sulfur_graphics_material_validate(const sulfur_graphics_material *material);
sulfur_status sulfur_graphics_draw_spatial_material(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_directional_light *light, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_light_validate(const sulfur_graphics_light *light);
sulfur_status sulfur_graphics_draw_spatial_material_lights(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_light *lights, size_t light_count, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_lit_material_init(sulfur_graphics_lit_material *material,
    sulfur_graphics_shading_model shading);
sulfur_status sulfur_graphics_lit_material_validate(const sulfur_graphics_lit_material *material);
sulfur_status sulfur_graphics_draw_spatial_lit(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_shadow_render(sulfur_graphics_target *atlas,
    const sulfur_graphics_shadow_view *views, size_t view_count,
    const sulfur_graphics_shadow_caster *casters, size_t caster_count);
sulfur_status sulfur_graphics_shadow_atlas_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, uint64_t max_bytes, sulfur_graphics_target **atlas);
sulfur_status sulfur_graphics_shadow_atlas_memory(const sulfur_graphics_target *atlas, uint64_t *bytes);
sulfur_status sulfur_graphics_draw_shadow_atlas(sulfur_graphics_target *target,
    float x, float y, float width, float height, sulfur_graphics_texture *atlas);
sulfur_status sulfur_graphics_shadow_invalidate(sulfur_graphics_target *atlas,
    const sulfur_graphics_image_region *region);
sulfur_status sulfur_graphics_shadow_pack(uint32_t width, uint32_t height,
    sulfur_graphics_shadow_view *views, size_t view_count);
sulfur_status sulfur_graphics_shadow_views(const sulfur_graphics_light *light,
    const sulfur_graphics_shadow_camera *camera, const sulfur_graphics_shadow_bounds *bounds,
    sulfur_graphics_shadow_view *views, size_t view_count);
sulfur_status sulfur_graphics_draw_visual(sulfur_graphics_target *target, const sulfur_visual *visual,
    float x, float y, float width, float height);
sulfur_status sulfur_graphics_draw_textured(sulfur_graphics_target *target,
                                            sulfur_graphics_geometry *geometry,
                                            sulfur_graphics_texture *texture,
                                            const sulfur_graphics_image_region *region,
                                            sulfur_graphics_filter filter,
                                            sulfur_graphics_color color);
sulfur_status sulfur_graphics_draw_spatial_textured(
    sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    sulfur_graphics_texture *texture, const sulfur_graphics_image_region *region,
    sulfur_graphics_filter filter, sulfur_graphics_color color,
    sulfur_mat4f model, sulfur_mat4f view, sulfur_mat4f projection,
    sulfur_graphics_depth_state depth);
sulfur_status sulfur_graphics_push_state(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_pop_state(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_discard_state(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_set_mapping(sulfur_graphics_target *target,
                                          sulfur_mat4f geometry_to_pane);
sulfur_status sulfur_graphics_get_mapping(const sulfur_graphics_target *target,
                                          sulfur_mat4f *geometry_to_pane);
sulfur_status sulfur_graphics_apply_transform(sulfur_graphics_target *target,
                                              sulfur_mat4f transform);
sulfur_status sulfur_graphics_set_orthographic(sulfur_graphics_target *target,
                                               float left, float right,
                                               float top, float bottom);
sulfur_status sulfur_graphics_convert(sulfur_graphics_target *target,
                                      sulfur_graphics_space from,
                                      sulfur_graphics_space to,
                                      sulfur_vec3f point, sulfur_vec3f *result);
sulfur_status sulfur_graphics_set_clip(sulfur_graphics_target *target,
                                       float x, float y, float width, float height);
sulfur_status sulfur_graphics_set_clip_mapped(sulfur_graphics_target *target,
                                              float x, float y, float width, float height);
sulfur_status sulfur_graphics_get_clip_mapped(const sulfur_graphics_target *target,
                                              float *x, float *y, float *width, float *height);
sulfur_status sulfur_graphics_get_clip(const sulfur_graphics_target *target,
                                       float *x, float *y, float *width,
                                       float *height);
sulfur_status sulfur_graphics_fill_rect(sulfur_graphics_target *target,
                                        float x, float y, float width, float height,
                                        sulfur_graphics_color color);
sulfur_status sulfur_graphics_fill_rounded_rect(sulfur_graphics_target *target,
                                                float x, float y, float width, float height,
                                                float radius, sulfur_graphics_color color);
sulfur_status sulfur_graphics_fill_ellipse(sulfur_graphics_target *target,
                                           float x, float y, float width,
                                           float height, sulfur_graphics_color color);
sulfur_status sulfur_graphics_fill_path(sulfur_graphics_target *target,
    const sulfur_graphics_path_contour *contours, size_t contour_count,
    sulfur_graphics_fill_rule rule, sulfur_graphics_color color);
sulfur_status sulfur_graphics_stroke_line(sulfur_graphics_target *target,
                                          float x1, float y1, float x2, float y2,
                                          float thickness, sulfur_graphics_color color);
sulfur_status sulfur_graphics_stroke_rect(sulfur_graphics_target *target,
                                          float x, float y, float width, float height,
                                          float thickness, sulfur_graphics_color color);
/* Draws nonempty series of finite points in order on shared linear axes,
   with larger Y values toward the top. Steps hold the preceding value up to
   the next X. Bars are centered at X and extend from zero to Y. A single
   line or step sample draws a dot. Borrows all inputs for this call only.
   Use on the active frame's owning thread. Returns INVALID_RANGE if the
   data or labels cannot fit. Leaves the target mapping and clip unchanged. */
sulfur_status sulfur_graphics_draw_chart(sulfur_graphics_target *target,
    const sulfur_graphics_chart *chart, float x, float y, float width, float height);
sulfur_status sulfur_graphics_fill_rect_gradient(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    float radius, const sulfur_graphics_gradient_description *gradient);
sulfur_status sulfur_graphics_fill_ellipse_gradient(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    const sulfur_graphics_gradient_description *gradient);
sulfur_status sulfur_graphics_fill_path_gradient(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *contours,
    size_t contour_count, sulfur_graphics_fill_rule rule,
    const sulfur_graphics_gradient_description *gradient);
sulfur_status sulfur_graphics_stroke_path(
    sulfur_graphics_target *target, const sulfur_contour_f64 *contours,
    size_t contour_count, const sulfur_stroke_style_f64 *stroke_style,
    sulfur_graphics_color color);
sulfur_status sulfur_graphics_stroke_path_gradient(
    sulfur_graphics_target *target, const sulfur_contour_f64 *contours,
    size_t contour_count, const sulfur_stroke_style_f64 *stroke_style,
    const sulfur_graphics_gradient_description *gradient);
sulfur_status sulfur_graphics_push_clip_path(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *contours,
    size_t contour_count, sulfur_graphics_fill_rule rule);
sulfur_status sulfur_graphics_push_clip_union(
    sulfur_graphics_target *target,
    const sulfur_graphics_path_contour *const *shape_contours,
    const size_t *shape_contour_counts,
    const sulfur_graphics_fill_rule *shape_rules, size_t shape_count);
sulfur_status sulfur_graphics_pop_clip_path(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_draw_masked(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    sulfur_graphics_texture *source, sulfur_graphics_filter source_filter,
    sulfur_graphics_texture *mask, sulfur_graphics_filter mask_filter,
    sulfur_graphics_mask_mode mask_mode, float opacity);
sulfur_status sulfur_graphics_draw_pattern_masked(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    sulfur_graphics_texture *tile, sulfur_graphics_filter tile_filter,
    sulfur_mat3d tile_to_geometry, float tile_width, float tile_height,
    sulfur_graphics_texture *mask, float opacity);
sulfur_status sulfur_graphics_apply_filter(
    sulfur_graphics_target *target, const sulfur_graphics_filter_description *desc);
sulfur_status sulfur_graphics_draw_text(sulfur_graphics_target *target, const char *text,
                                        float x, float baseline, float size,
                                        float max_width, sulfur_graphics_color color);
sulfur_status sulfur_graphics_text_measure(sulfur_graphics_context *context,
                                           const char *text, float size, float *width);
float sulfur_graphics_text_baseline(sulfur_graphics_context *context,
                                    float top, float height, float size);
typedef struct sulfur_graphics_command_list sulfur_graphics_command_list;

typedef enum sulfur_graphics_command_kind {
    SULFUR_GRAPHICS_COMMAND_CLEAR,
    SULFUR_GRAPHICS_COMMAND_PUSH_STATE,
    SULFUR_GRAPHICS_COMMAND_POP_STATE,
    SULFUR_GRAPHICS_COMMAND_SET_MAPPING,
    SULFUR_GRAPHICS_COMMAND_APPLY_TRANSFORM,
    SULFUR_GRAPHICS_COMMAND_SET_ORTHOGRAPHIC,
    SULFUR_GRAPHICS_COMMAND_SET_CLIP,
    SULFUR_GRAPHICS_COMMAND_SET_CLIP_MAPPED,
    SULFUR_GRAPHICS_COMMAND_FILL_RECT,
    SULFUR_GRAPHICS_COMMAND_FILL_ROUNDED_RECT,
    SULFUR_GRAPHICS_COMMAND_FILL_ELLIPSE,
    SULFUR_GRAPHICS_COMMAND_STROKE_LINE,
    SULFUR_GRAPHICS_COMMAND_STROKE_RECT,
    SULFUR_GRAPHICS_COMMAND_DRAW,
    SULFUR_GRAPHICS_COMMAND_DRAW_TEXTURED,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_NORMALS,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_TEXTURED,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_MATERIAL,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_LIT,
    SULFUR_GRAPHICS_COMMAND_DRAW_SHADER,
    SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_SHADER,
    SULFUR_GRAPHICS_COMMAND_DRAW_TEXT,
    SULFUR_GRAPHICS_COMMAND_DRAW_COMMAND_LIST,
} sulfur_graphics_command_kind;

typedef struct sulfur_graphics_command {
    sulfur_graphics_command_kind kind;
    union {
        sulfur_graphics_color clear;
        sulfur_mat4f transform;
        struct {
            float left;
            float right;
            float top;
            float bottom;
        } orthographic;
        struct {
            float x;
            float y;
            float width;
            float height;
        } clip;
        struct {
            float x;
            float y;
            float width;
            float height;
            float radius;
            sulfur_graphics_color color;
        } rect;
        struct {
            float x1;
            float y1;
            float x2;
            float y2;
            float thickness;
            sulfur_graphics_color color;
        } line;
        struct {
            float x;
            float y;
            float width;
            float height;
            float thickness;
            sulfur_graphics_color color;
        } stroke_rect;
        struct {
            sulfur_graphics_geometry *geometry;
            sulfur_graphics_color color;
        } draw;
        struct {
            sulfur_graphics_geometry *geometry;
            sulfur_graphics_texture *texture;
            const sulfur_graphics_image_region *region;
            sulfur_graphics_filter filter;
            sulfur_graphics_color color;
        } draw_textured;
        struct {
            sulfur_graphics_geometry *geometry;
            sulfur_graphics_color color;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial;
        struct {
            sulfur_graphics_geometry *geometry;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial_normals;
        struct {
            sulfur_graphics_geometry *geometry;
            sulfur_graphics_texture *texture;
            const sulfur_graphics_image_region *region;
            sulfur_graphics_filter filter;
            sulfur_graphics_color color;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial_textured;
        struct {
            sulfur_graphics_geometry *geometry;
            const sulfur_graphics_material *material;
            const sulfur_graphics_light *lights;
            size_t light_count;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial_material;
        struct {
            sulfur_graphics_geometry *geometry;
            const sulfur_graphics_lit_material *material;
            const sulfur_graphics_lighting *lighting;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial_lit;
        struct {
            sulfur_graphics_geometry *geometry;
            const sulfur_graphics_shader_material *material;
        } draw_shader;
        struct {
            sulfur_graphics_geometry *geometry;
            const sulfur_graphics_shader_material *material;
            sulfur_mat4f model;
            sulfur_mat4f view;
            sulfur_mat4f projection;
            sulfur_graphics_depth_state depth;
        } draw_spatial_shader;
        struct {
            const char *text;
            float x;
            float baseline;
            float size;
            float max_width;
            sulfur_graphics_color color;
        } draw_text;
        const sulfur_graphics_command_list *command_list;
    } as;
} sulfur_graphics_command;

sulfur_status sulfur_graphics_submit_commands(sulfur_graphics_target *target,
    const sulfur_graphics_command *commands, size_t command_count);
sulfur_status sulfur_graphics_command_list_capture(sulfur_graphics_target *target,
    sulfur_graphics_command_list **list);
sulfur_status sulfur_graphics_command_list_replay(sulfur_graphics_target *target,
    const sulfur_graphics_command_list *list);
void sulfur_graphics_command_list_destroy(sulfur_graphics_command_list *list);

sulfur_status sulfur_graphics_present(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_end(sulfur_graphics_target *target);

#ifdef __cplusplus
}
#endif

#endif
