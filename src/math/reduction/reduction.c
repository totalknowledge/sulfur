#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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

typedef struct reduce_fp_worker_res {
    double acc;
    double comp;
    bool has_value;
} reduce_fp_worker_res;

typedef struct reduce_fp_native_ctx {
    const void *values;
    const void *b;
    uint32_t opcode;
    bool fp64;
    bool is_dot;
    reduce_fp_worker_res partial[64];
} reduce_fp_native_ctx;

static void reduce_fp_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    reduce_fp_native_ctx *c = user;
    if (begin >= end) {
        c->partial[worker_idx].has_value = false;
        return;
    }
    c->partial[worker_idx].has_value = true;
    c->partial[worker_idx].comp = 0.0;
    if (c->is_dot) {
        if (c->fp64) {
            const double *sa = c->values;
            const double *sb = c->b;
            double sum = 0.0, comp = 0.0;
            for (uint64_t i = begin; i < end; ++i) {
                const double x = sa[i] * sb[i];
                const double t = sum + x;
                comp += fabs(sum) >= fabs(x) ? ((sum - t) + x) : ((x - t) + sum);
                sum = t;
            }
            c->partial[worker_idx].acc = sum;
            c->partial[worker_idx].comp = comp;
        } else {
            const float *sa = c->values;
            const float *sb = c->b;
            double sum = 0.0, comp = 0.0;
            for (uint64_t i = begin; i < end; ++i) {
                const double x = (double)sa[i] * (double)sb[i];
                const double t = sum + x;
                comp += fabs(sum) >= fabs(x) ? ((sum - t) + x) : ((x - t) + sum);
                sum = t;
            }
            c->partial[worker_idx].acc = sum;
            c->partial[worker_idx].comp = comp;
        }
        return;
    }
    if (c->fp64) {
        const double *v = c->values;
        if (c->opcode == REDUCE_OP_SUM) {
            double sum = 0.0, comp = 0.0;
            for (uint64_t i = begin; i < end; ++i) {
                const double x = v[i];
                const double t = sum + x;
                comp += fabs(sum) >= fabs(x) ? ((sum - t) + x) : ((x - t) + sum);
                sum = t;
            }
            c->partial[worker_idx].acc = sum;
            c->partial[worker_idx].comp = comp;
        } else if (c->opcode == REDUCE_OP_PRODUCT) {
            double prod = 1.0;
            for (uint64_t i = begin; i < end; ++i) {
                prod *= v[i];
            }
            c->partial[worker_idx].acc = prod;
        } else if (c->opcode == REDUCE_OP_MIN) {
            double best = v[begin];
            for (uint64_t i = begin + 1U; i < end; ++i) {
                best = fmin(best, v[i]);
            }
            c->partial[worker_idx].acc = best;
        } else {
            double best = v[begin];
            for (uint64_t i = begin + 1U; i < end; ++i) {
                best = fmax(best, v[i]);
            }
            c->partial[worker_idx].acc = best;
        }
    } else {
        const float *v = c->values;
        if (c->opcode == REDUCE_OP_SUM) {
            double sum = 0.0, comp = 0.0;
            for (uint64_t i = begin; i < end; ++i) {
                const double x = (double)v[i];
                const double t = sum + x;
                comp += fabs(sum) >= fabs(x) ? ((sum - t) + x) : ((x - t) + sum);
                sum = t;
            }
            c->partial[worker_idx].acc = sum;
            c->partial[worker_idx].comp = comp;
        } else if (c->opcode == REDUCE_OP_PRODUCT) {
            float prod = 1.0f;
            for (uint64_t i = begin; i < end; ++i) {
                prod *= v[i];
            }
            c->partial[worker_idx].acc = (double)prod;
        } else if (c->opcode == REDUCE_OP_MIN) {
            float best = v[begin];
            for (uint64_t i = begin + 1U; i < end; ++i) {
                best = fminf(best, v[i]);
            }
            c->partial[worker_idx].acc = (double)best;
        } else {
            float best = v[begin];
            for (uint64_t i = begin + 1U; i < end; ++i) {
                best = fmaxf(best, v[i]);
            }
            c->partial[worker_idx].acc = (double)best;
        }
    }
}

static double reduce_fp_combine(const reduce_fp_native_ctx *c, uint32_t workers)
{
    if (c->is_dot || c->opcode == REDUCE_OP_SUM) {
        double sum = 0.0, comp = 0.0;
        for (uint32_t w = 0U; w < workers; ++w) {
            if (!c->partial[w].has_value) {
                continue;
            }
            const double val = c->partial[w].acc + c->partial[w].comp;
            const double t = sum + val;
            comp += fabs(sum) >= fabs(val) ? ((sum - t) + val) : ((val - t) + sum);
            sum = t;
        }
        return sum + comp;
    }
    if (c->opcode == REDUCE_OP_PRODUCT) {
        double prod = 1.0;
        for (uint32_t w = 0U; w < workers; ++w) {
            if (c->partial[w].has_value) {
                prod *= c->partial[w].acc;
            }
        }
        return prod;
    }
    double best = 0.0;
    bool have = false;
    for (uint32_t w = 0U; w < workers; ++w) {
        if (!c->partial[w].has_value) {
            continue;
        }
        if (!have) {
            best = c->partial[w].acc;
            have = true;
        } else if (c->opcode == REDUCE_OP_MIN) {
            best = fmin(best, c->partial[w].acc);
        } else {
            best = fmax(best, c->partial[w].acc);
        }
    }
    return best;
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
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_REDUCTION, opcode, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32, count, 1U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, bytes, count >= 32768U, true, reason, sizeof(reason));
    const char *excl = NULL;
    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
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
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005 ||
                                          context->last_diagnostics.partitions >
                                              context->last_diagnostics.participating_devices;
                    const double obs = rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds;
                    sulfur_math_variant_observe_ex(context, variant_key, order[attempt], obs, was_cold);
                    sulfur_math_observe_strategy(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                                 obs, was_cold);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant),
                             "%s", use_sg ? "subgroup-reduce" : "shared-reduce");
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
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
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled execution unsupported";
    }
    const double started = sulfur_math_now();
    reduce_fp_native_ctx nctx = {.values = values, .opcode = opcode, .fp64 = fp64, .is_dot = false};
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && count >= 32768U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, reduce_fp_native_slice, &nctx);
        *out = reduce_fp_combine(&nctx, workers);
    } else {
        reduce_fp_native_slice(&nctx, 0U, count, 0U);
        *out = reduce_fp_combine(&nctx, 1U);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, bytes,
                                 elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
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
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_REDUCTION, 10U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32, count, 2U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, bytes * 2U, count >= 32768U, true, reason, sizeof(reason));
    const char *excl = NULL;
    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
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
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005 ||
                                          context->last_diagnostics.partitions >
                                              context->last_diagnostics.participating_devices;
                    const double obs = rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds;
                    sulfur_math_variant_observe_ex(context, variant_key, order[attempt], obs, was_cold);
                    sulfur_math_observe_strategy(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                                 obs, was_cold);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant),
                             "%s", use_sg ? "subgroup-dot" : "shared-dot");
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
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
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled execution unsupported";
    }
    const double started = sulfur_math_now();
    reduce_fp_native_ctx nctx = {.values = a, .b = b, .opcode = REDUCE_OP_SUM, .fp64 = fp64, .is_dot = true};
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && count >= 32768U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, reduce_fp_native_slice, &nctx);
        *out = reduce_fp_combine(&nctx, workers);
    } else {
        reduce_fp_native_slice(&nctx, 0U, count, 0U);
        *out = reduce_fp_combine(&nctx, 1U);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_REDUCTION, fp64, work_ops, bytes * 2U,
                                 elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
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

#if defined(__SIZEOF_INT128__)
__extension__ typedef __int128 sulfur_i128;
#endif

typedef struct reduce_int_chunk {
    int64_t i64_val;
    int64_t i64_min_p;
    int64_t i64_max_p;
#if defined(__SIZEOF_INT128__)
    sulfur_i128 i128_sum;
    sulfur_i128 i128_min_p;
    sulfur_i128 i128_max_p;
#endif
    uint64_t u64_val;
    bool overflow;
    bool has_value;
} reduce_int_chunk;

typedef struct reduce_int_native_ctx {
    const void *values;
    sulfur_math_type type;
    uint32_t opcode;
    reduce_int_chunk chunks[64];
} reduce_int_native_ctx;

static void reduce_int_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    reduce_int_native_ctx *c = user;
    reduce_int_chunk *out = &c->chunks[worker_idx];
    *out = (reduce_int_chunk){0};
    if (begin >= end) {
        return;
    }
    out->has_value = true;
    switch (c->type) {
        case SULFUR_MATH_I32: {
            const int32_t *v = c->values;
            if (c->opcode == REDUCE_OP_SUM) {
                int64_t acc = 0, min_p = 0, max_p = 0;
                for (uint64_t i = begin; i < end; ++i) {
                    acc += (int64_t)v[i];
                    if (acc < min_p) min_p = acc;
                    if (acc > max_p) max_p = acc;
                }
                out->i64_val = acc;
                out->i64_min_p = min_p;
                out->i64_max_p = max_p;
            } else if (c->opcode == REDUCE_OP_MIN) {
                int32_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] < best) best = v[i];
                }
                out->i64_val = best;
            } else {
                int32_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] > best) best = v[i];
                }
                out->i64_val = best;
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *v = c->values;
            if (c->opcode == REDUCE_OP_SUM) {
                uint64_t acc = 0U;
                for (uint64_t i = begin; i < end; ++i) {
                    acc += (uint64_t)v[i];
                    if (acc > UINT32_MAX) {
                        out->overflow = true;
                        return;
                    }
                }
                out->u64_val = acc;
            } else if (c->opcode == REDUCE_OP_MIN) {
                uint32_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] < best) best = v[i];
                }
                out->u64_val = best;
            } else {
                uint32_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] > best) best = v[i];
                }
                out->u64_val = best;
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *v = c->values;
            if (c->opcode == REDUCE_OP_SUM) {
#if defined(__SIZEOF_INT128__)
                sulfur_i128 acc = 0, min_p = 0, max_p = 0;
                for (uint64_t i = begin; i < end; ++i) {
                    acc += (sulfur_i128)v[i];
                    if (acc < min_p) min_p = acc;
                    if (acc > max_p) max_p = acc;
                }
                out->i128_sum = acc;
                out->i128_min_p = min_p;
                out->i128_max_p = max_p;
#else
                int64_t acc = 0;
                for (uint64_t i = begin; i < end; ++i) {
                    if (__builtin_add_overflow(acc, v[i], &acc)) {
                        out->overflow = true;
                        return;
                    }
                }
                out->i64_val = acc;
#endif
            } else if (c->opcode == REDUCE_OP_MIN) {
                int64_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] < best) best = v[i];
                }
                out->i64_val = best;
            } else {
                int64_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] > best) best = v[i];
                }
                out->i64_val = best;
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *v = c->values;
            if (c->opcode == REDUCE_OP_SUM) {
                uint64_t acc = 0U;
                for (uint64_t i = begin; i < end; ++i) {
                    if (acc > UINT64_MAX - v[i]) {
                        out->overflow = true;
                        return;
                    }
                    acc += v[i];
                }
                out->u64_val = acc;
            } else if (c->opcode == REDUCE_OP_MIN) {
                uint64_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] < best) best = v[i];
                }
                out->u64_val = best;
            } else {
                uint64_t best = v[begin];
                for (uint64_t i = begin + 1U; i < end; ++i) {
                    if (v[i] > best) best = v[i];
                }
                out->u64_val = best;
            }
            break;
        }
        default: break;
    }
}

static sulfur_status reduce_int_run(sulfur_math_context *context, sulfur_math_type type,
                                    uint32_t opcode, const void *values, uint64_t count,
                                    void *out_val)
{
    if (values == NULL || out_val == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = (type == SULFUR_MATH_I64 || type == SULFUR_MATH_U64) ? 8U : 4U;
    const bool wide = elem == 8U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bool allow_mt = count >= 32768U;
#if !defined(__SIZEOF_INT128__)
    if (type == SULFUR_MATH_I64 && opcode == REDUCE_OP_SUM) {
        allow_mt = false;
    }
#endif
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_REDUCTION, 32U + opcode, type, count, 1U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, (double)count, bytes, allow_mt, false, reason, sizeof(reason));
    const double started = sulfur_math_now();
    reduce_int_native_ctx nctx = {.values = values, .type = type, .opcode = opcode};
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_mt) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, reduce_int_native_slice, &nctx);
    } else {
        reduce_int_native_slice(&nctx, 0U, count, 0U);
    }

    switch (type) {
        case SULFUR_MATH_I32: {
            if (opcode == REDUCE_OP_SUM) {
                int64_t prefix = 0;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (prefix + nctx.chunks[w].i64_min_p < (int64_t)INT32_MIN ||
                        prefix + nctx.chunks[w].i64_max_p > (int64_t)INT32_MAX) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    prefix += nctx.chunks[w].i64_val;
                    if (prefix < (int64_t)INT32_MIN || prefix > (int64_t)INT32_MAX) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                }
                *(int32_t *)out_val = (int32_t)prefix;
            } else {
                int64_t best = 0;
                bool have = false;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (!have || (opcode == REDUCE_OP_MIN ? (nctx.chunks[w].i64_val < best)
                                                          : (nctx.chunks[w].i64_val > best))) {
                        best = nctx.chunks[w].i64_val;
                        have = true;
                    }
                }
                *(int32_t *)out_val = (int32_t)best;
            }
            break;
        }
        case SULFUR_MATH_U32: {
            if (opcode == REDUCE_OP_SUM) {
                uint64_t sum = 0U;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (nctx.chunks[w].overflow || sum + nctx.chunks[w].u64_val > UINT32_MAX) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    sum += nctx.chunks[w].u64_val;
                }
                *(uint32_t *)out_val = (uint32_t)sum;
            } else {
                uint64_t best = 0U;
                bool have = false;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (!have || (opcode == REDUCE_OP_MIN ? (nctx.chunks[w].u64_val < best)
                                                          : (nctx.chunks[w].u64_val > best))) {
                        best = nctx.chunks[w].u64_val;
                        have = true;
                    }
                }
                *(uint32_t *)out_val = (uint32_t)best;
            }
            break;
        }
        case SULFUR_MATH_I64: {
            if (opcode == REDUCE_OP_SUM) {
#if defined(__SIZEOF_INT128__)
                sulfur_i128 prefix = 0;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (prefix + nctx.chunks[w].i128_min_p < (sulfur_i128)INT64_MIN ||
                        prefix + nctx.chunks[w].i128_max_p > (sulfur_i128)INT64_MAX) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    prefix += nctx.chunks[w].i128_sum;
                    if (prefix < (sulfur_i128)INT64_MIN || prefix > (sulfur_i128)INT64_MAX) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                }
                *(int64_t *)out_val = (int64_t)prefix;
#else
                if (nctx.chunks[0].overflow) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                *(int64_t *)out_val = nctx.chunks[0].i64_val;
#endif
            } else {
                int64_t best = 0;
                bool have = false;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (!have || (opcode == REDUCE_OP_MIN ? (nctx.chunks[w].i64_val < best)
                                                          : (nctx.chunks[w].i64_val > best))) {
                        best = nctx.chunks[w].i64_val;
                        have = true;
                    }
                }
                *(int64_t *)out_val = best;
            }
            break;
        }
        case SULFUR_MATH_U64: {
            if (opcode == REDUCE_OP_SUM) {
                uint64_t sum = 0U;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (nctx.chunks[w].overflow || sum > UINT64_MAX - nctx.chunks[w].u64_val) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    sum += nctx.chunks[w].u64_val;
                }
                *(uint64_t *)out_val = sum;
            } else {
                uint64_t best = 0U;
                bool have = false;
                for (uint32_t w = 0U; w < workers; ++w) {
                    if (!nctx.chunks[w].has_value) continue;
                    if (!have || (opcode == REDUCE_OP_MIN ? (nctx.chunks[w].u64_val < best)
                                                          : (nctx.chunks[w].u64_val > best))) {
                        best = nctx.chunks[w].u64_val;
                        have = true;
                    }
                }
                *(uint64_t *)out_val = best;
            }
            break;
        }
        default:
            return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_REDUCTION, wide, (double)count,
                                 bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason,
                                 "exact sequential-overflow integer reduction handled natively");
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reduce_sum_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I32, REDUCE_OP_SUM, values, count, out);
}

sulfur_status sulfur_reduce_min_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I32, REDUCE_OP_MIN, values, count, out);
}

sulfur_status sulfur_reduce_max_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I32, REDUCE_OP_MAX, values, count, out);
}

sulfur_status sulfur_reduce_sum_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U32, REDUCE_OP_SUM, values, count, out);
}

sulfur_status sulfur_reduce_min_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U32, REDUCE_OP_MIN, values, count, out);
}

sulfur_status sulfur_reduce_max_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U32, REDUCE_OP_MAX, values, count, out);
}

sulfur_status sulfur_reduce_sum_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I64, REDUCE_OP_SUM, values, count, out);
}

sulfur_status sulfur_reduce_min_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I64, REDUCE_OP_MIN, values, count, out);
}

sulfur_status sulfur_reduce_max_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_I64, REDUCE_OP_MAX, values, count, out);
}

sulfur_status sulfur_reduce_sum_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U64, REDUCE_OP_SUM, values, count, out);
}

sulfur_status sulfur_reduce_min_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U64, REDUCE_OP_MIN, values, count, out);
}

sulfur_status sulfur_reduce_max_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out)
{
    return reduce_int_run(context, SULFUR_MATH_U64, REDUCE_OP_MAX, values, count, out);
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
