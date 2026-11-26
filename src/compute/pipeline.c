#include "compute_internal.h"

#include <stdlib.h>

sulfur_status sulfur_compute_prepare(sulfur_compute_program *program, sulfur_device *device,
                                      sulfur_compute_pipeline **pipeline)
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
    const VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1U,
        .pSetLayouts = &created->descriptor_layout,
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
    result = vkCreateShaderModule(device->logical, &shader_info, NULL, &shader);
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
        result = vkCreateComputePipelines(device->logical, VK_NULL_HANDLE, 1U,
                                           &pipeline_info, NULL, &created->handle);
    }
    if (shader != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device->logical, shader, NULL);
    }
    if (result != VK_SUCCESS) {
        (void)sulfur_compute_pipeline_destroy(created);
        const sulfur_status mapped = sulfur_vk_status(result);
        return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
    }

    if (program->binding_count != 0U) {
        VkDescriptorPoolSize pool_sizes[2] = {0};
        uint32_t pool_size_count = 0U;
        if (storage_count != 0U) {
            pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
                .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = storage_count,
            };
        }
        if (uniform_count != 0U) {
            pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
                .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = uniform_count,
            };
        }
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1U,
            .poolSizeCount = pool_size_count,
            .pPoolSizes = pool_sizes,
        };
        result = vkCreateDescriptorPool(device->logical, &pool_info, NULL,
                                        &created->descriptor_pool);
        if (result == VK_SUCCESS) {
            ++device->compute_descriptor_pool_creations;
            const VkDescriptorSetAllocateInfo set_info = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool = created->descriptor_pool,
                .descriptorSetCount = 1U,
                .pSetLayouts = &created->descriptor_layout,
            };
            result = vkAllocateDescriptorSets(device->logical, &set_info,
                                              &created->descriptor_set);
            if (result == VK_SUCCESS) {
                ++device->compute_descriptor_set_allocations;
            }
        }
        if (result != VK_SUCCESS) {
            (void)sulfur_compute_pipeline_destroy(created);
            const sulfur_status mapped = sulfur_vk_status(result);
            return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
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

sulfur_status sulfur_compute_pipeline_destroy(sulfur_compute_pipeline *pipeline)
{
    if (pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pipeline->executions != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_device *device = pipeline->device;
    if (pipeline->descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device->logical, pipeline->descriptor_pool, NULL);
    }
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
