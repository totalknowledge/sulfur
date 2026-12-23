#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>

#include "src/math/quaternion/quat_op_fp32.inc"
#include "src/math/quaternion/quat_op_fp64.inc"

enum {
    QUAT_OP_MUL = 0U,
    QUAT_OP_ROTATE_VEC3 = 1U,
};

typedef struct quat_push {
    uint32_t count;
    uint32_t opcode;
} quat_push;

static sulfur_status quat_partition(void *user, uint64_t first, uint32_t count,
                                    void *push, uint32_t size, uint32_t workgroups[3])
{
    const uint32_t opcode = *(const uint32_t *)user;
    (void)first;
    if (size != sizeof(quat_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    quat_push *params = push;
    params->count = count;
    params->opcode = opcode;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

struct quat_native_work {
    uint32_t opcode;
    bool fp64;
    const void *a, *b;
    void *out;
};

static void quat_batch_native(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const struct quat_native_work *work = user;
    const uint32_t opcode = work->opcode;
    const bool fp64 = work->fp64;
    const void *a = work->a, *b = work->b;
    void *out = work->out;
    if (opcode == QUAT_OP_MUL && !fp64) {
        const sulfur_quatf *qa = a;
        const sulfur_quatf *qb = b;
        sulfur_quatf *qo = out;
        for (uint64_t i = first; i < end; ++i) {
            qo[i] = sulfur_quatf_multiply(qa[i], qb[i]);
        }
    } else if (opcode == QUAT_OP_MUL) {
        const sulfur_quatd *qa = a;
        const sulfur_quatd *qb = b;
        sulfur_quatd *qo = out;
        for (uint64_t i = first; i < end; ++i) {
            qo[i] = sulfur_quatd_multiply(qa[i], qb[i]);
        }
    } else if (!fp64) {
        const sulfur_quatf *qa = a;
        const sulfur_vec3f *vb = b;
        sulfur_vec3f *vo = out;
        for (uint64_t i = first; i < end; ++i) {
            if (sulfur_quatf_rotate_vec3(qa[i], vb[i], &vo[i]) != SULFUR_STATUS_SUCCESS) {
                vo[i] = (sulfur_vec3f){0.0f, 0.0f, 0.0f};
            }
        }
    } else {
        const sulfur_quatd *qa = a;
        const sulfur_vec3d *vb = b;
        sulfur_vec3d *vo = out;
        for (uint64_t i = first; i < end; ++i) {
            if (sulfur_quatd_rotate_vec3(qa[i], vb[i], &vo[i]) != SULFUR_STATUS_SUCCESS) {
                vo[i] = (sulfur_vec3d){0.0, 0.0, 0.0};
            }
        }
    }
}

static sulfur_status quat_batch_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                    const void *a, const void *b, void *out, uint64_t count)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t q_stride = fp64 ? sizeof(sulfur_quatd) : sizeof(sulfur_quatf);
    const uint64_t b_stride = opcode == QUAT_OP_MUL ? q_stride :
                              (fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    uint64_t a_bytes = 0U;
    uint64_t b_bytes = 0U;
    if (!sulfur_math_mul_u64(count, q_stride, &a_bytes) ||
        !sulfur_math_mul_u64(count, b_stride, &b_bytes) ||
        a_bytes > SIZE_MAX || b_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (opcode == QUAT_OP_MUL) {
        if (sulfur_math_ranges_partial_overlap(a, out, a_bytes) ||
            sulfur_math_ranges_partial_overlap(b, out, b_bytes)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (sulfur_math_ranges_overlap(a, a_bytes, out, b_bytes) ||
               sulfur_math_ranges_partial_overlap(b, out, b_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)count * (opcode == QUAT_OP_MUL ? 28.0 : 32.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_QUATERNION, fp64,
                                    work_ops, a_bytes + b_bytes * 2U)) {
        const sulfur_compute_binding_description descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_quat_op_fp64_spirv :
                            (const void *)sulfur_math_quat_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_quat_op_fp64_spirv) :
                                 sizeof(sulfur_math_quat_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(quat_push),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_QUAT_F64 :
                                                 SULFUR_MATH_PROG_QUAT_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = q_stride},
                {.binding = 1U, .input = b, .bytes_per_element = b_stride},
                {.binding = 2U, .output = out, .bytes_per_element = b_stride},
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = quat_partition,
                .user = &opcode,
                .profile_key = ((uint64_t)fp64 << 32U) | (256U + opcode),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_QUATERNION, fp64, work_ops,
                a_bytes + b_bytes * 2U, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    struct quat_native_work work = {.opcode = opcode, .fp64 = fp64, .a = a, .b = b, .out = out};
    const double started = sulfur_math_now();
    const uint32_t workers = context != NULL ? sulfur_scheduler_run_native(count, work_ops, quat_batch_native, &work) :
        sulfur_scheduler_native_for(NULL, count, work_ops, quat_batch_native, &work);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_QUATERNION, fp64, work_ops,
        a_bytes + b_bytes * 2U, sulfur_math_now() - started, workers, workers > 1U ? "native-multi" : "native-single", NULL, NULL);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_batch_multiply(sulfur_math_context *context, const sulfur_quatf *a,
                                     const sulfur_quatf *b, sulfur_quatf *out, uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_MUL, false, a, b, out, count);
}

sulfur_status sulfur_quatd_batch_multiply(sulfur_math_context *context, const sulfur_quatd *a,
                                     const sulfur_quatd *b, sulfur_quatd *out, uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_MUL, true, a, b, out, count);
}

sulfur_status sulfur_quatf_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatf *q,
                                             const sulfur_vec3f *v, sulfur_vec3f *out,
                                             uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_ROTATE_VEC3, false, q, v, out, count);
}

sulfur_status sulfur_quatd_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatd *q,
                                             const sulfur_vec3d *v, sulfur_vec3d *out,
                                             uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_ROTATE_VEC3, true, q, v, out, count);
}
