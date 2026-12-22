#include "sulfur/math/ode.h"
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "src/math/ode/runge_kutta_fp32.inc"
#include "src/math/ode/runge_kutta_fp64.inc"

typedef struct rk4_push_f32 {
    uint32_t count;
    uint32_t system_id;
    uint32_t steps;
    uint32_t pad;
    float dt;
    float p0;
    float p1;
    float p2;
    float p3;
    float pad2;
} rk4_push_f32;

typedef struct rk4_push_f64 {
    uint32_t count;
    uint32_t system_id;
    uint32_t steps;
    uint32_t pad;
    double dt;
    double p0;
    double p1;
    double p2;
    double p3;
    double pad2;
} rk4_push_f64;

typedef struct rk4_state {
    uint32_t system_id;
    uint32_t steps;
    bool fp64;
    double dt;
    double p[4];
} rk4_state;

static sulfur_status rk4_partition(void *user, uint64_t first, uint32_t count,
                                   void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    const rk4_state *state = user;
    if (state == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (state->fp64) {
        if (size != sizeof(rk4_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *(rk4_push_f64 *)push = (rk4_push_f64){
            .count = count,
            .system_id = state->system_id,
            .steps = state->steps,
            .pad = 0U,
            .dt = state->dt,
            .p0 = state->p[0],
            .p1 = state->p[1],
            .p2 = state->p[2],
            .p3 = state->p[3],
            .pad2 = 0.0,
        };
    } else {
        if (size != sizeof(rk4_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *(rk4_push_f32 *)push = (rk4_push_f32){
            .count = count,
            .system_id = state->system_id,
            .steps = state->steps,
            .pad = 0U,
            .dt = (float)state->dt,
            .p0 = (float)state->p[0],
            .p1 = (float)state->p[1],
            .p2 = (float)state->p[2],
            .p3 = (float)state->p[3],
            .pad2 = 0.0f,
        };
    }
    const uint32_t groups = (count - 1U) / 256U + 1U;
    workgroups[0] = groups > 65535U ? 65535U : groups;
    workgroups[1] = (groups - 1U) / workgroups[0] + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_ode_statef ode_rhs_f32(sulfur_ode_system system, sulfur_ode_statef y,
                                     const sulfur_ode_paramsf *params)
{
    if (system == SULFUR_ODE_HARMONIC) {
        const float w2 = params->p[0] * params->p[0];
        return (sulfur_ode_statef){{y.y[1], -w2 * y.y[0], 0.0f, 0.0f}};
    }
    if (system == SULFUR_ODE_DAMPED_HARMONIC) {
        const float w = params->p[0];
        const float zeta = params->p[1];
        return (sulfur_ode_statef){{y.y[1], -2.0f * zeta * w * y.y[1] - (w * w) * y.y[0],
                                    0.0f, 0.0f}};
    }
    if (system == SULFUR_ODE_LORENZ) {
        return (sulfur_ode_statef){{
            params->p[0] * (y.y[1] - y.y[0]),
            y.y[0] * (params->p[1] - y.y[2]) - y.y[1],
            y.y[0] * y.y[1] - params->p[2] * y.y[2],
            0.0f,
        }};
    }
    const float xy = y.y[0] * y.y[1];
    return (sulfur_ode_statef){{
        params->p[0] * y.y[0] - params->p[1] * xy,
        params->p[2] * xy - params->p[3] * y.y[1],
        0.0f,
        0.0f,
    }};
}

static sulfur_ode_stated ode_rhs_f64(sulfur_ode_system system, sulfur_ode_stated y,
                                     const sulfur_ode_paramsd *params)
{
    if (system == SULFUR_ODE_HARMONIC) {
        const double w2 = params->p[0] * params->p[0];
        return (sulfur_ode_stated){{y.y[1], -w2 * y.y[0], 0.0, 0.0}};
    }
    if (system == SULFUR_ODE_DAMPED_HARMONIC) {
        const double w = params->p[0];
        const double zeta = params->p[1];
        return (sulfur_ode_stated){{y.y[1], -2.0 * zeta * w * y.y[1] - (w * w) * y.y[0],
                                    0.0, 0.0}};
    }
    if (system == SULFUR_ODE_LORENZ) {
        return (sulfur_ode_stated){{
            params->p[0] * (y.y[1] - y.y[0]),
            y.y[0] * (params->p[1] - y.y[2]) - y.y[1],
            y.y[0] * y.y[1] - params->p[2] * y.y[2],
            0.0,
        }};
    }
    const double xy = y.y[0] * y.y[1];
    return (sulfur_ode_stated){{
        params->p[0] * y.y[0] - params->p[1] * xy,
        params->p[2] * xy - params->p[3] * y.y[1],
        0.0,
        0.0,
    }};
}

static bool params_valid(sulfur_ode_system system, const double p[4])
{
    switch (system) {
        case SULFUR_ODE_HARMONIC:
            return isfinite(p[0]);
        case SULFUR_ODE_DAMPED_HARMONIC:
            return isfinite(p[0]) && isfinite(p[1]);
        case SULFUR_ODE_LORENZ:
            return isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]);
        case SULFUR_ODE_LOTKA_VOLTERRA:
            return isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]) && isfinite(p[3]);
        default:
            return false;
    }
}

typedef struct rk4_mt_args {
    bool fp64;
    sulfur_ode_system system;
    const void *initial;
    void *out;
    double p[4];
    double dt;
    uint32_t steps;
} rk4_mt_args;

static void rk4_native_range(const rk4_mt_args *a, uint64_t start, uint64_t end)
{
    if (a->fp64) {
        const sulfur_ode_stated *src = a->initial;
        sulfur_ode_stated *dst = a->out;
        const sulfur_ode_paramsd pd = {{a->p[0], a->p[1], a->p[2], a->p[3]}};
        const double half_dt = a->dt * 0.5;
        const double sixth_dt = a->dt / 6.0;
        for (uint64_t i = start; i < end; ++i) {
            sulfur_ode_stated y = src[i];
            for (uint32_t s = 0U; s < a->steps; ++s) {
                const sulfur_ode_stated k1 = ode_rhs_f64(a->system, y, &pd);
                const sulfur_ode_stated y2 = {{
                    y.y[0] + half_dt * k1.y[0], y.y[1] + half_dt * k1.y[1],
                    y.y[2] + half_dt * k1.y[2], y.y[3] + half_dt * k1.y[3],
                }};
                const sulfur_ode_stated k2 = ode_rhs_f64(a->system, y2, &pd);
                const sulfur_ode_stated y3 = {{
                    y.y[0] + half_dt * k2.y[0], y.y[1] + half_dt * k2.y[1],
                    y.y[2] + half_dt * k2.y[2], y.y[3] + half_dt * k2.y[3],
                }};
                const sulfur_ode_stated k3 = ode_rhs_f64(a->system, y3, &pd);
                const sulfur_ode_stated y4 = {{
                    y.y[0] + a->dt * k3.y[0], y.y[1] + a->dt * k3.y[1],
                    y.y[2] + a->dt * k3.y[2], y.y[3] + a->dt * k3.y[3],
                }};
                const sulfur_ode_stated k4 = ode_rhs_f64(a->system, y4, &pd);
                for (uint32_t c = 0U; c < 4U; ++c) {
                    y.y[c] += sixth_dt * (k1.y[c] + 2.0 * k2.y[c] + 2.0 * k3.y[c] + k4.y[c]);
                }
            }
            dst[i] = y;
        }
    } else {
        const sulfur_ode_statef *src = a->initial;
        sulfur_ode_statef *dst = a->out;
        const sulfur_ode_paramsf pf = {{(float)a->p[0], (float)a->p[1], (float)a->p[2], (float)a->p[3]}};
        const float dtf = (float)a->dt;
        const float half_dt = dtf * 0.5f;
        const float sixth_dt = dtf / 6.0f;
        for (uint64_t i = start; i < end; ++i) {
            sulfur_ode_statef y = src[i];
            for (uint32_t s = 0U; s < a->steps; ++s) {
                const sulfur_ode_statef k1 = ode_rhs_f32(a->system, y, &pf);
                const sulfur_ode_statef y2 = {{
                    y.y[0] + half_dt * k1.y[0], y.y[1] + half_dt * k1.y[1],
                    y.y[2] + half_dt * k1.y[2], y.y[3] + half_dt * k1.y[3],
                }};
                const sulfur_ode_statef k2 = ode_rhs_f32(a->system, y2, &pf);
                const sulfur_ode_statef y3 = {{
                    y.y[0] + half_dt * k2.y[0], y.y[1] + half_dt * k2.y[1],
                    y.y[2] + half_dt * k2.y[2], y.y[3] + half_dt * k2.y[3],
                }};
                const sulfur_ode_statef k3 = ode_rhs_f32(a->system, y3, &pf);
                const sulfur_ode_statef y4 = {{
                    y.y[0] + dtf * k3.y[0], y.y[1] + dtf * k3.y[1],
                    y.y[2] + dtf * k3.y[2], y.y[3] + dtf * k3.y[3],
                }};
                const sulfur_ode_statef k4 = ode_rhs_f32(a->system, y4, &pf);
                for (uint32_t c = 0U; c < 4U; ++c) {
                    y.y[c] += sixth_dt * (k1.y[c] + 2.0f * k2.y[c] + 2.0f * k3.y[c] + k4.y[c]);
                }
            }
            dst[i] = y;
        }
    }
}

static void rk4_mt_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    rk4_native_range((const rk4_mt_args *)raw, start, end);
}

static sulfur_status rk4_run(sulfur_math_context *context, bool fp64,
                             sulfur_ode_system system,
                             const void *initial, const double p[4],
                             void *out, uint64_t trajectory_count,
                             double dt, uint32_t steps)
{
    if (initial == NULL || out == NULL || trajectory_count == 0U ||
        !params_valid(system, p) || !(dt > 0.0) || !isfinite(dt)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t elem_bytes = fp64 ? sizeof(sulfur_ode_stated) : sizeof(sulfur_ode_statef);
    uint64_t total_bytes = 0U;
    if (!sulfur_math_mul_u64(trajectory_count, elem_bytes, &total_bytes) ||
        total_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(initial, out, total_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double started = sulfur_math_now();
    const uint64_t transfer_bytes = total_bytes <= UINT64_MAX / 2U ? total_bytes * 2U : UINT64_MAX;
    if (steps == 0U) {
        if (initial != out) {
            memcpy(out, initial, (size_t)total_bytes);
        }
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_ODE, fp64,
                                  (double)trajectory_count, transfer_bytes,
                                  sulfur_math_now() - started);
        return SULFUR_STATUS_SUCCESS;
    }

    const double work_ops = (double)trajectory_count * (double)steps * 48.0;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_ODE, (uint32_t)system, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        trajectory_count, steps);
    const bool allow_multi = trajectory_count > 1U;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        const sulfur_compute_binding_description bindings[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description description = {
            .spirv = fp64 ? (const void *)sulfur_math_runge_kutta_fp64_spirv
                          : (const void *)sulfur_math_runge_kutta_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_runge_kutta_fp64_spirv)
                               : sizeof(sulfur_math_runge_kutta_fp32_spirv),
            .entry_point = "main",
            .bindings = bindings,
            .binding_count = 2U,
            .push_constant_size = fp64 ? (uint32_t)sizeof(rk4_push_f64)
                                       : (uint32_t)sizeof(rk4_push_f32),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_RK4_F64
                                               : SULFUR_MATH_PROG_RK4_F32;
        sulfur_status status = sulfur_math_get_program(context, id, &description, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding sched_bindings[2] = {
                {.binding = 0U, .input = initial, .bytes_per_element = elem_bytes},
                {.binding = 1U, .output = out, .bytes_per_element = elem_bytes},
            };
            rk4_state state = {
                .system_id = (uint32_t)system,
                .steps = steps,
                .fp64 = fp64,
                .dt = dt,
                .p = {p[0], p[1], p[2], p[3]},
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = trajectory_count,
                .bindings = sched_bindings,
                .binding_count = 2U,
                .partition = rk4_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 48U) ^ ((uint64_t)system << 40U) ^
                               (uint64_t)steps ^ 0x524B3400ULL,
            };
            sulfur_math_begin_operation(context);
            status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_ODE,
                                                   fp64, work_ops, transfer_bytes, &workload);
            sulfur_math_end_operation(context, started);
            if (status == SULFUR_STATUS_SUCCESS) {
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                const double rec = context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                const bool cold = context->last_diagnostics.initialization_seconds > 0.0005 ||
                                  context->last_diagnostics.buffer_allocations > 0U ||
                                  context->last_diagnostics.participating_devices > 1U;
                sulfur_math_observe_strategy(
                    context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                return status;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-rk4-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    rk4_mt_args args = {
        .fp64 = fp64,
        .system = system,
        .initial = initial,
        .out = out,
        .p = {p[0], p[1], p[2], p[3]},
        .dt = dt,
        .steps = steps,
    };
    uint32_t workers_used = 0U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            workers_used = sulfur_scheduler_native_for(
                pool, trajectory_count, work_ops, rk4_mt_fn, &args);
        }
    }
    if (workers_used == 0U) {
        workers_used = 1U;
        rk4_native_range(&args, 0U, trajectory_count);
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_ODE, fp64,
                                 work_ops, transfer_bytes, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-rk4" : "native-single-rk4",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ode_rk4_f32(sulfur_math_context *context,
                                 sulfur_ode_system system,
                                 const sulfur_ode_statef *initial,
                                 const sulfur_ode_paramsf *params,
                                 sulfur_ode_statef *out,
                                 uint64_t trajectory_count,
                                 float dt,
                                 uint32_t steps)
{
    if (params == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double p[4] = {
        (double)params->p[0], (double)params->p[1],
        (double)params->p[2], (double)params->p[3],
    };
    return rk4_run(context, false, system, initial, p, out, trajectory_count, (double)dt, steps);
}

sulfur_status sulfur_ode_rk4_f64(sulfur_math_context *context,
                                 sulfur_ode_system system,
                                 const sulfur_ode_stated *initial,
                                 const sulfur_ode_paramsd *params,
                                 sulfur_ode_stated *out,
                                 uint64_t trajectory_count,
                                 double dt,
                                 uint32_t steps)
{
    if (params == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return rk4_run(context, true, system, initial, params->p, out, trajectory_count, dt, steps);
}
