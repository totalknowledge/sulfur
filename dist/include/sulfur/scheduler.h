#ifndef SULFUR_SCHEDULER_H
#define SULFUR_SCHEDULER_H

#include <sulfur/compute.h>

typedef struct sulfur_scheduler sulfur_scheduler;

typedef sulfur_status (*sulfur_scheduler_collect_fn)(void *user, uint64_t first,
                                                     uint32_t count, const void *data,
                                                     uint64_t size);

typedef struct sulfur_scheduler_binding {
    uint32_t binding;
    const void *input;
    void *output;
    uint64_t bytes_per_element;
    uint64_t shared_bytes;
    uint64_t partial_bytes;
    uint64_t halo_elements;
    sulfur_scheduler_collect_fn collect;
} sulfur_scheduler_binding;

typedef sulfur_status (*sulfur_scheduler_partition_fn)(void *user, uint64_t first,
                                                         uint32_t count, void *push_constants,
                                                         uint32_t push_constant_size,
                                                         uint32_t workgroups[3]);
typedef void (*sulfur_scheduler_native_fn)(void *user, uint64_t first, uint64_t end, uint32_t worker);

typedef struct sulfur_scheduler_workload {
    sulfur_compute_program *program;
    uint64_t element_count;
    const sulfur_scheduler_binding *bindings;
    uint32_t binding_count;
    sulfur_scheduler_partition_fn partition;
    void *user;
    uint64_t profile_key;
    sulfur_scheduler_native_fn native_partition;
    void *native_user;
} sulfur_scheduler_workload;

typedef struct sulfur_scheduler_device_result {
    size_t discovered_index;
    char name[256];
    bool eligible;
    bool participated;
    const char *exclusion_reason;
    uint64_t assigned_elements;
    uint64_t completed_elements;
    uint64_t partitions;
    uint64_t min_partition;
    uint64_t max_partition;
    double upload_seconds;
    double compute_host_seconds;
    double compute_device_seconds;
    double readback_seconds;
    double buffer_setup_seconds;
    uint64_t buffer_allocations;
    uint64_t buffer_reuses;
    double estimated_elements_per_second;
    double observed_elements_per_second;
    uint64_t peak_allocated_bytes;
    uint64_t retained_allocated_bytes;
    uint64_t active_buffer_bytes;
    uint64_t cached_buffer_bytes;
    uint64_t staging_bytes;
} sulfur_scheduler_device_result;

typedef struct sulfur_scheduler_result {
    uint64_t total_elements;
    uint64_t completed_elements;
    uint64_t partitions;
    size_t discovered_devices;
    size_t eligible_devices;
    size_t participating_devices;
    /* Complete successful call latency, including preparation and result construction. */
    double elapsed_seconds;
    /* Worker execution interval; useful for excluding one-time initialization from profiles. */
    double execution_seconds;
    double initialization_seconds;
    double elements_per_second;
    uint64_t failed_partitions;
    uint64_t worker_creations;
    size_t device_result_count;
    sulfur_scheduler_device_result *devices;
    uint64_t native_elements;
    uint32_t native_workers;
} sulfur_scheduler_result;

sulfur_status sulfur_scheduler_create(sulfur_scheduler **scheduler);
void sulfur_scheduler_destroy(sulfur_scheduler *scheduler);
sulfur_status sulfur_scheduler_execute(sulfur_scheduler *scheduler,
                                       const sulfur_scheduler_workload *workload,
                                       sulfur_scheduler_result *result);
void sulfur_scheduler_result_destroy(sulfur_scheduler_result *result);

#endif
