#define _POSIX_C_SOURCE 200809L

#include "compute_internal.h"

#include <stdlib.h>

static sulfur_status sulfur_compute_vk_status(VkResult result)
{
    const sulfur_status mapped = sulfur_vk_status(result);
    return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
}

sulfur_status sulfur_compute_submit(sulfur_compute_pipeline *pipeline,
                                     const sulfur_compute_dispatch *dispatch,
                                     sulfur_compute_execution **execution)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *execution = NULL;
    sulfur_status status = sulfur_compute_validate_dispatch(pipeline, dispatch);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_device *device = pipeline->device;
    if (device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_compute_execution *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->pipeline = pipeline;
    created->completed = true;
    created->result = SULFUR_STATUS_SUCCESS;
    ++pipeline->executions;
    const uint32_t count = pipeline->program->binding_count;
    created->buffer_count = count;
    if (count != 0U) {
        created->buffers = calloc(count, sizeof(*created->buffers));
        if (created->buffers == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            goto failure;
        }
    }
    VkDescriptorPoolSize pool_sizes[2] = {0};
    uint32_t pool_size_count = 0U;
    uint32_t storage_count = 0U;
    uint32_t uniform_count = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        if (pipeline->program->bindings[i].kind == SULFUR_COMPUTE_STORAGE_BUFFER) {
            ++storage_count;
        } else {
            ++uniform_count;
        }
    }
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
    if (count != 0U) {
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1U,
            .poolSizeCount = pool_size_count,
            .pPoolSizes = pool_sizes,
        };
        VkResult result = vkCreateDescriptorPool(device->logical, &pool_info,
                                                  NULL, &created->descriptor_pool);
        if (result != VK_SUCCESS) {
            status = sulfur_compute_vk_status(result);
            goto failure;
        }
        const VkDescriptorSetAllocateInfo set_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = created->descriptor_pool,
            .descriptorSetCount = 1U,
            .pSetLayouts = &pipeline->descriptor_layout,
        };
        result = vkAllocateDescriptorSets(device->logical, &set_info, &created->descriptor_set);
        if (result != VK_SUCCESS) {
            status = sulfur_compute_vk_status(result);
            goto failure;
        }
        VkDescriptorBufferInfo *buffer_infos = calloc(count, sizeof(*buffer_infos));
        VkWriteDescriptorSet *writes = calloc(count, sizeof(*writes));
        if (buffer_infos == NULL || writes == NULL) {
            free(buffer_infos);
            free(writes);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            goto failure;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            const sulfur_compute_binding_desc *expected = &pipeline->program->bindings[i];
            const sulfur_compute_buffer_binding *actual = NULL;
            for (uint32_t j = 0U; j < count; ++j) {
                if (dispatch->bindings[j].binding == expected->binding) {
                    actual = &dispatch->bindings[j];
                    break;
                }
            }
            sulfur_buffer *buffer = actual->buffer;
            created->buffers[i] = buffer;
            ++buffer->compute_references;
            buffer_infos[i] = (VkDescriptorBufferInfo){
                .buffer = buffer->handle,
                .offset = actual->offset,
                .range = actual->size,
            };
            writes[i] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = created->descriptor_set,
                .dstBinding = expected->binding,
                .descriptorCount = 1U,
                .descriptorType = expected->kind == SULFUR_COMPUTE_UNIFORM_BUFFER
                    ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &buffer_infos[i],
            };
        }
        vkUpdateDescriptorSets(device->logical, count, writes, 0U, NULL);
        free(buffer_infos);
        free(writes);
    }

    const VkCommandBufferAllocateInfo command_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = device->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1U,
    };
    VkResult result = vkAllocateCommandBuffers(device->logical, &command_info,
                                                &created->command_buffer);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    result = vkCreateFence(device->logical, &fence_info, NULL, &created->fence);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    if (pipeline->timestamp_bits != 0U) {
        const VkQueryPoolCreateInfo query_info = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = 2U,
        };
        (void)vkCreateQueryPool(device->logical, &query_info, NULL, &created->query_pool);
    }

    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    result = vkBeginCommandBuffer(created->command_buffer, &begin);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    const VkMemoryBarrier before = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(created->command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0U, 1U, &before,
                         0U, NULL, 0U, NULL);
    if (created->query_pool != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(created->command_buffer, created->query_pool, 0U, 2U);
        vkCmdWriteTimestamp(created->command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            created->query_pool, 0U);
    }
    vkCmdBindPipeline(created->command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->handle);
    if (count != 0U) {
        vkCmdBindDescriptorSets(created->command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                pipeline->layout, 0U, 1U, &created->descriptor_set,
                                0U, NULL);
    }
    if (dispatch->push_constant_size != 0U) {
        vkCmdPushConstants(created->command_buffer, pipeline->layout,
                           VK_SHADER_STAGE_COMPUTE_BIT, 0U,
                           dispatch->push_constant_size, dispatch->push_constants);
    }
    vkCmdDispatch(created->command_buffer, dispatch->workgroups[0],
                  dispatch->workgroups[1], dispatch->workgroups[2]);
    if (created->query_pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(created->command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            created->query_pool, 1U);
    }
    const VkMemoryBarrier after = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                         VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier(created->command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                         VK_PIPELINE_STAGE_HOST_BIT, 0U, 1U, &after,
                         0U, NULL, 0U, NULL);
    result = vkEndCommandBuffer(created->command_buffer);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &created->submitted_at) != 0) {
        status = SULFUR_STATUS_COMPUTE_FAILED;
        goto failure;
    }
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U,
        .pCommandBuffers = &created->command_buffer,
    };
    result = vkQueueSubmit(device->queue, 1U, &submit, created->fence);
    if (result != VK_SUCCESS) {
        status = result == VK_ERROR_DEVICE_LOST ? SULFUR_STATUS_DEVICE_LOST :
                 SULFUR_STATUS_COMPUTE_FAILED;
        goto failure;
    }
    created->completed = false;
    device->active_compute = created;
    *execution = created;
    return SULFUR_STATUS_SUCCESS;

failure:
    (void)sulfur_compute_execution_destroy(created);
    return status;
}

sulfur_status sulfur_compute_wait(sulfur_compute_execution *execution,
                                   sulfur_compute_timing *timing)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!execution->completed) {
        sulfur_device *device = execution->pipeline->device;
        VkResult result = vkWaitForFences(device->logical, 1U, &execution->fence,
                                          VK_TRUE, UINT64_MAX);
        execution->result = result == VK_SUCCESS ? SULFUR_STATUS_SUCCESS :
                            result == VK_ERROR_DEVICE_LOST ? SULFUR_STATUS_DEVICE_LOST :
                            SULFUR_STATUS_COMPUTE_FAILED;
        struct timespec finished_at;
        if (clock_gettime(CLOCK_MONOTONIC, &finished_at) == 0) {
            execution->timing.host_seconds =
                (double)(finished_at.tv_sec - execution->submitted_at.tv_sec) +
                (double)(finished_at.tv_nsec - execution->submitted_at.tv_nsec) / 1.0e9;
        } else if (execution->result == SULFUR_STATUS_SUCCESS) {
            execution->result = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (execution->result == SULFUR_STATUS_SUCCESS &&
            execution->query_pool != VK_NULL_HANDLE) {
            uint64_t timestamps[2] = {0};
            result = vkGetQueryPoolResults(device->logical, execution->query_pool, 0U, 2U,
                                           sizeof(timestamps), timestamps, sizeof(uint64_t),
                                           VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            if (result == VK_SUCCESS) {
                execution->timing.device_seconds = sulfur_compute_timestamp_seconds(
                    timestamps[0], timestamps[1], execution->pipeline->timestamp_bits,
                    execution->pipeline->timestamp_period);
                execution->timing.device_time_available = true;
            } else if (result == VK_ERROR_DEVICE_LOST) {
                execution->result = SULFUR_STATUS_DEVICE_LOST;
            }
        }
        execution->completed = true;
        device->active_compute = NULL;
        for (uint32_t i = 0U; i < execution->buffer_count; ++i) {
            if (execution->buffers[i] != NULL) {
                sulfur_buffer_release_compute(execution->buffers[i]);
                execution->buffers[i] = NULL;
            }
        }
    }
    if (timing != NULL) {
        *timing = execution->timing;
    }
    return execution->result;
}

sulfur_status sulfur_compute_execution_destroy(sulfur_compute_execution *execution)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_compute_wait(execution, NULL);
    sulfur_device *device = execution->pipeline->device;
    for (uint32_t i = 0U; i < execution->buffer_count; ++i) {
        if (execution->buffers != NULL && execution->buffers[i] != NULL) {
            sulfur_buffer_release_compute(execution->buffers[i]);
        }
    }
    if (execution->query_pool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device->logical, execution->query_pool, NULL);
    }
    if (execution->fence != VK_NULL_HANDLE) {
        vkDestroyFence(device->logical, execution->fence, NULL);
    }
    if (execution->command_buffer != VK_NULL_HANDLE) {
        vkFreeCommandBuffers(device->logical, device->command_pool, 1U,
                             &execution->command_buffer);
    }
    if (execution->descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device->logical, execution->descriptor_pool, NULL);
    }
    free(execution->buffers);
    --execution->pipeline->executions;
    free(execution);
    return status;
}

sulfur_status sulfur_compute_execute(sulfur_compute_pipeline *pipeline,
                                      const sulfur_compute_dispatch *dispatch,
                                      sulfur_compute_timing *timing)
{
    sulfur_compute_execution *execution = NULL;
    sulfur_status status = sulfur_compute_submit(pipeline, dispatch, &execution);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_compute_wait(execution, timing);
    const sulfur_status cleanup = sulfur_compute_execution_destroy(execution);
    return status != SULFUR_STATUS_SUCCESS ? status : cleanup;
}
