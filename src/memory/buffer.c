#include "memory_internal.h"

#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_buffer_create_budgeted(sulfur_device *device,
    const sulfur_buffer_desc *desc, struct sulfur_memory_budget *budget,
    sulfur_buffer **buffer)
{
    if (device == NULL || desc == NULL || buffer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *buffer = NULL;
    if (desc->size == 0U || desc->usage == 0U ||
        (desc->usage & ~((1U << 7) - 1U)) != 0U ||
        desc->preference > SULFUR_MEMORY_READBACK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (device->active_allocations >= device->info->limits.max_memory_allocation_count) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_buffer *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->device = device;
    created->size = desc->size;
    created->usage = desc->usage;
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (desc->usage & SULFUR_BUFFER_STORAGE) {
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }
    if (desc->usage & SULFUR_BUFFER_UNIFORM) {
        usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }
    if (desc->usage & SULFUR_BUFFER_VERTEX) {
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    if (desc->usage & SULFUR_BUFFER_INDEX) {
        usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }
    if (desc->usage & SULFUR_BUFFER_INDIRECT) {
        usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    }
    const VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = desc->size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult result = vkCreateBuffer(device->logical, &buffer_info, NULL, &created->handle);
    if (result != VK_SUCCESS) {
        free(created);
        return sulfur_vk_status(result);
    }
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device->logical, created->handle, &requirements);
    created->memory_type = sulfur_select_memory_type(device->info, requirements.memoryTypeBits,
                                                      requirements.size, desc->preference,
                                                      desc->required, desc->preferred);
    if (created->memory_type == UINT32_MAX) {
        vkDestroyBuffer(device->logical, created->handle, NULL);
        free(created);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (requirements.size > UINT64_MAX - device->allocated_bytes) {
        vkDestroyBuffer(device->logical, created->handle, NULL);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (!sulfur_memory_budget_acquire(budget, requirements.size)) {
        vkDestroyBuffer(device->logical, created->handle, NULL);
        free(created);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const VkMemoryAllocateInfo allocation_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size,
        .memoryTypeIndex = created->memory_type,
    };
    result = vkAllocateMemory(device->logical, &allocation_info, NULL, &created->allocation);
    if (result == VK_SUCCESS) {
        result = vkBindBufferMemory(device->logical, created->handle, created->allocation, 0U);
    }
    if (result != VK_SUCCESS) {
        if (created->allocation != VK_NULL_HANDLE) {
            vkFreeMemory(device->logical, created->allocation, NULL);
        }
        vkDestroyBuffer(device->logical, created->handle, NULL);
        sulfur_memory_budget_release(budget, requirements.size);
        free(created);
        return sulfur_vk_status(result);
    }
    const sulfur_memory_type *type = &device->info->memory_types[created->memory_type];
    created->properties = (sulfur_memory_properties){
        .device_local = type->device_local,
        .host_visible = type->host_visible,
        .host_coherent = type->host_coherent,
        .host_cached = type->host_cached,
    };
    created->allocated_size = requirements.size;
    created->budget = budget;
    ++device->active_buffers;
    ++device->active_allocations;
    device->allocated_bytes += requirements.size;
    if (device->allocated_bytes > device->peak_allocated_bytes) {
        device->peak_allocated_bytes = device->allocated_bytes;
    }
    *buffer = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_buffer_create(sulfur_device *device, const sulfur_buffer_desc *desc,
                                   sulfur_buffer **buffer)
{
    return sulfur_buffer_create_budgeted(device, desc, NULL, buffer);
}

void sulfur_buffer_destroy(sulfur_buffer *buffer)
{
    if (buffer == NULL) {
        return;
    }
    if (buffer->compute_references != 0U) {
        buffer->destroy_pending = true;
        return;
    }
    sulfur_device *device = buffer->device;
    if (buffer->mapping != NULL) {
        (void)sulfur_buffer_unmap(buffer);
    }
    vkDestroyBuffer(device->logical, buffer->handle, NULL);
    vkFreeMemory(device->logical, buffer->allocation, NULL);
    --device->active_buffers;
    --device->active_allocations;
    device->allocated_bytes -= buffer->allocated_size;
    sulfur_memory_budget_release(buffer->budget, buffer->allocated_size);
    free(buffer);
}

void sulfur_buffer_release_compute(sulfur_buffer *buffer)
{
    --buffer->compute_references;
    if (buffer->compute_references == 0U && buffer->destroy_pending) {
        sulfur_buffer_destroy(buffer);
    }
}

sulfur_status sulfur_buffer_get_info(const sulfur_buffer *buffer, sulfur_buffer_info *info)
{
    if (buffer == NULL || info == NULL || buffer->destroy_pending) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = (sulfur_buffer_info){
        .size = buffer->size,
        .allocated_size = buffer->allocated_size,
        .usage = buffer->usage,
        .memory = buffer->properties,
        .device = buffer->device,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_buffer_map(sulfur_buffer *buffer, uint64_t offset, uint64_t size,
                                sulfur_map_access access, void **data)
{
    if (buffer == NULL || data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (buffer->destroy_pending || buffer->device->active_compute != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *data = NULL;
    if (!sulfur_buffer_range_valid(buffer->size, offset, size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (access != SULFUR_MAP_READ && access != SULFUR_MAP_WRITE &&
        access != SULFUR_MAP_READ_WRITE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!buffer->properties.host_visible) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (buffer->mapping != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (buffer->allocated_size > SIZE_MAX || offset > SIZE_MAX || size > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    VkResult result = vkMapMemory(buffer->device->logical, buffer->allocation,
                                  0U, VK_WHOLE_SIZE, 0U, &buffer->mapping);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    buffer->mapping_offset = offset;
    buffer->mapping_size = size;
    buffer->mapping_access = access;
    if ((access & SULFUR_MAP_READ) != 0U && !buffer->properties.host_coherent) {
        const VkMappedMemoryRange range = sulfur_noncoherent_range(
            buffer->allocation, offset, size, buffer->allocated_size,
            buffer->device->non_coherent_atom_size);
        result = vkInvalidateMappedMemoryRanges(buffer->device->logical, 1U, &range);
        if (result != VK_SUCCESS) {
            vkUnmapMemory(buffer->device->logical, buffer->allocation);
            buffer->mapping = NULL;
            return sulfur_vk_status(result);
        }
    }
    *data = (char *)buffer->mapping + (size_t)offset;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_buffer_unmap(sulfur_buffer *buffer)
{
    if (buffer == NULL || buffer->mapping == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((buffer->mapping_access & SULFUR_MAP_WRITE) != 0U &&
        !buffer->properties.host_coherent) {
        const VkMappedMemoryRange range = sulfur_noncoherent_range(
            buffer->allocation, buffer->mapping_offset, buffer->mapping_size,
            buffer->allocated_size, buffer->device->non_coherent_atom_size);
        status = sulfur_vk_status(vkFlushMappedMemoryRanges(buffer->device->logical, 1U, &range));
    }
    vkUnmapMemory(buffer->device->logical, buffer->allocation);
    buffer->mapping = NULL;
    buffer->mapping_offset = 0U;
    buffer->mapping_size = 0U;
    return status;
}
