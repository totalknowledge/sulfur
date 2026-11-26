#define _POSIX_C_SOURCE 200809L

#include "compute_internal.h"

#include <stdlib.h>

static sulfur_status sulfur_compute_vk_status(VkResult result)
{
    const sulfur_status mapped = sulfur_vk_status(result);
    return mapped == SULFUR_STATUS_INITIALIZATION_FAILED ? SULFUR_STATUS_COMPUTE_FAILED : mapped;
}

static double sulfur_compute_now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0.0;
    }
    return (double)time.tv_sec + (double)time.tv_nsec / 1.0e9;
}

static double sulfur_compute_duration(double started)
{
    const double finished = sulfur_compute_now();
    return started > 0.0 && finished >= started ? finished - started : 0.0;
}

sulfur_status sulfur_compute_submit(sulfur_compute_pipeline *pipeline,
                                     const sulfur_compute_dispatch *dispatch,
                                     sulfur_compute_execution **execution)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *execution = NULL;
    struct timespec started_at;
    if (clock_gettime(CLOCK_MONOTONIC, &started_at) != 0) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    sulfur_status status = sulfur_compute_validate_dispatch(pipeline, dispatch);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_device *device = pipeline->device;
    if (device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const double acquisition_started = sulfur_compute_now();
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
    if (count > device->compute_binding_capacity) {
        sulfur_buffer **buffers = calloc(count, sizeof(*buffers));
        VkDescriptorBufferInfo *buffer_infos = calloc(count, sizeof(*buffer_infos));
        VkWriteDescriptorSet *writes = calloc(count, sizeof(*writes));
        if (buffers == NULL || buffer_infos == NULL || writes == NULL) {
            free(buffers);
            free(buffer_infos);
            free(writes);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            goto failure;
        }
        free(device->compute_buffers);
        free(device->compute_buffer_infos);
        free(device->compute_writes);
        device->compute_buffers = buffers;
        device->compute_buffer_infos = buffer_infos;
        device->compute_writes = writes;
        device->compute_binding_capacity = count;
    }
    created->buffers = device->compute_buffers;
    created->timing.resource_acquisition_seconds =
        sulfur_compute_duration(acquisition_started);
    const double descriptor_started = sulfur_compute_now();
    if (count != 0U) {
        if (pipeline->submissions != 0U) {
            ++device->compute_descriptor_set_reuses;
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
            device->compute_buffer_infos[i] = (VkDescriptorBufferInfo){
                .buffer = buffer->handle,
                .offset = actual->offset,
                .range = actual->size,
            };
            device->compute_writes[i] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = pipeline->descriptor_set,
                .dstBinding = expected->binding,
                .descriptorCount = 1U,
                .descriptorType = expected->kind == SULFUR_COMPUTE_UNIFORM_BUFFER
                    ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &device->compute_buffer_infos[i],
            };
        }
        vkUpdateDescriptorSets(device->logical, count, device->compute_writes, 0U, NULL);
    }
    created->timing.descriptor_seconds = sulfur_compute_duration(descriptor_started);

    const double resource_started = sulfur_compute_now();
    VkResult result = VK_SUCCESS;
    if (device->compute_command_buffer == VK_NULL_HANDLE) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = device->command_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(device->logical, &command_info,
                                          &device->compute_command_buffer);
        if (result == VK_SUCCESS) {
            ++device->compute_command_buffer_allocations;
        }
    } else {
        result = vkResetCommandBuffer(device->compute_command_buffer, 0U);
        if (result == VK_SUCCESS) {
            ++device->compute_command_buffer_reuses;
        }
    }
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    if (device->compute_fence == VK_NULL_HANDLE) {
        const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        result = vkCreateFence(device->logical, &fence_info, NULL, &device->compute_fence);
        if (result != VK_SUCCESS) {
            status = sulfur_compute_vk_status(result);
            goto failure;
        }
        ++device->compute_fence_creations;
    } else {
        ++device->compute_fence_reuses;
    }
    if (pipeline->timestamp_bits != 0U && device->compute_query_pool == VK_NULL_HANDLE) {
        const VkQueryPoolCreateInfo query_info = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = 2U,
        };
        if (vkCreateQueryPool(device->logical, &query_info, NULL,
                              &device->compute_query_pool) == VK_SUCCESS) {
            ++device->compute_query_pool_creations;
        }
    } else if (device->compute_query_pool != VK_NULL_HANDLE) {
        ++device->compute_query_pool_reuses;
    }
    created->timing.resource_acquisition_seconds += sulfur_compute_duration(resource_started);

    const double recording_started = sulfur_compute_now();
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    result = vkBeginCommandBuffer(device->compute_command_buffer, &begin);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    const VkMemoryBarrier before = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(device->compute_command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0U, 1U, &before,
                         0U, NULL, 0U, NULL);
    if (device->compute_query_pool != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(device->compute_command_buffer, device->compute_query_pool, 0U, 2U);
        vkCmdWriteTimestamp(device->compute_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            device->compute_query_pool, 0U);
    }
    vkCmdBindPipeline(device->compute_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->handle);
    if (count != 0U) {
        vkCmdBindDescriptorSets(device->compute_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                pipeline->layout, 0U, 1U, &pipeline->descriptor_set,
                                0U, NULL);
    }
    if (dispatch->push_constant_size != 0U) {
        vkCmdPushConstants(device->compute_command_buffer, pipeline->layout,
                           VK_SHADER_STAGE_COMPUTE_BIT, 0U,
                           dispatch->push_constant_size, dispatch->push_constants);
    }
    vkCmdDispatch(device->compute_command_buffer, dispatch->workgroups[0],
                  dispatch->workgroups[1], dispatch->workgroups[2]);
    if (device->compute_query_pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(device->compute_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            device->compute_query_pool, 1U);
    }
    const VkMemoryBarrier after = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                         VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier(device->compute_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                         VK_PIPELINE_STAGE_HOST_BIT, 0U, 1U, &after,
                         0U, NULL, 0U, NULL);
    result = vkEndCommandBuffer(device->compute_command_buffer);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    created->timing.command_recording_seconds = sulfur_compute_duration(recording_started);
    if (clock_gettime(CLOCK_MONOTONIC, &created->submitted_at) != 0) {
        status = SULFUR_STATUS_COMPUTE_FAILED;
        goto failure;
    }
    const double submission_started = sulfur_compute_now();
    result = vkResetFences(device->logical, 1U, &device->compute_fence);
    if (result != VK_SUCCESS) {
        status = sulfur_compute_vk_status(result);
        goto failure;
    }
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U,
        .pCommandBuffers = &device->compute_command_buffer,
    };
    result = vkQueueSubmit(device->queue, 1U, &submit, device->compute_fence);
    if (result != VK_SUCCESS) {
        status = result == VK_ERROR_DEVICE_LOST ? SULFUR_STATUS_DEVICE_LOST :
                 SULFUR_STATUS_COMPUTE_FAILED;
        goto failure;
    }
    created->timing.queue_submission_seconds = sulfur_compute_duration(submission_started);
    created->completed = false;
    device->active_compute = created;
    ++device->compute_submissions;
    ++pipeline->submissions;
    struct timespec prepared_at;
    if (clock_gettime(CLOCK_MONOTONIC, &prepared_at) == 0) {
        created->timing.preparation_seconds =
            (double)(prepared_at.tv_sec - started_at.tv_sec) +
            (double)(prepared_at.tv_nsec - started_at.tv_nsec) / 1.0e9;
    }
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
        const double wait_started = sulfur_compute_now();
        VkResult result = vkWaitForFences(device->logical, 1U, &device->compute_fence,
                                          VK_TRUE, UINT64_MAX);
        execution->timing.fence_wait_seconds = sulfur_compute_duration(wait_started);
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
            device->compute_query_pool != VK_NULL_HANDLE) {
            const double timestamp_started = sulfur_compute_now();
            uint64_t timestamps[2] = {0};
            result = vkGetQueryPoolResults(device->logical, device->compute_query_pool, 0U, 2U,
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
            execution->timing.timestamp_read_seconds =
                sulfur_compute_duration(timestamp_started);
        }
        execution->completed = true;
        device->active_compute = NULL;
        for (uint32_t i = 0U; i < execution->buffer_count; ++i) {
            if (execution->buffers[i] != NULL) {
                sulfur_buffer_release_compute(execution->buffers[i]);
                execution->buffers[i] = NULL;
            }
        }
        execution->buffers = NULL;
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
    for (uint32_t i = 0U; i < execution->buffer_count; ++i) {
        if (execution->buffers != NULL && execution->buffers[i] != NULL) {
            sulfur_buffer_release_compute(execution->buffers[i]);
            execution->buffers[i] = NULL;
        }
    }
    --execution->pipeline->executions;
    free(execution);
    return status;
}

sulfur_status sulfur_compute_execute(sulfur_compute_pipeline *pipeline,
                                      const sulfur_compute_dispatch *dispatch,
                                      sulfur_compute_timing *timing)
{
    struct timespec started_at;
    if (clock_gettime(CLOCK_MONOTONIC, &started_at) != 0) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    sulfur_compute_execution *execution = NULL;
    sulfur_status status = sulfur_compute_submit(pipeline, dispatch, &execution);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_compute_wait(execution, timing);
    const double cleanup_started = sulfur_compute_now();
    const sulfur_status cleanup = sulfur_compute_execution_destroy(execution);
    if (timing != NULL) {
        timing->cleanup_seconds = sulfur_compute_duration(cleanup_started);
        struct timespec finished_at;
        if (clock_gettime(CLOCK_MONOTONIC, &finished_at) == 0) {
            timing->complete_host_seconds =
                (double)(finished_at.tv_sec - started_at.tv_sec) +
                (double)(finished_at.tv_nsec - started_at.tv_nsec) / 1.0e9;
        }
    }
    return status != SULFUR_STATUS_SUCCESS ? status : cleanup;
}

sulfur_status sulfur_compute_device_stats(const sulfur_device *device,
                                          sulfur_compute_resource_stats *stats)
{
    if (device == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stats = (sulfur_compute_resource_stats){
        .descriptor_pool_creations = device->compute_descriptor_pool_creations,
        .descriptor_set_allocations = device->compute_descriptor_set_allocations,
        .descriptor_set_reuses = device->compute_descriptor_set_reuses,
        .command_buffer_allocations = device->compute_command_buffer_allocations,
        .command_buffer_reuses = device->compute_command_buffer_reuses,
        .fence_creations = device->compute_fence_creations,
        .fence_reuses = device->compute_fence_reuses,
        .query_pool_creations = device->compute_query_pool_creations,
        .query_pool_reuses = device->compute_query_pool_reuses,
        .submissions = device->compute_submissions,
    };
    return SULFUR_STATUS_SUCCESS;
}
