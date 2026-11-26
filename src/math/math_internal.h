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
    SULFUR_MATH_PROG_REDUCE_DOT_F32,
    SULFUR_MATH_PROG_REDUCE_DOT_F64,
    SULFUR_MATH_PROG_INTEGRATE_F32,
    SULFUR_MATH_PROG_INTEGRATE_F64,
    SULFUR_MATH_PROG_NBODY_F32,
    SULFUR_MATH_PROG_NBODY_F64,
    SULFUR_MATH_PROG_RAY_TRI_F32,
    SULFUR_MATH_PROG_RAY_TRI_F64,
    SULFUR_MATH_PROG_RANDOM_WALK_F32,
    SULFUR_MATH_PROG_RANDOM_WALK_F64,
    SULFUR_MATH_PROG_SORT_U32,
    SULFUR_MATH_PROG_RADIX_U32,
    SULFUR_MATH_PROG_RADIX_U64,
    SULFUR_MATH_PROG_RADIX4_U32,
    SULFUR_MATH_PROG_RADIX4_U64,
    SULFUR_MATH_PROG_GAUSS_H_F32,
    SULFUR_MATH_PROG_GAUSS_H_F64,
    SULFUR_MATH_PROG_GAUSS_V_F32,
    SULFUR_MATH_PROG_GAUSS_V_F64,
    SULFUR_MATH_PROG_GAUSS_FUSED_F32,
    SULFUR_MATH_PROG_GAUSS_FUSED_F64,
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
    SULFUR_MATH_CLASS_STATISTICS,
    SULFUR_MATH_CLASS_SORT,
    SULFUR_MATH_CLASS_CONVOLUTION,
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
} sulfur_math_class_profile;

struct sulfur_math_context {
    sulfur_scheduler *scheduler;
    bool scheduler_unavailable;
    sulfur_compute_program *programs[SULFUR_MATH_PROG_COUNT];
    sulfur_device *sort_device;
    sulfur_compute_pipeline *sort_pipelines[4];
    sulfur_buffer *sort_buffers[4];
    sulfur_buffer *sort_scan_buffers[4];
    sulfur_buffer *sort_upload_staging;
    sulfur_buffer *sort_readback_staging;
    sulfur_buffer *sort_flag_buffer;
    uint64_t sort_data_capacity;
    uint64_t sort_histogram_capacity;
    uint64_t sort_scan_capacity[2];
    uint64_t sort_staging_capacity;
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
sulfur_status sulfur_sort_device_radix(sulfur_math_context *context, void *values,
                                       uint64_t count, bool wide, bool is_float,
                                       uint32_t radix_bits);

#endif
