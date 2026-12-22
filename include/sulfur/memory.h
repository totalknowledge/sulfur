#ifndef SULFUR_MEMORY_H
#define SULFUR_MEMORY_H

#include <sulfur/device.h>

typedef struct sulfur_buffer sulfur_buffer;

typedef enum sulfur_memory_preference {
    SULFUR_MEMORY_AUTOMATIC,
    SULFUR_MEMORY_HOST,
    SULFUR_MEMORY_DEVICE,
    SULFUR_MEMORY_SHARED,
    SULFUR_MEMORY_UPLOAD,
    SULFUR_MEMORY_READBACK,
} sulfur_memory_preference;

typedef enum sulfur_buffer_usage {
    SULFUR_BUFFER_STORAGE = 1U << 0,
    SULFUR_BUFFER_UNIFORM = 1U << 1,
    SULFUR_BUFFER_TRANSFER_SOURCE = 1U << 2,
    SULFUR_BUFFER_TRANSFER_DESTINATION = 1U << 3,
    SULFUR_BUFFER_VERTEX = 1U << 4,
    SULFUR_BUFFER_INDEX = 1U << 5,
    SULFUR_BUFFER_INDIRECT = 1U << 6,
} sulfur_buffer_usage;

typedef struct sulfur_memory_properties {
    bool device_local;
    bool host_visible;
    bool host_coherent;
    bool host_cached;
} sulfur_memory_properties;

typedef struct sulfur_buffer_description {
    uint64_t size;
    uint32_t usage;
    sulfur_memory_preference preference;
    sulfur_memory_properties required;
    sulfur_memory_properties preferred;
} sulfur_buffer_description;

typedef struct sulfur_buffer_information {
    uint64_t size;
    uint64_t allocated_size;
    uint32_t usage;
    sulfur_memory_properties memory;
    sulfur_device *device;
} sulfur_buffer_information;

typedef enum sulfur_map_access {
    SULFUR_MAP_READ = 1U,
    SULFUR_MAP_WRITE = 2U,
    SULFUR_MAP_READ_WRITE = 3U,
} sulfur_map_access;

typedef struct sulfur_memory_stats {
    uint32_t active_buffers;
    uint32_t active_allocations;
    uint64_t allocated_bytes;
    uint64_t peak_allocated_bytes;
    uint64_t uploaded_bytes;
    uint64_t downloaded_bytes;
    uint64_t same_device_copied_bytes;
    uint64_t cross_device_copied_bytes;
    uint32_t heap_count;
    sulfur_memory_heap heaps[SULFUR_DEVICE_MAX_MEMORY_HEAPS];
} sulfur_memory_stats;

sulfur_status sulfur_buffer_create(const sulfur_buffer_description *desc,
                                   sulfur_buffer **buffer);
void sulfur_buffer_destroy(sulfur_buffer *buffer);
sulfur_status sulfur_buffer_get_information(const sulfur_buffer *buffer, sulfur_buffer_information *info);
sulfur_status sulfur_buffer_map(sulfur_buffer *buffer, uint64_t offset, uint64_t size,
                                sulfur_map_access access, void **data);
sulfur_status sulfur_buffer_unmap(sulfur_buffer *buffer);
sulfur_status sulfur_buffer_write(sulfur_buffer *buffer, uint64_t offset,
                                  const void *data, uint64_t size);
sulfur_status sulfur_buffer_read(sulfur_buffer *buffer, uint64_t offset,
                                 void *data, uint64_t size);
sulfur_status sulfur_buffer_copy(sulfur_buffer *source, uint64_t source_offset,
                                 sulfur_buffer *destination, uint64_t destination_offset,
                                 uint64_t size);
sulfur_status sulfur_device_memory_stats(const sulfur_device *device, sulfur_memory_stats *stats);

#endif
