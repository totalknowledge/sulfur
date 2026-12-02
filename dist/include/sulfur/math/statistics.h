#ifndef SULFUR_MATH_STATISTICS_H
#define SULFUR_MATH_STATISTICS_H

#include <sulfur/math/types.h>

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

typedef struct sulfur_kmeans_result {
    uint32_t iterations_run;
    double inertia;
    bool converged;
} sulfur_kmeans_result;

sulfur_status sulfur_kmeans_f32(sulfur_math_context *context, const float *points,
                                uint64_t point_count, uint32_t dims, uint32_t k,
                                uint32_t max_iterations, float tolerance,
                                float *centroids, uint32_t *assignments,
                                sulfur_kmeans_result *result_out);
sulfur_status sulfur_kmeans_f64(sulfur_math_context *context, const double *points,
                                uint64_t point_count, uint32_t dims, uint32_t k,
                                uint32_t max_iterations, double tolerance,
                                double *centroids, uint32_t *assignments,
                                sulfur_kmeans_result *result_out);

sulfur_status sulfur_histogram_i32(sulfur_math_context *context, const int32_t *values,
                                   uint64_t count, int32_t min_val, int32_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out);
sulfur_status sulfur_histogram_u32(sulfur_math_context *context, const uint32_t *values,
                                   uint64_t count, uint32_t min_val, uint32_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out);
sulfur_status sulfur_histogram_i64(sulfur_math_context *context, const int64_t *values,
                                   uint64_t count, int64_t min_val, int64_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out);
sulfur_status sulfur_histogram_u64(sulfur_math_context *context, const uint64_t *values,
                                   uint64_t count, uint64_t min_val, uint64_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out);
sulfur_status sulfur_histogram_f32(sulfur_math_context *context, const float *values,
                                   uint64_t count, float min_val, float max_val,
                                   uint32_t bin_count, uint64_t *bins_out);
sulfur_status sulfur_histogram_f64(sulfur_math_context *context, const double *values,
                                   uint64_t count, double min_val, double max_val,
                                   uint32_t bin_count, uint64_t *bins_out);

#ifdef __cplusplus
}
#endif

#endif
