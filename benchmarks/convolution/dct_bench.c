#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/convolution/dct_fp32.inc"
#include "benchmarks/convolution/dct_fp64.inc"

static const double BENCH_DCT_PI = 3.14159265358979323846264338327950288;

typedef struct dct_bench_push {
    uint32_t width;
    uint32_t block_size;
    uint32_t blocks_x;
    uint32_t blocks_y;
} dct_bench_push;

typedef struct dct_bench_ctx {
    bench_config cfg;
    uint32_t width;
    uint32_t height;
    uint32_t block_size;
    uint32_t blocks_x;
    uint32_t blocks_y;
    uint64_t pixels;
    bool fp64;
    uint64_t image_bytes;
    uint64_t mat_bytes;
    void *input;
    void *mat_fwd;
    double mat_fwd_f64[1024];
    double mat_inv_f64[1024];
    void *ref_out;
} dct_bench_ctx;

typedef struct dct_bench_be {
    void *out;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_in;
    raw_vk_buffer *vk_mat;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_in;
    sulfur_buffer *sc_mat;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} dct_bench_be;

typedef struct dct_mt_arg {
    const dct_bench_ctx *ctx;
    void *out;
} dct_mt_arg;

static void dct_bench_build_tables(uint32_t n, double *mat_fwd, double *mat_inv)
{
    const double inv_n = 1.0 / (double)n;
    const double alpha0 = sqrt(inv_n);
    const double alpha_k = sqrt(2.0 * inv_n);
    const double scale = BENCH_DCT_PI / (2.0 * (double)n);
    for (uint32_t k = 0U; k < n; ++k) {
        const double a = (k == 0U) ? alpha0 : alpha_k;
        for (uint32_t idx = 0U; idx < n; ++idx) {
            const double val = a * cos(scale * (double)(2U * idx + 1U) * (double)k);
            mat_fwd[idx * n + k] = val;
            mat_inv[k * n + idx] = val;
        }
    }
}

static void dct_bench_block_f64(const double *src, uint32_t width, uint32_t bx, uint32_t by,
                                uint32_t n, const double *mat_t, double *dst)
{
    double tile[1024];
    double temp[1024];
    const uint32_t base_y = by * n;
    const uint32_t base_x = bx * n;
    for (uint32_t r = 0U; r < n; ++r) {
        const size_t srow = (size_t)(base_y + r) * (size_t)width + (size_t)base_x;
        for (uint32_t c = 0U; c < n; ++c) {
            tile[r * n + c] = src[srow + c];
        }
    }
    for (uint32_t r = 0U; r < n; ++r) {
        const double *trow = &tile[r * n];
        double *drow = &temp[r * n];
        for (uint32_t u = 0U; u < n; ++u) {
            double acc = 0.0;
            for (uint32_t c = 0U; c < n; ++c) {
                acc += trow[c] * mat_t[c * n + u];
            }
            drow[u] = acc;
        }
    }
    for (uint32_t v = 0U; v < n; ++v) {
        double *orow = &dst[(size_t)(base_y + v) * (size_t)width + (size_t)base_x];
        for (uint32_t u = 0U; u < n; ++u) {
            double acc = 0.0;
            for (uint32_t r = 0U; r < n; ++r) {
                acc += mat_t[r * n + v] * temp[r * n + u];
            }
            orow[u] = acc;
        }
    }
}

static void dct_bench_block_f32(const float *src, uint32_t width, uint32_t bx, uint32_t by,
                                uint32_t n, const float *mat_t, float *dst)
{
    float tile[1024];
    float temp[1024];
    const uint32_t base_y = by * n;
    const uint32_t base_x = bx * n;
    for (uint32_t r = 0U; r < n; ++r) {
        const size_t srow = (size_t)(base_y + r) * (size_t)width + (size_t)base_x;
        for (uint32_t c = 0U; c < n; ++c) {
            tile[r * n + c] = src[srow + c];
        }
    }
    for (uint32_t r = 0U; r < n; ++r) {
        const float *trow = &tile[r * n];
        float *drow = &temp[r * n];
        for (uint32_t u = 0U; u < n; ++u) {
            float acc = 0.0f;
            for (uint32_t c = 0U; c < n; ++c) {
                acc += trow[c] * mat_t[c * n + u];
            }
            drow[u] = acc;
        }
    }
    for (uint32_t v = 0U; v < n; ++v) {
        float *orow = &dst[(size_t)(base_y + v) * (size_t)width + (size_t)base_x];
        for (uint32_t u = 0U; u < n; ++u) {
            float acc = 0.0f;
            for (uint32_t r = 0U; r < n; ++r) {
                acc += mat_t[r * n + v] * temp[r * n + u];
            }
            orow[u] = acc;
        }
    }
}

static void dct_mt_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const dct_mt_arg *arg = raw;
    const dct_bench_ctx *ctx = arg->ctx;
    for (uint64_t by = begin; by < end; ++by) {
        for (uint32_t bx = 0U; bx < ctx->blocks_x; ++bx) {
            if (ctx->fp64) {
                dct_bench_block_f64(ctx->input, ctx->width, bx, (uint32_t)by,
                                    ctx->block_size, ctx->mat_fwd, arg->out);
            } else {
                dct_bench_block_f32(ctx->input, ctx->width, bx, (uint32_t)by,
                                    ctx->block_size, ctx->mat_fwd, arg->out);
            }
        }
    }
}

static void dct_verify_block_f64(const void *in_img, bool fp64, uint32_t width,
                                 uint32_t bx, uint32_t by, uint32_t n,
                                 const double *mat_t, double *out_tile)
{
    double tile[1024];
    double temp[1024];
    const uint32_t base_y = by * n;
    const uint32_t base_x = bx * n;
    for (uint32_t r = 0U; r < n; ++r) {
        const size_t srow = (size_t)(base_y + r) * (size_t)width + (size_t)base_x;
        for (uint32_t c = 0U; c < n; ++c) {
            tile[r * n + c] = fp64 ? ((const double *)in_img)[srow + c]
                                   : (double)((const float *)in_img)[srow + c];
        }
    }
    for (uint32_t r = 0U; r < n; ++r) {
        for (uint32_t u = 0U; u < n; ++u) {
            double acc = 0.0;
            for (uint32_t c = 0U; c < n; ++c) {
                acc += tile[r * n + c] * mat_t[c * n + u];
            }
            temp[r * n + u] = acc;
        }
    }
    for (uint32_t v = 0U; v < n; ++v) {
        for (uint32_t u = 0U; u < n; ++u) {
            double acc = 0.0;
            for (uint32_t r = 0U; r < n; ++r) {
                acc += mat_t[r * n + v] * temp[r * n + u];
            }
            out_tile[v * n + u] = acc;
        }
    }
}

static bool dct_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                        char *err, size_t err_size)
{
    static const uint32_t dim_presets[4] = {1024U, 4096U, 8192U, 16384U};
    const uint32_t def = dim_presets[cfg->size];
    const uint32_t width = cfg->conv_width != 0U ? cfg->conv_width : def;
    const uint32_t height = cfg->conv_height != 0U ? cfg->conv_height : def;
    const uint32_t block_size = cfg->dct_block_size != 0U ? cfg->dct_block_size : 8U;
    if (block_size != 8U && block_size != 16U && block_size != 32U) {
        snprintf(err, err_size, "dct_block_size must be 8, 16, or 32 (got %u)", block_size);
        return false;
    }
    if (width == 0U || height == 0U || (width % block_size) != 0U ||
        (height % block_size) != 0U) {
        snprintf(err, err_size, "image dimensions %u x %u must be positive multiples of %u",
                 width, height, block_size);
        return false;
    }
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t pixels = 0U;
    uint64_t image_bytes = 0U;
    if (!bench_mul_u64(width, height, &pixels) ||
        !bench_mul_u64(pixels, elem, &image_bytes) ||
        image_bytes > SIZE_MAX) {
        snprintf(err, err_size, "image dimensions overflow");
        return false;
    }
    const uint64_t mat_bytes = (uint64_t)block_size * (uint64_t)block_size * elem;

    dct_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->width = width;
    ctx->height = height;
    ctx->block_size = block_size;
    ctx->blocks_x = width / block_size;
    ctx->blocks_y = height / block_size;
    ctx->pixels = pixels;
    ctx->fp64 = fp64;
    ctx->image_bytes = image_bytes;
    ctx->mat_bytes = mat_bytes;
    ctx->input = malloc((size_t)image_bytes);
    ctx->mat_fwd = malloc((size_t)mat_bytes);
    if (ctx->input == NULL || ctx->mat_fwd == NULL) {
        free(ctx->input);
        free(ctx->mat_fwd);
        free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    dct_bench_build_tables(block_size, ctx->mat_fwd_f64, ctx->mat_inv_f64);
    const uint32_t nn = block_size * block_size;
    if (fp64) {
        memcpy(ctx->mat_fwd, ctx->mat_fwd_f64, (size_t)mat_bytes);
    } else {
        float *mf = ctx->mat_fwd;
        for (uint32_t i = 0U; i < nn; ++i) {
            mf[i] = (float)ctx->mat_fwd_f64[i];
        }
    }

    uint64_t rng = cfg->seed ^ 0xDC72D000ULL;
    for (uint64_t i = 0U; i < pixels; ++i) {
        const double v = 2.0 * bench_rand_unit(&rng) - 1.0;
        if (fp64) {
            ((double *)ctx->input)[i] = v;
        } else {
            ((float *)ctx->input)[i] = (float)v;
        }
    }

    if (pixels <= (4096ULL * 4096ULL)) {
        ctx->ref_out = malloc((size_t)image_bytes);
        if (ctx->ref_out != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            dct_mt_arg arg = {ctx, ctx->ref_out};
            if (pool != NULL) {
                bench_pool_parallel_for(pool, ctx->blocks_y, dct_mt_slice, &arg);
                bench_pool_destroy(pool);
            } else {
                dct_mt_slice(&arg, 0U, ctx->blocks_y, 0U);
            }
        }
    }

    snprintf(info->description, sizeof(info->description),
             "%u x %u 2D Block DCT-II (%ux%u blocks)",
             width, height, block_size, block_size);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)pixels * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MPix/s");
    info->secondary_work = 2.0 * (double)pixels * (2.0 * (double)block_size) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = image_bytes + mat_bytes;
    info->output_host_bytes = image_bytes;
    *bench_ctx = ctx;
    return true;
}

static void dct_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    dct_bench_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->out);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_in);
        raw_vk_buffer_destroy(be->vk, be->vk_mat);
        raw_vk_buffer_destroy(be->vk, be->vk_out);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_in);
        sulfur_buffer_destroy(be->sc_mat);
        sulfur_buffer_destroy(be->sc_out);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool dct_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                             bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const dct_bench_ctx *ctx = raw_ctx;
    dct_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    be->out = malloc((size_t)ctx->image_bytes);
    if (be->out == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->image_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            dct_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->pixels > UINT32_MAX ||
            ctx->image_bytes > vinfo.max_storage_range ||
            ctx->blocks_x > vinfo.max_workgroups[0] ||
            ctx->blocks_y > vinfo.max_workgroups[1]) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "image exceeds raw Vulkan device limits");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_dct_fp64_spirv
                                    : (const void *)bench_dct_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_dct_fp64_spirv)
                                        : sizeof(bench_dct_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->image_bytes, true, &be->vk_in) ||
            !raw_vk_buffer_create(be->vk, ctx->mat_bytes, true, &be->vk_mat) ||
            !raw_vk_buffer_create(be->vk, ctx->image_bytes, true, &be->vk_out) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 3U, sizeof(dct_bench_push),
                                    &be->vk_pipe)) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->image_bytes * 2U + ctx->mat_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            dct_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        if (ctx->pixels > UINT32_MAX ||
            ctx->image_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->blocks_x > sinfo.limits.max_workgroup_count[0] ||
            ctx->blocks_y > sinfo.limits.max_workgroup_count[1]) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "image exceeds Sulfur compute device limits");
            return false;
        }
        const sulfur_compute_binding_description descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {64U, 1U, 1U};
        const uint32_t elem = ctx->fp64 ? (uint32_t)sizeof(double) : (uint32_t)sizeof(float);
        const void *spv = ctx->fp64 ? (const void *)bench_dct_fp64_spirv
                                    : (const void *)bench_dct_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_dct_fp64_spirv)
                                        : sizeof(bench_dct_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->image_bytes, &be->sc_in) ||
            !sulfur_bench_buffer_create(be->sc, ctx->mat_bytes, &be->sc_mat) ||
            !sulfur_bench_buffer_create(be->sc, ctx->image_bytes, &be->sc_out) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 3U, sizeof(dct_bench_push),
                                          local, 2048U * elem, ctx->fp64, &be->sc_pipe)) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->image_bytes * 2U + ctx->mat_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            dct_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool dct_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                         bench_run_timing *timing, char *err, size_t err_size)
{
    const dct_bench_ctx *ctx = raw_ctx;
    dct_bench_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        dct_mt_arg arg = {ctx, be->out};
        dct_mt_slice(&arg, 0U, ctx->blocks_y, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        dct_mt_arg arg = {ctx, be->out};
        bench_pool_parallel_for(be->pool, ctx->blocks_y, dct_mt_slice, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    const dct_bench_push push = {
        .width = ctx->width,
        .block_size = ctx->block_size,
        .blocks_x = ctx->blocks_x,
        .blocks_y = ctx->blocks_y,
    };
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_in, ctx->input, ctx->image_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_mat, ctx->mat_fwd, ctx->mat_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        raw_vk_buffer *bufs[3] = {be->vk_in, be->vk_mat, be->vk_out};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe,
            .buffers = bufs,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {ctx->blocks_x, ctx->blocks_y, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_out, be->out, ctx->image_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_in, ctx->input, ctx->image_bytes,
                                 &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_mat, ctx->mat_fwd, ctx->mat_bytes,
                                 &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        sulfur_buffer *bufs[3] = {be->sc_in, be->sc_mat, be->sc_out};
        const uint64_t sizes[3] = {ctx->image_bytes, ctx->mat_bytes, ctx->image_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe,
            .buffers = bufs,
            .sizes = sizes,
            .buffer_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {ctx->blocks_x, ctx->blocks_y, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_out, be->out, ctx->image_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_dct2d_block_f64(be->math_ctx, ctx->input, be->out, ctx->width, ctx->height,
                                     ctx->block_size, SULFUR_DCT_FORWARD)
            : sulfur_dct2d_block_f32(be->math_ctx, ctx->input, be->out, ctx->width, ctx->height,
                                     ctx->block_size, SULFUR_DCT_FORWARD);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_dct2d_block: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void dct_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                       bench_verify_info *out)
{
    (void)backend;
    const dct_bench_ctx *ctx = raw_ctx;
    const dct_bench_be *be = raw_be;
    const uint32_t n = ctx->block_size;
    const double tol = ctx->fp64 ? 1.0e-10 : 1.0e-3;
    double max_abs = 0.0;
    double max_rel = 0.0;
    double max_recon = 0.0;
    bool ok = true;

    for (uint64_t i = 0U; i < ctx->pixels; ++i) {
        const double g = ctx->fp64 ? ((const double *)be->out)[i]
                                   : (double)((const float *)be->out)[i];
        if (!isfinite(g)) {
            ok = false;
            break;
        }
        if (ctx->ref_out != NULL) {
            const double r = ctx->fp64 ? ((const double *)ctx->ref_out)[i]
                                       : (double)((const float *)ctx->ref_out)[i];
            const double e = fabs(g - r);
            const double rel = e / (fabs(r) + 1.0);
            if (e > max_abs) {
                max_abs = e;
            }
            if (rel > max_rel) {
                max_rel = rel;
            }
            if (e > tol * (1.0 + fabs(r))) {
                ok = false;
            }
        }
    }

    if (ok) {
        const uint64_t total_blocks = (uint64_t)ctx->blocks_x * (uint64_t)ctx->blocks_y;
        const uint32_t sample_blocks = total_blocks <= 256ULL ? (uint32_t)total_blocks : 128U;
        uint64_t rng = ctx->cfg.seed ^ 0xDC74EC0FULL;
        double ref_tile[1024];
        double recon_tile[1024];
        for (uint32_t s = 0U; s < sample_blocks; ++s) {
            uint32_t bx = 0U;
            uint32_t by = 0U;
            if (total_blocks <= 256ULL) {
                bx = s % ctx->blocks_x;
                by = s / ctx->blocks_x;
            } else if (s < 4U) {
                bx = (s & 1U) != 0U ? ctx->blocks_x - 1U : 0U;
                by = (s & 2U) != 0U ? ctx->blocks_y - 1U : 0U;
            } else {
                bx = (uint32_t)(bench_splitmix64(&rng) % ctx->blocks_x);
                by = (uint32_t)(bench_splitmix64(&rng) % ctx->blocks_y);
            }
            const uint32_t base_y = by * n;
            const uint32_t base_x = bx * n;
            if (ctx->ref_out == NULL) {
                dct_verify_block_f64(ctx->input, ctx->fp64, ctx->width, bx, by, n,
                                     ctx->mat_fwd_f64, ref_tile);
                for (uint32_t r = 0U; r < n; ++r) {
                    const size_t row = (size_t)(base_y + r) * (size_t)ctx->width + (size_t)base_x;
                    for (uint32_t c = 0U; c < n; ++c) {
                        const double g = ctx->fp64 ? ((const double *)be->out)[row + c]
                                                   : (double)((const float *)be->out)[row + c];
                        const double ref = ref_tile[r * n + c];
                        const double e = fabs(g - ref);
                        const double rel = e / (fabs(ref) + 1.0);
                        if (e > max_abs) {
                            max_abs = e;
                        }
                        if (rel > max_rel) {
                            max_rel = rel;
                        }
                        if (e > tol * (1.0 + fabs(ref))) {
                            ok = false;
                        }
                    }
                }
            }
            dct_verify_block_f64(be->out, ctx->fp64, ctx->width, bx, by, n,
                                 ctx->mat_inv_f64, recon_tile);
            for (uint32_t r = 0U; r < n; ++r) {
                const size_t row = (size_t)(base_y + r) * (size_t)ctx->width + (size_t)base_x;
                for (uint32_t c = 0U; c < n; ++c) {
                    const double orig = ctx->fp64 ? ((const double *)ctx->input)[row + c]
                                                  : (double)((const float *)ctx->input)[row + c];
                    const double e = fabs(recon_tile[r * n + c] - orig);
                    if (e > max_recon) {
                        max_recon = e;
                    }
                    if (e > tol * (1.0 + fabs(orig))) {
                        ok = false;
                    }
                }
            }
        }
    }

    out->passed = ok;
    out->max_abs_err = max_abs > max_recon ? max_abs : max_recon;
    out->max_rel_err = max_rel;
    snprintf(out->summary, sizeof(out->summary), "max_abs=%.2e, recon=%.2e", max_abs, max_recon);
}

static void dct_destroy(void *raw_ctx)
{
    dct_bench_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->input);
    free(ctx->mat_fwd);
    free(ctx->ref_out);
    free(ctx);
}

const bench_descriptor *bench_dct_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "dct",
        .title = "2D Block DCT-II / DCT-III",
        .discipline = "Signal / Image Processing",
        .size_summary = "small=1024^2, medium=4096^2, large=8192^2, extreme=16384^2 (block=8)",
        .prepare = dct_prepare,
        .init_backend = dct_init_backend,
        .run_once = dct_run_once,
        .verify = dct_verify,
        .cleanup_backend = dct_cleanup_backend,
        .destroy = dct_destroy,
    };
    return &desc;
}
