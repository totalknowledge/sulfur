#ifndef SULFUR_BENCHMARK_H
#define SULFUR_BENCHMARK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/math.h>

#define BENCH_MAX_BACKENDS 5U
#define BENCH_MAX_SELECTED 64U
#define BENCH_MAX_BENCHMARKS 64U

typedef enum bench_size_preset {
    BENCH_SIZE_SMALL = 0,
    BENCH_SIZE_MEDIUM,
    BENCH_SIZE_LARGE,
    BENCH_SIZE_EXTREME,
} bench_size_preset;

typedef enum bench_precision {
    BENCH_PREC_FP32 = 0,
    BENCH_PREC_FP64,
} bench_precision;

typedef enum bench_backend_id {
    BENCH_BACKEND_NATIVE_SINGLE = 0,
    BENCH_BACKEND_NATIVE_MULTI,
    BENCH_BACKEND_RAW_VULKAN,
    BENCH_BACKEND_SULFUR_COMPUTE,
    BENCH_BACKEND_SULFUR_MATH,
    BENCH_BACKEND_COUNT,
} bench_backend_id;

typedef enum bench_sort_type {
    BENCH_SORT_U32 = 0,
    BENCH_SORT_U64,
    BENCH_SORT_F32,
    BENCH_SORT_F64,
} bench_sort_type;

typedef enum bench_sort_dist {
    BENCH_DIST_UNIFORM = 0,
    BENCH_DIST_SORTED,
    BENCH_DIST_REVERSE,
    BENCH_DIST_DUPLICATES,
} bench_sort_dist;

typedef enum bench_sort_algo {
    BENCH_SORT_ALGO_AUTO = 0,
    BENCH_SORT_ALGO_BITONIC,
    BENCH_SORT_ALGO_RADIX,
    BENCH_SORT_ALGO_RADIX4,
} bench_sort_algo;

typedef enum bench_reduction_op {
    BENCH_REDUCE_SUM = 0,
    BENCH_REDUCE_MIN,
    BENCH_REDUCE_MAX,
    BENCH_REDUCE_DOT,
    BENCH_REDUCE_MEAN,
    BENCH_REDUCE_PRODUCT,
} bench_reduction_op;

typedef struct bench_sort_diag {
    char algorithm[48];
    char key_type[16];
    char distribution[24];
    uint32_t radix_bits;
    uint32_t radix_passes;
    uint32_t dispatches;
    uint32_t submissions;
    uint32_t participating_devices;
    uint64_t temp_host_bytes;
    uint64_t temp_device_bytes;
    uint64_t buffer_allocations;
    uint64_t buffer_reuses;
    double histogram_host_s;
    double histogram_device_s;
    double prefix_host_s;
    double prefix_device_s;
    double scatter_host_s;
    double scatter_device_s;
    double convert_s;
    double reconstruct_s;
    double merge_s;
    bool has_radix;
    bool has_histogram;
    bool has_prefix;
    bool has_scatter;
    bool has_merge;
    bool has_device_time;
    bool has_buffer_counts;
} bench_sort_diag;

typedef struct bench_config {
    bool list_only;
    bool help_only;
    bench_size_preset size;
    bench_precision precision;
    uint32_t repeat;
    uint32_t warmup;
    uint32_t threads;
    uint64_t seed;
    int32_t gpu_index;
    bool backend_enabled[BENCH_BACKEND_COUNT];
    bool backend_explicit;
    const char *selected[BENCH_MAX_SELECTED];
    uint32_t selected_count;
    const char *json_path;

    /* Benchmark-specific overrides (0 = preset default) */
    uint64_t mat_m;
    uint64_t mat_k;
    uint64_t mat_n;
    uint64_t gravity_bodies;
    uint32_t gravity_steps;
    uint64_t intersect_rays;
    uint32_t intersect_triangles;
    uint32_t sphere_count;
    uint32_t nearest_points;
    uint64_t nearest_queries;
    uint64_t integrate_intervals;
    uint64_t mc_trials;
    uint32_t mc_steps;
    uint64_t sort_elements;
    uint64_t reduction_elements;
    bench_reduction_op reduction_op;
    bench_sort_type sort_type;
    bool sort_type_explicit;
    bench_sort_dist sort_dist;
    bench_sort_algo sort_algo;
    uint32_t conv_width;
    uint32_t conv_height;
    uint32_t conv_radius;
    bool conv_radius_explicit;
    double conv_sigma;
    uint32_t conv_passes;
    uint32_t fractal_iterations;
    double fractal_min_x;
    double fractal_max_x;
    double fractal_min_y;
    double fractal_max_y;
    uint64_t linear_nrhs;
    uint32_t electrostatic_charges;
    uint64_t electrostatic_obs;
    double softening;
    uint32_t heat_bc;
    uint32_t collision_objects;
    uint32_t collision_dist;
    uint32_t sdf_dim;
    uint32_t sdf_primitives;
    uint64_t fft_length;
    uint64_t fft_batch;
    uint64_t ode_trajectories;
    uint32_t ode_steps;
    uint32_t ode_system;
    uint64_t kmeans_points;
    uint32_t kmeans_dim;
    uint32_t kmeans_clusters;
    uint32_t kmeans_max_iter;
    uint32_t hist_bins;
    uint32_t hist_dist;
    sulfur_math_type data_type;
    bool data_type_explicit;
    const char *operation;
    bool in_place;
    uint32_t compact_density;
    bool compact_density_explicit;
    uint64_t sha256_messages;
    uint32_t sha256_msg_len;
    uint64_t fir_length;
    uint32_t fir_taps;
    uint32_t fir_batch;
    uint32_t fir_filter;
    uint32_t dct_block_size;
} bench_config;

typedef struct bench_run_timing {
    double total_s;
    double upload_s;
    double compute_host_s;
    double compute_device_s;
    double readback_s;
    bool has_device_time;
    bool has_sulfur_diag;
    sulfur_math_diagnostics sulfur_diag;
    bool has_sort_diag;
    bench_sort_diag sort_diag;
} bench_run_timing;

typedef struct bench_init_info {
    double init_s;
    uint64_t host_bytes;
    uint64_t device_bytes;
    char device_label[128];
} bench_init_info;

typedef struct bench_verify_info {
    bool passed;
    double max_abs_err;
    double max_rel_err;
    char summary[256];
} bench_verify_info;

typedef struct bench_stats {
    double first_s;
    double min_s;
    double max_s;
    double median_s;
    double mean_s;
    double stddev_s;
    double median_upload_s;
    double median_compute_host_s;
    double median_compute_device_s;
    double median_readback_s;
    bool has_device_time;
    double primary_throughput;
    double secondary_throughput;
} bench_stats;

typedef struct bench_backend_result {
    bench_backend_id backend;
    bool supported;
    bool executed;
    char skip_reason[256];
    bench_init_info init;
    double cold_s;
    bench_run_timing *samples;
    uint32_t sample_count;
    bench_stats stats;
    bench_verify_info verify;
    bool has_sulfur_diag;
    sulfur_math_diagnostics sulfur_diag;
    bool has_sort_diag;
    bench_sort_diag sort_diag;
} bench_backend_result;

typedef struct bench_score_totals {
    uint32_t verified;
    uint32_t failed;
    uint32_t skipped;
    uint32_t floor_count;
    double total_mean_ms;
    double score;
} bench_score_totals;

typedef struct bench_workload_info {
    char description[256];
    char precision_label[32];
    double primary_work;
    char primary_unit[32];
    double secondary_work;
    char secondary_unit[32];
    uint64_t input_host_bytes;
    uint64_t output_host_bytes;
} bench_workload_info;

typedef struct bench_descriptor {
    const char *name;
    const char *title;
    const char *discipline;
    const char *size_summary;
    bool (*prepare)(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                    char *err, size_t err_size);
    bool (*init_backend)(void *bench_ctx, bench_backend_id backend, void **be_ctx,
                         bench_init_info *init_info, char *skip_reason, size_t skip_size);
    bool (*run_once)(void *bench_ctx, bench_backend_id backend, void *be_ctx,
                     bench_run_timing *timing, char *err, size_t err_size);
    void (*verify)(void *bench_ctx, bench_backend_id backend, void *be_ctx,
                   bench_verify_info *out);
    void (*cleanup_backend)(void *bench_ctx, bench_backend_id backend, void *be_ctx);
    void (*destroy)(void *bench_ctx);
} bench_descriptor;

double bench_now_seconds(void);
uint64_t bench_splitmix64(uint64_t *state);
double bench_rand_unit(uint64_t *state);
bool bench_mul_u64(uint64_t a, uint64_t b, uint64_t *out);

const char *bench_backend_name(bench_backend_id id);
const char *bench_size_name(bench_size_preset size);
const char *bench_precision_name(bench_precision prec);
const char *bench_sort_type_name(bench_sort_type t);
const char *bench_sort_dist_name(bench_sort_dist d);
const char *bench_sort_algo_name(bench_sort_algo a);

void bench_config_init(bench_config *cfg);
bool bench_parse_args(int argc, char **argv, bench_config *cfg, char *err, size_t err_size);
void bench_compute_stats(const bench_run_timing *samples, uint32_t count,
                         double primary_work, double secondary_work, bench_stats *out);
double bench_workload_score(const bench_backend_result *result);
void bench_score_accumulate(bench_score_totals *totals,
                            const bench_backend_result *result);
bool bench_common_verified(const bench_backend_result results[BENCH_BACKEND_COUNT],
                           const bool enabled[BENCH_BACKEND_COUNT]);
void bench_apply_sulfur_diag(sulfur_math_context *ctx, bench_run_timing *timing);

uint32_t bench_registry_count(void);
const bench_descriptor *bench_registry_get(uint32_t index);
const bench_descriptor *bench_registry_find(const char *name);

int bench_run_cli(int argc, char **argv);

/* Individual benchmark descriptors */
const bench_descriptor *bench_matrix_descriptor(void);
const bench_descriptor *bench_gravity_descriptor(void);
const bench_descriptor *bench_solar_descriptor(void);
const bench_descriptor *bench_intersection_descriptor(void);
const bench_descriptor *bench_ray_sphere_descriptor(void);
const bench_descriptor *bench_nearest_descriptor(void);
const bench_descriptor *bench_reduction_descriptor(void);
const bench_descriptor *bench_mandelbrot_descriptor(void);
const bench_descriptor *bench_integration_descriptor(void);
const bench_descriptor *bench_monte_carlo_descriptor(void);
const bench_descriptor *bench_sorting_descriptor(void);
const bench_descriptor *bench_convolution_descriptor(void);
const bench_descriptor *bench_linear_solve_descriptor(void);
const bench_descriptor *bench_cholesky_descriptor(void);
const bench_descriptor *bench_electrostatic_descriptor(void);
const bench_descriptor *bench_heat_diffusion_descriptor(void);
const bench_descriptor *bench_collision_descriptor(void);
const bench_descriptor *bench_distance_field_descriptor(void);
const bench_descriptor *bench_fft_descriptor(void);
const bench_descriptor *bench_runge_kutta_descriptor(void);
const bench_descriptor *bench_kmeans_descriptor(void);
const bench_descriptor *bench_histogram_descriptor(void);
const bench_descriptor *bench_compaction_descriptor(void);
const bench_descriptor *bench_sha256_descriptor(void);
const bench_descriptor *bench_fir_descriptor(void);
const bench_descriptor *bench_dct_descriptor(void);
const bench_descriptor *bench_array_float_descriptor(void);
const bench_descriptor *bench_array_integer_descriptor(void);
const bench_descriptor *bench_scalar_math_descriptor(void);
const bench_descriptor *bench_descriptive_float_descriptor(void);
const bench_descriptor *bench_descriptive_integer_descriptor(void);

const bench_descriptor *bench_primitive_box_descriptor(void);
const bench_descriptor *bench_primitive_sphere_descriptor(void);
const bench_descriptor *bench_primitive_cylinder_descriptor(void);
const bench_descriptor *bench_primitive_torus_descriptor(void);
const bench_descriptor *bench_primitive_capsule_descriptor(void);
const bench_descriptor *bench_primitive_elevation_descriptor(void);

const bench_descriptor *bench_coordinate_single_descriptor(void);
const bench_descriptor *bench_coordinate_cartesian_descriptor(void);
const bench_descriptor *bench_coordinate_spherical_descriptor(void);
const bench_descriptor *bench_coordinate_geodetic_descriptor(void);
const bench_descriptor *bench_coordinate_mixed_descriptor(void);
const bench_descriptor *bench_coordinate_custom_descriptor(void);
const bench_descriptor *bench_coordinate_frames_descriptor(void);
const bench_descriptor *bench_coordinate_static_scene_descriptor(void);
const bench_descriptor *bench_coordinate_dynamic_scene_descriptor(void);
const bench_descriptor *bench_coordinate_moving_descriptor(void);

const bench_descriptor *bench_coordinate_full_scene_descriptor(void);
const bench_descriptor *bench_scene_machinery_descriptor(void);
const bench_descriptor *bench_scene_buildings_descriptor(void);
const bench_descriptor *bench_scene_deep_descriptor(void);
const bench_descriptor *bench_scene_mixed_descriptor(void);
const bench_descriptor *bench_scene_animated_descriptor(void);

const bench_descriptor *bench_native_vector_descriptor(void);
const bench_descriptor *bench_native_fixed_matrix_descriptor(void);
const bench_descriptor *bench_native_inverse_descriptor(void);
const bench_descriptor *bench_native_quaternion_descriptor(void);
const bench_descriptor *bench_native_normals_descriptor(void);

#endif
