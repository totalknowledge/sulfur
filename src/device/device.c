#include "device_internal.h"
#include <sulfur/cache.h>
#include <sulfur/math/hash.h>

#include "platform/platform_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_device_instance {
    VkInstance instance;
    size_t references;
    bool surface_maintenance_khr, surface_maintenance_ext;
    bool presentation;
};

struct sulfur_logical_device {
    struct sulfur_logical_device *next;
    struct sulfur_device_instance *instance;
    VkPhysicalDevice physical;
    VkDevice logical;
    VkQueue queue;
    uint32_t family;
    VkVideoCodecOperationFlagBitsKHR video_operation;
    VkQueue video_decode_queue;
    uint32_t video_decode_family;
    bool video_decode;
    sulfur_compute_capabilities features;
    size_t references;
    pthread_mutex_t queue_mutex;
    sulfur_cache *resources;
    sulfur_cache_entry *pipeline_resident;
    uint32_t pipeline_cache_class, shader_class;
    atomic_bool lost;
    atomic_uint_least32_t allocations;
    bool graphics, swapchain, present_fences, wide_lines, large_points;
};

static pthread_mutex_t device_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct sulfur_device_instance *presentation_instance, *headless_instance;
static struct sulfur_logical_device *logical_devices;

static void sulfur_copy_string(char *destination, size_t destination_size, const char *source)
{
    if (source == NULL || destination_size == 0U) {
        return;
    }

    (void)snprintf(destination, destination_size, "%s", source);
}

sulfur_device_type sulfur_device_type_from_vulkan(VkPhysicalDeviceType type)
{
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return SULFUR_DEVICE_TYPE_INTEGRATED_GPU;
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return SULFUR_DEVICE_TYPE_DISCRETE_GPU;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return SULFUR_DEVICE_TYPE_VIRTUAL_GPU;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return SULFUR_DEVICE_TYPE_CPU;
    case VK_PHYSICAL_DEVICE_TYPE_OTHER:
    default:
        return SULFUR_DEVICE_TYPE_OTHER;
    }
}

uint32_t sulfur_device_decode_vulkan_version(uint32_t encoded_version)
{
    return encoded_version;
}

bool sulfur_extension_available(VkPhysicalDevice device, const char *required_extension)
{
    uint32_t count = 0U;
    if (vkEnumerateDeviceExtensionProperties(device, NULL, &count, NULL) != VK_SUCCESS) {
        return false;
    }

    VkExtensionProperties *properties = calloc(count, sizeof(*properties));
    if (properties == NULL) {
        return false;
    }

    if (vkEnumerateDeviceExtensionProperties(device, NULL, &count, properties) != VK_SUCCESS) {
        free(properties);
        return false;
    }

    bool found = false;
    for (uint32_t i = 0U; i < count; ++i) {
        if (strcmp(properties[i].extensionName, required_extension) == 0) {
            found = true;
            break;
        }
    }

    free(properties);
    return found;
}

static void sulfur_fill_queue_families(VkPhysicalDevice physical_device, sulfur_device_information *info)
{
    uint32_t count = 0U;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &count, NULL);
    if (count == 0U) {
        info->queue_family_count = 0U;
        return;
    }

    uint32_t property_count = count;
    if (property_count > SULFUR_DEVICE_MAX_QUEUE_FAMILIES) {
        property_count = SULFUR_DEVICE_MAX_QUEUE_FAMILIES;
    }

    VkQueueFamilyProperties *properties = calloc(property_count, sizeof(*properties));
    if (properties == NULL) {
        info->queue_family_count = 0U;
        return;
    }

    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &property_count, properties);
    info->queue_family_count = property_count;

    for (uint32_t i = 0U; i < property_count; ++i) {
        const VkQueueFlags flags = properties[i].queueFlags;
        info->queue_families[i].index = i;
        info->queue_families[i].queue_count = properties[i].queueCount;
        info->queue_families[i].compute = (flags & VK_QUEUE_COMPUTE_BIT) != 0U;
        info->queue_families[i].graphics = (flags & VK_QUEUE_GRAPHICS_BIT) != 0U;
        info->queue_families[i].transfer =
            (flags & (VK_QUEUE_TRANSFER_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) != 0U;
        info->queue_families[i].sparse_binding = (flags & VK_QUEUE_SPARSE_BINDING_BIT) != 0U;
    }

    free(properties);
}

static void sulfur_fill_memory(VkPhysicalDevice physical_device, sulfur_device_information *info)
{
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physical_device, &memory);

    const uint32_t heap_count = memory.memoryHeapCount < SULFUR_DEVICE_MAX_MEMORY_HEAPS
        ? memory.memoryHeapCount
        : SULFUR_DEVICE_MAX_MEMORY_HEAPS;
    info->memory_heap_count = heap_count;

    for (uint32_t i = 0U; i < heap_count; ++i) {
        const VkMemoryHeap *heap = &memory.memoryHeaps[i];
        info->memory_heaps[i].index = i;
        info->memory_heaps[i].size = heap->size;
        info->memory_heaps[i].device_local = (heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U;
        info->memory_heaps[i].available = true;
        if (info->memory_heaps[i].device_local) {
            info->total_device_local_memory += heap->size;
        }
    }

    const uint32_t type_count = memory.memoryTypeCount < SULFUR_DEVICE_MAX_MEMORY_TYPES
        ? memory.memoryTypeCount
        : SULFUR_DEVICE_MAX_MEMORY_TYPES;
    info->memory_type_count = type_count;

    for (uint32_t i = 0U; i < type_count; ++i) {
        const VkMemoryType *type = &memory.memoryTypes[i];
        info->memory_types[i].index = i;
        info->memory_types[i].heap_index = type->heapIndex;
        info->memory_types[i].host_visible = (type->propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0U;
        info->memory_types[i].host_coherent = (type->propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0U;
        info->memory_types[i].host_cached = (type->propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0U;
        info->memory_types[i].device_local = (type->propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U;
        info->memory_types[i].available = true;
    }

    if (sulfur_extension_available(physical_device, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT,
        };
        VkPhysicalDeviceMemoryProperties2 properties = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
            .pNext = &budget,
        };
        vkGetPhysicalDeviceMemoryProperties2(physical_device, &properties);

        for (uint32_t i = 0U; i < heap_count; ++i) {
            info->memory_heaps[i].budget_available = true;
            info->memory_heaps[i].budget = budget.heapBudget[i];
            info->memory_heaps[i].usage = budget.heapUsage[i];
        }
    }
}

static bool sulfur_extension_in_list(const VkExtensionProperties *props, uint32_t count,
                                     const char *name)
{
    for (uint32_t i = 0U; i < count; ++i) {
        if (strcmp(props[i].extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

static sulfur_coop_matrix_type sulfur_coop_type_from_vulkan(VkComponentTypeKHR type)
{
    switch (type) {
    case VK_COMPONENT_TYPE_FLOAT16_KHR:
        return SULFUR_COOP_TYPE_F16;
    case VK_COMPONENT_TYPE_FLOAT32_KHR:
        return SULFUR_COOP_TYPE_F32;
    case VK_COMPONENT_TYPE_FLOAT64_KHR:
        return SULFUR_COOP_TYPE_F64;
#ifdef VK_COMPONENT_TYPE_BFLOAT16_KHR
    case VK_COMPONENT_TYPE_BFLOAT16_KHR:
        return SULFUR_COOP_TYPE_BF16;
#endif
    case VK_COMPONENT_TYPE_SINT8_KHR:
        return SULFUR_COOP_TYPE_S8;
    case VK_COMPONENT_TYPE_UINT8_KHR:
        return SULFUR_COOP_TYPE_U8;
    case VK_COMPONENT_TYPE_SINT32_KHR:
        return SULFUR_COOP_TYPE_S32;
    case VK_COMPONENT_TYPE_UINT32_KHR:
        return SULFUR_COOP_TYPE_U32;
    default:
        return SULFUR_COOP_TYPE_OTHER;
    }
}

static sulfur_status sulfur_fill_device(VkInstance instance, VkPhysicalDevice physical_device,
                                        sulfur_device_information *info)
{
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical_device, &properties);

    memset(info, 0, sizeof(*info));
    sulfur_copy_string(info->name, sizeof(info->name), properties.deviceName);
    info->type = sulfur_device_type_from_vulkan(properties.deviceType);
    info->vendor_id = properties.vendorID;
    info->device_id = properties.deviceID;
    info->vulkan_api_version = properties.apiVersion;
    info->vulkan_api_major = VK_VERSION_MAJOR(properties.apiVersion);
    info->vulkan_api_minor = VK_VERSION_MINOR(properties.apiVersion);
    info->vulkan_api_patch = VK_VERSION_PATCH(properties.apiVersion);
    info->driver_version = properties.driverVersion;

    const bool api_1_1 = info->vulkan_api_major > 1U ||
                         (info->vulkan_api_major == 1U && info->vulkan_api_minor >= 1U);
    const bool api_1_2 = info->vulkan_api_major > 1U ||
                         (info->vulkan_api_major == 1U && info->vulkan_api_minor >= 2U);
    const bool api_1_3 = info->vulkan_api_major > 1U ||
                         (info->vulkan_api_major == 1U && info->vulkan_api_minor >= 3U);

    uint32_t ext_count = 0U;
    VkExtensionProperties *ext_props = NULL;
    if (vkEnumerateDeviceExtensionProperties(physical_device, NULL, &ext_count, NULL) ==
            VK_SUCCESS &&
        ext_count > 0U) {
        ext_props = calloc(ext_count, sizeof(*ext_props));
        if (ext_props != NULL &&
            vkEnumerateDeviceExtensionProperties(physical_device, NULL, &ext_count, ext_props) !=
                VK_SUCCESS) {
            free(ext_props);
            ext_props = NULL;
            ext_count = 0U;
        }
    }

    const bool has_driver_props =
        sulfur_extension_in_list(ext_props, ext_count, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME);
    const bool has_coop_ext =
        sulfur_extension_in_list(ext_props, ext_count, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    const bool has_rq_ext =
        sulfur_extension_in_list(ext_props, ext_count, VK_KHR_RAY_QUERY_EXTENSION_NAME);
    const bool has_as_ext =
        sulfur_extension_in_list(ext_props, ext_count,
                                 VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    const bool has_dho_ext =
        sulfur_extension_in_list(ext_props, ext_count,
                                 VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    const bool has_bda_ext =
        sulfur_extension_in_list(ext_props, ext_count,
                                 VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
    const bool has_int_dot_ext =
        sulfur_extension_in_list(ext_props, ext_count,
                                 VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME);
    const bool has_sg_ctrl_ext =
        sulfur_extension_in_list(ext_props, ext_count,
                                 VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);

    info->specialized.has_coop_matrix_ext = has_coop_ext;
    info->specialized.has_ray_query_ext = has_rq_ext;
    info->specialized.has_acceleration_structure_ext = has_as_ext;
    info->specialized.has_buffer_device_address_ext = has_bda_ext || api_1_2;
    info->specialized.has_integer_dot_product_ext = has_int_dot_ext || api_1_3;

    VkPhysicalDeviceIDProperties id_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
    };
    VkPhysicalDeviceSubgroupProperties subgroup = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES,
    };
    VkPhysicalDeviceSubgroupSizeControlProperties sg_ctrl_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES,
    };
    VkPhysicalDeviceCooperativeMatrixPropertiesKHR coop_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_PROPERTIES_KHR,
    };
    VkPhysicalDeviceDriverProperties driver_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };

    void *prop_next = &id_properties;
    id_properties.pNext = &subgroup;
    void **prop_tail = &subgroup.pNext;
    if (has_driver_props || api_1_2) {
        *prop_tail = &driver_properties;
        prop_tail = &driver_properties.pNext;
    }
    if (has_sg_ctrl_ext || api_1_3) {
        *prop_tail = &sg_ctrl_props;
        prop_tail = &sg_ctrl_props.pNext;
    }
    if (has_coop_ext) {
        *prop_tail = &coop_props;
        prop_tail = &coop_props.pNext;
    }
    VkPhysicalDeviceProperties2 properties2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = prop_next,
    };
    vkGetPhysicalDeviceProperties2(physical_device, &properties2);
    memcpy(info->uuid, id_properties.deviceUUID, SULFUR_DEVICE_UUID_SIZE);
    if (has_driver_props || api_1_2) {
        sulfur_copy_string(info->driver_name, sizeof(info->driver_name),
                           driver_properties.driverName);
        sulfur_copy_string(info->driver_info, sizeof(info->driver_info),
                           driver_properties.driverInfo);
    }

    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(physical_device, &features);

    VkPhysicalDeviceVulkan11Features vulkan11_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features vulkan12_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    };
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR coop_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
    };
    VkPhysicalDeviceRayQueryFeaturesKHR rq_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
    };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
    };
    VkPhysicalDeviceShaderIntegerDotProductFeatures int_dot_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES,
    };
    VkPhysicalDeviceSubgroupSizeControlFeatures sg_ctrl_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES,
    };

    VkPhysicalDeviceFeatures2 features2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
    };
    void **feat_tail = &features2.pNext;
    if (api_1_2) {
        *feat_tail = &vulkan11_features;
        feat_tail = &vulkan11_features.pNext;
        *feat_tail = &vulkan12_features;
        feat_tail = &vulkan12_features.pNext;
    }
    if (has_coop_ext) {
        *feat_tail = &coop_features;
        feat_tail = &coop_features.pNext;
    }
    if (has_rq_ext) {
        *feat_tail = &rq_features;
        feat_tail = &rq_features.pNext;
    }
    if (has_as_ext) {
        *feat_tail = &as_features;
        feat_tail = &as_features.pNext;
    }
    if (has_int_dot_ext || api_1_3) {
        *feat_tail = &int_dot_features;
        feat_tail = &int_dot_features.pNext;
    }
    if (has_sg_ctrl_ext || api_1_3) {
        *feat_tail = &sg_ctrl_features;
        feat_tail = &sg_ctrl_features.pNext;
    }
    vkGetPhysicalDeviceFeatures2(physical_device, &features2);

    info->capabilities.integer_32 = true;
    info->capabilities.float_32 = true;
    info->capabilities.integer_64 = features.shaderInt64;
    info->capabilities.float_64 = features.shaderFloat64;
    info->capabilities.integer_16 = features.shaderInt16;
    info->capabilities.float_16 = vulkan12_features.shaderFloat16;
    info->capabilities.integer_8 = vulkan12_features.shaderInt8;
    info->capabilities.storage_buffer_float_32 = true;
    info->capabilities.storage_buffer_float_64 = features.shaderFloat64;
    info->capabilities.storage_buffer_integer_64 = features.shaderInt64;
    info->capabilities.storage_buffer_16 = vulkan11_features.storageBuffer16BitAccess;
    info->capabilities.storage_buffer_8 = vulkan12_features.storageBuffer8BitAccess;
    info->capabilities.storage_buffer_float_16 =
        vulkan12_features.shaderFloat16 && vulkan11_features.storageBuffer16BitAccess;

    info->capabilities.atomic_storage_buffer = vulkan12_features.shaderBufferInt64Atomics;

    info->specialized.subgroup_size = subgroup.subgroupSize;
    if (has_sg_ctrl_ext || api_1_3) {
        info->specialized.min_subgroup_size = sg_ctrl_props.minSubgroupSize;
        info->specialized.max_subgroup_size = sg_ctrl_props.maxSubgroupSize;
        info->specialized.subgroup_size_control = sg_ctrl_features.subgroupSizeControl;
    } else {
        info->specialized.min_subgroup_size = subgroup.subgroupSize;
        info->specialized.max_subgroup_size = subgroup.subgroupSize;
    }
    info->capabilities.subgroup_arithmetic =
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) != 0U;
    info->capabilities.subgroup_ballot =
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) != 0U;
    info->capabilities.subgroup_vote =
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_VOTE_BIT) != 0U;
    info->capabilities.subgroup_shuffle =
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_SHUFFLE_BIT) != 0U;
    info->capabilities.subgroup_compute =
        api_1_1 && subgroup.subgroupSize > 0U &&
        (subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0U;

    info->specialized.vulkan_memory_model =
        vulkan12_features.vulkanMemoryModel && vulkan12_features.vulkanMemoryModelDeviceScope;

    if (has_coop_ext && coop_features.cooperativeMatrix &&
        (coop_props.cooperativeMatrixSupportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0U &&
        api_1_2) {
        PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR fn_coop =
            (PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)vkGetInstanceProcAddr(
                instance, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
        if (fn_coop != NULL) {
            uint32_t mode_count = 0U;
            if (fn_coop(physical_device, &mode_count, NULL) == VK_SUCCESS && mode_count > 0U) {
                VkCooperativeMatrixPropertiesKHR *modes = calloc(mode_count, sizeof(*modes));
                if (modes != NULL) {
                    for (uint32_t m = 0U; m < mode_count; ++m) {
                        modes[m].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
                    }
                    if (fn_coop(physical_device, &mode_count, modes) == VK_SUCCESS) {
                        const uint32_t store = mode_count < SULFUR_DEVICE_MAX_COOP_MATRIX_MODES
                            ? mode_count : SULFUR_DEVICE_MAX_COOP_MATRIX_MODES;
                        info->specialized.coop_matrix_mode_count = store;
                        for (uint32_t m = 0U; m < store; ++m) {
                            info->specialized.coop_matrix_modes[m] = (sulfur_coop_matrix_mode){
                                .m = modes[m].MSize,
                                .n = modes[m].NSize,
                                .k = modes[m].KSize,
                                .a_type = sulfur_coop_type_from_vulkan(modes[m].AType),
                                .b_type = sulfur_coop_type_from_vulkan(modes[m].BType),
                                .c_type = sulfur_coop_type_from_vulkan(modes[m].CType),
                                .result_type = sulfur_coop_type_from_vulkan(modes[m].ResultType),
                                .saturating_accumulation = modes[m].saturatingAccumulation != VK_FALSE,
                                .subgroup_scope = modes[m].scope == VK_SCOPE_SUBGROUP_KHR,
                            };
                        }
                        info->capabilities.cooperative_matrix = store > 0U;
                    }
                    free(modes);
                }
            }
        }
    }

    info->capabilities.ray_query =
        api_1_2 && has_rq_ext && has_as_ext && has_dho_ext &&
        rq_features.rayQuery && as_features.accelerationStructure &&
        vulkan12_features.bufferDeviceAddress;
    info->capabilities.integer_dot_product =
        (has_int_dot_ext || api_1_3) && int_dot_features.shaderIntegerDotProduct;

    free(ext_props);

    info->limits.max_workgroup_count[0] = properties.limits.maxComputeWorkGroupCount[0];
    info->limits.max_workgroup_count[1] = properties.limits.maxComputeWorkGroupCount[1];
    info->limits.max_workgroup_count[2] = properties.limits.maxComputeWorkGroupCount[2];
    info->limits.max_workgroup_size[0] = properties.limits.maxComputeWorkGroupSize[0];
    info->limits.max_workgroup_size[1] = properties.limits.maxComputeWorkGroupSize[1];
    info->limits.max_workgroup_size[2] = properties.limits.maxComputeWorkGroupSize[2];
    info->limits.max_workgroup_invocations = properties.limits.maxComputeWorkGroupInvocations;
    info->limits.max_shared_memory_size = properties.limits.maxComputeSharedMemorySize;
    info->limits.max_storage_buffer_range = properties.limits.maxStorageBufferRange;
    info->limits.max_uniform_buffer_range = properties.limits.maxUniformBufferRange;
    info->limits.max_memory_allocation_count = properties.limits.maxMemoryAllocationCount;
    info->limits.min_storage_buffer_offset_alignment = properties.limits.minStorageBufferOffsetAlignment;
    info->limits.min_uniform_buffer_offset_alignment = properties.limits.minUniformBufferOffsetAlignment;

    sulfur_fill_memory(physical_device, info);
    sulfur_fill_queue_families(physical_device, info);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status create_instance(bool graphics, struct sulfur_device_instance **instance)
{
    uint32_t api_version = VK_API_VERSION_1_0;
    const VkResult version_result = vkEnumerateInstanceVersion(&api_version);
    if (version_result != VK_SUCCESS) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }

    if (VK_VERSION_MAJOR(api_version) < 1U) {
        return SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
    }

    const VkApplicationInfo application_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Sulfur",
        .applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0),
        .pEngineName = "Sulfur",
        .engineVersion = VK_MAKE_API_VERSION(0, 1, 0, 0),
        .apiVersion = api_version,
    };
    const char *instance_extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
#ifdef _WIN32
        "VK_KHR_win32_surface",
#else
        "VK_KHR_wayland_surface",
#endif
        VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,
        VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
        VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
    };
    const char *enabled_instance_extensions[sizeof(instance_extensions) / sizeof(instance_extensions[0])];
    uint32_t enabled_instance_count = 0;
    bool surface_maintenance_khr = false, surface_maintenance_ext = false;
    if (graphics) {
        uint32_t extension_count = 0U;
        if (vkEnumerateInstanceExtensionProperties(NULL, &extension_count, NULL) != VK_SUCCESS) {
            return SULFUR_STATUS_ENUMERATION_FAILED;
        }
        if (extension_count == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        VkExtensionProperties *available = calloc(extension_count, sizeof(*available));
        if (available == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        VkResult extension_result = vkEnumerateInstanceExtensionProperties(
            NULL, &extension_count, available);
        bool found[sizeof(instance_extensions) / sizeof(instance_extensions[0])] = {0};
        if (extension_result == VK_SUCCESS) {
            for (uint32_t i = 0U; i < extension_count; ++i) {
                for (size_t j = 0U; j < sizeof(found) / sizeof(found[0]); ++j) {
                    if (strcmp(available[i].extensionName, instance_extensions[j]) == 0) {
                        found[j] = true;
                    }
                }
            }
        }
        free(available);
        if (extension_result != VK_SUCCESS || !found[0] || !found[1]) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        enabled_instance_extensions[enabled_instance_count++] = instance_extensions[0];
        enabled_instance_extensions[enabled_instance_count++] = instance_extensions[1];
        if (found[2] && (found[3] || found[4])) {
            enabled_instance_extensions[enabled_instance_count++] = instance_extensions[2];
            if (found[3]) {
                enabled_instance_extensions[enabled_instance_count++] = instance_extensions[3];
                surface_maintenance_khr = true;
            }
            if (found[4]) {
                enabled_instance_extensions[enabled_instance_count++] = instance_extensions[4];
                surface_maintenance_ext = true;
            }
        }
    }
    const VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &application_info,
        .enabledExtensionCount = enabled_instance_count,
        .ppEnabledExtensionNames = enabled_instance_count != 0U ? enabled_instance_extensions : NULL,
    };

    struct sulfur_device_instance *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->references = 1U;
    created->presentation = graphics;
    created->surface_maintenance_khr = surface_maintenance_khr;
    created->surface_maintenance_ext = surface_maintenance_ext;

    VkResult result = vkCreateInstance(&instance_info, NULL, &created->instance);
    if (result == VK_ERROR_INCOMPATIBLE_DRIVER || result == VK_ERROR_INITIALIZATION_FAILED) {
        free(created);
        return SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION;
    }
    if (result == VK_ERROR_EXTENSION_NOT_PRESENT) {
        free(created);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (result != VK_SUCCESS) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }

    *instance = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status acquire_instance(bool graphics, struct sulfur_device_instance **instance)
{
    pthread_mutex_lock(&device_registry_mutex);
    struct sulfur_device_instance *available = presentation_instance;
    if (available == NULL && !graphics) {
        available = headless_instance;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (available != NULL) {
        ++available->references;
    } else {
        status = create_instance(true, &available);
        if (status == SULFUR_STATUS_SUCCESS) {
            presentation_instance = available;
        } else if (!graphics) {
            status = create_instance(false, &available);
            if (status == SULFUR_STATUS_SUCCESS) {
                headless_instance = available;
            }
        }
    }
    pthread_mutex_unlock(&device_registry_mutex);
    *instance = available;
    return status;
}

static void release_instance(struct sulfur_device_instance *instance)
{
    pthread_mutex_lock(&device_registry_mutex);
    const bool destroy = --instance->references == 0U;
    if (destroy) {
        if (instance->presentation) {
            presentation_instance = NULL;
        } else {
            headless_instance = NULL;
        }
    }
    pthread_mutex_unlock(&device_registry_mutex);
    if (destroy) {
        vkDestroyInstance(instance->instance, NULL);
        free(instance);
    }
}

static sulfur_status sulfur_device_init_internal(sulfur_device_context **context, bool graphics)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_device_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = acquire_instance(graphics, &created->owner);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    atomic_init(&created->references, 1U);
    created->instance = created->owner->instance;
    created->surface_maintenance_khr = created->owner->surface_maintenance_khr;
    created->surface_maintenance_ext = created->owner->surface_maintenance_ext;
    uint32_t count = 0U;
    VkResult result = vkEnumeratePhysicalDevices(created->instance, &count, NULL);
    if (result == VK_ERROR_INITIALIZATION_FAILED) {
        sulfur_device_destroy(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (result != VK_SUCCESS) {
        sulfur_device_destroy(created);
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    if (count == 0U) {
        sulfur_device_destroy(created);
        return SULFUR_STATUS_NO_PHYSICAL_DEVICES;
    }

    created->physical_devices = calloc(count, sizeof(*created->physical_devices));
    created->devices = calloc(count, sizeof(*created->devices));
    if (created->physical_devices == NULL || created->devices == NULL) {
        sulfur_device_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    uint32_t allocated_count = count;
    result = vkEnumeratePhysicalDevices(created->instance, &allocated_count, created->physical_devices);
    if (result == VK_INCOMPLETE) {
        if (allocated_count == 0U) {
            sulfur_device_destroy(created);
            return SULFUR_STATUS_ENUMERATION_FAILED;
        }
    } else if (result != VK_SUCCESS) {
        sulfur_device_destroy(created);
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }

    created->device_count = allocated_count;
    for (uint32_t i = 0U; i < allocated_count; ++i) {
        if (sulfur_fill_device(created->instance, created->physical_devices[i],
                               &created->devices[i]) != SULFUR_STATUS_SUCCESS) {
            sulfur_device_destroy(created);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }

    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_device_init(sulfur_device_context **context)
{
    return sulfur_device_init_internal(context, false);
}

sulfur_status sulfur_device_init_graphics(sulfur_device_context **context)
{
    return sulfur_device_init_internal(context, true);
}

sulfur_status sulfur_device_count(const sulfur_device_context *context, size_t *count)
{
    if (context == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = context->device_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_device_get(const sulfur_device_context *context, size_t index, sulfur_device_information *info)
{
    if (context == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= context->device_count) {
        return SULFUR_STATUS_INVALID_DEVICE_INDEX;
    }

    *info = context->devices[index];
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_device_destroy(sulfur_device_context *context)
{
    if (context == NULL) {
        return;
    }

    if (atomic_fetch_sub_explicit(&context->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    free(context->physical_devices);
    free(context->devices);
    if (context->owner != NULL) {
        release_instance(context->owner);
    }
    free(context);
}

sulfur_status sulfur_vk_status(VkResult result)
{
    if (result == VK_SUCCESS) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (result == VK_ERROR_DEVICE_LOST) {
        return SULFUR_STATUS_DEVICE_LOST;
    }
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY ||
        result == VK_ERROR_TOO_MANY_OBJECTS) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

bool sulfur_compute_features_supported(sulfur_compute_capabilities required,
                                        sulfur_compute_capabilities enabled)
{
    return (!required.integer_8 || enabled.integer_8) &&
           (!required.integer_16 || enabled.integer_16) &&
           (!required.integer_32 || enabled.integer_32) &&
           (!required.integer_64 || enabled.integer_64) &&
           (!required.float_16 || enabled.float_16) &&
           (!required.float_32 || enabled.float_32) &&
           (!required.float_64 || enabled.float_64) &&
           (!required.storage_buffer_8 || enabled.storage_buffer_8) &&
           (!required.storage_buffer_16 || enabled.storage_buffer_16) &&
           (!required.storage_buffer_integer_64 || enabled.storage_buffer_integer_64) &&
           (!required.storage_buffer_float_16 || enabled.storage_buffer_float_16) &&
           (!required.storage_buffer_float_32 || enabled.storage_buffer_float_32) &&
           (!required.storage_buffer_float_64 || enabled.storage_buffer_float_64) &&
           (!required.atomic_storage_buffer || enabled.atomic_storage_buffer) &&
           (!required.atomic_storage_image || enabled.atomic_storage_image) &&
           (!required.subgroup_arithmetic || enabled.subgroup_arithmetic) &&
           (!required.subgroup_ballot || enabled.subgroup_ballot) &&
           (!required.subgroup_vote || enabled.subgroup_vote) &&
           (!required.subgroup_shuffle || enabled.subgroup_shuffle) &&
           (!required.subgroup_compute || enabled.subgroup_compute) &&
           (!required.cooperative_matrix || enabled.cooperative_matrix) &&
           (!required.ray_query || enabled.ray_query) &&
           (!required.integer_dot_product || enabled.integer_dot_product);
}

static bool family_can_present(VkPhysicalDevice physical, uint32_t family, VkSurfaceKHR surface)
{
    VkBool32 supported = VK_FALSE;
    return vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &supported) == VK_SUCCESS &&
        supported == VK_TRUE;
}

bool sulfur_device_can_present(const sulfur_device *device, VkSurfaceKHR surface)
{
    return device->swapchain && device->info->queue_families[device->queue_family].compute &&
        family_can_present(device->physical, device->queue_family, surface);
}

static struct sulfur_logical_device *find_logical_device(struct sulfur_device_instance *instance,
    VkPhysicalDevice physical, const sulfur_device_information *info, sulfur_compute_capabilities features,
    bool require_graphics, bool require_compute, VkSurfaceKHR surface,
    VkVideoCodecOperationFlagBitsKHR video_operation)
{
    for (struct sulfur_logical_device *entry = logical_devices; entry != NULL; entry = entry->next) {
        if (entry->instance != instance || entry->physical != physical || entry->video_operation != video_operation ||
            atomic_load_explicit(&entry->lost, memory_order_relaxed) ||
            !sulfur_compute_features_supported(features, entry->features) ||
            (require_graphics && !entry->graphics) || entry->family >= info->queue_family_count ||
            (require_compute && !info->queue_families[entry->family].compute) ||
            (surface != VK_NULL_HANDLE && (!entry->swapchain ||
                !family_can_present(entry->physical, entry->family, surface)))) {
            continue;
        }
        ++entry->references;
        return entry;
    }
    return NULL;
}

static sulfur_status acquire_logical_device(const struct sulfur_logical_device *request, bool reuse,
    bool require_graphics, VkSurfaceKHR surface, const sulfur_device_information *info,
    const VkDeviceCreateInfo *create_info, struct sulfur_logical_device **out)
{
    pthread_mutex_lock(&device_registry_mutex);
    if (reuse) {
        *out = find_logical_device(request->instance, request->physical, info, request->features, require_graphics,
            info->queue_families[request->family].compute, surface, request->video_operation);
        if (*out != NULL) {
            pthread_mutex_unlock(&device_registry_mutex);
            return SULFUR_STATUS_SUCCESS;
        }
    }

    struct sulfur_logical_device *created = malloc(sizeof(*created));
    if (created == NULL) {
        pthread_mutex_unlock(&device_registry_mutex);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *created = *request;
    atomic_init(&created->lost, false);
    atomic_init(&created->allocations, 0U);
    if (pthread_mutex_init(&created->queue_mutex, NULL) != 0) {
        free(created);
        pthread_mutex_unlock(&device_registry_mutex);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }

    const VkResult result = vkCreateDevice(created->physical, create_info, NULL, &created->logical);
    if (result != VK_SUCCESS) {
        pthread_mutex_destroy(&created->queue_mutex);
        free(created);
        pthread_mutex_unlock(&device_registry_mutex);
        return sulfur_vk_status(result);
    }

    vkGetDeviceQueue(created->logical, created->family, 0U, &created->queue);
    if (created->video_decode) {
        vkGetDeviceQueue(created->logical, created->video_decode_family, 0, &created->video_decode_queue);
    }
    created->references = 1U;
    created->next = logical_devices;
    logical_devices = created;
    *out = created;
    pthread_mutex_unlock(&device_registry_mutex);
    return SULFUR_STATUS_SUCCESS;
}

static void release_logical_device(struct sulfur_logical_device *device)
{
    pthread_mutex_lock(&device_registry_mutex);
    const bool destroy = --device->references == 0U;
    if (destroy) {
        struct sulfur_logical_device **link = &logical_devices;
        while (*link != device) {
            link = &(*link)->next;
        }
        *link = device->next;
    }
    pthread_mutex_unlock(&device_registry_mutex);
    if (destroy) {
        if (device->resources != NULL) {
            sulfur_cache_release(device->pipeline_resident);
            (void)sulfur_cache_destroy(device->resources);
        }
        vkDestroyDevice(device->logical, NULL);
        pthread_mutex_destroy(&device->queue_mutex);
        free(device);
    }
}

static sulfur_status load_pipeline_cache(void *user, sulfur_cache *cache, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)cache;
    (void)entry;
    (void)key;
    const struct sulfur_logical_device *device = user;
    VkPipelineCache *pipeline = malloc(sizeof(*pipeline));
    if (pipeline == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkPipelineCacheCreateInfo info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    const VkResult result = vkCreatePipelineCache(device->logical, &info, NULL, pipeline);
    if (result == VK_SUCCESS) {
        *object = pipeline;
        *bytes = sizeof(*pipeline);
    } else {
        free(pipeline);
    }
    return sulfur_vk_status(result);
}

static sulfur_status destroy_pipeline_cache(void *user, void *object)
{
    const struct sulfur_logical_device *device = user;
    VkPipelineCache *pipeline = object;
    vkDestroyPipelineCache(device->logical, *pipeline, NULL);
    free(pipeline);
    return SULFUR_STATUS_SUCCESS;
}

static thread_local const VkShaderModuleCreateInfo *shader_request;

static sulfur_status load_cached_shader(void *user, sulfur_cache *cache, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)cache;
    (void)entry;
    (void)key;
    const struct sulfur_logical_device *device = user;
    VkShaderModule *module = malloc(sizeof(*module));
    if (module == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkResult result = vkCreateShaderModule(device->logical, shader_request, NULL, module);
    if (result == VK_SUCCESS) {
        *object = module;
        *bytes = shader_request->codeSize + sizeof(*module);
    } else {
        free(module);
    }
    return sulfur_vk_status(result);
}

static sulfur_status destroy_cached_shader(void *user, void *object)
{
    const struct sulfur_logical_device *device = user;
    VkShaderModule *module = object;
    vkDestroyShaderModule(device->logical, *module, NULL);
    free(module);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_cache *device_resources(struct sulfur_logical_device *logical)
{
    pthread_mutex_lock(&device_registry_mutex);
    const sulfur_cache_description desc = {.budget_bytes = 64U << 20};
    if (logical->resources == NULL && sulfur_cache_create(&desc, &logical->resources) == SULFUR_STATUS_SUCCESS) {
        const sulfur_cache_class cls = {.name = "pipeline preparation", .load = load_pipeline_cache,
            .destroy = destroy_pipeline_cache, .user = logical};
        const sulfur_cache_class shaders = {.name = "shader modules", .load = load_cached_shader,
            .destroy = destroy_cached_shader, .user = logical};
        if (sulfur_cache_register_class(logical->resources, &cls, &logical->pipeline_cache_class) != SULFUR_STATUS_SUCCESS ||
            sulfur_cache_register_class(logical->resources, &shaders, &logical->shader_class) != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_cache_destroy(logical->resources);
            logical->resources = NULL;
        }
    }
    sulfur_cache *resources = logical->resources;
    pthread_mutex_unlock(&device_registry_mutex);
    return resources;
}

VkPipelineCache sulfur_device_pipeline_cache(const sulfur_device *device)
{
    struct sulfur_logical_device *logical = device->shared;
    sulfur_cache *resources = device_resources(logical);
    sulfur_cache_entry *entry;
    if (resources == NULL ||
        sulfur_cache_acquire(resources, logical->pipeline_cache_class, "pipeline", &entry) != SULFUR_STATUS_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    const VkPipelineCache result = *(const VkPipelineCache *)sulfur_cache_entry_object(entry);
    pthread_mutex_lock(&device_registry_mutex);
    const bool resident = logical->pipeline_resident != NULL;
    if (!resident) {
        logical->pipeline_resident = entry;
    }
    pthread_mutex_unlock(&device_registry_mutex);
    if (resident) {
        sulfur_cache_release(entry);
    }
    return result;
}

VkResult sulfur_device_acquire_shader(const sulfur_device *device, const VkShaderModuleCreateInfo *info,
    VkShaderModule *module, sulfur_cache_entry **entry)
{
    *entry = NULL;
    sulfur_cache *resources = info->pNext == NULL && info->flags == 0U ? device_resources(device->shared) : NULL;
    sulfur_sha256_digest digest;
    if (resources != NULL && sulfur_sha256_single(info->pCode, info->codeSize, &digest) == SULFUR_STATUS_SUCCESS) {
        char key[2U * sizeof(digest.bytes) + 1U] = {0};
        const char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
            key[2U * i] = hex[digest.bytes[i] >> 4U];
            key[2U * i + 1U] = hex[digest.bytes[i] & 15U];
        }
        const VkShaderModuleCreateInfo *previous = shader_request;
        shader_request = info;
        const sulfur_status status = sulfur_cache_acquire(resources, device->shared->shader_class, key, entry);
        shader_request = previous;
        if (status == SULFUR_STATUS_SUCCESS) {
            *module = *(const VkShaderModule *)sulfur_cache_entry_object(*entry);
            return VK_SUCCESS;
        }
    }
    return vkCreateShaderModule(device->logical, info, NULL, module);
}

void sulfur_device_release_shader(const sulfur_device *device, VkShaderModule module, sulfur_cache_entry *entry)
{
    if (entry != NULL) {
        sulfur_cache_release(entry);
    } else {
        vkDestroyShaderModule(device->logical, module, NULL);
    }
}

static sulfur_status open_device_queue_handle(sulfur_device_context *context, size_t index,
    struct sulfur_logical_device *shared, uint32_t family, VkQueue queue, sulfur_device **device)
{
    sulfur_device *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        release_logical_device(shared);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->physical = shared->physical;
    created->info = &context->devices[index];
    created->shared = shared;
    created->logical = shared->logical;
    created->queue = queue;
    created->queue_family = family;
    created->present_fences = shared->present_fences;
    created->swapchain = shared->swapchain;
    created->wide_lines = shared->wide_lines;
    created->large_points = shared->large_points;
    created->enabled_features = shared->features;
    vkGetPhysicalDeviceMemoryProperties(created->physical, &created->memory_properties);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(created->physical, &properties);
    created->non_coherent_atom_size = properties.limits.nonCoherentAtomSize;
    memcpy(created->line_width_range,properties.limits.lineWidthRange,sizeof(created->line_width_range));
    memcpy(created->point_size_range,properties.limits.pointSizeRange,sizeof(created->point_size_range));

    const VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = created->queue_family,
    };
    VkResult result = vkCreateCommandPool(created->logical, &pool_info, NULL, &created->command_pool);
    if (result == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = created->command_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(created->logical, &command_info, &created->command_buffer);
    }
    if (result == VK_SUCCESS) {
        const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        result = vkCreateFence(created->logical, &fence_info, NULL, &created->transfer_fence);
    }
    if (result != VK_SUCCESS) {
        if (created->command_pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(created->logical, created->command_pool, NULL);
        }
        release_logical_device(created->shared);
        free(created);
        return sulfur_vk_status(result);
    }
    atomic_fetch_add_explicit(&context->references, 1U, memory_order_relaxed);
    *device = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status open_device_handle(sulfur_device_context *context, size_t index,
    struct sulfur_logical_device *shared, sulfur_device **device)
{
    return open_device_queue_handle(context, index, shared, shared->family, shared->queue, device);
}

static sulfur_status sulfur_device_open_internal(sulfur_device_context *context, size_t index,
    const sulfur_compute_capabilities *requested_features, VkSurfaceKHR surface,
    bool require_graphics, bool reuse, bool prefer_graphics, sulfur_device **device);

sulfur_status sulfur_device_open_video_queue(sulfur_device_context *context, size_t index, uint32_t family,
    VkVideoCodecOperationFlagBitsKHR operation, sulfur_device **device)
{
    const sulfur_device_information *info = &context->devices[index];
    VkPhysicalDevice physical = context->physical_devices[index];
    const bool encode = operation == VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR;
    if (!encode) {
        sulfur_device *graphics = NULL;
        if (sulfur_device_open_internal(context, index, NULL, VK_NULL_HANDLE, true, true, true, &graphics) ==
            SULFUR_STATUS_SUCCESS) {
            struct sulfur_logical_device *shared = graphics->shared;
            if (shared->video_decode && shared->video_decode_family == family) {
                pthread_mutex_lock(&device_registry_mutex);
                ++shared->references;
                pthread_mutex_unlock(&device_registry_mutex);
                const sulfur_status status = open_device_queue_handle(context, index, shared, family,
                    shared->video_decode_queue, device);
                (void)sulfur_device_close(graphics);
                if (status == SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            } else {
                (void)sulfur_device_close(graphics);
            }
        }
    }
    VkPhysicalDeviceVideoEncodeAV1FeaturesKHR av1 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_ENCODE_AV1_FEATURES_KHR,
    };
    VkPhysicalDeviceSynchronization2Features synchronization = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES, .pNext = encode ? &av1 : NULL,
    };
    VkPhysicalDeviceFeatures2 features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &synchronization,
    };
    vkGetPhysicalDeviceFeatures2(physical, &features);
    if (!synchronization.synchronization2 || (encode && !av1.videoEncodeAV1)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *extensions[] = {
        VK_KHR_VIDEO_QUEUE_EXTENSION_NAME,
        encode ? VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME : VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME,
        encode ? VK_KHR_VIDEO_ENCODE_AV1_EXTENSION_NAME : VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME,
        VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
    };
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority,
    };
    const VkDeviceCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &synchronization,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue,
        .enabledExtensionCount = info->vulkan_api_version >= VK_API_VERSION_1_3 ? 3 : 4,
        .ppEnabledExtensionNames = extensions,
    };
    const struct sulfur_logical_device request = {
        .instance = context->owner, .physical = physical, .family = family, .video_operation = operation,
    };
    struct sulfur_logical_device *shared = NULL;
    const sulfur_status status = acquire_logical_device(&request, true, false, VK_NULL_HANDLE, info, &create, &shared);
    return status == SULFUR_STATUS_SUCCESS ? open_device_handle(context, index, shared, device) : status;
}

uint32_t sulfur_device_video_queue_mask(VkPhysicalDevice physical, VkVideoCodecOperationFlagBitsKHR operation)
{
    if (!sulfur_extension_available(physical, VK_KHR_VIDEO_QUEUE_EXTENSION_NAME) ||
        (operation != VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR &&
         operation != VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR)) {
        return 0;
    }
    const bool encode = operation == VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR;
    const VkQueueFlags required = encode ? VK_QUEUE_VIDEO_ENCODE_BIT_KHR : VK_QUEUE_VIDEO_DECODE_BIT_KHR;
    VkQueueFamilyVideoPropertiesKHR video[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    VkQueueFamilyProperties2 families[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];
    uint32_t count = SULFUR_DEVICE_MAX_QUEUE_FAMILIES;
    for (uint32_t i = 0; i < count; ++i) {
        video[i] = (VkQueueFamilyVideoPropertiesKHR){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR};
        families[i] = (VkQueueFamilyProperties2){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, .pNext = &video[i]};
    }
    vkGetPhysicalDeviceQueueFamilyProperties2(physical, &count, families);
    uint32_t mask = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const VkQueueFlags flags = families[i].queueFamilyProperties.queueFlags;
        if ((flags & required) && (video[i].videoCodecOperations & operation)) {
            mask |= UINT32_C(1) << i;
        }
    }
    return mask;
}

static uint32_t graphics_decode_queue(VkPhysicalDevice physical, const sulfur_device_information *info)
{
    if (!sulfur_extension_available(physical, VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME) ||
        !sulfur_extension_available(physical, VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME)) {
        return VK_QUEUE_FAMILY_IGNORED;
    }
    const uint32_t mask = sulfur_device_video_queue_mask(physical, VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR);
    for (uint32_t i = 0; i < info->queue_family_count; ++i) {
        if ((mask & (UINT32_C(1) << i)) && info->queue_families[i].transfer) {
            return i;
        }
    }
    return VK_QUEUE_FAMILY_IGNORED;
}

static sulfur_status sulfur_device_open_internal(
    sulfur_device_context *context, size_t index,
    const sulfur_compute_capabilities *requested_features, VkSurfaceKHR surface,
    bool require_graphics, bool reuse, bool prefer_graphics, sulfur_device **device)
{
    if (context == NULL || device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = NULL;
    if (index >= context->device_count) {
        return SULFUR_STATUS_INVALID_DEVICE_INDEX;
    }

    const sulfur_device_information *info = &context->devices[index];
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0U; i < info->queue_family_count; ++i) {
        if (info->queue_families[i].queue_count > 0U && info->queue_families[i].transfer &&
            (!require_graphics || info->queue_families[i].graphics) &&
            (surface == VK_NULL_HANDLE || (info->queue_families[i].graphics &&
                                           info->queue_families[i].compute &&
                                           family_can_present(context->physical_devices[index], i, surface)))) {
            family = i;
            if (info->queue_families[i].compute) {
                break;
            }
        }
    }
    if (family == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool graphics = require_graphics || (prefer_graphics && info->queue_families[family].graphics);
    const bool swapchain = graphics && context->owner->presentation &&
        sulfur_extension_available(context->physical_devices[index], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (surface != VK_NULL_HANDLE && !swapchain) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_compute_capabilities enabled = {
        .integer_32 = true,
        .float_32 = true,
        .storage_buffer_float_32 = true,
    };
    VkPhysicalDeviceFeatures features = {0};
    if (graphics) {
        VkPhysicalDeviceFeatures graphics_features;
        vkGetPhysicalDeviceFeatures(context->physical_devices[index], &graphics_features);
        features.wideLines = graphics_features.wideLines;
        features.largePoints = graphics_features.largePoints;
        features.imageCubeArray = graphics_features.imageCubeArray;
        features.textureCompressionBC = graphics_features.textureCompressionBC;
        features.textureCompressionETC2 = graphics_features.textureCompressionETC2;
        features.textureCompressionASTC_LDR = graphics_features.textureCompressionASTC_LDR;
    }
    VkPhysicalDeviceVulkan11Features features11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    };
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR coop_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
    };
    VkPhysicalDeviceRayQueryFeaturesKHR rq_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
    };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
    };
    VkPhysicalDeviceShaderIntegerDotProductFeatures int_dot_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES,
    };
    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maintenance = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR,
    };
    const char *enabled_extensions[13] = {0};
    uint32_t enabled_extension_count = 0U;
    if (swapchain) {
        enabled_extensions[enabled_extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        const char *extension = NULL;
        VkPhysicalDevice physical = context->physical_devices[index];
        if (context->surface_maintenance_khr &&
            sulfur_extension_available(physical, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)) {
            extension = VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
        } else if (context->surface_maintenance_ext &&
                   sulfur_extension_available(physical, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)) {
            extension = VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
        }
        if (extension != NULL && (info->vulkan_api_major > 1U || info->vulkan_api_minor >= 1U)) {
            VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                               .pNext = &maintenance};
            vkGetPhysicalDeviceFeatures2(physical, &query);
            if (maintenance.swapchainMaintenance1) {
                enabled_extensions[enabled_extension_count++] = extension;
            }
        }
    }
    const bool api_1_3 = info->vulkan_api_major > 1U ||
                         (info->vulkan_api_major == 1U && info->vulkan_api_minor >= 3U);

    if (requested_features != NULL) {
        if ((requested_features->integer_8 && !info->capabilities.integer_8) ||
            (requested_features->integer_16 && !info->capabilities.integer_16) ||
            (requested_features->integer_64 && !info->capabilities.integer_64) ||
            (requested_features->float_16 && !info->capabilities.float_16) ||
            (requested_features->float_64 && !info->capabilities.float_64) ||
            (requested_features->storage_buffer_8 && !info->capabilities.storage_buffer_8) ||
            (requested_features->storage_buffer_16 && !info->capabilities.storage_buffer_16) ||
            (requested_features->storage_buffer_integer_64 &&
             !info->capabilities.storage_buffer_integer_64) ||
            (requested_features->storage_buffer_float_16 &&
             !info->capabilities.storage_buffer_float_16) ||
            (requested_features->storage_buffer_float_64 &&
             !info->capabilities.storage_buffer_float_64) ||
            (requested_features->atomic_storage_buffer &&
             !info->capabilities.atomic_storage_buffer) ||
            requested_features->atomic_storage_image ||
            (requested_features->subgroup_arithmetic &&
             !info->capabilities.subgroup_arithmetic) ||
            (requested_features->subgroup_ballot && !info->capabilities.subgroup_ballot) ||
            (requested_features->subgroup_vote && !info->capabilities.subgroup_vote) ||
            (requested_features->subgroup_shuffle && !info->capabilities.subgroup_shuffle) ||
            (requested_features->subgroup_compute && !info->capabilities.subgroup_compute) ||
            (requested_features->cooperative_matrix && !info->capabilities.cooperative_matrix) ||
            (requested_features->ray_query && !info->capabilities.ray_query) ||
            (requested_features->integer_dot_product &&
             !info->capabilities.integer_dot_product)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        features.shaderInt16 = requested_features->integer_16;
        features.shaderInt64 = requested_features->integer_64 ||
                               requested_features->storage_buffer_integer_64;
        features.shaderFloat64 = requested_features->float_64 ||
                                 requested_features->storage_buffer_float_64;
        features11.storageBuffer16BitAccess = requested_features->storage_buffer_16 ||
                                              requested_features->storage_buffer_float_16;
        features12.shaderInt8 = requested_features->integer_8;
        features12.shaderFloat16 = requested_features->float_16 ||
                                   requested_features->storage_buffer_float_16;
        features12.storageBuffer8BitAccess = requested_features->storage_buffer_8;
        features12.shaderBufferInt64Atomics = requested_features->atomic_storage_buffer;
        if (requested_features->cooperative_matrix) {
            coop_features.cooperativeMatrix = VK_TRUE;
            enabled_extensions[enabled_extension_count++] =
                VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME;
            if (info->specialized.vulkan_memory_model) {
                features12.vulkanMemoryModel = VK_TRUE;
                features12.vulkanMemoryModelDeviceScope = VK_TRUE;
            }
        }
        if (requested_features->ray_query) {
            rq_features.rayQuery = VK_TRUE;
            as_features.accelerationStructure = VK_TRUE;
            features12.bufferDeviceAddress = VK_TRUE;
            enabled_extensions[enabled_extension_count++] =
                VK_KHR_RAY_QUERY_EXTENSION_NAME;
            enabled_extensions[enabled_extension_count++] =
                VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
            enabled_extensions[enabled_extension_count++] =
                VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
        }
        if (requested_features->integer_dot_product) {
            int_dot_features.shaderIntegerDotProduct = VK_TRUE;
            if (!api_1_3) {
                enabled_extensions[enabled_extension_count++] =
                    VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME;
            }
        }
        enabled.integer_8 = requested_features->integer_8;
        enabled.integer_16 = features.shaderInt16;
        enabled.integer_64 = features.shaderInt64;
        enabled.float_16 = features12.shaderFloat16;
        enabled.float_64 = features.shaderFloat64;
        enabled.storage_buffer_8 = requested_features->storage_buffer_8;
        enabled.storage_buffer_16 = features11.storageBuffer16BitAccess;
        enabled.storage_buffer_integer_64 = requested_features->storage_buffer_integer_64;
        enabled.storage_buffer_float_16 = requested_features->storage_buffer_float_16;
        enabled.storage_buffer_float_64 = requested_features->storage_buffer_float_64;
        enabled.atomic_storage_buffer = requested_features->atomic_storage_buffer;
        enabled.subgroup_arithmetic = requested_features->subgroup_arithmetic;
        enabled.subgroup_ballot = requested_features->subgroup_ballot;
        enabled.subgroup_vote = requested_features->subgroup_vote;
        enabled.subgroup_shuffle = requested_features->subgroup_shuffle;
        enabled.subgroup_compute = requested_features->subgroup_compute;
        enabled.cooperative_matrix = requested_features->cooperative_matrix;
        enabled.ray_query = requested_features->ray_query;
        enabled.integer_dot_product = requested_features->integer_dot_product;
    }
    const bool use_features12 = features12.shaderInt8 || features12.shaderFloat16 ||
                                features12.storageBuffer8BitAccess ||
                                features12.shaderBufferInt64Atomics ||
                                features12.bufferDeviceAddress ||
                                features12.vulkanMemoryModel;
    if (use_features12 &&
        (info->vulkan_api_major < 1U ||
         (info->vulkan_api_major == 1U && info->vulkan_api_minor < 2U))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (features11.storageBuffer16BitAccess && info->vulkan_api_major == 1U &&
        info->vulkan_api_minor < 1U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    void *feature_chain = NULL;
    void **chain_tail = &feature_chain;
    if (features11.storageBuffer16BitAccess) {
        *chain_tail = &features11;
        chain_tail = &features11.pNext;
    }
    if (use_features12) {
        *chain_tail = &features12;
        chain_tail = &features12.pNext;
    }
    if (coop_features.cooperativeMatrix) {
        *chain_tail = &coop_features;
        chain_tail = &coop_features.pNext;
    }
    if (rq_features.rayQuery) {
        *chain_tail = &rq_features;
        chain_tail = &rq_features.pNext;
        *chain_tail = &as_features;
        chain_tail = &as_features.pNext;
    }
    if (int_dot_features.shaderIntegerDotProduct) {
        *chain_tail = &int_dot_features;
        chain_tail = &int_dot_features.pNext;
    }
    if (maintenance.swapchainMaintenance1) {
        *chain_tail = &maintenance;
        chain_tail = &maintenance.pNext;
    }

    VkPhysicalDeviceSynchronization2Features synchronization = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES,
    };
    uint32_t video_family = VK_QUEUE_FAMILY_IGNORED;
    const uint32_t base_extension_count = enabled_extension_count;
    if (graphics && api_1_3) {
        video_family = graphics_decode_queue(context->physical_devices[index], info);
        if (video_family != VK_QUEUE_FAMILY_IGNORED) {
            VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext = &synchronization};
            vkGetPhysicalDeviceFeatures2(context->physical_devices[index], &query);
            if (synchronization.synchronization2) {
                *chain_tail = &synchronization;
                enabled_extensions[enabled_extension_count++] = VK_KHR_VIDEO_QUEUE_EXTENSION_NAME;
                enabled_extensions[enabled_extension_count++] = VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME;
                enabled_extensions[enabled_extension_count++] = VK_KHR_VIDEO_DECODE_AV1_EXTENSION_NAME;
            } else {
                video_family = VK_QUEUE_FAMILY_IGNORED;
            }
        }
    }
    struct sulfur_logical_device request = {
        .instance = context->owner,
        .physical = context->physical_devices[index],
        .family = family,
        .video_decode = video_family != VK_QUEUE_FAMILY_IGNORED,
        .video_decode_family = video_family,
        .features = enabled,
        .graphics = graphics,
        .swapchain = swapchain,
        .present_fences = maintenance.swapchainMaintenance1 != VK_FALSE,
        .wide_lines = features.wideLines != VK_FALSE,
        .large_points = features.largePoints != VK_FALSE,
    };
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queues[] = {
        {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family,
            .queueCount = 1, .pQueuePriorities = &priority},
        {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = video_family,
            .queueCount = 1, .pQueuePriorities = &priority},
    };
    VkDeviceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = feature_chain,
        .queueCreateInfoCount = request.video_decode && video_family != family ? 2 : 1,
        .pQueueCreateInfos = queues,
        .enabledExtensionCount = enabled_extension_count,
        .ppEnabledExtensionNames = enabled_extension_count > 0U ? enabled_extensions : NULL,
        .pEnabledFeatures = &features,
    };
    struct sulfur_logical_device *shared = NULL;
    sulfur_status status = acquire_logical_device(&request, reuse, require_graphics, surface,
        info, &create_info, &shared);
    if (status != SULFUR_STATUS_SUCCESS && request.video_decode) {
        request.video_decode = false;
        *chain_tail = NULL;
        create_info.pNext = feature_chain;
        create_info.enabledExtensionCount = base_extension_count;
        create_info.queueCreateInfoCount = 1;
        status = acquire_logical_device(&request, reuse, require_graphics, surface, info, &create_info, &shared);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (graphics && !require_graphics) {
            return sulfur_device_open_internal(context, index, requested_features, surface, false, reuse, false, device);
        }
        return status;
    }
    return open_device_handle(context, index, shared, device);
}

sulfur_status sulfur_device_open(sulfur_device_context *context, size_t index,
                                 const sulfur_compute_capabilities *requested_features,
                                 sulfur_device **device)
{
    return sulfur_device_open_internal(context, index, requested_features,
                                       VK_NULL_HANDLE, false, false, false, device);
}

static sulfur_status open_preferred_device(sulfur_device_context *context, size_t index,
    sulfur_compute_capabilities required, VkSurfaceKHR surface, bool graphics, sulfur_device **device)
{
    if (context == NULL || device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = NULL;
    if (index >= context->device_count) {
        return SULFUR_STATUS_INVALID_DEVICE_INDEX;
    }
    const sulfur_compute_capabilities available = context->devices[index].capabilities;
    sulfur_compute_capabilities base_features = required;
    base_features.float_64 |= available.float_64;
    base_features.integer_64 |= available.integer_64;
    base_features.storage_buffer_float_64 |= available.storage_buffer_float_64;
    base_features.storage_buffer_integer_64 |= available.storage_buffer_integer_64;
    base_features.subgroup_arithmetic |= available.subgroup_arithmetic;
    base_features.subgroup_ballot |= available.subgroup_ballot;
    base_features.subgroup_vote |= available.subgroup_vote;
    base_features.subgroup_shuffle |= available.subgroup_shuffle;
    base_features.subgroup_compute |= available.subgroup_compute;

    sulfur_compute_capabilities open_features = base_features;
    open_features.cooperative_matrix |= available.cooperative_matrix;
    open_features.ray_query |= available.ray_query;
    open_features.integer_dot_product |= available.integer_dot_product;
    sulfur_status status = sulfur_device_open_internal(context, index, &open_features, surface, graphics, true, true,
        device);
    if (status != SULFUR_STATUS_SUCCESS && open_features.ray_query && !required.ray_query) {
        open_features.ray_query = false;
        status = sulfur_device_open_internal(context, index, &open_features, surface, graphics, true, true, device);
    }
    if (status != SULFUR_STATUS_SUCCESS &&
        ((open_features.cooperative_matrix && !required.cooperative_matrix) ||
         (open_features.integer_dot_product && !required.integer_dot_product))) {
        status = sulfur_device_open_internal(context, index, &base_features, surface, graphics, true, true, device);
    }
    return status;
}

sulfur_status sulfur_device_open_scheduled(sulfur_device_context *context, size_t index,
    sulfur_compute_capabilities required, sulfur_device **device)
{
    return open_preferred_device(context, index, required, VK_NULL_HANDLE, false, device);
}

sulfur_status sulfur_device_place(sulfur_compute_capabilities features, bool compute,
    sulfur_device_place_fn place, void *user, sulfur_device **device)
{
    *device = NULL;
    sulfur_device_context *context = NULL;
    sulfur_status status = sulfur_device_init(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_status failure = SULFUR_STATUS_UNSUPPORTED;
    for (unsigned preference = 0U; preference < 2U && *device == NULL; ++preference) {
        for (size_t index = 0U; index < context->device_count; ++index) {
            const sulfur_device_information *info = &context->devices[index];
            if ((info->type == SULFUR_DEVICE_TYPE_CPU) != (preference != 0U) ||
                !sulfur_compute_features_supported(features, info->capabilities)) {
                continue;
            }
            sulfur_device *opened = NULL;
            status = sulfur_device_open_scheduled(context, index, features, &opened);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = compute && !info->queue_families[opened->queue_family].compute ?
                    SULFUR_STATUS_UNSUPPORTED : place(opened, user);
                if (status == SULFUR_STATUS_SUCCESS) {
                    *device = opened;
                    break;
                }
                (void)sulfur_device_close(opened);
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                failure = status;
            }
        }
    }
    sulfur_device_destroy(context);
    return *device != NULL ? SULFUR_STATUS_SUCCESS : failure;
}

sulfur_status sulfur_device_share(const sulfur_device *source, sulfur_device **device)
{
    *device = NULL;
    struct sulfur_logical_device *shared = source->shared;
    pthread_mutex_lock(&device_registry_mutex);
    const bool lost = atomic_load_explicit(&shared->lost, memory_order_relaxed);
    if (!lost) {
        ++shared->references;
    }
    pthread_mutex_unlock(&device_registry_mutex);
    return lost ? SULFUR_STATUS_DEVICE_LOST :
        open_device_queue_handle(source->context, (size_t)(source->info - source->context->devices), shared,
            source->queue_family, source->queue, device);
}

bool sulfur_device_shares_queue(const sulfur_device *a, const sulfur_device *b)
{
    return a == b || (a->shared != NULL && a->shared == b->shared && a->queue == b->queue);
}

uint32_t sulfur_device_graphics_queue_family(const sulfur_device *device)
{
    return device->shared->graphics ? device->shared->family : device->queue_family;
}
sulfur_status sulfur_device_reuse_graphics(sulfur_device_context *context, size_t index,
    VkSurfaceKHR surface, sulfur_device **device)
{
    const sulfur_device_information *info = &context->devices[index];
    bool prefer_compute = surface != VK_NULL_HANDLE;
    for (uint32_t i = 0U; i < info->queue_family_count; ++i) {
        const sulfur_queue_family *family = &info->queue_families[i];
        prefer_compute |= family->queue_count != 0U && family->graphics && family->compute && family->transfer;
    }
    pthread_mutex_lock(&device_registry_mutex);
    struct sulfur_logical_device *shared = find_logical_device(context->owner, context->physical_devices[index],
        info, (sulfur_compute_capabilities){0}, true, prefer_compute, surface, 0);
    pthread_mutex_unlock(&device_registry_mutex);
    *device = NULL;
    return shared != NULL ? open_device_handle(context, index, shared, device) : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_device_open_graphics(sulfur_device_context *context, size_t index,
                                          VkSurfaceKHR surface, sulfur_device **device)
{
    const sulfur_status status = open_preferred_device(context, index, (sulfur_compute_capabilities){0},
        surface, true, device);
    return status == SULFUR_STATUS_SUCCESS ? status :
        sulfur_device_open_internal(context, index, NULL, surface, true, true, true, device);
}

sulfur_status sulfur_device_close(sulfur_device *device)
{
    if (device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (device->active_buffers != 0U || device->active_allocations != 0U ||
        device->active_pipelines != 0U || device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (device->compute_query_pool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device->logical, device->compute_query_pool, NULL);
    }
    if (device->compute_fence != VK_NULL_HANDLE) {
        vkDestroyFence(device->logical, device->compute_fence, NULL);
    }
    free(device->compute_buffers);
    free(device->compute_buffer_infos);
    free(device->compute_writes);
    vkDestroyFence(device->logical, device->transfer_fence, NULL);
    vkDestroyCommandPool(device->logical, device->command_pool, NULL);
    release_logical_device(device->shared);
    sulfur_device_destroy(device->context);
    free(device);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_device_enabled_features(const sulfur_device *device,
                                              sulfur_compute_capabilities *features)
{
    if (device == NULL || features == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *features = device->enabled_features;
    return SULFUR_STATUS_SUCCESS;
}

static VkResult record_device_result(sulfur_device *device, VkResult result)
{
    if (result == VK_ERROR_DEVICE_LOST) {
        atomic_store_explicit(&device->shared->lost, true, memory_order_relaxed);
    }
    return result;
}

VkResult sulfur_device_queue_submit(sulfur_device *device, uint32_t count,
    const VkSubmitInfo *submits, VkFence fence)
{
    pthread_mutex_lock(&device->shared->queue_mutex);
    const VkResult result = record_device_result(device, vkQueueSubmit(device->queue, count, submits, fence));
    pthread_mutex_unlock(&device->shared->queue_mutex);
    return result;
}

VkResult sulfur_device_queue_present(sulfur_device *device, const VkPresentInfoKHR *present)
{
    pthread_mutex_lock(&device->shared->queue_mutex);
    const VkResult result = record_device_result(device, vkQueuePresentKHR(device->queue, present));
    pthread_mutex_unlock(&device->shared->queue_mutex);
    return result;
}

VkResult sulfur_device_queue_wait_idle(sulfur_device *device)
{
    pthread_mutex_lock(&device->shared->queue_mutex);
    const VkResult result = record_device_result(device, vkQueueWaitIdle(device->queue));
    pthread_mutex_unlock(&device->shared->queue_mutex);
    return result;
}

VkResult sulfur_device_wait_fences(sulfur_device *device, uint32_t count, const VkFence *fences,
    VkBool32 wait_all, uint64_t timeout)
{
    return record_device_result(device, vkWaitForFences(device->logical, count, fences, wait_all, timeout));
}

VkResult sulfur_device_allocate_memory(sulfur_device *device, const VkMemoryAllocateInfo *allocate,
    VkDeviceMemory *memory)
{
    *memory = VK_NULL_HANDLE;
    atomic_uint_least32_t *allocations = &device->shared->allocations;
    uint_least32_t count = atomic_load_explicit(allocations, memory_order_relaxed);
    do {
        if (count >= device->info->limits.max_memory_allocation_count) {
            return VK_ERROR_TOO_MANY_OBJECTS;
        }
    } while (!atomic_compare_exchange_weak_explicit(allocations, &count, count + 1U,
        memory_order_relaxed, memory_order_relaxed));

    VkDeviceMemory allocation = VK_NULL_HANDLE;
    const VkResult result = record_device_result(device,
        vkAllocateMemory(device->logical, allocate, NULL, &allocation));
    if (result == VK_SUCCESS) {
        *memory = allocation;
    } else {
        atomic_fetch_sub_explicit(allocations, 1U, memory_order_relaxed);
    }
    return result;
}

void sulfur_device_free_memory(sulfur_device *device, VkDeviceMemory memory)
{
    if (memory != VK_NULL_HANDLE) {
        vkFreeMemory(device->logical, memory, NULL);
        atomic_fetch_sub_explicit(&device->shared->allocations, 1U, memory_order_relaxed);
    }
}
