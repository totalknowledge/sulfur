#ifndef SULFUR_MATH_COMPACTION_H
#define SULFUR_MATH_COMPACTION_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_compact_op {
    SULFUR_COMPACT_GT = 0,
    SULFUR_COMPACT_GE,
    SULFUR_COMPACT_LT,
    SULFUR_COMPACT_LE,
    SULFUR_COMPACT_EQ,
    SULFUR_COMPACT_NE,
    SULFUR_COMPACT_RANGE,
} sulfur_compact_op;

/*
 * Order-preserving stream compaction for 32-bit and 64-bit integer and floating-point arrays.
 *
 * Contract:
 * - Preserves exact relative order of selected elements.
 * - For SULFUR_COMPACT_RANGE, selects elements satisfying threshold_a <= x && x <= threshold_b.
 *   For all other operations, compares x against threshold_a and ignores threshold_b.
 * - Always writes the exact total selected element count to *out_count on valid inputs.
 * - If out == NULL && out_capacity == 0, performs a count query and returns SULFUR_STATUS_SUCCESS.
 * - If out != NULL && out_capacity < selected, writes the first out_capacity matching elements
 *   (when out_capacity > 0) and returns SULFUR_STATUS_INVALID_RANGE with exact *out_count.
 * - In-place aliasing (out == in) is supported; partial overlaps (out != in with overlapping
 *   ranges) are rejected with SULFUR_STATUS_INVALID_ARGUMENT.
 */
sulfur_status sulfur_compact_i32(sulfur_math_context *context,
                                 const int32_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 int32_t threshold_a, int32_t threshold_b,
                                 int32_t *out, uint64_t out_capacity,
                                 uint64_t *out_count);

sulfur_status sulfur_compact_u32(sulfur_math_context *context,
                                 const uint32_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 uint32_t threshold_a, uint32_t threshold_b,
                                 uint32_t *out, uint64_t out_capacity,
                                 uint64_t *out_count);

sulfur_status sulfur_compact_i64(sulfur_math_context *context,
                                 const int64_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 int64_t threshold_a, int64_t threshold_b,
                                 int64_t *out, uint64_t out_capacity,
                                 uint64_t *out_count);

sulfur_status sulfur_compact_u64(sulfur_math_context *context,
                                 const uint64_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 uint64_t threshold_a, uint64_t threshold_b,
                                 uint64_t *out, uint64_t out_capacity,
                                 uint64_t *out_count);

sulfur_status sulfur_compact_f32(sulfur_math_context *context,
                                 const float *in, uint64_t count,
                                 sulfur_compact_op op,
                                 float threshold_a, float threshold_b,
                                 float *out, uint64_t out_capacity,
                                 uint64_t *out_count);

sulfur_status sulfur_compact_f64(sulfur_math_context *context,
                                 const double *in, uint64_t count,
                                 sulfur_compact_op op,
                                 double threshold_a, double threshold_b,
                                 double *out, uint64_t out_capacity,
                                 uint64_t *out_count);

#ifdef __cplusplus
}
#endif

#endif
