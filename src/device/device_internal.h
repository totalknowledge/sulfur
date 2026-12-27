#ifndef SULFUR_DEVICE_INTERNAL_H
#define SULFUR_DEVICE_INTERNAL_H

#include <sulfur/device.h>

#include <vulkan/vulkan.h>

#include <stdatomic.h>
#include <stdint.h>

struct sulfur_device_instance;
struct sulfur_logical_device;

struct sulfur_device_context {
    struct sulfur_device_instance *owner;
    VkInstance instance;
    uint32_t device_count;
    VkPhysicalDevice *physical_devices;
    sulfur_device_information *devices;
    atomic_size_t references;
    bool surface_maintenance_khr;
    bool surface_maintenance_ext;
};

struct sulfur_compute_execution;
struct sulfur_cache_entry;

struct sulfur_device {
    struct sulfur_logical_device *shared;
    sulfur_device_context *context;
    VkPhysicalDevice physical;
    const sulfur_device_information *info;
    VkDevice logical;
    VkQueue queue;
    uint32_t queue_family;
    bool present_fences, swapchain;
    bool wide_lines, large_points;
    float line_width_range[2], point_size_range[2];
    VkCommandPool command_pool;
    VkCommandBuffer command_buffer;
    VkFence transfer_fence;
    VkCommandBuffer compute_command_buffer;
    VkFence compute_fence;
    VkQueryPool compute_query_pool;
    uint32_t compute_query_capacity;
    struct sulfur_buffer **compute_buffers;
    VkDescriptorBufferInfo *compute_buffer_infos;
    VkWriteDescriptorSet *compute_writes;
    uint32_t compute_binding_capacity;
    uint64_t compute_descriptor_pool_creations;
    uint64_t compute_descriptor_set_allocations;
    uint64_t compute_descriptor_set_reuses;
    uint64_t compute_command_buffer_allocations;
    uint64_t compute_command_buffer_reuses;
    uint64_t compute_fence_creations;
    uint64_t compute_fence_reuses;
    uint64_t compute_query_pool_creations;
    uint64_t compute_query_pool_reuses;
    uint64_t compute_submissions;
    VkPhysicalDeviceMemoryProperties memory_properties;
    VkDeviceSize non_coherent_atom_size;
    sulfur_compute_capabilities enabled_features;
    uint32_t active_buffers;
    uint32_t active_allocations;
    uint64_t allocated_bytes;
    uint64_t peak_allocated_bytes;
    uint64_t uploaded_bytes;
    uint64_t downloaded_bytes;
    uint64_t same_device_copied_bytes;
    uint64_t cross_device_copied_bytes;
    uint32_t active_pipelines;
    struct sulfur_compute_execution *active_compute;
    struct sulfur_buffer_block *geometry_blocks;
};

sulfur_status sulfur_vk_status(VkResult result);
bool sulfur_extension_available(VkPhysicalDevice device, const char *required_extension);
sulfur_status sulfur_device_init_graphics(sulfur_device_context **context);
sulfur_status sulfur_device_open_graphics(sulfur_device_context *context, size_t index,
                                          VkSurfaceKHR surface, sulfur_device **device);
sulfur_status sulfur_device_open_video_queue(sulfur_device_context *context, size_t index, uint32_t family,
    VkVideoCodecOperationFlagBitsKHR operation, sulfur_device **device);
uint32_t sulfur_device_video_queue_mask(VkPhysicalDevice physical, VkVideoCodecOperationFlagBitsKHR operation);

sulfur_status sulfur_device_reuse_graphics(sulfur_device_context *context, size_t index,
    VkSurfaceKHR surface, sulfur_device **device);
sulfur_status sulfur_scheduler_place_graphics(sulfur_device_context *context, VkSurfaceKHR surface,
    sulfur_device **out);
size_t sulfur_scheduler_graphics_cache_budget(const sulfur_device *device);
VkPipelineCache sulfur_device_pipeline_cache(const sulfur_device *device);
VkResult sulfur_device_acquire_shader(const sulfur_device *device, const VkShaderModuleCreateInfo *info,
    VkShaderModule *module, struct sulfur_cache_entry **entry);
void sulfur_device_release_shader(const sulfur_device *device, VkShaderModule module, struct sulfur_cache_entry *entry);
typedef sulfur_status (*sulfur_device_place_fn)(sulfur_device *device, void *user);
sulfur_status sulfur_device_place(sulfur_compute_capabilities features, bool compute,
    sulfur_device_place_fn place, void *user, sulfur_device **device);
sulfur_status sulfur_device_share(const sulfur_device *source, sulfur_device **device);
bool sulfur_device_shares_queue(const sulfur_device *a, const sulfur_device *b);
uint32_t sulfur_device_graphics_queue_family(const sulfur_device *device);

sulfur_status sulfur_device_open_scheduled(sulfur_device_context *context, size_t index,
    sulfur_compute_capabilities required, sulfur_device **device);
bool sulfur_compute_features_supported(sulfur_compute_capabilities required,
    sulfur_compute_capabilities enabled);
bool sulfur_device_can_present(const sulfur_device *device, VkSurfaceKHR surface);
VkResult sulfur_device_queue_submit(sulfur_device *device, uint32_t count,
    const VkSubmitInfo *submits, VkFence fence);
VkResult sulfur_device_queue_present(sulfur_device *device, const VkPresentInfoKHR *present);
VkResult sulfur_device_queue_wait_idle(sulfur_device *device);
VkResult sulfur_device_wait_fences(sulfur_device *device, uint32_t count, const VkFence *fences,
    VkBool32 wait_all, uint64_t timeout);
VkResult sulfur_device_allocate_memory(sulfur_device *device, const VkMemoryAllocateInfo *allocate,
    VkDeviceMemory *memory);
void sulfur_device_free_memory(sulfur_device *device, VkDeviceMemory memory);

sulfur_device_type sulfur_device_type_from_vulkan(VkPhysicalDeviceType type);
uint32_t sulfur_device_decode_vulkan_version(uint32_t encoded_version);

struct sulfur_video_codec_configuration;
struct sulfur_video_frame;
struct sulfur_video_packet;
struct sulfur_video_backend;
typedef struct sulfur_vulkan_av1_session sulfur_vulkan_av1_session;

typedef struct sulfur_vulkan_av1_decode_picture {
    const StdVideoAV1SequenceHeader *sequence;
    const StdVideoDecodeAV1PictureInfo *picture;
    const void *bitstream;
    size_t bytes;
    uint32_t header_offset, tile_count;
    const uint32_t *tile_offsets, *tile_sizes;
    VkExtent2D coded, visible;
    int8_t reference_indices[VK_MAX_VIDEO_AV1_REFERENCES_PER_FRAME_KHR];
    bool show, existing;
    uint8_t existing_index;
} sulfur_vulkan_av1_decode_picture;

bool sulfur_vulkan_av1_decode_available(void);
sulfur_status sulfur_vulkan_av1_decode_picture_submit(sulfur_vulkan_av1_session **session,
    sulfur_device_context *devices,
    const struct sulfur_video_codec_configuration *config, const sulfur_vulkan_av1_decode_picture *picture,
    const struct sulfur_video_packet *packet, struct sulfur_video_frame **frame);
void sulfur_vulkan_av1_session_destroy(sulfur_vulkan_av1_session *session);
typedef struct sulfur_vulkan_av1_operations {
    bool (*decode_available)(sulfur_device_context **devices);
    void (*release_devices)(sulfur_device_context *devices);
    typeof(sulfur_vulkan_av1_decode_picture_submit) *decode;
    typeof(sulfur_vulkan_av1_session_destroy) *destroy;
    const struct sulfur_video_backend *encoder;
} sulfur_vulkan_av1_operations;
const sulfur_vulkan_av1_operations *sulfur_vulkan_av1_backend(void);

#endif
