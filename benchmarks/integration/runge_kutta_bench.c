#include "benchmarks/benchmark.h"
#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"
#include <sulfur/math/ode.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/integration/runge_kutta_fp32.inc"
#include "benchmarks/integration/runge_kutta_fp64.inc"

typedef struct rk4_bench_push_f32 {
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
} rk4_bench_push_f32;

typedef struct rk4_bench_push_f64 {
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
} rk4_bench_push_f64;

typedef struct rk4_bench_ctx {
    bench_config cfg;
    sulfur_ode_system system;
    uint64_t trajectories;
    uint32_t steps;
    double dt;
    double params[4];
    uint64_t total_bytes;
    bool fp64;
    void *initial;
    void *ref_out;
} rk4_bench_ctx;

typedef struct rk4_bench_be {
    const rk4_bench_ctx *ctx;
    void *output;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_in;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_in;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math;
    uint32_t wg_x;
    uint32_t wg_y;
} rk4_bench_be;

static const char *ode_system_name(sulfur_ode_system system)
{
    switch (system) {
        case SULFUR_ODE_HARMONIC: return "harmonic";
        case SULFUR_ODE_DAMPED_HARMONIC: return "damped";
        case SULFUR_ODE_LORENZ: return "lorenz";
        case SULFUR_ODE_LOTKA_VOLTERRA: return "lotka";
        default: return "unknown";
    }
}

static sulfur_ode_statef rk4_bench_rhs_f32(sulfur_ode_system system, sulfur_ode_statef y,
                                           const float p[4])
{
    if (system == SULFUR_ODE_HARMONIC) {
        const float w2 = p[0] * p[0];
        return (sulfur_ode_statef){{y.y[1], -w2 * y.y[0], 0.0f, 0.0f}};
    }
    if (system == SULFUR_ODE_DAMPED_HARMONIC) {
        const float w = p[0];
        const float zeta = p[1];
        return (sulfur_ode_statef){{y.y[1], -2.0f * zeta * w * y.y[1] - (w * w) * y.y[0],
                                    0.0f, 0.0f}};
    }
    if (system == SULFUR_ODE_LORENZ) {
        return (sulfur_ode_statef){{
            p[0] * (y.y[1] - y.y[0]),
            y.y[0] * (p[1] - y.y[2]) - y.y[1],
            y.y[0] * y.y[1] - p[2] * y.y[2],
            0.0f,
        }};
    }
    const float xy = y.y[0] * y.y[1];
    return (sulfur_ode_statef){{
        p[0] * y.y[0] - p[1] * xy,
        p[2] * xy - p[3] * y.y[1],
        0.0f,
        0.0f,
    }};
}

static sulfur_ode_stated rk4_bench_rhs_f64(sulfur_ode_system system, sulfur_ode_stated y,
                                           const double p[4])
{
    if (system == SULFUR_ODE_HARMONIC) {
        const double w2 = p[0] * p[0];
        return (sulfur_ode_stated){{y.y[1], -w2 * y.y[0], 0.0, 0.0}};
    }
    if (system == SULFUR_ODE_DAMPED_HARMONIC) {
        const double w = p[0];
        const double zeta = p[1];
        return (sulfur_ode_stated){{y.y[1], -2.0 * zeta * w * y.y[1] - (w * w) * y.y[0],
                                    0.0, 0.0}};
    }
    if (system == SULFUR_ODE_LORENZ) {
        return (sulfur_ode_stated){{
            p[0] * (y.y[1] - y.y[0]),
            y.y[0] * (p[1] - y.y[2]) - y.y[1],
            y.y[0] * y.y[1] - p[2] * y.y[2],
            0.0,
        }};
    }
    const double xy = y.y[0] * y.y[1];
    return (sulfur_ode_stated){{
        p[0] * y.y[0] - p[1] * xy,
        p[2] * xy - p[3] * y.y[1],
        0.0,
        0.0,
    }};
}

static void rk4_bench_cpu_slice(const rk4_bench_ctx *ctx, void *out_ptr,
                                uint64_t begin, uint64_t end)
{
    if (ctx->fp64) {
        const sulfur_ode_stated *src = ctx->initial;
        sulfur_ode_stated *dst = out_ptr;
        const double half_dt = ctx->dt * 0.5;
        const double sixth_dt = ctx->dt / 6.0;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_ode_stated y = src[i];
            for (uint32_t s = 0U; s < ctx->steps; ++s) {
                const sulfur_ode_stated k1 = rk4_bench_rhs_f64(ctx->system, y, ctx->params);
                const sulfur_ode_stated y2 = {{
                    y.y[0] + half_dt * k1.y[0], y.y[1] + half_dt * k1.y[1],
                    y.y[2] + half_dt * k1.y[2], y.y[3] + half_dt * k1.y[3],
                }};
                const sulfur_ode_stated k2 = rk4_bench_rhs_f64(ctx->system, y2, ctx->params);
                const sulfur_ode_stated y3 = {{
                    y.y[0] + half_dt * k2.y[0], y.y[1] + half_dt * k2.y[1],
                    y.y[2] + half_dt * k2.y[2], y.y[3] + half_dt * k2.y[3],
                }};
                const sulfur_ode_stated k3 = rk4_bench_rhs_f64(ctx->system, y3, ctx->params);
                const sulfur_ode_stated y4 = {{
                    y.y[0] + ctx->dt * k3.y[0], y.y[1] + ctx->dt * k3.y[1],
                    y.y[2] + ctx->dt * k3.y[2], y.y[3] + ctx->dt * k3.y[3],
                }};
                const sulfur_ode_stated k4 = rk4_bench_rhs_f64(ctx->system, y4, ctx->params);
                for (uint32_t c = 0U; c < 4U; ++c) {
                    y.y[c] += sixth_dt * (k1.y[c] + 2.0 * k2.y[c] + 2.0 * k3.y[c] + k4.y[c]);
                }
            }
            dst[i] = y;
        }
    } else {
        const sulfur_ode_statef *src = ctx->initial;
        sulfur_ode_statef *dst = out_ptr;
        const float pf[4] = {
            (float)ctx->params[0], (float)ctx->params[1],
            (float)ctx->params[2], (float)ctx->params[3],
        };
        const float dt = (float)ctx->dt;
        const float half_dt = dt * 0.5f;
        const float sixth_dt = dt / 6.0f;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_ode_statef y = src[i];
            for (uint32_t s = 0U; s < ctx->steps; ++s) {
                const sulfur_ode_statef k1 = rk4_bench_rhs_f32(ctx->system, y, pf);
                const sulfur_ode_statef y2 = {{
                    y.y[0] + half_dt * k1.y[0], y.y[1] + half_dt * k1.y[1],
                    y.y[2] + half_dt * k1.y[2], y.y[3] + half_dt * k1.y[3],
                }};
                const sulfur_ode_statef k2 = rk4_bench_rhs_f32(ctx->system, y2, pf);
                const sulfur_ode_statef y3 = {{
                    y.y[0] + half_dt * k2.y[0], y.y[1] + half_dt * k2.y[1],
                    y.y[2] + half_dt * k2.y[2], y.y[3] + half_dt * k2.y[3],
                }};
                const sulfur_ode_statef k3 = rk4_bench_rhs_f32(ctx->system, y3, pf);
                const sulfur_ode_statef y4 = {{
                    y.y[0] + dt * k3.y[0], y.y[1] + dt * k3.y[1],
                    y.y[2] + dt * k3.y[2], y.y[3] + dt * k3.y[3],
                }};
                const sulfur_ode_statef k4 = rk4_bench_rhs_f32(ctx->system, y4, pf);
                for (uint32_t c = 0U; c < 4U; ++c) {
                    y.y[c] += sixth_dt * (k1.y[c] + 2.0f * k2.y[c] + 2.0f * k3.y[c] + k4.y[c]);
                }
            }
            dst[i] = y;
        }
    }
}

static void rk4_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    rk4_bench_be *be = raw;
    rk4_bench_cpu_slice(be->ctx, be->output, begin, end);
}

static bool rk4_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                        char *err, size_t err_size)
{
    static const uint64_t traj_presets[4] = {1000ULL, 10000ULL, 100000ULL, 1000000ULL};
    const uint64_t trajectories = cfg->ode_trajectories != 0U
        ? cfg->ode_trajectories : traj_presets[cfg->size];
    const uint32_t steps = cfg->ode_steps != 0U ? cfg->ode_steps : 256U;
    if (cfg->ode_system > (uint32_t)SULFUR_ODE_LOTKA_VOLTERRA) {
        snprintf(err, err_size, "invalid ODE system id %u", cfg->ode_system);
        return false;
    }
    const sulfur_ode_system system = (sulfur_ode_system)cfg->ode_system;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem_bytes = fp64 ? sizeof(sulfur_ode_stated) : sizeof(sulfur_ode_statef);

    uint64_t total_bytes = 0U;
    if (!bench_mul_u64(trajectories, elem_bytes, &total_bytes) || total_bytes > SIZE_MAX) {
        snprintf(err, err_size, "ODE trajectory buffer overflow");
        return false;
    }

    rk4_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "host allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->system = system;
    ctx->trajectories = trajectories;
    ctx->steps = steps;
    ctx->total_bytes = total_bytes;
    ctx->fp64 = fp64;

    if (system == SULFUR_ODE_HARMONIC) {
        ctx->params[0] = 2.0;
        ctx->dt = 0.005;
    } else if (system == SULFUR_ODE_DAMPED_HARMONIC) {
        ctx->params[0] = 2.0;
        ctx->params[1] = 0.15;
        ctx->dt = 0.005;
    } else if (system == SULFUR_ODE_LORENZ) {
        ctx->params[0] = 10.0;
        ctx->params[1] = 28.0;
        ctx->params[2] = 8.0 / 3.0;
        ctx->dt = 0.002;
    } else {
        ctx->params[0] = 1.1;
        ctx->params[1] = 0.4;
        ctx->params[2] = 0.1;
        ctx->params[3] = 0.4;
        ctx->dt = 0.005;
    }

    ctx->initial = malloc((size_t)total_bytes);
    if (ctx->initial == NULL) {
        free(ctx);
        snprintf(err, err_size, "ODE initial state allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x524B3453454544ULL;
    for (uint64_t i = 0U; i < trajectories; ++i) {
        double y0 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
        if (system == SULFUR_ODE_LORENZ) {
            y0 = -10.0 + 20.0 * bench_rand_unit(&rng);
            y1 = -10.0 + 20.0 * bench_rand_unit(&rng);
            y2 = 15.0 + 20.0 * bench_rand_unit(&rng);
        } else if (system == SULFUR_ODE_LOTKA_VOLTERRA) {
            y0 = 2.0 + 8.0 * bench_rand_unit(&rng);
            y1 = 1.0 + 4.0 * bench_rand_unit(&rng);
        } else {
            y0 = -2.0 + 4.0 * bench_rand_unit(&rng);
            y1 = -2.0 + 4.0 * bench_rand_unit(&rng);
        }
        if (fp64) {
            ((sulfur_ode_stated *)ctx->initial)[i] = (sulfur_ode_stated){{y0, y1, y2, 0.0}};
        } else {
            ((sulfur_ode_statef *)ctx->initial)[i] = (sulfur_ode_statef){
                {(float)y0, (float)y1, (float)y2, 0.0f}};
        }
    }

    snprintf(info->description, sizeof(info->description),
             "RK4 %s ODE ensemble, %llu trajectories x %u steps (dt=%.4f)",
             ode_system_name(system), (unsigned long long)trajectories, steps, ctx->dt);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)trajectories * (double)steps * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MStep/s");
    info->secondary_work = (double)trajectories * (double)steps * 48.0 * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = total_bytes;
    info->output_host_bytes = total_bytes;

    *bench_ctx = ctx;
    return true;
}

static void rk4_cleanup_backend(void *raw_ctx, bench_backend_id kind, void *raw_be)
{
    (void)raw_ctx;
    (void)kind;
    rk4_bench_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_in);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_in);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math);
    bench_pool_destroy(be->pool);
    free(be->output);
    free(be);
}

static bool rk4_init_backend(void *raw_ctx, bench_backend_id kind, void **be_ctx,
                             bench_init_info *init, char *skip_reason, size_t skip_size)
{
    const rk4_bench_ctx *ctx = raw_ctx;
    rk4_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "host allocation failed");
        return false;
    }
    be->ctx = ctx;
    be->output = malloc((size_t)ctx->total_bytes);
    if (be->output == NULL) {
        rk4_cleanup_backend(raw_ctx, kind, be);
        snprintf(skip_reason, skip_size, "output allocation failed");
        return false;
    }
    init->host_bytes = ctx->total_bytes;

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            rk4_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->trajectories > UINT32_MAX) {
            rk4_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "trajectory count exceeds shader limit");
            return false;
        }
        const void *spirv = ctx->fp64 ? (const void *)bench_runge_kutta_fp64_spirv
                                      : (const void *)bench_runge_kutta_fp32_spirv;
        const size_t spirv_size = ctx->fp64 ? sizeof(bench_runge_kutta_fp64_spirv)
                                            : sizeof(bench_runge_kutta_fp32_spirv);
        const uint32_t push_size = ctx->fp64 ? (uint32_t)sizeof(rk4_bench_push_f64)
                                             : (uint32_t)sizeof(rk4_bench_push_f32);
        const uint32_t groups = (uint32_t)((ctx->trajectories - 1U) / 256U + 1U);

        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info device;
            if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &device,
                               skip_reason, skip_size)) {
                rk4_cleanup_backend(raw_ctx, kind, be);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.127s", device.name);
            be->wg_x = groups > device.max_workgroups[0] ? device.max_workgroups[0] : groups;
            be->wg_y = be->wg_x == 0U ? 0U : (groups - 1U) / be->wg_x + 1U;
            if (ctx->total_bytes > device.max_storage_range ||
                be->wg_y > device.max_workgroups[1] ||
                !raw_vk_buffer_create(be->vk, ctx->total_bytes, true, &be->vk_in) ||
                !raw_vk_buffer_create(be->vk, ctx->total_bytes, true, &be->vk_out) ||
                !raw_vk_pipeline_create(be->vk, spirv, spirv_size, 2U, push_size, &be->vk_pipe)) {
                rk4_cleanup_backend(raw_ctx, kind, be);
                snprintf(skip_reason, skip_size, "raw Vulkan RK4 exceeds device limits");
                return false;
            }
        } else {
            sulfur_device_information device;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &device,
                                             skip_reason, skip_size)) {
                rk4_cleanup_backend(raw_ctx, kind, be);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.127s", device.name);
            const sulfur_compute_binding_description bindings[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            be->wg_x = groups > device.limits.max_workgroup_count[0]
                ? device.limits.max_workgroup_count[0] : groups;
            be->wg_y = be->wg_x == 0U ? 0U : (groups - 1U) / be->wg_x + 1U;
            if (ctx->total_bytes > device.limits.max_storage_buffer_range ||
                be->wg_y > device.limits.max_workgroup_count[1] ||
                !sulfur_bench_buffer_create(be->sc, ctx->total_bytes, &be->sc_in) ||
                !sulfur_bench_buffer_create(be->sc, ctx->total_bytes, &be->sc_out) ||
                !sulfur_bench_pipeline_create(be->sc, spirv, spirv_size, bindings, 2U,
                                              push_size, local, 0U, ctx->fp64, &be->sc_pipe)) {
                rk4_cleanup_backend(raw_ctx, kind, be);
                snprintf(skip_reason, skip_size, "Sulfur Compute RK4 exceeds device limits");
                return false;
            }
        }
        init->device_bytes = ctx->total_bytes * 2U;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math) != SULFUR_STATUS_SUCCESS) {
            rk4_cleanup_backend(raw_ctx, kind, be);
            snprintf(skip_reason, skip_size, "Math context creation failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool rk4_run_once(void *raw_ctx, bench_backend_id kind, void *raw_be,
                         bench_run_timing *timing, char *err, size_t err_size)
{
    const rk4_bench_ctx *ctx = raw_ctx;
    rk4_bench_be *be = raw_be;
    const double started = bench_now_seconds();

    if (kind == BENCH_BACKEND_NATIVE_SINGLE) {
        rk4_bench_cpu_slice(ctx, be->output, 0U, ctx->trajectories);
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        bench_pool_parallel_for(be->pool, ctx->trajectories, rk4_mt_worker, be);
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const rk4_bench_push_f32 push_f32 = {
            .count = (uint32_t)ctx->trajectories,
            .system_id = (uint32_t)ctx->system,
            .steps = ctx->steps,
            .pad = 0U,
            .dt = (float)ctx->dt,
            .p0 = (float)ctx->params[0],
            .p1 = (float)ctx->params[1],
            .p2 = (float)ctx->params[2],
            .p3 = (float)ctx->params[3],
            .pad2 = 0.0f,
        };
        const rk4_bench_push_f64 push_f64 = {
            .count = (uint32_t)ctx->trajectories,
            .system_id = (uint32_t)ctx->system,
            .steps = ctx->steps,
            .pad = 0U,
            .dt = ctx->dt,
            .p0 = ctx->params[0],
            .p1 = ctx->params[1],
            .p2 = ctx->params[2],
            .p3 = ctx->params[3],
            .pad2 = 0.0,
        };
        const void *push = ctx->fp64 ? (const void *)&push_f64 : (const void *)&push_f32;
        const uint32_t push_size = ctx->fp64 ? (uint32_t)sizeof(push_f64)
                                             : (uint32_t)sizeof(push_f32);
        bool ok = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *buffers[2] = {be->vk_in, be->vk_out};
            const raw_vk_dispatch_step step = {
                .pipeline = be->vk_pipe,
                .buffers = buffers,
                .buffer_count = 2U,
                .push_constants = push,
                .push_constant_size = push_size,
                .workgroups = {be->wg_x, be->wg_y, 1U},
            };
            ok = raw_vk_upload(be->vk, be->vk_in, ctx->initial, ctx->total_bytes,
                               &timing->upload_s) &&
                 raw_vk_execute_steps(be->vk, &step, 1U,
                                      &timing->compute_host_s, &timing->compute_device_s) &&
                 raw_vk_readback(be->vk, be->vk_out, be->output, ctx->total_bytes,
                                 &timing->readback_s);
            timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        } else {
            sulfur_buffer *buffers[2] = {be->sc_in, be->sc_out};
            const uint64_t sizes[2] = {ctx->total_bytes, ctx->total_bytes};
            const sulfur_bench_step step = {
                .pipe = &be->sc_pipe,
                .buffers = buffers,
                .sizes = sizes,
                .buffer_count = 2U,
                .push_constants = push,
                .push_constant_size = push_size,
                .workgroups = {be->wg_x, be->wg_y, 1U},
            };
            ok = sulfur_bench_upload(be->sc, be->sc_in, ctx->initial, ctx->total_bytes,
                                     &timing->upload_s) &&
                 sulfur_bench_execute_steps(&step, 1U,
                                            &timing->compute_host_s,
                                            &timing->compute_device_s,
                                            &timing->has_device_time) &&
                 sulfur_bench_readback(be->sc, be->sc_out, be->output, ctx->total_bytes,
                                       &timing->readback_s);
        }
        if (!ok) {
            snprintf(err, err_size, "RK4 GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }

    sulfur_status st = SULFUR_STATUS_SUCCESS;
    if (ctx->fp64) {
        const sulfur_ode_paramsd pd = {{
            ctx->params[0], ctx->params[1], ctx->params[2], ctx->params[3],
        }};
        st = sulfur_ode_rk4_f64(be->math, ctx->system, ctx->initial, &pd, be->output,
                                ctx->trajectories, ctx->dt, ctx->steps);
    } else {
        const sulfur_ode_paramsf pf = {{
            (float)ctx->params[0], (float)ctx->params[1],
            (float)ctx->params[2], (float)ctx->params[3],
        }};
        st = sulfur_ode_rk4_f32(be->math, ctx->system, ctx->initial, &pf, be->output,
                                ctx->trajectories, (float)ctx->dt, ctx->steps);
    }
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (st != SULFUR_STATUS_SUCCESS) {
        snprintf(err, err_size, "Sulfur RK4: %s", sulfur_status_string(st));
        return false;
    }
    bench_apply_sulfur_diag(be->math, timing);
    return true;
}

static bool rk4_ensure_reference(rk4_bench_ctx *ctx)
{
    if (ctx->ref_out != NULL) {
        return true;
    }
    ctx->ref_out = malloc((size_t)ctx->total_bytes);
    if (ctx->ref_out == NULL) {
        return false;
    }
    rk4_bench_cpu_slice(ctx, ctx->ref_out, 0U, ctx->trajectories);
    return true;
}

static void rk4_verify(void *raw_ctx, bench_backend_id kind, void *raw_be,
                       bench_verify_info *result)
{
    (void)kind;
    rk4_bench_ctx *ctx = raw_ctx;
    const rk4_bench_be *be = raw_be;
    if (!rk4_ensure_reference(ctx)) {
        result->passed = false;
        snprintf(result->summary, sizeof(result->summary), "reference allocation failed");
        return;
    }

    bool all_finite = true;
    double max_abs = 0.0;
    double max_rel = 0.0;

    if (ctx->fp64) {
        const sulfur_ode_stated *out = be->output;
        const sulfur_ode_stated *ref = ctx->ref_out;
        for (uint64_t i = 0U; i < ctx->trajectories; ++i) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                const double a = out[i].y[c];
                const double r = ref[i].y[c];
                if (!isfinite(a)) {
                    all_finite = false;
                    continue;
                }
                const double ae = fabs(a - r);
                const double re = ae / fmax(fabs(r), 1.0);
                if (ae > max_abs) {
                    max_abs = ae;
                }
                if (re > max_rel) {
                    max_rel = re;
                }
            }
        }
    } else {
        const sulfur_ode_statef *out = be->output;
        const sulfur_ode_statef *ref = ctx->ref_out;
        for (uint64_t i = 0U; i < ctx->trajectories; ++i) {
            for (uint32_t c = 0U; c < 4U; ++c) {
                const float a = out[i].y[c];
                const float r = ref[i].y[c];
                if (!isfinite(a)) {
                    all_finite = false;
                    continue;
                }
                const double ae = fabs((double)a - (double)r);
                const double re = ae / fmax(fabs((double)r), 1.0);
                if (ae > max_abs) {
                    max_abs = ae;
                }
                if (re > max_rel) {
                    max_rel = re;
                }
            }
        }
    }

    const double tol = ctx->fp64 ? 1.0e-11 : 1.0e-4;
    result->passed = all_finite && max_rel <= tol;
    result->max_abs_err = max_abs;
    result->max_rel_err = max_rel;
    snprintf(result->summary, sizeof(result->summary),
             "trajectories=%llu max_abs=%.3e max_rel=%.3e",
             (unsigned long long)ctx->trajectories, max_abs, max_rel);
}

static void rk4_destroy(void *raw_ctx)
{
    rk4_bench_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->initial);
    free(ctx->ref_out);
    free(ctx);
}

const bench_descriptor *bench_runge_kutta_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "runge-kutta",
        .title = "4th-Order Runge-Kutta ODE Ensemble",
        .discipline = "Numerical Mathematics",
        .size_summary = "small=1K, medium=10K, large=100K, extreme=1M",
        .prepare = rk4_prepare,
        .init_backend = rk4_init_backend,
        .run_once = rk4_run_once,
        .verify = rk4_verify,
        .cleanup_backend = rk4_cleanup_backend,
        .destroy = rk4_destroy,
    };
    return &descriptor;
}
