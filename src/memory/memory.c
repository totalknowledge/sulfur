#include "memory_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_memory_budget *sulfur_memory_budget_create(uint64_t limit)
{
    struct sulfur_memory_budget *budget = malloc(sizeof(*budget));
    if (budget != NULL) {
        *budget = (struct sulfur_memory_budget){.limit = limit, .references = 1U};
    }
    return budget;
}

bool sulfur_memory_budget_acquire(struct sulfur_memory_budget *budget, uint64_t bytes)
{
    if (budget == NULL) {
        return true;
    }
    if (bytes > budget->limit - budget->used || budget->references == SIZE_MAX) {
        return false;
    }
    budget->used += bytes;
    ++budget->references;
    return true;
}

void sulfur_memory_budget_release(struct sulfur_memory_budget *budget, uint64_t bytes)
{
    if (budget != NULL) {
        budget->used -= bytes;
        if (--budget->references == 0U) {
            free(budget);
        }
    }
}

bool sulfur_buffer_range_valid(uint64_t buffer_size, uint64_t offset, uint64_t size)
{
    return size > 0U && offset <= buffer_size && size <= buffer_size - offset;
}

VkMappedMemoryRange sulfur_noncoherent_range(VkDeviceMemory memory, uint64_t offset,
                                              uint64_t size, uint64_t allocation_size,
                                              uint64_t atom_size)
{
    const uint64_t start = offset - offset % atom_size;
    const uint64_t end = offset + size;
    const uint64_t remaining = allocation_size - end;
    const uint64_t padding = (atom_size - end % atom_size) % atom_size;
    return (VkMappedMemoryRange){
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = memory,
        .offset = start,
        .size = padding >= remaining ? VK_WHOLE_SIZE : end + padding - start,
    };
}

uint32_t sulfur_select_memory_type(const sulfur_device_information *info, uint32_t compatible,
                                    uint64_t size, sulfur_memory_preference preference,
                                    sulfur_memory_properties required,
                                    sulfur_memory_properties preferred)
{
    if (info == NULL || size == 0U || preference > SULFUR_MEMORY_READBACK) {
        return UINT32_MAX;
    }
    int best_score = INT_MIN;
    uint32_t best = UINT32_MAX;
    for (uint32_t index = 0U; index < info->memory_type_count; ++index) {
        const sulfur_memory_type *type = &info->memory_types[index];
        if ((compatible & (1U << index)) == 0U || !type->available ||
            type->heap_index >= info->memory_heap_count) {
            continue;
        }
        const sulfur_memory_heap *heap = &info->memory_heaps[type->heap_index];
        if (!heap->available || heap->size < size ||
            (required.device_local && !type->device_local) ||
            (required.host_visible && !type->host_visible) ||
            (required.host_coherent && !type->host_coherent) ||
            (required.host_cached && !type->host_cached)) {
            continue;
        }
        if ((preference == SULFUR_MEMORY_HOST || preference == SULFUR_MEMORY_SHARED ||
             preference == SULFUR_MEMORY_UPLOAD || preference == SULFUR_MEMORY_READBACK) &&
            !type->host_visible) {
            continue;
        }
        int score = 0;
        score += preferred.device_local && type->device_local ? 8 : 0;
        score += preferred.host_visible && type->host_visible ? 8 : 0;
        score += preferred.host_coherent && type->host_coherent ? 4 : 0;
        score += preferred.host_cached && type->host_cached ? 4 : 0;
        if (preference == SULFUR_MEMORY_DEVICE || preference == SULFUR_MEMORY_AUTOMATIC ||
            preference == SULFUR_MEMORY_SHARED) {
            score += type->device_local ? 16 : 0;
        }
        if (preference == SULFUR_MEMORY_UPLOAD) {
            score += type->host_coherent ? 16 : 0;
        }
        if (preference == SULFUR_MEMORY_READBACK) {
            score += type->host_cached ? 16 : 0;
        }
        if (heap->budget_available &&
            (heap->usage >= heap->budget || size > heap->budget - heap->usage)) {
            score -= 32;
        }
        if (score > best_score) {
            best_score = score;
            best = index;
        }
    }
    return best;
}

sulfur_status sulfur_device_memory_stats(const sulfur_device *device, sulfur_memory_stats *stats)
{
    if (device == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memset(stats, 0, sizeof(*stats));
    stats->active_buffers = device->active_buffers;
    stats->active_allocations = device->active_allocations;
    stats->allocated_bytes = device->allocated_bytes;
    stats->peak_allocated_bytes = device->peak_allocated_bytes;
    stats->uploaded_bytes = device->uploaded_bytes;
    stats->downloaded_bytes = device->downloaded_bytes;
    stats->same_device_copied_bytes = device->same_device_copied_bytes;
    stats->cross_device_copied_bytes = device->cross_device_copied_bytes;
    stats->heap_count = device->info->memory_heap_count;
    memcpy(stats->heaps, device->info->memory_heaps,
           stats->heap_count * sizeof(stats->heaps[0]));
    if (stats->heap_count > 0U && stats->heaps[0].budget_available) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT,
        };
        VkPhysicalDeviceMemoryProperties2 properties = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
            .pNext = &budget,
        };
        vkGetPhysicalDeviceMemoryProperties2(device->physical, &properties);
        for (uint32_t i = 0U; i < stats->heap_count; ++i) {
            stats->heaps[i].budget = budget.heapBudget[i];
            stats->heaps[i].usage = budget.heapUsage[i];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
