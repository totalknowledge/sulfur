#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/matrix/chol_ops_fp32.inc"
#include "benchmarks/matrix/chol_ops_fp64.inc"

#define CHOL_BENCH_CPU_BLOCK 64U
#define CHOL_BENCH_GPU_BLOCK 32U

typedef struct chol_bench_push {
    uint32_t n;
    uint32_t k0;
    uint32_t bs;
    uint32_t mode;
} chol_bench_push;

typedef struct chol_ctx {
    bench_config cfg;
    uint64_t n;
    bool fp64;
    void *a;
    uint64_t a_bytes;
    double norm_a_inf;
    void *ref_l;
} chol_ctx;

typedef struct chol_be {
    void *l;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_a;
    raw_vk_buffer *vk_status;
    raw_vk_pipeline *vk_pipe;
    raw_vk_dispatch_step *vk_steps;
    raw_vk_buffer *vk_bufs[2];
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_a;
    sulfur_buffer *sc_status;
    sulfur_bench_pipeline sc_pipe;
    sulfur_bench_step *sc_steps;
    sulfur_buffer *sc_bufs[2];
    uint64_t sc_sizes[2];
    chol_bench_push *pushes;
    uint32_t step_count;
    sulfur_math_context *math_ctx;
} chol_be;

typedef struct chol_mt_arg {
    void *l;
    uint64_t n;
    uint64_t k0;
    uint64_t bs;
    bool fp64;
} chol_mt_arg;

static void chol_trsm_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const chol_mt_arg *arg = raw;
    const uint64_t n = arg->n;
    const uint64_t k0 = arg->k0;
    const uint64_t bs = arg->bs;
    const uint64_t k_end = k0 + bs;
    if (arg->fp64) {
        double *l = arg->l;
        for (uint64_t off = begin; off < end; ++off) {
            const uint64_t r = k_end + off;
            double *row_r = &l[r * n + k0];
            for (uint64_t c = 0U; c < bs; ++c) {
                const double *row_c = &l[(k0 + c) * n + k0];
                double sum = row_r[c];
                for (uint64_t p = 0U; p < c; ++p) {
                    sum -= row_r[p] * row_c[p];
                }
                row_r[c] = sum / row_c[c];
            }
        }
    } else {
        float *l = arg->l;
        for (uint64_t off = begin; off < end; ++off) {
            const uint64_t r = k_end + off;
            float *row_r = &l[r * n + k0];
            for (uint64_t c = 0U; c < bs; ++c) {
                const float *row_c = &l[(k0 + c) * n + k0];
                float sum = row_r[c];
                for (uint64_t p = 0U; p < c; ++p) {
                    sum -= row_r[p] * row_c[p];
                }
                row_r[c] = sum / row_c[c];
            }
        }
    }
}

static void chol_syrk_row_f32(float *l, uint64_t n, uint64_t k0, uint64_t bs, uint64_t k_end,
                              uint64_t r)
{
    const float *lr = &l[r * n + k0];
    float *ar = &l[r * n];
    for (uint64_t c = k_end; c <= r; ++c) {
        const float *lc = &l[c * n + k0];
        float sum = 0.0f;
        for (uint64_t p = 0U; p < bs; ++p) {
            sum += lr[p] * lc[p];
        }
        ar[c] -= sum;
    }
}

static void chol_syrk_row_f64(double *l, uint64_t n, uint64_t k0, uint64_t bs, uint64_t k_end,
                              uint64_t r)
{
    const double *lr = &l[r * n + k0];
    double *ar = &l[r * n];
    for (uint64_t c = k_end; c <= r; ++c) {
        const double *lc = &l[c * n + k0];
        double sum = 0.0;
        for (uint64_t p = 0U; p < bs; ++p) {
            sum += lr[p] * lc[p];
        }
        ar[c] -= sum;
    }
}

static void chol_syrk_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const chol_mt_arg *arg = raw;
    const uint64_t n = arg->n;
    const uint64_t k0 = arg->k0;
    const uint64_t bs = arg->bs;
    const uint64_t k_end = k0 + bs;
    if (arg->fp64) {
        double *l = arg->l;
        for (uint64_t idx = begin; idx < end; ++idx) {
            const uint64_t r0 = k_end + idx;
            const uint64_t r1 = n - 1U - idx;
            chol_syrk_row_f64(l, n, k0, bs, k_end, r0);
            if (r1 > r0) {
                chol_syrk_row_f64(l, n, k0, bs, k_end, r1);
            }
        }
    } else {
        float *l = arg->l;
        for (uint64_t idx = begin; idx < end; ++idx) {
            const uint64_t r0 = k_end + idx;
            const uint64_t r1 = n - 1U - idx;
            chol_syrk_row_f32(l, n, k0, bs, k_end, r0);
            if (r1 > r0) {
                chol_syrk_row_f32(l, n, k0, bs, k_end, r1);
            }
        }
    }
}

static bool chol_cpu_factor_f32(const float *a, float *l, uint64_t n, bench_thread_pool *pool)
{
    for (uint64_t r = 0U; r < n; ++r) {
        memcpy(&l[r * n], &a[r * n], (size_t)((r + 1U) * sizeof(float)));
        if (r + 1U < n) {
            memset(&l[r * n + r + 1U], 0, (size_t)((n - 1U - r) * sizeof(float)));
        }
    }
    for (uint64_t k0 = 0U; k0 < n; k0 += CHOL_BENCH_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < CHOL_BENCH_CPU_BLOCK ? (n - k0) : CHOL_BENCH_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t kj = k0 + j;
            const float diag = l[kj * n + kj];
            if (!isfinite(diag) || !(diag > 0.0f)) {
                return false;
            }
            const float d = sqrtf(diag);
            l[kj * n + kj] = d;
            const float inv_d = 1.0f / d;
            for (uint64_t r = j + 1U; r < bs; ++r) {
                l[(k0 + r) * n + kj] *= inv_d;
            }
            for (uint64_t r = j + 1U; r < bs; ++r) {
                float *row_r = &l[(k0 + r) * n];
                const float lrj = row_r[kj];
                for (uint64_t c = j + 1U; c <= r; ++c) {
                    row_r[k0 + c] -= lrj * l[(k0 + c) * n + kj];
                }
            }
        }

        if (k_end < n) {
            const uint64_t rem = n - k_end;
            if (pool != NULL && rem >= 64U) {
                chol_mt_arg arg = {.l = l, .n = n, .k0 = k0, .bs = bs, .fp64 = false};
                bench_pool_parallel_for(pool, rem, chol_trsm_mt_worker, &arg);
                const uint64_t pairs = (rem + 1U) / 2U;
                bench_pool_parallel_for(pool, pairs, chol_syrk_mt_worker, &arg);
            } else {
                for (uint64_t r = k_end; r < n; ++r) {
                    float *row_r = &l[r * n + k0];
                    for (uint64_t c = 0U; c < bs; ++c) {
                        const float *row_c = &l[(k0 + c) * n + k0];
                        float sum = row_r[c];
                        for (uint64_t p = 0U; p < c; ++p) {
                            sum -= row_r[p] * row_c[p];
                        }
                        row_r[c] = sum / row_c[c];
                    }
                }
                for (uint64_t r = k_end; r < n; ++r) {
                    chol_syrk_row_f32(l, n, k0, bs, k_end, r);
                }
            }
        }
    }
    return true;
}

static bool chol_cpu_factor_f64(const double *a, double *l, uint64_t n, bench_thread_pool *pool)
{
    for (uint64_t r = 0U; r < n; ++r) {
        memcpy(&l[r * n], &a[r * n], (size_t)((r + 1U) * sizeof(double)));
        if (r + 1U < n) {
            memset(&l[r * n + r + 1U], 0, (size_t)((n - 1U - r) * sizeof(double)));
        }
    }
    for (uint64_t k0 = 0U; k0 < n; k0 += CHOL_BENCH_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < CHOL_BENCH_CPU_BLOCK ? (n - k0) : CHOL_BENCH_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t kj = k0 + j;
            const double diag = l[kj * n + kj];
            if (!isfinite(diag) || !(diag > 0.0)) {
                return false;
            }
            const double d = sqrt(diag);
            l[kj * n + kj] = d;
            const double inv_d = 1.0 / d;
            for (uint64_t r = j + 1U; r < bs; ++r) {
                l[(k0 + r) * n + kj] *= inv_d;
            }
            for (uint64_t r = j + 1U; r < bs; ++r) {
                double *row_r = &l[(k0 + r) * n];
                const double lrj = row_r[kj];
                for (uint64_t c = j + 1U; c <= r; ++c) {
                    row_r[k0 + c] -= lrj * l[(k0 + c) * n + kj];
                }
            }
        }

        if (k_end < n) {
            const uint64_t rem = n - k_end;
            if (pool != NULL && rem >= 64U) {
                chol_mt_arg arg = {.l = l, .n = n, .k0 = k0, .bs = bs, .fp64 = true};
                bench_pool_parallel_for(pool, rem, chol_trsm_mt_worker, &arg);
                const uint64_t pairs = (rem + 1U) / 2U;
                bench_pool_parallel_for(pool, pairs, chol_syrk_mt_worker, &arg);
            } else {
                for (uint64_t r = k_end; r < n; ++r) {
                    double *row_r = &l[r * n + k0];
                    for (uint64_t c = 0U; c < bs; ++c) {
                        const double *row_c = &l[(k0 + c) * n + k0];
                        double sum = row_r[c];
                        for (uint64_t p = 0U; p < c; ++p) {
                            sum -= row_r[p] * row_c[p];
                        }
                        row_r[c] = sum / row_c[c];
                    }
                }
                for (uint64_t r = k_end; r < n; ++r) {
                    chol_syrk_row_f64(l, n, k0, bs, k_end, r);
                }
            }
        }
    }
    return true;
}

static uint32_t chol_build_pushes(uint32_t n, chol_bench_push *pushes, uint32_t (*workgroups)[3])
{
    uint32_t sc = 0U;
    for (uint32_t k0 = 0U; k0 < n; k0 += CHOL_BENCH_GPU_BLOCK) {
        const uint32_t bs = (n - k0) < CHOL_BENCH_GPU_BLOCK ? (n - k0) : CHOL_BENCH_GPU_BLOCK;
        const uint32_t rem = n - (k0 + bs);

        pushes[sc] = (chol_bench_push){.n = n, .k0 = k0, .bs = bs, .mode = 0U};
        workgroups[sc][0] = 1U;
        workgroups[sc][1] = 1U;
        workgroups[sc][2] = 1U;
        ++sc;

        if (rem > 0U) {
            pushes[sc] = (chol_bench_push){.n = n, .k0 = k0, .bs = bs, .mode = 1U};
            workgroups[sc][0] = (rem - 1U) / 16U + 1U;
            workgroups[sc][1] = 1U;
            workgroups[sc][2] = 1U;
            ++sc;

            const uint32_t tiles = (rem - 1U) / 32U + 1U;
            pushes[sc] = (chol_bench_push){.n = n, .k0 = k0, .bs = bs, .mode = 2U};
            workgroups[sc][0] = tiles;
            workgroups[sc][1] = tiles;
            workgroups[sc][2] = 1U;
            ++sc;
        }
    }
    return sc;
}

static bool chol_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                         char *err, size_t err_size)
{
    static const uint64_t presets[4] = {128U, 512U, 1024U, 4096U};
    const uint64_t n = cfg->mat_n != 0U ? cfg->mat_n
                     : (cfg->mat_m != 0U ? cfg->mat_m : presets[cfg->size]);
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);

    uint64_t nn = 0U, ab = 0U;
    if (n == 0U || !bench_mul_u64(n, n, &nn) || !bench_mul_u64(nn, elem, &ab) || ab > SIZE_MAX) {
        snprintf(err, err_size, "cholesky dimensions overflow memory size");
        return false;
    }

    chol_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->n = n;
    ctx->fp64 = fp64;
    ctx->a_bytes = ab;
    ctx->a = malloc((size_t)ab);
    double *row_sums = calloc((size_t)n, sizeof(*row_sums));
    if (ctx->a == NULL || row_sums == NULL) {
        free(row_sums);
        free(ctx->a);
        free(ctx);
        snprintf(err, err_size, "failed to allocate cholesky input matrix");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xC401E5CE12345678ULL;
    const double off_scale = 0.5 / (double)n;
    double norm_a = 0.0;

    if (fp64) {
        double *a = ctx->a;
        for (uint64_t r = 0U; r < n; ++r) {
            for (uint64_t c = 0U; c < r; ++c) {
                const double val = (bench_rand_unit(&rng) * 2.0 - 1.0) * off_scale;
                a[r * n + c] = val;
                a[c * n + r] = val;
                row_sums[r] += fabs(val);
                row_sums[c] += fabs(val);
            }
        }
        for (uint64_t r = 0U; r < n; ++r) {
            const double diag = row_sums[r] + 2.0 + 0.5 * bench_rand_unit(&rng);
            a[r * n + r] = diag;
            const double total_row = row_sums[r] + diag;
            if (total_row > norm_a) {
                norm_a = total_row;
            }
        }
    } else {
        float *a = ctx->a;
        for (uint64_t r = 0U; r < n; ++r) {
            for (uint64_t c = 0U; c < r; ++c) {
                const float val = (float)((bench_rand_unit(&rng) * 2.0 - 1.0) * off_scale);
                a[r * n + c] = val;
                a[c * n + r] = val;
                row_sums[r] += fabs((double)val);
                row_sums[c] += fabs((double)val);
            }
        }
        for (uint64_t r = 0U; r < n; ++r) {
            const float diag = (float)(row_sums[r] + 2.0 + 0.5 * bench_rand_unit(&rng));
            a[r * n + r] = diag;
            const double total_row = row_sums[r] + (double)diag;
            if (total_row > norm_a) {
                norm_a = total_row;
            }
        }
    }
    free(row_sums);
    ctx->norm_a_inf = norm_a;

    if (n <= 1024U) {
        ctx->ref_l = malloc((size_t)ab);
        if (ctx->ref_l != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            const bool ok = fp64
                ? chol_cpu_factor_f64(ctx->a, ctx->ref_l, n, pool)
                : chol_cpu_factor_f32(ctx->a, ctx->ref_l, n, pool);
            bench_pool_destroy(pool);
            if (!ok) {
                free(ctx->ref_l);
                ctx->ref_l = NULL;
            }
        }
    }

    snprintf(info->description, sizeof(info->description),
             "%llu x %llu SPD Cholesky factorization (L * L^T)",
             (unsigned long long)n, (unsigned long long)n);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             fp64 ? "FP64" : "FP32");
    const double dn = (double)n;
    info->primary_work = (dn * dn * dn / 3.0) * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GFLOP/s");
    info->secondary_work = (double)(ab * 2U) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = ab;
    info->output_host_bytes = ab;
    *bench_ctx = ctx;
    return true;
}

static void chol_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    chol_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->l);
    free(be->vk_steps);
    free(be->sc_steps);
    free(be->pushes);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_a);
        raw_vk_buffer_destroy(be->vk, be->vk_status);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_a);
        sulfur_buffer_destroy(be->sc_status);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool chol_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                              bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const chol_ctx *ctx = raw_ctx;
    chol_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "host allocation failed");
        return false;
    }
    be->l = malloc((size_t)ctx->a_bytes);
    if (be->l == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "output buffer allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->a_bytes;
    init_info->device_bytes = 0U;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        snprintf(init_info->device_label, sizeof(init_info->device_label), "CPU 1T");
    } else if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
        snprintf(init_info->device_label, sizeof(init_info->device_label),
                 "CPU %uT", ctx->cfg.threads);
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->n > UINT32_MAX) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            chol_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > vinfo.max_storage_range) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds maxStorageBufferRange");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_chol_ops_fp64_spirv
                                    : (const void *)bench_chol_ops_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_chol_ops_fp64_spirv)
                                        : sizeof(bench_chol_ops_fp32_spirv);
        const uint64_t status_bytes = sizeof(uint32_t);
        if (!raw_vk_buffer_create(be->vk, ctx->a_bytes, true, &be->vk_a) ||
            !raw_vk_buffer_create(be->vk, status_bytes, true, &be->vk_status) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 2U, sizeof(chol_bench_push), &be->vk_pipe)) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan buffer/pipeline creation failed");
            return false;
        }
        const uint32_t num_blocks = (uint32_t)((ctx->n - 1U) / CHOL_BENCH_GPU_BLOCK + 1U);
        const uint32_t max_steps = num_blocks * 3U;
        be->pushes = calloc(max_steps, sizeof(*be->pushes));
        be->vk_steps = calloc(max_steps, sizeof(*be->vk_steps));
        uint32_t (*wgs)[3] = calloc(max_steps, sizeof(*wgs));
        if (be->pushes == NULL || be->vk_steps == NULL || wgs == NULL) {
            free(wgs);
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "step schedule allocation failed");
            return false;
        }
        be->step_count = chol_build_pushes((uint32_t)ctx->n, be->pushes, wgs);
        be->vk_bufs[0] = be->vk_a;
        be->vk_bufs[1] = be->vk_status;
        for (uint32_t s = 0U; s < be->step_count; ++s) {
            be->vk_steps[s] = (raw_vk_dispatch_step){
                .pipeline = be->vk_pipe,
                .buffers = be->vk_bufs,
                .buffer_count = 2U,
                .push_constants = &be->pushes[s],
                .push_constant_size = sizeof(chol_bench_push),
                .workgroups = {wgs[s][0], wgs[s][1], wgs[s][2]},
            };
        }
        free(wgs);
        init_info->device_bytes = ctx->a_bytes + status_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", vinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->n > UINT32_MAX) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            chol_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > sinfo.limits.max_storage_buffer_range) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds max_storage_buffer_range");
            return false;
        }
        const sulfur_compute_binding_description descs[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        };
        const uint32_t local[3] = {16U, 16U, 1U};
        const uint64_t elem = ctx->fp64 ? sizeof(double) : sizeof(float);
        const uint32_t smem = (uint32_t)((32U * 33U + 16U * 33U) * elem);
        const void *spv = ctx->fp64 ? (const void *)bench_chol_ops_fp64_spirv
                                    : (const void *)bench_chol_ops_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_chol_ops_fp64_spirv)
                                        : sizeof(bench_chol_ops_fp32_spirv);
        const uint64_t status_bytes = sizeof(uint32_t);
        if (!sulfur_bench_buffer_create(be->sc, ctx->a_bytes, &be->sc_a) ||
            !sulfur_bench_buffer_create(be->sc, status_bytes, &be->sc_status) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 2U, sizeof(chol_bench_push),
                                          local, smem, ctx->fp64, &be->sc_pipe)) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        const uint32_t num_blocks = (uint32_t)((ctx->n - 1U) / CHOL_BENCH_GPU_BLOCK + 1U);
        const uint32_t max_steps = num_blocks * 3U;
        be->pushes = calloc(max_steps, sizeof(*be->pushes));
        be->sc_steps = calloc(max_steps, sizeof(*be->sc_steps));
        uint32_t (*wgs)[3] = calloc(max_steps, sizeof(*wgs));
        if (be->pushes == NULL || be->sc_steps == NULL || wgs == NULL) {
            free(wgs);
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "step schedule allocation failed");
            return false;
        }
        be->step_count = chol_build_pushes((uint32_t)ctx->n, be->pushes, wgs);
        be->sc_bufs[0] = be->sc_a;
        be->sc_bufs[1] = be->sc_status;
        be->sc_sizes[0] = ctx->a_bytes;
        be->sc_sizes[1] = status_bytes;
        for (uint32_t s = 0U; s < be->step_count; ++s) {
            be->sc_steps[s] = (sulfur_bench_step){
                .pipe = &be->sc_pipe,
                .buffers = be->sc_bufs,
                .sizes = be->sc_sizes,
                .buffer_count = 2U,
                .push_constants = &be->pushes[s],
                .push_constant_size = sizeof(chol_bench_push),
                .workgroups = {wgs[s][0], wgs[s][1], wgs[s][2]},
            };
        }
        free(wgs);
        init_info->device_bytes = ctx->a_bytes + status_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", sinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            chol_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
        snprintf(init_info->device_label, sizeof(init_info->device_label), "Sulfur Automatic");
    }

    *be_ctx = be;
    return true;
}

static bool chol_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_run_timing *timing, char *err, size_t err_size)
{
    chol_ctx *ctx = raw_ctx;
    chol_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        const bool ok = ctx->fp64
            ? chol_cpu_factor_f64(ctx->a, be->l, ctx->n, NULL)
            : chol_cpu_factor_f32(ctx->a, be->l, ctx->n, NULL);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (!ok) {
            snprintf(err, err_size, "native single Cholesky failed (non-SPD)");
            return false;
        }
        if (ctx->ref_l == NULL) {
            ctx->ref_l = malloc((size_t)ctx->a_bytes);
            if (ctx->ref_l != NULL) {
                memcpy(ctx->ref_l, be->l, (size_t)ctx->a_bytes);
            }
        }
        return true;
    }

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const bool ok = ctx->fp64
            ? chol_cpu_factor_f64(ctx->a, be->l, ctx->n, be->pool)
            : chol_cpu_factor_f32(ctx->a, be->l, ctx->n, be->pool);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (!ok) {
            snprintf(err, err_size, "native multi Cholesky failed (non-SPD)");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        const uint32_t zero_flag = 0U;
        if (!raw_vk_upload(be->vk, be->vk_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_status, &zero_flag, sizeof(zero_flag), &timing->upload_s)) {
            snprintf(err, err_size, "raw Vulkan upload failed");
            return false;
        }
        if (!raw_vk_execute_steps(be->vk, be->vk_steps, be->step_count,
                                  &timing->compute_host_s, &timing->compute_device_s)) {
            snprintf(err, err_size, "raw Vulkan dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        uint32_t flag_out = 0U;
        if (!raw_vk_readback(be->vk, be->vk_status, &flag_out, sizeof(flag_out),
                             &timing->readback_s) ||
            !raw_vk_readback(be->vk, be->vk_a, be->l, ctx->a_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "raw Vulkan readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        if (flag_out != 0U) {
            snprintf(err, err_size, "raw Vulkan Cholesky reported non-SPD matrix");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t zero_flag = 0U;
        if (!sulfur_bench_upload(be->sc, be->sc_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_status, &zero_flag, sizeof(zero_flag),
                                 &timing->upload_s)) {
            snprintf(err, err_size, "Sulfur compute upload failed");
            return false;
        }
        if (!sulfur_bench_execute_steps(be->sc_steps, be->step_count, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "Sulfur compute dispatch failed");
            return false;
        }
        uint32_t flag_out = 0U;
        if (!sulfur_bench_readback(be->sc, be->sc_status, &flag_out, sizeof(flag_out),
                                   &timing->readback_s) ||
            !sulfur_bench_readback(be->sc, be->sc_a, be->l, ctx->a_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "Sulfur compute readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        if (flag_out != 0U) {
            snprintf(err, err_size, "Sulfur compute Cholesky reported non-SPD matrix");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_math_type ty = ctx->fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32;
        const sulfur_matrix ma = {.rows = ctx->n, .cols = ctx->n, .type = ty, .data = ctx->a};
        sulfur_matrix ml = {.rows = ctx->n, .cols = ctx->n, .type = ty, .data = be->l};
        const sulfur_status st = sulfur_matrix_cholesky(be->math_ctx, &ma, &ml);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_matrix_cholesky: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void chol_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_verify_info *out)
{
    (void)backend;
    const chol_ctx *ctx = raw_ctx;
    const chol_be *be = raw_be;
    const uint64_t n = ctx->n;

    bool ok = true;
    bool upper_zero = true;
    double max_diff = 0.0;

    for (uint64_t r = 0U; r < n && ok; ++r) {
        for (uint64_t c = 0U; c < n; ++c) {
            const uint64_t idx = r * n + c;
            const double lv = ctx->fp64 ? ((const double *)be->l)[idx]
                                        : (double)((const float *)be->l)[idx];
            if (!isfinite(lv)) {
                ok = false;
                break;
            }
            if (c > r && lv != 0.0) {
                upper_zero = false;
            }
            if (ctx->ref_l != NULL) {
                const double rv = ctx->fp64 ? ((const double *)ctx->ref_l)[idx]
                                            : (double)((const float *)ctx->ref_l)[idx];
                const double d = fabs(lv - rv);
                if (d > max_diff) {
                    max_diff = d;
                }
            }
        }
    }
    if (!upper_zero) {
        ok = false;
    }

    double recon_inf = 0.0;
    if (ok) {
        const uint64_t row_step = n <= 512U ? 1U : (n / 64U);
        for (uint64_t r = 0U; r < n; r += row_step) {
            double row_err = 0.0;
            for (uint64_t c = 0U; c < n; ++c) {
                const uint64_t p_end = r < c ? r : c;
                double dot = 0.0;
                if (ctx->fp64) {
                    const double *lr = &((const double *)be->l)[r * n];
                    const double *lc = &((const double *)be->l)[c * n];
                    for (uint64_t p = 0U; p <= p_end; ++p) {
                        dot += lr[p] * lc[p];
                    }
                    row_err += fabs(dot - ((const double *)ctx->a)[r * n + c]);
                } else {
                    const float *lr = &((const float *)be->l)[r * n];
                    const float *lc = &((const float *)be->l)[c * n];
                    for (uint64_t p = 0U; p <= p_end; ++p) {
                        dot += (double)lr[p] * (double)lc[p];
                    }
                    row_err += fabs(dot - (double)((const float *)ctx->a)[r * n + c]);
                }
            }
            if (row_err > recon_inf) {
                recon_inf = row_err;
            }
        }
    }

    const double rel_recon = ctx->norm_a_inf > 0.0 ? recon_inf / ctx->norm_a_inf : recon_inf;
    const double recon_tol = ctx->fp64 ? 1.0e-11 : 1.0e-4;
    const double diff_tol = ctx->fp64 ? 1.0e-9 : 1.0e-3;
    if (!(rel_recon <= recon_tol)) {
        ok = false;
    }
    if (ctx->ref_l != NULL && !(max_diff <= diff_tol)) {
        ok = false;
    }

    out->passed = ok;
    out->max_abs_err = ctx->ref_l != NULL ? max_diff : recon_inf;
    out->max_rel_err = rel_recon;
    snprintf(out->summary, sizeof(out->summary), "rel_recon=%.2e max_diff=%.2e upper_zero=%s",
             rel_recon, max_diff, upper_zero ? "yes" : "no");
}

static void chol_destroy(void *raw_ctx)
{
    chol_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->a);
    free(ctx->ref_l);
    free(ctx);
}

const bench_descriptor *bench_cholesky_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "cholesky",
        .title = "Blocked Cholesky Factorization (A = L * L^T)",
        .discipline = "Linear Algebra",
        .size_summary = "small=128, medium=512, large=1024, extreme=4096",
        .prepare = chol_prepare,
        .init_backend = chol_init_backend,
        .run_once = chol_run_once,
        .verify = chol_verify,
        .cleanup_backend = chol_cleanup_backend,
        .destroy = chol_destroy,
    };
    return &desc;
}
