#define _POSIX_C_SOURCE 200809L
#include "benchmarks/raw_vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

struct raw_vk_context {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
    VkCommandPool command_pool;
    VkCommandBuffer cmd;
    VkFence fence;
    VkQueryPool query_pool;
    float timestamp_period;
    raw_vk_device_info info;
    VkPhysicalDeviceMemoryProperties mem_props;
    VkBuffer staging_buf;
    VkDeviceMemory staging_mem;
    void *staging_mapped;
    uint64_t staging_size;
};

struct raw_vk_buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *mapped;
    uint64_t size;
    bool host_visible;
};

struct raw_vk_pipeline {
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkShaderModule shader;
    VkPipeline pipeline;
    VkDescriptorPool *desc_pools;
    uint32_t pool_count;
    VkDescriptorSet *desc_sets;
    uint32_t desc_cap;
    uint32_t desc_used;
    uint32_t binding_count;
    uint32_t push_constant_size;
};

static double raw_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1.0e-9;
}

static bool create_instance(VkInstance *out)
{
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "sulfur_benchmark_raw_vulkan",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = VK_API_VERSION_1_0,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    return vkCreateInstance(&info, NULL, out) == VK_SUCCESS;
}

static void fill_device_info(VkPhysicalDevice pd, uint32_t idx, raw_vk_device_info *info)
{
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceFeatures feats;
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceProperties(pd, &props);
    vkGetPhysicalDeviceFeatures(pd, &feats);
    vkGetPhysicalDeviceMemoryProperties(pd, &mem);
    memset(info, 0, sizeof(*info));
    info->index = idx;
    (void)snprintf(info->name, sizeof(info->name), "%s", props.deviceName);
    info->device_type = (uint32_t)props.deviceType;
    info->supports_fp64 = feats.shaderFloat64 == VK_TRUE;
    info->supports_int64 = feats.shaderInt64 == VK_TRUE;
    info->supports_timestamps = props.limits.timestampComputeAndGraphics == VK_TRUE &&
                                props.limits.timestampPeriod > 0.0f;
    info->max_storage_range = props.limits.maxStorageBufferRange;
    info->max_workgroups[0] = props.limits.maxComputeWorkGroupCount[0];
    info->max_workgroups[1] = props.limits.maxComputeWorkGroupCount[1];
    info->max_workgroups[2] = props.limits.maxComputeWorkGroupCount[2];
    for (uint32_t i = 0U; i < mem.memoryHeapCount; ++i) {
        if ((mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U) {
            info->device_local_bytes += mem.memoryHeaps[i].size;
        }
    }
}

uint32_t raw_vk_enumerate_devices(raw_vk_device_info *out, uint32_t max_devices)
{
    VkInstance instance = VK_NULL_HANDLE;
    if (!create_instance(&instance)) {
        return 0U;
    }
    uint32_t count = 0U;
    if (vkEnumeratePhysicalDevices(instance, &count, NULL) != VK_SUCCESS || count == 0U) {
        vkDestroyInstance(instance, NULL);
        return 0U;
    }
    VkPhysicalDevice *pds = calloc(count, sizeof(*pds));
    if (pds == NULL) {
        vkDestroyInstance(instance, NULL);
        return 0U;
    }
    if (vkEnumeratePhysicalDevices(instance, &count, pds) != VK_SUCCESS) {
        free(pds);
        vkDestroyInstance(instance, NULL);
        return 0U;
    }
    const uint32_t limit = count < max_devices ? count : max_devices;
    for (uint32_t i = 0U; i < limit; ++i) {
        if (out != NULL) {
            fill_device_info(pds[i], i, &out[i]);
        }
    }
    free(pds);
    vkDestroyInstance(instance, NULL);
    return count;
}

int32_t raw_vk_default_gpu_index(void)
{
    raw_vk_device_info infos[16];
    const uint32_t count = raw_vk_enumerate_devices(infos, 16U);
    if (count == 0U) {
        return -1;
    }
    for (uint32_t i = 0U; i < count && i < 16U; ++i) {
        if (infos[i].device_type == (uint32_t)VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            return (int32_t)i;
        }
    }
    for (uint32_t i = 0U; i < count && i < 16U; ++i) {
        if (infos[i].device_type == (uint32_t)VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            return (int32_t)i;
        }
    }
    return 0;
}

static uint32_t find_memory_type(const VkPhysicalDeviceMemoryProperties *props, uint32_t bits,
                                 VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred)
{
    uint32_t fallback = UINT32_MAX;
    for (uint32_t i = 0U; i < props->memoryTypeCount; ++i) {
        if ((bits & (1U << i)) == 0U) {
            continue;
        }
        const VkMemoryPropertyFlags flags = props->memoryTypes[i].propertyFlags;
        if ((flags & (required | preferred)) == (required | preferred)) {
            return i;
        }
        if ((flags & required) == required && fallback == UINT32_MAX) {
            fallback = i;
        }
    }
    return fallback;
}

bool raw_vk_create(int32_t gpu_index, bool require_fp64, raw_vk_context **out,
                   raw_vk_device_info *info_out, char *err, size_t err_size)
{
    return raw_vk_create_features(gpu_index, require_fp64, false, out, info_out, err, err_size);
}

bool raw_vk_create_features(int32_t gpu_index, bool require_fp64, bool require_int64,
                            raw_vk_context **out, raw_vk_device_info *info_out,
                            char *err, size_t err_size)
{
    if (out == NULL) {
        return false;
    }
    *out = NULL;
    raw_vk_context *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        if (err != NULL) {
            snprintf(err, err_size, "host allocation failed");
        }
        return false;
    }
    if (!create_instance(&ctx->instance)) {
        if (err != NULL) {
            snprintf(err, err_size, "vkCreateInstance failed");
        }
        free(ctx);
        return false;
    }
    uint32_t count = 0U;
    if (vkEnumeratePhysicalDevices(ctx->instance, &count, NULL) != VK_SUCCESS || count == 0U) {
        if (err != NULL) {
            snprintf(err, err_size, "no Vulkan physical devices found");
        }
        raw_vk_destroy(ctx);
        return false;
    }
    VkPhysicalDevice *pds = calloc(count, sizeof(*pds));
    if (pds == NULL || vkEnumeratePhysicalDevices(ctx->instance, &count, pds) != VK_SUCCESS) {
        free(pds);
        raw_vk_destroy(ctx);
        return false;
    }
    uint32_t chosen = 0U;
    if (gpu_index >= 0) {
        if ((uint32_t)gpu_index >= count) {
            if (err != NULL) {
                snprintf(err, err_size, "GPU index %d out of range (%u devices)", gpu_index, count);
            }
            free(pds);
            raw_vk_destroy(ctx);
            return false;
        }
        chosen = (uint32_t)gpu_index;
    } else {
        const int32_t def = raw_vk_default_gpu_index();
        chosen = def >= 0 ? (uint32_t)def : 0U;
    }
    ctx->physical_device = pds[chosen];
    free(pds);

    fill_device_info(ctx->physical_device, chosen, &ctx->info);
    vkGetPhysicalDeviceMemoryProperties(ctx->physical_device, &ctx->mem_props);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(ctx->physical_device, &props);
    ctx->timestamp_period = props.limits.timestampPeriod;

    if (require_fp64 && !ctx->info.supports_fp64) {
        if (err != NULL) {
            snprintf(err, err_size, "GPU %u (%s) lacks shaderFloat64", chosen, ctx->info.name);
        }
        raw_vk_destroy(ctx);
        return false;
    }
    if (require_int64 && !ctx->info.supports_int64) {
        if (err != NULL) {
            snprintf(err, err_size, "GPU %u (%s) lacks shaderInt64", chosen, ctx->info.name);
        }
        raw_vk_destroy(ctx);
        return false;
    }

    uint32_t qcount = 0U;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->physical_device, &qcount, NULL);
    VkQueueFamilyProperties *qprops = calloc(qcount == 0U ? 1U : qcount, sizeof(*qprops));
    if (qprops == NULL) {
        raw_vk_destroy(ctx);
        return false;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->physical_device, &qcount, qprops);
    ctx->queue_family = UINT32_MAX;
    for (uint32_t i = 0U; i < qcount; ++i) {
        if ((qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0U) {
            ctx->queue_family = i;
            if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0U) {
                break;
            }
        }
    }
    if (ctx->queue_family == UINT32_MAX) {
        if (err != NULL) {
            snprintf(err, err_size, "no compute queue family");
        }
        free(qprops);
        raw_vk_destroy(ctx);
        return false;
    }
    if (qprops[ctx->queue_family].timestampValidBits == 0U) {
        ctx->info.supports_timestamps = false;
    }
    free(qprops);

    const float prio = 1.0f;
    const VkDeviceQueueCreateInfo qinfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = ctx->queue_family,
        .queueCount = 1U,
        .pQueuePriorities = &prio,
    };
    const VkPhysicalDeviceFeatures enabled = {
        .shaderFloat64 = require_fp64 ? VK_TRUE : VK_FALSE,
        .shaderInt64 = require_int64 ? VK_TRUE : VK_FALSE,
    };
    const VkDeviceCreateInfo dinfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1U,
        .pQueueCreateInfos = &qinfo,
        .pEnabledFeatures = &enabled,
    };
    if (vkCreateDevice(ctx->physical_device, &dinfo, NULL, &ctx->device) != VK_SUCCESS) {
        if (err != NULL) {
            snprintf(err, err_size, "vkCreateDevice failed");
        }
        raw_vk_destroy(ctx);
        return false;
    }
    vkGetDeviceQueue(ctx->device, ctx->queue_family, 0U, &ctx->queue);

    const VkCommandPoolCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = ctx->queue_family,
    };
    if (vkCreateCommandPool(ctx->device, &pinfo, NULL, &ctx->command_pool) != VK_SUCCESS) {
        raw_vk_destroy(ctx);
        return false;
    }
    const VkCommandBufferAllocateInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1U,
    };
    if (vkAllocateCommandBuffers(ctx->device, &cinfo, &ctx->cmd) != VK_SUCCESS) {
        raw_vk_destroy(ctx);
        return false;
    }
    const VkFenceCreateInfo finfo = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(ctx->device, &finfo, NULL, &ctx->fence) != VK_SUCCESS) {
        raw_vk_destroy(ctx);
        return false;
    }
    if (ctx->info.supports_timestamps) {
        const VkQueryPoolCreateInfo qp = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = 2U,
        };
        if (vkCreateQueryPool(ctx->device, &qp, NULL, &ctx->query_pool) != VK_SUCCESS) {
            ctx->info.supports_timestamps = false;
        }
    }
    if (info_out != NULL) {
        *info_out = ctx->info;
    }
    *out = ctx;
    return true;
}

void raw_vk_destroy(raw_vk_context *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(ctx->device);
        if (ctx->staging_mapped != NULL) {
            vkUnmapMemory(ctx->device, ctx->staging_mem);
        }
        if (ctx->staging_buf != VK_NULL_HANDLE) {
            vkDestroyBuffer(ctx->device, ctx->staging_buf, NULL);
        }
        if (ctx->staging_mem != VK_NULL_HANDLE) {
            vkFreeMemory(ctx->device, ctx->staging_mem, NULL);
        }
        if (ctx->query_pool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(ctx->device, ctx->query_pool, NULL);
        }
        if (ctx->fence != VK_NULL_HANDLE) {
            vkDestroyFence(ctx->device, ctx->fence, NULL);
        }
        if (ctx->command_pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(ctx->device, ctx->command_pool, NULL);
        }
        vkDestroyDevice(ctx->device, NULL);
    }
    if (ctx->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(ctx->instance, NULL);
    }
    free(ctx);
}

const raw_vk_device_info *raw_vk_info(const raw_vk_context *ctx)
{
    return ctx != NULL ? &ctx->info : NULL;
}

static bool ensure_staging(raw_vk_context *ctx, uint64_t size)
{
    if (ctx->staging_size >= size && ctx->staging_buf != VK_NULL_HANDLE) {
        return true;
    }
    if (ctx->staging_mapped != NULL) {
        vkUnmapMemory(ctx->device, ctx->staging_mem);
        ctx->staging_mapped = NULL;
    }
    if (ctx->staging_buf != VK_NULL_HANDLE) {
        vkDestroyBuffer(ctx->device, ctx->staging_buf, NULL);
        ctx->staging_buf = VK_NULL_HANDLE;
    }
    if (ctx->staging_mem != VK_NULL_HANDLE) {
        vkFreeMemory(ctx->device, ctx->staging_mem, NULL);
        ctx->staging_mem = VK_NULL_HANDLE;
    }
    ctx->staging_size = 0U;

    const VkBufferCreateInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &binfo, NULL, &ctx->staging_buf) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, ctx->staging_buf, &req);
    const uint32_t mt = find_memory_type(&ctx->mem_props, req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (mt == UINT32_MAX) {
        return false;
    }
    const VkMemoryAllocateInfo ainfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    if (vkAllocateMemory(ctx->device, &ainfo, NULL, &ctx->staging_mem) != VK_SUCCESS ||
        vkBindBufferMemory(ctx->device, ctx->staging_buf, ctx->staging_mem, 0U) != VK_SUCCESS ||
        vkMapMemory(ctx->device, ctx->staging_mem, 0U, size, 0U, &ctx->staging_mapped) != VK_SUCCESS) {
        return false;
    }
    ctx->staging_size = size;
    return true;
}

bool raw_vk_buffer_create(raw_vk_context *ctx, uint64_t size, bool device_local,
                          raw_vk_buffer **out)
{
    if (ctx == NULL || out == NULL || size == 0U) {
        return false;
    }
    *out = NULL;
    raw_vk_buffer *buf = calloc(1U, sizeof(*buf));
    if (buf == NULL) {
        return false;
    }
    buf->size = size;
    const VkBufferCreateInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &binfo, NULL, &buf->buffer) != VK_SUCCESS) {
        free(buf);
        return false;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, buf->buffer, &req);
    uint32_t mt = UINT32_MAX;
    if (device_local) {
        mt = find_memory_type(&ctx->mem_props, req.memoryTypeBits,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0U);
    }
    if (mt == UINT32_MAX) {
        mt = find_memory_type(&ctx->mem_props, req.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0U);
    }
    if (mt == UINT32_MAX) {
        raw_vk_buffer_destroy(ctx, buf);
        return false;
    }
    const VkMemoryAllocateInfo ainfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mt,
    };
    if (vkAllocateMemory(ctx->device, &ainfo, NULL, &buf->memory) != VK_SUCCESS ||
        vkBindBufferMemory(ctx->device, buf->buffer, buf->memory, 0U) != VK_SUCCESS) {
        raw_vk_buffer_destroy(ctx, buf);
        return false;
    }
    const VkMemoryPropertyFlags flags = ctx->mem_props.memoryTypes[mt].propertyFlags;
    buf->host_visible = (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0U &&
                        (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0U;
    if (buf->host_visible) {
        if (vkMapMemory(ctx->device, buf->memory, 0U, size, 0U, &buf->mapped) != VK_SUCCESS) {
            raw_vk_buffer_destroy(ctx, buf);
            return false;
        }
    }
    *out = buf;
    return true;
}

void raw_vk_buffer_destroy(raw_vk_context *ctx, raw_vk_buffer *buf)
{
    if (ctx == NULL || buf == NULL) {
        return;
    }
    if (buf->mapped != NULL) {
        vkUnmapMemory(ctx->device, buf->memory);
    }
    if (buf->buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(ctx->device, buf->buffer, NULL);
    }
    if (buf->memory != VK_NULL_HANDLE) {
        vkFreeMemory(ctx->device, buf->memory, NULL);
    }
    free(buf);
}

static bool submit_copy(raw_vk_context *ctx, VkBuffer src, VkBuffer dst, uint64_t size)
{
    const VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkResetCommandBuffer(ctx->cmd, 0U) != VK_SUCCESS ||
        vkBeginCommandBuffer(ctx->cmd, &binfo) != VK_SUCCESS) {
        return false;
    }
    const VkBufferCopy region = {.srcOffset = 0U, .dstOffset = 0U, .size = size};
    vkCmdCopyBuffer(ctx->cmd, src, dst, 1U, &region);
    if (vkEndCommandBuffer(ctx->cmd) != VK_SUCCESS) {
        return false;
    }
    vkResetFences(ctx->device, 1U, &ctx->fence);
    const VkSubmitInfo sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U,
        .pCommandBuffers = &ctx->cmd,
    };
    return vkQueueSubmit(ctx->queue, 1U, &sinfo, ctx->fence) == VK_SUCCESS &&
           vkWaitForFences(ctx->device, 1U, &ctx->fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
}

bool raw_vk_upload(raw_vk_context *ctx, raw_vk_buffer *dst, const void *src, uint64_t size,
                   double *elapsed_s)
{
    if (ctx == NULL || dst == NULL || src == NULL || size > dst->size) {
        return false;
    }
    if (!dst->host_visible && !ensure_staging(ctx, size)) {
        return false;
    }
    const double t0 = raw_now();
    bool ok = true;
    if (dst->host_visible) {
        memcpy(dst->mapped, src, (size_t)size);
    } else {
        memcpy(ctx->staging_mapped, src, (size_t)size);
        ok = submit_copy(ctx, ctx->staging_buf, dst->buffer, size);
    }
    if (elapsed_s != NULL) {
        *elapsed_s += raw_now() - t0;
    }
    return ok;
}

bool raw_vk_readback(raw_vk_context *ctx, raw_vk_buffer *src, void *dst, uint64_t size,
                     double *elapsed_s)
{
    if (ctx == NULL || src == NULL || dst == NULL || size > src->size) {
        return false;
    }
    if (!src->host_visible && !ensure_staging(ctx, size)) {
        return false;
    }
    const double t0 = raw_now();
    bool ok = true;
    if (src->host_visible) {
        memcpy(dst, src->mapped, (size_t)size);
    } else {
        ok = submit_copy(ctx, src->buffer, ctx->staging_buf, size);
        if (ok) {
            memcpy(dst, ctx->staging_mapped, (size_t)size);
        }
    }
    if (elapsed_s != NULL) {
        *elapsed_s += raw_now() - t0;
    }
    return ok;
}

static bool raw_vk_pipeline_grow_sets(raw_vk_context *ctx, raw_vk_pipeline *pipe, uint32_t add)
{
    const VkDescriptorPoolSize psize = {
        .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = pipe->binding_count * add,
    };
    const VkDescriptorPoolCreateInfo dpinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = add,
        .poolSizeCount = 1U,
        .pPoolSizes = &psize,
    };
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(ctx->device, &dpinfo, NULL, &pool) != VK_SUCCESS) {
        return false;
    }
    VkDescriptorPool *new_pools = realloc(pipe->desc_pools,
                                          (size_t)(pipe->pool_count + 1U) * sizeof(*new_pools));
    VkDescriptorSet *new_sets = realloc(pipe->desc_sets,
                                        (size_t)(pipe->desc_cap + add) * sizeof(*new_sets));
    VkDescriptorSetLayout *layouts = malloc((size_t)add * sizeof(*layouts));
    if (new_pools == NULL || new_sets == NULL || layouts == NULL) {
        free(layouts);
        if (new_pools != NULL) pipe->desc_pools = new_pools;
        if (new_sets != NULL) pipe->desc_sets = new_sets;
        vkDestroyDescriptorPool(ctx->device, pool, NULL);
        return false;
    }
    pipe->desc_pools = new_pools;
    pipe->desc_sets = new_sets;
    pipe->desc_pools[pipe->pool_count++] = pool;
    for (uint32_t i = 0U; i < add; ++i) {
        layouts[i] = pipe->set_layout;
    }
    const VkDescriptorSetAllocateInfo dainfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool,
        .descriptorSetCount = add,
        .pSetLayouts = layouts,
    };
    const VkResult res = vkAllocateDescriptorSets(ctx->device, &dainfo,
                                                  &pipe->desc_sets[pipe->desc_cap]);
    free(layouts);
    if (res != VK_SUCCESS) {
        return false;
    }
    pipe->desc_cap += add;
    return true;
}

bool raw_vk_pipeline_create(raw_vk_context *ctx, const void *spirv, size_t spirv_size,
                            uint32_t binding_count, uint32_t push_constant_size,
                            raw_vk_pipeline **out)
{
    if (ctx == NULL || spirv == NULL || spirv_size == 0U || (spirv_size % 4U) != 0U ||
        binding_count == 0U || out == NULL) {
        return false;
    }
    *out = NULL;
    raw_vk_pipeline *pipe = calloc(1U, sizeof(*pipe));
    if (pipe == NULL) {
        return false;
    }
    pipe->binding_count = binding_count;
    pipe->push_constant_size = push_constant_size;

    VkDescriptorSetLayoutBinding *bindings = calloc(binding_count, sizeof(*bindings));
    if (bindings == NULL) {
        free(pipe);
        return false;
    }
    for (uint32_t i = 0U; i < binding_count; ++i) {
        bindings[i] = (VkDescriptorSetLayoutBinding){
            .binding = i,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1U,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        };
    }
    const VkDescriptorSetLayoutCreateInfo dlinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = binding_count,
        .pBindings = bindings,
    };
    const bool dl_ok = vkCreateDescriptorSetLayout(ctx->device, &dlinfo, NULL, &pipe->set_layout) ==
                       VK_SUCCESS;
    free(bindings);
    if (!dl_ok) {
        raw_vk_pipeline_destroy(ctx, pipe);
        return false;
    }

    const VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0U,
        .size = push_constant_size,
    };
    const VkPipelineLayoutCreateInfo plinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1U,
        .pSetLayouts = &pipe->set_layout,
        .pushConstantRangeCount = push_constant_size > 0U ? 1U : 0U,
        .pPushConstantRanges = push_constant_size > 0U ? &pcr : NULL,
    };
    if (vkCreatePipelineLayout(ctx->device, &plinfo, NULL, &pipe->layout) != VK_SUCCESS) {
        raw_vk_pipeline_destroy(ctx, pipe);
        return false;
    }

    const VkShaderModuleCreateInfo sminfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = spirv_size,
        .pCode = (const uint32_t *)spirv,
    };
    if (vkCreateShaderModule(ctx->device, &sminfo, NULL, &pipe->shader) != VK_SUCCESS) {
        raw_vk_pipeline_destroy(ctx, pipe);
        return false;
    }

    const VkComputePipelineCreateInfo cpinfo = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = pipe->shader,
            .pName = "main",
        },
        .layout = pipe->layout,
    };
    if (vkCreateComputePipelines(ctx->device, VK_NULL_HANDLE, 1U, &cpinfo, NULL, &pipe->pipeline) !=
        VK_SUCCESS) {
        raw_vk_pipeline_destroy(ctx, pipe);
        return false;
    }

    if (!raw_vk_pipeline_grow_sets(ctx, pipe, 128U)) {
        raw_vk_pipeline_destroy(ctx, pipe);
        return false;
    }
    *out = pipe;
    return true;
}

void raw_vk_pipeline_destroy(raw_vk_context *ctx, raw_vk_pipeline *pipe)
{
    if (ctx == NULL || pipe == NULL) {
        return;
    }
    for (uint32_t i = 0U; i < pipe->pool_count; ++i) {
        if (pipe->desc_pools[i] != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(ctx->device, pipe->desc_pools[i], NULL);
        }
    }
    free(pipe->desc_pools);
    free(pipe->desc_sets);
    if (pipe->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(ctx->device, pipe->pipeline, NULL);
    }
    if (pipe->shader != VK_NULL_HANDLE) {
        vkDestroyShaderModule(ctx->device, pipe->shader, NULL);
    }
    if (pipe->layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(ctx->device, pipe->layout, NULL);
    }
    if (pipe->set_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(ctx->device, pipe->set_layout, NULL);
    }
    free(pipe);
}

bool raw_vk_execute_steps(raw_vk_context *ctx, const raw_vk_dispatch_step *steps,
                          uint32_t step_count, double *host_s, double *device_s)
{
    if (ctx == NULL || steps == NULL || step_count == 0U) {
        return false;
    }
    const double t0 = raw_now();
    for (uint32_t s = 0U; s < step_count; ++s) {
        if (steps[s].pipeline == NULL || steps[s].buffer_count != steps[s].pipeline->binding_count ||
            steps[s].buffer_count > 8U) {
            return false;
        }
        steps[s].pipeline->desc_used = 0U;
    }
    VkDescriptorSet *bound_sets = malloc((size_t)step_count * sizeof(*bound_sets));
    if (bound_sets == NULL) {
        return false;
    }
    for (uint32_t s = 0U; s < step_count; ++s) {
        const raw_vk_dispatch_step *step = &steps[s];
        raw_vk_pipeline *pipe = step->pipeline;
        if (pipe->desc_used >= pipe->desc_cap && !raw_vk_pipeline_grow_sets(ctx, pipe, 128U)) {
            free(bound_sets);
            return false;
        }
        VkDescriptorSet dset = pipe->desc_sets[pipe->desc_used++];
        bound_sets[s] = dset;
        VkDescriptorBufferInfo b_infos[8];
        VkWriteDescriptorSet writes[8];
        for (uint32_t i = 0U; i < step->buffer_count; ++i) {
            b_infos[i] = (VkDescriptorBufferInfo){
                .buffer = step->buffers[i]->buffer,
                .offset = 0U,
                .range = step->buffers[i]->size,
            };
            writes[i] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = dset,
                .dstBinding = i,
                .descriptorCount = 1U,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &b_infos[i],
            };
        }
        vkUpdateDescriptorSets(ctx->device, step->buffer_count, writes, 0U, NULL);
    }

    const VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkResetCommandBuffer(ctx->cmd, 0U) != VK_SUCCESS ||
        vkBeginCommandBuffer(ctx->cmd, &binfo) != VK_SUCCESS) {
        free(bound_sets);
        return false;
    }
    if (ctx->query_pool != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(ctx->cmd, ctx->query_pool, 0U, 2U);
        vkCmdWriteTimestamp(ctx->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ctx->query_pool, 0U);
    }
    const VkMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
    };
    for (uint32_t s = 0U; s < step_count; ++s) {
        const raw_vk_dispatch_step *step = &steps[s];
        raw_vk_pipeline *pipe = step->pipeline;
        if (s > 0U) {
            vkCmdPipelineBarrier(ctx->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0U,
                                 1U, &barrier, 0U, NULL, 0U, NULL);
        }
        vkCmdBindPipeline(ctx->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe->pipeline);
        vkCmdBindDescriptorSets(ctx->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe->layout,
                                0U, 1U, &bound_sets[s], 0U, NULL);
        if (step->push_constant_size > 0U && step->push_constants != NULL) {
            vkCmdPushConstants(ctx->cmd, pipe->layout, VK_SHADER_STAGE_COMPUTE_BIT,
                               0U, step->push_constant_size, step->push_constants);
        }
        vkCmdDispatch(ctx->cmd, step->workgroups[0], step->workgroups[1], step->workgroups[2]);
    }
    if (ctx->query_pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(ctx->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ctx->query_pool, 1U);
    }
    free(bound_sets);
    if (vkEndCommandBuffer(ctx->cmd) != VK_SUCCESS) {
        return false;
    }
    vkResetFences(ctx->device, 1U, &ctx->fence);
    const VkSubmitInfo sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U,
        .pCommandBuffers = &ctx->cmd,
    };
    if (vkQueueSubmit(ctx->queue, 1U, &sinfo, ctx->fence) != VK_SUCCESS ||
        vkWaitForFences(ctx->device, 1U, &ctx->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        return false;
    }
    if (host_s != NULL) {
        *host_s += raw_now() - t0;
    }
    if (device_s != NULL && ctx->query_pool != VK_NULL_HANDLE) {
        uint64_t ts[2] = {0, 0};
        if (vkGetQueryPoolResults(ctx->device, ctx->query_pool, 0U, 2U, sizeof(ts), ts,
                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT |
                                  VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS && ts[1] >= ts[0]) {
            *device_s += (double)(ts[1] - ts[0]) * (double)ctx->timestamp_period * 1.0e-9;
        }
    }
    return true;
}
