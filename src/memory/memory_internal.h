#ifndef SULFUR_MEMORY_INTERNAL_H
#define SULFUR_MEMORY_INTERNAL_H

#include <sulfur/memory.h>
#include "device/device_internal.h"

struct sulfur_memory_budget {
    uint64_t limit;
    uint64_t used;
    size_t references;
};

struct sulfur_memory_budget *sulfur_memory_budget_create(uint64_t limit);
bool sulfur_memory_budget_acquire(struct sulfur_memory_budget *budget, uint64_t bytes);
void sulfur_memory_budget_release(struct sulfur_memory_budget *budget, uint64_t bytes);

struct sulfur_buffer {
    sulfur_device *device;
    VkBuffer handle;
    VkDeviceMemory allocation;
    uint64_t size;
    uint64_t allocated_size;
    uint64_t content_revision;
    struct sulfur_memory_budget *budget;
    uint32_t usage;
    uint32_t memory_type;
    sulfur_memory_properties properties;
    void *mapping;
    uint64_t mapping_offset;
    uint64_t mapping_size;
    sulfur_map_access mapping_access;
    uint32_t compute_references;
    uint32_t graphics_references;
    bool destroy_pending, owns_device;
    struct sulfur_buffer_block *block;
    struct sulfur_buffer *next_in_block;
    VkDeviceSize block_offset;
};

sulfur_status sulfur_buffer_create_on_device(sulfur_device *device, const sulfur_buffer_description *desc,
    sulfur_buffer **buffer);
sulfur_status sulfur_buffer_create_shared_queue(sulfur_device *device, uint32_t family,
    const sulfur_buffer_description *desc, sulfur_buffer **buffer);
sulfur_status sulfur_buffer_create_budgeted(sulfur_device *device,
    const sulfur_buffer_description *desc, struct sulfur_memory_budget *budget,
    sulfur_buffer **buffer);
void sulfur_buffer_release_compute(sulfur_buffer *buffer);
sulfur_status sulfur_buffer_retain_graphics(sulfur_buffer *buffer);
void sulfur_buffer_release_graphics(sulfur_buffer *buffer);

bool sulfur_buffer_range_valid(uint64_t buffer_size, uint64_t offset, uint64_t size);
VkMappedMemoryRange sulfur_noncoherent_range(VkDeviceMemory memory, uint64_t offset,
                                              uint64_t size, uint64_t allocation_size,
                                              uint64_t atom_size);
uint32_t sulfur_select_memory_type(const sulfur_device_information *info, uint32_t compatible,
                                    uint64_t size, sulfur_memory_preference preference,
                                    sulfur_memory_properties required,
                                    sulfur_memory_properties preferred);
sulfur_status sulfur_transfer_copy(sulfur_buffer *source, uint64_t source_offset,
                                   sulfur_buffer *destination, uint64_t destination_offset,
                                   uint64_t size);
sulfur_status sulfur_buffer_write_staged(sulfur_buffer *buffer, uint64_t offset,
                                         const void *data, uint64_t size, sulfur_buffer *staging);
sulfur_status sulfur_buffer_read_staged(sulfur_buffer *buffer, uint64_t offset,
                                        void *data, uint64_t size, sulfur_buffer *staging);

#endif
