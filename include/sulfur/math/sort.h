#ifndef SULFUR_MATH_SORT_H
#define SULFUR_MATH_SORT_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_sort_u32(sulfur_math_context *context, uint32_t *values, uint64_t count);
sulfur_status sulfur_sort_u64(sulfur_math_context *context, uint64_t *values, uint64_t count);
sulfur_status sulfur_sort_f32(sulfur_math_context *context, float *values, uint64_t count);
sulfur_status sulfur_sort_f64(sulfur_math_context *context, double *values, uint64_t count);

typedef struct sulfur_sort_diagnostics {
    char algorithm[64];
    uint32_t radix_bits;
    uint32_t radix_passes;
    uint32_t dispatches;
    uint32_t submissions;
    double histogram_host_seconds;
    double histogram_device_seconds;
    double prefix_host_seconds;
    double prefix_device_seconds;
    double scatter_host_seconds;
    double scatter_device_seconds;
    double convert_seconds;
    double reconstruct_seconds;
    double merge_seconds;
    uint64_t temp_host_bytes;
    uint64_t temp_device_bytes;
    bool has_device_time;
    bool has_histogram_time;
    bool has_prefix_time;
    bool has_scatter_time;
} sulfur_sort_diagnostics;

sulfur_status sulfur_math_last_sort_diagnostics(const sulfur_math_context *context,
                                                sulfur_sort_diagnostics *diagnostics);

#ifdef __cplusplus
}
#endif

#endif
