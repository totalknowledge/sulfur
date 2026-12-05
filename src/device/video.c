#include <sulfur/video_vulkan.h>

#include "device_internal.h"

typedef struct av1_profile_chain {
    VkVideoDecodeAV1ProfileInfoKHR decode;
    VkVideoEncodeAV1ProfileInfoKHR encode;
    VkVideoProfileInfoKHR profile;
} av1_profile_chain;

sulfur_status sulfur_vulkan_video_discover(const sulfur_device_context *context, size_t index,
    sulfur_vulkan_video_queues *queues)
{
    if (!context || !queues) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= context->device_count) {
        return SULFUR_STATUS_INVALID_DEVICE_INDEX;
    }
    *queues = (sulfur_vulkan_video_queues){0};
    VkPhysicalDevice physical = context->physical_devices[index];
    queues->video_queue_extension = sulfur_extension_available(physical, VK_KHR_VIDEO_QUEUE_EXTENSION_NAME);
    if (!queues->video_queue_extension) {
        return SULFUR_STATUS_SUCCESS;
    }
    queues->decode_queue_extension = sulfur_extension_available(physical, VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME);
    queues->encode_queue_extension = sulfur_extension_available(physical, VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME);
    queues->av1_decode_extension = queues->decode_queue_extension &&
        sulfur_extension_available(physical, VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME);
    queues->av1_encode_extension = queues->encode_queue_extension &&
        sulfur_extension_available(physical, VK_KHR_VIDEO_ENCODE_AV1_EXTENSION_NAME);
    if (context->devices[index].vulkan_api_version >= VK_API_VERSION_1_3 ||
        sulfur_extension_available(physical, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)) {
        VkPhysicalDeviceSynchronization2Features synchronization = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES,
        };
        VkPhysicalDeviceFeatures2 features = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &synchronization,
        };
        vkGetPhysicalDeviceFeatures2(physical, &features);
        queues->synchronization2 = synchronization.synchronization2;
    }
    VkQueueFamilyVideoPropertiesKHR video[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    VkQueueFamilyProperties2 properties[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    uint32_t count = SULFUR_DEVICE_MAX_QUEUE_FAMILIES;
    for (uint32_t i = 0; i < count; ++i) {
        video[i] = (VkQueueFamilyVideoPropertiesKHR){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR};
        properties[i] = (VkQueueFamilyProperties2){
            .sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, .pNext = &video[i],
        };
    }
    vkGetPhysicalDeviceQueueFamilyProperties2(physical, &count, properties);
    for (uint32_t i = 0; i < count; ++i) {
        if (queues->av1_decode_extension && (properties[i].queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) &&
            (video[i].videoCodecOperations & VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR)) {
            queues->decode_queue_mask |= UINT32_C(1) << i;
        }
        if (queues->av1_encode_extension && (properties[i].queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_ENCODE_BIT_KHR) &&
            (video[i].videoCodecOperations & VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR)) {
            queues->encode_queue_mask |= UINT32_C(1) << i;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status profile_chain(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, av1_profile_chain *chain)
{
    if (!profile || profile->profile < STD_VIDEO_AV1_PROFILE_MAIN || profile->profile > STD_VIDEO_AV1_PROFILE_PROFESSIONAL ||
        (profile->film_grain && profile->encode) ||
        (profile->depth != VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR &&
         profile->depth != VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR &&
         profile->depth != VK_VIDEO_COMPONENT_BIT_DEPTH_12_BIT_KHR) ||
        (profile->chroma != VK_VIDEO_CHROMA_SUBSAMPLING_MONOCHROME_BIT_KHR &&
         profile->chroma != VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR &&
         profile->chroma != VK_VIDEO_CHROMA_SUBSAMPLING_422_BIT_KHR &&
         profile->chroma != VK_VIDEO_CHROMA_SUBSAMPLING_444_BIT_KHR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vulkan_video_queues queues;
    sulfur_status status = sulfur_vulkan_video_discover(context, index, &queues);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!(profile->encode ? queues.encode_queue_mask : queues.decode_queue_mask)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    chain->decode = (VkVideoDecodeAV1ProfileInfoKHR){
        .sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PROFILE_INFO_KHR,
        .stdProfile = profile->profile, .filmGrainSupport = profile->film_grain,
    };
    chain->encode = (VkVideoEncodeAV1ProfileInfoKHR){
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_PROFILE_INFO_KHR, .stdProfile = profile->profile,
    };
    chain->profile = (VkVideoProfileInfoKHR){
        .sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR,
        .pNext = profile->encode ? (const void *)&chain->encode : (const void *)&chain->decode,
        .videoCodecOperation = profile->encode ? VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR :
            VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR,
        .chromaSubsampling = profile->chroma, .lumaBitDepth = profile->depth,
        .chromaBitDepth = profile->chroma == VK_VIDEO_CHROMA_SUBSAMPLING_MONOCHROME_BIT_KHR ?
            VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR : profile->depth,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status video_query_status(VkResult result)
{
    switch (result) {
        case VK_ERROR_VIDEO_PICTURE_LAYOUT_NOT_SUPPORTED_KHR:
        case VK_ERROR_VIDEO_PROFILE_OPERATION_NOT_SUPPORTED_KHR:
        case VK_ERROR_VIDEO_PROFILE_FORMAT_NOT_SUPPORTED_KHR:
        case VK_ERROR_VIDEO_PROFILE_CODEC_NOT_SUPPORTED_KHR:
        case VK_ERROR_VIDEO_STD_VERSION_NOT_SUPPORTED_KHR:
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return SULFUR_STATUS_UNSUPPORTED;
        case VK_INCOMPLETE: return SULFUR_STATUS_INVALID_RANGE;
        default: return sulfur_vk_status(result);
    }
}

sulfur_status sulfur_vulkan_video_get_av1(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, sulfur_vulkan_video_av1_capabilities *capabilities)
{
    if (!capabilities) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *capabilities = (sulfur_vulkan_video_av1_capabilities){0};
    av1_profile_chain chain;
    sulfur_status status = profile_chain(context, index, profile, &chain);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR query = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)
        vkGetInstanceProcAddr(context->instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");
    if (!query) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkVideoDecodeAV1CapabilitiesKHR av1_decode = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_CAPABILITIES_KHR};
    VkVideoDecodeCapabilitiesKHR decode = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, .pNext = &av1_decode,
    };
    VkVideoEncodeAV1CapabilitiesKHR av1_encode = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_CAPABILITIES_KHR};
    VkVideoEncodeCapabilitiesKHR encode = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_CAPABILITIES_KHR, .pNext = &av1_encode,
    };
    VkVideoCapabilitiesKHR result = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR,
        .pNext = profile->encode ? (void *)&encode : (void *)&decode,
    };
    status = video_query_status(query(context->physical_devices[index], &chain.profile, &result));
    if (status == SULFUR_STATUS_SUCCESS) {
        result.pNext = NULL;
        *capabilities = (sulfur_vulkan_video_av1_capabilities){
            .video = result, .max_level = profile->encode ? av1_encode.maxLevel : av1_decode.maxLevel,
            .decode_flags = decode.flags, .rate_control_modes = encode.rateControlModes,
            .coded_alignment = av1_encode.codedPictureAlignment, .max_bitrate = encode.maxBitrate,
            .max_quality_levels = encode.maxQualityLevels,
        };
    }
    return status;
}

sulfur_status sulfur_vulkan_video_av1_formats(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, VkImageUsageFlags usage, uint32_t *count,
    VkVideoFormatPropertiesKHR *formats)
{
    if (!count || !usage) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    av1_profile_chain chain;
    sulfur_status status = profile_chain(context, index, profile, &chain);
    if (status != SULFUR_STATUS_SUCCESS) {
        *count = 0;
        return status;
    }
    PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR query = (PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR)
        vkGetInstanceProcAddr(context->instance, "vkGetPhysicalDeviceVideoFormatPropertiesKHR");
    if (!query) {
        *count = 0;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkVideoProfileListInfoKHR list = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, .profileCount = 1, .pProfiles = &chain.profile,
    };
    VkPhysicalDeviceVideoFormatInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR, .pNext = &list, .imageUsage = usage,
    };
    if (formats) {
        for (uint32_t i = 0; i < *count; ++i) {
            formats[i] = (VkVideoFormatPropertiesKHR){.sType = VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR};
        }
    }
    return video_query_status(query(context->physical_devices[index], &info, count, formats));
}
