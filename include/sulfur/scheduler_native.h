#ifndef SULFUR_SCHEDULER_NATIVE_H
#define SULFUR_SCHEDULER_NATIVE_H

#include <stdint.h>
#include <stdbool.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sulfur_scheduler_native_range_function)(void *user, uint64_t first, uint64_t end, uint32_t worker);

enum { SULFUR_SCHEDULER_NATIVE_MAX_WORKERS = 64 };

uint32_t sulfur_scheduler_run_native(uint64_t elements, double work_estimate,
    sulfur_scheduler_native_range_function execute, void *user);

typedef struct sulfur_scheduler_native_job sulfur_scheduler_native_job;

typedef struct sulfur_scheduler_native_result {
    sulfur_status status;
    bool cancelled;
} sulfur_scheduler_native_result;

typedef sulfur_status (*sulfur_scheduler_native_job_function)(const sulfur_scheduler_native_job *job, void *user);
typedef void (*sulfur_scheduler_native_complete_function)(void *user, sulfur_scheduler_native_result result);

sulfur_status sulfur_scheduler_submit_native(sulfur_scheduler_native_job_function execute, void *user,
    sulfur_scheduler_native_complete_function complete, sulfur_scheduler_native_job **job);
bool sulfur_scheduler_native_job_cancelled(const sulfur_scheduler_native_job *job);
void sulfur_scheduler_native_job_cancel(sulfur_scheduler_native_job *job);
bool sulfur_scheduler_native_job_poll(sulfur_scheduler_native_job *job, sulfur_scheduler_native_result *result);
sulfur_status sulfur_scheduler_native_job_join(sulfur_scheduler_native_job *job, sulfur_scheduler_native_result *result);
void sulfur_scheduler_native_job_release(sulfur_scheduler_native_job *job);

#ifdef __cplusplus
}
#endif
#endif
