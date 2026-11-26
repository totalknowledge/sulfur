#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>

#include "src/math/reduction/integrate_midpoint_fp32.inc"
#include "src/math/reduction/integrate_midpoint_fp64.inc"
#include "src/math/reduction/integrate_midpoint_sg_fp32.inc"
#include "src/math/reduction/integrate_midpoint_sg_fp64.inc"
#include "src/math/reduction/reduce_dot_fp32.inc"
#include "src/math/reduction/reduce_dot_fp64.inc"
#include "src/math/reduction/reduce_dot_sg_fp32.inc"
#include "src/math/reduction/reduce_dot_sg_fp64.inc"
#include "src/math/reduction/reduce_op_fp32.inc"
#include "src/math/reduction/reduce_op_fp64.inc"
#include "src/math/reduction/reduce_op_sg_fp32.inc"
#include "src/math/reduction/reduce_op_sg_fp64.inc"

enum {
    REDUCE_OP_SUM = 0U,
    REDUCE_OP_PRODUCT = 1U,
    REDUCE_OP_MIN = 2U,
    REDUCE_OP_MAX = 3U,
};

#define SULFUR_REDUCE_MAX_WORKGROUPS 256U

typedef struct reduce_push {
    uint32_t count;
    uint32_t opcode;
    uint32_t workgroups;
    uint32_t pad;
} reduce_push;

typedef struct reduce_state {
    uint32_t opcode;
    bool fp64;
    bool has_value;
    double acc;
    double comp;
} reduce_state;

static uint32_t reduce_workgroup_count(uint32_t count)
{
    const uint32_t groups = (count - 1U) / 256U + 1U;
    return groups > SULFUR_REDUCE_MAX_WORKGROUPS ? SULFUR_REDUCE_MAX_WORKGROUPS : groups;
}

static sulfur_status reduce_partition(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    const reduce_state *state = user;
    (void)first;
    if (size != sizeof(reduce_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t groups = reduce_workgroup_count(count);
    reduce_push *params = push;
    params->count = count;
    params->opcode = state->opcode;
    params->workgroups = groups;
    params->pad = 0U;
    workgroups[0] = groups;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status reduce_collect(void *user, uint64_t first, uint32_t count,
                                    const void *data, uint64_t size)
{
    reduce_state *state = user;
    (void)first;
    const uint32_t groups = reduce_workgroup_count(count);
    const uint64_t elem = state->fp64 ? sizeof(double) : sizeof(float);
    if (size < (uint64_t)groups * elem) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    for (uint32_t i = 0U; i < groups; ++i) {
        const double val = state->fp64 ? ((const double *)data)[i]
                                       : (double)((const float *)data)[i];
        if (state->opcode == REDUCE_OP_SUM) {
            const double t = state->acc + val;
            if (fabs(state->acc) >= fabs(val)) {
                state->comp += (state->acc - t) + val;
            } else {
                state->comp += (val - t) + state->acc;
            }
            state->acc = t;
            state->has_value = true;
        } else if (state->opcode == REDUCE_OP_PRODUCT) {
            state->acc = state->has_value ? state->acc * val : val;
            state->has_value = true;
        } else if (state->opcode == REDUCE_OP_MIN) {
            state->acc = state->has_value ? fmin(state->acc, val) : val;
            state->has_value = true;
        } else {
            state->acc = state->has_value ? fmax(state->acc, val) : val;
            state->has_value = true;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status reduce_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                const void *values, uint64_t count, double *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)count * (opcode == REDUCE_OP_SUM ? 2.0 : 1.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, bytes)) {
        const sulfur_compute_binding_desc descs[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t size_bucket = count < 65536U ? 0U :
                                     count < 1048576U ? 1U :
                                     count < 8388608U ? 2U : 3U;
        const uint64_t variant_key = (0x500ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                     ((uint64_t)opcode << 8U) | size_bucket;
        const uint32_t cands[2] = {1U, 0U}; /* 1 = subgroup, 0 = ordinary shared */
        const uint32_t preferred = sulfur_math_variant_choose(context, variant_key, cands, 2U);
        const uint32_t order[2] = {preferred, preferred == 1U ? 0U : 1U};
        for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
            const bool use_sg = order[attempt] != 0U;
            const sulfur_compute_program_desc prog_desc = {
                .spirv = use_sg
                    ? (fp64 ? (const void *)sulfur_math_reduce_op_sg_fp64_spirv
                            : (const void *)sulfur_math_reduce_op_sg_fp32_spirv)
                    : (fp64 ? (const void *)sulfur_math_reduce_op_fp64_spirv
                            : (const void *)sulfur_math_reduce_op_fp32_spirv),
                .spirv_size = use_sg
                    ? (fp64 ? sizeof(sulfur_math_reduce_op_sg_fp64_spirv)
                            : sizeof(sulfur_math_reduce_op_sg_fp32_spirv))
                    : (fp64 ? sizeof(sulfur_math_reduce_op_fp64_spirv)
                            : sizeof(sulfur_math_reduce_op_fp32_spirv)),
                .entry_point = "main",
                .bindings = descs,
                .binding_count = 2U,
                .push_constant_size = sizeof(reduce_push),
                .local_size = {256U, 1U, 1U},
                .shared_memory_bytes = (uint32_t)(256U * elem),
                .required_features = {
                    .float_64 = fp64,
                    .subgroup_arithmetic = use_sg,
                    .subgroup_compute = use_sg,
                },
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = use_sg
                ? (fp64 ? SULFUR_MATH_PROG_REDUCE_SG_F64 : SULFUR_MATH_PROG_REDUCE_SG_F32)
                : (fp64 ? SULFUR_MATH_PROG_REDUCE_F64 : SULFUR_MATH_PROG_REDUCE_F32);
            if (sulfur_math_get_program(context, id, &prog_desc, &program) ==
                SULFUR_STATUS_SUCCESS) {
                const uint64_t partial_bytes = SULFUR_REDUCE_MAX_WORKGROUPS * elem;
                const sulfur_scheduler_binding bindings[2] = {
                    {.binding = 0U, .input = values, .bytes_per_element = elem},
                    {.binding = 1U, .partial_bytes = partial_bytes, .collect = reduce_collect},
                };
                reduce_state state = {
                    .opcode = opcode,
                    .fp64 = fp64,
                    .acc = opcode == REDUCE_OP_PRODUCT ? 1.0 : 0.0,
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = count,
                    .bindings = bindings,
                    .binding_count = 2U,
                    .partition = reduce_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 32U) | ((uint64_t)use_sg << 24U) |
                                   (512U + opcode),
                };
                const sulfur_status sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, bytes, &workload);
                if (sched == SULFUR_STATUS_SUCCESS) {
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_variant_observe(context, variant_key, order[attempt],
                                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant),
                             "%s", use_sg ? "subgroup-reduce" : "shared-reduce");
                    if (!use_sg && attempt > 0U) {
                        snprintf(context->last_diagnostics.exclusion_reason,
                                 sizeof(context->last_diagnostics.exclusion_reason),
                                 "device lacks subgroup arithmetic/compute");
                    }
                    *out = opcode == REDUCE_OP_SUM ? state.acc + state.comp : state.acc;
                    return SULFUR_STATUS_SUCCESS;
                }
                if (sched == SULFUR_STATUS_UNSUPPORTED) {
                    sulfur_math_variant_mark_unavailable(context, variant_key, order[attempt]);
                    continue;
                }
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (fp64) {
        const double *v = values;
        if (opcode == REDUCE_OP_SUM) {
            double sum = 0.0;
            double comp = 0.0;
            for (uint64_t i = 0U; i < count; ++i) {
                const double x = v[i];
                const double t = sum + x;
                if (fabs(sum) >= fabs(x)) {
                    comp += (sum - t) + x;
                } else {
                    comp += (x - t) + sum;
                }
                sum = t;
            }
            *out = sum + comp;
        } else if (opcode == REDUCE_OP_PRODUCT) {
            double prod = 1.0;
            for (uint64_t i = 0U; i < count; ++i) {
                prod *= v[i];
            }
            *out = prod;
        } else if (opcode == REDUCE_OP_MIN) {
            double best = v[0];
            for (uint64_t i = 1U; i < count; ++i) {
                best = fmin(best, v[i]);
            }
            *out = best;
        } else {
            double best = v[0];
            for (uint64_t i = 1U; i < count; ++i) {
                best = fmax(best, v[i]);
            }
            *out = best;
        }
    } else {
        const float *v = values;
        if (opcode == REDUCE_OP_SUM) {
            float sum = 0.0f;
            float comp = 0.0f;
            for (uint64_t i = 0U; i < count; ++i) {
                const float x = v[i];
                const float t = sum + x;
                if (fabsf(sum) >= fabsf(x)) {
                    comp += (sum - t) + x;
                } else {
                    comp += (x - t) + sum;
                }
                sum = t;
            }
            *out = (double)(sum + comp);
        } else if (opcode == REDUCE_OP_PRODUCT) {
            float prod = 1.0f;
            for (uint64_t i = 0U; i < count; ++i) {
                prod *= v[i];
            }
            *out = (double)prod;
        } else if (opcode == REDUCE_OP_MIN) {
            float best = v[0];
            for (uint64_t i = 1U; i < count; ++i) {
                best = fminf(best, v[i]);
            }
            *out = (double)best;
        } else {
            float best = v[0];
            for (uint64_t i = 1U; i < count; ++i) {
                best = fmaxf(best, v[i]);
            }
            *out = (double)best;
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, fp64,
                              work_ops, bytes, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status reduce_dot_run(sulfur_math_context *context, bool fp64,
                                    const void *a, const void *b, uint64_t count, double *out)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)count * 3.0;
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_REDUCTION, fp64,
                                    work_ops, bytes * 2U)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t size_bucket = count < 65536U ? 0U :
                                     count < 1048576U ? 1U :
                                     count < 8388608U ? 2U : 3U;
        const uint64_t variant_key = (0x520ULL << 32U) | ((uint64_t)fp64 << 24U) | size_bucket;
        const uint32_t cands[2] = {1U, 0U};
        const uint32_t preferred = sulfur_math_variant_choose(context, variant_key, cands, 2U);
        const uint32_t order[2] = {preferred, preferred == 1U ? 0U : 1U};
        for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
            const bool use_sg = order[attempt] != 0U;
            const sulfur_compute_program_desc prog_desc = {
                .spirv = use_sg
                    ? (fp64 ? (const void *)sulfur_math_reduce_dot_sg_fp64_spirv
                            : (const void *)sulfur_math_reduce_dot_sg_fp32_spirv)
                    : (fp64 ? (const void *)sulfur_math_reduce_dot_fp64_spirv
                            : (const void *)sulfur_math_reduce_dot_fp32_spirv),
                .spirv_size = use_sg
                    ? (fp64 ? sizeof(sulfur_math_reduce_dot_sg_fp64_spirv)
                            : sizeof(sulfur_math_reduce_dot_sg_fp32_spirv))
                    : (fp64 ? sizeof(sulfur_math_reduce_dot_fp64_spirv)
                            : sizeof(sulfur_math_reduce_dot_fp32_spirv)),
                .entry_point = "main",
                .bindings = descs,
                .binding_count = 3U,
                .push_constant_size = sizeof(reduce_push),
                .local_size = {256U, 1U, 1U},
                .shared_memory_bytes = (uint32_t)(256U * elem),
                .required_features = {
                    .float_64 = fp64,
                    .subgroup_arithmetic = use_sg,
                    .subgroup_compute = use_sg,
                },
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = use_sg
                ? (fp64 ? SULFUR_MATH_PROG_REDUCE_DOT_SG_F64 : SULFUR_MATH_PROG_REDUCE_DOT_SG_F32)
                : (fp64 ? SULFUR_MATH_PROG_REDUCE_DOT_F64 : SULFUR_MATH_PROG_REDUCE_DOT_F32);
            if (sulfur_math_get_program(context, id, &prog_desc, &program) ==
                SULFUR_STATUS_SUCCESS) {
                const uint64_t partial_bytes = SULFUR_REDUCE_MAX_WORKGROUPS * elem;
                const sulfur_scheduler_binding bindings[3] = {
                    {.binding = 0U, .input = a, .bytes_per_element = elem},
                    {.binding = 1U, .input = b, .bytes_per_element = elem},
                    {.binding = 2U, .partial_bytes = partial_bytes, .collect = reduce_collect},
                };
                reduce_state state = {.opcode = REDUCE_OP_SUM, .fp64 = fp64};
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = count,
                    .bindings = bindings,
                    .binding_count = 3U,
                    .partition = reduce_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 32U) | ((uint64_t)use_sg << 24U) | 520U,
                };
                const sulfur_status sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, bytes, &workload);
                if (sched == SULFUR_STATUS_SUCCESS) {
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_variant_observe(context, variant_key, order[attempt],
                                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant),
                             "%s", use_sg ? "subgroup-dot" : "shared-dot");
                    if (!use_sg && attempt > 0U) {
                        snprintf(context->last_diagnostics.exclusion_reason,
                                 sizeof(context->last_diagnostics.exclusion_reason),
                                 "device lacks subgroup arithmetic/compute");
                    }
                    *out = state.acc + state.comp;
                    return SULFUR_STATUS_SUCCESS;
                }
                if (sched == SULFUR_STATUS_UNSUPPORTED) {
                    sulfur_math_variant_mark_unavailable(context, variant_key, order[attempt]);
                    continue;
                }
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (fp64) {
        const double *sa = a;
        const double *sb = b;
        double sum = 0.0;
        double comp = 0.0;
        for (uint64_t i = 0U; i < count; ++i) {
            const double x = sa[i] * sb[i];
            const double t = sum + x;
            if (fabs(sum) >= fabs(x)) {
                comp += (sum - t) + x;
            } else {
                comp += (x - t) + sum;
            }
            sum = t;
        }
        *out = sum + comp;
    } else {
        const float *sa = a;
        const float *sb = b;
        float sum = 0.0f;
        float comp = 0.0f;
        for (uint64_t i = 0U; i < count; ++i) {
            const float x = sa[i] * sb[i];
            const float t = sum + x;
            if (fabsf(sum) >= fabsf(x)) {
                comp += (sum - t) + x;
            } else {
                comp += (x - t) + sum;
            }
            sum = t;
        }
        *out = (double)(sum + comp);
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, fp64,
                              work_ops, bytes, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_sum_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_SUM, false, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_sum_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out)
{
    return reduce_run(context, REDUCE_OP_SUM, true, values, count, out);
}

sulfur_status sulfur_reduce_product_f32(sulfur_math_context *context, const float *values,
                                        uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_PRODUCT, false, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_product_f64(sulfur_math_context *context, const double *values,
                                        uint64_t count, double *out)
{
    return reduce_run(context, REDUCE_OP_PRODUCT, true, values, count, out);
}

sulfur_status sulfur_reduce_min_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_MIN, false, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_min_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out)
{
    return reduce_run(context, REDUCE_OP_MIN, true, values, count, out);
}

sulfur_status sulfur_reduce_max_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_MAX, false, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_max_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out)
{
    return reduce_run(context, REDUCE_OP_MAX, true, values, count, out);
}

sulfur_status sulfur_reduce_mean_f32(sulfur_math_context *context, const float *values,
                                     uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_SUM, false, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)(res / (double)count);
    }
    return status;
}

sulfur_status sulfur_reduce_mean_f64(sulfur_math_context *context, const double *values,
                                     uint64_t count, double *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_run(context, REDUCE_OP_SUM, true, values, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = res / (double)count;
    }
    return status;
}

sulfur_status sulfur_reduce_dot_f32(sulfur_math_context *context, const float *a, const float *b,
                                    uint64_t count, float *out)
{
    double res = 0.0;
    const sulfur_status status = reduce_dot_run(context, false, a, b, count, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_dot_f64(sulfur_math_context *context, const double *a, const double *b,
                                    uint64_t count, double *out)
{
    return reduce_dot_run(context, true, a, b, count, out);
}

sulfur_status sulfur_reduce_sum_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int32_t sum = 0;
    for (uint64_t i = 0U; i < count; ++i) {
        if (__builtin_add_overflow(sum, values[i], &sum)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *out = sum;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_min_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int32_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] < best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_max_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int32_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] > best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_sum_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint32_t sum = 0U;
    for (uint64_t i = 0U; i < count; ++i) {
        if (sum > UINT32_MAX - values[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sum += values[i];
    }
    *out = sum;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_min_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint32_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] < best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_max_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint32_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] > best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, false,
                              (double)count, count * 4U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_sum_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int64_t sum = 0;
    for (uint64_t i = 0U; i < count; ++i) {
        if (__builtin_add_overflow(sum, values[i], &sum)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *out = sum;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_min_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int64_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] < best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_max_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    int64_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] > best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_sum_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint64_t sum = 0U;
    for (uint64_t i = 0U; i < count; ++i) {
        if (sum > UINT64_MAX - values[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sum += values[i];
    }
    *out = sum;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_min_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint64_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] < best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_max_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    if (values == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double started = sulfur_math_now();
    uint64_t best = values[0];
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] > best) {
            best = values[i];
        }
    }
    *out = best;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, true,
                              (double)count, count * 8U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

#define SULFUR_INTEGRATE_MAX_WORKGROUPS 1024U

typedef struct integrate_push_f32 {
    uint32_t count;
    uint32_t workgroups;
    uint32_t integrand;
    uint32_t pad;
    float part_start;
    float h;
    float h_chunk;
    float pad2;
} integrate_push_f32;

typedef struct integrate_push_f64 {
    uint32_t count;
    uint32_t workgroups;
    uint32_t integrand;
    uint32_t pad;
    double part_start;
    double h;
    double h_chunk;
    double pad2;
} integrate_push_f64;

typedef struct integrate_state {
    uint32_t integrand;
    bool fp64;
    double a;
    double h;
    double acc;
    double comp;
} integrate_state;

static uint32_t integrate_workgroup_count(uint32_t count)
{
    const uint32_t groups = (count - 1U) / 256U + 1U;
    return groups > SULFUR_INTEGRATE_MAX_WORKGROUPS ? SULFUR_INTEGRATE_MAX_WORKGROUPS : groups;
}

static sulfur_status integrate_partition(void *user, uint64_t first, uint32_t count,
                                         void *push, uint32_t size, uint32_t workgroups[3])
{
    const integrate_state *state = user;
    const uint32_t groups = integrate_workgroup_count(count);
    const double part_start = state->a + (double)first * state->h;
    if (state->fp64) {
        if (size != sizeof(integrate_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        integrate_push_f64 *p = push;
        p->count = count;
        p->workgroups = groups;
        p->integrand = state->integrand;
        p->pad = 0U;
        p->part_start = part_start;
        p->h = state->h;
        p->h_chunk = 1024.0 * state->h;
        p->pad2 = 0.0;
    } else {
        if (size != sizeof(integrate_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        integrate_push_f32 *p = push;
        p->count = count;
        p->workgroups = groups;
        p->integrand = state->integrand;
        p->pad = 0U;
        p->part_start = (float)part_start;
        p->h = (float)state->h;
        p->h_chunk = (float)(1024.0 * state->h);
        p->pad2 = 0.0f;
    }
    workgroups[0] = groups;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status integrate_collect(void *user, uint64_t first, uint32_t count,
                                       const void *data, uint64_t size)
{
    integrate_state *state = user;
    (void)first;
    const uint32_t groups = integrate_workgroup_count(count);
    const uint64_t elem = state->fp64 ? sizeof(double) : sizeof(float);
    if (size < (uint64_t)groups * elem) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    for (uint32_t i = 0U; i < groups; ++i) {
        const double val = state->fp64 ? ((const double *)data)[i]
                                       : (double)((const float *)data)[i];
        const double t = state->acc + val;
        if (fabs(state->acc) >= fabs(val)) {
            state->comp += (state->acc - t) + val;
        } else {
            state->comp += (val - t) + state->acc;
        }
        state->acc = t;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status integrate_run(sulfur_math_context *context, sulfur_math_integrand integrand,
                                   bool fp64, double a, double b, uint64_t intervals, double *out)
{
    if (out == NULL || intervals == 0U || integrand != SULFUR_MATH_INTEGRAND_PI_RATIONAL ||
        !isfinite(a) || !isfinite(b)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double h = (b - a) / (double)intervals;
    const double work_ops = (double)intervals * 6.0;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    const uint64_t partial_bytes = SULFUR_INTEGRATE_MAX_WORKGROUPS * elem;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_REDUCTION, fp64,
                                    work_ops, partial_bytes)) {
        const sulfur_compute_binding_desc descs[1] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t size_bucket = intervals < 1000000U ? 0U :
                                     intervals < 8000000U ? 1U :
                                     intervals < 64000000U ? 2U : 3U;
        const uint64_t variant_key = (0x600ULL << 32U) | ((uint64_t)fp64 << 24U) | size_bucket;
        const uint32_t cands[2] = {1U, 0U};
        const uint32_t preferred = sulfur_math_variant_choose(context, variant_key, cands, 2U);
        const uint32_t order[2] = {preferred, preferred == 1U ? 0U : 1U};
        for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
            const bool use_sg = order[attempt] != 0U;
            const sulfur_compute_program_desc prog_desc = {
                .spirv = use_sg
                    ? (fp64 ? (const void *)sulfur_math_integrate_midpoint_sg_fp64_spirv
                            : (const void *)sulfur_math_integrate_midpoint_sg_fp32_spirv)
                    : (fp64 ? (const void *)sulfur_math_integrate_midpoint_fp64_spirv
                            : (const void *)sulfur_math_integrate_midpoint_fp32_spirv),
                .spirv_size = use_sg
                    ? (fp64 ? sizeof(sulfur_math_integrate_midpoint_sg_fp64_spirv)
                            : sizeof(sulfur_math_integrate_midpoint_sg_fp32_spirv))
                    : (fp64 ? sizeof(sulfur_math_integrate_midpoint_fp64_spirv)
                            : sizeof(sulfur_math_integrate_midpoint_fp32_spirv)),
                .entry_point = "main",
                .bindings = descs,
                .binding_count = 1U,
                .push_constant_size = fp64 ? (uint32_t)sizeof(integrate_push_f64) :
                                             (uint32_t)sizeof(integrate_push_f32),
                .local_size = {256U, 1U, 1U},
                .shared_memory_bytes = (uint32_t)(256U * elem),
                .required_features = {
                    .float_64 = fp64,
                    .subgroup_arithmetic = use_sg,
                    .subgroup_compute = use_sg,
                },
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = use_sg
                ? (fp64 ? SULFUR_MATH_PROG_INTEGRATE_SG_F64 : SULFUR_MATH_PROG_INTEGRATE_SG_F32)
                : (fp64 ? SULFUR_MATH_PROG_INTEGRATE_F64 : SULFUR_MATH_PROG_INTEGRATE_F32);
            if (sulfur_math_get_program(context, id, &prog_desc, &program) ==
                SULFUR_STATUS_SUCCESS) {
                const sulfur_scheduler_binding bindings[1] = {
                    {.binding = 0U, .partial_bytes = partial_bytes, .collect = integrate_collect},
                };
                integrate_state state = {
                    .integrand = (uint32_t)integrand,
                    .fp64 = fp64,
                    .a = a,
                    .h = h,
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = intervals,
                    .bindings = bindings,
                    .binding_count = 1U,
                    .partition = integrate_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 32U) | ((uint64_t)use_sg << 24U) | 600U,
                };
                const sulfur_status sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, partial_bytes, &workload);
                if (sched == SULFUR_STATUS_SUCCESS) {
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_variant_observe(context, variant_key, order[attempt],
                                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant),
                             "%s", use_sg ? "subgroup-integrate" : "shared-integrate");
                    if (!use_sg && attempt > 0U) {
                        snprintf(context->last_diagnostics.exclusion_reason,
                                 sizeof(context->last_diagnostics.exclusion_reason),
                                 "device lacks subgroup arithmetic/compute");
                    }
                    *out = (state.acc + state.comp) * h;
                    return SULFUR_STATUS_SUCCESS;
                }
                if (sched == SULFUR_STATUS_UNSUPPORTED) {
                    sulfur_math_variant_mark_unavailable(context, variant_key, order[attempt]);
                    continue;
                }
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    if (fp64) {
        double sum = 0.0;
        double comp = 0.0;
        for (uint64_t i = 0U; i < intervals; ++i) {
            const double x = a + ((double)i + 0.5) * h;
            const double val = 4.0 / (1.0 + x * x);
            const double t = sum + val;
            if (fabs(sum) >= fabs(val)) {
                comp += (sum - t) + val;
            } else {
                comp += (val - t) + sum;
            }
            sum = t;
        }
        *out = (sum + comp) * h;
    } else {
        const float af = (float)a;
        const float hf = (float)h;
        const float h_chunk = (float)(1024.0 * h);
        float total = 0.0f;
        float total_comp = 0.0f;
        uint64_t i = 0U;
        while (i < intervals) {
            const uint64_t block_end = (i + 1024U < intervals) ? (i + 1024U) : intervals;
            float bsum = 0.0f;
            float bcomp = 0.0f;
            for (; i < block_end; ++i) {
                const uint64_t hi = i >> 10U;
                const uint64_t lo = i & 1023U;
                const float x = af + (float)hi * h_chunk + ((float)lo + 0.5f) * hf;
                const float val = 4.0f / (1.0f + x * x);
                const float t = bsum + val;
                if (fabsf(bsum) >= fabsf(val)) {
                    bcomp += (bsum - t) + val;
                } else {
                    bcomp += (val - t) + bsum;
                }
                bsum = t;
            }
            const float bval = bsum + bcomp;
            const float tt = total + bval;
            if (fabsf(total) >= fabsf(bval)) {
                total_comp += (total - tt) + bval;
            } else {
                total_comp += (bval - tt) + total;
            }
            total = tt;
        }
        *out = (double)(total + total_comp) * (double)hf;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_REDUCTION, fp64,
                              work_ops, 0U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_integrate_midpoint_f32(sulfur_math_context *context,
                                                   sulfur_math_integrand integrand,
                                                   float a, float b, uint64_t intervals,
                                                   float *out)
{
    double res = 0.0;
    const sulfur_status status = integrate_run(context, integrand, false, (double)a, (double)b,
                                               intervals, &res);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = (float)res;
    }
    return status;
}

sulfur_status sulfur_reduce_integrate_midpoint_f64(sulfur_math_context *context,
                                                   sulfur_math_integrand integrand,
                                                   double a, double b, uint64_t intervals,
                                                   double *out)
{
    return integrate_run(context, integrand, true, a, b, intervals, out);
}
