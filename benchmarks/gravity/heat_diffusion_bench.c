#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/gravity/heat_diffusion_fp32.inc"
#include "benchmarks/gravity/heat_diffusion_fp64.inc"

typedef struct heat_push_f32 {
    uint32_t width;
    uint32_t row_start;
    uint32_t row_count;
    uint32_t global_height;
    uint32_t halo_top;
    uint32_t halo_bottom;
    uint32_t boundary_mode;
    uint32_t pad0;
    float rx;
    float ry;
} heat_push_f32;

typedef struct heat_push_f64 {
    uint32_t width;
    uint32_t row_start;
    uint32_t row_count;
    uint32_t global_height;
    uint32_t halo_top;
    uint32_t halo_bottom;
    uint32_t boundary_mode;
    uint32_t pad0;
    double rx;
    double ry;
} heat_push_f64;

typedef struct heat_ctx {
    bench_config cfg;
    uint32_t width;
    uint32_t height;
    uint32_t steps;
    sulfur_heat_boundary boundary;
    bool fp64;
    double alpha;
    double dx;
    double dy;
    double dt;
    double rx;
    double ry;
    uint64_t pixels;
    uint64_t grid_bytes;
    double init_energy;
    void *initial;
    void *ref_out;
    uint32_t patch_x0;
    uint32_t patch_y0;
    uint32_t patch_dim;
    void *ref_patch;
} heat_ctx;

typedef struct heat_be {
    void *out;
    void *tmp;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_buf[2];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_buf[2];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} heat_be;

typedef struct heat_mt_arg {
    const heat_ctx *ctx;
    const void *src;
    void *dst;
} heat_mt_arg;

static void heat_step_rows_f32(const float *src, float *dst, uint32_t width, uint32_t height,
                               uint32_t y_begin, uint32_t y_end, float rx, float ry,
                               sulfur_heat_boundary boundary)
{
    const size_t w = width;
    for (uint32_t y = y_begin; y < y_end; ++y) {
        const size_t row = (size_t)y * w;
        const bool is_y_edge = (y == 0U || y + 1U == height);
        if (boundary == SULFUR_HEAT_BC_DIRICHLET && is_y_edge) {
            memcpy(&dst[row], &src[row], w * sizeof(float));
            continue;
        }
        const size_t up_row = (size_t)(y > 0U ? y - 1U : 0U) * w;
        const size_t dn_row = (size_t)(y + 1U < height ? y + 1U : height - 1U) * w;
        if (boundary == SULFUR_HEAT_BC_DIRICHLET) {
            dst[row] = src[row];
            dst[row + w - 1U] = src[row + w - 1U];
        } else {
            const float c0 = src[row];
            dst[row] = c0 + rx * (src[row + 1U] - c0) +
                       ry * ((src[up_row] - c0) + (src[dn_row] - c0));
            const float cn = src[row + w - 1U];
            dst[row + w - 1U] = cn + rx * (src[row + w - 2U] - cn) +
                                ry * ((src[up_row + w - 1U] - cn) + (src[dn_row + w - 1U] - cn));
        }
        for (uint32_t x = 1U; x + 1U < width; ++x) {
            const float c = src[row + x];
            dst[row + x] = c +
                           rx * ((src[row + x - 1U] - c) + (src[row + x + 1U] - c)) +
                           ry * ((src[up_row + x] - c) + (src[dn_row + x] - c));
        }
    }
}

static void heat_step_rows_f64(const double *src, double *dst, uint32_t width, uint32_t height,
                               uint32_t y_begin, uint32_t y_end, double rx, double ry,
                               sulfur_heat_boundary boundary)
{
    const size_t w = width;
    for (uint32_t y = y_begin; y < y_end; ++y) {
        const size_t row = (size_t)y * w;
        const bool is_y_edge = (y == 0U || y + 1U == height);
        if (boundary == SULFUR_HEAT_BC_DIRICHLET && is_y_edge) {
            memcpy(&dst[row], &src[row], w * sizeof(double));
            continue;
        }
        const size_t up_row = (size_t)(y > 0U ? y - 1U : 0U) * w;
        const size_t dn_row = (size_t)(y + 1U < height ? y + 1U : height - 1U) * w;
        if (boundary == SULFUR_HEAT_BC_DIRICHLET) {
            dst[row] = src[row];
            dst[row + w - 1U] = src[row + w - 1U];
        } else {
            const double c0 = src[row];
            dst[row] = c0 + rx * (src[row + 1U] - c0) +
                       ry * ((src[up_row] - c0) + (src[dn_row] - c0));
            const double cn = src[row + w - 1U];
            dst[row + w - 1U] = cn + rx * (src[row + w - 2U] - cn) +
                                ry * ((src[up_row + w - 1U] - cn) + (src[dn_row + w - 1U] - cn));
        }
        for (uint32_t x = 1U; x + 1U < width; ++x) {
            const double c = src[row + x];
            dst[row + x] = c +
                           rx * ((src[row + x - 1U] - c) + (src[row + x + 1U] - c)) +
                           ry * ((src[up_row + x] - c) + (src[dn_row + x] - c));
        }
    }
}

static void heat_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const heat_mt_arg *arg = raw;
    const heat_ctx *ctx = arg->ctx;
    if (ctx->fp64) {
        heat_step_rows_f64(arg->src, arg->dst, ctx->width, ctx->height,
                           (uint32_t)begin, (uint32_t)end, ctx->rx, ctx->ry, ctx->boundary);
    } else {
        heat_step_rows_f32(arg->src, arg->dst, ctx->width, ctx->height,
                           (uint32_t)begin, (uint32_t)end, (float)ctx->rx, (float)ctx->ry,
                           ctx->boundary);
    }
}

static void heat_destroy(void *raw_ctx)
{
    heat_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->initial);
    free(ctx->ref_out);
    free(ctx->ref_patch);
    free(ctx);
}

static bool heat_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                         char *err, size_t err_size)
{
    static const uint32_t dim_presets[4] = {256U, 1024U, 4096U, 8192U};
    static const uint32_t step_presets[4] = {50U, 50U, 20U, 10U};
    const uint32_t def_dim = dim_presets[cfg->size];
    const uint32_t width = cfg->conv_width != 0U ? cfg->conv_width : def_dim;
    const uint32_t height = cfg->conv_height != 0U ? cfg->conv_height : def_dim;
    const uint32_t steps = cfg->gravity_steps != 0U ? cfg->gravity_steps : step_presets[cfg->size];
    if (width < 3U || height < 3U) {
        snprintf(err, err_size, "heat-diffusion requires width >= 3 and height >= 3");
        return false;
    }
    if (cfg->heat_bc > 1U) {
        snprintf(err, err_size, "invalid heat boundary mode %u (0=dirichlet, 1=neumann)",
                 cfg->heat_bc);
        return false;
    }
    const sulfur_heat_boundary boundary = (sulfur_heat_boundary)cfg->heat_bc;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem_sz = fp64 ? sizeof(double) : sizeof(float);

    uint64_t pixels = 0U;
    uint64_t grid_bytes = 0U;
    if (!bench_mul_u64(width, height, &pixels) || !bench_mul_u64(pixels, elem_sz, &grid_bytes) ||
        grid_bytes > SIZE_MAX) {
        snprintf(err, err_size, "grid dimensions overflow");
        return false;
    }

    heat_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->width = width;
    ctx->height = height;
    ctx->steps = steps;
    ctx->boundary = boundary;
    ctx->fp64 = fp64;
    ctx->alpha = 0.125;
    ctx->dx = 1.0;
    ctx->dy = 1.0;
    ctx->dt = 1.0;
    ctx->rx = 0.125;
    ctx->ry = 0.125;
    ctx->pixels = pixels;
    ctx->grid_bytes = grid_bytes;
    ctx->initial = malloc((size_t)grid_bytes);
    if (ctx->initial == NULL) {
        heat_destroy(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x4EA7D1FFULL;
    const double cx = (double)(width - 1U) * 0.5;
    const double cy = (double)(height - 1U) * 0.5;
    const double inv_sx = 1.0 / fmax(1.0, (double)width * 0.15);
    const double inv_sy = 1.0 / fmax(1.0, (double)height * 0.15);
    long double energy = 0.0L;
    for (uint32_t y = 0U; y < height; ++y) {
        const double ny = ((double)y - cy) * inv_sy;
        const size_t row = (size_t)y * width;
        for (uint32_t x = 0U; x < width; ++x) {
            const bool border = (x == 0U || x + 1U == width || y == 0U || y + 1U == height);
            double val = 0.0;
            if (boundary == SULFUR_HEAT_BC_DIRICHLET && border) {
                val = 0.0;
            } else {
                const double nx = ((double)x - cx) * inv_sx;
                val = 100.0 * exp(-0.5 * (nx * nx + ny * ny)) +
                      1.0 + 4.0 * bench_rand_unit(&rng);
            }
            if (fp64) {
                ((double *)ctx->initial)[row + x] = val;
                energy += (long double)val;
            } else {
                const float fv = (float)val;
                ((float *)ctx->initial)[row + x] = fv;
                energy += (long double)fv;
            }
        }
    }
    ctx->init_energy = (double)energy;

    if (pixels <= (4096ULL * 4096ULL)) {
        ctx->ref_out = malloc((size_t)grid_bytes);
        void *tmp = malloc((size_t)grid_bytes);
        if (ctx->ref_out != NULL && tmp != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            const void *cur = ctx->initial;
            void *dst = (steps & 1U) != 0U ? ctx->ref_out : tmp;
            for (uint32_t s = 0U; s < steps; ++s) {
                heat_mt_arg arg = {ctx, cur, dst};
                if (pool != NULL) {
                    bench_pool_parallel_for(pool, height, heat_slice, &arg);
                } else {
                    heat_slice(&arg, 0U, height, 0U);
                }
                cur = dst;
                dst = (dst == ctx->ref_out) ? tmp : ctx->ref_out;
            }
            if (cur != ctx->ref_out) {
                memcpy(ctx->ref_out, cur, (size_t)grid_bytes);
            }
            bench_pool_destroy(pool);
        } else {
            free(ctx->ref_out);
            ctx->ref_out = NULL;
        }
        free(tmp);
    } else if (steps <= 64U && width > 32U + 2U * steps && height > 32U + 2U * steps) {
        const uint32_t pdim = 32U;
        const uint32_t halo = steps;
        const uint32_t wdim = pdim + 2U * halo;
        const uint32_t x0 = (width - pdim) / 2U;
        const uint32_t y0 = (height - pdim) / 2U;
        const size_t wbytes = (size_t)wdim * wdim * (size_t)elem_sz;
        const size_t pbytes = (size_t)pdim * pdim * (size_t)elem_sz;
        void *wa = malloc(wbytes);
        void *wb = malloc(wbytes);
        ctx->ref_patch = malloc(pbytes);
        if (wa != NULL && wb != NULL && ctx->ref_patch != NULL) {
            ctx->patch_x0 = x0;
            ctx->patch_y0 = y0;
            ctx->patch_dim = pdim;
            for (uint32_t wy = 0U; wy < wdim; ++wy) {
                const size_t src_off = ((size_t)(y0 - halo + wy) * width + (x0 - halo)) *
                                       (size_t)elem_sz;
                const size_t dst_off = (size_t)wy * wdim * (size_t)elem_sz;
                memcpy((char *)wa + dst_off, (const char *)ctx->initial + src_off,
                       (size_t)wdim * (size_t)elem_sz);
            }
            void *cur = wa;
            void *dst = wb;
            for (uint32_t s = 0U; s < steps; ++s) {
                if (fp64) {
                    heat_step_rows_f64(cur, dst, wdim, wdim, 0U, wdim, ctx->rx, ctx->ry,
                                       SULFUR_HEAT_BC_DIRICHLET);
                } else {
                    heat_step_rows_f32(cur, dst, wdim, wdim, 0U, wdim,
                                       (float)ctx->rx, (float)ctx->ry,
                                       SULFUR_HEAT_BC_DIRICHLET);
                }
                void *t = cur;
                cur = dst;
                dst = t;
            }
            for (uint32_t py = 0U; py < pdim; ++py) {
                const size_t src_off = ((size_t)(halo + py) * wdim + halo) * (size_t)elem_sz;
                const size_t dst_off = (size_t)py * pdim * (size_t)elem_sz;
                memcpy((char *)ctx->ref_patch + dst_off, (const char *)cur + src_off,
                       (size_t)pdim * (size_t)elem_sz);
            }
        } else {
            free(ctx->ref_patch);
            ctx->ref_patch = NULL;
        }
        free(wa);
        free(wb);
    }

    snprintf(info->description, sizeof(info->description),
             "%u x %u x %u steps (%s BC, alpha=%.3g)",
             width, height, steps,
             boundary == SULFUR_HEAT_BC_NEUMANN ? "Neumann" : "Dirichlet",
             ctx->alpha);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)pixels * (double)steps * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GCell/s");
    info->secondary_work = 8.0 * (double)pixels * (double)steps * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = grid_bytes;
    info->output_host_bytes = grid_bytes;
    *bench_ctx = ctx;
    return true;
}

static void heat_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    heat_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->out);
    free(be->tmp);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_buf[0]);
        raw_vk_buffer_destroy(be->vk, be->vk_buf[1]);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_buf[0]);
        sulfur_buffer_destroy(be->sc_buf[1]);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool heat_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                              bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const heat_ctx *ctx = raw_ctx;
    heat_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    be->out = malloc((size_t)ctx->grid_bytes);
    if (be->out == NULL) {
        heat_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->grid_bytes;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->tmp = malloc((size_t)ctx->grid_bytes);
        if (be->tmp == NULL) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "scratch allocation failed");
            return false;
        }
        init_info->host_bytes += ctx->grid_bytes;
        if (backend == BENCH_BACKEND_NATIVE_MULTI) {
            be->pool = bench_pool_create(ctx->cfg.threads);
            if (be->pool == NULL) {
                heat_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "thread pool failed");
                return false;
            }
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            heat_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const uint32_t wg_x = (ctx->width - 1U) / 16U + 1U;
        const uint32_t wg_y = (ctx->height - 1U) / 16U + 1U;
        if (ctx->grid_bytes > vinfo.max_storage_range ||
            wg_x > vinfo.max_workgroups[0] || wg_y > vinfo.max_workgroups[1]) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "grid exceeds Vulkan device limits");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_heat_diffusion_fp64_spirv
                                    : (const void *)bench_heat_diffusion_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_heat_diffusion_fp64_spirv)
                                        : sizeof(bench_heat_diffusion_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(heat_push_f64)
                                       : (uint32_t)sizeof(heat_push_f32);
        if (!raw_vk_buffer_create(be->vk, ctx->grid_bytes, true, &be->vk_buf[0]) ||
            !raw_vk_buffer_create(be->vk, ctx->grid_bytes, true, &be->vk_buf[1]) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 2U, psz, &be->vk_pipe)) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->grid_bytes * 2U;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            heat_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const uint32_t wg_x = (ctx->width - 1U) / 16U + 1U;
        const uint32_t wg_y = (ctx->height - 1U) / 16U + 1U;
        if (ctx->grid_bytes > sinfo.limits.max_storage_buffer_range ||
            wg_x > sinfo.limits.max_workgroup_count[0] ||
            wg_y > sinfo.limits.max_workgroup_count[1]) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "grid exceeds Sulfur device limits");
            return false;
        }
        const sulfur_compute_binding_description descs[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {16U, 16U, 1U};
        const uint32_t smem = (uint32_t)(18U * 18U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_heat_diffusion_fp64_spirv
                                    : (const void *)bench_heat_diffusion_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_heat_diffusion_fp64_spirv)
                                        : sizeof(bench_heat_diffusion_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(heat_push_f64)
                                       : (uint32_t)sizeof(heat_push_f32);
        if (!sulfur_bench_buffer_create(be->sc, ctx->grid_bytes, &be->sc_buf[0]) ||
            !sulfur_bench_buffer_create(be->sc, ctx->grid_bytes, &be->sc_buf[1]) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 2U, psz, local, smem,
                                          ctx->fp64, &be->sc_pipe)) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->grid_bytes * 2U;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            heat_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool heat_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_run_timing *timing, char *err, size_t err_size)
{
    const heat_ctx *ctx = raw_ctx;
    heat_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        const void *cur = ctx->initial;
        void *dst = (ctx->steps & 1U) != 0U ? be->out : be->tmp;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            heat_mt_arg arg = {ctx, cur, dst};
            heat_slice(&arg, 0U, ctx->height, 0U);
            cur = dst;
            dst = (dst == be->out) ? be->tmp : be->out;
        }
        if (cur != be->out) {
            memcpy(be->out, cur, (size_t)ctx->grid_bytes);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const void *cur = ctx->initial;
        void *dst = (ctx->steps & 1U) != 0U ? be->out : be->tmp;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            heat_mt_arg arg = {ctx, cur, dst};
            bench_pool_parallel_for(be->pool, ctx->height, heat_slice, &arg);
            cur = dst;
            dst = (dst == be->out) ? be->tmp : be->out;
        }
        if (cur != be->out) {
            memcpy(be->out, cur, (size_t)ctx->grid_bytes);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_buf[0], ctx->initial, ctx->grid_bytes,
                           &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const heat_push_f32 pf32 = {
            .width = ctx->width,
            .row_start = 0U,
            .row_count = ctx->height,
            .global_height = ctx->height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)ctx->boundary,
            .pad0 = 0U,
            .rx = (float)ctx->rx,
            .ry = (float)ctx->ry,
        };
        const heat_push_f64 pf64 = {
            .width = ctx->width,
            .row_start = 0U,
            .row_count = ctx->height,
            .global_height = ctx->height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)ctx->boundary,
            .pad0 = 0U,
            .rx = ctx->rx,
            .ry = ctx->ry,
        };
        const void *push = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32;
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32);
        const uint32_t wg_x = (ctx->width - 1U) / 16U + 1U;
        const uint32_t wg_y = (ctx->height - 1U) / 16U + 1U;
        raw_vk_dispatch_step *steps = calloc(ctx->steps, sizeof(*steps));
        raw_vk_buffer *(*bufs)[2] = calloc(ctx->steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps);
            free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        uint32_t cur = 0U;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            const uint32_t nxt = cur ^ 1U;
            bufs[s][0] = be->vk_buf[cur];
            bufs[s][1] = be->vk_buf[nxt];
            steps[s] = (raw_vk_dispatch_step){
                .pipeline = be->vk_pipe,
                .buffers = bufs[s],
                .buffer_count = 2U,
                .push_constants = push,
                .push_constant_size = psz,
                .workgroups = {wg_x, wg_y, 1U},
            };
            cur = nxt;
        }
        const bool ok = raw_vk_execute_steps(be->vk, steps, ctx->steps,
                                             &timing->compute_host_s, &timing->compute_device_s);
        free(steps);
        free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_buf[cur], be->out, ctx->grid_bytes,
                             &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_buf[0], ctx->initial, ctx->grid_bytes,
                                 &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const heat_push_f32 pf32 = {
            .width = ctx->width,
            .row_start = 0U,
            .row_count = ctx->height,
            .global_height = ctx->height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)ctx->boundary,
            .pad0 = 0U,
            .rx = (float)ctx->rx,
            .ry = (float)ctx->ry,
        };
        const heat_push_f64 pf64 = {
            .width = ctx->width,
            .row_start = 0U,
            .row_count = ctx->height,
            .global_height = ctx->height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)ctx->boundary,
            .pad0 = 0U,
            .rx = ctx->rx,
            .ry = ctx->ry,
        };
        const void *push = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32;
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32);
        const uint32_t wg_x = (ctx->width - 1U) / 16U + 1U;
        const uint32_t wg_y = (ctx->height - 1U) / 16U + 1U;
        const uint64_t sizes[2] = {ctx->grid_bytes, ctx->grid_bytes};
        sulfur_bench_step *steps = calloc(ctx->steps, sizeof(*steps));
        sulfur_buffer *(*bufs)[2] = calloc(ctx->steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps);
            free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        uint32_t cur = 0U;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            const uint32_t nxt = cur ^ 1U;
            bufs[s][0] = be->sc_buf[cur];
            bufs[s][1] = be->sc_buf[nxt];
            steps[s] = (sulfur_bench_step){
                .pipe = &be->sc_pipe,
                .buffers = bufs[s],
                .sizes = sizes,
                .buffer_count = 2U,
                .push_constants = push,
                .push_constant_size = psz,
                .workgroups = {wg_x, wg_y, 1U},
            };
            cur = nxt;
        }
        const bool ok = sulfur_bench_execute_steps(steps, ctx->steps, &timing->compute_host_s,
                                                   &timing->compute_device_s,
                                                   &timing->has_device_time);
        free(steps);
        free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_buf[cur], be->out, ctx->grid_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_heat_diffusion_2d_f64(be->math_ctx, ctx->initial, be->out,
                                           ctx->width, ctx->height, ctx->alpha,
                                           ctx->dx, ctx->dy, ctx->dt, ctx->steps, ctx->boundary)
            : sulfur_heat_diffusion_2d_f32(be->math_ctx, ctx->initial, be->out,
                                           ctx->width, ctx->height, (float)ctx->alpha,
                                           (float)ctx->dx, (float)ctx->dy, (float)ctx->dt,
                                           ctx->steps, ctx->boundary);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_heat_diffusion_2d: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void heat_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_verify_info *out)
{
    (void)backend;
    const heat_ctx *ctx = raw_ctx;
    const heat_be *be = raw_be;
    const double tol = ctx->fp64 ? 1.0e-10 : 5.0e-4;
    double max_abs = 0.0;
    double max_rel = 0.0;
    bool ok = true;
    long double final_energy = 0.0L;

    for (uint32_t y = 0U; y < ctx->height && ok; ++y) {
        const size_t row = (size_t)y * ctx->width;
        for (uint32_t x = 0U; x < ctx->width; ++x) {
            const size_t idx = row + x;
            const double val = ctx->fp64 ? ((const double *)be->out)[idx]
                                         : (double)((const float *)be->out)[idx];
            if (!isfinite(val)) {
                ok = false;
                break;
            }
            final_energy += (long double)val;
            if (ctx->boundary == SULFUR_HEAT_BC_DIRICHLET &&
                (x == 0U || x + 1U == ctx->width || y == 0U || y + 1U == ctx->height)) {
                const double iv = ctx->fp64 ? ((const double *)ctx->initial)[idx]
                                            : (double)((const float *)ctx->initial)[idx];
                if (fabs(val - iv) > (ctx->fp64 ? 1.0e-12 : 1.0e-6)) {
                    ok = false;
                    break;
                }
            }
            if (ctx->ref_out != NULL) {
                const double rv = ctx->fp64 ? ((const double *)ctx->ref_out)[idx]
                                            : (double)((const float *)ctx->ref_out)[idx];
                const double ae = fabs(val - rv);
                const double re = ae / fmax(1.0, fabs(rv));
                if (ae > max_abs) {
                    max_abs = ae;
                }
                if (re > max_rel) {
                    max_rel = re;
                }
                if (ae > tol && re > tol) {
                    ok = false;
                }
            }
        }
    }

    if (ok && ctx->ref_out == NULL && ctx->ref_patch != NULL) {
        for (uint32_t py = 0U; py < ctx->patch_dim && ok; ++py) {
            for (uint32_t px = 0U; px < ctx->patch_dim; ++px) {
                const size_t gidx = (size_t)(ctx->patch_y0 + py) * ctx->width +
                                    (ctx->patch_x0 + px);
                const size_t pidx = (size_t)py * ctx->patch_dim + px;
                const double val = ctx->fp64 ? ((const double *)be->out)[gidx]
                                             : (double)((const float *)be->out)[gidx];
                const double rv = ctx->fp64 ? ((const double *)ctx->ref_patch)[pidx]
                                            : (double)((const float *)ctx->ref_patch)[pidx];
                const double ae = fabs(val - rv);
                const double re = ae / fmax(1.0, fabs(rv));
                if (ae > max_abs) {
                    max_abs = ae;
                }
                if (re > max_rel) {
                    max_rel = re;
                }
                if (ae > tol && re > tol) {
                    ok = false;
                }
            }
        }
    }

    const double energy_drift = fabs((double)final_energy - ctx->init_energy) /
                                fmax(1.0, fabs(ctx->init_energy));
    if (ok) {
        if (ctx->boundary == SULFUR_HEAT_BC_NEUMANN) {
            if (energy_drift > (ctx->fp64 ? 1.0e-11 : 1.0e-4)) {
                ok = false;
            }
        } else if (ctx->steps > 0U) {
            if (!((double)final_energy < ctx->init_energy)) {
                ok = false;
            }
        }
    }

    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    if (ctx->boundary == SULFUR_HEAT_BC_NEUMANN) {
        snprintf(out->summary, sizeof(out->summary),
                 "max_abs=%.2e max_rel=%.2e energy_drift=%.2e",
                 max_abs, max_rel, energy_drift);
    } else {
        snprintf(out->summary, sizeof(out->summary),
                 "max_abs=%.2e max_rel=%.2e decay=%.4f%%",
                 max_abs, max_rel,
                 100.0 * (ctx->init_energy - (double)final_energy) /
                     fmax(1.0, fabs(ctx->init_energy)));
    }
}

const bench_descriptor *bench_heat_diffusion_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "heat-diffusion",
        .title = "2D Explicit Finite-Difference Heat Diffusion",
        .discipline = "Physics",
        .size_summary = "small=256x256x50, medium=1024x1024x50, large=4096x4096x20, extreme=8192x8192x10",
        .prepare = heat_prepare,
        .init_backend = heat_init_backend,
        .run_once = heat_run_once,
        .verify = heat_verify,
        .cleanup_backend = heat_cleanup_backend,
        .destroy = heat_destroy,
    };
    return &desc;
}
