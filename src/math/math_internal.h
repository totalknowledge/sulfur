#ifndef SULFUR_MATH_INTERNAL_H
#define SULFUR_MATH_INTERNAL_H

#include <sulfur/math.h>
#include <sulfur/scheduler.h>

typedef enum sulfur_math_program_id {
    SULFUR_MATH_PROG_ARRAY_UNARY_F32 = 0,
    SULFUR_MATH_PROG_ARRAY_UNARY_F64,
    SULFUR_MATH_PROG_ARRAY_BINARY_F32,
    SULFUR_MATH_PROG_ARRAY_BINARY_F64,
    SULFUR_MATH_PROG_VECTOR_F32,
    SULFUR_MATH_PROG_VECTOR_F64,
    SULFUR_MATH_PROG_MATRIX_GEMM_F32,
    SULFUR_MATH_PROG_MATRIX_GEMM_F64,
    SULFUR_MATH_PROG_MATRIX_BATCH_F32,
    SULFUR_MATH_PROG_MATRIX_BATCH_F64,
    SULFUR_MATH_PROG_QUAT_F32,
    SULFUR_MATH_PROG_QUAT_F64,
    SULFUR_MATH_PROG_TRANSFORM_F32,
    SULFUR_MATH_PROG_TRANSFORM_F64,
    SULFUR_MATH_PROG_REDUCE_F32,
    SULFUR_MATH_PROG_REDUCE_F64,
    SULFUR_MATH_PROG_REDUCE_SG_F32,
    SULFUR_MATH_PROG_REDUCE_SG_F64,
    SULFUR_MATH_PROG_REDUCE_DOT_F32,
    SULFUR_MATH_PROG_REDUCE_DOT_F64,
    SULFUR_MATH_PROG_REDUCE_DOT_SG_F32,
    SULFUR_MATH_PROG_REDUCE_DOT_SG_F64,
    SULFUR_MATH_PROG_INTEGRATE_F32,
    SULFUR_MATH_PROG_INTEGRATE_F64,
    SULFUR_MATH_PROG_INTEGRATE_SG_F32,
    SULFUR_MATH_PROG_INTEGRATE_SG_F64,
    SULFUR_MATH_PROG_NBODY_F32,
    SULFUR_MATH_PROG_NBODY_F64,
    SULFUR_MATH_PROG_RAY_TRI_F32,
    SULFUR_MATH_PROG_RAY_TRI_F64,
    SULFUR_MATH_PROG_RAY_SPHERE_F32,
    SULFUR_MATH_PROG_RAY_SPHERE_F64,
    SULFUR_MATH_PROG_NEAREST_F32,
    SULFUR_MATH_PROG_NEAREST_F64,
    SULFUR_MATH_PROG_MANDELBROT_F32,
    SULFUR_MATH_PROG_MANDELBROT_F64,
    SULFUR_MATH_PROG_RANDOM_WALK_F32,
    SULFUR_MATH_PROG_RANDOM_WALK_F64,
    SULFUR_MATH_PROG_SORT_U32,
    SULFUR_MATH_PROG_RADIX_U32,
    SULFUR_MATH_PROG_RADIX_U64,
    SULFUR_MATH_PROG_RADIX4_U32,
    SULFUR_MATH_PROG_RADIX4_U64,
    SULFUR_MATH_PROG_RADIX_SG_U32,
    SULFUR_MATH_PROG_RADIX_SG_U64,
    SULFUR_MATH_PROG_RADIX4_SG_U32,
    SULFUR_MATH_PROG_RADIX4_SG_U64,
    SULFUR_MATH_PROG_GAUSS_H_F32,
    SULFUR_MATH_PROG_GAUSS_H_F64,
    SULFUR_MATH_PROG_GAUSS_V_F32,
    SULFUR_MATH_PROG_GAUSS_V_F64,
    SULFUR_MATH_PROG_GAUSS_FUSED_F32,
    SULFUR_MATH_PROG_GAUSS_FUSED_F64,
    SULFUR_MATH_PROG_LU_F32,
    SULFUR_MATH_PROG_LU_F64,
    SULFUR_MATH_PROG_CHOL_F32,
    SULFUR_MATH_PROG_CHOL_F64,
    SULFUR_MATH_PROG_ELECTROSTATIC_F32,
    SULFUR_MATH_PROG_ELECTROSTATIC_F64,
    SULFUR_MATH_PROG_HEAT_DIFFUSION_F32,
    SULFUR_MATH_PROG_HEAT_DIFFUSION_F64,
    SULFUR_MATH_PROG_COLLISION_F32,
    SULFUR_MATH_PROG_COLLISION_F64,
    SULFUR_MATH_PROG_SDF_F32,
    SULFUR_MATH_PROG_SDF_F64,
    SULFUR_MATH_PROG_FFT_F32,
    SULFUR_MATH_PROG_FFT_F64,
    SULFUR_MATH_PROG_RK4_F32,
    SULFUR_MATH_PROG_RK4_F64,
    SULFUR_MATH_PROG_KMEANS_F32,
    SULFUR_MATH_PROG_KMEANS_F64,
    SULFUR_MATH_PROG_HIST_I32,
    SULFUR_MATH_PROG_HIST_U32,
    SULFUR_MATH_PROG_HIST_I64,
    SULFUR_MATH_PROG_HIST_U64,
    SULFUR_MATH_PROG_HIST_F32,
    SULFUR_MATH_PROG_HIST_F64,
    SULFUR_MATH_PROG_COMPACT_I32,
    SULFUR_MATH_PROG_COMPACT_U32,
    SULFUR_MATH_PROG_COMPACT_I64,
    SULFUR_MATH_PROG_COMPACT_U64,
    SULFUR_MATH_PROG_COMPACT_F32,
    SULFUR_MATH_PROG_COMPACT_F64,
    SULFUR_MATH_PROG_COMPACT_SCAN_U32,
    SULFUR_MATH_PROG_SHA256,
    SULFUR_MATH_PROG_FIR_F32,
    SULFUR_MATH_PROG_FIR_F64,
    SULFUR_MATH_PROG_DCT_F32,
    SULFUR_MATH_PROG_DCT_F64,
    SULFUR_MATH_PROG_COUNT,
} sulfur_math_program_id;

typedef enum sulfur_math_op_class {
    SULFUR_MATH_CLASS_ARRAY_UNARY = 0,
    SULFUR_MATH_CLASS_ARRAY_BINARY,
    SULFUR_MATH_CLASS_VECTOR,
    SULFUR_MATH_CLASS_MATRIX_BATCH,
    SULFUR_MATH_CLASS_MATRIX_GEMM,
    SULFUR_MATH_CLASS_QUATERNION,
    SULFUR_MATH_CLASS_TRANSFORM,
    SULFUR_MATH_CLASS_REDUCTION,
    SULFUR_MATH_CLASS_NBODY,
    SULFUR_MATH_CLASS_GEOMETRY,
    SULFUR_MATH_CLASS_FRACTAL,
    SULFUR_MATH_CLASS_STATISTICS,
    SULFUR_MATH_CLASS_SORT,
    SULFUR_MATH_CLASS_CONVOLUTION,
    SULFUR_MATH_CLASS_LINEAR_SOLVE,
    SULFUR_MATH_CLASS_CHOLESKY,
    SULFUR_MATH_CLASS_ELECTROSTATIC,
    SULFUR_MATH_CLASS_HEAT_DIFFUSION,
    SULFUR_MATH_CLASS_COLLISION,
    SULFUR_MATH_CLASS_DISTANCE_FIELD,
    SULFUR_MATH_CLASS_FFT,
    SULFUR_MATH_CLASS_ODE,
    SULFUR_MATH_CLASS_KMEANS,
    SULFUR_MATH_CLASS_HISTOGRAM,
    SULFUR_MATH_CLASS_COMPACTION,
    SULFUR_MATH_CLASS_HASH,
    SULFUR_MATH_CLASS_FIR,
    SULFUR_MATH_CLASS_DCT,
    SULFUR_MATH_CLASS_COUNT,
} sulfur_math_op_class;

typedef struct sulfur_math_class_profile {
    double native_seconds_per_op;
    double native_seconds_per_byte;
    uint64_t native_samples;
    double scheduled_fixed_seconds;
    double scheduled_seconds_per_op;
    double scheduled_seconds_per_byte;
    double max_scheduled_work_ops;
    uint64_t scheduled_samples;
    bool scheduled_cold_only;
} sulfur_math_class_profile;

#define SULFUR_MATH_VARIANT_SLOTS 256U
#define SULFUR_MATH_VARIANT_CANDIDATES 8U

typedef enum sulfur_math_strategy {
    SULFUR_MATH_STRATEGY_NATIVE_SINGLE = 0U,
    SULFUR_MATH_STRATEGY_NATIVE_MULTI = 1U,
    SULFUR_MATH_STRATEGY_SCHEDULED = 2U,
} sulfur_math_strategy;

typedef struct sulfur_math_variant_candidate {
    uint32_t id;
    uint32_t samples;
    double ema_seconds;
    bool unavailable;
    bool cold_only;
} sulfur_math_variant_candidate;

typedef struct sulfur_math_variant_entry {
    uint64_t key;
    sulfur_math_variant_candidate candidates[SULFUR_MATH_VARIANT_CANDIDATES];
    uint32_t candidate_count;
    bool used;
} sulfur_math_variant_entry;

struct sulfur_ray_query_state;
struct sulfur_native_pool;

struct sulfur_math_context {
    sulfur_scheduler *scheduler;
    struct sulfur_native_pool *native_pool;
    bool scheduler_unavailable;
    sulfur_compute_program *programs[SULFUR_MATH_PROG_COUNT];
    sulfur_device *sort_device;
    sulfur_compute_pipeline *sort_pipelines[8];
    sulfur_buffer *sort_buffers[4];
    sulfur_buffer *sort_scan_buffers[4];
    sulfur_buffer *sort_upload_staging;
    sulfur_buffer *sort_readback_staging;
    sulfur_buffer *sort_flag_buffer;
    uint64_t sort_data_capacity;
    uint64_t sort_histogram_capacity;
    uint64_t sort_scan_capacity[2];
    uint64_t sort_staging_capacity;
    struct sulfur_ray_query_state *ray_query;
    sulfur_math_variant_entry variants[SULFUR_MATH_VARIANT_SLOTS];
    uint32_t variant_count;
    uint32_t variant_next;
    sulfur_math_class_profile profiles[SULFUR_MATH_CLASS_COUNT][2];
    sulfur_math_diagnostics last_diagnostics;
    sulfur_sort_diagnostics last_sort_diagnostics;
    bool operation_active;
    bool *operation_devices;
    size_t operation_device_count;
};

double sulfur_math_now(void);
void sulfur_math_begin_operation(sulfur_math_context *context);
void sulfur_math_end_operation(sulfur_math_context *context, double started);
bool sulfur_math_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
bool sulfur_math_ranges_partial_overlap(const void *a, const void *b, uint64_t bytes);
bool sulfur_math_ranges_overlap(const void *a, uint64_t a_bytes,
                                const void *b, uint64_t b_bytes);
bool sulfur_math_should_schedule(sulfur_math_context *context,
                                 sulfur_math_op_class op_class,
                                 bool fp64,
                                 double work_ops,
                                 uint64_t transfer_bytes);
sulfur_status sulfur_math_get_program(sulfur_math_context *context,
                                      sulfur_math_program_id id,
                                      const sulfur_compute_program_desc *desc,
                                      sulfur_compute_program **program);
sulfur_status sulfur_math_execute_scheduled(sulfur_math_context *context,
                                            sulfur_math_op_class op_class,
                                            bool fp64,
                                            double work_ops,
                                            uint64_t transfer_bytes,
                                            const sulfur_scheduler_workload *workload);
void sulfur_math_record_native(sulfur_math_context *context,
                               sulfur_math_op_class op_class,
                               bool fp64,
                               double work_ops,
                               uint64_t transfer_bytes,
                               double elapsed_seconds);
void sulfur_math_record_native_ex(sulfur_math_context *context,
                                  sulfur_math_op_class op_class,
                                  bool fp64,
                                  double work_ops,
                                  uint64_t transfer_bytes,
                                  double elapsed_seconds,
                                  uint32_t native_workers,
                                  const char *variant,
                                  const char *selection_reason,
                                  const char *exclusion_reason);
struct sulfur_native_pool *sulfur_math_get_native_pool(sulfur_math_context *context);
uint64_t sulfur_math_workload_key(sulfur_math_op_class op_class,
                                  uint32_t sub_op,
                                  sulfur_math_type type,
                                  uint64_t elements,
                                  uint64_t aux_dim);
sulfur_math_strategy sulfur_math_choose_strategy(sulfur_math_context *context,
                                                 uint64_t key,
                                                 double work_ops,
                                                 uint64_t transfer_bytes,
                                                 bool allow_native_multi,
                                                 bool allow_scheduled,
                                                 char *reason_out,
                                                 size_t reason_size);
void sulfur_math_observe_strategy(sulfur_math_context *context,
                                  uint64_t key,
                                  sulfur_math_strategy strategy,
                                  double recurring_seconds,
                                  bool was_cold);
void sulfur_math_mark_strategy_unavailable(sulfur_math_context *context,
                                           uint64_t key,
                                           sulfur_math_strategy strategy);
sulfur_status sulfur_sort_device_radix(sulfur_math_context *context, void *values,
                                       uint64_t count, bool wide, bool is_float,
                                       uint32_t radix_bits);
sulfur_status sulfur_nbody_step_heterogeneous(sulfur_math_context *context, bool fp64,
                                              uint64_t count, void *positions, void *velocities,
                                              const void *masses, double g, double softening,
                                              double dt, uint32_t steps);
sulfur_status sulfur_matrix_multiply_tiled_resident(sulfur_math_context *context,
                                                    const sulfur_matrix *a,
                                                    const sulfur_matrix *b,
                                                    sulfur_matrix *out,
                                                    uint64_t tile_dim);
void sulfur_math_evict_idle(sulfur_math_context *context, size_t device_index);
uint32_t sulfur_math_variant_choose(sulfur_math_context *context, uint64_t key,
                                    const uint32_t *candidate_ids, uint32_t candidate_count);
void sulfur_math_variant_observe(sulfur_math_context *context, uint64_t key,
                                 uint32_t candidate_id, double recurring_seconds);
void sulfur_math_variant_observe_ex(sulfur_math_context *context, uint64_t key,
                                    uint32_t candidate_id, double recurring_seconds,
                                    bool was_cold);
void sulfur_math_variant_mark_unavailable(sulfur_math_context *context, uint64_t key,
                                          uint32_t candidate_id);
bool sulfur_math_variant_has_winner(const sulfur_math_context *context, uint64_t key,
                                    uint32_t *winner_id_out);
void sulfur_ray_query_cache_destroy(sulfur_math_context *context);
sulfur_status sulfur_ray_intersect_triangles_f32_ray_query(sulfur_math_context *context,
                                                           const sulfur_rayf *rays,
                                                           uint64_t ray_count,
                                                           const sulfur_trianglef *triangles,
                                                           uint32_t triangle_count,
                                                           sulfur_ray_hitf *hits);

#endif
