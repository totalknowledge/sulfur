#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include "src/math/transform/transform_op_fp32.inc"
#include "src/math/transform/transform_op_fp64.inc"

enum {
    TRANSFORM_OP_POINTS = 0U,
    TRANSFORM_OP_DIRECTIONS = 1U,
    TRANSFORM_OP_ROTATE_MAT3 = 2U,
};

typedef struct transform_push {
    uint32_t count;
    uint32_t opcode;
    uint32_t iterations;
    uint32_t pad;
} transform_push;

typedef struct transform_state {
    uint32_t opcode;
    uint32_t iterations;
} transform_state;

static sulfur_status transform_partition(void *user, uint64_t first, uint32_t count,
                                         void *push, uint32_t size, uint32_t workgroups[3])
{
    const transform_state *state = user;
    (void)first;
    if (size != sizeof(transform_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    transform_push *params = push;
    params->count = count;
    params->opcode = state->opcode;
    params->iterations = state->iterations;
    params->pad = 0U;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

struct transform_native_work {
    uint32_t opcode, iterations;
    bool fp64;
    const void *matrix, *in;
    void *out;
    sulfur_status status;
};

static void transform_native(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct transform_native_work *work = user;
    const uint32_t opcode = work->opcode, iterations = work->iterations;
    const bool fp64 = work->fp64;
    const void *matrix_data = work->matrix, *in = work->in;
    void *out = work->out;
    if (opcode == TRANSFORM_OP_POINTS && !fp64) {
        const sulfur_mat4f m = *(const sulfur_mat4f *)matrix_data;
        const sulfur_vec3f *src = in;
        sulfur_vec3f *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            const sulfur_status st = sulfur_transform_point_f32(m, src[i], &dst[i]);
            if (st != SULFUR_STATUS_SUCCESS) {
                work->status = st;
                return;
            }
        }
    } else if (opcode == TRANSFORM_OP_POINTS) {
        const sulfur_mat4d m = *(const sulfur_mat4d *)matrix_data;
        const sulfur_vec3d *src = in;
        sulfur_vec3d *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            const sulfur_status st = sulfur_transform_point_f64(m, src[i], &dst[i]);
            if (st != SULFUR_STATUS_SUCCESS) {
                work->status = st;
                return;
            }
        }
    } else if (opcode == TRANSFORM_OP_DIRECTIONS && !fp64) {
        const sulfur_mat4f m = *(const sulfur_mat4f *)matrix_data;
        const sulfur_vec3f *src = in;
        sulfur_vec3f *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            dst[i] = sulfur_transform_direction_f32(m, src[i]);
        }
    } else if (opcode == TRANSFORM_OP_DIRECTIONS) {
        const sulfur_mat4d m = *(const sulfur_mat4d *)matrix_data;
        const sulfur_vec3d *src = in;
        sulfur_vec3d *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            dst[i] = sulfur_transform_direction_f64(m, src[i]);
        }
    } else if (!fp64) {
        const sulfur_mat3f r = *(const sulfur_mat3f *)matrix_data;
        const sulfur_mat3f *src = in;
        sulfur_mat3f *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            sulfur_mat3f cur = src[i];
            for (uint32_t it = 0U; it < iterations; ++it) {
                cur = sulfur_mat3f_multiply(r, cur);
            }
            dst[i] = cur;
        }
    } else {
        const sulfur_mat3d r = *(const sulfur_mat3d *)matrix_data;
        const sulfur_mat3d *src = in;
        sulfur_mat3d *dst = out;
        for (uint64_t i = first; i < end; ++i) {
            sulfur_mat3d cur = src[i];
            for (uint32_t it = 0U; it < iterations; ++it) {
                cur = sulfur_mat3d_multiply(r, cur);
            }
            dst[i] = cur;
        }
    }
}

static sulfur_status transform_bulk_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                        const void *matrix_data, uint64_t matrix_bytes,
                                        uint32_t iterations, const void *in, void *out,
                                        uint64_t count)
{
    if (matrix_data == NULL || in == NULL || out == NULL || count == 0U ||
        (opcode == TRANSFORM_OP_ROTATE_MAT3 && iterations == 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t stride = opcode == TRANSFORM_OP_ROTATE_MAT3
        ? (fp64 ? sizeof(sulfur_mat3d) : sizeof(sulfur_mat3f))
        : (fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, stride, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = opcode == TRANSFORM_OP_ROTATE_MAT3
        ? (double)count * (double)iterations * 45.0
        : (double)count * (opcode == TRANSFORM_OP_POINTS ? 24.0 : 15.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_TRANSFORM, fp64,
                                    work_ops, bytes * 2U + matrix_bytes)) {
        const sulfur_compute_binding_description descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_transform_op_fp64_spirv :
                            (const void *)sulfur_math_transform_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_transform_op_fp64_spirv) :
                                 sizeof(sulfur_math_transform_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(transform_push),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_TRANSFORM_F64 :
                                                 SULFUR_MATH_PROG_TRANSFORM_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = in, .bytes_per_element = stride},
                {.binding = 1U, .input = matrix_data, .shared_bytes = matrix_bytes},
                {.binding = 2U, .output = out, .bytes_per_element = stride},
            };
            transform_state state = {.opcode = opcode, .iterations = iterations};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = transform_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 48U) | ((uint64_t)opcode << 32U) | iterations,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_TRANSFORM, fp64, work_ops,
                bytes * 2U + matrix_bytes, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    struct transform_native_work work = {opcode, iterations, fp64, matrix_data, in, out, SULFUR_STATUS_SUCCESS};
    const double started = sulfur_math_now();
    const uint32_t workers = context != NULL && opcode != TRANSFORM_OP_POINTS ?
        sulfur_scheduler_run_native(count, work_ops, transform_native, &work) :
        sulfur_scheduler_native_for(NULL, count, work_ops, transform_native, &work);
    if (work.status != SULFUR_STATUS_SUCCESS) return work.status;
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_TRANSFORM, fp64, work_ops,
        bytes * 2U + matrix_bytes, sulfur_math_now() - started, workers,
        workers > 1U ? "native-multi" : "native-single", NULL, NULL);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_points_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                          const sulfur_vec3f *points, sulfur_vec3f *out,
                                          uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_POINTS, false, &transform,
                              sizeof(transform), 1U, points, out, count);
}

sulfur_status sulfur_transform_points_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                          const sulfur_vec3d *points, sulfur_vec3d *out,
                                          uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_POINTS, true, &transform,
                              sizeof(transform), 1U, points, out, count);
}

sulfur_status sulfur_transform_directions_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                              const sulfur_vec3f *directions, sulfur_vec3f *out,
                                              uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_DIRECTIONS, false, &transform,
                              sizeof(transform), 1U, directions, out, count);
}

sulfur_status sulfur_transform_directions_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                              const sulfur_vec3d *directions, sulfur_vec3d *out,
                                              uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_DIRECTIONS, true, &transform,
                              sizeof(transform), 1U, directions, out, count);
}

sulfur_status sulfur_transform_rotate_mat3_batch_f32(sulfur_math_context *context,
                                                     sulfur_mat3f rotation, uint32_t iterations,
                                                     const sulfur_mat3f *in, sulfur_mat3f *out,
                                                     uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_ROTATE_MAT3, false, &rotation,
                              sizeof(rotation), iterations, in, out, count);
}

sulfur_status sulfur_transform_rotate_mat3_batch_f64(sulfur_math_context *context,
                                                     sulfur_mat3d rotation, uint32_t iterations,
                                                     const sulfur_mat3d *in, sulfur_mat3d *out,
                                                     uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_ROTATE_MAT3, true, &rotation,
                              sizeof(rotation), iterations, in, out, count);
}
