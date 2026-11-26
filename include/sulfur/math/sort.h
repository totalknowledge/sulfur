#ifndef SULFUR_MATH_SORT_H
#define SULFUR_MATH_SORT_H

#include <sulfur/math.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_sort_u32(sulfur_math_context *context, uint32_t *values, uint64_t count);
sulfur_status sulfur_sort_u64(sulfur_math_context *context, uint64_t *values, uint64_t count);
sulfur_status sulfur_sort_f32(sulfur_math_context *context, float *values, uint64_t count);
sulfur_status sulfur_sort_f64(sulfur_math_context *context, double *values, uint64_t count);

#ifdef __cplusplus
}
#endif

#endif
