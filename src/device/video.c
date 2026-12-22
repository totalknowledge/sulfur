#include <sulfur/video_vulkan.h>
#include <sulfur/video.h>

#include "device_internal.h"
#include "memory/memory_internal.h"

#include <stdlib.h>
#include <string.h>
#include <threads.h>

sulfur_status sulfur_video_frame_wrap_storage(const sulfur_video_frame_description *desc, void *native,
    sulfur_video_native_release_function release, size_t (*read)(void *, sulfur_video_plane[3]),
    sulfur_status (*transfer)(void *, void *), sulfur_video_frame **frame);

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
    if (queues->av1_decode_extension) {
        queues->decode_queue_mask = sulfur_device_video_queue_mask(physical, VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR);
    }
    if (queues->av1_encode_extension) {
        queues->encode_queue_mask = sulfur_device_video_queue_mask(physical, VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR);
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

static sulfur_status query_av1(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, sulfur_vulkan_video_av1_capabilities *capabilities,
    VkVideoEncodeCapabilitiesKHR *encode_details, VkVideoEncodeAV1CapabilitiesKHR *av1_details)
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
        if (encode_details && av1_details) {
            *av1_details = av1_encode;
            *encode_details = encode;
            encode_details->pNext = av1_details;
        }
    }
    return status;
}

sulfur_status sulfur_vulkan_video_get_av1(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, sulfur_vulkan_video_av1_capabilities *capabilities)
{
    return query_av1(context, index, profile, capabilities, NULL, NULL);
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

enum { AV1_DPB_SLOTS = 9, AV1_VIRTUAL_SLOTS = 8 };

typedef struct video_buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *mapped;
    VkDeviceSize size;
    bool coherent;
} video_buffer;

typedef struct video_image {
    VkImage image;
    VkImageView view;
    VkDeviceMemory memory;
    VkImageLayout layouts[AV1_DPB_SLOTS];
} video_image;

struct sulfur_vulkan_av1_session {
    sulfur_device *device;
    VkVideoSessionKHR session;
    VkVideoSessionParametersKHR parameters;
    VkQueryPool decode_feedback;
    VkDeviceMemory *session_memory;
    uint32_t session_memory_count, slots;
    VkExtent2D extent;
    sulfur_vulkan_video_av1_capabilities capabilities;
    VkVideoEncodeCapabilitiesKHR encode_caps;
    VkVideoEncodeAV1CapabilitiesKHR encode_av1_caps;
    av1_profile_chain chain;
    video_buffer bits, staging;
    video_image dpb, picture;
    int8_t references[AV1_VIRTUAL_SLOTS];
    StdVideoDecodeAV1ReferenceInfo saved[AV1_DPB_SLOTS];
    VkExtent2D reference_extent[AV1_DPB_SLOTS];
    sulfur_video_frame *display[AV1_DPB_SLOTS];
    bool initialized, coincide, high_depth;
    PFN_vkCreateVideoSessionKHR create_session;
    PFN_vkDestroyVideoSessionKHR destroy_session;
    PFN_vkCreateVideoSessionParametersKHR create_parameters;
    PFN_vkDestroyVideoSessionParametersKHR destroy_parameters;
    PFN_vkCmdBeginVideoCodingKHR begin;
    PFN_vkCmdControlVideoCodingKHR control;
    PFN_vkCmdEndVideoCodingKHR end;
    PFN_vkCmdDecodeVideoKHR decode;
    PFN_vkCmdEncodeVideoKHR encode_frame;
    PFN_vkCmdPipelineBarrier2 barrier;
};

static void destroy_image(sulfur_device *device, video_image *image)
{
    vkDestroyImageView(device->logical, image->view, NULL);
    vkDestroyImage(device->logical, image->image, NULL);
    sulfur_device_free_memory(device, image->memory);
}

static void destroy_buffer(sulfur_device *device, video_buffer *buffer)
{
    if (buffer->mapped) {
        vkUnmapMemory(device->logical, buffer->memory);
    }
    vkDestroyBuffer(device->logical, buffer->buffer, NULL);
    sulfur_device_free_memory(device, buffer->memory);
}

void sulfur_vulkan_av1_session_destroy(sulfur_vulkan_av1_session *state)
{
    if (!state) {
        return;
    }
    sulfur_device *device = state->device;
    if (device) {
        for (uint32_t i = 0; i < state->slots; ++i) {
            sulfur_video_frame_release(state->display[i]);
        }
        vkDestroyQueryPool(device->logical, state->decode_feedback, NULL);
        if (state->parameters) {
            state->destroy_parameters(device->logical, state->parameters, NULL);
        }
        if (state->session) {
            state->destroy_session(device->logical, state->session, NULL);
        }
        for (uint32_t i = 0; i < state->session_memory_count; ++i) {
            sulfur_device_free_memory(device, state->session_memory[i]);
        }
        destroy_image(device, &state->picture);
        destroy_image(device, &state->dpb);
        destroy_buffer(device, &state->bits);
        destroy_buffer(device, &state->staging);
        sulfur_device_close(device);
    }
    free(state->session_memory);
    free(state);
}

static sulfur_status allocate_video_memory(sulfur_device *device, VkMemoryRequirements requirements,
    bool mapped, VkDeviceMemory *allocation, uint32_t *type)
{
    *type = sulfur_select_memory_type(device->info, requirements.memoryTypeBits, requirements.size,
        mapped ? SULFUR_MEMORY_HOST : SULFUR_MEMORY_DEVICE,
        (sulfur_memory_properties){.host_visible = mapped},
        (sulfur_memory_properties){.host_coherent = mapped});
    if (*type == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size, .memoryTypeIndex = *type};
    return sulfur_vk_status(sulfur_device_allocate_memory(device, &allocate, allocation));
}

static sulfur_status make_buffer(sulfur_vulkan_av1_session *state, video_buffer *buffer,
    VkDeviceSize size, VkBufferUsageFlags usage, bool profiled)
{
    sulfur_device *device = state->device;
    const VkVideoProfileListInfoKHR profiles = {.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR,
        .profileCount = 1, .pProfiles = &state->chain.profile};
    const VkBufferCreateInfo create = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = profiled ? &profiles : NULL, .size = size, .usage = usage};
    VkResult result = vkCreateBuffer(device->logical, &create, NULL, &buffer->buffer);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device->logical, buffer->buffer, &requirements);
    uint32_t type;
    const sulfur_status status = allocate_video_memory(device, requirements, true, &buffer->memory, &type);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    result = vkBindBufferMemory(device->logical, buffer->buffer, buffer->memory, 0);
    if (result == VK_SUCCESS) {
        result = vkMapMemory(device->logical, buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->mapped);
    }
    buffer->size = size;
    buffer->coherent = (device->memory_properties.memoryTypes[type].propertyFlags &
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    return sulfur_vk_status(result);
}

static sulfur_status sync_buffer(sulfur_device *device, const video_buffer *buffer, bool flush)
{
    if (buffer->coherent) {
        return SULFUR_STATUS_SUCCESS;
    }
    const VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = buffer->memory, .size = VK_WHOLE_SIZE};
    return sulfur_vk_status(flush ? vkFlushMappedMemoryRanges(device->logical, 1, &range) :
        vkInvalidateMappedMemoryRanges(device->logical, 1, &range));
}

static sulfur_status make_image(sulfur_vulkan_av1_session *state, video_image *image, uint32_t layers,
    const VkVideoFormatPropertiesKHR *format, VkImageUsageFlags usage)
{
    sulfur_device *device = state->device;
    const VkVideoProfileListInfoKHR profiles = {.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR,
        .profileCount = 1, .pProfiles = &state->chain.profile};
    const VkImageCreateInfo create = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &profiles,
        .flags = format->imageCreateFlags, .imageType = VK_IMAGE_TYPE_2D, .format = format->format,
        .extent = {state->extent.width, state->extent.height, 1}, .mipLevels = 1, .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = format->imageTiling, .usage = usage};
    VkResult result = vkCreateImage(device->logical, &create, NULL, &image->image);
    if (result != VK_SUCCESS) {
        return video_query_status(result);
    }
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device->logical, image->image, &requirements);
    uint32_t type;
    const sulfur_status status = allocate_video_memory(device, requirements, false, &image->memory, &type);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    result = vkBindImageMemory(device->logical, image->image, image->memory, 0);
    if (result == VK_SUCCESS) {
        const VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = image->image, .viewType = layers == 1 ? VK_IMAGE_VIEW_TYPE_2D : VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            .format = format->format, .components = format->componentMapping,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
        result = vkCreateImageView(device->logical, &view, NULL, &image->view);
    }
    return video_query_status(result);
}

static sulfur_status bind_session_memory(sulfur_vulkan_av1_session *state)
{
    sulfur_device *device = state->device;
    PFN_vkGetVideoSessionMemoryRequirementsKHR get = (PFN_vkGetVideoSessionMemoryRequirementsKHR)
        vkGetDeviceProcAddr(device->logical, "vkGetVideoSessionMemoryRequirementsKHR");
    PFN_vkBindVideoSessionMemoryKHR bind = (PFN_vkBindVideoSessionMemoryKHR)
        vkGetDeviceProcAddr(device->logical, "vkBindVideoSessionMemoryKHR");
    if (!get || !bind) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t count = 0;
    VkResult result = get(device->logical, state->session, &count, NULL);
    if (result != VK_SUCCESS || !count) {
        return sulfur_vk_status(result);
    }
    VkVideoSessionMemoryRequirementsKHR *requirements = calloc(count, sizeof(*requirements));
    VkBindVideoSessionMemoryInfoKHR *bindings = calloc(count, sizeof(*bindings));
    state->session_memory = calloc(count, sizeof(*state->session_memory));
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (requirements && bindings && state->session_memory) {
        for (uint32_t i = 0; i < count; ++i) {
            requirements[i].sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR;
        }
        status = sulfur_vk_status(get(device->logical, state->session, &count, requirements));
        for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            uint32_t type;
            status = allocate_video_memory(device, requirements[i].memoryRequirements, false,
                &state->session_memory[i], &type);
            if (status == SULFUR_STATUS_SUCCESS) {
                ++state->session_memory_count;
                bindings[i] = (VkBindVideoSessionMemoryInfoKHR){
                    .sType = VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR,
                    .memoryBindIndex = requirements[i].memoryBindIndex, .memory = state->session_memory[i],
                    .memorySize = requirements[i].memoryRequirements.size,
                };
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_vk_status(bind(device->logical, state->session, count, bindings));
        }
    }
    free(bindings);
    free(requirements);
    return status;
}

static sulfur_status choose_format(const sulfur_device_context *context, size_t index,
    const sulfur_vulkan_video_av1_profile *profile, VkImageUsageFlags usage, VkVideoFormatPropertiesKHR *format)
{
    uint32_t count = 0;
    sulfur_status status = sulfur_vulkan_video_av1_formats(context, index, profile, usage, &count, NULL);
    if (status != SULFUR_STATUS_SUCCESS || count == 0) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_UNSUPPORTED;
    }
    VkVideoFormatPropertiesKHR *available = calloc(count, sizeof(*available));
    if (!available) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    status = sulfur_vulkan_video_av1_formats(context, index, profile, usage, &count, available);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = SULFUR_STATUS_UNSUPPORTED;
        const VkFormat expected = profile->depth == VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR ?
            VK_FORMAT_G8_B8R8_2PLANE_420_UNORM : VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
        for (uint32_t i = 0; i < count; ++i) {
            if (available[i].format == expected && available[i].imageType == VK_IMAGE_TYPE_2D &&
                available[i].imageTiling == VK_IMAGE_TILING_OPTIMAL && (available[i].imageUsageFlags & usage) == usage &&
                !(available[i].imageCreateFlags & (VK_IMAGE_CREATE_DISJOINT_BIT | VK_IMAGE_CREATE_PROTECTED_BIT))) {
                *format = available[i];
                status = SULFUR_STATUS_SUCCESS;
                break;
            }
        }
    }
    free(available);
    return status;
}

static bool supports_av1_queue(sulfur_device_context *context, size_t index, bool encode, uint32_t *family)
{
    sulfur_vulkan_video_queues queues;
    if (context->devices[index].type == SULFUR_DEVICE_TYPE_CPU ||
        sulfur_vulkan_video_discover(context, index, &queues) != SULFUR_STATUS_SUCCESS ||
        !queues.synchronization2) {
        return false;
    }
    const uint32_t mask = encode ? queues.encode_queue_mask : queues.decode_queue_mask;
    for (uint32_t i = 0; i < context->devices[index].queue_family_count; ++i) {
        if ((mask & (UINT32_C(1) << i)) && context->devices[index].queue_families[i].transfer) {
            *family = i;
            return true;
        }
    }
    return false;
}

static bool decode_available(sulfur_device_context **devices)
{
    *devices = NULL;
    sulfur_device_context *context = NULL;
    if (sulfur_device_init(&context) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    uint32_t family;
    for (size_t i = 0; i < context->device_count; ++i) {
        if (supports_av1_queue(context, i, false, &family)) {
            *devices = context;
            return true;
        }
    }
    sulfur_device_destroy(context);
    return false;
}

bool sulfur_vulkan_av1_decode_available(void)
{
    sulfur_device_context *devices = NULL;
    const bool available = decode_available(&devices);
    sulfur_device_destroy(devices);
    return available;
}

static uint32_t round_up(uint32_t extent, uint32_t alignment)
{
    return (extent + alignment - 1) / alignment * alignment;
}

static bool queue_reports_status(const sulfur_device *device)
{
    VkQueueFamilyQueryResultStatusPropertiesKHR status[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    VkQueueFamilyProperties2 queues[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    uint32_t count = device->queue_family + 1;
    for (uint32_t i = 0; i < count; ++i) {
        status[i] = (VkQueueFamilyQueryResultStatusPropertiesKHR){
            .sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_QUERY_RESULT_STATUS_PROPERTIES_KHR};
        queues[i] = (VkQueueFamilyProperties2){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, .pNext = &status[i]};
    }
    vkGetPhysicalDeviceQueueFamilyProperties2(device->physical, &count, queues);
    return device->queue_family < count && status[device->queue_family].queryResultStatusSupport;
}

static VkVideoEncodeRateControlModeFlagBitsKHR encode_rate_mode(sulfur_video_rate_control rate)
{
    switch (rate) {
        case SULFUR_VIDEO_RATE_VBR: return VK_VIDEO_ENCODE_RATE_CONTROL_MODE_VBR_BIT_KHR;
        case SULFUR_VIDEO_RATE_CBR: return VK_VIDEO_ENCODE_RATE_CONTROL_MODE_CBR_BIT_KHR;
        default: return VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR;
    }
}

static VkVideoEncodeFeedbackFlagsKHR encode_feedback_flags(void)
{
    return VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR |
        VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR;
}

static sulfur_status open_session(sulfur_vulkan_av1_session *state, sulfur_device_context *context,
    size_t index, uint32_t family, const sulfur_vulkan_video_av1_profile *profile, VkExtent2D extent,
    const void *parameters, const sulfur_video_codec_configuration *config)
{
    sulfur_status status = query_av1(context, index, profile, &state->capabilities,
        &state->encode_caps, &state->encode_av1_caps);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkVideoCapabilitiesKHR *caps = &state->capabilities.video;
    if (extent.width < caps->minCodedExtent.width || extent.height < caps->minCodedExtent.height ||
        extent.width > caps->maxCodedExtent.width || extent.height > caps->maxCodedExtent.height ||
        caps->maxDpbSlots < (profile->encode ? 2U : AV1_DPB_SLOTS) ||
        caps->maxActiveReferencePictures < (profile->encode ? 1U : VK_MAX_VIDEO_AV1_REFERENCES_PER_FRAME_KHR)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (profile->encode) {
        const VkVideoEncodeCapabilitiesKHR *encode = &state->encode_caps;
        const VkVideoEncodeAV1CapabilitiesKHR *av1 = &state->encode_av1_caps;
        const VkVideoEncodeRateControlModeFlagBitsKHR mode = encode_rate_mode(config->rate_control);
        const VkVideoEncodeFeedbackFlagsKHR feedback = encode_feedback_flags();
        if (!(encode->rateControlModes & mode) || (encode->supportedEncodeFeedbackFlags & feedback) != feedback ||
            !av1->superblockSizes || !av1->codedPictureAlignment.width || !av1->codedPictureAlignment.height ||
            extent.width % av1->codedPictureAlignment.width || extent.height % av1->codedPictureAlignment.height ||
            (config->keyframe_interval > 1 && (!av1->singleReferenceNameMask || !av1->maxSingleReferenceCount)) ||
            (mode != VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR &&
                ((uint64_t)config->bitrate_kbps * 1000 > encode->maxBitrate || encode->maxRateControlLayers == 0))) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    state->coincide = !profile->encode &&
        (state->capabilities.decode_flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR);
    state->high_depth = profile->depth == VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR;
    state->slots = profile->encode ? 2 : AV1_DPB_SLOTS;
    memset(state->references, -1, sizeof(state->references));
    state->extent = extent;
    const VkImageUsageFlags picture_usage = profile->encode ?
        VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT :
        VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const VkImageUsageFlags dpb_usage = (profile->encode ? VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR :
        VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR) | (state->coincide ? picture_usage : 0);
    VkVideoFormatPropertiesKHR dpb, picture;
    status = choose_format(context, index, profile, dpb_usage, &dpb);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    picture = dpb;
    if (!state->coincide) {
        status = choose_format(context, index, profile, picture_usage, &picture);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    status = profile_chain(context, index, profile, &state->chain);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_device_open_video_queue(context, index, family, state->chain.profile.videoCodecOperation,
        &state->device);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkDevice logical = state->device->logical;
    state->create_session = (PFN_vkCreateVideoSessionKHR)vkGetDeviceProcAddr(logical, "vkCreateVideoSessionKHR");
    state->destroy_session = (PFN_vkDestroyVideoSessionKHR)vkGetDeviceProcAddr(logical, "vkDestroyVideoSessionKHR");
    state->create_parameters = (PFN_vkCreateVideoSessionParametersKHR)
        vkGetDeviceProcAddr(logical, "vkCreateVideoSessionParametersKHR");
    state->destroy_parameters = (PFN_vkDestroyVideoSessionParametersKHR)
        vkGetDeviceProcAddr(logical, "vkDestroyVideoSessionParametersKHR");
    state->begin = (PFN_vkCmdBeginVideoCodingKHR)vkGetDeviceProcAddr(logical, "vkCmdBeginVideoCodingKHR");
    state->control = (PFN_vkCmdControlVideoCodingKHR)vkGetDeviceProcAddr(logical, "vkCmdControlVideoCodingKHR");
    state->end = (PFN_vkCmdEndVideoCodingKHR)vkGetDeviceProcAddr(logical, "vkCmdEndVideoCodingKHR");
    state->decode = (PFN_vkCmdDecodeVideoKHR)vkGetDeviceProcAddr(logical, "vkCmdDecodeVideoKHR");
    state->encode_frame = (PFN_vkCmdEncodeVideoKHR)vkGetDeviceProcAddr(logical, "vkCmdEncodeVideoKHR");
    state->barrier = (PFN_vkCmdPipelineBarrier2)vkGetDeviceProcAddr(logical,
        context->devices[index].vulkan_api_version >= VK_API_VERSION_1_3 ? "vkCmdPipelineBarrier2" :
        "vkCmdPipelineBarrier2KHR");
    if (!state->create_session || !state->destroy_session || !state->create_parameters ||
        !state->destroy_parameters || !state->begin || !state->control || !state->end || !state->barrier ||
        (profile->encode ? !state->encode_frame : !state->decode)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkVideoSessionCreateInfoKHR create = {.sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR,
        .queueFamilyIndex = family, .pVideoProfile = &state->chain.profile,
        .pictureFormat = picture.format, .maxCodedExtent = extent, .referencePictureFormat = dpb.format,
        .maxDpbSlots = state->slots, .maxActiveReferencePictures = profile->encode ? 1 :
            VK_MAX_VIDEO_AV1_REFERENCES_PER_FRAME_KHR, .pStdHeaderVersion = &caps->stdHeaderVersion};
    status = video_query_status(state->create_session(logical, &create, NULL, &state->session));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = bind_session_memory(state);
    }
    VkVideoEncodeAV1SessionParametersCreateInfoKHR encode_parameters;
    StdVideoEncodeAV1OperatingPointInfo operating_point;
    StdVideoAV1SequenceHeader encode_sequence;
    if (profile->encode) {
        encode_parameters = *(const VkVideoEncodeAV1SessionParametersCreateInfoKHR *)parameters;
        operating_point = encode_parameters.pStdOperatingPoints[0];
        operating_point.seq_level_idx = state->capabilities.max_level;
        encode_parameters.pStdOperatingPoints = &operating_point;
        encode_sequence = *encode_parameters.pStdSequenceHeader;
        encode_sequence.flags.use_128x128_superblock =
            !(state->encode_av1_caps.superblockSizes & VK_VIDEO_ENCODE_AV1_SUPERBLOCK_SIZE_64_BIT_KHR);
        encode_parameters.pStdSequenceHeader = &encode_sequence;
        parameters = &encode_parameters;
    }
    const VkVideoSessionParametersCreateInfoKHR parameter_info = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR,
        .pNext = parameters, .videoSession = state->session,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = video_query_status(state->create_parameters(logical, &parameter_info, NULL, &state->parameters));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_image(state, &state->dpb, state->slots, &dpb, dpb_usage);
    }
    if (status == SULFUR_STATUS_SUCCESS && !state->coincide) {
        status = make_image(state, &state->picture, 1, &picture, picture_usage);
    }
    const VkDeviceSize bit_alignment = caps->minBitstreamBufferSizeAlignment;
    const VkDeviceSize maximum = config->max_packet_bytes;
    if (maximum > UINT64_MAX - bit_alignment) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_buffer(state, &state->bits, (maximum + bit_alignment - 1) & ~(bit_alignment - 1),
            profile->encode ? VK_BUFFER_USAGE_VIDEO_ENCODE_DST_BIT_KHR : VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR, true);
    }
    if (status == SULFUR_STATUS_SUCCESS && profile->encode) {
        const VkDeviceSize staging = (VkDeviceSize)round_up(extent.width, 2) * round_up(extent.height, 2) *
            (state->high_depth ? 3 : 2);
        status = make_buffer(state, &state->staging, staging,
            profile->encode ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    }
    if (status == SULFUR_STATUS_SUCCESS && !profile->encode && queue_reports_status(state->device)) {
        const VkQueryPoolCreateInfo query = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .pNext = &state->chain.profile, .queryType = VK_QUERY_TYPE_RESULT_STATUS_ONLY_KHR, .queryCount = 1};
        status = sulfur_vk_status(vkCreateQueryPool(logical, &query, NULL, &state->decode_feedback));
    }
    return status;
}

static sulfur_status start_session(sulfur_vulkan_av1_session **output, sulfur_device_context *devices,
    const sulfur_vulkan_video_av1_profile *profile,
    VkExtent2D extent, const void *parameters, const sulfur_video_codec_configuration *config)
{
    sulfur_device_context *owned = NULL;
    if (!devices && sulfur_device_init(&owned) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_device_context *context = devices ? devices : owned;
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    for (size_t i = 0; i < context->device_count; ++i) {
        uint32_t family;
        if (!supports_av1_queue(context, i, profile->encode, &family)) {
            continue;
        }
        sulfur_vulkan_av1_session *state = calloc(1, sizeof(*state));
        if (!state) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        status = open_session(state, context, i, family, profile, extent, parameters, config);
        if (status == SULFUR_STATUS_SUCCESS) {
            *output = state;
            break;
        }
        sulfur_vulkan_av1_session_destroy(state);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
            break;
        }
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_device_destroy(owned);
    return status;
}

static void transition_image(sulfur_vulkan_av1_session *state, video_image *image, uint32_t layer,
    VkImageLayout layout, VkPipelineStageFlags2 source_stage, VkAccessFlags2 source_access,
    VkPipelineStageFlags2 destination_stage, VkAccessFlags2 destination_access)
{
    const VkImageLayout old = image->layouts[layer];
    const VkImageMemoryBarrier2 barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = old == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_2_NONE : source_stage,
        .srcAccessMask = old == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : source_access,
        .dstStageMask = destination_stage, .dstAccessMask = destination_access,
        .oldLayout = old, .newLayout = layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1}};
    const VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier};
    state->barrier(state->device->command_buffer, &dependency);
    image->layouts[layer] = layout;
}

static sulfur_status begin_commands(sulfur_vulkan_av1_session *state)
{
    sulfur_device *device = state->device;
    VkResult result = vkResetCommandBuffer(device->command_buffer, 0);
    if (result == VK_SUCCESS) {
        const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        result = vkBeginCommandBuffer(device->command_buffer, &begin);
    }
    return sulfur_vk_status(result);
}

static sulfur_status submit_commands(sulfur_vulkan_av1_session *state, VkSemaphore signal)
{
    sulfur_device *device = state->device;
    VkResult result = vkEndCommandBuffer(device->command_buffer);
    if (result == VK_SUCCESS) {
        result = vkResetFences(device->logical, 1, &device->transfer_fence);
    }
    if (result == VK_SUCCESS) {
        const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
            .pCommandBuffers = &device->command_buffer, .signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1 : 0,
            .pSignalSemaphores = signal != VK_NULL_HANDLE ? &signal : NULL};
        result = sulfur_device_queue_submit(device, 1, &submit, device->transfer_fence);
    }
    if (result == VK_SUCCESS) {
        result = sulfur_device_wait_fences(device, 1, &device->transfer_fence, VK_TRUE, UINT64_MAX);
    }
    return sulfur_vk_status(result);
}

static void reset_coding(sulfur_vulkan_av1_session *state)
{
    const VkVideoCodingControlInfoKHR reset = {.sType = VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR,
        .flags = VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR};
    state->control(state->device->command_buffer, &reset);
}

static VkVideoPictureResourceInfoKHR picture_resource(const video_image *image, uint32_t layer, VkExtent2D extent)
{
    return (VkVideoPictureResourceInfoKHR){.sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR,
        .codedExtent = extent, .baseArrayLayer = layer, .imageViewBinding = image->view};
}

static size_t plane_copies(const sulfur_vulkan_av1_session *state, uint32_t layer, VkExtent2D extent,
    VkBufferImageCopy copies[2])
{
    const uint32_t bytes = state->high_depth ? 2 : 1;
    const size_t offset = ((size_t)extent.width * extent.height * bytes + 3) & ~(size_t)3;
    copies[0] = (VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0, layer, 1},
        .imageExtent = {extent.width, extent.height, 1}};
    copies[1] = (VkBufferImageCopy){.bufferOffset = offset,
        .imageSubresource = {VK_IMAGE_ASPECT_PLANE_1_BIT, 0, layer, 1},
        .imageExtent = {(extent.width + 1) / 2, (extent.height + 1) / 2, 1}};
    return offset;
}

typedef struct av1_frame_storage {
    sulfur_device *device;
    sulfur_buffer *buffer;
    VkSemaphore ready;
    sulfur_video_frame_description desc;
    sulfur_video_frame *cpu;
    size_t chroma;
    mtx_t lock;
    bool consumed;
} av1_frame_storage;

static void release_frame_storage(void *opaque)
{
    av1_frame_storage *frame = opaque;
    sulfur_video_frame_release(frame->cpu);
    sulfur_buffer_destroy(frame->buffer);
    if (frame->device) {
        vkDestroySemaphore(frame->device->logical, frame->ready, NULL);
        (void)sulfur_device_close(frame->device);
    }
    mtx_destroy(&frame->lock);
    free(frame);
}

static size_t read_frame_storage(void *opaque, sulfur_video_plane planes[3])
{
    av1_frame_storage *frame = opaque;
    mtx_lock(&frame->lock);
    if (!frame->cpu) {
        void *data = malloc(frame->buffer->size);
        sulfur_status status = data ? sulfur_buffer_read(frame->buffer, 0, data, frame->buffer->size) :
            SULFUR_STATUS_ALLOCATION_FAILED;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_video_frame_create(&frame->desc, frame->buffer->size, &frame->cpu);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_video_frame_planes(frame->cpu, planes);
            memcpy(planes[0].data, data, planes[0].stride * planes[0].rows);
            memcpy(planes[1].data, (const uint8_t *)data + frame->chroma, planes[1].stride * planes[1].rows);
        }
        free(data);
    }
    const size_t count = sulfur_video_frame_planes(frame->cpu, planes);
    mtx_unlock(&frame->lock);
    return count;
}

static sulfur_status transfer_frame_storage(void *opaque, void *destination)
{
    av1_frame_storage *frame = opaque;
    sulfur_buffer *target = destination;
    sulfur_device *device = target->device;
    if (device->logical != frame->device->logical ||
        device->queue_family != sulfur_device_graphics_queue_family(frame->device) ||
        target->size < frame->buffer->size) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    mtx_lock(&frame->lock);
    if (frame->cpu) {
        mtx_unlock(&frame->lock);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_buffer_retain_graphics(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        mtx_unlock(&frame->lock);
        return status;
    }
    sulfur_vulkan_av1_session commands = {.device = device};
    status = begin_commands(&commands);
    if (status == SULFUR_STATUS_SUCCESS) {
        const VkBufferCopy copy = {.size = frame->buffer->size};
        vkCmdCopyBuffer(device->command_buffer, frame->buffer->handle, target->handle, 1, &copy);
        const VkBufferMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = target->handle, .size = VK_WHOLE_SIZE};
        vkCmdPipelineBarrier(device->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 1, &barrier, 0, NULL);
        VkResult result = vkEndCommandBuffer(device->command_buffer);
        if (result == VK_SUCCESS) {
            result = vkResetFences(device->logical, 1, &device->transfer_fence);
        }
        if (result == VK_SUCCESS) {
            const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .waitSemaphoreCount = frame->consumed ? 0 : 1, .pWaitSemaphores = &frame->ready,
                .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &device->command_buffer};
            result = sulfur_device_queue_submit(device, 1, &submit, device->transfer_fence);
            if (result == VK_SUCCESS) {
                frame->consumed = true;
                result = sulfur_device_wait_fences(device, 1, &device->transfer_fence, VK_TRUE, UINT64_MAX);
            }
        }
        status = sulfur_vk_status(result);
    }
    sulfur_buffer_release_graphics(target);
    mtx_unlock(&frame->lock);
    return status;
}

static void copy_output(sulfur_vulkan_av1_session *state, video_image *image, uint32_t layer, VkExtent2D extent,
    VkBuffer buffer)
{
    const VkImageLayout restore = image->layouts[layer];
    transition_image(state, image, layer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy copies[2];
    plane_copies(state, layer, extent, copies);
    vkCmdCopyImageToBuffer(state->device->command_buffer, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        buffer, 2, copies);
    transition_image(state, image, layer, restore, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR |
        VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR);
    const VkMemoryBarrier2 memory = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_HOST_READ_BIT};
    const VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1, .pMemoryBarriers = &memory};
    state->barrier(state->device->command_buffer, &dependency);
}

static sulfur_status create_output(sulfur_vulkan_av1_session *state, const sulfur_video_codec_configuration *config,
    const sulfur_vulkan_av1_decode_picture *picture, const sulfur_video_packet *packet, sulfur_video_frame **frame,
    av1_frame_storage **storage)
{
    const StdVideoAV1ColorConfig *color = picture->sequence->pColorConfig;
    const sulfur_video_frame_description desc = {.width = picture->visible.width, .height = picture->visible.height,
        .format = state->high_depth ? SULFUR_VIDEO_P010 : SULFUR_VIDEO_NV12,
        .timestamp_ns = packet->timestamp_ns, .duration_ns = packet->duration_ns,
        .color = {color->color_primaries, color->transfer_characteristics, color->matrix_coefficients,
            color->chroma_sample_position, color->flags.color_range}};
    sulfur_video_plane planes[3];
    size_t count, bytes;
    sulfur_status status = sulfur_video_frame_layout(&desc, planes, &count, &bytes);
    if (status != SULFUR_STATUS_SUCCESS || bytes > config->max_frame_bytes) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_RANGE : status;
    }
    av1_frame_storage *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (mtx_init(&created->lock, mtx_plain) != thrd_success) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    VkBufferImageCopy copies[2];
    created->desc = desc;
    created->chroma = plane_copies(state, 0, picture->visible, copies);
    status = sulfur_device_share(state->device, &created->device);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_buffer_description buffer = {
            .size = (created->chroma + planes[1].stride * planes[1].rows + 3) & ~(size_t)3,
            .usage = SULFUR_BUFFER_TRANSFER_DESTINATION | SULFUR_BUFFER_TRANSFER_SOURCE,
            .preference = SULFUR_MEMORY_DEVICE};
        status = sulfur_buffer_create_shared_queue(created->device, sulfur_device_graphics_queue_family(created->device),
            &buffer, &created->buffer);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        status = sulfur_vk_status(vkCreateSemaphore(created->device->logical, &semaphore, NULL, &created->ready));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_video_frame_wrap_storage(&desc, created, release_frame_storage, read_frame_storage,
            transfer_frame_storage, frame);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *storage = created;
    } else {
        release_frame_storage(created);
    }
    return status;
}

static sulfur_status decode_picture(sulfur_vulkan_av1_session *state, const sulfur_vulkan_av1_decode_picture *input,
    const av1_frame_storage *output, uint32_t *decoded_slot)
{
    const VkDeviceSize alignment = state->capabilities.video.minBitstreamBufferSizeAlignment;
    const VkDeviceSize size = (input->bytes + alignment - 1) & ~(alignment - 1);
    if (size > state->bits.size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(state->bits.mapped, input->bitstream, input->bytes);
    memset((uint8_t *)state->bits.mapped + input->bytes, 0, size - input->bytes);
    sulfur_status status = sync_buffer(state->device, &state->bits, true);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    bool active[AV1_DPB_SLOTS] = {0}, retained[AV1_DPB_SLOTS] = {0};
    VkVideoDecodeAV1PictureInfoKHR av1 = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PICTURE_INFO_KHR,
        .pStdPictureInfo = input->picture, .frameHeaderOffset = input->header_offset, .tileCount = input->tile_count,
        .pTileOffsets = input->tile_offsets, .pTileSizes = input->tile_sizes};
    for (uint32_t i = 0; i < VK_MAX_VIDEO_AV1_REFERENCES_PER_FRAME_KHR; ++i) {
        const int8_t index = input->reference_indices[i];
        const int8_t slot = index >= 0 ? state->references[index] : -1;
        if (index >= 0 && slot < 0) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        av1.referenceNameSlotIndices[i] = slot;
        if (slot >= 0) {
            active[slot] = true;
        }
    }
    for (uint32_t i = 0; i < AV1_VIRTUAL_SLOTS; ++i) {
        if (state->references[i] >= 0) {
            retained[state->references[i]] = true;
        }
    }
    uint32_t target = 0;
    while (target < state->slots && retained[target]) {
        ++target;
    }
    if (target == state->slots) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    VkVideoPictureResourceInfoKHR resources[AV1_DPB_SLOTS];
    VkVideoDecodeAV1DpbSlotInfoKHR dpb[AV1_DPB_SLOTS];
    VkVideoReferenceSlotInfoKHR start[AV1_DPB_SLOTS], references[AV1_DPB_SLOTS];
    uint32_t start_count = 0, reference_count = 0;
    for (uint32_t slot = 0; slot < state->slots; ++slot) {
        if (!retained[slot] && slot != target) {
            continue;
        }
        resources[slot] = picture_resource(&state->dpb, slot, slot == target ? input->coded :
            state->reference_extent[slot]);
        dpb[slot] = (VkVideoDecodeAV1DpbSlotInfoKHR){.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_DPB_SLOT_INFO_KHR,
            .pStdReferenceInfo = &state->saved[slot]};
        start[start_count++] = (VkVideoReferenceSlotInfoKHR){.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
            .slotIndex = slot == target ? -1 : (int32_t)slot, .pPictureResource = &resources[slot]};
        if (active[slot]) {
            references[reference_count++] = (VkVideoReferenceSlotInfoKHR){
                .sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, .pNext = &dpb[slot],
                .slotIndex = (int32_t)slot, .pPictureResource = &resources[slot]};
        }
    }
    state->saved[target] = (StdVideoDecodeAV1ReferenceInfo){
        .flags = {.disable_frame_end_update_cdf = input->picture->flags.disable_frame_end_update_cdf,
            .segmentation_enabled = input->picture->flags.segmentation_enabled},
        .frame_type = input->picture->frame_type, .OrderHint = input->picture->OrderHint,
    };
    memcpy(state->saved[target].SavedOrderHints, input->picture->OrderHints, sizeof(input->picture->OrderHints));
    for (uint32_t i = 0; i < VK_MAX_VIDEO_AV1_REFERENCES_PER_FRAME_KHR; ++i) {
        if (av1.referenceNameSlotIndices[i] >= 0) {
            const unsigned int shift = 8 - (state->chain.decode.stdProfile == STD_VIDEO_AV1_PROFILE_MAIN &&
                input->sequence->flags.enable_order_hint ? input->sequence->order_hint_bits_minus_1 + 1 : 8);
            const uint8_t difference = (uint8_t)((uint32_t)(uint8_t)(input->picture->OrderHints[i + 1] -
                input->picture->OrderHint) << shift);
            if (difference != 0 && !(difference & 0x80)) {
                state->saved[target].RefFrameSignBias |= 1U << (i + 1);
            }
        }
    }
    const VkVideoReferenceSlotInfoKHR setup = {.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
        .pNext = &dpb[target], .slotIndex = (int32_t)target, .pPictureResource = &resources[target]};
    status = begin_commands(state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkCommandBuffer command = state->device->command_buffer;
    if (state->decode_feedback) {
        vkCmdResetQueryPool(command, state->decode_feedback, 0, 1);
    }
    transition_image(state, &state->dpb, target, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR,
        VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR |
        VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR,
        VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR);
    for (uint32_t slot = 0; slot < state->slots; ++slot) {
        if (active[slot]) {
            transition_image(state, &state->dpb, slot, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR,
                VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR);
        }
    }
    if (!state->coincide) {
        transition_image(state, &state->picture, 0, VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR,
            VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR);
    }
    const VkVideoBeginCodingInfoKHR begin = {.sType = VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR,
        .videoSession = state->session, .videoSessionParameters = state->parameters,
        .referenceSlotCount = start_count, .pReferenceSlots = start};
    const VkVideoDecodeInfoKHR decode = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, .pNext = &av1,
        .srcBuffer = state->bits.buffer, .srcBufferRange = size,
        .dstPictureResource = state->coincide ? resources[target] : picture_resource(&state->picture, 0, input->coded),
        .pSetupReferenceSlot = &setup, .referenceSlotCount = reference_count, .pReferenceSlots = references};
    state->begin(command, &begin);
    if (!state->initialized) {
        reset_coding(state);
    }
    if (state->decode_feedback) {
        vkCmdBeginQuery(command, state->decode_feedback, 0, 0);
    }
    state->decode(command, &decode);
    if (state->decode_feedback) {
        vkCmdEndQuery(command, state->decode_feedback, 0);
    }
    const VkVideoEndCodingInfoKHR end = {.sType = VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR};
    state->end(command, &end);
    if (output) {
        copy_output(state, state->coincide ? &state->dpb : &state->picture, state->coincide ? target : 0,
            input->visible, output->buffer->handle);
    }
    status = submit_commands(state, output ? output->ready : VK_NULL_HANDLE);
    if (status == SULFUR_STATUS_SUCCESS && state->decode_feedback) {
        int32_t result;
        const VkResult feedback = vkGetQueryPoolResults(state->device->logical, state->decode_feedback, 0, 1,
            sizeof(result), &result, sizeof(result), VK_QUERY_RESULT_WITH_STATUS_BIT_KHR);
        status = feedback == VK_SUCCESS && result == VK_QUERY_RESULT_STATUS_COMPLETE_KHR ?
            SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        state->initialized = true;
        *decoded_slot = target;
        state->reference_extent[target] = input->coded;
        for (uint32_t i = 0; i < AV1_VIRTUAL_SLOTS; ++i) {
            if (input->picture->refresh_frame_flags & (1U << i)) {
                state->references[i] = (int8_t)target;
            }
        }
    }
    return status;
}

static size_t read_display_picture(void *previous, sulfur_video_plane planes[3])
{
    return sulfur_video_frame_planes(previous, planes);
}

sulfur_status sulfur_video_frame_transfer_storage(const sulfur_video_frame *frame, void *destination);

static sulfur_status transfer_display_picture(void *previous, void *destination)
{
    return sulfur_video_frame_transfer_storage(previous, destination);
}

static void release_display_picture(void *previous)
{
    sulfur_video_frame_release(previous);
}

static sulfur_status show_display_picture(sulfur_video_frame *previous, const sulfur_video_packet *packet,
    sulfur_video_frame **frame)
{
    if (!previous || !sulfur_video_frame_retain(previous)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_video_frame_description desc = *sulfur_video_frame_get_description(previous);
    desc.timestamp_ns = packet->timestamp_ns;
    desc.duration_ns = packet->duration_ns;
    const sulfur_status status = sulfur_video_frame_wrap_storage(&desc, previous, release_display_picture,
        read_display_picture, transfer_display_picture, frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_video_frame_release(previous);
    }
    return status;
}

sulfur_status sulfur_vulkan_av1_decode_picture_submit(sulfur_vulkan_av1_session **session,
    sulfur_device_context *devices,
    const sulfur_video_codec_configuration *config, const sulfur_vulkan_av1_decode_picture *input,
    const sulfur_video_packet *packet, sulfur_video_frame **frame)
{
    const StdVideoAV1ColorConfig *color = input->sequence->pColorConfig;
    if (!color->subsampling_x || !color->subsampling_y || color->flags.mono_chrome ||
        (color->BitDepth != 8 && color->BitDepth != 10) || input->sequence->flags.film_grain_params_present) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!*session) {
        const VkExtent2D extent = {input->sequence->max_frame_width_minus_1 + 1U,
            input->sequence->max_frame_height_minus_1 + 1U};
        if (extent.width > config->max_width || extent.height > config->max_height) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const sulfur_vulkan_video_av1_profile profile = {.profile = input->sequence->seq_profile,
            .chroma = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
            .depth = color->BitDepth == 8 ? VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR :
                VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR};
        const VkVideoDecodeAV1SessionParametersCreateInfoKHR parameters = {
            .sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_SESSION_PARAMETERS_CREATE_INFO_KHR,
            .pStdSequenceHeader = input->sequence};
        const sulfur_status status = start_session(session, devices, &profile, extent, &parameters, config);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_vulkan_av1_session *state = *session;
    if (input->coded.width > state->extent.width || input->coded.height > state->extent.height ||
        input->visible.width > state->extent.width || input->visible.height > state->extent.height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status;
    int8_t layer = -1;
    if (input->existing) {
        layer = state->references[input->existing_index];
        if (layer < 0) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (!state->coincide) {
            status = show_display_picture(state->display[layer], packet, frame);
            if (status == SULFUR_STATUS_SUCCESS && input->picture->refresh_frame_flags == 0xff) {
                memset(state->references, layer, sizeof(state->references));
            }
            return status;
        }
    }
    av1_frame_storage *output = NULL;
    if (input->show || (!state->coincide && input->picture->refresh_frame_flags)) {
        status = create_output(state, config, input, packet, frame, &output);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (input->existing) {
        status = begin_commands(state);
        if (status == SULFUR_STATUS_SUCCESS) {
            copy_output(state, &state->dpb, (uint32_t)layer, input->visible, output->buffer->handle);
            status = submit_commands(state, output->ready);
        }
        if (status == SULFUR_STATUS_SUCCESS && input->picture->refresh_frame_flags == 0xff) {
            memset(state->references, layer, sizeof(state->references));
        }
    } else {
        uint32_t slot;
        status = decode_picture(state, input, output, &slot);
        if (status == SULFUR_STATUS_SUCCESS && !state->coincide && input->picture->refresh_frame_flags) {
            sulfur_video_frame_release(state->display[slot]);
            state->display[slot] = *frame;
            if (input->show) {
                (void)sulfur_video_frame_retain(*frame);
            } else {
                *frame = NULL;
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_video_frame_release(*frame);
        *frame = NULL;
    }
    return status;
}

typedef struct vulkan_av1_encoder {
    sulfur_vulkan_av1_session *session;
    sulfur_video_codec_configuration config;
    VkQueryPool feedback;
    uint8_t *header, *result;
    size_t header_size, capacity;
    sulfur_video_packet packet;
    uint64_t frames, last_timestamp;
    uint32_t gop, reference_name;
    StdVideoEncodeAV1ReferenceInfo previous;
    VkVideoEncodeRateControlModeFlagBitsKHR rate_mode;
    bool ready, drained, failed;
} vulkan_av1_encoder;

static void close_encoder(void *opaque)
{
    vulkan_av1_encoder *encoder = opaque;
    if (encoder->session) {
        vkDestroyQueryPool(encoder->session->device->logical, encoder->feedback, NULL);
        sulfur_vulkan_av1_session_destroy(encoder->session);
    }
    free(encoder->result);
    free(encoder->header);
    free(encoder);
}

static sulfur_status encoder_headers(vulkan_av1_encoder *encoder)
{
    sulfur_vulkan_av1_session *state = encoder->session;
    const VkDevice device = state->device->logical;
    PFN_vkGetEncodedVideoSessionParametersKHR get = (PFN_vkGetEncodedVideoSessionParametersKHR)
        vkGetDeviceProcAddr(device, "vkGetEncodedVideoSessionParametersKHR");
    if (!get) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkVideoEncodeSessionParametersGetInfoKHR parameters = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_GET_INFO_KHR,
        .videoSessionParameters = state->parameters,
    };
    VkVideoEncodeSessionParametersFeedbackInfoKHR feedback = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_FEEDBACK_INFO_KHR,
    };
    VkResult result = get(device, &parameters, &feedback, &encoder->header_size, NULL);
    if (result != VK_SUCCESS || !encoder->header_size || encoder->header_size >= encoder->config.max_packet_bytes) {
        return result == VK_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : video_query_status(result);
    }
    encoder->header = malloc(encoder->header_size);
    if (!encoder->header) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return video_query_status(get(device, &parameters, &feedback, &encoder->header_size, encoder->header));
}

static sulfur_status open_encoder(void *user, bool encode, const sulfur_video_codec_configuration *config, void **output)
{
    (void)user;
    const sulfur_video_frame_description *frame = &config->frame;
    const bool high = frame->format == SULFUR_VIDEO_I010 || frame->format == SULFUR_VIDEO_P010;
    if (!encode || config->codec != SULFUR_VIDEO_CODEC_AV1 ||
        (!high && frame->format != SULFUR_VIDEO_I420 && frame->format != SULFUR_VIDEO_NV12) ||
        config->rate_control == SULFUR_VIDEO_RATE_LOSSLESS || (frame->width | frame->height) & 1U ||
        config->keyframe_interval == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!frame->width || !frame->height || frame->width > config->max_width || frame->height > config->max_height ||
        !config->fps_numerator || !config->fps_denominator || !config->bitrate_kbps || config->quality > 63 ||
        config->speed > 9 || (unsigned)config->rate_control > SULFUR_VIDEO_RATE_LOSSLESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (frame->width > UINT16_MAX || frame->height > UINT16_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_video_plane planes[3];
    size_t plane_count, bytes;
    sulfur_status status = sulfur_video_frame_layout(frame, planes, &plane_count, &bytes);
    if (status != SULFUR_STATUS_SUCCESS || bytes > config->max_frame_bytes) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_RANGE : status;
    }
    vulkan_av1_encoder *encoder = calloc(1, sizeof(*encoder));
    if (!encoder) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    encoder->config = *config;
    encoder->gop = config->keyframe_interval;
    encoder->rate_mode = encode_rate_mode(config->rate_control);
    const sulfur_vulkan_video_av1_profile profile = {.encode = true, .profile = STD_VIDEO_AV1_PROFILE_MAIN,
        .chroma = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, .depth = high ?
            VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR};
    const StdVideoAV1ColorConfig color = {
        .flags = {.color_range = frame->color.full_range, .color_description_present_flag = true},
        .BitDepth = high ? 10 : 8, .subsampling_x = 1, .subsampling_y = 1,
        .color_primaries = (StdVideoAV1ColorPrimaries)frame->color.primaries,
        .transfer_characteristics = (StdVideoAV1TransferCharacteristics)frame->color.transfer,
        .matrix_coefficients = (StdVideoAV1MatrixCoefficients)frame->color.matrix,
        .chroma_sample_position = (StdVideoAV1ChromaSamplePosition)frame->color.chroma_position,
    };
    const StdVideoAV1SequenceHeader sequence = {
        .flags = {.enable_filter_intra = 1, .enable_intra_edge_filter = 1,
            .enable_order_hint = 1, .enable_cdef = 1},
        .seq_profile = STD_VIDEO_AV1_PROFILE_MAIN,
        .frame_width_bits_minus_1 = 31 - __builtin_clz(frame->width - 1),
        .frame_height_bits_minus_1 = 31 - __builtin_clz(frame->height - 1),
        .max_frame_width_minus_1 = frame->width - 1, .max_frame_height_minus_1 = frame->height - 1,
        .order_hint_bits_minus_1 = 7, .pColorConfig = &color,
    };
    const StdVideoEncodeAV1OperatingPointInfo operating_point = {.seq_level_idx = STD_VIDEO_AV1_LEVEL_7_3};
    const VkVideoEncodeAV1SessionParametersCreateInfoKHR parameters = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_SESSION_PARAMETERS_CREATE_INFO_KHR,
        .pStdSequenceHeader = &sequence, .stdOperatingPointCount = 1, .pStdOperatingPoints = &operating_point};
    const VkExtent2D extent = {frame->width, frame->height};
    status = start_session(&encoder->session, NULL, &profile, extent, &parameters, config);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_vulkan_av1_session *state = encoder->session;
        const uint32_t mask = state->encode_av1_caps.singleReferenceNameMask;
        encoder->reference_name = mask ? (uint32_t)__builtin_ctz(mask) : 0;
        const VkQueryPoolVideoEncodeFeedbackCreateInfoKHR feedback = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_VIDEO_ENCODE_FEEDBACK_CREATE_INFO_KHR,
            .pNext = &state->chain.profile, .encodeFeedbackFlags = encode_feedback_flags(),
        };
        const VkQueryPoolCreateInfo query = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .pNext = &feedback,
            .queryType = VK_QUERY_TYPE_VIDEO_ENCODE_FEEDBACK_KHR, .queryCount = 1};
        status = video_query_status(vkCreateQueryPool(state->device->logical, &query, NULL, &encoder->feedback));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = encoder_headers(encoder);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        close_encoder(encoder);
        return status;
    }
    *output = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status upload_picture(vulkan_av1_encoder *encoder, const sulfur_video_frame *frame,
    VkBufferImageCopy copies[2])
{
    sulfur_vulkan_av1_session *state = encoder->session;
    const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
    sulfur_video_plane planes[3];
    const size_t count = sulfur_video_frame_planes(frame, planes);
    if (count != 2 && count != 3) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t chroma_offset = plane_copies(state, 0, state->extent, copies);
    uint8_t *luma = state->staging.mapped;
    uint8_t *chroma = luma + chroma_offset;
    if (state->high_depth && desc->format == SULFUR_VIDEO_I010) {
        uint16_t *y = (uint16_t *)luma;
        uint16_t *uv = (uint16_t *)chroma;
        const uint16_t *source_y = planes[0].data, *source_u = planes[1].data, *source_v = planes[2].data;
        for (size_t i = 0; i < (size_t)desc->width * desc->height; ++i) {
            y[i] = (uint16_t)(source_y[i] << 6);
        }
        for (size_t i = 0; i < (size_t)desc->width * desc->height / 4; ++i) {
            uv[2 * i] = (uint16_t)(source_u[i] << 6);
            uv[2 * i + 1] = (uint16_t)(source_v[i] << 6);
        }
    } else {
        memcpy(luma, planes[0].data, planes[0].stride * planes[0].rows);
        if (count == 2) {
            memcpy(chroma, planes[1].data, planes[1].stride * planes[1].rows);
        } else {
            const uint8_t *u = planes[1].data, *v = planes[2].data;
            for (size_t i = 0; i < planes[1].stride * planes[1].rows; ++i) {
                chroma[2 * i] = u[i];
                chroma[2 * i + 1] = v[i];
            }
        }
    }
    return sync_buffer(state->device, &state->staging, true);
}

static sulfur_status encode_picture(vulkan_av1_encoder *encoder, const VkBufferImageCopy copies[2], bool key)
{
    sulfur_vulkan_av1_session *state = encoder->session;
    const uint32_t next = encoder->frames % 2;
    const uint32_t previous = 1 - next;
    const uint32_t position = encoder->frames % encoder->gop;
    const uint32_t q = 1 + encoder->config.quality * 254U / 63U;
    const VkVideoEncodeAV1CapabilitiesKHR *caps = &state->encode_av1_caps;
    const uint32_t clamped_q = q < caps->minQIndex ? caps->minQIndex : q > caps->maxQIndex ? caps->maxQIndex : q;
    const StdVideoAV1Quantization quantization = {.base_q_idx = clamped_q};
    const StdVideoAV1LoopFilter filter = {0};
    const StdVideoAV1CDEF cdef = {0};
    const StdVideoAV1GlobalMotion motion = {0};
    StdVideoEncodeAV1PictureInfo picture = {.flags = {.show_frame = true, .showable_frame = !key,
        .error_resilient_mode = key},
        .frame_type = key ? STD_VIDEO_AV1_FRAME_TYPE_KEY : STD_VIDEO_AV1_FRAME_TYPE_INTER,
        .order_hint = (uint8_t)position, .primary_ref_frame = key ? 7 : encoder->reference_name,
        .refresh_frame_flags = key ? 0xff : 1, .render_width_minus_1 = state->extent.width - 1,
        .render_height_minus_1 = state->extent.height - 1,
        .interpolation_filter = STD_VIDEO_AV1_INTERPOLATION_FILTER_EIGHTTAP,
        .TxMode = clamped_q ? STD_VIDEO_AV1_TX_MODE_LARGEST : STD_VIDEO_AV1_TX_MODE_ONLY_4X4,
        .pQuantization = &quantization,
        .pLoopFilter = &filter, .pCDEF = &cdef, .pGlobalMotion = &motion};
    VkVideoEncodeAV1PictureInfoKHR av1 = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_PICTURE_INFO_KHR,
        .predictionMode = key ? VK_VIDEO_ENCODE_AV1_PREDICTION_MODE_INTRA_ONLY_KHR :
            VK_VIDEO_ENCODE_AV1_PREDICTION_MODE_SINGLE_REFERENCE_KHR,
        .rateControlGroup = key ? VK_VIDEO_ENCODE_AV1_RATE_CONTROL_GROUP_INTRA_KHR :
            VK_VIDEO_ENCODE_AV1_RATE_CONTROL_GROUP_PREDICTIVE_KHR,
        .constantQIndex = encoder->rate_mode == VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR ? clamped_q : 0,
        .pStdPictureInfo = &picture, .referenceNameSlotIndices = {-1, -1, -1, -1, -1, -1, -1}};
    if (!key) {
        av1.referenceNameSlotIndices[encoder->reference_name] = (int32_t)previous;
        picture.ref_order_hint[0] = encoder->previous.OrderHint;
    }
    const StdVideoEncodeAV1ReferenceInfo reconstructed_info = {
        .frame_type = picture.frame_type, .OrderHint = picture.order_hint};
    const VkVideoEncodeAV1DpbSlotInfoKHR reconstructed = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_DPB_SLOT_INFO_KHR,
        .pStdReferenceInfo = &reconstructed_info};
    const VkVideoEncodeAV1DpbSlotInfoKHR reference = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_DPB_SLOT_INFO_KHR,
        .pStdReferenceInfo = &encoder->previous};
    const VkVideoPictureResourceInfoKHR current_image = picture_resource(&state->dpb, next, state->extent);
    const VkVideoPictureResourceInfoKHR prior_image = picture_resource(&state->dpb, previous, state->extent);
    const VkVideoReferenceSlotInfoKHR bindings[] = {
        {.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, .slotIndex = -1, .pPictureResource = &current_image},
        {.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, .pNext = &reference,
            .slotIndex = (int32_t)previous, .pPictureResource = &prior_image}};
    const VkVideoReferenceSlotInfoKHR setup = {.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
        .pNext = &reconstructed, .slotIndex = (int32_t)next, .pPictureResource = &current_image};
    const VkVideoEncodeAV1GopRemainingFrameInfoKHR remaining = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_GOP_REMAINING_FRAME_INFO_KHR,
        .useGopRemainingFrames = encoder->rate_mode != VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR,
        .gopRemainingIntra = key, .gopRemainingPredictive = encoder->gop - position - (key ? 1U : 0U)};
    const VkVideoEncodeAV1RateControlInfoKHR schedule = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_RATE_CONTROL_INFO_KHR,
        .flags = VK_VIDEO_ENCODE_AV1_RATE_CONTROL_REGULAR_GOP_BIT_KHR |
            VK_VIDEO_ENCODE_AV1_RATE_CONTROL_REFERENCE_PATTERN_FLAT_BIT_KHR,
        .gopFrameCount = encoder->gop, .keyFramePeriod = encoder->gop, .temporalLayerCount = 1};
    const uint64_t rate = (uint64_t)encoder->config.bitrate_kbps * 1000;
    const uint64_t cap = state->encode_caps.maxBitrate;
    const VkVideoEncodeRateControlLayerInfoKHR layer = {
        .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_LAYER_INFO_KHR,
        .averageBitrate = rate, .maxBitrate = encoder->rate_mode == VK_VIDEO_ENCODE_RATE_CONTROL_MODE_VBR_BIT_KHR ?
            (rate * 2 < cap ? rate * 2 : cap) : rate, .frameRateNumerator = encoder->config.fps_numerator,
        .frameRateDenominator = encoder->config.fps_denominator};
    const bool controlled = encoder->rate_mode != VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR;
    const VkVideoEncodeRateControlInfoKHR control = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_INFO_KHR,
        .pNext = controlled ? &schedule : NULL, .rateControlMode = encoder->rate_mode,
        .layerCount = controlled ? 1 : 0, .pLayers = controlled ? &layer : NULL,
        .virtualBufferSizeInMs = controlled ? 1000 : 0, .initialVirtualBufferSizeInMs = controlled ? 500 : 0};
    VkVideoEncodeRateControlInfoKHR initial_rate = control;
    VkVideoEncodeAV1RateControlInfoKHR initial_schedule = schedule;
    if (controlled) {
        initial_rate.pNext = &initial_schedule;
        initial_schedule.pNext = &remaining;
    }
    const VkVideoBeginCodingInfoKHR begin = {.sType = VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR,
        .pNext = state->initialized ? &initial_rate : (controlled ? (const void *)&remaining : NULL),
        .videoSession = state->session, .videoSessionParameters = state->parameters,
        .referenceSlotCount = key ? 1 : 2, .pReferenceSlots = bindings};
    const VkVideoCodingControlInfoKHR configure = {.sType = VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR,
        .pNext = &control, .flags = VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR |
            VK_VIDEO_CODING_CONTROL_ENCODE_RATE_CONTROL_BIT_KHR};
    const VkVideoEncodeInfoKHR encode = {.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_INFO_KHR, .pNext = &av1,
        .dstBuffer = state->bits.buffer, .dstBufferRange = state->bits.size,
        .srcPictureResource = picture_resource(&state->picture, 0, state->extent), .pSetupReferenceSlot = &setup,
        .referenceSlotCount = key ? 0 : 1, .pReferenceSlots = key ? NULL : &bindings[1],
        .precedingExternallyEncodedBytes = key ? (uint32_t)encoder->header_size : 0};

    sulfur_status status = begin_commands(state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkCommandBuffer command = state->device->command_buffer;
    vkCmdResetQueryPool(command, encoder->feedback, 0, 1);
    transition_image(state, &state->picture, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(command, state->staging.buffer, state->picture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, copies);
    transition_image(state, &state->picture, 0, VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR);
    transition_image(state, &state->dpb, next, VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR,
        VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR |
        VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR,
        VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR);
    if (!key) {
        transition_image(state, &state->dpb, previous, VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR,
            VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR);
    }
    state->begin(command, &begin);
    if (!state->initialized) {
        state->control(command, &configure);
    }
    vkCmdBeginQuery(command, encoder->feedback, 0, 0);
    state->encode_frame(command, &encode);
    vkCmdEndQuery(command, encoder->feedback, 0);
    const VkVideoEndCodingInfoKHR end = {.sType = VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR};
    state->end(command, &end);
    const VkMemoryBarrier2 output = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, .srcAccessMask = VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    const VkDependencyInfo dependency = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1, .pMemoryBarriers = &output};
    state->barrier(command, &dependency);
    status = submit_commands(state, VK_NULL_HANDLE);
    if (status == SULFUR_STATUS_SUCCESS) {
        state->initialized = true;
        encoder->previous = reconstructed_info;
    }
    return status;
}

static sulfur_status collect_output(vulkan_av1_encoder *encoder, const sulfur_video_frame_description *desc, bool key)
{
    sulfur_vulkan_av1_session *state = encoder->session;
    uint64_t feedback[3];
    const VkResult result = vkGetQueryPoolResults(state->device->logical, encoder->feedback, 0, 1,
        sizeof(feedback), feedback, sizeof(feedback), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_STATUS_BIT_KHR);
    if (result != VK_SUCCESS || (int64_t)feedback[2] != VK_QUERY_RESULT_STATUS_COMPLETE_KHR) {
        return result == VK_SUCCESS ? SULFUR_STATUS_TRANSFER_FAILED : sulfur_vk_status(result);
    }
    const size_t prefix = key ? encoder->header_size : 0;
    const uint64_t offset = feedback[0], bytes = feedback[1];
    if (!bytes || offset > state->bits.size || bytes > state->bits.size - offset ||
        bytes > encoder->config.max_packet_bytes - prefix) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = sync_buffer(state->device, &state->bits, false);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (prefix + bytes > encoder->capacity) {
        void *allocated = realloc(encoder->result, prefix + bytes);
        if (!allocated) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        encoder->result = allocated;
        encoder->capacity = prefix + bytes;
    }
    if (prefix) {
        memcpy(encoder->result, encoder->header, prefix);
    }
    memcpy(encoder->result + prefix, (const uint8_t *)state->bits.mapped + offset, bytes);
    encoder->packet = (sulfur_video_packet){encoder->result, prefix + bytes, desc->timestamp_ns, desc->duration_ns, key};
    encoder->ready = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status submit_frame(void *opaque, const sulfur_video_frame *frame)
{
    vulkan_av1_encoder *encoder = opaque;
    if (encoder->ready || encoder->drained || encoder->failed) {
        return encoder->ready ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_video_frame_description desc = *sulfur_video_frame_get_description(frame);
    const sulfur_video_frame_description *expected = &encoder->config.frame;
    if (desc.width != expected->width || desc.height != expected->height || desc.format != expected->format ||
        desc.color.primaries != expected->color.primaries || desc.color.transfer != expected->color.transfer ||
        desc.color.matrix != expected->color.matrix || desc.color.full_range != expected->color.full_range ||
        desc.color.chroma_position != expected->color.chroma_position ||
        (encoder->frames && desc.timestamp_ns <= encoder->last_timestamp)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!desc.duration_ns) {
        desc.duration_ns = UINT64_C(1000000000) * encoder->config.fps_denominator / encoder->config.fps_numerator;
    }
    if (!desc.duration_ns || desc.duration_ns > UINT64_MAX - desc.timestamp_ns) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    VkBufferImageCopy copies[2];
    sulfur_status status = upload_picture(encoder, frame, copies);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool key = encoder->frames % encoder->gop == 0;
    status = encode_picture(encoder, copies, key);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = collect_output(encoder, &desc, key);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        ++encoder->frames;
        encoder->last_timestamp = desc.timestamp_ns;
    } else {
        encoder->failed = true;
    }
    return status;
}

static sulfur_status receive_packet(void *opaque, sulfur_video_packet *packet)
{
    vulkan_av1_encoder *encoder = opaque;
    if (!encoder->ready) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *packet = encoder->packet;
    encoder->ready = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status drain_encoder(void *opaque)
{
    vulkan_av1_encoder *encoder = opaque;
    if (encoder->failed) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (encoder->ready) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    encoder->drained = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status encoder_configuration(void *opaque, void *data, size_t capacity, size_t *size)
{
    const vulkan_av1_encoder *encoder = opaque;
    *size = encoder->header_size;
    if (data) {
        if (capacity < encoder->header_size) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        memcpy(data, encoder->header, encoder->header_size);
    }
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_video_backend encoder_backend = {.name = "vulkan-av1-encode", .hardware = true,
    .open = open_encoder, .close = close_encoder, .submit_frame = submit_frame, .receive_packet = receive_packet,
    .drain = drain_encoder, .configuration = encoder_configuration};

const sulfur_vulkan_av1_operations *sulfur_vulkan_av1_backend(void)
{
    static const sulfur_vulkan_av1_operations operations = {.decode_available = decode_available,
        .release_devices = sulfur_device_destroy, .decode = sulfur_vulkan_av1_decode_picture_submit,
        .destroy = sulfur_vulkan_av1_session_destroy, .encoder = &encoder_backend};
    return &operations;
}
