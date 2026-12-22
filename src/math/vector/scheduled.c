#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stddef.h>

#include "src/math/vector/vector_op_fp32.inc"
#include "src/math/vector/vector_op_fp64.inc"

enum {
    VEC3_OP_ADD = 0U,
    VEC3_OP_SUB = 1U,
    VEC3_OP_SCALE = 2U,
    VEC3_OP_NORMALIZE = 3U,
    VEC3_OP_DOT = 4U,
    VEC3_OP_CROSS = 5U,
    VEC3_OP_LENGTH = 6U,
    VEC3_OP_LERP = 7U,
};

typedef struct vector_push_f32 {
    uint32_t count;
    uint32_t opcode;
    float param;
    float pad;
} vector_push_f32;

typedef struct vector_push_f64 {
    uint32_t count;
    uint32_t opcode;
    double param;
    double pad;
} vector_push_f64;

typedef struct vector_dispatch_state {
    uint32_t opcode;
    bool fp64;
    double param;
} vector_dispatch_state;

static sulfur_status vector_partition(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    const vector_dispatch_state *state = user;
    (void)first;
    if (state->fp64) {
        if (size != sizeof(vector_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        vector_push_f64 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->param = state->param;
        params->pad = 0.0;
    } else {
        if (size != sizeof(vector_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        vector_push_f32 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->param = (float)state->param;
        params->pad = 0.0f;
    }
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

struct vector_native_work {
    uint32_t opcode;
    bool fp64;
    const void *a, *b;
    void *out;
    double param;
};

static void vec3_array_native(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const struct vector_native_work *work = user;
    const uint32_t opcode = work->opcode;
    const bool fp64 = work->fp64;
    const void *a = work->a, *b = work->b;
    void *out = work->out;
    const double param = work->param;
    if (fp64) {
        const sulfur_vec3d *va = a;
        const sulfur_vec3d *vb = b;
        sulfur_vec3d *vo = out;
        double *so = out;
        for (uint64_t i = first; i < end; ++i) {
            switch (opcode) {
                case VEC3_OP_ADD: vo[i] = sulfur_vec3d_add(va[i], vb[i]); break;
                case VEC3_OP_SUB: vo[i] = sulfur_vec3d_sub(va[i], vb[i]); break;
                case VEC3_OP_SCALE: vo[i] = sulfur_vec3d_scale(va[i], param); break;
                case VEC3_OP_NORMALIZE: {
                    const double len = sulfur_vec3d_length(va[i]);
                    vo[i] = len > 0.0 ? sulfur_vec3d_scale(va[i], 1.0 / len) :
                            (sulfur_vec3d){0.0, 0.0, 0.0};
                    break;
                }
                case VEC3_OP_DOT: so[i] = sulfur_vec3d_dot(va[i], vb[i]); break;
                case VEC3_OP_CROSS: vo[i] = sulfur_vec3d_cross(va[i], vb[i]); break;
                case VEC3_OP_LENGTH: so[i] = sulfur_vec3d_length(va[i]); break;
                case VEC3_OP_LERP: vo[i] = sulfur_vec3d_lerp(va[i], vb[i], param); break;
                default: break;
            }
        }
    } else {
        const sulfur_vec3f *va = a;
        const sulfur_vec3f *vb = b;
        sulfur_vec3f *vo = out;
        float *so = out;
        const float fp = (float)param;
        for (uint64_t i = first; i < end; ++i) {
            switch (opcode) {
                case VEC3_OP_ADD: vo[i] = sulfur_vec3f_add(va[i], vb[i]); break;
                case VEC3_OP_SUB: vo[i] = sulfur_vec3f_sub(va[i], vb[i]); break;
                case VEC3_OP_SCALE: vo[i] = sulfur_vec3f_scale(va[i], fp); break;
                case VEC3_OP_NORMALIZE: {
                    const float len = sulfur_vec3f_length(va[i]);
                    vo[i] = len > 0.0f ? sulfur_vec3f_scale(va[i], 1.0f / len) :
                            (sulfur_vec3f){0.0f, 0.0f, 0.0f};
                    break;
                }
                case VEC3_OP_DOT: so[i] = sulfur_vec3f_dot(va[i], vb[i]); break;
                case VEC3_OP_CROSS: vo[i] = sulfur_vec3f_cross(va[i], vb[i]); break;
                case VEC3_OP_LENGTH: so[i] = sulfur_vec3f_length(va[i]); break;
                case VEC3_OP_LERP: vo[i] = sulfur_vec3f_lerp(va[i], vb[i], fp); break;
                default: break;
            }
        }
    }
}

static sulfur_status vec3_array_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                    const void *a, const void *b, void *out, uint64_t count,
                                    double param)
{
    const bool binary = opcode == VEC3_OP_ADD || opcode == VEC3_OP_SUB ||
                        opcode == VEC3_OP_DOT || opcode == VEC3_OP_CROSS ||
                        opcode == VEC3_OP_LERP;
    const bool scalar_out = opcode == VEC3_OP_DOT || opcode == VEC3_OP_LENGTH;
    if (a == NULL || (binary && b == NULL) || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t vec_stride = fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t out_stride = scalar_out ? (fp64 ? sizeof(double) : sizeof(float)) : vec_stride;
    uint64_t in_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!sulfur_math_mul_u64(count, vec_stride, &in_bytes) ||
        !sulfur_math_mul_u64(count, out_stride, &out_bytes) ||
        in_bytes > SIZE_MAX || out_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (scalar_out) {
        if (sulfur_math_ranges_overlap(a, in_bytes, out, out_bytes) ||
            (binary && sulfur_math_ranges_overlap(b, in_bytes, out, out_bytes))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (sulfur_math_ranges_partial_overlap(a, out, in_bytes) ||
               (binary && sulfur_math_ranges_partial_overlap(b, out, in_bytes))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double ops_per = opcode == VEC3_OP_NORMALIZE ? 12.0 :
                           opcode == VEC3_OP_CROSS ? 9.0 :
                           opcode == VEC3_OP_LERP ? 9.0 : 6.0;
    const double work_ops = (double)count * ops_per;
    const uint64_t xfer = in_bytes * (binary ? 2U : 1U) + out_bytes;
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_VECTOR, fp64, work_ops, xfer)) {
        const sulfur_compute_binding_description descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_vector_op_fp64_spirv :
                            (const void *)sulfur_math_vector_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_vector_op_fp64_spirv) :
                                 sizeof(sulfur_math_vector_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = fp64 ? sizeof(vector_push_f64) : sizeof(vector_push_f32),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_VECTOR_F64 :
                                                 SULFUR_MATH_PROG_VECTOR_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            static const double dummy = 0.0;
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = vec_stride},
                {.binding = 1U, .input = binary ? b : &dummy,
                 .bytes_per_element = binary ? vec_stride : 0U,
                 .shared_bytes = binary ? 0U : sizeof(dummy)},
                {.binding = 2U, .output = out, .bytes_per_element = out_stride},
            };
            vector_dispatch_state state = {.opcode = opcode, .fp64 = fp64, .param = param};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = vector_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 32U) | (64U + opcode),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_VECTOR, fp64, work_ops, xfer, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    struct vector_native_work work = {.opcode = opcode, .fp64 = fp64, .a = a, .b = b, .out = out, .param = param};
    const double started = sulfur_math_now();
    const uint32_t workers = context != NULL ? sulfur_scheduler_run_native(count, work_ops, vec3_array_native, &work) :
        sulfur_scheduler_native_for(NULL, count, work_ops, vec3_array_native, &work);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_VECTOR, fp64, work_ops,
        xfer, sulfur_math_now() - started, workers, workers > 1U ? "native-multi" : "native-single", NULL, NULL);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3f_array_add(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_ADD, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_add(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_ADD, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_sub(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SUB, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_sub(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SUB, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_scale(sulfur_math_context *context, const sulfur_vec3f *in,
                                       float scalar, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SCALE, false, in, NULL, out, count, scalar);
}

sulfur_status sulfur_vec3d_array_scale(sulfur_math_context *context, const sulfur_vec3d *in,
                                       double scalar, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SCALE, true, in, NULL, out, count, scalar);
}

sulfur_status sulfur_vec3f_array_normalize(sulfur_math_context *context, const sulfur_vec3f *in,
                                           sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_NORMALIZE, false, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_normalize(sulfur_math_context *context, const sulfur_vec3d *in,
                                           sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_NORMALIZE, true, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_dot(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, float *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_DOT, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_dot(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, double *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_DOT, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_cross(sulfur_math_context *context, const sulfur_vec3f *a,
                                       const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_CROSS, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_cross(sulfur_math_context *context, const sulfur_vec3d *a,
                                       const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_CROSS, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_length(sulfur_math_context *context, const sulfur_vec3f *in,
                                        float *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LENGTH, false, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_length(sulfur_math_context *context, const sulfur_vec3d *in,
                                        double *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LENGTH, true, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_lerp(sulfur_math_context *context, const sulfur_vec3f *a,
                                      const sulfur_vec3f *b, float t, sulfur_vec3f *out,
                                      uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LERP, false, a, b, out, count, t);
}

sulfur_status sulfur_vec3d_array_lerp(sulfur_math_context *context, const sulfur_vec3d *a,
                                      const sulfur_vec3d *b, double t, sulfur_vec3d *out,
                                      uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LERP, true, a, b, out, count, t);
}
