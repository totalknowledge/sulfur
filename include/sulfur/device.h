#ifndef SULFUR_DEVICE_H
#define SULFUR_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_DEVICE_UUID_SIZE 16
#define SULFUR_DEVICE_MAX_MEMORY_HEAPS 16
#define SULFUR_DEVICE_MAX_MEMORY_TYPES 32
#define SULFUR_DEVICE_MAX_QUEUE_FAMILIES 32
#define SULFUR_DEVICE_MAX_COOP_MATRIX_MODES 32

typedef enum sulfur_status {
    SULFUR_STATUS_SUCCESS = 0,
    SULFUR_STATUS_INVALID_ARGUMENT,
    SULFUR_STATUS_INVALID_DEVICE_INDEX,
    SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION,
    SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION,
    SULFUR_STATUS_NO_PHYSICAL_DEVICES,
    SULFUR_STATUS_ENUMERATION_FAILED,
    SULFUR_STATUS_INITIALIZATION_FAILED,
    SULFUR_STATUS_ALLOCATION_FAILED,
    SULFUR_STATUS_UNSUPPORTED,
    SULFUR_STATUS_RESOURCE_BUSY,
    SULFUR_STATUS_INVALID_RANGE,
    SULFUR_STATUS_DEVICE_LOST,
    SULFUR_STATUS_TRANSFER_FAILED,
    SULFUR_STATUS_INVALID_PROGRAM,
    SULFUR_STATUS_COMPUTE_FAILED,
} sulfur_status;

typedef enum sulfur_device_type {
    SULFUR_DEVICE_TYPE_OTHER = 0,
    SULFUR_DEVICE_TYPE_CPU,
    SULFUR_DEVICE_TYPE_INTEGRATED_GPU,
    SULFUR_DEVICE_TYPE_DISCRETE_GPU,
    SULFUR_DEVICE_TYPE_VIRTUAL_GPU,
} sulfur_device_type;

typedef struct sulfur_memory_heap {
    uint32_t index;
    uint64_t size;
    bool device_local;
    bool available;
    bool budget_available;
    uint64_t budget;
    uint64_t usage;
} sulfur_memory_heap;

typedef struct sulfur_memory_type {
    uint32_t index;
    uint32_t heap_index;
    bool host_visible;
    bool host_coherent;
    bool host_cached;
    bool device_local;
    bool available;
} sulfur_memory_type;

typedef struct sulfur_queue_family {
    uint32_t index;
    uint32_t queue_count;
    bool compute;
    bool graphics;
    bool transfer;
    bool sparse_binding;
} sulfur_queue_family;

typedef struct sulfur_compute_capabilities {
    bool integer_8;
    bool integer_16;
    bool integer_32;
    bool integer_64;
    bool float_16;
    bool float_32;
    bool float_64;
    bool storage_buffer_8;
    bool storage_buffer_16;
    bool storage_buffer_integer_64;
    bool storage_buffer_float_16;
    bool storage_buffer_float_32;
    bool storage_buffer_float_64;
    bool atomic_storage_buffer;
    bool atomic_storage_image;
    bool subgroup_arithmetic;
    bool subgroup_ballot;
    bool subgroup_vote;
    bool subgroup_shuffle;
    bool subgroup_compute;
    bool cooperative_matrix;
    bool ray_query;
    bool integer_dot_product;
} sulfur_compute_capabilities;

typedef enum sulfur_coop_matrix_type {
    SULFUR_COOP_TYPE_OTHER = 0,
    SULFUR_COOP_TYPE_F16,
    SULFUR_COOP_TYPE_F32,
    SULFUR_COOP_TYPE_F64,
    SULFUR_COOP_TYPE_BF16,
    SULFUR_COOP_TYPE_S8,
    SULFUR_COOP_TYPE_U8,
    SULFUR_COOP_TYPE_S32,
    SULFUR_COOP_TYPE_U32,
} sulfur_coop_matrix_type;

typedef struct sulfur_coop_matrix_mode {
    uint32_t m;
    uint32_t n;
    uint32_t k;
    sulfur_coop_matrix_type a_type;
    sulfur_coop_matrix_type b_type;
    sulfur_coop_matrix_type c_type;
    sulfur_coop_matrix_type result_type;
    bool saturating_accumulation;
    bool subgroup_scope;
} sulfur_coop_matrix_mode;

typedef struct sulfur_specialized_properties {
    uint32_t subgroup_size;
    uint32_t min_subgroup_size;
    uint32_t max_subgroup_size;
    bool subgroup_size_control;
    bool has_coop_matrix_ext;
    bool has_ray_query_ext;
    bool has_acceleration_structure_ext;
    bool has_buffer_device_address_ext;
    bool has_integer_dot_product_ext;
    bool vulkan_memory_model;
    uint32_t coop_matrix_mode_count;
    sulfur_coop_matrix_mode coop_matrix_modes[SULFUR_DEVICE_MAX_COOP_MATRIX_MODES];
} sulfur_specialized_properties;

typedef struct sulfur_compute_limits {
    uint32_t max_workgroup_count[3];
    uint32_t max_workgroup_size[3];
    uint32_t max_workgroup_invocations;
    uint32_t max_shared_memory_size;
    uint64_t max_storage_buffer_range;
    uint64_t max_uniform_buffer_range;
    uint32_t max_memory_allocation_count;
    uint64_t min_storage_buffer_offset_alignment;
    uint64_t min_uniform_buffer_offset_alignment;
} sulfur_compute_limits;

typedef struct sulfur_device_info {
    char name[256];
    char driver_name[256];
    char driver_info[4096];
    sulfur_device_type type;
    uint32_t vendor_id;
    uint32_t device_id;
    uint8_t uuid[SULFUR_DEVICE_UUID_SIZE];
    uint32_t vulkan_api_version;
    uint32_t vulkan_api_major;
    uint32_t vulkan_api_minor;
    uint32_t vulkan_api_patch;
    uint32_t driver_version;

    uint64_t total_device_local_memory;
    uint32_t memory_heap_count;
    sulfur_memory_heap memory_heaps[SULFUR_DEVICE_MAX_MEMORY_HEAPS];
    uint32_t memory_type_count;
    sulfur_memory_type memory_types[SULFUR_DEVICE_MAX_MEMORY_TYPES];

    uint32_t queue_family_count;
    sulfur_queue_family queue_families[SULFUR_DEVICE_MAX_QUEUE_FAMILIES];

    sulfur_compute_capabilities capabilities;
    sulfur_compute_limits limits;
    sulfur_specialized_properties specialized;
} sulfur_device_info;

typedef struct sulfur_device_context sulfur_device_context;
typedef struct sulfur_device sulfur_device;

sulfur_status sulfur_device_init(sulfur_device_context **context);
sulfur_status sulfur_device_count(const sulfur_device_context *context, size_t *count);
sulfur_status sulfur_device_get(const sulfur_device_context *context, size_t index, sulfur_device_info *info);
void sulfur_device_destroy(sulfur_device_context *context);
sulfur_status sulfur_device_open(sulfur_device_context *context, size_t index,
                                 const sulfur_compute_capabilities *requested_features,
                                 sulfur_device **device);
sulfur_status sulfur_device_close(sulfur_device *device);
sulfur_status sulfur_device_enabled_features(const sulfur_device *device,
                                              sulfur_compute_capabilities *features);

const char *sulfur_status_string(sulfur_status status);

#ifdef __cplusplus
}
#endif

#endif
