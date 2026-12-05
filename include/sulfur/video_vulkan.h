#ifndef SULFUR_VIDEO_VULKAN_H
#define SULFUR_VIDEO_VULKAN_H

#include <sulfur/device.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_vulkan_video_queues {
    bool video_queue_extension, decode_queue_extension, encode_queue_extension;
    bool av1_decode_extension, av1_encode_extension, synchronization2;
    uint32_t decode_queue_mask, encode_queue_mask;
} sulfur_vulkan_video_queues;

typedef struct sulfur_vulkan_video_av1_profile {
    bool encode, film_grain;
    StdVideoAV1Profile profile;
    VkVideoChromaSubsamplingFlagBitsKHR chroma;
    VkVideoComponentBitDepthFlagBitsKHR depth;
} sulfur_vulkan_video_av1_profile;

typedef struct sulfur_vulkan_video_av1_capabilities {
    VkVideoCapabilitiesKHR video;
    StdVideoAV1Level max_level;
    VkVideoDecodeCapabilityFlagsKHR decode_flags;
    VkVideoEncodeRateControlModeFlagsKHR rate_control_modes;
    VkExtent2D coded_alignment;
    uint64_t max_bitrate;
    uint32_t max_quality_levels;
} sulfur_vulkan_video_av1_capabilities;

sulfur_status sulfur_vulkan_video_discover(const sulfur_device_context *context, size_t index,
    sulfur_vulkan_video_queues *queues);
sulfur_status sulfur_vulkan_video_get_av1(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, sulfur_vulkan_video_av1_capabilities *capabilities);
sulfur_status sulfur_vulkan_video_av1_formats(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, VkImageUsageFlags usage, uint32_t *count,
    VkVideoFormatPropertiesKHR *formats);

#ifdef __cplusplus
}
#endif

#endif
