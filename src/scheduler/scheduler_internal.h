#ifndef SULFUR_SCHEDULER_INTERNAL_H
#define SULFUR_SCHEDULER_INTERNAL_H

#include "scheduler/native_internal.h"

#include <sulfur/scheduler.h>
#include "compute/compute_internal.h"

#include "platform/platform_internal.h"


#define SULFUR_SCHEDULER_PROFILE_MAX 32U
#define SULFUR_SCHEDULER_HISTORY_MAX 16U
#define SULFUR_SCHEDULER_RESIDENT_SLOTS 8U
#define SULFUR_SCHEDULER_PIPELINE_CACHE 16U
#define SULFUR_SCHEDULER_RESIDENT_LAYOUT 0x5245534944454E54ULL

typedef enum sulfur_resident_state {
    SULFUR_RESIDENT_UNINITIALIZED = 0,
    SULFUR_RESIDENT_VALID,
    SULFUR_RESIDENT_DIRTY,
} sulfur_resident_state;

typedef struct sulfur_byte_range {
    uint64_t offset;
    uint64_t size;
} sulfur_byte_range;

typedef struct sulfur_resident_slot {
    sulfur_buffer *buffer;
    uint64_t capacity;
    sulfur_byte_range *valid_ranges;
    uint32_t valid_range_count;
    uint32_t valid_range_capacity;
    sulfur_resident_state state;
    uint64_t generation;
} sulfur_resident_slot;

typedef struct sulfur_pipeline_cache_entry {
    uint64_t program_id;
    sulfur_compute_pipeline *pipeline;
} sulfur_pipeline_cache_entry;

typedef struct sulfur_scheduler_profile {
    uint64_t program_id;
    uint64_t profile_key;
    uint64_t layout;
    uint64_t element_count;
    uint64_t samples;
    double fixed_seconds;
    double variable_seconds_per_element;
    double seconds_per_element;
    double upload_fixed;
    double upload_per_element;
    double readback_fixed;
    double readback_per_element;
    double compute_per_element;
    double submission_fixed;
    double previous_upload;
    double previous_readback;
    double relative_variability;
    double bias_scale;
    int32_t shift_streak;
} sulfur_scheduler_profile;

typedef struct sulfur_scheduler_device {
    sulfur_device_information info;
    sulfur_device *device;
    uint64_t program_id;
    uint64_t profile_program_id;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer **buffers;
    sulfur_buffer **cached_buffers;
    sulfur_buffer *upload_staging;
    sulfur_buffer *readback_staging;
    void *partial_scratch;
    uint64_t partial_scratch_size;
    void *push_storage;
    uint32_t push_capacity;
    sulfur_compute_buffer_binding *binding_storage;
    uint32_t binding_capacity;
    uint64_t buffer_elements;
    uint64_t cached_elements;
    uint32_t buffer_count;
    uint32_t cached_count;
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
    sulfur_scheduler_profile profiles[SULFUR_SCHEDULER_PROFILE_MAX];
    uint32_t profile_count;
    uint32_t profile_next;
    sulfur_resident_slot resident_slots[SULFUR_SCHEDULER_RESIDENT_SLOTS];
    sulfur_buffer *resident_upload_staging;
    sulfur_buffer *resident_readback_staging;
    uint64_t resident_staging_capacity;
    sulfur_pipeline_cache_entry resident_pipelines[SULFUR_SCHEDULER_PIPELINE_CACHE];
    uint32_t resident_pipeline_count;
    uint32_t resident_pipeline_next;
    uint64_t memory_budget_override;
} sulfur_scheduler_device;

typedef struct sulfur_scheduler_history {
    uint64_t program_id;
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
    bool used;
} sulfur_scheduler_history;

typedef struct sulfur_scheduler_thread {
    struct sulfur_scheduler *scheduler;
    size_t index;
    pthread_t handle;
    uint64_t seen_generation;
    bool started;
    void *resident_argument;
} sulfur_scheduler_thread;

struct sulfur_scheduler {
    sulfur_device_context *context;
    sulfur_scheduler_device *devices;
    size_t count;
    sulfur_scheduler_history histories[SULFUR_SCHEDULER_HISTORY_MAX];
    uint32_t history_count;
    uint32_t history_next;
    struct sulfur_scheduler_worker *workers;
    sulfur_scheduler_thread *threads;
    pthread_mutex_t worker_mutex;
    pthread_cond_t worker_ready;
    pthread_cond_t worker_done;
    pthread_mutex_t phase_mutex;
    pthread_cond_t phase_cond;
    bool worker_sync_ready;
    bool stopping;
    uint64_t generation;
    size_t pending;
    void *(*resident_execute)(void *);
};

typedef struct sulfur_scheduler_run {
    const sulfur_scheduler_workload *workload;
    sulfur_scheduler_result *result;
    sulfur_scheduler *scheduler;
    uint64_t layout;
    pthread_mutex_t *mutex;
    pthread_cond_t *phase;
    uint64_t next;
    struct sulfur_scheduler_worker *workers;
    size_t worker_count;
    size_t active_workers;
    size_t arrived;
    uint64_t native_end;
    bool native_done;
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
    bool started;
} sulfur_scheduler_worker;

uint64_t sulfur_scheduler_capacity(const sulfur_device_information *info,
                                   const sulfur_scheduler_workload *workload);
uint64_t sulfur_scheduler_device_available_bytes(const sulfur_scheduler_device *dev,
                                                 bool prefer_device_local);
uint64_t sulfur_scheduler_device_capacity(const sulfur_scheduler_device *dev,
                                          const sulfur_scheduler_workload *workload,
                                          uint64_t *preferred_out);
void sulfur_scheduler_evict_idle(sulfur_scheduler *scheduler, size_t device_index,
                                 bool evict_ordinary, bool evict_resident);
sulfur_status sulfur_scheduler_validate(const sulfur_scheduler_workload *workload);
sulfur_status sulfur_scheduler_resident_device(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t profile_key,
                                              uint64_t element_count,
                                              uint64_t largest_buffer_bytes,
                                              uint64_t total_buffer_bytes,
                                              sulfur_device **device,
                                              size_t *index);
sulfur_status sulfur_scheduler_resident_pipeline(sulfur_scheduler *scheduler,
                                                 size_t device_index,
                                                 sulfur_compute_program *program,
                                                 sulfur_compute_pipeline **pipeline);
void sulfur_scheduler_resident_begin(sulfur_scheduler *scheduler, size_t device_index);
sulfur_status sulfur_scheduler_resident_acquire(sulfur_scheduler *scheduler,
                                                size_t device_index,
                                                uint32_t slot_index,
                                                uint64_t bytes,
                                                sulfur_buffer **buffer_out,
                                                uint64_t *allocations,
                                                uint64_t *reuses);
sulfur_status sulfur_scheduler_resident_upload(sulfur_scheduler *scheduler,
                                               size_t device_index,
                                               uint32_t slot_index,
                                               const void *src,
                                               uint64_t offset,
                                               uint64_t size,
                                               double *elapsed_seconds,
                                               uint64_t *bytes_transferred);
sulfur_status sulfur_scheduler_resident_readback(sulfur_scheduler *scheduler,
                                                 size_t device_index,
                                                 uint32_t slot_index,
                                                 void *dst,
                                                 uint64_t offset,
                                                 uint64_t size,
                                                 double *elapsed_seconds,
                                                 uint64_t *bytes_transferred);
void sulfur_scheduler_resident_mark_written(sulfur_scheduler *scheduler,
                                            size_t device_index,
                                            uint32_t slot_index,
                                            uint64_t valid_bytes);
sulfur_status sulfur_scheduler_resident_mark_range(sulfur_scheduler *scheduler,
                                                   size_t device_index,
                                                   uint32_t slot_index,
                                                   uint64_t offset,
                                                   uint64_t size);
sulfur_status sulfur_scheduler_resident_exchange(sulfur_scheduler *scheduler,
                                                 size_t src_device_index,
                                                 uint32_t src_slot,
                                                 size_t dst_device_index,
                                                 uint32_t dst_slot,
                                                 uint64_t src_offset,
                                                 uint64_t dst_offset,
                                                 uint64_t size,
                                                 double *elapsed_seconds,
                                                 uint64_t *cross_device_bytes);
size_t sulfur_scheduler_resident_plan(const sulfur_scheduler *scheduler,
    const sulfur_compute_program *program, uint64_t profile_key, uint64_t element_count,
    uint64_t total_buffer_bytes, uint64_t comm_bytes_per_step, uint32_t steps,
    const size_t *indices, const double *estimates, size_t count);
sulfur_status sulfur_scheduler_select_devices(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t profile_key,
                                              uint64_t element_count,
                                              uint64_t largest_buffer_bytes,
                                              uint64_t total_buffer_bytes,
                                              uint64_t comm_bytes_per_step,
                                              uint32_t steps,
                                              bool allow_heterogeneous,
                                              size_t max_devices,
                                              size_t *out_indices,
                                              double *out_shares,
                                              size_t *out_count);
void sulfur_scheduler_resident_observe(sulfur_scheduler *scheduler,
                                       size_t device_index,
                                       const sulfur_compute_program *program,
                                       uint64_t profile_key,
                                       uint64_t element_count,
                                       double upload_seconds,
                                       double compute_host_seconds,
                                       double compute_device_seconds,
                                       double readback_seconds,
                                       bool device_time_available);
sulfur_status sulfur_scheduler_buffers(sulfur_scheduler_device *device,
                                      const sulfur_scheduler_workload *workload,
                                      uint64_t elements, uint64_t capacity,
                                      sulfur_scheduler_device_result *result);
void sulfur_scheduler_plan(sulfur_scheduler_run *run);
double sulfur_scheduler_cost(const sulfur_scheduler_device *device, uint64_t elements);
double sulfur_scheduler_completion_time(const sulfur_scheduler_device *device,
                                        uint64_t elements, uint64_t capacity);
void sulfur_scheduler_observe(sulfur_scheduler_device *device, uint64_t count,
                              double upload, double host_compute, double device_compute,
                              double readback, bool device_time_available);
void sulfur_scheduler_evaluate(sulfur_scheduler *scheduler,
                               const sulfur_scheduler_workload *workload,
                               uint64_t layout,
                               const sulfur_scheduler_worker *workers,
                               const sulfur_scheduler_result *result,
                               bool explored);
void *sulfur_scheduler_worker_run(void *argument);
void sulfur_scheduler_profile_load(sulfur_scheduler_device *device,
                                   const sulfur_compute_program *program,
                                   uint64_t profile_key, uint64_t layout);
void sulfur_scheduler_profile_store(sulfur_scheduler_device *device,
                                    const sulfur_compute_program *program,
                                    uint64_t profile_key, uint64_t layout);

typedef struct sulfur_scheduler_policy sulfur_scheduler_policy;

typedef enum sulfur_scheduler_strategy {
    SULFUR_SCHEDULER_STRATEGY_NATIVE_SINGLE,
    SULFUR_SCHEDULER_STRATEGY_NATIVE_MULTI,
    SULFUR_SCHEDULER_STRATEGY_SCHEDULED,
} sulfur_scheduler_strategy;

sulfur_scheduler_policy *sulfur_scheduler_policy_create(void);
void sulfur_scheduler_policy_destroy(sulfur_scheduler_policy *policy);
sulfur_native_pool *sulfur_scheduler_native_pool(sulfur_scheduler_policy *policy);
bool sulfur_scheduler_prefer_device(sulfur_scheduler_policy *policy, unsigned op_class, bool fp64,
    double work_ops, uint64_t transfer_bytes);
sulfur_scheduler_strategy sulfur_scheduler_choose_strategy(sulfur_scheduler_policy *policy,
    uint64_t key, double work_ops, uint64_t transfer_bytes, bool allow_native_multi, bool allow_scheduled,
    char *reason, size_t reason_size);
uint32_t sulfur_scheduler_variant_choose(sulfur_scheduler_policy *policy, uint64_t key,
    const uint32_t *candidate_ids, uint32_t candidate_count);
void sulfur_scheduler_variant_observe_ex(sulfur_scheduler_policy *policy, uint64_t key,
    uint32_t candidate_id, double recurring_seconds, bool was_cold);
void sulfur_scheduler_variant_mark_unavailable(sulfur_scheduler_policy *policy, uint64_t key, uint32_t candidate_id);
bool sulfur_scheduler_variant_has_winner(const sulfur_scheduler_policy *policy, uint64_t key, uint32_t *winner_id_out);
void sulfur_scheduler_observe_native(sulfur_scheduler_policy *policy, unsigned op_class, bool fp64,
    double work_ops, double elapsed_seconds, uint32_t workers);
void sulfur_scheduler_observe_device(sulfur_scheduler_policy *policy, unsigned op_class, bool fp64,
    double work_ops, uint64_t transfer_bytes, double compute_device, double compute_host,
    double transfer_seconds, double elapsed_seconds, bool was_cold);
void sulfur_scheduler_observe_resident(sulfur_scheduler_policy *policy, unsigned op_class, bool fp64,
    double work_ops, double transfer_bytes, double transfer_seconds, double elapsed_seconds, double fixed_seconds);
sulfur_status sulfur_scheduler_execute_adaptive(sulfur_scheduler *scheduler, sulfur_scheduler_policy *policy,
    unsigned op_class, bool fp64, double work, uint64_t bytes, const sulfur_scheduler_workload *workload,
    sulfur_scheduler_result *result);
double sulfur_scheduler_native_fraction(const sulfur_scheduler_policy *policy, unsigned op_class,
    bool fp64, double work, uint64_t bytes);
sulfur_status sulfur_scheduler_feature_variant(sulfur_scheduler *scheduler, sulfur_scheduler_policy *policy,
    uint64_t key, sulfur_compute_capabilities features, bool required, uint32_t *variant);
sulfur_status sulfur_scheduler_open_device(sulfur_scheduler *scheduler, size_t index,
    sulfur_compute_capabilities features);
typedef struct sulfur_scheduler_resident_policy {
    double seconds[2];
    uint32_t samples[2];
    bool device_unavailable;
} sulfur_scheduler_resident_policy;
typedef sulfur_status (*sulfur_scheduler_execute_fn)(void *user);
sulfur_status sulfur_scheduler_execute_external_resident(sulfur_scheduler_resident_policy *policy,
    sulfur_device_type device, uint64_t elements, double work, uint32_t explicit_threshold,
    sulfur_scheduler_execute_fn native, sulfur_scheduler_execute_fn vulkan, void *user);
sulfur_status sulfur_scheduler_execute_resident(sulfur_scheduler *scheduler, const size_t *devices,
    size_t count, void *tasks, size_t stride, void *(*execute)(void *));
#endif
