#include "compute_internal.h"

#include <stdlib.h>

static sulfur_status grow_pipeline_descriptors(sulfur_compute_pipeline *pipeline, uint32_t add_sets)
{
    sulfur_device *device = pipeline->device;
    if (add_sets == 0U || add_sets > UINT32_MAX - pipeline->descriptor_set_capacity) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    VkDescriptorPoolSize pool_sizes[2] = {0};
    uint32_t pool_size_count = 0U;
    if (pipeline->storage_binding_count != 0U) {
        pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = pipeline->storage_binding_count * add_sets,
        };
    }
    if (pipeline->uniform_binding_count != 0U) {
        pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
            .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = pipeline->uniform_binding_count * add_sets,
        };
    }
    const VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = add_sets,
        .poolSizeCount = pool_size_count,
        .pPoolSizes = pool_sizes,
    };
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkResult result = vkCreateDescriptorPool(device->logical, &pool_info, NULL, &pool);
    if (result != VK_SUCCESS) {
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }
    VkDescriptorSetLayout *layouts = calloc(add_sets, sizeof(*layouts));
    VkDescriptorPool *new_pools = realloc(
        pipeline->descriptor_pools,
        (size_t)(pipeline->descriptor_pool_count + 1U) * sizeof(*new_pools));
    if (new_pools != NULL) {
        pipeline->descriptor_pools = new_pools;
    }
    VkDescriptorSet *new_sets = realloc(
        pipeline->descriptor_sets,
        (size_t)(pipeline->descriptor_set_capacity + add_sets) * sizeof(*new_sets));
    if (new_sets != NULL) {
        pipeline->descriptor_sets = new_sets;
    }
    if (layouts == NULL || new_pools == NULL || new_sets == NULL) {
        free(layouts);
        vkDestroyDescriptorPool(device->logical, pool, NULL);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < add_sets; ++i) {
        layouts[i] = pipeline->descriptor_layout;
    }
    const VkDescriptorSetAllocateInfo set_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool,
        .descriptorSetCount = add_sets,
        .pSetLayouts = layouts,
    };
    result = vkAllocateDescriptorSets(device->logical, &set_info,
                                      pipeline->descriptor_sets + pipeline->descriptor_set_capacity);
    free(layouts);
    if (result != VK_SUCCESS) {
        vkDestroyDescriptorPool(device->logical, pool, NULL);
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }
    pipeline->descriptor_pools[pipeline->descriptor_pool_count++] = pool;
    pipeline->descriptor_set_capacity += add_sets;
    ++device->compute_descriptor_pool_creations;
    device->compute_descriptor_set_allocations += add_sets;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_compute_pipeline_acquire_set(sulfur_compute_pipeline *pipeline,
                                                  VkDescriptorSet *set_out,
                                                  bool *reused_out)
{
    if (pipeline->descriptor_set_cursor >= pipeline->descriptor_set_capacity) {
        const uint32_t add = pipeline->descriptor_set_capacity < 8U
            ? 8U : pipeline->descriptor_set_capacity;
        const sulfur_status status = grow_pipeline_descriptors(pipeline, add);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        *set_out = pipeline->descriptor_sets[pipeline->descriptor_set_cursor++];
        *reused_out = false;
        return SULFUR_STATUS_SUCCESS;
    }
    *set_out = pipeline->descriptor_sets[pipeline->descriptor_set_cursor++];
    *reused_out = pipeline->submissions != 0U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_compute_prepare(sulfur_compute_program *program, sulfur_compute_pipeline **pipeline)
{
    if (pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pipeline = NULL;
    if (program == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_compute_pipeline *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->program = program;
    ++program->pipelines;
    *pipeline = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_compute_prepare_with_images(sulfur_compute_program *program, sulfur_device *device,
    VkDescriptorSetLayout image_layout, sulfur_compute_pipeline **pipeline)
{
    if (program == NULL || device == NULL || pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pipeline = NULL;
    if (!device->info->queue_families[device->queue_family].compute ||
        !sulfur_compute_features_supported(program->required_features,
                                            device->enabled_features)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.limits;
    uint32_t invocations = 1U;
    for (uint32_t dimension = 0U; dimension < 3U; ++dimension) {
        if (program->local_size[dimension] > limits->maxComputeWorkGroupSize[dimension] ||
            program->local_size[dimension] > limits->maxComputeWorkGroupInvocations / invocations) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        invocations *= program->local_size[dimension];
    }
    if (program->shared_memory_bytes > limits->maxComputeSharedMemorySize ||
        program->push_constant_size > limits->maxPushConstantsSize) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t storage_count = 0U;
    uint32_t uniform_count = 0U;
    for (uint32_t i = 0U; i < program->binding_count; ++i) {
        if (program->bindings[i].kind == SULFUR_COMPUTE_STORAGE_BUFFER) {
            ++storage_count;
        } else {
            ++uniform_count;
        }
    }
    if (storage_count > limits->maxPerStageDescriptorStorageBuffers ||
        storage_count > limits->maxDescriptorSetStorageBuffers ||
        uniform_count > limits->maxPerStageDescriptorUniformBuffers ||
        uniform_count > limits->maxDescriptorSetUniformBuffers) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_compute_pipeline *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->program = program;
    created->device = device;
    ++program->pipelines;
    ++device->active_pipelines;
    VkDescriptorSetLayoutBinding *layout_bindings = NULL;
    if (program->binding_count != 0U) {
        layout_bindings = calloc(program->binding_count, sizeof(*layout_bindings));
        if (layout_bindings == NULL) {
            (void)sulfur_compute_pipeline_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0U; i < program->binding_count; ++i) {
            layout_bindings[i] = (VkDescriptorSetLayoutBinding){
                .binding = program->bindings[i].binding,
                .descriptorType = program->bindings[i].kind == SULFUR_COMPUTE_UNIFORM_BUFFER
                    ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1U,
                .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            };
        }
    }
    const VkDescriptorSetLayoutCreateInfo descriptor_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = program->binding_count,
        .pBindings = layout_bindings,
    };
    VkResult result = vkCreateDescriptorSetLayout(device->logical, &descriptor_info,
                                                   NULL, &created->descriptor_layout);
    free(layout_bindings);
    if (result != VK_SUCCESS) {
        (void)sulfur_compute_pipeline_destroy(created);
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }
    const VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0U,
        .size = program->push_constant_size,
    };
    const VkDescriptorSetLayout layouts[] = {created->descriptor_layout, image_layout};
    const VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = image_layout == VK_NULL_HANDLE ? 1U : 2U,
        .pSetLayouts = layouts,
        .pushConstantRangeCount = program->push_constant_size != 0U ? 1U : 0U,
        .pPushConstantRanges = program->push_constant_size != 0U ? &push_range : NULL,
    };
    result = vkCreatePipelineLayout(device->logical, &layout_info, NULL, &created->layout);
    if (result != VK_SUCCESS) {
        (void)sulfur_compute_pipeline_destroy(created);
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }
    const VkShaderModuleCreateInfo shader_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = program->word_count * sizeof(uint32_t),
        .pCode = program->words,
    };
    VkShaderModule shader = VK_NULL_HANDLE;
    struct sulfur_cache_entry *shader_entry = NULL;
    result = sulfur_device_acquire_shader(device, &shader_info, &shader, &shader_entry);
    if (result == VK_SUCCESS) {
        const VkComputePipelineCreateInfo pipeline_info = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = shader,
                .pName = program->entry_point,
            },
            .layout = created->layout,
        };
        result = vkCreateComputePipelines(device->logical, sulfur_device_pipeline_cache(device), 1U,
                                           &pipeline_info, NULL, &created->handle);
    }
    if (shader != VK_NULL_HANDLE) {
        sulfur_device_release_shader(device, shader, shader_entry);
    }
    if (result != VK_SUCCESS) {
        (void)sulfur_compute_pipeline_destroy(created);
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }

    created->storage_binding_count = storage_count;
    created->uniform_binding_count = uniform_count;
    if (program->binding_count != 0U) {
        const sulfur_status desc_status = grow_pipeline_descriptors(created, 1U);
        if (desc_status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_compute_pipeline_destroy(created);
            return desc_status;
        }
    }

    uint32_t family_count = device->queue_family + 1U;
    VkQueueFamilyProperties families[SULFUR_DEVICE_MAX_QUEUE_FAMILIES] = {0};
    vkGetPhysicalDeviceQueueFamilyProperties(device->physical, &family_count, families);
    created->timestamp_bits = families[device->queue_family].timestampValidBits;
    created->timestamp_period = limits->timestampPeriod;
    *pipeline = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_compute_prepare_on_device(sulfur_compute_program *program, sulfur_device *device,
    sulfur_compute_pipeline **pipeline)
{
    return sulfur_compute_prepare_with_images(program, device, VK_NULL_HANDLE, pipeline);
}

sulfur_status sulfur_compute_pipeline_destroy(sulfur_compute_pipeline *pipeline)
{
    if (pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pipeline->executions != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (pipeline->device == NULL) {
        if (pipeline->prepared != NULL) {
            sulfur_device *owned = pipeline->prepared->device;
            (void)sulfur_compute_pipeline_destroy(pipeline->prepared);
            (void)sulfur_device_close(owned);
        }
        --pipeline->program->pipelines;
        free(pipeline);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_device *device = pipeline->device;
    for (uint32_t i = 0U; i < pipeline->descriptor_pool_count; ++i) {
        if (pipeline->descriptor_pools[i] != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device->logical, pipeline->descriptor_pools[i], NULL);
        }
    }
    free(pipeline->descriptor_pools);
    free(pipeline->descriptor_sets);
    if (pipeline->handle != VK_NULL_HANDLE) {
        vkDestroyPipeline(device->logical, pipeline->handle, NULL);
    }
    if (pipeline->layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device->logical, pipeline->layout, NULL);
    }
    if (pipeline->descriptor_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device->logical, pipeline->descriptor_layout, NULL);
    }
    --pipeline->program->pipelines;
    --device->active_pipelines;
    free(pipeline);
    return SULFUR_STATUS_SUCCESS;
}
