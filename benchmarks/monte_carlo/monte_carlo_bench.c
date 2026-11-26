#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "benchmarks/monte_carlo/random_walk_fp32.inc"
#include "benchmarks/monte_carlo/random_walk_fp64.inc"

#define BENCH_MC_WORKGROUPS 1024U

typedef struct mc_push {
    uint32_t count, steps, seed_lo, seed_hi, workgroups, pad0, pad1, pad2;
} mc_push;

typedef struct mc_partial_acc {
    double sum_r;
    double sum_r2;
    double max_r;
} mc_partial_acc;

typedef struct mc_ctx {
    bench_config cfg;
    uint64_t trials;
    uint32_t steps;
    uint64_t seed;
    bool fp64;
    uint32_t workgroups;
    uint64_t partial_bytes;
    bool has_ref;
    sulfur_random_walk_stats ref;
} mc_ctx;

typedef struct mc_be {
    sulfur_random_walk_stats stats;
    void *partials;
    mc_partial_acc *thread_acc;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} mc_be;

static uint32_t mc_hash(uint32_t s0, uint32_t s1, uint64_t trial, uint32_t step)
{
    uint32_t x = (uint32_t)(trial & 0xFFFFFFFFULL) ^ (step * 0x9E3779B9U) ^ s0;
    uint32_t y = (uint32_t)(trial >> 32U) ^ (step * 0x85EBCA6BU) ^ s1;
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= y;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

static void mc_unit_dir_f64(uint32_t h, double *dx, double *dy)
{
    const uint32_t q = h >> 30U;
    const double u = ((double)(h & 0x3FFFFFFFU) + 0.5) * 1.46291807926715968105e-9 -
                     0.78539816339744830962;
    const double u2 = u * u;
    const double s = u * (1.0 + u2 * (-1.0 / 6.0 + u2 * (1.0 / 120.0 +
        u2 * (-1.0 / 5040.0 + u2 * (1.0 / 362880.0 +
        u2 * (-1.0 / 39916800.0 + u2 * (1.0 / 6227020800.0 -
        u2 * (1.0 / 1307674368000.0))))))));
    const double c = 1.0 + u2 * (-0.5 + u2 * (1.0 / 24.0 +
        u2 * (-1.0 / 720.0 + u2 * (1.0 / 40320.0 +
        u2 * (-1.0 / 3628800.0 + u2 * (1.0 / 479001600.0 -
        u2 * (1.0 / 87178291200.0)))))));
    if (q == 0U) { *dx = c; *dy = s; }
    else if (q == 1U) { *dx = -s; *dy = c; }
    else if (q == 2U) { *dx = -c; *dy = -s; }
    else { *dx = s; *dy = -c; }
}

static void mc_unit_dir_f32(uint32_t h, float *dx, float *dy)
{
    const uint32_t q = h >> 30U;
    const float u = ((float)(h & 0x3FFFFFFFU) + 0.5f) * 1.4629180792671597e-9f -
                    0.7853981633974483f;
    const float u2 = u * u;
    const float s = u * (1.0f + u2 * (-1.0f / 6.0f + u2 * (1.0f / 120.0f - u2 * (1.0f / 5040.0f))));
    const float c = 1.0f + u2 * (-0.5f + u2 * (1.0f / 24.0f - u2 * (1.0f / 720.0f)));
    if (q == 0U) { *dx = c; *dy = s; }
    else if (q == 1U) { *dx = -s; *dy = c; }
    else if (q == 2U) { *dx = -c; *dy = -s; }
    else { *dx = s; *dy = -c; }
}

static mc_partial_acc mc_run_slice(const mc_ctx *ctx, uint64_t begin, uint64_t end)
{
    const uint32_t s0 = (uint32_t)(ctx->seed & 0xFFFFFFFFULL);
    const uint32_t s1 = (uint32_t)(ctx->seed >> 32U);
    double sum_r = 0.0, comp_r = 0.0;
    double sum_r2 = 0.0, comp_r2 = 0.0;
    double max_r = 0.0;

    for (uint64_t t = begin; t < end; ++t) {
        double r = 0.0, r2 = 0.0;
        if (ctx->fp64) {
            double px = 0.0, py = 0.0;
            for (uint32_t step = 0U; step < ctx->steps; ++step) {
                double dx, dy;
                mc_unit_dir_f64(mc_hash(s0, s1, t, step), &dx, &dy);
                px += dx; py += dy;
            }
            r2 = px * px + py * py;
            r = sqrt(r2);
        } else {
            float px = 0.0f, py = 0.0f;
            for (uint32_t step = 0U; step < ctx->steps; ++step) {
                float dx, dy;
                mc_unit_dir_f32(mc_hash(s0, s1, t, step), &dx, &dy);
                px += dx; py += dy;
            }
            const float rf2 = px * px + py * py;
            r2 = (double)rf2;
            r = (double)sqrtf(rf2);
        }
        const double tr = sum_r + r;
        comp_r += fabs(sum_r) >= fabs(r) ? (sum_r - tr) + r : (r - tr) + sum_r;
        sum_r = tr;
        const double tr2 = sum_r2 + r2;
        comp_r2 += fabs(sum_r2) >= fabs(r2) ? (sum_r2 - tr2) + r2 : (r2 - tr2) + sum_r2;
        sum_r2 = tr2;
        if (r > max_r) max_r = r;
    }
    return (mc_partial_acc){sum_r + comp_r, sum_r2 + comp_r2, max_r};
}

typedef struct mc_mt_arg {
    const mc_ctx *ctx;
    mc_partial_acc *acc;
} mc_mt_arg;

static void mc_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    const mc_mt_arg *arg = raw;
    arg->acc[worker_idx] = mc_run_slice(arg->ctx, begin, end);
}

static sulfur_random_walk_stats finalize_mc_acc(const mc_partial_acc *acc, uint32_t n,
                                                uint64_t trials)
{
    double sr = 0.0, cr = 0.0, sr2 = 0.0, cr2 = 0.0, mr = 0.0;
    for (uint32_t i = 0U; i < n; ++i) {
        const double tr = sr + acc[i].sum_r;
        cr += fabs(sr) >= fabs(acc[i].sum_r) ? (sr - tr) + acc[i].sum_r : (acc[i].sum_r - tr) + sr;
        sr = tr;
        const double tr2 = sr2 + acc[i].sum_r2;
        cr2 += fabs(sr2) >= fabs(acc[i].sum_r2) ? (sr2 - tr2) + acc[i].sum_r2 : (acc[i].sum_r2 - tr2) + sr2;
        sr2 = tr2;
        if (acc[i].max_r > mr) mr = acc[i].max_r;
    }
    const double mean_r = (sr + cr) / (double)trials;
    const double mean_r2 = (sr2 + cr2) / (double)trials;
    return (sulfur_random_walk_stats){
        .mean_displacement = mean_r,
        .mean_squared_displacement = mean_r2,
        .variance = fmax(0.0, mean_r2 - mean_r * mean_r),
        .max_displacement = mr,
    };
}

static sulfur_random_walk_stats reduce_gpu_mc(const mc_ctx *ctx, const void *partials)
{
    double sr = 0.0, cr = 0.0, sr2 = 0.0, cr2 = 0.0, mr = 0.0;
    for (uint32_t i = 0U; i < ctx->workgroups; ++i) {
        double r, r2, m;
        if (ctx->fp64) {
            const double *v = (const double *)partials + (size_t)i * 4U;
            r = v[0]; r2 = v[1]; m = v[2];
        } else {
            const float *v = (const float *)partials + (size_t)i * 4U;
            r = (double)v[0]; r2 = (double)v[1]; m = (double)v[2];
        }
        const double tr = sr + r;
        cr += fabs(sr) >= fabs(r) ? (sr - tr) + r : (r - tr) + sr;
        sr = tr;
        const double tr2 = sr2 + r2;
        cr2 += fabs(sr2) >= fabs(r2) ? (sr2 - tr2) + r2 : (r2 - tr2) + sr2;
        sr2 = tr2;
        if (m > mr) mr = m;
    }
    const double mean_r = (sr + cr) / (double)ctx->trials;
    const double mean_r2 = (sr2 + cr2) / (double)ctx->trials;
    return (sulfur_random_walk_stats){
        .mean_displacement = mean_r,
        .mean_squared_displacement = mean_r2,
        .variance = fmax(0.0, mean_r2 - mean_r * mean_r),
        .max_displacement = mr,
    };
}

static bool mc_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                       char *err, size_t err_size)
{
    static const uint64_t presets[4] = {10000ULL, 100000ULL, 1000000ULL, 10000000ULL};
    const uint64_t trials = cfg->mc_trials != 0U ? cfg->mc_trials : presets[cfg->size];
    const uint32_t steps = cfg->mc_steps != 0U ? cfg->mc_steps : 1024U;
    if (trials == 0U || steps == 0U) {
        snprintf(err, err_size, "trials and steps must be > 0");
        return false;
    }
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    mc_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) return false;
    ctx->cfg = *cfg;
    ctx->trials = trials;
    ctx->steps = steps;
    ctx->seed = cfg->seed;
    ctx->fp64 = fp64;
    const uint64_t groups = (trials - 1U) / 256U + 1U;
    ctx->workgroups = groups > BENCH_MC_WORKGROUPS ? BENCH_MC_WORKGROUPS : (uint32_t)groups;
    ctx->partial_bytes = (uint64_t)ctx->workgroups * 4U * (fp64 ? sizeof(double) : sizeof(float));

    if ((double)trials * (double)steps <= 2.0e8) {
        bench_thread_pool *pool = bench_pool_create(cfg->threads);
        mc_partial_acc *acc = calloc(cfg->threads, sizeof(*acc));
        if (pool != NULL && acc != NULL) {
            mc_mt_arg arg = {ctx, acc};
            bench_pool_parallel_for(pool, trials, mc_mt_worker, &arg);
            ctx->ref = finalize_mc_acc(acc, cfg->threads, trials);
            ctx->has_ref = true;
        }
        free(acc);
        bench_pool_destroy(pool);
    }

    snprintf(info->description, sizeof(info->description),
             "%llu 2D random-walk trials x %u steps (counter PRNG)",
             (unsigned long long)trials, steps);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)trials * (double)steps * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GSteps/s");
    info->secondary_work = (double)trials * 1.0e-6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MTrials/s");
    info->input_host_bytes = 0U;
    info->output_host_bytes = sizeof(sulfur_random_walk_stats);
    *bench_ctx = ctx;
    return true;
}

static void mc_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx; (void)backend;
    mc_be *be = raw_be;
    if (be == NULL) return;
    free(be->partials); free(be->thread_acc);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool mc_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                            bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const mc_ctx *ctx = raw_ctx;
    mc_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) return false;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        be->thread_acc = calloc(ctx->cfg.threads, sizeof(*be->thread_acc));
        if (be->pool == NULL || be->thread_acc == NULL) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool setup failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->trials > UINT32_MAX) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "trials exceed 32-bit shader counter");
            return false;
        }
        be->partials = malloc((size_t)ctx->partial_bytes);
        raw_vk_device_info vinfo;
        if (be->partials == NULL ||
            !raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            mc_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_random_walk_fp64_spirv
                                    : (const void *)bench_random_walk_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_random_walk_fp64_spirv)
                                        : sizeof(bench_random_walk_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->partial_bytes, true, &be->vk_out) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 1U, sizeof(mc_push), &be->vk_pipe)) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->partial_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->trials > UINT32_MAX) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "trials exceed 32-bit shader counter");
            return false;
        }
        be->partials = malloc((size_t)ctx->partial_bytes);
        sulfur_device_info sinfo;
        if (be->partials == NULL ||
            !sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            mc_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const sulfur_compute_binding_desc descs[1] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {256U, 1U, 1U};
        const uint32_t smem = (uint32_t)(3U * 256U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_random_walk_fp64_spirv
                                    : (const void *)bench_random_walk_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_random_walk_fp64_spirv)
                                        : sizeof(bench_random_walk_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->partial_bytes, &be->sc_out) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 1U, sizeof(mc_push),
                                          local, smem, ctx->fp64, &be->sc_pipe)) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->partial_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            mc_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool mc_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_run_timing *timing, char *err, size_t err_size)
{
    const mc_ctx *ctx = raw_ctx;
    mc_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        const mc_partial_acc acc = mc_run_slice(ctx, 0U, ctx->trials);
        be->stats = finalize_mc_acc(&acc, 1U, ctx->trials);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const uint32_t nt = bench_pool_size(be->pool);
        for (uint32_t i = 0U; i < nt; ++i) be->thread_acc[i] = (mc_partial_acc){0};
        mc_mt_arg arg = {ctx, be->thread_acc};
        bench_pool_parallel_for(be->pool, ctx->trials, mc_mt_worker, &arg);
        be->stats = finalize_mc_acc(be->thread_acc, nt, ctx->trials);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        const mc_push push = {
            (uint32_t)ctx->trials, ctx->steps,
            (uint32_t)(ctx->seed & 0xFFFFFFFFULL), (uint32_t)(ctx->seed >> 32U),
            ctx->workgroups, 0U, 0U, 0U,
        };
        raw_vk_buffer *bufs[1] = {be->vk_out};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe, .buffers = bufs, .buffer_count = 1U,
            .push_constants = &push, .push_constant_size = sizeof(push),
            .workgroups = {ctx->workgroups, 1U, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_out, be->partials, ctx->partial_bytes,
                             &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        be->stats = reduce_gpu_mc(ctx, be->partials);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const mc_push push = {
            (uint32_t)ctx->trials, ctx->steps,
            (uint32_t)(ctx->seed & 0xFFFFFFFFULL), (uint32_t)(ctx->seed >> 32U),
            ctx->workgroups, 0U, 0U, 0U,
        };
        sulfur_buffer *bufs[1] = {be->sc_out};
        const uint64_t sizes[1] = {ctx->partial_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe, .buffers = bufs, .sizes = sizes, .buffer_count = 1U,
            .push_constants = &push, .push_constant_size = sizeof(push),
            .workgroups = {ctx->workgroups, 1U, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_out, be->partials, ctx->partial_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        be->stats = reduce_gpu_mc(ctx, be->partials);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_random_walk_2d_f64(be->math_ctx, ctx->trials, ctx->steps, ctx->seed, &be->stats)
            : sulfur_random_walk_2d_f32(be->math_ctx, ctx->trials, ctx->steps, ctx->seed, &be->stats);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_random_walk_2d: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void mc_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                      bench_verify_info *out)
{
    (void)backend;
    const mc_ctx *ctx = raw_ctx;
    const mc_be *be = raw_be;
    const sulfur_random_walk_stats *s = &be->stats;
    bool ok = isfinite(s->mean_displacement) && isfinite(s->mean_squared_displacement) &&
              isfinite(s->variance) && isfinite(s->max_displacement) &&
              s->mean_displacement > 0.0 && s->variance >= 0.0;
    double err = 0.0;
    if (ctx->has_ref) {
        const double tol = ctx->fp64 ? 1.0e-8 : 1.0e-3;
        const double e1 = fabs(s->mean_displacement - ctx->ref.mean_displacement) /
                          fmax(1.0, ctx->ref.mean_displacement);
        const double e2 = fabs(s->mean_squared_displacement - ctx->ref.mean_squared_displacement) /
                          fmax(1.0, ctx->ref.mean_squared_displacement);
        const double e3 = fabs(s->max_displacement - ctx->ref.max_displacement) /
                          fmax(1.0, ctx->ref.max_displacement);
        err = fmax(e1, fmax(e2, e3));
        if (err > tol) ok = false;
    } else {
        /* Analytical E[r^2] = steps; allow 6 sigma Monte Carlo margin */
        const double rel_msd = fabs(s->mean_squared_displacement - (double)ctx->steps) /
                               (double)ctx->steps;
        err = rel_msd;
        if (rel_msd > 0.05) ok = false;
    }
    out->passed = ok;
    out->max_rel_err = err;
    snprintf(out->summary, sizeof(out->summary), "mean=%.3f msd=%.2f max=%.2f rel_err=%.2e",
             s->mean_displacement, s->mean_squared_displacement, s->max_displacement, err);
}

static void mc_destroy(void *raw_ctx)
{
    free(raw_ctx);
}

const bench_descriptor *bench_monte_carlo_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "monte-carlo",
        .title = "Monte Carlo 2D Random Walk Ensemble",
        .discipline = "Stochastic Simulation",
        .size_summary = "small=10k, medium=100k, large=1M, extreme=10M trials (1024 steps)",
        .prepare = mc_prepare,
        .init_backend = mc_init_backend,
        .run_once = mc_run_once,
        .verify = mc_verify,
        .cleanup_backend = mc_cleanup_backend,
        .destroy = mc_destroy,
    };
    return &desc;
}
