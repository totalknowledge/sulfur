#ifndef SULFUR_GRAPHICS_H
#define SULFUR_GRAPHICS_H

#include <sulfur/device.h>
#include <sulfur/math/transform.h>

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_graphics_context sulfur_graphics_context;
typedef struct sulfur_graphics_target sulfur_graphics_target;
typedef struct sulfur_graphics_geometry sulfur_graphics_geometry;
typedef struct sulfur_graphics_texture sulfur_graphics_texture;
typedef struct sulfur_graphics_sprite_geometry sulfur_graphics_sprite_geometry;
typedef struct sulfur_graphics_font sulfur_graphics_font;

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

typedef struct sulfur_graphics_geometry_desc {
    const float *positions;
    uint32_t position_components;
    uint32_t vertex_count;
    const float *colors;
    const float *texcoords;
    const uint32_t *indices;
    uint32_t index_count;
    sulfur_graphics_topology topology;
} sulfur_graphics_geometry_desc;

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

typedef struct sulfur_graphics_polygon_desc {
    const float *positions;
    const uint32_t *contour_vertex_counts;
    uint32_t contour_count;
    const float *colors;
    const float *texcoords;
    bool generate_texcoords;
} sulfur_graphics_polygon_desc;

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

typedef enum sulfur_graphics_fill_rule {
    SULFUR_GRAPHICS_FILL_NONZERO,
    SULFUR_GRAPHICS_FILL_EVEN_ODD,
} sulfur_graphics_fill_rule;

typedef struct sulfur_graphics_path_contour {
    const float *points;
    uint32_t point_count;
} sulfur_graphics_path_contour;

typedef struct sulfur_graphics_native {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
} sulfur_graphics_native;

typedef struct sulfur_graphics_native_geometry {
    VkBuffer vertices;
    VkBuffer indices;
    uint32_t vertex_count;
    uint32_t index_count;
    VkPrimitiveTopology topology;
    VkIndexType index_type;
    uint32_t vertex_stride;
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

typedef void (*sulfur_graphics_record_fn)(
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
                                              const sulfur_graphics_geometry_desc *desc,
                                              sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_polygon_create(sulfur_graphics_context *context,
                                             const sulfur_graphics_polygon_desc *desc,
                                             sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_sprite_geometry_create(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    const uint8_t *rgba, const sulfur_graphics_sprite_settings *settings,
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
sulfur_status sulfur_graphics_font_create(sulfur_graphics_context *context,
                                          const uint8_t *ttf_data, size_t byte_count,
                                          sulfur_graphics_font **font);
sulfur_status sulfur_graphics_font_destroy(sulfur_graphics_font *font);
sulfur_status sulfur_graphics_get_default_font(sulfur_graphics_context *context,
                                               sulfur_graphics_font **borrowed_font);
sulfur_status sulfur_graphics_font_get_metrics(const sulfur_graphics_font *font,
                                               float size,
                                               sulfur_graphics_font_metrics *metrics);
sulfur_status sulfur_graphics_font_measure(const sulfur_graphics_font *font,
                                           const char *utf8, float size,
                                           float *width);
sulfur_status sulfur_graphics_font_has_glyph(const sulfur_graphics_font *font,
                                             uint32_t codepoint, bool *supported);
sulfur_status sulfur_graphics_draw_font_text(
    sulfur_graphics_target *target, sulfur_graphics_font *font,
    const char *utf8, float x, float baseline, float size, float max_width,
    sulfur_graphics_text_alignment alignment, sulfur_graphics_color color);
sulfur_status sulfur_graphics_geometry_destroy(sulfur_graphics_geometry *geometry);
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
sulfur_status sulfur_graphics_texture_destroy(sulfur_graphics_texture *texture);
sulfur_status sulfur_graphics_target_create(sulfur_graphics_context *context,
                                            VkSurfaceKHR borrowed_surface,
                                            sulfur_graphics_target **target);
sulfur_status sulfur_graphics_offscreen_target_create(sulfur_graphics_context *context,
                                                      uint32_t width, uint32_t height,
                                                      sulfur_graphics_target **target);
sulfur_status sulfur_graphics_target_get_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **borrowed_texture);
sulfur_status sulfur_graphics_target_take_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_target_read_rgba8(sulfur_graphics_target *target,
                                                uint8_t *pixels, size_t byte_count);
sulfur_status sulfur_graphics_texture_copy_from_target(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    sulfur_graphics_target *source);
sulfur_status sulfur_graphics_target_resize(sulfur_graphics_target *target,
                                            uint32_t width, uint32_t height);
void sulfur_graphics_target_destroy(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_target_wait(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_begin(sulfur_graphics_target *target,
                                    uint32_t width, uint32_t height, uint32_t scale);
sulfur_status sulfur_graphics_clear(sulfur_graphics_target *target,
                                    sulfur_graphics_color color);
sulfur_status sulfur_graphics_draw(sulfur_graphics_target *target,
                                   sulfur_graphics_geometry *geometry,
                                   sulfur_graphics_color color);
sulfur_status sulfur_graphics_draw_native(sulfur_graphics_target *target,
                                          sulfur_graphics_record_fn record,
                                          void *user);
sulfur_status sulfur_graphics_draw_spatial(sulfur_graphics_target *target,
                                           sulfur_graphics_geometry *geometry,
                                           sulfur_graphics_color color,
                                           sulfur_mat4f model, sulfur_mat4f view,
                                           sulfur_mat4f projection,
                                           sulfur_graphics_depth_state depth);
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
sulfur_status sulfur_graphics_draw_text(sulfur_graphics_target *target, const char *text,
                                        float x, float baseline, float size,
                                        float max_width, sulfur_graphics_color color);
sulfur_status sulfur_graphics_text_measure(sulfur_graphics_context *context,
                                           const char *text, float size, float *width);
float sulfur_graphics_text_baseline(sulfur_graphics_context *context,
                                    float top, float height, float size);
sulfur_status sulfur_graphics_present(sulfur_graphics_target *target);
sulfur_status sulfur_graphics_end(sulfur_graphics_target *target);

#ifdef __cplusplus
}
#endif

#endif
