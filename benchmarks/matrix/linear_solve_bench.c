#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/matrix/lu_ops_fp32.inc"
#include "benchmarks/matrix/lu_ops_fp64.inc"

#define LS_CPU_BLOCK 64U
#define LS_GPU_BLOCK 32U

typedef struct ls_push {
    uint32_t n;
    uint32_t nrhs;
    uint32_t k0;
    uint32_t bs;
    uint32_t mode;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} ls_push;

typedef struct ls_ctx {
    bench_config cfg;
    uint64_t n;
    uint64_t nrhs;
    bool fp64;
    void *a;
    void *b;
    uint64_t a_bytes;
    uint64_t b_bytes;
    uint64_t piv_bytes;
    double norm_a_inf;
    double norm_b_inf;
    void *ref_x;
} ls_ctx;

typedef struct ls_be {
    void *x;
    void *lu_scratch;
    uint32_t *piv_scratch;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_a;
    raw_vk_buffer *vk_x;
    raw_vk_buffer *vk_piv;
    raw_vk_buffer *vk_status;
    raw_vk_pipeline *vk_pipe;
    raw_vk_dispatch_step *vk_steps;
    raw_vk_buffer *vk_bufs[4];
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_a;
    sulfur_buffer *sc_x;
    sulfur_buffer *sc_piv;
    sulfur_buffer *sc_status;
    sulfur_bench_pipeline sc_pipe;
    sulfur_bench_step *sc_steps;
    sulfur_buffer *sc_bufs[4];
    uint64_t sc_sizes[4];
    ls_push *pushes;
    uint32_t step_count;
    sulfur_math_context *math_ctx;
} ls_be;

typedef struct ls_gemm_mt_arg {
    void *lu;
    uint64_t n;
    uint64_t k0;
    uint64_t bs;
    bool fp64;
} ls_gemm_mt_arg;

static void ls_gemm_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const ls_gemm_mt_arg *arg = raw;
    const uint64_t n = arg->n;
    const uint64_t k0 = arg->k0;
    const uint64_t bs = arg->bs;
    const uint64_t k_end = k0 + bs;
    if (arg->fp64) {
        double *lu = arg->lu;
        for (uint64_t off = begin; off < end; ++off) {
            const uint64_t r = k_end + off;
            double *r_row = &lu[r * n];
            for (uint64_t p = 0U; p < bs; ++p) {
                const double lrp = r_row[k0 + p];
                const double *up_row = &lu[(k0 + p) * n];
                for (uint64_t c = k_end; c < n; ++c) {
                    r_row[c] -= lrp * up_row[c];
                }
            }
        }
    } else {
        float *lu = arg->lu;
        for (uint64_t off = begin; off < end; ++off) {
            const uint64_t r = k_end + off;
            float *r_row = &lu[r * n];
            for (uint64_t p = 0U; p < bs; ++p) {
                const float lrp = r_row[k0 + p];
                const float *up_row = &lu[(k0 + p) * n];
                for (uint64_t c = k_end; c < n; ++c) {
                    r_row[c] -= lrp * up_row[c];
                }
            }
        }
    }
}

static bool ls_cpu_solve_f32(const float *a, const float *b, float *lu, uint32_t *pivots,
                             float *x, uint64_t n, uint64_t nrhs, bench_thread_pool *pool)
{
    memcpy(lu, a, (size_t)(n * n * sizeof(float)));
    for (uint64_t k0 = 0U; k0 < n; k0 += LS_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < LS_CPU_BLOCK ? (n - k0) : LS_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            uint64_t piv_row = k;
            float best = fabsf(lu[k * n + k]);
            for (uint64_t r = k + 1U; r < n; ++r) {
                const float v = fabsf(lu[r * n + k]);
                if (v > best) {
                    best = v;
                    piv_row = r;
                }
            }
            if (!(best > 0.0f) || !isfinite(best)) {
                return false;
            }
            pivots[k] = (uint32_t)piv_row;
            if (piv_row != k) {
                float *rk = &lu[k * n];
                float *rp = &lu[piv_row * n];
                for (uint64_t c = k0; c < k_end; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
            const float inv_diag = 1.0f / lu[k * n + k];
            const float *uk_row = &lu[k * n];
            for (uint64_t r = k + 1U; r < n; ++r) {
                float *r_row = &lu[r * n];
                const float lik = r_row[k] * inv_diag;
                r_row[k] = lik;
                for (uint64_t c = k + 1U; c < k_end; ++c) {
                    r_row[c] -= lik * uk_row[c];
                }
            }
        }

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            const uint64_t p = pivots[k];
            if (p != k) {
                float *rk = &lu[k * n];
                float *rp = &lu[p * n];
                for (uint64_t c = 0U; c < k0; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
                for (uint64_t c = k_end; c < n; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
        }

        if (k_end < n) {
            for (uint64_t i = 0U; i < bs; ++i) {
                const float *ui_row = &lu[(k0 + i) * n];
                for (uint64_t r = i + 1U; r < bs; ++r) {
                    float *ur_row = &lu[(k0 + r) * n];
                    const float lri = ur_row[k0 + i];
                    for (uint64_t c = k_end; c < n; ++c) {
                        ur_row[c] -= lri * ui_row[c];
                    }
                }
            }
            const uint64_t rem = n - k_end;
            if (pool != NULL && rem >= 64U) {
                ls_gemm_mt_arg arg = {.lu = lu, .n = n, .k0 = k0, .bs = bs, .fp64 = false};
                bench_pool_parallel_for(pool, rem, ls_gemm_mt_worker, &arg);
            } else {
                for (uint64_t r = k_end; r < n; ++r) {
                    float *r_row = &lu[r * n];
                    for (uint64_t p = 0U; p < bs; ++p) {
                        const float lrp = r_row[k0 + p];
                        const float *up_row = &lu[(k0 + p) * n];
                        for (uint64_t c = k_end; c < n; ++c) {
                            r_row[c] -= lrp * up_row[c];
                        }
                    }
                }
            }
        }
    }

    memcpy(x, b, (size_t)(n * nrhs * sizeof(float)));
    for (uint64_t k = 0U; k < n; ++k) {
        const uint64_t p = pivots[k];
        if (p != k) {
            float *rk = &x[k * nrhs];
            float *rp = &x[p * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const float tmp = rk[c];
                rk[c] = rp[c];
                rp[c] = tmp;
            }
        }
    }
    for (uint64_t i = 0U; i < n; ++i) {
        const float *xi = &x[i * nrhs];
        for (uint64_t r = i + 1U; r < n; ++r) {
            const float lri = lu[r * n + i];
            float *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= lri * xi[c];
            }
        }
    }
    for (uint64_t step = 0U; step < n; ++step) {
        const uint64_t i = n - 1U - step;
        const float inv_d = 1.0f / lu[i * n + i];
        float *xi = &x[i * nrhs];
        for (uint64_t c = 0U; c < nrhs; ++c) {
            xi[c] *= inv_d;
        }
        for (uint64_t r = 0U; r < i; ++r) {
            const float uri = lu[r * n + i];
            float *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= uri * xi[c];
            }
        }
    }
    return true;
}

static bool ls_cpu_solve_f64(const double *a, const double *b, double *lu, uint32_t *pivots,
                             double *x, uint64_t n, uint64_t nrhs, bench_thread_pool *pool)
{
    memcpy(lu, a, (size_t)(n * n * sizeof(double)));
    for (uint64_t k0 = 0U; k0 < n; k0 += LS_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < LS_CPU_BLOCK ? (n - k0) : LS_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            uint64_t piv_row = k;
            double best = fabs(lu[k * n + k]);
            for (uint64_t r = k + 1U; r < n; ++r) {
                const double v = fabs(lu[r * n + k]);
                if (v > best) {
                    best = v;
                    piv_row = r;
                }
            }
            if (!(best > 0.0) || !isfinite(best)) {
                return false;
            }
            pivots[k] = (uint32_t)piv_row;
            if (piv_row != k) {
                double *rk = &lu[k * n];
                double *rp = &lu[piv_row * n];
                for (uint64_t c = k0; c < k_end; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
            const double inv_diag = 1.0 / lu[k * n + k];
            const double *uk_row = &lu[k * n];
            for (uint64_t r = k + 1U; r < n; ++r) {
                double *r_row = &lu[r * n];
                const double lik = r_row[k] * inv_diag;
                r_row[k] = lik;
                for (uint64_t c = k + 1U; c < k_end; ++c) {
                    r_row[c] -= lik * uk_row[c];
                }
            }
        }

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            const uint64_t p = pivots[k];
            if (p != k) {
                double *rk = &lu[k * n];
                double *rp = &lu[p * n];
                for (uint64_t c = 0U; c < k0; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
                for (uint64_t c = k_end; c < n; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
        }

        if (k_end < n) {
            for (uint64_t i = 0U; i < bs; ++i) {
                const double *ui_row = &lu[(k0 + i) * n];
                for (uint64_t r = i + 1U; r < bs; ++r) {
                    double *ur_row = &lu[(k0 + r) * n];
                    const double lri = ur_row[k0 + i];
                    for (uint64_t c = k_end; c < n; ++c) {
                        ur_row[c] -= lri * ui_row[c];
                    }
                }
            }
            const uint64_t rem = n - k_end;
            if (pool != NULL && rem >= 64U) {
                ls_gemm_mt_arg arg = {.lu = lu, .n = n, .k0 = k0, .bs = bs, .fp64 = true};
                bench_pool_parallel_for(pool, rem, ls_gemm_mt_worker, &arg);
            } else {
                for (uint64_t r = k_end; r < n; ++r) {
                    double *r_row = &lu[r * n];
                    for (uint64_t p = 0U; p < bs; ++p) {
                        const double lrp = r_row[k0 + p];
                        const double *up_row = &lu[(k0 + p) * n];
                        for (uint64_t c = k_end; c < n; ++c) {
                            r_row[c] -= lrp * up_row[c];
                        }
                    }
                }
            }
        }
    }

    memcpy(x, b, (size_t)(n * nrhs * sizeof(double)));
    for (uint64_t k = 0U; k < n; ++k) {
        const uint64_t p = pivots[k];
        if (p != k) {
            double *rk = &x[k * nrhs];
            double *rp = &x[p * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const double tmp = rk[c];
                rk[c] = rp[c];
                rp[c] = tmp;
            }
        }
    }
    for (uint64_t i = 0U; i < n; ++i) {
        const double *xi = &x[i * nrhs];
        for (uint64_t r = i + 1U; r < n; ++r) {
            const double lri = lu[r * n + i];
            double *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= lri * xi[c];
            }
        }
    }
    for (uint64_t step = 0U; step < n; ++step) {
        const uint64_t i = n - 1U - step;
        const double inv_d = 1.0 / lu[i * n + i];
        double *xi = &x[i * nrhs];
        for (uint64_t c = 0U; c < nrhs; ++c) {
            xi[c] *= inv_d;
        }
        for (uint64_t r = 0U; r < i; ++r) {
            const double uri = lu[r * n + i];
            double *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= uri * xi[c];
            }
        }
    }
    return true;
}

static uint32_t ls_build_pushes(uint32_t n, uint32_t nrhs, ls_push *pushes,
                                uint32_t (*workgroups)[3])
{
    uint32_t sc = 0U;
    pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = 0U, .bs = 0U, .mode = 9U};
    workgroups[sc][0] = n < 256U ? n : 256U;
    workgroups[sc][1] = 1U;
    workgroups[sc][2] = 1U;
    ++sc;

    for (uint32_t k0 = 0U; k0 < n; k0 += LS_GPU_BLOCK) {
        const uint32_t bs = (n - k0) < LS_GPU_BLOCK ? (n - k0) : LS_GPU_BLOCK;
        const uint32_t rem = n - (k0 + bs);

        pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 0U};
        workgroups[sc][0] = 1U;
        workgroups[sc][1] = 1U;
        workgroups[sc][2] = 1U;
        ++sc;

        if (n > bs) {
            pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 1U};
            workgroups[sc][0] = (n - 1U) / 256U + 1U;
            workgroups[sc][1] = 1U;
            workgroups[sc][2] = 1U;
            ++sc;
        }

        if (rem > 0U) {
            pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 2U};
            workgroups[sc][0] = (rem - 1U) / 16U + 1U;
            workgroups[sc][1] = 1U;
            workgroups[sc][2] = 1U;
            ++sc;

            pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 3U};
            workgroups[sc][0] = (rem - 1U) / 32U + 1U;
            workgroups[sc][1] = (rem - 1U) / 32U + 1U;
            workgroups[sc][2] = 1U;
            ++sc;
        }
    }

    pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = 0U, .bs = 0U, .mode = 4U};
    workgroups[sc][0] = (nrhs - 1U) / 256U + 1U;
    workgroups[sc][1] = 1U;
    workgroups[sc][2] = 1U;
    ++sc;

    const uint32_t rhs_tiles = (nrhs - 1U) / 16U + 1U;
    const uint32_t num_blocks = (n - 1U) / LS_GPU_BLOCK + 1U;

    for (uint32_t k0 = 0U; k0 < n; k0 += LS_GPU_BLOCK) {
        const uint32_t bs = (n - k0) < LS_GPU_BLOCK ? (n - k0) : LS_GPU_BLOCK;
        const uint32_t rem = n - (k0 + bs);

        pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 5U};
        workgroups[sc][0] = rhs_tiles;
        workgroups[sc][1] = 1U;
        workgroups[sc][2] = 1U;
        ++sc;

        if (rem > 0U) {
            pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 6U};
            workgroups[sc][0] = rhs_tiles;
            workgroups[sc][1] = (rem - 1U) / 32U + 1U;
            workgroups[sc][2] = 1U;
            ++sc;
        }
    }

    for (uint32_t b_idx = num_blocks; b_idx > 0U; --b_idx) {
        const uint32_t k0 = (b_idx - 1U) * LS_GPU_BLOCK;
        const uint32_t bs = (n - k0) < LS_GPU_BLOCK ? (n - k0) : LS_GPU_BLOCK;

        pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 7U};
        workgroups[sc][0] = rhs_tiles;
        workgroups[sc][1] = 1U;
        workgroups[sc][2] = 1U;
        ++sc;

        if (k0 > 0U) {
            pushes[sc] = (ls_push){.n = n, .nrhs = nrhs, .k0 = k0, .bs = bs, .mode = 8U};
            workgroups[sc][0] = rhs_tiles;
            workgroups[sc][1] = (k0 - 1U) / 32U + 1U;
            workgroups[sc][2] = 1U;
            ++sc;
        }
    }
    return sc;
}

static bool ls_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                       char *err, size_t err_size)
{
    static const uint64_t presets[4] = {128U, 512U, 1024U, 4096U};
    const uint64_t n = cfg->mat_n != 0U ? cfg->mat_n
                     : (cfg->mat_m != 0U ? cfg->mat_m : presets[cfg->size]);
    const uint64_t nrhs = cfg->linear_nrhs != 0U ? cfg->linear_nrhs : 16U;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);

    uint64_t nn = 0U, nr = 0U, ab = 0U, bb = 0U, pb = 0U;
    if (n == 0U || nrhs == 0U ||
        !bench_mul_u64(n, n, &nn) || !bench_mul_u64(n, nrhs, &nr) ||
        !bench_mul_u64(nn, elem, &ab) || !bench_mul_u64(nr, elem, &bb) ||
        !bench_mul_u64(n, sizeof(uint32_t), &pb) || ab > SIZE_MAX || bb > SIZE_MAX || pb > SIZE_MAX) {
        snprintf(err, err_size, "linear-solve dimensions overflow memory size");
        return false;
    }

    ls_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->n = n;
    ctx->nrhs = nrhs;
    ctx->fp64 = fp64;
    ctx->a_bytes = ab;
    ctx->b_bytes = bb;
    ctx->piv_bytes = pb;
    ctx->a = malloc((size_t)ab);
    ctx->b = malloc((size_t)bb);
    if (ctx->a == NULL || ctx->b == NULL) {
        free(ctx->a);
        free(ctx->b);
        free(ctx);
        snprintf(err, err_size, "failed to allocate linear-solve input matrices");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x11A2B3C4D5E6F701ULL;
    const double off_scale = 0.5 / (double)n;
    double norm_a = 0.0;
    double norm_b = 0.0;

    if (fp64) {
        double *a = ctx->a;
        double *b = ctx->b;
        for (uint64_t r = 0U; r < n; ++r) {
            const uint64_t orig_r = n > 1U ? (r + 1U) % n : 0U;
            double row_sum = 0.0;
            for (uint64_t c = 0U; c < n; ++c) {
                double val;
                if (c == orig_r) {
                    val = 2.0 + 0.5 * bench_rand_unit(&rng);
                } else {
                    val = (bench_rand_unit(&rng) * 2.0 - 1.0) * off_scale;
                }
                a[r * n + c] = val;
                row_sum += fabs(val);
            }
            if (row_sum > norm_a) {
                norm_a = row_sum;
            }
        }
        for (uint64_t r = 0U; r < n; ++r) {
            double row_sum = 0.0;
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const double val = bench_rand_unit(&rng) * 2.0 - 1.0;
                b[r * nrhs + c] = val;
                row_sum += fabs(val);
            }
            if (row_sum > norm_b) {
                norm_b = row_sum;
            }
        }
    } else {
        float *a = ctx->a;
        float *b = ctx->b;
        for (uint64_t r = 0U; r < n; ++r) {
            const uint64_t orig_r = n > 1U ? (r + 1U) % n : 0U;
            double row_sum = 0.0;
            for (uint64_t c = 0U; c < n; ++c) {
                float val;
                if (c == orig_r) {
                    val = (float)(2.0 + 0.5 * bench_rand_unit(&rng));
                } else {
                    val = (float)((bench_rand_unit(&rng) * 2.0 - 1.0) * off_scale);
                }
                a[r * n + c] = val;
                row_sum += fabs((double)val);
            }
            if (row_sum > norm_a) {
                norm_a = row_sum;
            }
        }
        for (uint64_t r = 0U; r < n; ++r) {
            double row_sum = 0.0;
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const float val = (float)(bench_rand_unit(&rng) * 2.0 - 1.0);
                b[r * nrhs + c] = val;
                row_sum += fabs((double)val);
            }
            if (row_sum > norm_b) {
                norm_b = row_sum;
            }
        }
    }
    ctx->norm_a_inf = norm_a;
    ctx->norm_b_inf = norm_b;

    if (n <= 1024U) {
        void *lu_tmp = malloc((size_t)ab);
        uint32_t *piv_tmp = malloc((size_t)pb);
        ctx->ref_x = malloc((size_t)bb);
        if (lu_tmp != NULL && piv_tmp != NULL && ctx->ref_x != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            const bool ok = fp64
                ? ls_cpu_solve_f64(ctx->a, ctx->b, lu_tmp, piv_tmp, ctx->ref_x, n, nrhs, pool)
                : ls_cpu_solve_f32(ctx->a, ctx->b, lu_tmp, piv_tmp, ctx->ref_x, n, nrhs, pool);
            bench_pool_destroy(pool);
            if (!ok) {
                free(ctx->ref_x);
                ctx->ref_x = NULL;
            }
        } else {
            free(ctx->ref_x);
            ctx->ref_x = NULL;
        }
        free(lu_tmp);
        free(piv_tmp);
    }

    snprintf(info->description, sizeof(info->description),
             "%llu x %llu LU linear solve (%llu RHS)", (unsigned long long)n,
             (unsigned long long)n, (unsigned long long)nrhs);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             fp64 ? "FP64" : "FP32");
    const double dn = (double)n;
    const double dnrhs = (double)nrhs;
    info->primary_work = ((2.0 / 3.0) * dn * dn * dn + 2.0 * dn * dn * dnrhs) * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GFLOP/s");
    info->secondary_work = (double)(ab + bb * 2U) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = ab + bb;
    info->output_host_bytes = bb;
    *bench_ctx = ctx;
    return true;
}

static void ls_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    ls_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->x);
    free(be->lu_scratch);
    free(be->piv_scratch);
    free(be->vk_steps);
    free(be->sc_steps);
    free(be->pushes);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_a);
        raw_vk_buffer_destroy(be->vk, be->vk_x);
        raw_vk_buffer_destroy(be->vk, be->vk_piv);
        raw_vk_buffer_destroy(be->vk, be->vk_status);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_a);
        sulfur_buffer_destroy(be->sc_x);
        sulfur_buffer_destroy(be->sc_piv);
        sulfur_buffer_destroy(be->sc_status);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool ls_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                            bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const ls_ctx *ctx = raw_ctx;
    ls_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "host allocation failed");
        return false;
    }
    be->x = malloc((size_t)ctx->b_bytes);
    if (be->x == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "output buffer allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->b_bytes;
    init_info->device_bytes = 0U;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->lu_scratch = malloc((size_t)ctx->a_bytes);
        be->piv_scratch = malloc((size_t)ctx->piv_bytes);
        if (be->lu_scratch == NULL || be->piv_scratch == NULL) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "scratch allocation failed");
            return false;
        }
        init_info->host_bytes += ctx->a_bytes + ctx->piv_bytes;
        if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
            snprintf(init_info->device_label, sizeof(init_info->device_label), "CPU 1T");
        } else {
            be->pool = bench_pool_create(ctx->cfg.threads);
            if (be->pool == NULL) {
                ls_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "thread pool creation failed");
                return false;
            }
            snprintf(init_info->device_label, sizeof(init_info->device_label),
                     "CPU %uT", ctx->cfg.threads);
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->n > UINT32_MAX || ctx->nrhs > UINT32_MAX) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            ls_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > vinfo.max_storage_range || ctx->b_bytes > vinfo.max_storage_range) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds maxStorageBufferRange");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_lu_ops_fp64_spirv
                                    : (const void *)bench_lu_ops_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_lu_ops_fp64_spirv)
                                        : sizeof(bench_lu_ops_fp32_spirv);
        const uint64_t status_bytes = 4U * sizeof(uint32_t);
        if (!raw_vk_buffer_create(be->vk, ctx->a_bytes, true, &be->vk_a) ||
            !raw_vk_buffer_create(be->vk, ctx->b_bytes, true, &be->vk_x) ||
            !raw_vk_buffer_create(be->vk, ctx->piv_bytes, true, &be->vk_piv) ||
            !raw_vk_buffer_create(be->vk, status_bytes, true, &be->vk_status) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 4U, sizeof(ls_push), &be->vk_pipe)) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan buffer/pipeline creation failed");
            return false;
        }
        const uint32_t num_blocks = (uint32_t)((ctx->n - 1U) / LS_GPU_BLOCK + 1U);
        const uint32_t max_steps = 4U + num_blocks * 8U;
        be->pushes = calloc(max_steps, sizeof(*be->pushes));
        be->vk_steps = calloc(max_steps, sizeof(*be->vk_steps));
        uint32_t (*wgs)[3] = calloc(max_steps, sizeof(*wgs));
        if (be->pushes == NULL || be->vk_steps == NULL || wgs == NULL) {
            free(wgs);
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "step schedule allocation failed");
            return false;
        }
        be->step_count = ls_build_pushes((uint32_t)ctx->n, (uint32_t)ctx->nrhs, be->pushes, wgs);
        be->vk_bufs[0] = be->vk_a;
        be->vk_bufs[1] = be->vk_x;
        be->vk_bufs[2] = be->vk_piv;
        be->vk_bufs[3] = be->vk_status;
        for (uint32_t s = 0U; s < be->step_count; ++s) {
            be->vk_steps[s] = (raw_vk_dispatch_step){
                .pipeline = be->vk_pipe,
                .buffers = be->vk_bufs,
                .buffer_count = 4U,
                .push_constants = &be->pushes[s],
                .push_constant_size = sizeof(ls_push),
                .workgroups = {wgs[s][0], wgs[s][1], wgs[s][2]},
            };
        }
        free(wgs);
        init_info->device_bytes = ctx->a_bytes + ctx->b_bytes + ctx->piv_bytes + status_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", vinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->n > UINT32_MAX || ctx->nrhs > UINT32_MAX) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            ls_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->b_bytes > sinfo.limits.max_storage_buffer_range) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds max_storage_buffer_range");
            return false;
        }
        const sulfur_compute_binding_description descs[4] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        };
        const uint32_t local[3] = {16U, 16U, 1U};
        const uint64_t elem = ctx->fp64 ? sizeof(double) : sizeof(float);
        const uint32_t smem = (uint32_t)((32U * 33U + 32U * 17U) * elem + 256U * sizeof(uint32_t));
        const void *spv = ctx->fp64 ? (const void *)bench_lu_ops_fp64_spirv
                                    : (const void *)bench_lu_ops_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_lu_ops_fp64_spirv)
                                        : sizeof(bench_lu_ops_fp32_spirv);
        const uint64_t status_bytes = 4U * sizeof(uint32_t);
        if (!sulfur_bench_buffer_create(be->sc, ctx->a_bytes, &be->sc_a) ||
            !sulfur_bench_buffer_create(be->sc, ctx->b_bytes, &be->sc_x) ||
            !sulfur_bench_buffer_create(be->sc, ctx->piv_bytes, &be->sc_piv) ||
            !sulfur_bench_buffer_create(be->sc, status_bytes, &be->sc_status) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 4U, sizeof(ls_push),
                                          local, smem, ctx->fp64, &be->sc_pipe)) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        const uint32_t num_blocks = (uint32_t)((ctx->n - 1U) / LS_GPU_BLOCK + 1U);
        const uint32_t max_steps = 4U + num_blocks * 8U;
        be->pushes = calloc(max_steps, sizeof(*be->pushes));
        be->sc_steps = calloc(max_steps, sizeof(*be->sc_steps));
        uint32_t (*wgs)[3] = calloc(max_steps, sizeof(*wgs));
        if (be->pushes == NULL || be->sc_steps == NULL || wgs == NULL) {
            free(wgs);
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "step schedule allocation failed");
            return false;
        }
        be->step_count = ls_build_pushes((uint32_t)ctx->n, (uint32_t)ctx->nrhs, be->pushes, wgs);
        be->sc_bufs[0] = be->sc_a;
        be->sc_bufs[1] = be->sc_x;
        be->sc_bufs[2] = be->sc_piv;
        be->sc_bufs[3] = be->sc_status;
        be->sc_sizes[0] = ctx->a_bytes;
        be->sc_sizes[1] = ctx->b_bytes;
        be->sc_sizes[2] = ctx->piv_bytes;
        be->sc_sizes[3] = status_bytes;
        for (uint32_t s = 0U; s < be->step_count; ++s) {
            be->sc_steps[s] = (sulfur_bench_step){
                .pipe = &be->sc_pipe,
                .buffers = be->sc_bufs,
                .sizes = be->sc_sizes,
                .buffer_count = 4U,
                .push_constants = &be->pushes[s],
                .push_constant_size = sizeof(ls_push),
                .workgroups = {wgs[s][0], wgs[s][1], wgs[s][2]},
            };
        }
        free(wgs);
        init_info->device_bytes = ctx->a_bytes + ctx->b_bytes + ctx->piv_bytes + status_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", sinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            ls_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
        snprintf(init_info->device_label, sizeof(init_info->device_label), "Sulfur Automatic");
    }

    *be_ctx = be;
    return true;
}

static bool ls_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_run_timing *timing, char *err, size_t err_size)
{
    ls_ctx *ctx = raw_ctx;
    ls_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        const bool ok = ctx->fp64
            ? ls_cpu_solve_f64(ctx->a, ctx->b, be->lu_scratch, be->piv_scratch, be->x,
                               ctx->n, ctx->nrhs, NULL)
            : ls_cpu_solve_f32(ctx->a, ctx->b, be->lu_scratch, be->piv_scratch, be->x,
                               ctx->n, ctx->nrhs, NULL);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (!ok) {
            snprintf(err, err_size, "native single LU solve failed (singular matrix)");
            return false;
        }
        if (ctx->ref_x == NULL) {
            ctx->ref_x = malloc((size_t)ctx->b_bytes);
            if (ctx->ref_x != NULL) {
                memcpy(ctx->ref_x, be->x, (size_t)ctx->b_bytes);
            }
        }
        return true;
    }

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const bool ok = ctx->fp64
            ? ls_cpu_solve_f64(ctx->a, ctx->b, be->lu_scratch, be->piv_scratch, be->x,
                               ctx->n, ctx->nrhs, be->pool)
            : ls_cpu_solve_f32(ctx->a, ctx->b, be->lu_scratch, be->piv_scratch, be->x,
                               ctx->n, ctx->nrhs, be->pool);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (!ok) {
            snprintf(err, err_size, "native multi LU solve failed (singular matrix)");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        const uint32_t zero_status[4] = {0U, 0U, 0U, 0U};
        if (!raw_vk_upload(be->vk, be->vk_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_x, ctx->b, ctx->b_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_status, zero_status, sizeof(zero_status), &timing->upload_s)) {
            snprintf(err, err_size, "raw Vulkan upload failed");
            return false;
        }
        if (!raw_vk_execute_steps(be->vk, be->vk_steps, be->step_count,
                                  &timing->compute_host_s, &timing->compute_device_s)) {
            snprintf(err, err_size, "raw Vulkan dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        uint32_t status_out[4] = {0U, 0U, 0U, 0U};
        if (!raw_vk_readback(be->vk, be->vk_status, status_out, sizeof(status_out),
                             &timing->readback_s) ||
            !raw_vk_readback(be->vk, be->vk_x, be->x, ctx->b_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "raw Vulkan readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        if (status_out[0] != 0U) {
            snprintf(err, err_size, "raw Vulkan LU reported singular matrix");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t zero_status[4] = {0U, 0U, 0U, 0U};
        if (!sulfur_bench_upload(be->sc, be->sc_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_x, ctx->b, ctx->b_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_status, zero_status, sizeof(zero_status),
                                 &timing->upload_s)) {
            snprintf(err, err_size, "Sulfur compute upload failed");
            return false;
        }
        if (!sulfur_bench_execute_steps(be->sc_steps, be->step_count, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "Sulfur compute dispatch failed");
            return false;
        }
        uint32_t status_out[4] = {0U, 0U, 0U, 0U};
        if (!sulfur_bench_readback(be->sc, be->sc_status, status_out, sizeof(status_out),
                                   &timing->readback_s) ||
            !sulfur_bench_readback(be->sc, be->sc_x, be->x, ctx->b_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "Sulfur compute readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        if (status_out[0] != 0U) {
            snprintf(err, err_size, "Sulfur compute LU reported singular matrix");
            return false;
        }
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_math_type ty = ctx->fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32;
        const sulfur_matrix ma = {.rows = ctx->n, .cols = ctx->n, .type = ty, .data = ctx->a};
        const sulfur_matrix mb = {.rows = ctx->n, .cols = ctx->nrhs, .type = ty, .data = ctx->b};
        sulfur_matrix mx = {.rows = ctx->n, .cols = ctx->nrhs, .type = ty, .data = be->x};
        const sulfur_status st = sulfur_matrix_solve(be->math_ctx, &ma, &mb, &mx);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_matrix_solve: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void ls_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                      bench_verify_info *out)
{
    (void)backend;
    const ls_ctx *ctx = raw_ctx;
    const ls_be *be = raw_be;
    const uint64_t n = ctx->n;
    const uint64_t nrhs = ctx->nrhs;

    bool ok = true;
    double norm_x = 0.0;
    double max_diff = 0.0;

    for (uint64_t r = 0U; r < n && ok; ++r) {
        double row_sum = 0.0;
        for (uint64_t c = 0U; c < nrhs; ++c) {
            const uint64_t idx = r * nrhs + c;
            const double xv = ctx->fp64 ? ((const double *)be->x)[idx]
                                        : (double)((const float *)be->x)[idx];
            if (!isfinite(xv)) {
                ok = false;
                break;
            }
            row_sum += fabs(xv);
            if (ctx->ref_x != NULL) {
                const double rv = ctx->fp64 ? ((const double *)ctx->ref_x)[idx]
                                            : (double)((const float *)ctx->ref_x)[idx];
                const double d = fabs(xv - rv);
                if (d > max_diff) {
                    max_diff = d;
                }
            }
        }
        if (row_sum > norm_x) {
            norm_x = row_sum;
        }
    }

    double res_inf = 0.0;
    if (ok) {
        for (uint64_t r = 0U; r < n; ++r) {
            double row_res = 0.0;
            for (uint64_t c = 0U; c < nrhs; ++c) {
                double sum = 0.0;
                if (ctx->fp64) {
                    const double *ar = &((const double *)ctx->a)[r * n];
                    const double *x = be->x;
                    for (uint64_t p = 0U; p < n; ++p) {
                        sum += ar[p] * x[p * nrhs + c];
                    }
                    row_res += fabs(sum - ((const double *)ctx->b)[r * nrhs + c]);
                } else {
                    const float *ar = &((const float *)ctx->a)[r * n];
                    const float *x = be->x;
                    for (uint64_t p = 0U; p < n; ++p) {
                        sum += (double)ar[p] * (double)x[p * nrhs + c];
                    }
                    row_res += fabs(sum - (double)((const float *)ctx->b)[r * nrhs + c]);
                }
            }
            if (row_res > res_inf) {
                res_inf = row_res;
            }
        }
    }

    const double denom = ctx->norm_a_inf * norm_x + ctx->norm_b_inf;
    const double rel_res = denom > 0.0 ? res_inf / denom : res_inf;
    const double res_tol = ctx->fp64 ? 1.0e-11 : 1.0e-4;
    const double diff_tol = ctx->fp64 ? 1.0e-9 : 1.0e-3;

    if (!(rel_res <= res_tol)) {
        ok = false;
    }
    if (ctx->ref_x != NULL && !(max_diff <= diff_tol)) {
        ok = false;
    }

    out->passed = ok;
    out->max_abs_err = ctx->ref_x != NULL ? max_diff : res_inf;
    out->max_rel_err = rel_res;
    snprintf(out->summary, sizeof(out->summary), "rel_res=%.2e max_diff=%.2e",
             rel_res, max_diff);
}

static void ls_destroy(void *raw_ctx)
{
    ls_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->a);
    free(ctx->b);
    free(ctx->ref_x);
    free(ctx);
}

const bench_descriptor *bench_linear_solve_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "linear-solve",
        .title = "Dense Linear System Solve (LU with Partial Pivoting)",
        .discipline = "Linear Algebra",
        .size_summary = "small=128, medium=512, large=1024, extreme=4096 (default nrhs=16)",
        .prepare = ls_prepare,
        .init_backend = ls_init_backend,
        .run_once = ls_run_once,
        .verify = ls_verify,
        .cleanup_backend = ls_cleanup_backend,
        .destroy = ls_destroy,
    };
    return &desc;
}
