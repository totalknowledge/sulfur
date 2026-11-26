#ifndef SULFUR_COMPUTE_H
#define SULFUR_COMPUTE_H

#include <sulfur/memory.h>

typedef struct sulfur_compute_program sulfur_compute_program;
typedef struct sulfur_compute_pipeline sulfur_compute_pipeline;
typedef struct sulfur_compute_execution sulfur_compute_execution;

typedef enum sulfur_compute_binding_kind {
    SULFUR_COMPUTE_STORAGE_BUFFER,
    SULFUR_COMPUTE_UNIFORM_BUFFER,
} sulfur_compute_binding_kind;

typedef enum sulfur_compute_access {
    SULFUR_COMPUTE_READ = 1U,
    SULFUR_COMPUTE_WRITE = 2U,
    SULFUR_COMPUTE_READ_WRITE = 3U,
} sulfur_compute_access;

typedef struct sulfur_compute_binding_desc {
    uint32_t binding;
    sulfur_compute_binding_kind kind;
    sulfur_compute_access access;
} sulfur_compute_binding_desc;

typedef struct sulfur_compute_program_desc {
    const void *spirv;
    size_t spirv_size;
    const char *entry_point;
    const sulfur_compute_binding_desc *bindings;
    uint32_t binding_count;
    uint32_t push_constant_size;
    uint32_t local_size[3];
    uint32_t shared_memory_bytes;
    sulfur_compute_capabilities required_features;
} sulfur_compute_program_desc;

typedef struct sulfur_compute_buffer_binding {
    uint32_t binding;
    sulfur_buffer *buffer;
    uint64_t offset;
    uint64_t size;
} sulfur_compute_buffer_binding;

typedef enum sulfur_compute_dependency_flags {
    SULFUR_COMPUTE_DEPENDENCY_NONE = 0U,
    SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE = 1U << 0U,
    SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ = 1U << 1U,
    SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_WRITE = 1U << 2U,
    SULFUR_COMPUTE_DEPENDENCY_ALL =
        SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
        SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ |
        SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_WRITE,
} sulfur_compute_dependency_flags;

typedef struct sulfur_compute_dispatch {
    const sulfur_compute_buffer_binding *bindings;
    uint32_t binding_count;
    const void *push_constants;
    uint32_t push_constant_size;
    uint32_t workgroups[3];
} sulfur_compute_dispatch;

typedef struct sulfur_compute_stage {
    sulfur_compute_pipeline *pipeline;
    sulfur_compute_dispatch dispatch;
    uint32_t dependencies;
} sulfur_compute_stage;

typedef struct sulfur_compute_batch {
    const sulfur_compute_stage *stages;
    uint32_t stage_count;
    bool measure_stages;
    /* Optional caller-supplied output array populated by sulfur_compute_execute_batch
     * when measure_stages is true. Ignored by sulfur_compute_submit_batch; use
     * sulfur_compute_execution_stage_times after sulfur_compute_wait for async batches. */
    double *stage_device_seconds;
    uint32_t stage_device_capacity;
} sulfur_compute_batch;

typedef struct sulfur_compute_timing {
    /* Submission through fence completion for both synchronous and asynchronous calls. */
    double host_seconds;
    double device_seconds;
    bool device_time_available;
    /* Validation, resource acquisition, command recording, and queue submission. */
    double preparation_seconds;
    /* Full sulfur_compute_execute call, including cleanup; zero after submit/wait. */
    double complete_host_seconds;
    double resource_acquisition_seconds;
    double descriptor_seconds;
    double command_recording_seconds;
    double queue_submission_seconds;
    double fence_wait_seconds;
    double timestamp_read_seconds;
    double cleanup_seconds;
    uint32_t stage_count;
    uint32_t barrier_count;
} sulfur_compute_timing;

typedef struct sulfur_compute_resource_stats {
    /* Cumulative counts for one logical device's lifetime. */
    uint64_t descriptor_pool_creations;
    uint64_t descriptor_set_allocations;
    uint64_t descriptor_set_reuses;
    uint64_t command_buffer_allocations;
    uint64_t command_buffer_reuses;
    uint64_t fence_creations;
    uint64_t fence_reuses;
    uint64_t query_pool_creations;
    uint64_t query_pool_reuses;
    uint64_t submissions;
} sulfur_compute_resource_stats;

sulfur_status sulfur_compute_program_create(const sulfur_compute_program_desc *desc,
                                             sulfur_compute_program **program);
sulfur_status sulfur_compute_program_destroy(sulfur_compute_program *program);
sulfur_status sulfur_compute_prepare(sulfur_compute_program *program, sulfur_device *device,
                                      sulfur_compute_pipeline **pipeline);
sulfur_status sulfur_compute_pipeline_destroy(sulfur_compute_pipeline *pipeline);
sulfur_status sulfur_compute_submit(sulfur_compute_pipeline *pipeline,
                                     const sulfur_compute_dispatch *dispatch,
                                     sulfur_compute_execution **execution);
sulfur_status sulfur_compute_submit_batch(const sulfur_compute_batch *batch,
                                          sulfur_compute_execution **execution);
sulfur_status sulfur_compute_wait(sulfur_compute_execution *execution,
                                   sulfur_compute_timing *timing);
sulfur_status sulfur_compute_execution_stage_times(const sulfur_compute_execution *execution,
                                                   double *stage_device_seconds,
                                                   uint32_t capacity,
                                                   uint32_t *stage_count);
sulfur_status sulfur_compute_execution_destroy(sulfur_compute_execution *execution);
sulfur_status sulfur_compute_execute(sulfur_compute_pipeline *pipeline,
                                      const sulfur_compute_dispatch *dispatch,
                                      sulfur_compute_timing *timing);
sulfur_status sulfur_compute_execute_batch(const sulfur_compute_batch *batch,
                                           sulfur_compute_timing *timing);
sulfur_status sulfur_compute_device_stats(const sulfur_device *device,
                                          sulfur_compute_resource_stats *stats);

#endif
