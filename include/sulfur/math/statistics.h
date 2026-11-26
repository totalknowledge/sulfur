#ifndef SULFUR_MATH_STATISTICS_H
#define SULFUR_MATH_STATISTICS_H

#include <sulfur/math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_random_walk_stats {
    double mean_displacement;
    double mean_squared_displacement;
    double variance;
    double max_displacement;
} sulfur_random_walk_stats;

sulfur_status sulfur_random_walk_2d_f32(sulfur_math_context *context, uint64_t trials,
                                        uint32_t steps, uint64_t seed,
                                        sulfur_random_walk_stats *stats);
sulfur_status sulfur_random_walk_2d_f64(sulfur_math_context *context, uint64_t trials,
                                        uint32_t steps, uint64_t seed,
                                        sulfur_random_walk_stats *stats);

#ifdef __cplusplus
}
#endif

#endif
