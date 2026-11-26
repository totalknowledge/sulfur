#ifndef SULFUR_SCHEDULER_INTERNAL_H
#define SULFUR_SCHEDULER_INTERNAL_H

#include <sulfur/scheduler.h>
#include "compute/compute_internal.h"

#include <pthread.h>

#define SULFUR_SCHEDULER_BUFFER_BYTES (32ULL * 1024ULL * 1024ULL)

typedef struct sulfur_scheduler_device {
    sulfur_device_info info;
    sulfur_device *device;
    sulfur_compute_program *program;
    sulfur_compute_program *profile_program;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer **buffers;
    sulfur_buffer *upload_staging;
    sulfur_buffer *readback_staging;
    uint64_t buffer_elements;
    uint32_t buffer_count;
    uint64_t profile_key;
    uint64_t profile_layout;
    double seconds_per_element;
    double fixed_seconds;
    double variable_seconds_per_element;
    uint64_t profile_samples;
    double upload_fixed;
    double upload_per_element;
    double readback_fixed;
    double readback_per_element;
    double compute_per_element;
    double submission_fixed;
    double previous_upload;
    double previous_readback;
    uint64_t previous_profile_elements;
    double relative_variability;
    double bias_scale;
    int32_t shift_streak;
} sulfur_scheduler_device;

typedef struct sulfur_scheduler_history {
    const sulfur_compute_program *program;
    uint64_t profile_key;
    uint64_t element_count;
    uint64_t layout;
    size_t device_count;
    bool *active_mask;
    double *last_shares;
    double *best_shares;
    double last_elapsed;
    double best_elapsed;
    double ema_elapsed;
    uint64_t warm_runs;
    uint32_t regression_streak;
    uint32_t imbalance_streak;
    size_t last_bottleneck;
    bool revert_to_best;
} sulfur_scheduler_history;

struct sulfur_scheduler {
    sulfur_device_context *context;
    sulfur_scheduler_device *devices;
    size_t count;
    sulfur_scheduler_history history;
};

typedef struct sulfur_scheduler_run {
    const sulfur_scheduler_workload *workload;
    sulfur_scheduler_result *result;
    sulfur_scheduler *scheduler;
    uint64_t layout;
    pthread_mutex_t mutex;
    pthread_cond_t phase;
    uint64_t next;
    struct sulfur_scheduler_worker *workers;
    size_t worker_count;
    size_t active_workers;
    size_t arrived;
    bool exploring;
    sulfur_status error;
} sulfur_scheduler_run;

typedef struct sulfur_scheduler_worker {
    sulfur_scheduler_run *run;
    size_t index;
    uint64_t capacity;
    uint64_t target;
    uint64_t reserved_first;
    uint64_t reserved_count;
    uint64_t planned_elements;
    double predicted_seconds;
    pthread_t thread;
    bool started;
} sulfur_scheduler_worker;

uint64_t sulfur_scheduler_capacity(const sulfur_device_info *info,
                                   const sulfur_scheduler_workload *workload);
sulfur_status sulfur_scheduler_validate(const sulfur_scheduler_workload *workload);
sulfur_status sulfur_scheduler_buffers(sulfur_scheduler_device *device,
                                      const sulfur_scheduler_workload *workload,
                                      uint64_t elements, uint64_t capacity,
                                      sulfur_scheduler_device_result *result);
void sulfur_scheduler_plan(sulfur_scheduler_run *run);
double sulfur_scheduler_cost(const sulfur_scheduler_device *device, uint64_t elements);
double sulfur_scheduler_completion_time(const sulfur_scheduler_device *device,
                                        uint64_t elements, uint64_t capacity);
void sulfur_scheduler_observe(sulfur_scheduler_device *device, uint32_t count,
                              double upload, double host_compute, double device_compute,
                              double readback, bool device_time_available);
void sulfur_scheduler_evaluate(sulfur_scheduler *scheduler,
                               const sulfur_scheduler_workload *workload,
                               uint64_t layout,
                               const sulfur_scheduler_worker *workers,
                               const sulfur_scheduler_result *result,
                               bool explored);
void *sulfur_scheduler_worker_run(void *argument);

#endif
