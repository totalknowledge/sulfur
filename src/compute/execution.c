#define _POSIX_C_SOURCE 200809L

#include "compute_internal.h"

#include <stdlib.h>
#include <string.h>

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

static bool stage_bindings_match(const sulfur_compute_stage *a, const sulfur_compute_stage *b)
{
    if (a->pipeline != b->pipeline || a->dispatch.binding_count != b->dispatch.binding_count) {
        return false;
    }
    const sulfur_compute_program *program = a->pipeline->program;
    for (uint32_t i = 0U; i < program->binding_count; ++i) {
        const uint32_t slot = program->bindings[i].binding;
        const sulfur_compute_buffer_binding *ba = NULL;
        const sulfur_compute_buffer_binding *bb = NULL;
        for (uint32_t j = 0U; j < a->dispatch.binding_count; ++j) {
            if (a->dispatch.bindings[j].binding == slot) {
                ba = &a->dispatch.bindings[j];
            }
            if (b->dispatch.bindings[j].binding == slot) {
                bb = &b->dispatch.bindings[j];
            }
        }
        if (ba == NULL || bb == NULL || ba->buffer != bb->buffer ||
            ba->offset != bb->offset || ba->size != bb->size) {
            return false;
        }
    }
    return true;
}

static sulfur_status submit_prepared_batch(const sulfur_compute_batch *batch, const sulfur_compute_images *images,
    sulfur_compute_execution **execution)
{
    if (batch == NULL || execution == NULL || batch->stage_count == 0U || batch->stages == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *execution = NULL;
    struct timespec started_at;
    if (clock_gettime(CLOCK_MONOTONIC, &started_at) != 0) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }

    sulfur_device *device = NULL;
    uint32_t total_bindings = 0U;
    for (uint32_t s = 0U; s < batch->stage_count; ++s) {
        const sulfur_compute_stage *stage = &batch->stages[s];
        if ((stage->dependencies & ~SULFUR_COMPUTE_DEPENDENCY_ALL) != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_status st = sulfur_compute_validate_dispatch(stage->pipeline, &stage->dispatch);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        if (device == NULL) {
            device = stage->pipeline->device;
        } else if (stage->pipeline->device != device) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const uint32_t bcount = stage->pipeline->program->binding_count;
        if (bcount > UINT32_MAX - total_bindings) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        total_bindings += bcount;
    }
    if (device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }

    const double acquisition_started = sulfur_compute_now();
    sulfur_compute_execution *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->device = device;
    created->completed = true;
    created->result = SULFUR_STATUS_SUCCESS;
    created->stage_count = batch->stage_count;
    created->measure_stages = batch->measure_stages;
    created->timestamp_bits = batch->stages[0].pipeline->timestamp_bits;
    created->timestamp_period = batch->stages[0].pipeline->timestamp_period;
    created->timing.stage_count = batch->stage_count;

    created->pipelines = calloc(batch->stage_count, sizeof(*created->pipelines));
    VkDescriptorSet *stage_sets = calloc(batch->stage_count, sizeof(*stage_sets));
    if (created->pipelines == NULL || stage_sets == NULL) {
        free(stage_sets);
        (void)sulfur_compute_execution_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (batch->measure_stages) {
        created->stage_device_seconds = calloc(batch->stage_count, sizeof(double));
        if (created->stage_device_seconds == NULL) {
            free(stage_sets);
            (void)sulfur_compute_execution_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }

    for (uint32_t s = 0U; s < batch->stage_count; ++s) {
        sulfur_compute_pipeline *pipe = batch->stages[s].pipeline;
        bool seen = false;
        for (uint32_t i = 0U; i < created->pipeline_count; ++i) {
            if (created->pipelines[i] == pipe) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            created->pipelines[created->pipeline_count++] = pipe;
            ++pipe->executions;
            pipe->descriptor_set_cursor = 0U;
        }
    }

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (total_bindings > device->compute_binding_capacity) {
        sulfur_buffer **buffers = calloc(total_bindings, sizeof(*buffers));
        VkDescriptorBufferInfo *buffer_infos = calloc(total_bindings, sizeof(*buffer_infos));
        VkWriteDescriptorSet *writes = calloc(total_bindings, sizeof(*writes));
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
        device->compute_binding_capacity = total_bindings;
    }
    created->buffers = device->compute_buffers;
    created->timing.resource_acquisition_seconds = sulfur_compute_duration(acquisition_started);

    const double descriptor_started = sulfur_compute_now();
    uint32_t write_count = 0U;
    uint32_t buf_cursor = 0U;
    bool writes_vertices = false;
    for (uint32_t s = 0U; s < batch->stage_count; ++s) {
        const sulfur_compute_stage *stage = &batch->stages[s];
        sulfur_compute_pipeline *pipe = stage->pipeline;
        const uint32_t count = pipe->program->binding_count;
        if (count == 0U) {
            continue;
        }
        VkDescriptorSet reused_in_batch = VK_NULL_HANDLE;
        for (uint32_t prev = 0U; prev < s; ++prev) {
            if (stage_sets[prev] != VK_NULL_HANDLE &&
                stage_bindings_match(&batch->stages[prev], stage)) {
                reused_in_batch = stage_sets[prev];
                break;
            }
        }
        if (reused_in_batch != VK_NULL_HANDLE) {
            stage_sets[s] = reused_in_batch;
            ++device->compute_descriptor_set_reuses;
            continue;
        }
        bool reused = false;
        status = sulfur_compute_pipeline_acquire_set(pipe, &stage_sets[s], &reused);
        if (status != SULFUR_STATUS_SUCCESS) {
            goto failure;
        }
        if (reused) {
            ++device->compute_descriptor_set_reuses;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            const sulfur_compute_binding_desc *expected = &pipe->program->bindings[i];
            const sulfur_compute_buffer_binding *actual = NULL;
            for (uint32_t j = 0U; j < count; ++j) {
                if (stage->dispatch.bindings[j].binding == expected->binding) {
                    actual = &stage->dispatch.bindings[j];
                    break;
                }
            }
            sulfur_buffer *buffer = actual->buffer;
            writes_vertices |= (expected->access & SULFUR_COMPUTE_WRITE) != 0U &&
                (buffer->usage & SULFUR_BUFFER_VERTEX) != 0U;
            created->buffers[buf_cursor++] = buffer;
            created->buffer_count = buf_cursor;
            ++buffer->compute_references;
            device->compute_buffer_infos[write_count] = (VkDescriptorBufferInfo){
                .buffer = buffer->handle,
                .offset = actual->offset,
                .range = actual->size,
            };
            device->compute_writes[write_count] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = stage_sets[s],
                .dstBinding = expected->binding,
                .descriptorCount = 1U,
                .descriptorType = expected->kind == SULFUR_COMPUTE_UNIFORM_BUFFER
                    ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &device->compute_buffer_infos[write_count],
            };
            ++write_count;
        }
    }
    if (write_count != 0U) {
        vkUpdateDescriptorSets(device->logical, write_count, device->compute_writes, 0U, NULL);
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
    const uint32_t needed_queries = batch->measure_stages ? (2U * batch->stage_count) : 2U;
    if (created->timestamp_bits != 0U) {
        if (device->compute_query_pool == VK_NULL_HANDLE ||
            device->compute_query_capacity < needed_queries) {
            if (device->compute_query_pool != VK_NULL_HANDLE) {
                vkDestroyQueryPool(device->logical, device->compute_query_pool, NULL);
                device->compute_query_pool = VK_NULL_HANDLE;
                device->compute_query_capacity = 0U;
            }
            const VkQueryPoolCreateInfo query_info = {
                .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP,
                .queryCount = needed_queries,
            };
            if (vkCreateQueryPool(device->logical, &query_info, NULL,
                                  &device->compute_query_pool) == VK_SUCCESS) {
                device->compute_query_capacity = needed_queries;
                ++device->compute_query_pool_creations;
            }
        } else {
            ++device->compute_query_pool_reuses;
        }
        if (device->compute_query_pool != VK_NULL_HANDLE) {
            created->query_count = needed_queries;
        }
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
                         0U, NULL, images != NULL ? images->count : 0U, images != NULL ? images->before : NULL);
    if (created->query_count != 0U) {
        vkCmdResetQueryPool(device->compute_command_buffer, device->compute_query_pool,
                            0U, created->query_count);
        if (!batch->measure_stages) {
            vkCmdWriteTimestamp(device->compute_command_buffer,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                device->compute_query_pool, 0U);
        }
    }

    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    uint32_t barrier_count = 0U;
    for (uint32_t s = 0U; s < batch->stage_count; ++s) {
        const sulfur_compute_stage *stage = &batch->stages[s];
        sulfur_compute_pipeline *pipe = stage->pipeline;
        if (s > 0U && stage->dependencies != SULFUR_COMPUTE_DEPENDENCY_NONE) {
            VkAccessFlags src_access = 0U;
            VkAccessFlags dst_access = 0U;
            if ((stage->dependencies & SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE) != 0U) {
                src_access |= VK_ACCESS_SHADER_WRITE_BIT;
                dst_access |= VK_ACCESS_SHADER_READ_BIT;
            }
            if ((stage->dependencies & SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_WRITE) != 0U) {
                src_access |= VK_ACCESS_SHADER_WRITE_BIT;
                dst_access |= VK_ACCESS_SHADER_WRITE_BIT;
            }
            const bool need_mem_barrier = src_access != 0U || dst_access != 0U;
            const VkMemoryBarrier dep_barrier = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .srcAccessMask = src_access,
                .dstAccessMask = dst_access,
            };
            vkCmdPipelineBarrier(device->compute_command_buffer,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0U,
                                 need_mem_barrier ? 1U : 0U,
                                 need_mem_barrier ? &dep_barrier : NULL,
                                 0U, NULL, 0U, NULL);
            ++barrier_count;
        }
        if (created->query_count != 0U && batch->measure_stages) {
            vkCmdWriteTimestamp(device->compute_command_buffer,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                device->compute_query_pool, 2U * s);
        }
        if (pipe->handle != bound_pipeline) {
            vkCmdBindPipeline(device->compute_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                              pipe->handle);
            bound_pipeline = pipe->handle;
        }
        if (stage_sets[s] != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(device->compute_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    pipe->layout, 0U, 1U, &stage_sets[s], 0U, NULL);
        }
        if (images != NULL) {
            vkCmdBindDescriptorSets(device->compute_command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                pipe->layout, 1U, 1U, &images->descriptors, 0U, NULL);
        }
        if (stage->dispatch.push_constant_size != 0U) {
            vkCmdPushConstants(device->compute_command_buffer, pipe->layout,
                               VK_SHADER_STAGE_COMPUTE_BIT, 0U,
                               stage->dispatch.push_constant_size, stage->dispatch.push_constants);
        }
        vkCmdDispatch(device->compute_command_buffer,
                      stage->dispatch.workgroups[0],
                      stage->dispatch.workgroups[1],
                      stage->dispatch.workgroups[2]);
        if (created->query_count != 0U && batch->measure_stages) {
            vkCmdWriteTimestamp(device->compute_command_buffer,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                device->compute_query_pool, 2U * s + 1U);
        }
    }
    created->timing.barrier_count = barrier_count;
    if (images != NULL && images->count != 0U) {
        vkCmdPipelineBarrier(device->compute_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0U, 0U, NULL, 0U, NULL, images->count, images->after);
    }

    if (created->query_count != 0U && !batch->measure_stages) {
        vkCmdWriteTimestamp(device->compute_command_buffer,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            device->compute_query_pool, 1U);
    }
    bool vertex_input = false;
    if (writes_vertices) {
        for (uint32_t i = 0U; i < device->info->queue_family_count; ++i) {
            const sulfur_queue_family family = device->info->queue_families[i];
            vertex_input |= family.index == device->queue_family && family.graphics;
        }
    }
    const VkMemoryBarrier after = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                         VK_ACCESS_HOST_READ_BIT | (vertex_input ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT : 0U),
    };
    vkCmdPipelineBarrier(device->compute_command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                         VK_PIPELINE_STAGE_HOST_BIT | (vertex_input ? VK_PIPELINE_STAGE_VERTEX_INPUT_BIT : 0U), 0U, 1U, &after,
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
    result = sulfur_device_queue_submit(device, 1U, &submit, device->compute_fence);
    if (result != VK_SUCCESS) {
        status = result == VK_ERROR_DEVICE_LOST ? SULFUR_STATUS_DEVICE_LOST :
                 SULFUR_STATUS_COMPUTE_FAILED;
        goto failure;
    }
    created->timing.queue_submission_seconds = sulfur_compute_duration(submission_started);
    created->completed = false;
    device->active_compute = created;
    ++device->compute_submissions;
    for (uint32_t i = 0U; i < created->pipeline_count; ++i) {
        ++created->pipelines[i]->submissions;
    }
    struct timespec prepared_at;
    if (clock_gettime(CLOCK_MONOTONIC, &prepared_at) == 0) {
        created->timing.preparation_seconds =
            (double)(prepared_at.tv_sec - started_at.tv_sec) +
            (double)(prepared_at.tv_nsec - started_at.tv_nsec) / 1.0e9;
    }
    free(stage_sets);
    *execution = created;
    return SULFUR_STATUS_SUCCESS;

failure:
    free(stage_sets);
    (void)sulfur_compute_execution_destroy(created);
    return status;
}

struct placed_buffer {
    sulfur_buffer *original, *replica;
    uint64_t offset, size;
    bool owns_replica, writes;
};

struct sulfur_compute_placement {
    const sulfur_compute_batch *requested;
    sulfur_compute_batch batch;
    sulfur_compute_stage *stages;
    sulfur_compute_pipeline **pipelines;
    sulfur_compute_buffer_binding *bindings;
    struct placed_buffer *buffers;
    uint32_t buffer_count;
    sulfur_device *owned_device;
};

static void release_placed_pipelines(struct sulfur_compute_placement *placement)
{
    const sulfur_compute_pipeline *cached = placement->pipelines[0]->prepared;
    for (uint32_t i = 0U; i < placement->batch.stage_count; ++i) {
        sulfur_compute_pipeline *pipeline = placement->stages[i].pipeline;
        if (pipeline != NULL && pipeline != cached) {
            for (uint32_t j = i + 1U; j < placement->batch.stage_count; ++j) {
                if (placement->stages[j].pipeline == pipeline) {
                    placement->stages[j].pipeline = NULL;
                }
            }
            (void)sulfur_compute_pipeline_destroy(pipeline);
        }
        placement->stages[i].pipeline = NULL;
    }
}

static sulfur_status release_placed_buffers(struct sulfur_compute_placement *placement, bool submitted, bool copy_back)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (submitted) {
        for (uint32_t i = 0U; i < placement->buffer_count; ++i) {
            if (placement->buffers[i].owns_replica) {
                --placement->buffers[i].original->compute_references;
            }
        }
    }
    if (copy_back) {
        for (uint32_t i = 0U; i < placement->buffer_count; ++i) {
            const struct placed_buffer *buffer = &placement->buffers[i];
            if (buffer->writes && !buffer->original->destroy_pending) {
                const sulfur_status copied = sulfur_buffer_copy(buffer->replica, buffer->offset,
                    buffer->original, buffer->offset, buffer->size);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = copied;
                }
            }
        }
    }
    for (uint32_t i = 0U; i < placement->buffer_count; ++i) {
        const struct placed_buffer *buffer = &placement->buffers[i];
        if (buffer->owns_replica) {
            sulfur_buffer_destroy(buffer->replica);
            if (submitted && buffer->original->destroy_pending) {
                sulfur_buffer_destroy(buffer->original);
            }
        }
    }
    placement->buffer_count = 0U;
    return status;
}

static void destroy_placement(struct sulfur_compute_placement *placement)
{
    if (placement->stages != NULL && placement->pipelines != NULL && placement->pipelines[0] != NULL) {
        release_placed_pipelines(placement);
    }
    (void)release_placed_buffers(placement, false, false);
    if (placement->owned_device != NULL) {
        (void)sulfur_device_close(placement->owned_device);
    }
    free(placement->buffers);
    free(placement->bindings);
    free(placement->pipelines);
    free(placement->stages);
    free(placement);
}

static sulfur_status place_binding(struct sulfur_compute_placement *placement, sulfur_device *device,
    sulfur_compute_buffer_binding *binding, bool writes)
{
    sulfur_buffer *original = binding->buffer;
    if (sulfur_device_shares_queue(original->device, device)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_buffer *replica = NULL;
    for (uint32_t i = 0U; i < placement->buffer_count; ++i) {
        if (placement->buffers[i].original == original) {
            replica = placement->buffers[i].replica;
            break;
        }
    }
    const bool owns_replica = replica == NULL;
    if (owns_replica) {
        uint64_t needed = 0U;
        for (uint32_t i = 0U; i < placement->requested->stage_count; ++i) {
            const sulfur_compute_dispatch *dispatch = &placement->requested->stages[i].dispatch;
            for (uint32_t j = 0U; j < dispatch->binding_count; ++j) {
                const sulfur_compute_buffer_binding *used = &dispatch->bindings[j];
                if (used->buffer == original && used->offset + used->size > needed) {
                    needed = used->offset + used->size;
                }
            }
        }
        const sulfur_buffer_desc desc = {.size = needed, .usage = original->usage,
            .preference = SULFUR_MEMORY_DEVICE};
        const sulfur_status status = sulfur_buffer_create_on_device(device, &desc, &replica);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    placement->buffers[placement->buffer_count++] = (struct placed_buffer){
        .original = original, .replica = replica, .offset = binding->offset, .size = binding->size,
        .owns_replica = owns_replica, .writes = writes,
    };
    binding->buffer = replica;
    return sulfur_buffer_copy(original, binding->offset, replica, binding->offset, binding->size);
}

static sulfur_status place_compute_batch(sulfur_device *device, void *user)
{
    struct sulfur_compute_placement *placement = user;
    const sulfur_compute_batch *batch = placement->requested;
    if (device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    uint32_t next_binding = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < batch->stage_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_compute_stage *requested = &batch->stages[i];
        sulfur_compute_program *program = requested->pipeline->program;
        status = sulfur_compute_validate_placement(program, &requested->dispatch, device, true);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_compute_pipeline *prepared = placement->pipelines[0]->prepared;
        if (prepared == NULL || prepared->device != device || prepared->program != program) {
            prepared = NULL;
            for (uint32_t j = 0U; j < i; ++j) {
                if (placement->stages[j].pipeline->program == program) {
                    prepared = placement->stages[j].pipeline;
                    break;
                }
            }
        }
        if (prepared == NULL) {
            status = sulfur_compute_prepare_on_device(program, device, &prepared);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        sulfur_compute_stage *stage = &placement->stages[i];
        *stage = *requested;
        stage->pipeline = prepared;
        if (program->binding_count != 0U) {
            sulfur_compute_buffer_binding *bindings = placement->bindings + next_binding;
            memcpy(bindings, requested->dispatch.bindings, (size_t)program->binding_count * sizeof(*bindings));
            stage->dispatch.bindings = bindings;
            next_binding += program->binding_count;
            for (uint32_t j = 0U; j < program->binding_count && status == SULFUR_STATUS_SUCCESS; ++j) {
                const sulfur_compute_binding_desc *desc = &program->bindings[j];
                uint32_t slot = 0U;
                while (bindings[slot].binding != desc->binding) {
                    ++slot;
                }
                status = place_binding(placement, device, &bindings[slot], (desc->access & SULFUR_COMPUTE_WRITE) != 0U);
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)release_placed_buffers(placement, false, false);
        release_placed_pipelines(placement);
    }
    return status;
}

sulfur_status sulfur_compute_submit_batch(const sulfur_compute_batch *batch, sulfur_compute_execution **execution)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *execution = NULL;
    if (batch == NULL || batch->stage_count == 0U || batch->stages == NULL || batch->stages[0].pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_compute_pipeline *leader = batch->stages[0].pipeline;
    if (leader->device != NULL) {
        return submit_prepared_batch(batch, NULL, execution);
    }

    const double started = sulfur_compute_now();
    uint32_t binding_count = 0U;
    for (uint32_t i = 0U; i < batch->stage_count; ++i) {
        const sulfur_compute_stage *stage = &batch->stages[i];
        if (stage->pipeline == NULL || stage->pipeline->device != NULL ||
            (stage->dependencies & ~SULFUR_COMPUTE_DEPENDENCY_ALL) != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_status status = sulfur_compute_validate_dispatch(stage->pipeline, &stage->dispatch);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (stage->dispatch.binding_count > UINT32_MAX - binding_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        binding_count += stage->dispatch.binding_count;
    }

    struct sulfur_compute_placement *placement = calloc(1U, sizeof(*placement));
    if (placement == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    placement->requested = batch;
    placement->batch = *batch;
    placement->stages = calloc(batch->stage_count, sizeof(*placement->stages));
    placement->pipelines = calloc(batch->stage_count, sizeof(*placement->pipelines));
    if (binding_count != 0U) {
        placement->bindings = calloc(binding_count, sizeof(*placement->bindings));
        placement->buffers = calloc(binding_count, sizeof(*placement->buffers));
    }
    if (placement->stages == NULL || placement->pipelines == NULL ||
        (binding_count != 0U && (placement->bindings == NULL || placement->buffers == NULL))) {
        destroy_placement(placement);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    placement->batch.stages = placement->stages;
    for (uint32_t i = 0U; i < batch->stage_count; ++i) {
        placement->pipelines[i] = batch->stages[i].pipeline;
    }
    if (leader->prepared != NULL && leader->prepared->device->active_compute != NULL) {
        destroy_placement(placement);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = leader->prepared == NULL ? SULFUR_STATUS_UNSUPPORTED :
        place_compute_batch(leader->prepared->device, placement);
    if (status != SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_place_batch(batch, place_compute_batch, placement, &placement->owned_device);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double placement_seconds = sulfur_compute_duration(started);
        status = submit_prepared_batch(&placement->batch, NULL, execution);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (leader->prepared == NULL) {
                leader->prepared = placement->stages[0].pipeline;
                placement->owned_device = NULL;
            }
            for (uint32_t i = 0U; i < batch->stage_count; ++i) {
                ++placement->pipelines[i]->executions;
            }
            for (uint32_t i = 0U; i < placement->buffer_count; ++i) {
                if (placement->buffers[i].owns_replica) {
                    ++placement->buffers[i].original->compute_references;
                }
            }
            (*execution)->timing.preparation_seconds += placement_seconds;
            (*execution)->placement = placement;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    destroy_placement(placement);
    return status;
}

sulfur_status sulfur_compute_submit(sulfur_compute_pipeline *pipeline,
                                     const sulfur_compute_dispatch *dispatch,
                                     sulfur_compute_execution **execution)
{
    if (pipeline == NULL || dispatch == NULL || execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_compute_stage stage = {
        .pipeline = pipeline,
        .dispatch = *dispatch,
        .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
    };
    const sulfur_compute_batch batch = {
        .stages = &stage,
        .stage_count = 1U,
        .measure_stages = false,
    };
    return sulfur_compute_submit_batch(&batch, execution);
}

sulfur_status sulfur_compute_submit_with_images(sulfur_compute_pipeline *pipeline, const sulfur_compute_dispatch *dispatch,
    const sulfur_compute_images *images, sulfur_compute_execution **execution)
{
    const sulfur_compute_stage stage = {.pipeline = pipeline, .dispatch = *dispatch};
    const sulfur_compute_batch batch = {.stages = &stage, .stage_count = 1U};
    return submit_prepared_batch(&batch, images, execution);
}

sulfur_status sulfur_compute_wait(sulfur_compute_execution *execution,
                                   sulfur_compute_timing *timing)
{
    if (execution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!execution->completed) {
        sulfur_device *device = execution->device;
        const double wait_started = sulfur_compute_now();
        VkResult result = sulfur_device_wait_fences(device, 1U, &device->compute_fence,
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
            execution->query_count != 0U &&
            device->compute_query_pool != VK_NULL_HANDLE) {
            const double timestamp_started = sulfur_compute_now();
            uint64_t stack_ts[2] = {0};
            uint64_t *timestamps = execution->query_count <= 2U
                ? stack_ts : calloc(execution->query_count, sizeof(uint64_t));
            if (timestamps != NULL) {
                result = vkGetQueryPoolResults(
                    device->logical, device->compute_query_pool, 0U, execution->query_count,
                    (size_t)execution->query_count * sizeof(uint64_t), timestamps,
                    sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
                if (result == VK_SUCCESS) {
                    execution->timing.device_seconds = sulfur_compute_timestamp_seconds(
                        timestamps[0], timestamps[execution->query_count - 1U],
                        execution->timestamp_bits, execution->timestamp_period);
                    execution->timing.device_time_available = true;
                    if (execution->measure_stages && execution->stage_device_seconds != NULL) {
                        for (uint32_t s = 0U; s < execution->stage_count; ++s) {
                            execution->stage_device_seconds[s] = sulfur_compute_timestamp_seconds(
                                timestamps[2U * s], timestamps[2U * s + 1U],
                                execution->timestamp_bits, execution->timestamp_period);
                        }
                    }
                } else if (result == VK_ERROR_DEVICE_LOST) {
                    execution->result = SULFUR_STATUS_DEVICE_LOST;
                }
                if (timestamps != stack_ts) {
                    free(timestamps);
                }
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
        if (execution->placement != NULL) {
            const sulfur_status status = release_placed_buffers(execution->placement, true,
                execution->result == SULFUR_STATUS_SUCCESS);
            if (execution->result == SULFUR_STATUS_SUCCESS) {
                execution->result = status;
            }
        }
    }
    if (timing != NULL) {
        *timing = execution->timing;
    }
    return execution->result;
}

sulfur_status sulfur_compute_execution_stage_times(const sulfur_compute_execution *execution,
                                                   double *stage_device_seconds,
                                                   uint32_t capacity,
                                                   uint32_t *stage_count)
{
    if (execution == NULL || (capacity != 0U && stage_device_seconds == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!execution->completed) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!execution->measure_stages || execution->stage_device_seconds == NULL ||
        !execution->timing.device_time_available) {
        if (stage_count != NULL) {
            *stage_count = 0U;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t count = execution->stage_count < capacity ? execution->stage_count : capacity;
    if (count != 0U) {
        memcpy(stage_device_seconds, execution->stage_device_seconds,
               (size_t)count * sizeof(double));
    }
    if (stage_count != NULL) {
        *stage_count = count;
    }
    return SULFUR_STATUS_SUCCESS;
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
    for (uint32_t i = 0U; i < execution->pipeline_count; ++i) {
        if (execution->pipelines[i] != NULL) {
            --execution->pipelines[i]->executions;
        }
    }
    if (execution->placement != NULL) {
        struct sulfur_compute_placement *placement = execution->placement;
        for (uint32_t i = 0U; i < placement->batch.stage_count; ++i) {
            --placement->pipelines[i]->executions;
        }
        destroy_placement(placement);
    }
    free(execution->pipelines);
    free(execution->stage_device_seconds);
    free(execution);
    return status;
}

sulfur_status sulfur_compute_execute_batch(const sulfur_compute_batch *batch,
                                           sulfur_compute_timing *timing)
{
    if (batch == NULL || (batch->stage_device_capacity != 0U && batch->stage_device_seconds == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct timespec started_at;
    if (clock_gettime(CLOCK_MONOTONIC, &started_at) != 0) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    sulfur_compute_execution *execution = NULL;
    sulfur_status status = sulfur_compute_submit_batch(batch, &execution);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_compute_wait(execution, timing);
    if (status == SULFUR_STATUS_SUCCESS && batch->measure_stages &&
        batch->stage_device_seconds != NULL && batch->stage_device_capacity != 0U) {
        (void)sulfur_compute_execution_stage_times(execution, batch->stage_device_seconds,
                                                   batch->stage_device_capacity, NULL);
    }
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

sulfur_status sulfur_compute_execute(sulfur_compute_pipeline *pipeline,
                                      const sulfur_compute_dispatch *dispatch,
                                      sulfur_compute_timing *timing)
{
    if (pipeline == NULL || dispatch == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_compute_stage stage = {
        .pipeline = pipeline,
        .dispatch = *dispatch,
        .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
    };
    const sulfur_compute_batch batch = {
        .stages = &stage,
        .stage_count = 1U,
        .measure_stages = false,
    };
    return sulfur_compute_execute_batch(&batch, timing);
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
