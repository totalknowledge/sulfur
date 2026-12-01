#ifndef SULFUR_SCHEDULER_NATIVE_H
#define SULFUR_SCHEDULER_NATIVE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sulfur_scheduler_native_range_fn)(void *user, uint64_t first, uint64_t end, uint32_t worker);

enum { SULFUR_SCHEDULER_NATIVE_MAX_WORKERS = 64 };

uint32_t sulfur_scheduler_run_native(uint64_t elements, double work_estimate,
    sulfur_scheduler_native_range_fn execute, void *user);

#ifdef __cplusplus
}
#endif
#endif
