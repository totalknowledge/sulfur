#ifndef SULFUR_GRAPHICS_INTERNAL_H
#define SULFUR_GRAPHICS_INTERNAL_H

#include <math.h>
#include <sulfur/graphics.h>
#include <sulfur/cache.h>
#include <sulfur/text.h>

#include "device/device_internal.h"
#include "memory/memory_internal.h"

struct sulfur_graphics_primitive {
    float bounds[4];
    float color[4];
    float detail[4];
    float extra[4];
    float clip[4];
};

struct sulfur_graphics_edge {
    float x1;
    float y1;
    float x2;
    float y2;
};

struct sulfur_graphics_aux_vec4 {
    float v[4];
};

struct sulfur_graphics_font {
    sulfur_graphics_context *context;
    sulfur_font *native;
    struct hb_font_t *shaper; /* Created by the first shaping call. Reads native's bytes. */
    uint64_t revision;
    bool owned;
};

enum graphics_material_layout {
    GRAPHICS_MATERIAL_BASE,
    GRAPHICS_MATERIAL_LAYERS,
    GRAPHICS_MATERIAL_OPTICAL,
    GRAPHICS_MATERIAL_OPTICAL_MINIMAL,
    GRAPHICS_MATERIAL_FULL,
    GRAPHICS_MATERIAL_PACKED,
    GRAPHICS_MATERIAL_LAYOUT_COUNT,
};

struct graphics_resource_request {
    void *user;
    sulfur_status (*create)(void *user, void **object, size_t *bytes);
    sulfur_status (*destroy)(void *object);
};

struct sulfur_graphics_context {
    sulfur_device_context *device_context;
    sulfur_device *device;
    sulfur_cache *resources;
    uint32_t resource_class;
    const struct graphics_resource_request *resource_request;
    struct sulfur_graphics_font font;
    struct sulfur_graphics_font symbol_font;
    bool symbol_font_ready;
    sulfur_graphics_font **preferences;
    size_t preference_count;
    bool rtl;
    uint64_t text_revision;
    uint32_t font_count;
    uint32_t target_count;
    uint32_t geometry_count;
    uint32_t scene_renderer_count;
    uint32_t texture_count;
    uint32_t cached_texture_count, cached_geometry_count;
    uint32_t shader_count;
    sulfur_graphics_shader *active_shader;
    uint64_t batch_submission;
    uint64_t resource_revision;
    VkDescriptorSetLayout texture_descriptor_layout;
    VkDescriptorSetLayout material_descriptor_layout[GRAPHICS_MATERIAL_LAYOUT_COUNT];
    uint32_t material_sample_limit, material_varying_limit;
    VkDescriptorSetLayout material_pack_layout;
    VkPipelineLayout material_pack_pipeline_layout;
    VkPipeline material_pack_pipeline;
    VkPipeline optical_depth_pipeline;
    struct sulfur_graphics_environment_backend *environment_backend;
    struct graphics_sampler_cache *material_samplers;
    uint32_t material_sampler_count;
    sulfur_graphics_texture *material_neutral;
    float retention_preference;
    uint64_t retained_pane_bytes;
    const void *mesh_image_requirement_images;
    const void *mesh_image_requirement_materials;
    uint32_t mesh_image_requirement_image_count;
    uint32_t mesh_image_requirement_material_count;
    uint8_t *mesh_image_requirements;
    VkResult *release_wait;
};

static inline VkResult graphics_wait_for_release(sulfur_graphics_context *context)
{
    if (context->release_wait == NULL) {
        return sulfur_device_queue_wait_idle(context->device);
    }
    if (*context->release_wait == VK_NOT_READY) {
        *context->release_wait = sulfur_device_queue_wait_idle(context->device);
    }
    return *context->release_wait;
}

sulfur_status graphics_resource_acquire(sulfur_graphics_context *context, const char *key,
    const struct graphics_resource_request *request, sulfur_cache_entry **entry);
void *graphics_resource_object(const sulfur_cache_entry *entry);

typedef struct sulfur_mesh_asset sulfur_mesh_asset;

struct sulfur_graphics_geometry {
    sulfur_graphics_context *context;
    sulfur_cache_entry *resident;
    sulfur_buffer *vertices;
    sulfur_buffer *indices;
    sulfur_buffer *indirect;
    sulfur_buffer *fog_depths;
    sulfur_buffer *material_attributes;
    uint32_t *uv_sets;
    uint32_t uv_set_count, tangent_offset;
    uint32_t vertex_count;
    uint32_t index_count;
    uint64_t vertex_offset, index_offset, indirect_offset;
    sulfur_graphics_topology topology;
    uint32_t frame_references;
    bool release_pending;
    bool has_texcoords;
    bool has_normals;
    bool shared_buffers;
    uint64_t revision;
    float bounds_min[3];
    float bounds_max[3];
};

struct sulfur_graphics_sprite_mesh {
    float *positions;
    float *texcoords;
    uint32_t *indices;
    uint32_t vertex_count;
    uint32_t index_count;
};

struct sulfur_graphics_sprite_geometry {
    sulfur_graphics_context *context;
    sulfur_graphics_geometry *geometry;
    struct sulfur_graphics_sprite_mesh mesh;
    uint8_t *rgba;
    uint32_t width;
    uint32_t height;
    sulfur_graphics_sprite_settings settings;
};

struct sulfur_graphics_texture {
    bool hdr;
    bool shadow;
    uint64_t revision;
    sulfur_graphics_context *context;
    sulfur_graphics_target *owner_target;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkImageView data_view;
    sulfur_graphics_texture *numeric_mips;
    uint32_t mip_levels;
    VkSampler samplers[2];
    VkDescriptorPool descriptor_pool;
    VkDescriptorSet descriptor_sets[2];
    VkCommandPool upload_pool;
    VkCommandBuffer upload_command;
    VkFence upload_fence;
    uint32_t width;
    uint32_t height;
    uint32_t depth, array_layers;
    VkImageViewType view_type;
    VkComponentMapping components;
    uint32_t frame_references;
    bool initialized;
    bool shared_samplers;
    bool premultiplied;
    bool supports_data_view;
    bool separate_data;
    bool authored_levels;
    bool block_compressed;
    bool reoriented;
    bool compressed_variant;
    bool shader_storage;
    VkFormat upload_format;
    VkImageUsageFlags usage;
    bool frame_owned;
    bool release_pending;
    struct sulfur_graphics_texture_watcher *watchers;
    VkDeviceSize allocated_size;
    struct sulfur_memory_budget *budget;
    sulfur_graphics_texture *deferred_next;
};

struct sulfur_graphics_texture_watcher {
    sulfur_graphics_texture *texture;
    void *owner;
    void (*invalidate)(void *owner);
    struct sulfur_graphics_texture_watcher *texture_next;
    struct sulfur_graphics_texture_watcher *owner_next;
};

struct sulfur_graphics_environment_image {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    uint32_t layers;
    uint32_t levels;
    VkDeviceSize size;
};

static inline sulfur_graphics_environment_source scene_environment_description(const sulfur_environment_source *source)
{
    return (sulfur_graphics_environment_source){
        .type = source->type, .encoding = source->encoding, .pixels = source->pixels, .byte_count = source->byte_count,
        .width = source->width, .height = source->height, .image = source->image, .color = source->color,
        .ground = source->ground, .sun_color = source->sun_color, .sun_direction = source->sun_direction,
        .sun_exponent = source->sun_exponent, .backdrop = source->backdrop,
    };
}

struct sulfur_graphics_environment {
    sulfur_graphics_texture lifetime;
    sulfur_cache_entry *resident;
    struct sulfur_graphics_environment_image images[3];
    VkImageView backdrop_view;
    bool background_only;
    VkDescriptorPool pool;
    VkDescriptorSet set;
    sulfur_graphics_environment_stats stats;
};

struct sulfur_graphics_pane_cache {
    struct sulfur_graphics_primitive *primitives;
    struct sulfur_graphics_edge *edges;
    struct sulfur_graphics_aux_vec4 *aux;
    uint8_t *aux_tags;
    struct sulfur_graphics_draw *draws;
    size_t primitive_count;
    size_t edge_count;
    size_t aux_count;
    size_t draw_count;
    int32_t x;
    int32_t y;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t pane_width;
    uint32_t pane_height;
    float scale;
    bool retain_textures;
    bool full_frame;
};

enum sulfur_graphics_geometry_pipeline {
    SULFUR_GRAPHICS_PIPELINE_UNLIT,
    SULFUR_GRAPHICS_PIPELINE_TEXTURE,
    SULFUR_GRAPHICS_PIPELINE_NORMAL,
    SULFUR_GRAPHICS_PIPELINE_MATERIAL_UNLIT,
    SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL,
    SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING,
    SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL_BASIC,
    SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING_BASIC,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_TRADITIONAL,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR,
    SULFUR_GRAPHICS_PIPELINE_PBR_TEXTURE_LAYERS,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_TEXTURE_LAYERS,
    SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_MAPS,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MAPS,
    SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_COMPACT,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_COMPACT,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MINIMAL,
    SULFUR_GRAPHICS_PIPELINE_PBR_PACKED,
    SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_PACKED,
    SULFUR_GRAPHICS_PIPELINE_SHADOW,
    SULFUR_GRAPHICS_PIPELINE_SHADOW_OPAQUE,
    SULFUR_GRAPHICS_GEOMETRY_PIPELINE_COUNT,
};

#define SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT 11U
#define SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT 9U
#define SULFUR_GRAPHICS_MATERIAL_MAP_COUNT (SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + SULFUR_PBR_LAYER_MAP_COUNT)
#define SULFUR_GRAPHICS_MATERIAL_SAMPLING_COUNT (SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT + SULFUR_PBR_LAYER_MAP_COUNT)
#define SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT (SULFUR_GRAPHICS_MATERIAL_MAP_COUNT + 1U)

struct sulfur_graphics_draw {
    sulfur_graphics_geometry *geometry;
    sulfur_graphics_shader *shader;
    sulfur_graphics_shader_inputs shader_inputs;
    sulfur_graphics_record_function native_record;
    void *native_user;
    sulfur_graphics_texture *texture;
    sulfur_graphics_texture *texture2;
    sulfur_graphics_image_region region;
    sulfur_graphics_filter filter;
    sulfur_graphics_filter filter2;
    sulfur_graphics_color color;
    uint32_t primitive_end;
    float clip[4];
    sulfur_mat4f transform;
    sulfur_mat3f normal_matrix;
    uint32_t pipeline_state;
    sulfur_graphics_topology topology;
    uint32_t first_index;
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t instance_data_offset;
    uint32_t instance_data_stride;
    float line_width;
    uint32_t composite_mode;
    uint32_t aux_offset;
    uint32_t clip_head;
    uint32_t composite_flags;
    float composite_rect[4];
    float composite_extra[4];
    bool composite_replace;
    bool visualize_normals;
    bool use_material;
    enum graphics_material_layout material_layout;
    bool transmission, blended_material, environment_background, basic_material;
    VkSampler material_samplers[SULFUR_GRAPHICS_MATERIAL_SAMPLING_COUNT];
    uint32_t material_data_maps;
    uint32_t packed_material_offset;
    bool shadow_depth;
    sulfur_graphics_shading_model material_shading;
    sulfur_graphics_material_map material_maps[SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT];
    VkDescriptorSet material_set;
    sulfur_graphics_environment *environment;
    sulfur_graphics_environment *reflection;
    bool soft;
    float soft_projection[4];
    float soft_offset;
};

sulfur_status graphics_shader_retain_material(sulfur_graphics_context *context,
    const sulfur_graphics_shader_material *material);
void graphics_shader_release_material(const sulfur_graphics_shader_material *material);
sulfur_status graphics_draw_shader_range(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth, sulfur_graphics_topology topology,
    uint32_t first_index, uint32_t index_count);

static inline bool graphics_material_transmits(const sulfur_graphics_lit_material *material)
{
    return material->surface.shading == SULFUR_GRAPHICS_SHADING_PBR &&
        material->layers.optics.transmission > 0.f &&
        (material->metallic < 1.f || material->metallic_map.texture != NULL);
}

void graphics_destroy_material_samplers(sulfur_graphics_context *context);
void graphics_mesh_clear_image_requirements(sulfur_graphics_context *context);
sulfur_status graphics_apply_soft_fade(sulfur_graphics_target *target, size_t first_draw,
    const sulfur_graphics_soft_fade *soft, sulfur_mat4f projection);
VkSamplerCreateInfo graphics_material_sampler_info(sulfur_graphics_map_sampling sampling,
    sulfur_graphics_material_map map);
sulfur_status graphics_material_sampler(sulfur_graphics_context *context, sulfur_graphics_map_sampling sampling,
    sulfur_graphics_material_map map, VkSampler *sampler);
sulfur_status graphics_material_attributes(sulfur_graphics_geometry *geometry,
    const sulfur_mesh_attribute_set *sets, uint32_t count, const sulfur_vec4f *tangents,
    struct sulfur_memory_budget *budget);
sulfur_status graphics_material_uv_offset(const sulfur_graphics_geometry *geometry, uint32_t set, uint32_t *offset);
sulfur_status graphics_texture_upload_rgba_buffer(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, const sulfur_buffer *buffer, sulfur_graphics_texture **texture);
sulfur_status graphics_target_copy_pixels(sulfur_graphics_target *target, sulfur_buffer *buffer, bool hdr);
void graphics_texture_record_upload(const sulfur_graphics_texture *texture, VkCommandBuffer command, VkBuffer staging,
    sulfur_graphics_image_region region, VkDeviceSize offset, VkDeviceSize layer_bytes,
    const VkBufferImageCopy *authored);
sulfur_status graphics_select_device(sulfur_graphics_context *context, VkSurfaceKHR surface);
sulfur_status sulfur_graphics_flush_shader_work(sulfur_graphics_context *context);
void graphics_texture_invalidate(sulfur_graphics_texture *texture);
sulfur_status graphics_texture_reorient(sulfur_graphics_texture *texture, const sulfur_graphics_texture *source,
    const sulfur_image_layout *layout, VkFormat output_format, VkFormat input_format);
void sulfur_graphics_environment_backend_destroy(sulfur_graphics_context *context);
VkDescriptorImageInfo sulfur_graphics_environment_specular(const sulfur_graphics_environment *environment);
VkDescriptorSetLayout sulfur_graphics_environment_layout(const sulfur_graphics_context *context);
sulfur_graphics_geometry *sulfur_graphics_environment_quad(sulfur_graphics_context *context);
bool sulfur_graphics_environment_settings_valid(const sulfur_graphics_environment_settings *settings);

struct sulfur_graphics_pane_segment {
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    size_t primitive_start;
    size_t primitive_end;
    size_t edge_start;
    size_t edge_end;
    size_t aux_start;
    size_t aux_end;
    size_t draw_start;
    size_t draw_end;
    size_t pane_index;
    size_t sequence;
    int32_t stacking_order;
    bool visible;
    VkRect2D scissor;
};

struct sulfur_graphics_text_cache {
    uint64_t revision;
    char *text;
    float x;
    float baseline;
    float size;
    float max_width;
    float clip[4];
    float pane_origin[2];
    float scale;
    sulfur_mat4f mapping;
    struct sulfur_graphics_primitive *primitives;
    size_t primitive_count;
    struct sulfur_graphics_edge *edges;
    size_t edge_count;
};

struct sulfur_graphics_retired_swapchain {
    VkSwapchainKHR swapchain;
    VkSemaphore *rendered;
    VkFence *present_fences;
    bool *presented;
    uint32_t image_count;
    struct sulfur_graphics_retired_swapchain *next;
};

struct sulfur_graphics_shadow_region {
    sulfur_graphics_shadow_view view;
    uint64_t signature;
    size_t first_draw;
    size_t end_draw;
    bool dirty;
};

struct sulfur_graphics_state {
    sulfur_mat4f mapping;
    float clip[4];
    uint32_t clip_path_head, clip_path_depth;
    uint32_t clip_path_stack[32];
    size_t primitive_count, edge_count, aux_count, draw_count;
    sulfur_graphics_texture *deferred_textures;
    float modulate[4];
    bool modulate_enabled;
};

struct sulfur_graphics_recording_info {
    sulfur_graphics_context *context;
    uint32_t width, height;
    float scale;
    float pane_x, pane_y;
    bool active;
};

static inline uint32_t sulfur_graphics_scaled_extent(uint32_t size, float scale)
{
    if (size == 0U || !isfinite(scale) || scale <= 0.0f) {
        return 0U;
    }
    double scaled = (double)size * (double)scale;
    if (scaled >= (double)INT32_MAX) {
        return (uint32_t)INT32_MAX;
    }
    long long rounded = llround(scaled);
    return rounded > 0 ? (uint32_t)rounded : 1U;
}

struct graphics_material_pack_job {
    VkDescriptorImageInfo image;
    VkDescriptorSet set;
    uint32_t offset, width, height, levels;
};

struct sulfur_graphics_target {
    sulfur_graphics_context *context;
    bool shadow_atlas;
    uint64_t shadow_max_bytes;
    struct sulfur_graphics_shadow_region *shadow_regions;
    size_t shadow_region_count;
    size_t shadow_region_capacity;
    struct sulfur_graphics_shadow_region *shadow_updates;
    size_t shadow_update_count;
    size_t shadow_update_capacity;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkFormat format;
    VkExtent2D extent;
    VkImage *images;
    VkImageView *views;
    VkFramebuffer *framebuffers;
    uint32_t image_count;
    VkRenderPass render_pass, transmission_render_pass, resume_render_pass;
    sulfur_graphics_texture *transmission_image;
    struct sulfur_graphics_target *transmission_target;
    uint32_t transmission_padding[2];
    float transmission_projection_scale;
    bool linear_optical_frame;
    const struct sulfur_graphics_target *optical_source;
    struct sulfur_graphics_target *optical_visibility;
    sulfur_buffer *optical_order;
    VkDescriptorPool optical_order_pool;
    VkDescriptorSet optical_order_set;
    VkQueryPool optical_peel_query;
    uint32_t optical_order_key, optical_order_index;
    bool transfer_source;
    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline;
    VkPipeline geometry_pipelines[SULFUR_GRAPHICS_GEOMETRY_PIPELINE_COUNT][5][32][2];
    VkPipelineLayout geometry_pipeline_layouts[SULFUR_GRAPHICS_GEOMETRY_PIPELINE_COUNT];
    VkImage depth_image;
    VkDeviceMemory depth_memory;
    VkDeviceSize depth_allocated_size;
    struct sulfur_memory_budget *budget;
    VkImageView depth_view;
    VkFormat depth_format;
    bool depth_copyable;
    VkImage soft_depth_image;
    VkDeviceMemory soft_depth_memory;
    VkDeviceSize soft_depth_allocated_size;
    VkImageView soft_depth_view;
    uint32_t soft_image_index;
    bool soft_frame, soft_depth_current;
    struct graphics_post *post;
    sulfur_post_process post_settings;
    sulfur_graphics_texture *post_lut;
    sulfur_mat4f post_projection;
    bool post_projection_valid, post_frame;
    VkPipelineLayout composite_pipeline_layout;
    VkPipeline composite_blend_pipeline;
    VkPipeline composite_replace_pipeline;
    VkDescriptorSetLayout descriptor_layout;
    VkDescriptorPool descriptor_pool;
    VkDescriptorSet descriptor_set;
    VkDescriptorPool material_descriptor_pool;
    uint32_t material_descriptor_capacity;
    sulfur_buffer *packed_material;
    VkDescriptorPool material_pack_pool;
    uint32_t material_pack_capacity;
    struct graphics_material_pack_job *material_pack_jobs;
    size_t material_pack_count, material_pack_job_capacity;
    VkCommandPool command_pool;
    VkCommandBuffer command_buffer;
    VkSemaphore acquired;
    VkSemaphore *rendered;
    VkFence *present_fences;
    bool *presented;
    VkFence fence;
    VkFence acquire_fence;
    bool acquire_pending;
    bool fence_submitted;
    bool recreate_swapchain;
    sulfur_graphics_presentation_preference presentation_preference;
    sulfur_graphics_presentation_preference applied_presentation_preference;
    sulfur_graphics_presentation_mode presentation_mode;
    bool closing;
    bool trace_wsi;
    uint64_t swapchain_generation;
    uint64_t submission_id;
    sulfur_buffer *primitives_buffer;
    sulfur_buffer *edges_buffer;
    sulfur_buffer *aux_buffer;
    struct sulfur_graphics_primitive *primitives;
    size_t primitive_count;
    size_t primitive_capacity;
    struct sulfur_graphics_edge *edges;
    size_t edge_count;
    size_t edge_capacity;
    struct sulfur_graphics_aux_vec4 *aux;
    uint8_t *aux_tags;
    size_t aux_count;
    size_t aux_capacity;
    struct sulfur_graphics_state *states;
    size_t state_count, state_capacity;
    uint32_t clip_path_head;
    uint32_t clip_path_stack[32];
    uint32_t clip_path_depth;
    sulfur_graphics_texture *deferred_textures;
    sulfur_graphics_texture *in_flight_textures;
    struct sulfur_graphics_draw *draws;
    size_t draw_count;
    size_t draw_capacity;
    struct sulfur_graphics_pane_segment *pane_segments;
    size_t pane_segment_count;
    size_t pane_segment_capacity;
    const void *active_pane;
    float pane_origin[2];
    float pane_size[2];
    float pane_clip[4];
    sulfur_mat4f mapping;
    uint32_t width;
    uint32_t height;
    float scale;
    float clip[4];
    float modulate[4];
    bool modulate_enabled;
    struct sulfur_graphics_text_cache text_cache;
    struct sulfur_graphics_retired_swapchain *retired;
    sulfur_status failure_status;
    bool frame_active;
    bool suspended;
    bool registered;
    bool offscreen;
    sulfur_graphics_texture *offscreen_texture;
};

sulfur_status sulfur_graphics_add_primitive(sulfur_graphics_target *target,
                                            struct sulfur_graphics_primitive primitive);
void sulfur_graphics_set_modulation(sulfur_graphics_target *target, float red, float green, float blue,
    float alpha);
void sulfur_graphics_get_modulation(const sulfur_graphics_target *target, float modulate[4]);
sulfur_status sulfur_graphics_polygon_triangulate(
    const sulfur_graphics_polygon_description *desc, uint32_t **indices,
    uint32_t *index_count);
sulfur_status sulfur_graphics_sprite_mesh_build(
    uint32_t width, uint32_t height, const uint8_t *rgba,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, struct sulfur_graphics_sprite_mesh *mesh);
void sulfur_graphics_sprite_mesh_free(struct sulfur_graphics_sprite_mesh *mesh);
void sulfur_graphics_font_release(sulfur_graphics_font *font);
sulfur_status sulfur_graphics_draw_image(sulfur_graphics_target *target, const sulfur_image *image,
    float x, float y, float width, float height);
struct sulfur_graphics_recording_info sulfur_graphics_target_recording(const sulfur_graphics_target *target);
void sulfur_graphics_reset_path_clip(sulfur_graphics_target *target);
uint32_t sulfur_graphics_current_path_clip(const sulfur_graphics_target *target);
sulfur_graphics_context *sulfur_graphics_texture_update_context(const sulfur_graphics_texture *texture);
sulfur_graphics_context *sulfur_graphics_sprite_context(const sulfur_graphics_sprite_geometry *sprite);
sulfur_status sulfur_graphics_push_clip_union_with_shape_clips(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *const *shape_contours,
    const size_t *shape_contour_counts, const sulfur_graphics_fill_rule *shape_rules,
    const uint32_t *shape_clips, size_t shape_count);
sulfur_status sulfur_graphics_add_edge(sulfur_graphics_target *target,
                                       struct sulfur_graphics_edge edge);
sulfur_status sulfur_graphics_pane_begin(sulfur_graphics_target *target,
                                         const void *pane, int32_t x, int32_t y,
                                         uint32_t width, uint32_t height,
                                         int32_t stacking_order, size_t pane_index,
                                         bool visible);
sulfur_status sulfur_graphics_pane_end(sulfur_graphics_target *target,
                                       const void *pane);
sulfur_status sulfur_graphics_pane_cache_capture(sulfur_graphics_target *target,
    struct sulfur_graphics_pane_cache **cache);
sulfur_status sulfur_graphics_pane_cache_replay(sulfur_graphics_target *target,
    const struct sulfur_graphics_pane_cache *cache);
void sulfur_graphics_pane_cache_destroy(struct sulfur_graphics_pane_cache *cache);
sulfur_status sulfur_graphics_watch_draw_textures(sulfur_graphics_target *target,
    size_t draw_start, struct sulfur_graphics_texture_watcher **watchers,
    void *owner, void (*invalidate)(void *owner));
void sulfur_graphics_unwatch_textures(struct sulfur_graphics_texture_watcher **watchers);
uint64_t sulfur_graphics_shadow_content_hash(const sulfur_graphics_shadow_view *views, size_t view_count,
    const sulfur_graphics_shadow_caster *casters, size_t caster_count);
void sulfur_graphics_release_draws_from(sulfur_graphics_target *target, size_t first);
sulfur_status sulfur_graphics_present_result(sulfur_graphics_target *target, bool *presented);
bool sulfur_graphics_target_has_active_frame(const sulfur_graphics_target *target);
void sulfur_graphics_target_cancel_frame(sulfur_graphics_target *target);
bool sulfur_graphics_target_cancel_stale_frame(sulfur_graphics_target *target,
    uint32_t width, uint32_t height, float scale);
sulfur_status sulfur_graphics_target_destroy_checked(sulfur_graphics_target **owner);
void sulfur_graphics_geometry_release_idle(sulfur_graphics_geometry *geometry);
void sulfur_graphics_texture_release_idle(sulfur_graphics_texture *texture);
sulfur_status sulfur_graphics_geometry_create_mesh(sulfur_graphics_context *context,
    const sulfur_mesh_asset *mesh, const sulfur_graphics_geometry_buffers *buffers, sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_draw_material_range(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_light *lights, size_t light_count, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    sulfur_graphics_topology topology, uint32_t first_index, uint32_t index_count);
sulfur_status sulfur_graphics_draw_lit_range(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    sulfur_graphics_topology topology, uint32_t first_index, uint32_t index_count);
sulfur_status sulfur_graphics_geometry_create_budgeted(sulfur_graphics_context *context,
    const sulfur_graphics_geometry_description *desc, struct sulfur_memory_budget *budget,
    sulfur_graphics_geometry **geometry);
sulfur_status sulfur_graphics_texture_create_budgeted(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, const uint8_t *rgba, bool premultiplied,
    struct sulfur_memory_budget *budget, sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_offscreen_target_create_budgeted(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    struct sulfur_memory_budget *budget, sulfur_graphics_target **target);
void sulfur_graphics_target_defer_texture_destroy(
    sulfur_graphics_target *target, sulfur_graphics_texture *texture);
void sulfur_graphics_target_reclaim_deferred(
    sulfur_graphics_target *target, sulfur_graphics_texture *stop);
typedef struct sulfur_graphics_instance_style {
    sulfur_vec4f tint, uv;
} sulfur_graphics_instance_style;

sulfur_status sulfur_graphics_draw_instances(sulfur_graphics_target *target, size_t first_draw,
    const sulfur_mat4f *models, const sulfur_graphics_instance_style *styles, uint32_t count,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_coverage original_coverage);

#endif
