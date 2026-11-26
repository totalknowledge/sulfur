#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/matrix/gemm_fp32.inc"
#include "benchmarks/matrix/gemm_fp64.inc"

typedef struct gemm_push {
    uint32_t m;
    uint32_t k;
    uint32_t n;
    uint32_t pad;
} gemm_push;

typedef struct matrix_ctx {
    bench_config cfg;
    uint64_t m;
    uint64_t k;
    uint64_t n;
    bool fp64;
    void *a;
    void *b;
    uint64_t a_bytes;
    uint64_t b_bytes;
    uint64_t c_bytes;
    void *ref_c;
} matrix_ctx;

typedef struct matrix_be {
    void *c;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_a;
    raw_vk_buffer *vk_b;
    raw_vk_buffer *vk_c;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_a;
    sulfur_buffer *sc_b;
    sulfur_buffer *sc_c;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} matrix_be;

static void gemm_rows_f32(const float *a, const float *b, float *c,
                          uint64_t r0, uint64_t r1, uint64_t k, uint64_t n)
{
    const uint64_t bs = 64U;
    memset(&c[r0 * n], 0, (size_t)((r1 - r0) * n * sizeof(float)));
    for (uint64_t i0 = r0; i0 < r1; i0 += bs) {
        const uint64_t ie = i0 + bs < r1 ? i0 + bs : r1;
        for (uint64_t p0 = 0U; p0 < k; p0 += bs) {
            const uint64_t pe = p0 + bs < k ? p0 + bs : k;
            for (uint64_t j0 = 0U; j0 < n; j0 += bs) {
                const uint64_t je = j0 + bs < n ? j0 + bs : n;
                for (uint64_t i = i0; i < ie; ++i) {
                    float *crow = &c[i * n];
                    for (uint64_t p = p0; p < pe; ++p) {
                        const float av = a[i * k + p];
                        const float *brow = &b[p * n];
                        for (uint64_t j = j0; j < je; ++j) {
                            crow[j] += av * brow[j];
                        }
                    }
                }
            }
        }
    }
}

static void gemm_rows_f64(const double *a, const double *b, double *c,
                          uint64_t r0, uint64_t r1, uint64_t k, uint64_t n)
{
    const uint64_t bs = 64U;
    memset(&c[r0 * n], 0, (size_t)((r1 - r0) * n * sizeof(double)));
    for (uint64_t i0 = r0; i0 < r1; i0 += bs) {
        const uint64_t ie = i0 + bs < r1 ? i0 + bs : r1;
        for (uint64_t p0 = 0U; p0 < k; p0 += bs) {
            const uint64_t pe = p0 + bs < k ? p0 + bs : k;
            for (uint64_t j0 = 0U; j0 < n; j0 += bs) {
                const uint64_t je = j0 + bs < n ? j0 + bs : n;
                for (uint64_t i = i0; i < ie; ++i) {
                    double *crow = &c[i * n];
                    for (uint64_t p = p0; p < pe; ++p) {
                        const double av = a[i * k + p];
                        const double *brow = &b[p * n];
                        for (uint64_t j = j0; j < je; ++j) {
                            crow[j] += av * brow[j];
                        }
                    }
                }
            }
        }
    }
}

typedef struct gemm_mt_arg {
    const matrix_ctx *ctx;
    void *c;
} gemm_mt_arg;

static void gemm_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const gemm_mt_arg *arg = raw;
    const matrix_ctx *ctx = arg->ctx;
    if (ctx->fp64) {
        gemm_rows_f64(ctx->a, ctx->b, arg->c, begin, end, ctx->k, ctx->n);
    } else {
        gemm_rows_f32(ctx->a, ctx->b, arg->c, begin, end, ctx->k, ctx->n);
    }
}

static bool matrix_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                           char *err, size_t err_size)
{
    static const uint64_t presets[4] = {256U, 1024U, 4096U, 8192U};
    const uint64_t def = presets[cfg->size];
    const uint64_t m = cfg->mat_m != 0U ? cfg->mat_m : def;
    const uint64_t k = cfg->mat_k != 0U ? cfg->mat_k : def;
    const uint64_t n = cfg->mat_n != 0U ? cfg->mat_n : def;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);

    uint64_t mk = 0U, kn = 0U, mn = 0U, ab = 0U, bb = 0U, cb = 0U;
    if (!bench_mul_u64(m, k, &mk) || !bench_mul_u64(k, n, &kn) || !bench_mul_u64(m, n, &mn) ||
        !bench_mul_u64(mk, elem, &ab) || !bench_mul_u64(kn, elem, &bb) ||
        !bench_mul_u64(mn, elem, &cb) || ab > SIZE_MAX || bb > SIZE_MAX || cb > SIZE_MAX) {
        snprintf(err, err_size, "matrix dimensions overflow memory size");
        return false;
    }

    matrix_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->m = m;
    ctx->k = k;
    ctx->n = n;
    ctx->fp64 = fp64;
    ctx->a_bytes = ab;
    ctx->b_bytes = bb;
    ctx->c_bytes = cb;
    ctx->a = malloc((size_t)ab);
    ctx->b = malloc((size_t)bb);
    if (ctx->a == NULL || ctx->b == NULL) {
        free(ctx->a);
        free(ctx->b);
        free(ctx);
        snprintf(err, err_size, "failed to allocate input matrices");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xA1B2C3D4ULL;
    const double scale = 1.0 / sqrt((double)k);
    if (fp64) {
        double *a = ctx->a;
        double *b = ctx->b;
        for (uint64_t i = 0U; i < mk; ++i) {
            a[i] = (bench_rand_unit(&rng) * 2.0 - 1.0) * scale;
        }
        for (uint64_t i = 0U; i < kn; ++i) {
            b[i] = (bench_rand_unit(&rng) * 2.0 - 1.0) * scale;
        }
    } else {
        float *a = ctx->a;
        float *b = ctx->b;
        for (uint64_t i = 0U; i < mk; ++i) {
            a[i] = (float)((bench_rand_unit(&rng) * 2.0 - 1.0) * scale);
        }
        for (uint64_t i = 0U; i < kn; ++i) {
            b[i] = (float)((bench_rand_unit(&rng) * 2.0 - 1.0) * scale);
        }
    }

    /* Full reference for small/medium (fast via thread pool); sampled exact dot-product for large+ */
    if ((double)m * (double)k * (double)n <= 2.5e9) {
        ctx->ref_c = malloc((size_t)cb);
        if (ctx->ref_c != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            gemm_mt_arg arg = {.ctx = ctx, .c = ctx->ref_c};
            bench_pool_parallel_for(pool, m, gemm_mt_worker, &arg);
            bench_pool_destroy(pool);
        }
    }

    snprintf(info->description, sizeof(info->description),
             "%llu x %llu x %llu dense GEMM", (unsigned long long)m,
             (unsigned long long)k, (unsigned long long)n);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             fp64 ? "FP64" : "FP32");
    info->primary_work = 2.0 * (double)m * (double)k * (double)n * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GFLOP/s");
    info->secondary_work = (double)(ab + bb + cb) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = ab + bb;
    info->output_host_bytes = cb;
    *bench_ctx = ctx;
    return true;
}

static void matrix_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    matrix_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->c);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_a);
        raw_vk_buffer_destroy(be->vk, be->vk_b);
        raw_vk_buffer_destroy(be->vk, be->vk_c);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_a);
        sulfur_buffer_destroy(be->sc_b);
        sulfur_buffer_destroy(be->sc_c);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool matrix_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const matrix_ctx *ctx = raw_ctx;
    matrix_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "host allocation failed");
        return false;
    }
    be->c = malloc((size_t)ctx->c_bytes);
    if (be->c == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "output buffer allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->c_bytes;
    init_info->device_bytes = 0U;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        snprintf(init_info->device_label, sizeof(init_info->device_label), "CPU 1T");
    } else if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
        snprintf(init_info->device_label, sizeof(init_info->device_label),
                 "CPU %uT", ctx->cfg.threads);
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->m > UINT32_MAX || ctx->k > UINT32_MAX || ctx->n > UINT32_MAX) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > vinfo.max_storage_range || ctx->b_bytes > vinfo.max_storage_range ||
            ctx->c_bytes > vinfo.max_storage_range) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds maxStorageBufferRange");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_gemm_fp64_spirv
                                    : (const void *)bench_gemm_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_gemm_fp64_spirv)
                                        : sizeof(bench_gemm_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->a_bytes, true, &be->vk_a) ||
            !raw_vk_buffer_create(be->vk, ctx->b_bytes, true, &be->vk_b) ||
            !raw_vk_buffer_create(be->vk, ctx->c_bytes, true, &be->vk_c) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 3U, sizeof(gemm_push), &be->vk_pipe)) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan buffer/pipeline creation failed");
            return false;
        }
        init_info->device_bytes = ctx->a_bytes + ctx->b_bytes + ctx->c_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", vinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->m > UINT32_MAX || ctx->k > UINT32_MAX || ctx->n > UINT32_MAX) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dimensions exceed 32-bit shader indices");
            return false;
        }
        sulfur_device_info sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->a_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->b_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->c_bytes > sinfo.limits.max_storage_buffer_range) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "matrix exceeds max_storage_buffer_range");
            return false;
        }
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {16U, 16U, 1U};
        const uint32_t smem = (uint32_t)(2U * 256U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_gemm_fp64_spirv
                                    : (const void *)bench_gemm_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_gemm_fp64_spirv)
                                        : sizeof(bench_gemm_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->a_bytes, &be->sc_a) ||
            !sulfur_bench_buffer_create(be->sc, ctx->b_bytes, &be->sc_b) ||
            !sulfur_bench_buffer_create(be->sc, ctx->c_bytes, &be->sc_c) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 3U, sizeof(gemm_push),
                                          local, smem, ctx->fp64, &be->sc_pipe)) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->a_bytes + ctx->b_bytes + ctx->c_bytes;
        snprintf(init_info->device_label, sizeof(init_info->device_label), "%.127s", sinfo.name);
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            matrix_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
        snprintf(init_info->device_label, sizeof(init_info->device_label), "Sulfur Automatic");
    }
    *be_ctx = be;
    return true;
}

static bool matrix_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                            bench_run_timing *timing, char *err, size_t err_size)
{
    const matrix_ctx *ctx = raw_ctx;
    matrix_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        if (ctx->fp64) {
            gemm_rows_f64(ctx->a, ctx->b, be->c, 0U, ctx->m, ctx->k, ctx->n);
        } else {
            gemm_rows_f32(ctx->a, ctx->b, be->c, 0U, ctx->m, ctx->k, ctx->n);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        gemm_mt_arg arg = {.ctx = ctx, .c = be->c};
        bench_pool_parallel_for(be->pool, ctx->m, gemm_mt_worker, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_b, ctx->b, ctx->b_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "raw Vulkan upload failed");
            return false;
        }
        const gemm_push push = {(uint32_t)ctx->m, (uint32_t)ctx->k, (uint32_t)ctx->n, 0U};
        raw_vk_buffer *bufs[3] = {be->vk_a, be->vk_b, be->vk_c};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe,
            .buffers = bufs,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {(uint32_t)((ctx->n - 1U) / 16U + 1U),
                           (uint32_t)((ctx->m - 1U) / 16U + 1U), 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "raw Vulkan dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_c, be->c, ctx->c_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "raw Vulkan readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_a, ctx->a, ctx->a_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_b, ctx->b, ctx->b_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "Sulfur compute upload failed");
            return false;
        }
        const gemm_push push = {(uint32_t)ctx->m, (uint32_t)ctx->k, (uint32_t)ctx->n, 0U};
        sulfur_buffer *bufs[3] = {be->sc_a, be->sc_b, be->sc_c};
        const uint64_t sizes[3] = {ctx->a_bytes, ctx->b_bytes, ctx->c_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe,
            .buffers = bufs,
            .sizes = sizes,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {(uint32_t)((ctx->n - 1U) / 16U + 1U),
                           (uint32_t)((ctx->m - 1U) / 16U + 1U), 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "Sulfur compute dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_c, be->c, ctx->c_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "Sulfur compute readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_math_type ty = ctx->fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32;
        const sulfur_matrix ma = {.rows = ctx->m, .cols = ctx->k, .type = ty, .data = ctx->a};
        const sulfur_matrix mb = {.rows = ctx->k, .cols = ctx->n, .type = ty, .data = ctx->b};
        sulfur_matrix mc = {.rows = ctx->m, .cols = ctx->n, .type = ty, .data = be->c};
        const sulfur_status st = sulfur_matrix_multiply(be->math_ctx, &ma, &mb, &mc);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_matrix_multiply: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void matrix_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_verify_info *out)
{
    (void)backend;
    const matrix_ctx *ctx = raw_ctx;
    const matrix_be *be = raw_be;
    const double abs_tol = ctx->fp64 ? 1.0e-9 : 1.0e-3;
    const double rel_tol = ctx->fp64 ? 1.0e-9 : 1.0e-3;
    double max_abs = 0.0;
    double max_rel = 0.0;
    bool ok = true;

    if (ctx->ref_c != NULL) {
        const uint64_t total = ctx->m * ctx->n;
        for (uint64_t i = 0U; i < total; ++i) {
            const double got = ctx->fp64 ? ((const double *)be->c)[i]
                                         : (double)((const float *)be->c)[i];
            const double exp = ctx->fp64 ? ((const double *)ctx->ref_c)[i]
                                         : (double)((const float *)ctx->ref_c)[i];
            if (!isfinite(got)) {
                ok = false;
                break;
            }
            const double ae = fabs(got - exp);
            const double re = ae / fmax(1.0, fabs(exp));
            if (ae > max_abs) {
                max_abs = ae;
            }
            if (re > max_rel) {
                max_rel = re;
            }
            if (ae > abs_tol && re > rel_tol) {
                ok = false;
            }
        }
    } else {
        uint64_t rng = ctx->cfg.seed ^ 0x55AA55AAULL;
        const uint32_t samples = 2048U;
        for (uint32_t s = 0U; s < samples; ++s) {
            const uint64_t r = bench_splitmix64(&rng) % ctx->m;
            const uint64_t c = bench_splitmix64(&rng) % ctx->n;
            double exp = 0.0;
            if (ctx->fp64) {
                const double *a = ctx->a;
                const double *b = ctx->b;
                for (uint64_t p = 0U; p < ctx->k; ++p) {
                    exp += a[r * ctx->k + p] * b[p * ctx->n + c];
                }
            } else {
                const float *a = ctx->a;
                const float *b = ctx->b;
                for (uint64_t p = 0U; p < ctx->k; ++p) {
                    exp += (double)a[r * ctx->k + p] * (double)b[p * ctx->n + c];
                }
            }
            const double got = ctx->fp64 ? ((const double *)be->c)[r * ctx->n + c]
                                         : (double)((const float *)be->c)[r * ctx->n + c];
            if (!isfinite(got)) {
                ok = false;
                break;
            }
            const double ae = fabs(got - exp);
            const double re = ae / fmax(1.0, fabs(exp));
            if (ae > max_abs) {
                max_abs = ae;
            }
            if (re > max_rel) {
                max_rel = re;
            }
            if (ae > abs_tol && re > rel_tol) {
                ok = false;
            }
        }
    }
    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    snprintf(out->summary, sizeof(out->summary), "max_abs=%.2e max_rel=%.2e", max_abs, max_rel);
}

static void matrix_destroy(void *raw_ctx)
{
    matrix_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->a);
    free(ctx->b);
    free(ctx->ref_c);
    free(ctx);
}

const bench_descriptor *bench_matrix_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "matrix",
        .title = "Dense Matrix Multiplication (C = A * B)",
        .discipline = "Linear Algebra",
        .size_summary = "small=256^2, medium=1024^2, large=4096^2, extreme=8192^2",
        .prepare = matrix_prepare,
        .init_backend = matrix_init_backend,
        .run_once = matrix_run_once,
        .verify = matrix_verify,
        .cleanup_backend = matrix_cleanup_backend,
        .destroy = matrix_destroy,
    };
    return &desc;
}
