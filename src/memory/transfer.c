#include "memory_internal.h"

#include <stdlib.h>
#include <string.h>

#define SULFUR_TRANSFER_CHUNK (1024U * 1024U)

sulfur_status sulfur_transfer_copy(sulfur_buffer *source, uint64_t source_offset,
                                   sulfur_buffer *destination, uint64_t destination_offset,
                                   uint64_t size)
{
    sulfur_device *device = source->device;
    if (device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    VkResult result = vkResetCommandBuffer(device->command_buffer, 0U);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    result = vkBeginCommandBuffer(device->command_buffer, &begin);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    const VkMemoryBarrier before = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(device->command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 1U, &before,
                         0U, NULL, 0U, NULL);
    const VkBufferCopy region = {
        .srcOffset = source_offset,
        .dstOffset = destination_offset,
        .size = size,
    };
    vkCmdCopyBuffer(device->command_buffer, source->handle, destination->handle, 1U, &region);
    const VkMemoryBarrier after = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
    };
    vkCmdPipelineBarrier(device->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0U, 1U, &after,
                         0U, NULL, 0U, NULL);
    result = vkEndCommandBuffer(device->command_buffer);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    result = vkResetFences(device->logical, 1U, &device->transfer_fence);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U,
        .pCommandBuffers = &device->command_buffer,
    };
    result = sulfur_device_queue_submit(device, 1U, &submit, device->transfer_fence);
    if (result != VK_SUCCESS) {
        return result == VK_ERROR_DEVICE_LOST ? SULFUR_STATUS_DEVICE_LOST : SULFUR_STATUS_TRANSFER_FAILED;
    }
    result = sulfur_device_wait_fences(device, 1U, &device->transfer_fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) {
        ++destination->content_revision;
    }
    return result == VK_SUCCESS ? SULFUR_STATUS_SUCCESS : sulfur_vk_status(result);
}

sulfur_status sulfur_buffer_copy(sulfur_buffer *source, uint64_t source_offset,
                                 sulfur_buffer *destination, uint64_t destination_offset,
                                 uint64_t size)
{
    if (source == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_buffer_range_valid(source->size, source_offset, size) ||
        !sulfur_buffer_range_valid(destination->size, destination_offset, size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (source->mapping != NULL || destination->mapping != NULL ||
        source->destroy_pending || destination->destroy_pending ||
        source->compute_references != 0U || destination->compute_references != 0U ||
        source->device->active_compute != NULL ||
        destination->device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (source == destination && source_offset < destination_offset + size &&
        destination_offset < source_offset + size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_device_shares_queue(source->device, destination->device)) {
        sulfur_status status = sulfur_transfer_copy(source, source_offset,
                                                    destination, destination_offset, size);
        if (status == SULFUR_STATUS_SUCCESS) {
            source->device->same_device_copied_bytes += size;
        }
        return status;
    }
    unsigned char *intermediate = malloc(SULFUR_TRANSFER_CHUNK);
    if (intermediate == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint64_t done = 0U; done < size; ) {
        const uint64_t amount = size - done < SULFUR_TRANSFER_CHUNK
            ? size - done : SULFUR_TRANSFER_CHUNK;
        status = sulfur_buffer_read(source, source_offset + done, intermediate, amount);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_write(destination, destination_offset + done,
                                         intermediate, amount);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        source->device->cross_device_copied_bytes += amount;
        destination->device->cross_device_copied_bytes += amount;
        done += amount;
    }
    free(intermediate);
    return status;
}

static sulfur_status sulfur_transfer_host(sulfur_buffer *buffer, uint64_t offset,
                                          void *data, uint64_t size,
                                          sulfur_buffer *staging, bool write)
{
    if (buffer == NULL || data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_buffer_range_valid(buffer->size, offset, size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (buffer->mapping != NULL || buffer->destroy_pending || buffer->compute_references != 0U ||
        buffer->device->active_compute != NULL ||
        (staging != NULL && (staging->device != buffer->device ||
         staging->mapping != NULL || !staging->properties.host_visible ||
         (staging->usage & (write ? SULFUR_BUFFER_TRANSFER_SOURCE :
                           SULFUR_BUFFER_TRANSFER_DESTINATION)) == 0U))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (size > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (buffer->properties.host_visible) {
        void *mapped = NULL;
        sulfur_status status = sulfur_buffer_map(buffer, offset, size,
            write ? SULFUR_MAP_WRITE : SULFUR_MAP_READ, &mapped);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (write) {
            memcpy(mapped, data, (size_t)size);
        } else {
            memcpy(data, mapped, (size_t)size);
        }
        status = sulfur_buffer_unmap(buffer);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (write) {
                buffer->device->uploaded_bytes += size;
            } else {
                buffer->device->downloaded_bytes += size;
            }
        }
        return status;
    }
    const bool owned = staging == NULL;
    if (owned) {
        const sulfur_buffer_description desc = {
            .size = size < SULFUR_TRANSFER_CHUNK ? size : SULFUR_TRANSFER_CHUNK,
            .usage = write ? SULFUR_BUFFER_TRANSFER_SOURCE : SULFUR_BUFFER_TRANSFER_DESTINATION,
            .preference = write ? SULFUR_MEMORY_UPLOAD : SULFUR_MEMORY_READBACK,
        };
        sulfur_status status = sulfur_buffer_create_on_device(buffer->device, &desc, &staging);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint64_t done = 0U; done < size; ) {
        const uint64_t amount = size - done < staging->size ? size - done : staging->size;
        if (write) {
            void *mapped = NULL;
            status = sulfur_buffer_map(staging, 0U, amount, SULFUR_MAP_WRITE, &mapped);
            if (status == SULFUR_STATUS_SUCCESS) {
                memcpy(mapped, (const char *)data + (size_t)done, (size_t)amount);
                status = sulfur_buffer_unmap(staging);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_transfer_copy(staging, 0U, buffer, offset + done, amount);
            }
        } else {
            status = sulfur_transfer_copy(buffer, offset + done, staging, 0U, amount);
            if (status == SULFUR_STATUS_SUCCESS) {
                void *mapped = NULL;
                status = sulfur_buffer_map(staging, 0U, amount, SULFUR_MAP_READ, &mapped);
                if (status == SULFUR_STATUS_SUCCESS) {
                    memcpy((char *)data + (size_t)done, mapped, (size_t)amount);
                    status = sulfur_buffer_unmap(staging);
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (write) {
            buffer->device->uploaded_bytes += amount;
        } else {
            buffer->device->downloaded_bytes += amount;
        }
        done += amount;
    }
    if (owned) {
        sulfur_buffer_destroy(staging);
    }
    return status;
}

sulfur_status sulfur_buffer_write(sulfur_buffer *buffer, uint64_t offset,
                                  const void *data, uint64_t size)
{
    return sulfur_transfer_host(buffer, offset, (void *)data, size, NULL, true);
}

sulfur_status sulfur_buffer_read(sulfur_buffer *buffer, uint64_t offset,
                                 void *data, uint64_t size)
{
    return sulfur_transfer_host(buffer, offset, data, size, NULL, false);
}

sulfur_status sulfur_buffer_write_staged(sulfur_buffer *buffer, uint64_t offset,
                                         const void *data, uint64_t size, sulfur_buffer *staging)
{
    if (staging == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_transfer_host(buffer, offset, (void *)data, size, staging, true);
}

sulfur_status sulfur_buffer_read_staged(sulfur_buffer *buffer, uint64_t offset,
                                        void *data, uint64_t size, sulfur_buffer *staging)
{
    if (staging == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_transfer_host(buffer, offset, data, size, staging, false);
}
