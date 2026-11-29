#ifndef SULFUR_CURVES_ONLY
#include "device/device_internal.h"
#include "math/math_internal.h"
#include "memory/memory_internal.h"
#include "scheduler/scheduler_internal.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/geometry/ray_query_fp32.inc"
#include "src/math/geometry/ray_triangle_fp32.inc"
#include "src/math/geometry/ray_triangle_fp64.inc"

typedef struct ray_gpu_f32 {
    float origin[4];
    float direction[4];
} ray_gpu_f32;

typedef struct ray_gpu_f64 {
    double origin[4];
    double direction[4];
} ray_gpu_f64;

typedef struct tri_gpu_f32 {
    float v0[4];
    float e1[4];
    float e2[4];
} tri_gpu_f32;

typedef struct tri_gpu_f64 {
    double v0[4];
    double e1[4];
    double e2[4];
} tri_gpu_f64;

typedef struct hit_gpu_f32 {
    float t;
    float u;
    float v;
    float pad;
    uint32_t hit_count;
    uint32_t closest_triangle;
    uint32_t pad2;
    uint32_t pad3;
} hit_gpu_f32;

typedef struct hit_gpu_f64 {
    double t;
    double u;
    double v;
    double pad;
    uint32_t hit_count;
    uint32_t closest_triangle;
    uint32_t pad2;
    uint32_t pad3;
} hit_gpu_f64;

typedef struct ray_tri_push {
    uint32_t ray_count;
    uint32_t tri_count;
    uint32_t pad0;
    uint32_t pad1;
} ray_tri_push;

typedef struct rq_vk_buf {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize size;
    VkDeviceSize allocated_size;
    VkDeviceAddress address;
    void *mapped;
    bool host_coherent;
} rq_vk_buf;

typedef struct sulfur_ray_query_state {
    sulfur_device *device;
    size_t device_index;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pipe_layout;
    VkPipeline pipeline;
    VkDescriptorPool dpool;
    VkDescriptorSet dset;
    VkCommandBuffer cmd;
    VkFence fence;
    VkQueryPool query_pool;
    float timestamp_period;
    uint32_t scratch_align;
    PFN_vkGetAccelerationStructureBuildSizesKHR fn_get_build_sizes;
    PFN_vkCreateAccelerationStructureKHR fn_create_as;
    PFN_vkDestroyAccelerationStructureKHR fn_destroy_as;
    PFN_vkCmdBuildAccelerationStructuresKHR fn_cmd_build_as;
    PFN_vkGetAccelerationStructureDeviceAddressKHR fn_get_as_address;
    rq_vk_buf ray_buf;
    rq_vk_buf hit_buf;
    rq_vk_buf tri_buf;
    rq_vk_buf aabb_buf;
    rq_vk_buf inst_buf;
    rq_vk_buf blas_buf;
    rq_vk_buf tlas_buf;
    rq_vk_buf scratch_buf;
    VkAccelerationStructureKHR blas;
    VkDeviceSize blas_size;
    VkAccelerationStructureKHR tlas;
    VkDeviceSize tlas_size;
} sulfur_ray_query_state;

static void rq_buf_destroy(sulfur_device *device, rq_vk_buf *b)
{
    if (device == NULL || device->logical == VK_NULL_HANDLE) {
        *b = (rq_vk_buf){0};
        return;
    }
    VkDevice logical = device->logical;
    if (b->mapped != NULL && b->memory != VK_NULL_HANDLE) {
        vkUnmapMemory(logical, b->memory);
    }
    if (b->buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(logical, b->buffer, NULL);
    }
    if (b->memory != VK_NULL_HANDLE) {
        vkFreeMemory(logical, b->memory, NULL);
        if (device->active_buffers > 0U) {
            --device->active_buffers;
        }
        if (device->active_allocations > 0U) {
            --device->active_allocations;
        }
        if (device->allocated_bytes >= b->allocated_size) {
            device->allocated_bytes -= b->allocated_size;
        } else {
            device->allocated_bytes = 0U;
        }
    }
    *b = (rq_vk_buf){0};
}

static sulfur_status rq_buf_flush(sulfur_device *device, const rq_vk_buf *b,
                                  uint64_t offset, uint64_t size)
{
    if (b->host_coherent || size == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    const VkMappedMemoryRange range = sulfur_noncoherent_range(
        b->memory, offset, size, b->allocated_size, device->non_coherent_atom_size);
    return sulfur_vk_status(vkFlushMappedMemoryRanges(device->logical, 1U, &range));
}

static sulfur_status rq_buf_invalidate(sulfur_device *device, const rq_vk_buf *b,
                                       uint64_t offset, uint64_t size)
{
    if (b->host_coherent || size == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    const VkMappedMemoryRange range = sulfur_noncoherent_range(
        b->memory, offset, size, b->allocated_size, device->non_coherent_atom_size);
    return sulfur_vk_status(vkInvalidateMappedMemoryRanges(device->logical, 1U, &range));
}

static uint32_t rq_find_memory_type(const VkPhysicalDeviceMemoryProperties *props,
                                    uint32_t type_bits, VkMemoryPropertyFlags required,
                                    VkMemoryPropertyFlags preferred)
{
    uint32_t fallback = UINT32_MAX;
    for (uint32_t i = 0U; i < props->memoryTypeCount; ++i) {
        if ((type_bits & (1U << i)) == 0U) {
            continue;
        }
        const VkMemoryPropertyFlags flags = props->memoryTypes[i].propertyFlags;
        if ((flags & required) != required) {
            continue;
        }
        if ((flags & preferred) == preferred) {
            return i;
        }
        if (fallback == UINT32_MAX) {
            fallback = i;
        }
    }
    return fallback;
}

static sulfur_status rq_buf_ensure(sulfur_device *device, rq_vk_buf *b, VkDeviceSize size,
                                   VkBufferUsageFlags usage, bool host_visible, bool need_bda,
                                   uint64_t *allocs, uint64_t *reuses)
{
    if (b->buffer != VK_NULL_HANDLE && b->size >= size) {
        ++(*reuses);
        return SULFUR_STATUS_SUCCESS;
    }
    rq_buf_destroy(device, b);
    if (device->active_allocations >= device->info->limits.max_memory_allocation_count) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage | (need_bda ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0U),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult res = vkCreateBuffer(device->logical, &ci, NULL, &b->buffer);
    if (res != VK_SUCCESS) {
        return sulfur_vk_status(res);
    }
    VkMemoryRequirements req = {0};
    vkGetBufferMemoryRequirements(device->logical, b->buffer, &req);
    uint32_t mem_type = UINT32_MAX;
    if (host_visible) {
        mem_type = rq_find_memory_type(
            &device->memory_properties, req.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (mem_type == UINT32_MAX) {
            mem_type = rq_find_memory_type(
                &device->memory_properties, req.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        }
        if (mem_type == UINT32_MAX) {
            vkDestroyBuffer(device->logical, b->buffer, NULL);
            *b = (rq_vk_buf){0};
            return SULFUR_STATUS_UNSUPPORTED;
        }
    } else {
        mem_type = rq_find_memory_type(&device->memory_properties, req.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mem_type == UINT32_MAX) {
            mem_type = rq_find_memory_type(&device->memory_properties, req.memoryTypeBits, 0U, 0U);
        }
        if (mem_type == UINT32_MAX) {
            vkDestroyBuffer(device->logical, b->buffer, NULL);
            *b = (rq_vk_buf){0};
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (req.size > UINT64_MAX - device->allocated_bytes) {
        vkDestroyBuffer(device->logical, b->buffer, NULL);
        *b = (rq_vk_buf){0};
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkMemoryAllocateFlagsInfo flags_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
    const VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = need_bda ? &flags_info : NULL,
        .allocationSize = req.size,
        .memoryTypeIndex = mem_type,
    };
    res = vkAllocateMemory(device->logical, &ai, NULL, &b->memory);
    if (res != VK_SUCCESS) {
        vkDestroyBuffer(device->logical, b->buffer, NULL);
        *b = (rq_vk_buf){0};
        return sulfur_vk_status(res);
    }
    b->allocated_size = req.size;
    b->host_coherent = (device->memory_properties.memoryTypes[mem_type].propertyFlags &
                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0U;
    ++device->active_buffers;
    ++device->active_allocations;
    device->allocated_bytes += req.size;
    if (device->allocated_bytes > device->peak_allocated_bytes) {
        device->peak_allocated_bytes = device->allocated_bytes;
    }
    res = vkBindBufferMemory(device->logical, b->buffer, b->memory, 0U);
    if (res != VK_SUCCESS) {
        rq_buf_destroy(device, b);
        return sulfur_vk_status(res);
    }
    if (host_visible) {
        res = vkMapMemory(device->logical, b->memory, 0U, VK_WHOLE_SIZE, 0U, &b->mapped);
        if (res != VK_SUCCESS) {
            rq_buf_destroy(device, b);
            return sulfur_vk_status(res);
        }
    }
    if (need_bda) {
        const VkBufferDeviceAddressInfo bda = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = b->buffer,
        };
        b->address = vkGetBufferDeviceAddress(device->logical, &bda);
    }
    b->size = size;
    ++(*allocs);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ray_query_cache_destroy(sulfur_math_context *context)
{
    if (context == NULL || context->ray_query == NULL) {
        return;
    }
    sulfur_ray_query_state *st = context->ray_query;
    if (st->device != NULL && st->device->logical != VK_NULL_HANDLE) {
        VkDevice logical = st->device->logical;
        if (st->tlas != VK_NULL_HANDLE && st->fn_destroy_as != NULL) {
            st->fn_destroy_as(logical, st->tlas, NULL);
        }
        if (st->blas != VK_NULL_HANDLE && st->fn_destroy_as != NULL) {
            st->fn_destroy_as(logical, st->blas, NULL);
        }
        rq_buf_destroy(st->device, &st->scratch_buf);
        rq_buf_destroy(st->device, &st->tlas_buf);
        rq_buf_destroy(st->device, &st->blas_buf);
        rq_buf_destroy(st->device, &st->inst_buf);
        rq_buf_destroy(st->device, &st->aabb_buf);
        rq_buf_destroy(st->device, &st->tri_buf);
        rq_buf_destroy(st->device, &st->hit_buf);
        rq_buf_destroy(st->device, &st->ray_buf);
        if (st->query_pool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(logical, st->query_pool, NULL);
        }
        if (st->fence != VK_NULL_HANDLE) {
            vkDestroyFence(logical, st->fence, NULL);
        }
        if (st->cmd != VK_NULL_HANDLE) {
            vkFreeCommandBuffers(logical, st->device->command_pool, 1U, &st->cmd);
        }
        if (st->dpool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(logical, st->dpool, NULL);
        }
        if (st->pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(logical, st->pipeline, NULL);
        }
        if (st->pipe_layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(logical, st->pipe_layout, NULL);
        }
        if (st->dsl != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(logical, st->dsl, NULL);
        }
    }
    free(st);
    context->ray_query = NULL;
}

static sulfur_status ray_query_init(sulfur_math_context *context, sulfur_device *device,
                                    size_t device_index)
{
    if (context->ray_query != NULL && context->ray_query->device == device) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ray_query_cache_destroy(context);
    sulfur_ray_query_state *st = calloc(1U, sizeof(*st));
    if (st == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    st->device = device;
    st->device_index = device_index;
    st->fn_get_build_sizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)
        vkGetDeviceProcAddr(device->logical, "vkGetAccelerationStructureBuildSizesKHR");
    st->fn_create_as = (PFN_vkCreateAccelerationStructureKHR)
        vkGetDeviceProcAddr(device->logical, "vkCreateAccelerationStructureKHR");
    st->fn_destroy_as = (PFN_vkDestroyAccelerationStructureKHR)
        vkGetDeviceProcAddr(device->logical, "vkDestroyAccelerationStructureKHR");
    st->fn_cmd_build_as = (PFN_vkCmdBuildAccelerationStructuresKHR)
        vkGetDeviceProcAddr(device->logical, "vkCmdBuildAccelerationStructuresKHR");
    st->fn_get_as_address = (PFN_vkGetAccelerationStructureDeviceAddressKHR)
        vkGetDeviceProcAddr(device->logical, "vkGetAccelerationStructureDeviceAddressKHR");
    if (st->fn_get_build_sizes == NULL || st->fn_create_as == NULL || st->fn_destroy_as == NULL ||
        st->fn_cmd_build_as == NULL || st->fn_get_as_address == NULL) {
        free(st);
        return SULFUR_STATUS_UNSUPPORTED;
    }

    VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR,
    };
    VkPhysicalDeviceProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &as_props,
    };
    vkGetPhysicalDeviceProperties2(device->physical, &props2);
    st->scratch_align = as_props.minAccelerationStructureScratchOffsetAlignment > 0U
        ? as_props.minAccelerationStructureScratchOffsetAlignment : 256U;
    st->timestamp_period = props2.properties.limits.timestampPeriod;

    const VkDescriptorSetLayoutBinding bindings[4] = {
        {.binding = 0U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    const VkDescriptorSetLayoutCreateInfo dsl_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 4U,
        .pBindings = bindings,
    };
    VkResult res = vkCreateDescriptorSetLayout(device->logical, &dsl_ci, NULL, &st->dsl);
    if (res != VK_SUCCESS) {
        context->ray_query = st;
        sulfur_ray_query_cache_destroy(context);
        return sulfur_vk_status(res);
    }

    const VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0U,
        .size = sizeof(ray_tri_push),
    };
    const VkPipelineLayoutCreateInfo pl_ci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1U,
        .pSetLayouts = &st->dsl,
        .pushConstantRangeCount = 1U,
        .pPushConstantRanges = &push_range,
    };
    res = vkCreatePipelineLayout(device->logical, &pl_ci, NULL, &st->pipe_layout);
    if (res != VK_SUCCESS) {
        context->ray_query = st;
        sulfur_ray_query_cache_destroy(context);
        return sulfur_vk_status(res);
    }

    VkShaderModule module = VK_NULL_HANDLE;
    const VkShaderModuleCreateInfo sm_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_math_ray_query_fp32_spirv),
        .pCode = (const uint32_t *)(const void *)sulfur_math_ray_query_fp32_spirv,
    };
    res = vkCreateShaderModule(device->logical, &sm_ci, NULL, &module);
    if (res != VK_SUCCESS) {
        context->ray_query = st;
        sulfur_ray_query_cache_destroy(context);
        return sulfur_vk_status(res);
    }
    const VkComputePipelineCreateInfo cp_ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = module,
            .pName = "main",
        },
        .layout = st->pipe_layout,
    };
    res = vkCreateComputePipelines(device->logical, VK_NULL_HANDLE, 1U, &cp_ci, NULL,
                                   &st->pipeline);
    vkDestroyShaderModule(device->logical, module, NULL);
    if (res != VK_SUCCESS) {
        context->ray_query = st;
        sulfur_ray_query_cache_destroy(context);
        return sulfur_vk_status(res);
    }

    const VkDescriptorPoolSize pool_sizes[2] = {
        {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 3U},
        {.type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1U},
    };
    const VkDescriptorPoolCreateInfo dp_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1U,
        .poolSizeCount = 2U,
        .pPoolSizes = pool_sizes,
    };
    res = vkCreateDescriptorPool(device->logical, &dp_ci, NULL, &st->dpool);
    if (res == VK_SUCCESS) {
        const VkDescriptorSetAllocateInfo ds_ai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = st->dpool,
            .descriptorSetCount = 1U,
            .pSetLayouts = &st->dsl,
        };
        res = vkAllocateDescriptorSets(device->logical, &ds_ai, &st->dset);
    }
    if (res == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo cb_ai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = device->command_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        res = vkAllocateCommandBuffers(device->logical, &cb_ai, &st->cmd);
    }
    if (res == VK_SUCCESS) {
        const VkFenceCreateInfo f_ci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        res = vkCreateFence(device->logical, &f_ci, NULL, &st->fence);
    }
    if (res == VK_SUCCESS && st->timestamp_period > 0.0f) {
        const VkQueryPoolCreateInfo qp_ci = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = 2U,
        };
        (void)vkCreateQueryPool(device->logical, &qp_ci, NULL, &st->query_pool);
    }
    context->ray_query = st;
    if (res != VK_SUCCESS) {
        sulfur_ray_query_cache_destroy(context);
        return sulfur_vk_status(res);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool rq_vec3_in_envelope(sulfur_vec3f v, float max_abs)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z) &&
           fabsf(v.x) <= max_abs && fabsf(v.y) <= max_abs && fabsf(v.z) <= max_abs;
}

static bool ray_query_scene_safe(const sulfur_rayf *rays, uint64_t ray_count,
                                 const sulfur_trianglef *triangles, uint32_t triangle_count)
{
    const float max_coord = 1.0e15f;
    for (uint32_t i = 0U; i < triangle_count; ++i) {
        if (!rq_vec3_in_envelope(triangles[i].v0, max_coord) ||
            !rq_vec3_in_envelope(triangles[i].v1, max_coord) ||
            !rq_vec3_in_envelope(triangles[i].v2, max_coord)) {
            return false;
        }
    }
    for (uint64_t i = 0U; i < ray_count; ++i) {
        if (!rq_vec3_in_envelope(rays[i].origin, max_coord) ||
            !rq_vec3_in_envelope(rays[i].direction, max_coord)) {
            return false;
        }
        const float dmax = fmaxf(fabsf(rays[i].direction.x),
                                 fmaxf(fabsf(rays[i].direction.y), fabsf(rays[i].direction.z)));
        if (dmax > 0.0f && dmax < 1.0e-9f) {
            return false;
        }
    }
    return true;
}

static sulfur_status ray_query_execute_f32(sulfur_math_context *context, size_t dev_idx,
                                           const sulfur_rayf *rays, uint64_t ray_count,
                                           const sulfur_trianglef *triangles,
                                           uint32_t triangle_count, sulfur_ray_hitf *hits,
                                           double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || context->scheduler == NULL ||
        dev_idx >= context->scheduler->count || ray_count > UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!context->scheduler->devices[dev_idx].info.capabilities.ray_query) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double setup_started = sulfur_math_now();
    const uint64_t ray_bytes = ray_count * sizeof(ray_gpu_f32);
    const uint64_t hit_bytes = ray_count * sizeof(hit_gpu_f32);
    const uint64_t tri_bytes = (uint64_t)triangle_count * sizeof(tri_gpu_f32);
    const uint64_t aabb_bytes = (uint64_t)triangle_count * sizeof(VkAabbPositionsKHR);
    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    const uint32_t wg_x = (uint32_t)((ray_count - 1U) / 128U + 1U);
    if (wg_x > dinfo->limits.max_workgroup_count[0] ||
        ray_bytes > dinfo->limits.max_storage_buffer_range ||
        hit_bytes > dinfo->limits.max_storage_buffer_range ||
        tri_bytes > dinfo->limits.max_storage_buffer_range) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_scheduler_device *sdev = &context->scheduler->devices[dev_idx];
    if (sdev->device == NULL) {
        sulfur_compute_capabilities open_features = {
            .float_64 = sdev->info.capabilities.float_64,
            .integer_64 = sdev->info.capabilities.integer_64,
            .storage_buffer_float_64 = sdev->info.capabilities.storage_buffer_float_64,
            .storage_buffer_integer_64 = sdev->info.capabilities.storage_buffer_integer_64,
            .subgroup_arithmetic = sdev->info.capabilities.subgroup_arithmetic,
            .subgroup_ballot = sdev->info.capabilities.subgroup_ballot,
            .subgroup_vote = sdev->info.capabilities.subgroup_vote,
            .subgroup_shuffle = sdev->info.capabilities.subgroup_shuffle,
            .subgroup_compute = sdev->info.capabilities.subgroup_compute,
            .cooperative_matrix = sdev->info.capabilities.cooperative_matrix,
            .ray_query = sdev->info.capabilities.ray_query,
            .integer_dot_product = sdev->info.capabilities.integer_dot_product,
        };
        const sulfur_status os = sulfur_device_open(context->scheduler->context, dev_idx,
                                                    &open_features, &sdev->device);
        if (os != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (!sdev->device->enabled_features.ray_query) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = ray_query_init(context, sdev->device, dev_idx);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ray_query_state *st = context->ray_query;

    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = rq_buf_ensure(sdev->device, &st->ray_buf, ray_bytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_ensure(sdev->device, &st->hit_buf, hit_bytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_ensure(sdev->device, &st->tri_buf, tri_bytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_ensure(sdev->device, &st->aabb_buf, aabb_bytes,
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                               true, true, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_ensure(sdev->device, &st->inst_buf,
                               sizeof(VkAccelerationStructureInstanceKHR),
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                               true, true, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_scheduler_evict_idle(context->scheduler, dev_idx, true, true);
        status = rq_buf_ensure(sdev->device, &st->ray_buf, ray_bytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = rq_buf_ensure(sdev->device, &st->hit_buf, hit_bytes,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = rq_buf_ensure(sdev->device, &st->tri_buf, tri_bytes,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = rq_buf_ensure(sdev->device, &st->aabb_buf, aabb_bytes,
                                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                                   true, true, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = rq_buf_ensure(sdev->device, &st->inst_buf,
                                   sizeof(VkAccelerationStructureInstanceKHR),
                                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                                   true, true, &allocs, &reuses);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR,
        .geometryType = VK_GEOMETRY_TYPE_AABBS_KHR,
        .geometry = {
            .aabbs = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR,
                .data = {.deviceAddress = st->aabb_buf.address},
                .stride = sizeof(VkAabbPositionsKHR),
            },
        },
    };
    VkAccelerationStructureBuildGeometryInfoKHR blas_build = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1U,
        .pGeometries = &blas_geom,
    };
    VkAccelerationStructureBuildSizesInfoKHR blas_sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    st->fn_get_build_sizes(sdev->device->logical, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                           &blas_build, &triangle_count, &blas_sizes);

    VkAccelerationStructureGeometryKHR tlas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .geometry = {
            .instances = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                .arrayOfPointers = VK_FALSE,
                .data = {.deviceAddress = st->inst_buf.address},
            },
        },
    };
    VkAccelerationStructureBuildGeometryInfoKHR tlas_build = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1U,
        .pGeometries = &tlas_geom,
    };
    const uint32_t inst_count = 1U;
    VkAccelerationStructureBuildSizesInfoKHR tlas_sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    st->fn_get_build_sizes(sdev->device->logical, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                           &tlas_build, &inst_count, &tlas_sizes);

    if (st->blas == VK_NULL_HANDLE || st->blas_size < blas_sizes.accelerationStructureSize) {
        if (st->blas != VK_NULL_HANDLE) {
            st->fn_destroy_as(sdev->device->logical, st->blas, NULL);
            st->blas = VK_NULL_HANDLE;
            st->blas_size = 0U;
        }
        status = rq_buf_ensure(sdev->device, &st->blas_buf, blas_sizes.accelerationStructureSize,
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                               false, true, &allocs, &reuses);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const VkAccelerationStructureCreateInfoKHR as_ci = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
            .buffer = st->blas_buf.buffer,
            .offset = 0U,
            .size = blas_sizes.accelerationStructureSize,
            .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        };
        const VkResult r = st->fn_create_as(sdev->device->logical, &as_ci, NULL, &st->blas);
        if (r != VK_SUCCESS) {
            return sulfur_vk_status(r);
        }
        st->blas_size = blas_sizes.accelerationStructureSize;
    } else {
        ++reuses;
    }

    if (st->tlas == VK_NULL_HANDLE || st->tlas_size < tlas_sizes.accelerationStructureSize) {
        if (st->tlas != VK_NULL_HANDLE) {
            st->fn_destroy_as(sdev->device->logical, st->tlas, NULL);
            st->tlas = VK_NULL_HANDLE;
            st->tlas_size = 0U;
        }
        status = rq_buf_ensure(sdev->device, &st->tlas_buf, tlas_sizes.accelerationStructureSize,
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                               false, true, &allocs, &reuses);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const VkAccelerationStructureCreateInfoKHR as_ci = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
            .buffer = st->tlas_buf.buffer,
            .offset = 0U,
            .size = tlas_sizes.accelerationStructureSize,
            .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        };
        const VkResult r = st->fn_create_as(sdev->device->logical, &as_ci, NULL, &st->tlas);
        if (r != VK_SUCCESS) {
            return sulfur_vk_status(r);
        }
        st->tlas_size = tlas_sizes.accelerationStructureSize;
    } else {
        ++reuses;
    }

    const VkDeviceSize max_scratch = blas_sizes.buildScratchSize > tlas_sizes.buildScratchSize
        ? blas_sizes.buildScratchSize : tlas_sizes.buildScratchSize;
    status = rq_buf_ensure(sdev->device, &st->scratch_buf, max_scratch + st->scratch_align,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, true, &allocs, &reuses);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkDeviceAddress scratch_addr =
        (st->scratch_buf.address + st->scratch_align - 1U) &
        ~((VkDeviceAddress)st->scratch_align - 1U);
    const double setup_seconds = sulfur_math_now() - setup_started;

    const double upload_started = sulfur_math_now();
    ray_gpu_f32 *gr = st->ray_buf.mapped;
    for (uint64_t i = 0U; i < ray_count; ++i) {
        gr[i] = (ray_gpu_f32){
            .origin = {rays[i].origin.x, rays[i].origin.y, rays[i].origin.z, 0.0f},
            .direction = {rays[i].direction.x, rays[i].direction.y, rays[i].direction.z, 0.0f},
        };
    }
    tri_gpu_f32 *gt = st->tri_buf.mapped;
    VkAabbPositionsKHR *ga = st->aabb_buf.mapped;
    for (uint32_t i = 0U; i < triangle_count; ++i) {
        const sulfur_vec3f v0 = triangles[i].v0;
        const sulfur_vec3f v1 = triangles[i].v1;
        const sulfur_vec3f v2 = triangles[i].v2;
        const sulfur_vec3f e1 = sulfur_vec3f_sub(v1, v0);
        const sulfur_vec3f e2 = sulfur_vec3f_sub(v2, v0);
        gt[i] = (tri_gpu_f32){
            .v0 = {v0.x, v0.y, v0.z, 0.0f},
            .e1 = {e1.x, e1.y, e1.z, 0.0f},
            .e2 = {e2.x, e2.y, e2.z, 0.0f},
        };
        const float min_x = fminf(v0.x, fminf(v1.x, v2.x));
        const float min_y = fminf(v0.y, fminf(v1.y, v2.y));
        const float min_z = fminf(v0.z, fminf(v1.z, v2.z));
        const float max_x = fmaxf(v0.x, fmaxf(v1.x, v2.x));
        const float max_y = fmaxf(v0.y, fmaxf(v1.y, v2.y));
        const float max_z = fmaxf(v0.z, fmaxf(v1.z, v2.z));
        const float max_abs = fmaxf(fmaxf(fabsf(min_x), fabsf(max_x)),
                                    fmaxf(fmaxf(fabsf(min_y), fabsf(max_y)),
                                          fmaxf(fabsf(min_z), fabsf(max_z))));
        const float pad = fmaxf(1.0e-4f, 1.0e-4f * max_abs);
        ga[i] = (VkAabbPositionsKHR){
            .minX = min_x - pad,
            .minY = min_y - pad,
            .minZ = min_z - pad,
            .maxX = max_x + pad,
            .maxY = max_y + pad,
            .maxZ = max_z + pad,
        };
    }
    const VkAccelerationStructureDeviceAddressInfoKHR blas_addr_info = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = st->blas,
    };
    const VkDeviceAddress blas_addr =
        st->fn_get_as_address(sdev->device->logical, &blas_addr_info);
    VkAccelerationStructureInstanceKHR inst = {
        .transform = {.matrix = {{1.0f, 0.0f, 0.0f, 0.0f},
                                 {0.0f, 1.0f, 0.0f, 0.0f},
                                 {0.0f, 0.0f, 1.0f, 0.0f}}},
        .instanceCustomIndex = 0U,
        .mask = 0xFFU,
        .instanceShaderBindingTableRecordOffset = 0U,
        .flags = 0U,
        .accelerationStructureReference = blas_addr,
    };
    memcpy(st->inst_buf.mapped, &inst, sizeof(inst));
    status = rq_buf_flush(sdev->device, &st->ray_buf, 0U, ray_bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_flush(sdev->device, &st->tri_buf, 0U, tri_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_flush(sdev->device, &st->aabb_buf, 0U, aabb_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = rq_buf_flush(sdev->device, &st->inst_buf, 0U, sizeof(inst));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint64_t up_bytes = ray_bytes + tri_bytes + aabb_bytes + sizeof(inst);
    sdev->device->uploaded_bytes += up_bytes;
    const double upload_seconds = sulfur_math_now() - upload_started;

    const VkDescriptorBufferInfo ray_info = {.buffer = st->ray_buf.buffer, .offset = 0U,
                                             .range = ray_bytes};
    const VkDescriptorBufferInfo hit_info = {.buffer = st->hit_buf.buffer, .offset = 0U,
                                             .range = hit_bytes};
    const VkDescriptorBufferInfo tri_info = {.buffer = st->tri_buf.buffer, .offset = 0U,
                                             .range = tri_bytes};
    const VkWriteDescriptorSetAccelerationStructureKHR as_write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1U,
        .pAccelerationStructures = &st->tlas,
    };
    const VkWriteDescriptorSet writes[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = st->dset, .dstBinding = 0U,
         .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &ray_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &as_write, .dstSet = st->dset,
         .dstBinding = 1U, .descriptorCount = 1U,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = st->dset, .dstBinding = 2U,
         .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &hit_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = st->dset, .dstBinding = 3U,
         .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &tri_info},
    };
    vkUpdateDescriptorSets(sdev->device->logical, 4U, writes, 0U, NULL);

    blas_build.dstAccelerationStructure = st->blas;
    blas_build.scratchData.deviceAddress = scratch_addr;
    tlas_build.dstAccelerationStructure = st->tlas;
    tlas_build.scratchData.deviceAddress = scratch_addr;

    const VkAccelerationStructureBuildRangeInfoKHR blas_range = {
        .primitiveCount = triangle_count,
    };
    const VkAccelerationStructureBuildRangeInfoKHR *blas_range_ptr = &blas_range;
    const VkAccelerationStructureBuildRangeInfoKHR tlas_range = {
        .primitiveCount = 1U,
    };
    const VkAccelerationStructureBuildRangeInfoKHR *tlas_range_ptr = &tlas_range;

    const double compute_started = sulfur_math_now();
    VkResult res = vkResetFences(sdev->device->logical, 1U, &st->fence);
    if (res == VK_SUCCESS) {
        res = vkResetCommandBuffer(st->cmd, 0U);
    }
    if (res == VK_SUCCESS) {
        const VkCommandBufferBeginInfo bi = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        res = vkBeginCommandBuffer(st->cmd, &bi);
    }
    if (res != VK_SUCCESS) {
        return sulfur_vk_status(res);
    }
    if (st->query_pool != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(st->cmd, st->query_pool, 0U, 2U);
        vkCmdWriteTimestamp(st->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, st->query_pool, 0U);
    }
    st->fn_cmd_build_as(st->cmd, 1U, &blas_build, &blas_range_ptr);
    const VkMemoryBarrier blas_to_tlas = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                         VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
    };
    vkCmdPipelineBarrier(st->cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0U,
                         1U, &blas_to_tlas, 0U, NULL, 0U, NULL);
    st->fn_cmd_build_as(st->cmd, 1U, &tlas_build, &tlas_range_ptr);
    const VkMemoryBarrier tlas_to_compute = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(st->cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0U,
                         1U, &tlas_to_compute, 0U, NULL, 0U, NULL);
    vkCmdBindPipeline(st->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, st->pipeline);
    vkCmdBindDescriptorSets(st->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, st->pipe_layout,
                            0U, 1U, &st->dset, 0U, NULL);
    const ray_tri_push push = {.ray_count = (uint32_t)ray_count, .tri_count = triangle_count};
    vkCmdPushConstants(st->cmd, st->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                       0U, sizeof(push), &push);
    vkCmdDispatch(st->cmd, wg_x, 1U, 1U);
    const VkMemoryBarrier compute_to_host = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier(st->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT, 0U,
                         1U, &compute_to_host, 0U, NULL, 0U, NULL);
    if (st->query_pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(st->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, st->query_pool, 1U);
    }
    res = vkEndCommandBuffer(st->cmd);
    if (res == VK_SUCCESS) {
        const VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &st->cmd,
        };
        res = vkQueueSubmit(sdev->device->queue, 1U, &si, st->fence);
    }
    if (res == VK_SUCCESS) {
        res = vkWaitForFences(sdev->device->logical, 1U, &st->fence, VK_TRUE, UINT64_MAX);
    }
    if (res != VK_SUCCESS) {
        return sulfur_vk_status(res);
    }
    const double compute_host_seconds = sulfur_math_now() - compute_started;
    double compute_device_seconds = 0.0;
    if (st->query_pool != VK_NULL_HANDLE) {
        uint64_t ts[2] = {0U, 0U};
        if (vkGetQueryPoolResults(sdev->device->logical, st->query_pool, 0U, 2U, sizeof(ts), ts,
                                  sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) ==
                VK_SUCCESS &&
            ts[1] >= ts[0]) {
            compute_device_seconds = (double)(ts[1] - ts[0]) * (double)st->timestamp_period * 1.0e-9;
        }
    }

    const double readback_started = sulfur_math_now();
    status = rq_buf_invalidate(sdev->device, &st->hit_buf, 0U, hit_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const hit_gpu_f32 *gh = st->hit_buf.mapped;
    for (uint64_t i = 0U; i < ray_count; ++i) {
        hits[i] = (sulfur_ray_hitf){
            .t = gh[i].t,
            .u = gh[i].u,
            .v = gh[i].v,
            .hit_count = gh[i].hit_count,
            .closest_triangle = gh[i].closest_triangle,
        };
    }
    sdev->device->downloaded_bytes += hit_bytes;
    const double readback_seconds = sulfur_math_now() - readback_started;
    const uint64_t active_bytes = ray_bytes + hit_bytes + tri_bytes + aabb_bytes +
                                  sizeof(VkAccelerationStructureInstanceKHR) +
                                  st->blas_size + st->tlas_size + st->scratch_buf.size;
    sulfur_memory_stats mem_stats = {0};
    (void)sulfur_device_memory_stats(sdev->device, &mem_stats);

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = sulfur_math_now() - operation_started,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = compute_host_seconds,
        .compute_device_seconds = compute_device_seconds,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = 1U,
        .participating_devices = 1U,
        .partitions = 1U,
        .scheduled_stages = 3U,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = mem_stats.peak_allocated_bytes,
        .retained_allocated_bytes = mem_stats.allocated_bytes,
        .active_buffer_bytes = active_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = 1U,
        .dispatches = 1U,
        .memory_barriers = 3U,
        .upload_bytes = up_bytes,
        .readback_bytes = hit_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "ray-query-bvh-fp32");
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status ray_tri_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const uint32_t *tri_count = user;
    (void)first;
    if (size != sizeof(ray_tri_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ray_tri_push *p = push;
    p->ray_count = count;
    p->tri_count = *tri_count;
    p->pad0 = 0U;
    p->pad1 = 0U;
    workgroups[0] = (count - 1U) / 128U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ray_intersect_triangle_f32(sulfur_rayf ray, sulfur_trianglef tri,
                                       float *t_out, float *u_out, float *v_out)
{
    const float eps = 1.0e-6f;
    const sulfur_vec3f e1 = sulfur_vec3f_sub(tri.v1, tri.v0);
    const sulfur_vec3f e2 = sulfur_vec3f_sub(tri.v2, tri.v0);
    const sulfur_vec3f h = sulfur_vec3f_cross(ray.direction, e2);
    const float a = sulfur_vec3f_dot(e1, h);
    if (fabsf(a) <= eps) {
        return false;
    }
    const float f = 1.0f / a;
    const sulfur_vec3f s = sulfur_vec3f_sub(ray.origin, tri.v0);
    const float u = f * sulfur_vec3f_dot(s, h);
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const sulfur_vec3f q = sulfur_vec3f_cross(s, e1);
    const float v = f * sulfur_vec3f_dot(ray.direction, q);
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float t = f * sulfur_vec3f_dot(e2, q);
    if (t <= eps) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

bool sulfur_ray_intersect_triangle_f64(sulfur_rayd ray, sulfur_triangled tri,
                                       double *t_out, double *u_out, double *v_out)
{
    const double eps = 1.0e-12;
    const sulfur_vec3d e1 = sulfur_vec3d_sub(tri.v1, tri.v0);
    const sulfur_vec3d e2 = sulfur_vec3d_sub(tri.v2, tri.v0);
    const sulfur_vec3d h = sulfur_vec3d_cross(ray.direction, e2);
    const double a = sulfur_vec3d_dot(e1, h);
    if (fabs(a) <= eps) {
        return false;
    }
    const double f = 1.0 / a;
    const sulfur_vec3d s = sulfur_vec3d_sub(ray.origin, tri.v0);
    const double u = f * sulfur_vec3d_dot(s, h);
    if (u < 0.0 || u > 1.0) {
        return false;
    }
    const sulfur_vec3d q = sulfur_vec3d_cross(s, e1);
    const double v = f * sulfur_vec3d_dot(ray.direction, q);
    if (v < 0.0 || u + v > 1.0) {
        return false;
    }
    const double t = f * sulfur_vec3d_dot(e2, q);
    if (t <= eps) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

static sulfur_status ray_intersect_batch(sulfur_math_context *context, bool fp64,
                                         const void *rays, uint64_t ray_count,
                                         const void *triangles, uint32_t triangle_count,
                                         void *hits, bool force_ray_query)
{
    if (rays == NULL || triangles == NULL || hits == NULL ||
        ray_count == 0U || triangle_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t ray_gpu_sz = fp64 ? sizeof(ray_gpu_f64) : sizeof(ray_gpu_f32);
    const uint64_t tri_gpu_sz = fp64 ? sizeof(tri_gpu_f64) : sizeof(tri_gpu_f32);
    const uint64_t hit_gpu_sz = fp64 ? sizeof(hit_gpu_f64) : sizeof(hit_gpu_f32);
    uint64_t ray_bytes = 0U;
    uint64_t tri_bytes = 0U;
    uint64_t hit_bytes = 0U;
    if (!sulfur_math_mul_u64(ray_count, ray_gpu_sz, &ray_bytes) ||
        !sulfur_math_mul_u64(triangle_count, tri_gpu_sz, &tri_bytes) ||
        !sulfur_math_mul_u64(ray_count, hit_gpu_sz, &hit_bytes) ||
        ray_bytes > SIZE_MAX || tri_bytes > SIZE_MAX || hit_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)ray_count * (double)triangle_count * 25.0;
    const uint64_t xfer = ray_bytes + tri_bytes + hit_bytes;
    const uint64_t ray_bucket = ray_count < 1024U ? 0U :
                                ray_count < 8192U ? 1U :
                                ray_count < 65536U ? 2U : 3U;
    const uint64_t tri_bucket = triangle_count < 256U ? 0U :
                                triangle_count < 1024U ? 1U :
                                triangle_count < 4096U ? 2U : 3U;
    const uint64_t variant_key = (0x800ULL << 32U) | (ray_bucket << 8U) | tri_bucket;

    if (force_ray_query ||
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_GEOMETRY, fp64, work_ops, xfer)) {
        const char *rq_excl = NULL;
        if (!fp64 && context != NULL && !context->scheduler_unavailable) {
            if (context->scheduler == NULL) {
                const sulfur_status s = sulfur_scheduler_create(&context->scheduler);
                if (s == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
                    s == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
                    context->scheduler_unavailable = true;
                } else if (s != SULFUR_STATUS_SUCCESS) {
                    return s;
                }
            }
        }
        if (fp64) {
            rq_excl = "ray_query supports fp32 geometry only; fp64 uses compute shader";
        } else if (context != NULL && context->scheduler != NULL) {
            const bool scene_safe = ray_query_scene_safe(rays, ray_count, triangles, triangle_count);
            if (!scene_safe) {
                if (force_ray_query) {
                    return SULFUR_STATUS_UNSUPPORTED;
                }
                rq_excl = "scene bounds exceed ray_query precision envelope; using compute shader";
            } else {
                uint32_t cand_ids[SULFUR_MATH_VARIANT_CANDIDATES] = {0};
                uint32_t cand_count = 0U;
                if (!force_ray_query) {
                    cand_ids[cand_count++] = 0U; /* ordinary compute */
                }
                for (size_t i = 0U; i < context->scheduler->count &&
                                    cand_count < SULFUR_MATH_VARIANT_CANDIDATES; ++i) {
                    if (context->scheduler->devices[i].info.capabilities.ray_query) {
                        cand_ids[cand_count++] = (uint32_t)(i + 1U);
                    }
                }
                if (cand_count == 0U) {
                    if (force_ray_query) {
                        return SULFUR_STATUS_UNSUPPORTED;
                    }
                    rq_excl = "no ray_query capable device available";
                } else {
                    const uint32_t chosen = force_ray_query
                        ? cand_ids[0]
                        : sulfur_math_variant_choose(context, variant_key, cand_ids, cand_count);
                    if (chosen != 0U) {
                        const size_t rq_dev = (size_t)(chosen - 1U);
                        const sulfur_status rq_stat = ray_query_execute_f32(
                            context, rq_dev, rays, ray_count, triangles, triangle_count,
                            hits, operation_started);
                        if (rq_stat == SULFUR_STATUS_SUCCESS) {
                            if (!force_ray_query) {
                                const double cost = context->last_diagnostics.upload_seconds +
                                                    context->last_diagnostics.compute_host_seconds +
                                                    context->last_diagnostics.readback_seconds;
                                sulfur_math_variant_observe(context, variant_key, chosen, cost);
                            }
                            return SULFUR_STATUS_SUCCESS;
                        }
                        if (force_ray_query || rq_stat != SULFUR_STATUS_UNSUPPORTED) {
                            return rq_stat;
                        }
                        sulfur_math_variant_mark_unavailable(context, variant_key, chosen);
                        rq_excl = "ray_query unsupported on selected device";
                    } else if (cand_count > 1U) {
                        rq_excl = "compute shader selected by measured recurring cost";
                    } else {
                        rq_excl = "no ray_query capable device available";
                    }
                }
            }
        }

        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_ray_triangle_fp64_spirv :
                            (const void *)sulfur_math_ray_triangle_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_ray_triangle_fp64_spirv) :
                                 sizeof(sulfur_math_ray_triangle_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(ray_tri_push),
            .local_size = {128U, 1U, 1U},
            .shared_memory_bytes = (uint32_t)(64U * 3U * 4U * elem),
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_RAY_TRI_F64 :
                                                 SULFUR_MATH_PROG_RAY_TRI_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            void *gpu_rays = malloc((size_t)ray_bytes);
            void *gpu_tris = malloc((size_t)tri_bytes);
            void *gpu_hits = malloc((size_t)hit_bytes);
            if (gpu_rays == NULL || gpu_tris == NULL || gpu_hits == NULL) {
                free(gpu_rays);
                free(gpu_tris);
                free(gpu_hits);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (fp64) {
                const sulfur_rayd *r = rays;
                const sulfur_triangled *t = triangles;
                ray_gpu_f64 *gr = gpu_rays;
                tri_gpu_f64 *gt = gpu_tris;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    gr[i] = (ray_gpu_f64){
                        .origin = {r[i].origin.x, r[i].origin.y, r[i].origin.z, 0.0},
                        .direction = {r[i].direction.x, r[i].direction.y, r[i].direction.z, 0.0},
                    };
                }
                for (uint32_t i = 0U; i < triangle_count; ++i) {
                    const sulfur_vec3d e1 = sulfur_vec3d_sub(t[i].v1, t[i].v0);
                    const sulfur_vec3d e2 = sulfur_vec3d_sub(t[i].v2, t[i].v0);
                    gt[i] = (tri_gpu_f64){
                        .v0 = {t[i].v0.x, t[i].v0.y, t[i].v0.z, 0.0},
                        .e1 = {e1.x, e1.y, e1.z, 0.0},
                        .e2 = {e2.x, e2.y, e2.z, 0.0},
                    };
                }
            } else {
                const sulfur_rayf *r = rays;
                const sulfur_trianglef *t = triangles;
                ray_gpu_f32 *gr = gpu_rays;
                tri_gpu_f32 *gt = gpu_tris;
                for (uint64_t i = 0U; i < ray_count; ++i) {
                    gr[i] = (ray_gpu_f32){
                        .origin = {r[i].origin.x, r[i].origin.y, r[i].origin.z, 0.0f},
                        .direction = {r[i].direction.x, r[i].direction.y, r[i].direction.z, 0.0f},
                    };
                }
                for (uint32_t i = 0U; i < triangle_count; ++i) {
                    const sulfur_vec3f e1 = sulfur_vec3f_sub(t[i].v1, t[i].v0);
                    const sulfur_vec3f e2 = sulfur_vec3f_sub(t[i].v2, t[i].v0);
                    gt[i] = (tri_gpu_f32){
                        .v0 = {t[i].v0.x, t[i].v0.y, t[i].v0.z, 0.0f},
                        .e1 = {e1.x, e1.y, e1.z, 0.0f},
                        .e2 = {e2.x, e2.y, e2.z, 0.0f},
                    };
                }
            }
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = gpu_rays, .bytes_per_element = ray_gpu_sz},
                {.binding = 1U, .input = gpu_tris, .shared_bytes = tri_bytes},
                {.binding = 2U, .output = gpu_hits, .bytes_per_element = hit_gpu_sz},
            };
            uint32_t tri_arg = triangle_count;
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = ray_count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = ray_tri_partition,
                .user = &tri_arg,
                .profile_key = ((uint64_t)fp64 << 48U) ^ (800ULL << 32U) ^ triangle_count,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_GEOMETRY, fp64, work_ops, xfer, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                if (fp64) {
                    sulfur_ray_hitd *out = hits;
                    const hit_gpu_f64 *gh = gpu_hits;
                    for (uint64_t i = 0U; i < ray_count; ++i) {
                        out[i] = (sulfur_ray_hitd){
                            .t = gh[i].t,
                            .u = gh[i].u,
                            .v = gh[i].v,
                            .hit_count = gh[i].hit_count,
                            .closest_triangle = gh[i].closest_triangle,
                        };
                    }
                } else {
                    sulfur_ray_hitf *out = hits;
                    const hit_gpu_f32 *gh = gpu_hits;
                    for (uint64_t i = 0U; i < ray_count; ++i) {
                        out[i] = (sulfur_ray_hitf){
                            .t = gh[i].t,
                            .u = gh[i].u,
                            .v = gh[i].v,
                            .hit_count = gh[i].hit_count,
                            .closest_triangle = gh[i].closest_triangle,
                        };
                    }
                    const double obs = sulfur_math_now() - operation_started -
                                       context->last_diagnostics.initialization_seconds;
                    const double cost = obs > 0.0 ? obs : context->last_diagnostics.elapsed_seconds;
                    sulfur_math_variant_observe(context, variant_key, 0U, cost);
                }
                snprintf(context->last_diagnostics.variant,
                         sizeof(context->last_diagnostics.variant),
                         "%s", fp64 ? "compute-ray-tri-fp64" : "compute-ray-tri-fp32");
                if (rq_excl != NULL) {
                    snprintf(context->last_diagnostics.exclusion_reason,
                             sizeof(context->last_diagnostics.exclusion_reason),
                             "%s", rq_excl);
                }
                free(gpu_rays);
                free(gpu_tris);
                free(gpu_hits);
                return SULFUR_STATUS_SUCCESS;
            }
            free(gpu_rays);
            free(gpu_tris);
            free(gpu_hits);
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    if (fp64) {
        const sulfur_rayd *r = rays;
        const sulfur_triangled *t = triangles;
        sulfur_ray_hitd *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            double best_t = HUGE_VAL;
            double best_u = 0.0;
            double best_v = 0.0;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                double ht = 0.0;
                double hu = 0.0;
                double hv = 0.0;
                if (sulfur_ray_intersect_triangle_f64(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitd){
                .t = count > 0U ? best_t : 0.0,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    } else {
        const sulfur_rayf *r = rays;
        const sulfur_trianglef *t = triangles;
        sulfur_ray_hitf *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            float best_t = HUGE_VALF;
            float best_u = 0.0f;
            float best_v = 0.0f;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                float ht = 0.0f;
                float hu = 0.0f;
                float hv = 0.0f;
                if (sulfur_ray_intersect_triangle_f32(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitf){
                .t = count > 0U ? best_t : 0.0f,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_GEOMETRY, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ray_intersect_triangles_f32_ray_query(sulfur_math_context *context,
                                                           const sulfur_rayf *rays,
                                                           uint64_t ray_count,
                                                           const sulfur_trianglef *triangles,
                                                           uint32_t triangle_count,
                                                           sulfur_ray_hitf *hits)
{
    return ray_intersect_batch(context, false, rays, ray_count, triangles, triangle_count,
                               hits, true);
}

sulfur_status sulfur_ray_intersect_triangles_f32(sulfur_math_context *context,
                                                 const sulfur_rayf *rays, uint64_t ray_count,
                                                 const sulfur_trianglef *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitf *hits)
{
    return ray_intersect_batch(context, false, rays, ray_count, triangles, triangle_count,
                               hits, false);
}

sulfur_status sulfur_ray_intersect_triangles_f64(sulfur_math_context *context,
                                                 const sulfur_rayd *rays, uint64_t ray_count,
                                                 const sulfur_triangled *triangles,
                                                 uint32_t triangle_count,
                                                 sulfur_ray_hitd *hits)
{
    return ray_intersect_batch(context, true, rays, ray_count, triangles, triangle_count,
                               hits, false);
}

#else
#include <sulfur/math/geometry.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SULFUR_CURVE_PI 3.14159265358979323846

static bool valid_vec2d(sulfur_vec2d v)
{
    return isfinite(v.x) && isfinite(v.y);
}

static sulfur_vec2d map_point_2x3(const double m[6], sulfur_vec2d p)
{
    if (m == NULL) {
        return p;
    }
    return (sulfur_vec2d){
        .x = m[0] * p.x + m[2] * p.y + m[4],
        .y = m[1] * p.x + m[3] * p.y + m[5],
    };
}

static sulfur_status push_vec2d(sulfur_vec2d **points, size_t *count,
                                size_t *capacity, size_t max_points,
                                sulfur_vec2d value)
{
    if (!valid_vec2d(value) || *count >= max_points) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (*count == *capacity) {
        size_t next = *capacity == 0U ? 32U : *capacity * 2U;
        if (next < *capacity || next > max_points) {
            next = max_points;
        }
        if (next <= *count || next > SIZE_MAX / sizeof(**points)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_vec2d *grown = realloc(*points, next * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *points = grown;
        *capacity = next;
    }
    (*points)[(*count)++] = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_arc_to_cubics_f64(sulfur_vec2d start, double rx, double ry,
                                       double x_axis_rotation_deg,
                                       bool large_arc, bool sweep,
                                       sulfur_vec2d end,
                                       sulfur_vec2d cubics_out[12],
                                       size_t *segment_count_out)
{
    if (cubics_out == NULL || segment_count_out == NULL ||
        !valid_vec2d(start) || !valid_vec2d(end) ||
        !isfinite(rx) || !isfinite(ry) || !isfinite(x_axis_rotation_deg)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *segment_count_out = 0U;
    double dx_total = end.x - start.x;
    double dy_total = end.y - start.y;
    if (hypot(dx_total, dy_total) <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }
    rx = fabs(rx);
    ry = fabs(ry);
    if (rx <= 1e-12 || ry <= 1e-12) {
        cubics_out[0] = (sulfur_vec2d){start.x + dx_total / 3.0,
                                       start.y + dy_total / 3.0};
        cubics_out[1] = (sulfur_vec2d){start.x + dx_total * (2.0 / 3.0),
                                       start.y + dy_total * (2.0 / 3.0)};
        cubics_out[2] = end;
        *segment_count_out = 1U;
        return SULFUR_STATUS_SUCCESS;
    }

    double phi = fmod(x_axis_rotation_deg, 360.0) * (SULFUR_CURVE_PI / 180.0);
    double cos_phi = cos(phi);
    double sin_phi = sin(phi);
    double dx2 = (start.x - end.x) * 0.5;
    double dy2 = (start.y - end.y) * 0.5;
    double x1p = cos_phi * dx2 + sin_phi * dy2;
    double y1p = -sin_phi * dx2 + cos_phi * dy2;

    double rx2 = rx * rx;
    double ry2 = ry * ry;
    double x1p2 = x1p * x1p;
    double y1p2 = y1p * y1p;
    double lambda = x1p2 / rx2 + y1p2 / ry2;
    if (lambda > 1.0) {
        double scale = sqrt(lambda);
        rx *= scale;
        ry *= scale;
        rx2 = rx * rx;
        ry2 = ry * ry;
    }

    double num = rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2;
    double den = rx2 * y1p2 + ry2 * x1p2;
    double rad = (den > 0.0 && num > 0.0) ? sqrt(num / den) : 0.0;
    if (large_arc == sweep) {
        rad = -rad;
    }
    double cxp = rad * (rx * y1p / ry);
    double cyp = rad * (-ry * x1p / rx);
    double cx = cos_phi * cxp - sin_phi * cyp + (start.x + end.x) * 0.5;
    double cy = sin_phi * cxp + cos_phi * cyp + (start.y + end.y) * 0.5;

    double ux = (x1p - cxp) / rx;
    double uy = (y1p - cyp) / ry;
    double vx = (-x1p - cxp) / rx;
    double vy = (-y1p - cyp) / ry;
    double theta1 = atan2(uy, ux);
    double dtheta = atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    if (!sweep && dtheta > 0.0) {
        dtheta -= 2.0 * SULFUR_CURVE_PI;
    } else if (sweep && dtheta < 0.0) {
        dtheta += 2.0 * SULFUR_CURVE_PI;
    }
    if (fabs(dtheta) <= 1e-12) {
        cubics_out[0] = (sulfur_vec2d){start.x + dx_total / 3.0,
                                       start.y + dy_total / 3.0};
        cubics_out[1] = (sulfur_vec2d){start.x + dx_total * (2.0 / 3.0),
                                       start.y + dy_total * (2.0 / 3.0)};
        cubics_out[2] = end;
        *segment_count_out = 1U;
        return SULFUR_STATUS_SUCCESS;
    }

    size_t segments = (size_t)ceil(fabs(dtheta) / (SULFUR_CURVE_PI * 0.5));
    if (segments < 1U) {
        segments = 1U;
    } else if (segments > 4U) {
        segments = 4U;
    }
    double step = dtheta / (double)segments;
    double alpha = (4.0 / 3.0) * tan(step * 0.25);

    for (size_t i = 0U; i < segments; ++i) {
        double a1 = theta1 + (double)i * step;
        double a2 = theta1 + (double)(i + 1U) * step;
        double c1_u = cos(a1) - alpha * sin(a1);
        double s1_u = sin(a1) + alpha * cos(a1);
        double c2_u = cos(a2) + alpha * sin(a2);
        double s2_u = sin(a2) - alpha * cos(a2);
        double ce_u = cos(a2);
        double se_u = sin(a2);

        cubics_out[i * 3U] = (sulfur_vec2d){
            .x = cx + cos_phi * (rx * c1_u) - sin_phi * (ry * s1_u),
            .y = cy + sin_phi * (rx * c1_u) + cos_phi * (ry * s1_u),
        };
        cubics_out[i * 3U + 1U] = (sulfur_vec2d){
            .x = cx + cos_phi * (rx * c2_u) - sin_phi * (ry * s2_u),
            .y = cy + sin_phi * (rx * c2_u) + cos_phi * (ry * s2_u),
        };
        cubics_out[i * 3U + 2U] = (i + 1U == segments) ? end : (sulfur_vec2d){
            .x = cx + cos_phi * (rx * ce_u) - sin_phi * (ry * se_u),
            .y = cy + sin_phi * (rx * ce_u) + cos_phi * (ry * se_u),
        };
    }
    *segment_count_out = segments;
    return SULFUR_STATUS_SUCCESS;
}

static void expand_scalar_quad(double p0, double p1, double p2,
                               double *lo, double *hi)
{
    *lo = fmin(p0, p2);
    *hi = fmax(p0, p2);
    double denom = p0 - 2.0 * p1 + p2;
    if (fabs(denom) > 1e-12) {
        double t = (p0 - p1) / denom;
        if (t > 0.0 && t < 1.0) {
            double u = 1.0 - t;
            double v = u * u * p0 + 2.0 * u * t * p1 + t * t * p2;
            *lo = fmin(*lo, v);
            *hi = fmax(*hi, v);
        }
    }
}

void sulfur_bezier_quadratic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                        sulfur_vec2d p2, sulfur_vec2d *min_out,
                                        sulfur_vec2d *max_out)
{
    if (min_out == NULL || max_out == NULL) {
        return;
    }
    expand_scalar_quad(p0.x, p1.x, p2.x, &min_out->x, &max_out->x);
    expand_scalar_quad(p0.y, p1.y, p2.y, &min_out->y, &max_out->y);
}

static void expand_scalar_cubic_t(double p0, double p1, double p2, double p3,
                                  double t, double *lo, double *hi)
{
    if (t > 0.0 && t < 1.0) {
        double u = 1.0 - t;
        double v = u * u * u * p0 + 3.0 * u * u * t * p1 +
                   3.0 * u * t * t * p2 + t * t * t * p3;
        *lo = fmin(*lo, v);
        *hi = fmax(*hi, v);
    }
}

static void expand_scalar_cubic(double p0, double p1, double p2, double p3,
                                double *lo, double *hi)
{
    *lo = fmin(p0, p3);
    *hi = fmax(p0, p3);
    double a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
    double b = 2.0 * (p0 - 2.0 * p1 + p2);
    double c = p1 - p0;
    if (fabs(a) <= 1e-12) {
        if (fabs(b) > 1e-12) {
            expand_scalar_cubic_t(p0, p1, p2, p3, -c / b, lo, hi);
        }
        return;
    }
    double disc = b * b - 4.0 * a * c;
    if (disc >= 0.0) {
        double root = sqrt(disc);
        expand_scalar_cubic_t(p0, p1, p2, p3, (-b - root) / (2.0 * a), lo, hi);
        expand_scalar_cubic_t(p0, p1, p2, p3, (-b + root) / (2.0 * a), lo, hi);
    }
}

void sulfur_bezier_cubic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                    sulfur_vec2d p2, sulfur_vec2d p3,
                                    sulfur_vec2d *min_out,
                                    sulfur_vec2d *max_out)
{
    if (min_out == NULL || max_out == NULL) {
        return;
    }
    expand_scalar_cubic(p0.x, p1.x, p2.x, p3.x, &min_out->x, &max_out->x);
    expand_scalar_cubic(p0.y, p1.y, p2.y, p3.y, &min_out->y, &max_out->y);
}

static sulfur_status flatten_quad_rec(sulfur_vec2d p0, sulfur_vec2d p1,
                                      sulfur_vec2d p2, const double m[6],
                                      double tol_sq, unsigned depth,
                                      sulfur_vec2d **points, size_t *count,
                                      size_t *capacity, size_t max_points)
{
    sulfur_vec2d q0 = map_point_2x3(m, p0);
    sulfur_vec2d q1 = map_point_2x3(m, p1);
    sulfur_vec2d q2 = map_point_2x3(m, p2);
    double dx = q1.x - 0.5 * (q0.x + q2.x);
    double dy = q1.y - 0.5 * (q0.y + q2.y);
    if (depth >= 16U || 0.25 * (dx * dx + dy * dy) <= tol_sq) {
        return push_vec2d(points, count, capacity, max_points, p2);
    }
    sulfur_vec2d p01 = {(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5};
    sulfur_vec2d p12 = {(p1.x + p2.x) * 0.5, (p1.y + p2.y) * 0.5};
    sulfur_vec2d mid = {(p01.x + p12.x) * 0.5, (p01.y + p12.y) * 0.5};
    sulfur_status status = flatten_quad_rec(p0, p01, mid, m, tol_sq,
        depth + 1U, points, count, capacity, max_points);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return flatten_quad_rec(mid, p12, p2, m, tol_sq, depth + 1U, points, count,
                            capacity, max_points);
}

sulfur_status sulfur_bezier_quadratic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points)
{
    if (points == NULL || count == NULL || capacity == NULL ||
        !valid_vec2d(p0) || !valid_vec2d(p1) || !valid_vec2d(p2) ||
        !isfinite(tolerance) || tolerance <= 0.0 || max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return flatten_quad_rec(p0, p1, p2, transform_2x3, tolerance * tolerance,
                            0U, points, count, capacity, max_points);
}

static sulfur_status flatten_cubic_rec(sulfur_vec2d p0, sulfur_vec2d p1,
                                       sulfur_vec2d p2, sulfur_vec2d p3,
                                       const double m[6], double tol_sq,
                                       unsigned depth, sulfur_vec2d **points,
                                       size_t *count, size_t *capacity,
                                       size_t max_points)
{
    sulfur_vec2d q0 = map_point_2x3(m, p0);
    sulfur_vec2d q1 = map_point_2x3(m, p1);
    sulfur_vec2d q2 = map_point_2x3(m, p2);
    sulfur_vec2d q3 = map_point_2x3(m, p3);
    double ux = 3.0 * q1.x - 2.0 * q0.x - q3.x;
    double uy = 3.0 * q1.y - 2.0 * q0.y - q3.y;
    double vx = 3.0 * q2.x - q0.x - 2.0 * q3.x;
    double vy = 3.0 * q2.y - q0.y - 2.0 * q3.y;
    double max_x = fmax(ux * ux, vx * vx);
    double max_y = fmax(uy * uy, vy * vy);
    if (depth >= 16U || (max_x + max_y) <= 16.0 * tol_sq) {
        return push_vec2d(points, count, capacity, max_points, p3);
    }
    sulfur_vec2d p01 = {(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5};
    sulfur_vec2d p12 = {(p1.x + p2.x) * 0.5, (p1.y + p2.y) * 0.5};
    sulfur_vec2d p23 = {(p2.x + p3.x) * 0.5, (p2.y + p3.y) * 0.5};
    sulfur_vec2d p012 = {(p01.x + p12.x) * 0.5, (p01.y + p12.y) * 0.5};
    sulfur_vec2d p123 = {(p12.x + p23.x) * 0.5, (p12.y + p23.y) * 0.5};
    sulfur_vec2d mid = {(p012.x + p123.x) * 0.5, (p012.y + p123.y) * 0.5};
    sulfur_status status = flatten_cubic_rec(p0, p01, p012, mid, m, tol_sq,
        depth + 1U, points, count, capacity, max_points);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return flatten_cubic_rec(mid, p123, p23, p3, m, tol_sq, depth + 1U,
                             points, count, capacity, max_points);
}

sulfur_status sulfur_bezier_cubic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2, sulfur_vec2d p3,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points)
{
    if (points == NULL || count == NULL || capacity == NULL ||
        !valid_vec2d(p0) || !valid_vec2d(p1) || !valid_vec2d(p2) ||
        !valid_vec2d(p3) || !isfinite(tolerance) || tolerance <= 0.0 ||
        max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return flatten_cubic_rec(p0, p1, p2, p3, transform_2x3,
                             tolerance * tolerance, 0U, points, count,
                             capacity, max_points);
}

void sulfur_contours_free_f64(sulfur_contour_f64 *contours, size_t count)
{
    if (contours == NULL) {
        return;
    }
    for (size_t i = 0U; i < count; ++i) {
        free(contours[i].points);
    }
    free(contours);
}

bool sulfur_point_in_contours_f64(sulfur_vec2d point,
                                  const sulfur_contour_f64 *contours,
                                  size_t contour_count, bool even_odd)
{
    if (contours == NULL || !valid_vec2d(point)) {
        return false;
    }
    int winding = 0;
    for (size_t c = 0U; c < contour_count; ++c) {
        const sulfur_contour_f64 *contour = &contours[c];
        if (contour->points == NULL || contour->count < 3U) {
            continue;
        }
        for (size_t i = 0U; i < contour->count; ++i) {
            sulfur_vec2d a = contour->points[i];
            sulfur_vec2d b = contour->points[(i + 1U) % contour->count];
            if ((a.y <= point.y && b.y > point.y) ||
                (b.y <= point.y && a.y > point.y)) {
                double crossing = a.x + (point.y - a.y) * (b.x - a.x) / (b.y - a.y);
                if (point.x < crossing) {
                    winding += b.y > a.y ? 1 : -1;
                }
            }
        }
    }
    return even_odd ? ((winding & 1) != 0) : (winding != 0);
}

typedef struct stroke_builder {
    sulfur_contour_f64 *contours;
    size_t count;
    size_t capacity;
    size_t total_points;
    size_t max_points;
} stroke_builder;

static double contour_signed_area(const sulfur_vec2d *pts, size_t n)
{
    double area = 0.0;
    for (size_t i = 0U; i < n; ++i) {
        sulfur_vec2d a = pts[i];
        sulfur_vec2d b = pts[(i + 1U) % n];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5;
}

static sulfur_status builder_add_ccw(stroke_builder *b, const sulfur_vec2d *pts,
                                     size_t n)
{
    if (n < 3U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (b->total_points > b->max_points || n > b->max_points - b->total_points) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double area = contour_signed_area(pts, n);
    if (fabs(area) <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (b->count == b->capacity) {
        size_t next = b->capacity == 0U ? 16U : b->capacity * 2U;
        if (next < b->capacity || next > SIZE_MAX / sizeof(*b->contours)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_contour_f64 *grown = realloc(b->contours,
                                            next * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        b->contours = grown;
        b->capacity = next;
    }
    sulfur_vec2d *copy = malloc(n * sizeof(*copy));
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (area > 0.0) {
        memcpy(copy, pts, n * sizeof(*copy));
    } else {
        for (size_t i = 0U; i < n; ++i) {
            copy[i] = pts[n - 1U - i];
        }
    }
    b->contours[b->count++] = (sulfur_contour_f64){
        .points = copy, .count = n, .closed = true,
    };
    b->total_points += n;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_round_fan(stroke_builder *b, sulfur_vec2d center,
                                    double radius, double a0, double a1,
                                    double tol)
{
    double span = fabs(a1 - a0);
    if (span <= 1e-6 || radius <= 1e-9) {
        return SULFUR_STATUS_SUCCESS;
    }
    double ratio = fmax(-1.0, fmin(1.0, 1.0 - tol / radius));
    double step_max = fmax(0.05, 2.0 * acos(ratio));
    size_t steps = (size_t)ceil(span / step_max);
    if (steps < 2U) {
        steps = 2U;
    } else if (steps > 128U) {
        steps = 128U;
    }
    sulfur_vec2d fan[131];
    fan[0] = center;
    for (size_t i = 0U; i <= steps; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)steps);
        fan[i + 1U] = (sulfur_vec2d){
            center.x + cos(a) * radius,
            center.y + sin(a) * radius,
        };
    }
    return builder_add_ccw(b, fan, steps + 2U);
}

static sulfur_status emit_cap(stroke_builder *b, sulfur_vec2d p,
                              sulfur_vec2d dir, double hw, sulfur_line_cap cap,
                              double tol)
{
    sulfur_vec2d n = {-dir.y * hw, dir.x * hw};
    if (cap == SULFUR_LINE_CAP_SQUARE) {
        sulfur_vec2d ext = {dir.x * hw, dir.y * hw};
        sulfur_vec2d quad[4] = {
            {p.x - n.x, p.y - n.y},
            {p.x + ext.x - n.x, p.y + ext.y - n.y},
            {p.x + ext.x + n.x, p.y + ext.y + n.y},
            {p.x + n.x, p.y + n.y},
        };
        return builder_add_ccw(b, quad, 4U);
    }
    if (cap == SULFUR_LINE_CAP_ROUND) {
        double a0 = atan2(-n.y, -n.x);
        return emit_round_fan(b, p, hw, a0, a0 + SULFUR_CURVE_PI, tol);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_degenerate_cap(stroke_builder *b, sulfur_vec2d p,
                                         sulfur_vec2d dir, double hw,
                                         sulfur_line_cap cap, double tol)
{
    if (cap == SULFUR_LINE_CAP_BUTT) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (cap == SULFUR_LINE_CAP_ROUND) {
        return emit_round_fan(b, p, hw, 0.0, 2.0 * SULFUR_CURVE_PI, tol);
    }
    sulfur_vec2d n = {-dir.y * hw, dir.x * hw};
    sulfur_vec2d t = {dir.x * hw, dir.y * hw};
    sulfur_vec2d quad[4] = {
        {p.x - t.x - n.x, p.y - t.y - n.y},
        {p.x + t.x - n.x, p.y + t.y - n.y},
        {p.x + t.x + n.x, p.y + t.y + n.y},
        {p.x - t.x + n.x, p.y - t.y + n.y},
    };
    return builder_add_ccw(b, quad, 4U);
}

static sulfur_status emit_join(stroke_builder *b, sulfur_vec2d p,
                               sulfur_vec2d d0, sulfur_vec2d d1, double hw,
                               sulfur_line_join join, double miter_limit,
                               double tol)
{
    double cross = d0.x * d1.y - d0.y * d1.x;
    double dot = d0.x * d1.x + d0.y * d1.y;
    if (fabs(cross) <= 1e-9 && dot > 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec2d n0 = cross > 0.0
        ? (sulfur_vec2d){d0.y, -d0.x} : (sulfur_vec2d){-d0.y, d0.x};
    sulfur_vec2d n1 = cross > 0.0
        ? (sulfur_vec2d){d1.y, -d1.x} : (sulfur_vec2d){-d1.y, d1.x};
    if (fabs(cross) <= 1e-9 && dot < 0.0) {
        n0 = (sulfur_vec2d){-d0.y, d0.x};
        n1 = (sulfur_vec2d){-d1.y, d1.x};
    }
    sulfur_vec2d o0 = {p.x + n0.x * hw, p.y + n0.y * hw};
    sulfur_vec2d o1 = {p.x + n1.x * hw, p.y + n1.y * hw};

    if (join == SULFUR_LINE_JOIN_ROUND) {
        double a0 = atan2(n0.y, n0.x);
        double a1 = atan2(n1.y, n1.x);
        double diff = a1 - a0;
        while (diff <= -SULFUR_CURVE_PI) {
            diff += 2.0 * SULFUR_CURVE_PI;
        }
        while (diff > SULFUR_CURVE_PI) {
            diff -= 2.0 * SULFUR_CURVE_PI;
        }
        if (fabs(cross) <= 1e-9 && dot < 0.0) {
            diff = SULFUR_CURVE_PI;
        }
        return emit_round_fan(b, p, hw, a0, a0 + diff, tol);
    }

    if (join == SULFUR_LINE_JOIN_MITER) {
        double denom = 1.0 + (n0.x * n1.x + n0.y * n1.y);
        if (denom > 1e-9) {
            double miter_ratio_sq = 2.0 / denom;
            if (miter_ratio_sq <= miter_limit * miter_limit) {
                sulfur_vec2d m = {
                    p.x + (n0.x + n1.x) * (hw / denom),
                    p.y + (n0.y + n1.y) * (hw / denom),
                };
                sulfur_vec2d quad[4] = {p, o0, m, o1};
                return builder_add_ccw(b, quad, 4U);
            }
        }
    }

    sulfur_vec2d tri[3] = {p, o0, o1};
    return builder_add_ccw(b, tri, 3U);
}

static sulfur_status expand_subpath(stroke_builder *b, const sulfur_vec2d *pts,
                                    size_t count, bool closed,
                                    sulfur_vec2d fallback_dir,
                                    const sulfur_stroke_style_f64 *style,
                                    double hw, double tol)
{
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec2d *clean = malloc((count + 1U) * sizeof(*clean));
    if (clean == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t n = 0U;
    for (size_t i = 0U; i < count; ++i) {
        if (n == 0U || hypot(pts[i].x - clean[n - 1U].x,
                             pts[i].y - clean[n - 1U].y) > 1e-9) {
            clean[n++] = pts[i];
        }
    }
    if (closed && n > 1U &&
        hypot(clean[n - 1U].x - clean[0].x, clean[n - 1U].y - clean[0].y) <= 1e-9) {
        --n;
    }
    if (n <= 1U) {
        sulfur_vec2d p = clean[0];
        free(clean);
        return emit_degenerate_cap(b, p, fallback_dir, hw, style->cap, tol);
    }

    size_t seg_count = closed ? n : (n - 1U);
    sulfur_vec2d *dirs = malloc(seg_count * sizeof(*dirs));
    if (dirs == NULL) {
        free(clean);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0U; i < seg_count; ++i) {
        sulfur_vec2d a = clean[i];
        sulfur_vec2d c = clean[(i + 1U) % n];
        double len = hypot(c.x - a.x, c.y - a.y);
        dirs[i] = len > 1e-12
            ? (sulfur_vec2d){(c.x - a.x) / len, (c.y - a.y) / len}
            : (sulfur_vec2d){1.0, 0.0};
    }

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < seg_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_vec2d a = clean[i];
        sulfur_vec2d c = clean[(i + 1U) % n];
        sulfur_vec2d nx = {-dirs[i].y * hw, dirs[i].x * hw};
        sulfur_vec2d quad[4] = {
            {a.x - nx.x, a.y - nx.y},
            {c.x - nx.x, c.y - nx.y},
            {c.x + nx.x, c.y + nx.y},
            {a.x + nx.x, a.y + nx.y},
        };
        status = builder_add_ccw(b, quad, 4U);
    }
    for (size_t i = 1U; i < n - 1U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = emit_join(b, clean[i], dirs[i - 1U], dirs[i], hw,
                           style->join, style->miter_limit, tol);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (closed) {
            status = emit_join(b, clean[n - 1U], dirs[n - 2U], dirs[n - 1U],
                               hw, style->join, style->miter_limit, tol);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = emit_join(b, clean[0], dirs[n - 1U], dirs[0], hw,
                                   style->join, style->miter_limit, tol);
            }
        } else {
            sulfur_vec2d start_dir = {-dirs[0].x, -dirs[0].y};
            status = emit_cap(b, clean[0], start_dir, hw, style->cap, tol);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = emit_cap(b, clean[n - 1U], dirs[seg_count - 1U], hw,
                                  style->cap, tol);
            }
        }
    }
    free(dirs);
    free(clean);
    return status;
}

static sulfur_status expand_dashed_contour(stroke_builder *b,
                                           const sulfur_contour_f64 *contour,
                                           const double *dashes,
                                           size_t dash_len, double period,
                                           const sulfur_stroke_style_f64 *style,
                                           double hw, double tol)
{
    size_t n = contour->count;
    if (n == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t seg_total = contour->closed ? n : (n > 1U ? n - 1U : 0U);
    if (seg_total == 0U) {
        double phase = fmod(style->dash_offset, period);
        if (phase < 0.0) {
            phase += period;
        }
        size_t idx = 0U;
        while (idx + 1U < dash_len && phase >= dashes[idx] && dashes[idx] > 0.0) {
            phase -= dashes[idx++];
        }
        if ((idx & 1U) == 0U) {
            return emit_degenerate_cap(b, contour->points[0],
                (sulfur_vec2d){1.0, 0.0}, hw, style->cap, tol);
        }
        return SULFUR_STATUS_SUCCESS;
    }

    double phase = fmod(style->dash_offset, period);
    if (phase < 0.0) {
        phase += period;
    }
    size_t dash_idx = 0U;
    while (phase > 0.0) {
        if (phase < dashes[dash_idx]) {
            break;
        }
        phase -= dashes[dash_idx];
        dash_idx = (dash_idx + 1U) % dash_len;
    }
    double dash_rem = dashes[dash_idx] - phase;
    bool dash_on = (dash_idx & 1U) == 0U;

    sulfur_vec2d *sub = NULL;
    size_t sub_count = 0U;
    size_t sub_cap = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t s = 0U; s < seg_total && status == SULFUR_STATUS_SUCCESS; ++s) {
        sulfur_vec2d p0 = contour->points[s];
        sulfur_vec2d p1 = contour->points[(s + 1U) % n];
        double seg_len = hypot(p1.x - p0.x, p1.y - p0.y);
        if (seg_len <= 1e-12) {
            continue;
        }
        sulfur_vec2d dir = {(p1.x - p0.x) / seg_len, (p1.y - p0.y) / seg_len};
        double pos = 0.0;
        if (dash_on && sub_count == 0U) {
            status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, p0);
        }
        while (pos < seg_len && status == SULFUR_STATUS_SUCCESS) {
            if (dash_rem <= 1e-12) {
                if (dash_on && dashes[dash_idx] <= 1e-12) {
                    sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
                    status = emit_degenerate_cap(b, cur, dir, hw, style->cap, tol);
                } else if (dash_on && sub_count > 0U) {
                    status = expand_subpath(b, sub, sub_count, false, dir,
                                            style, hw, tol);
                    sub_count = 0U;
                }
                dash_idx = (dash_idx + 1U) % dash_len;
                dash_on = (dash_idx & 1U) == 0U;
                dash_rem = dashes[dash_idx];
                if (dash_on && dash_rem > 1e-12) {
                    sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
                    status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
                }
                continue;
            }
            double step = fmin(dash_rem, seg_len - pos);
            pos += step;
            dash_rem -= step;
            sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
            if (dash_on) {
                status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
            }
            if (dash_rem <= 1e-12) {
                if (dash_on && sub_count > 0U) {
                    status = expand_subpath(b, sub, sub_count, false, dir,
                                            style, hw, tol);
                    sub_count = 0U;
                }
                dash_idx = (dash_idx + 1U) % dash_len;
                dash_on = (dash_idx & 1U) == 0U;
                dash_rem = dashes[dash_idx];
                if (dash_on && pos < seg_len && dash_rem > 1e-12 &&
                    status == SULFUR_STATUS_SUCCESS) {
                    status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && dash_on && sub_count > 0U) {
        status = expand_subpath(b, sub, sub_count, false,
            (sulfur_vec2d){1.0, 0.0}, style, hw, tol);
    }
    free(sub);
    return status;
}

sulfur_status sulfur_stroke_expand_contours_f64(
    const sulfur_contour_f64 *input_contours, size_t input_count,
    const sulfur_stroke_style_f64 *style, sulfur_contour_f64 **out_contours,
    size_t *out_count, size_t max_points)
{
    if (out_contours == NULL || out_count == NULL || style == NULL ||
        (input_count != 0U && input_contours == NULL) ||
        !isfinite(style->width) || style->width < 0.0 ||
        !isfinite(style->miter_limit) || style->miter_limit < 1.0 ||
        !isfinite(style->dash_offset) || !isfinite(style->tolerance) ||
        style->tolerance <= 0.0 || max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out_contours = NULL;
    *out_count = 0U;
    if (input_count == 0U || style->width <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }

    double *dashes = NULL;
    size_t dash_len = 0U;
    double period = 0.0;
    if (style->dash_count > 0U) {
        if (style->dash_array == NULL || style->dash_count > 4096U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t i = 0U; i < style->dash_count; ++i) {
            if (!isfinite(style->dash_array[i]) || style->dash_array[i] < 0.0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            period += style->dash_array[i];
        }
        if (period > 1e-12) {
            size_t mult = (style->dash_count & 1U) != 0U ? 2U : 1U;
            dash_len = style->dash_count * mult;
            period *= (double)mult;
            dashes = malloc(dash_len * sizeof(*dashes));
            if (dashes == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (size_t i = 0U; i < dash_len; ++i) {
                dashes[i] = style->dash_array[i % style->dash_count];
            }
        }
    }

    stroke_builder builder = {.max_points = max_points};
    double hw = style->width * 0.5;
    double tol = style->tolerance;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t i = 0U; i < input_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (dash_len > 0U) {
            status = expand_dashed_contour(&builder, &input_contours[i],
                dashes, dash_len, period, style, hw, tol);
        } else {
            status = expand_subpath(&builder, input_contours[i].points,
                input_contours[i].count, input_contours[i].closed,
                (sulfur_vec2d){1.0, 0.0}, style, hw, tol);
        }
    }
    free(dashes);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_contours_free_f64(builder.contours, builder.count);
        return status;
    }
    *out_contours = builder.contours;
    *out_count = builder.count;
    return SULFUR_STATUS_SUCCESS;
}
#endif
