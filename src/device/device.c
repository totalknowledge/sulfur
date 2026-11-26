#include "device_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static bool sulfur_extension_available(VkPhysicalDevice device, const char *required_extension)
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

static void sulfur_fill_queue_families(VkPhysicalDevice physical_device, sulfur_device_info *info)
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

static void sulfur_fill_memory(VkPhysicalDevice physical_device, sulfur_device_info *info)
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

static sulfur_status sulfur_fill_device(VkPhysicalDevice physical_device, sulfur_device_info *info)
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

    VkPhysicalDeviceIDProperties id_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 properties2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &id_properties,
    };
    vkGetPhysicalDeviceProperties2(physical_device, &properties2);
    memcpy(info->uuid, id_properties.deviceUUID, SULFUR_DEVICE_UUID_SIZE);

    if (sulfur_extension_available(physical_device, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)) {
        VkPhysicalDeviceDriverProperties driver_properties = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
        };
        VkPhysicalDeviceProperties2 driver_properties2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &driver_properties,
        };
        vkGetPhysicalDeviceProperties2(physical_device, &driver_properties2);
        sulfur_copy_string(info->driver_name, sizeof(info->driver_name), driver_properties.driverName);
        sulfur_copy_string(info->driver_info, sizeof(info->driver_info), driver_properties.driverInfo);
    }

    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(physical_device, &features);

    VkPhysicalDeviceVulkan11Features vulkan11_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features vulkan12_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    };
    vulkan11_features.pNext = &vulkan12_features;
    VkPhysicalDeviceFeatures2 features2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &vulkan11_features,
    };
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

    VkPhysicalDeviceSubgroupProperties subgroup = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 subgroup_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &subgroup,
    };
    vkGetPhysicalDeviceProperties2(physical_device, &subgroup_properties);
    info->capabilities.subgroup_arithmetic =
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) != 0U;
    info->capabilities.subgroup_ballot = (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) != 0U;
    info->capabilities.subgroup_vote = (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_VOTE_BIT) != 0U;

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

sulfur_status sulfur_device_init(sulfur_device_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;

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
    const VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &application_info,
    };

    sulfur_device_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->references = 1U;

    VkResult result = vkCreateInstance(&instance_info, NULL, &created->instance);
    if (result == VK_ERROR_INCOMPATIBLE_DRIVER || result == VK_ERROR_INITIALIZATION_FAILED) {
        free(created);
        return SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION;
    }
    if (result != VK_SUCCESS) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }

    uint32_t count = 0U;
    result = vkEnumeratePhysicalDevices(created->instance, &count, NULL);
    if (result == VK_ERROR_INITIALIZATION_FAILED) {
        vkDestroyInstance(created->instance, NULL);
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (result != VK_SUCCESS) {
        vkDestroyInstance(created->instance, NULL);
        free(created);
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    if (count == 0U) {
        vkDestroyInstance(created->instance, NULL);
        free(created);
        return SULFUR_STATUS_NO_PHYSICAL_DEVICES;
    }

    created->physical_devices = calloc(count, sizeof(*created->physical_devices));
    created->devices = calloc(count, sizeof(*created->devices));
    if (created->physical_devices == NULL || created->devices == NULL) {
        free(created->physical_devices);
        free(created->devices);
        vkDestroyInstance(created->instance, NULL);
        free(created);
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
        if (sulfur_fill_device(created->physical_devices[i], &created->devices[i]) != SULFUR_STATUS_SUCCESS) {
            sulfur_device_destroy(created);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }

    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_device_count(const sulfur_device_context *context, size_t *count)
{
    if (context == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = context->device_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_device_get(const sulfur_device_context *context, size_t index, sulfur_device_info *info)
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

    if (--context->references != 0U) {
        return;
    }
    free(context->physical_devices);
    free(context->devices);
    if (context->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(context->instance, NULL);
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

sulfur_status sulfur_device_open(sulfur_device_context *context, size_t index,
                                 const sulfur_compute_capabilities *requested_features,
                                 sulfur_device **device)
{
    if (context == NULL || device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = NULL;
    if (index >= context->device_count) {
        return SULFUR_STATUS_INVALID_DEVICE_INDEX;
    }

    const sulfur_device_info *info = &context->devices[index];
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0U; i < info->queue_family_count; ++i) {
        if (info->queue_families[i].queue_count > 0U && info->queue_families[i].transfer) {
            family = i;
            if (info->queue_families[i].compute) {
                break;
            }
        }
    }
    if (family == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_compute_capabilities enabled = {
        .integer_32 = true,
        .float_32 = true,
        .storage_buffer_float_32 = true,
    };
    VkPhysicalDeviceFeatures features = {0};
    VkPhysicalDeviceVulkan11Features features11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    };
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
            (requested_features->subgroup_vote && !info->capabilities.subgroup_vote)) {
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
    }
    if ((features12.shaderInt8 || features12.shaderFloat16 ||
         features12.storageBuffer8BitAccess || features12.shaderBufferInt64Atomics) &&
        (info->vulkan_api_major < 1U ||
         (info->vulkan_api_major == 1U && info->vulkan_api_minor < 2U))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (features11.storageBuffer16BitAccess && info->vulkan_api_major == 1U &&
        info->vulkan_api_minor < 1U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool use_features12 = features12.shaderInt8 || features12.shaderFloat16 ||
                                features12.storageBuffer8BitAccess ||
                                features12.shaderBufferInt64Atomics;
    features11.pNext = use_features12 ? &features12 : NULL;
    const void *feature_chain = NULL;
    if (features11.storageBuffer16BitAccess) {
        feature_chain = &features11;
    } else if (use_features12) {
        feature_chain = &features12;
    }

    sulfur_device *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->physical = context->physical_devices[index];
    created->info = info;
    created->queue_family = family;
    created->enabled_features = enabled;
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family,
        .queueCount = 1U,
        .pQueuePriorities = &priority,
    };
    const VkDeviceCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = feature_chain,
        .queueCreateInfoCount = 1U,
        .pQueueCreateInfos = &queue_info,
        .pEnabledFeatures = &features,
    };
    VkResult result = vkCreateDevice(created->physical, &create_info, NULL, &created->logical);
    if (result != VK_SUCCESS) {
        free(created);
        return sulfur_vk_status(result);
    }
    vkGetDeviceQueue(created->logical, family, 0U, &created->queue);
    vkGetPhysicalDeviceMemoryProperties(created->physical, &created->memory_properties);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(created->physical, &properties);
    created->non_coherent_atom_size = properties.limits.nonCoherentAtomSize;

    const VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = family,
    };
    result = vkCreateCommandPool(created->logical, &pool_info, NULL, &created->command_pool);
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
        vkDestroyDevice(created->logical, NULL);
        free(created);
        return sulfur_vk_status(result);
    }
    ++context->references;
    *device = created;
    return SULFUR_STATUS_SUCCESS;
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
    vkDestroyDevice(device->logical, NULL);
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

const char *sulfur_status_string(sulfur_status status)
{
    switch (status) {
    case SULFUR_STATUS_SUCCESS:
        return "Success";
    case SULFUR_STATUS_INVALID_ARGUMENT:
        return "Invalid argument";
    case SULFUR_STATUS_INVALID_DEVICE_INDEX:
        return "Invalid device index";
    case SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION:
        return "No Vulkan implementation";
    case SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION:
        return "Unsupported Vulkan API version";
    case SULFUR_STATUS_NO_PHYSICAL_DEVICES:
        return "No physical Vulkan devices";
    case SULFUR_STATUS_ENUMERATION_FAILED:
        return "Vulkan device enumeration failed";
    case SULFUR_STATUS_INITIALIZATION_FAILED:
        return "Vulkan initialization failed";
    case SULFUR_STATUS_ALLOCATION_FAILED:
        return "Memory allocation failed";
    case SULFUR_STATUS_UNSUPPORTED:
        return "Unsupported capability or memory property";
    case SULFUR_STATUS_RESOURCE_BUSY:
        return "Resource is in use";
    case SULFUR_STATUS_INVALID_RANGE:
        return "Invalid buffer range";
    case SULFUR_STATUS_DEVICE_LOST:
        return "Vulkan device lost";
    case SULFUR_STATUS_TRANSFER_FAILED:
        return "Transfer failed";
    case SULFUR_STATUS_INVALID_PROGRAM:
        return "Invalid computational program";
    case SULFUR_STATUS_COMPUTE_FAILED:
        return "Compute execution failed";
    default:
        return "Unknown status";
    }
}
