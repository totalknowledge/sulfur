#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/intersection/ray_triangle_fp32.inc"
#include "benchmarks/intersection/ray_triangle_fp64.inc"

typedef struct ray_gpu_f32 { float origin[4]; float dir[4]; } ray_gpu_f32;
typedef struct ray_gpu_f64 { double origin[4]; double dir[4]; } ray_gpu_f64;
typedef struct tri_gpu_f32 { float v0[4]; float e1[4]; float e2[4]; } tri_gpu_f32;
typedef struct tri_gpu_f64 { double v0[4]; double e1[4]; double e2[4]; } tri_gpu_f64;
typedef struct hit_gpu_f32 {
    float t, u, v, pad;
    uint32_t hit_count, closest, pad2, pad3;
} hit_gpu_f32;
typedef struct hit_gpu_f64 {
    double t, u, v, pad;
    uint32_t hit_count, closest, pad2, pad3;
} hit_gpu_f64;

typedef struct ray_push { uint32_t ray_count, tri_count, pad0, pad1; } ray_push;

typedef struct intersect_ctx {
    bench_config cfg;
    uint64_t ray_count;
    uint32_t tri_count;
    bool fp64;
    void *rays;
    void *tris;
    void *gpu_rays;
    void *gpu_tris;
    uint64_t ray_gpu_bytes;
    uint64_t tri_gpu_bytes;
    uint64_t hit_gpu_bytes;
    uint64_t hit_host_bytes;
    void *ref_hits;
} intersect_ctx;

typedef struct intersect_be {
    void *hits;
    void *gpu_hits;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_rays;
    raw_vk_buffer *vk_tris;
    raw_vk_buffer *vk_hits;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_rays;
    sulfur_buffer *sc_tris;
    sulfur_buffer *sc_hits;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} intersect_be;

typedef struct intersect_mt_arg {
    const intersect_ctx *ctx;
    void *hits;
} intersect_mt_arg;

static void intersect_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const intersect_mt_arg *arg = raw;
    const intersect_ctx *ctx = arg->ctx;
    if (ctx->fp64) {
        const sulfur_rayd *rays = ctx->rays;
        const sulfur_triangled *tris = ctx->tris;
        sulfur_ray_hitd *hits = arg->hits;
        for (uint64_t i = begin; i < end; ++i) {
            double best_t = HUGE_VAL, best_u = 0.0, best_v = 0.0;
            uint32_t hc = 0U, cl = UINT32_MAX;
            for (uint32_t j = 0U; j < ctx->tri_count; ++j) {
                double ht, hu, hv;
                if (sulfur_ray_intersect_triangle_f64(rays[i], tris[j], &ht, &hu, &hv)) {
                    ++hc;
                    if (ht < best_t) {
                        best_t = ht; best_u = hu; best_v = hv; cl = j;
                    }
                }
            }
            hits[i] = (sulfur_ray_hitd){hc > 0U ? best_t : 0.0, best_u, best_v, hc, cl};
        }
    } else {
        const sulfur_rayf *rays = ctx->rays;
        const sulfur_trianglef *tris = ctx->tris;
        sulfur_ray_hitf *hits = arg->hits;
        for (uint64_t i = begin; i < end; ++i) {
            float best_t = HUGE_VALF, best_u = 0.0f, best_v = 0.0f;
            uint32_t hc = 0U, cl = UINT32_MAX;
            for (uint32_t j = 0U; j < ctx->tri_count; ++j) {
                float ht, hu, hv;
                if (sulfur_ray_intersect_triangle_f32(rays[i], tris[j], &ht, &hu, &hv)) {
                    ++hc;
                    if (ht < best_t) {
                        best_t = ht; best_u = hu; best_v = hv; cl = j;
                    }
                }
            }
            hits[i] = (sulfur_ray_hitf){hc > 0U ? best_t : 0.0f, best_u, best_v, hc, cl};
        }
    }
}

static bool intersect_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                              char *err, size_t err_size)
{
    static const uint64_t ray_presets[4] = {4096U, 16384U, 65536U, 262144U};
    static const uint32_t tri_presets[4] = {256U, 1024U, 4096U, 4096U};
    const uint64_t rays = cfg->intersect_rays != 0U ? cfg->intersect_rays : ray_presets[cfg->size];
    const uint32_t tris = cfg->intersect_triangles != 0U ? cfg->intersect_triangles : tri_presets[cfg->size];
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;

    intersect_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        return false;
    }
    ctx->cfg = *cfg;
    ctx->ray_count = rays;
    ctx->tri_count = tris;
    ctx->fp64 = fp64;

    const uint64_t ray_sz = fp64 ? sizeof(sulfur_rayd) : sizeof(sulfur_rayf);
    const uint64_t tri_sz = fp64 ? sizeof(sulfur_triangled) : sizeof(sulfur_trianglef);
    const uint64_t hit_sz = fp64 ? sizeof(sulfur_ray_hitd) : sizeof(sulfur_ray_hitf);
    const uint64_t rgpu_sz = fp64 ? sizeof(ray_gpu_f64) : sizeof(ray_gpu_f32);
    const uint64_t tgpu_sz = fp64 ? sizeof(tri_gpu_f64) : sizeof(tri_gpu_f32);
    const uint64_t hgpu_sz = fp64 ? sizeof(hit_gpu_f64) : sizeof(hit_gpu_f32);

    uint64_t rb = 0U, tb = 0U;
    if (!bench_mul_u64(rays, ray_sz, &rb) || !bench_mul_u64(tris, tri_sz, &tb) ||
        !bench_mul_u64(rays, hit_sz, &ctx->hit_host_bytes) ||
        !bench_mul_u64(rays, rgpu_sz, &ctx->ray_gpu_bytes) ||
        !bench_mul_u64(tris, tgpu_sz, &ctx->tri_gpu_bytes) ||
        !bench_mul_u64(rays, hgpu_sz, &ctx->hit_gpu_bytes)) {
        free(ctx);
        snprintf(err, err_size, "intersection workload size overflow");
        return false;
    }

    ctx->rays = malloc((size_t)rb);
    ctx->tris = malloc((size_t)tb);
    ctx->gpu_rays = malloc((size_t)ctx->ray_gpu_bytes);
    ctx->gpu_tris = malloc((size_t)ctx->tri_gpu_bytes);
    if (ctx->rays == NULL || ctx->tris == NULL || ctx->gpu_rays == NULL || ctx->gpu_tris == NULL) {
        free(ctx->rays); free(ctx->tris); free(ctx->gpu_rays); free(ctx->gpu_tris); free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x72A17E57ULL;
    for (uint64_t i = 0U; i < rays; ++i) {
        const double ox = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double oy = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double oz = -4.0;
        double dx = bench_rand_unit(&rng) * 0.4 - 0.2;
        double dy = bench_rand_unit(&rng) * 0.4 - 0.2;
        double dz = 1.0;
        const double inv = 1.0 / sqrt(dx * dx + dy * dy + dz * dz);
        dx *= inv; dy *= inv; dz *= inv;
        if (fp64) {
            ((sulfur_rayd *)ctx->rays)[i] = (sulfur_rayd){{ox, oy, oz}, {dx, dy, dz}};
            ((ray_gpu_f64 *)ctx->gpu_rays)[i] = (ray_gpu_f64){{ox, oy, oz, 0.0}, {dx, dy, dz, 0.0}};
        } else {
            ((sulfur_rayf *)ctx->rays)[i] = (sulfur_rayf){
                {(float)ox, (float)oy, (float)oz}, {(float)dx, (float)dy, (float)dz}};
            ((ray_gpu_f32 *)ctx->gpu_rays)[i] = (ray_gpu_f32){
                {(float)ox, (float)oy, (float)oz, 0.0f}, {(float)dx, (float)dy, (float)dz, 0.0f}};
        }
    }
    for (uint32_t j = 0U; j < tris; ++j) {
        const double cx = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double cy = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double cz = 0.5 + bench_rand_unit(&rng) * 8.0;
        const double sz = 0.15 + bench_rand_unit(&rng) * 0.35;
        const sulfur_vec3d v0 = {cx - sz, cy - sz, cz};
        const sulfur_vec3d v1 = {cx + sz, cy - sz * 0.5, cz + 0.05};
        const sulfur_vec3d v2 = {cx, cy + sz, cz - 0.05};
        if (fp64) {
            ((sulfur_triangled *)ctx->tris)[j] = (sulfur_triangled){v0, v1, v2};
            ((tri_gpu_f64 *)ctx->gpu_tris)[j] = (tri_gpu_f64){
                {v0.x, v0.y, v0.z, 0.0},
                {v1.x - v0.x, v1.y - v0.y, v1.z - v0.z, 0.0},
                {v2.x - v0.x, v2.y - v0.y, v2.z - v0.z, 0.0},
            };
        } else {
            const sulfur_vec3f f0 = {(float)v0.x, (float)v0.y, (float)v0.z};
            const sulfur_vec3f f1 = {(float)v1.x, (float)v1.y, (float)v1.z};
            const sulfur_vec3f f2 = {(float)v2.x, (float)v2.y, (float)v2.z};
            ((sulfur_trianglef *)ctx->tris)[j] = (sulfur_trianglef){f0, f1, f2};
            ((tri_gpu_f32 *)ctx->gpu_tris)[j] = (tri_gpu_f32){
                {f0.x, f0.y, f0.z, 0.0f},
                {f1.x - f0.x, f1.y - f0.y, f1.z - f0.z, 0.0f},
                {f2.x - f0.x, f2.y - f0.y, f2.z - f0.z, 0.0f},
            };
        }
    }

    if ((double)rays * (double)tris <= 3.2e7) {
        ctx->ref_hits = malloc((size_t)ctx->hit_host_bytes);
        if (ctx->ref_hits != NULL) {
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            intersect_mt_arg arg = {ctx, ctx->ref_hits};
            bench_pool_parallel_for(pool, rays, intersect_slice, &arg);
            bench_pool_destroy(pool);
        }
    }

    snprintf(info->description, sizeof(info->description),
             "%llu rays x %u triangles (%.1fM tests)",
             (unsigned long long)rays, tris, (double)rays * (double)tris * 1.0e-6);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)rays * (double)tris * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MTests/s");
    info->secondary_work = (double)rays * 1.0e-6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MRays/s");
    info->input_host_bytes = rb + tb;
    info->output_host_bytes = ctx->hit_host_bytes;
    *bench_ctx = ctx;
    return true;
}

static void intersect_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx; (void)backend;
    intersect_be *be = raw_be;
    if (be == NULL) return;
    free(be->hits); free(be->gpu_hits);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_rays);
        raw_vk_buffer_destroy(be->vk, be->vk_tris);
        raw_vk_buffer_destroy(be->vk, be->vk_hits);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_rays);
        sulfur_buffer_destroy(be->sc_tris);
        sulfur_buffer_destroy(be->sc_hits);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool intersect_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                   bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const intersect_ctx *ctx = raw_ctx;
    intersect_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) return false;
    be->hits = malloc((size_t)ctx->hit_host_bytes);
    if (be->hits == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->hit_host_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        be->gpu_hits = malloc((size_t)ctx->hit_gpu_bytes);
        raw_vk_device_info vinfo;
        if (be->gpu_hits == NULL ||
            !raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_ray_triangle_fp64_spirv
                                    : (const void *)bench_ray_triangle_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_ray_triangle_fp64_spirv)
                                        : sizeof(bench_ray_triangle_fp32_spirv);
        if (!raw_vk_buffer_create(be->vk, ctx->ray_gpu_bytes, true, &be->vk_rays) ||
            !raw_vk_buffer_create(be->vk, ctx->tri_gpu_bytes, true, &be->vk_tris) ||
            !raw_vk_buffer_create(be->vk, ctx->hit_gpu_bytes, true, &be->vk_hits) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 3U, sizeof(ray_push), &be->vk_pipe)) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->ray_gpu_bytes + ctx->tri_gpu_bytes + ctx->hit_gpu_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        be->gpu_hits = malloc((size_t)ctx->hit_gpu_bytes);
        sulfur_device_info sinfo;
        if (be->gpu_hits == NULL ||
            !sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {128U, 1U, 1U};
        const uint32_t smem = (uint32_t)(64U * 3U * 4U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_ray_triangle_fp64_spirv
                                    : (const void *)bench_ray_triangle_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_ray_triangle_fp64_spirv)
                                        : sizeof(bench_ray_triangle_fp32_spirv);
        if (!sulfur_bench_buffer_create(be->sc, ctx->ray_gpu_bytes, &be->sc_rays) ||
            !sulfur_bench_buffer_create(be->sc, ctx->tri_gpu_bytes, &be->sc_tris) ||
            !sulfur_bench_buffer_create(be->sc, ctx->hit_gpu_bytes, &be->sc_hits) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 3U, sizeof(ray_push),
                                          local, smem, ctx->fp64, &be->sc_pipe)) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->ray_gpu_bytes + ctx->tri_gpu_bytes + ctx->hit_gpu_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            intersect_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static void unpack_hits(const intersect_ctx *ctx, const void *gh, void *out)
{
    if (ctx->fp64) {
        const hit_gpu_f64 *s = gh;
        sulfur_ray_hitd *d = out;
        for (uint64_t i = 0U; i < ctx->ray_count; ++i) {
            d[i] = (sulfur_ray_hitd){s[i].t, s[i].u, s[i].v, s[i].hit_count, s[i].closest};
        }
    } else {
        const hit_gpu_f32 *s = gh;
        sulfur_ray_hitf *d = out;
        for (uint64_t i = 0U; i < ctx->ray_count; ++i) {
            d[i] = (sulfur_ray_hitf){s[i].t, s[i].u, s[i].v, s[i].hit_count, s[i].closest};
        }
    }
}

static bool intersect_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                               bench_run_timing *timing, char *err, size_t err_size)
{
    const intersect_ctx *ctx = raw_ctx;
    intersect_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        intersect_mt_arg arg = {ctx, be->hits};
        intersect_slice(&arg, 0U, ctx->ray_count, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        intersect_mt_arg arg = {ctx, be->hits};
        bench_pool_parallel_for(be->pool, ctx->ray_count, intersect_slice, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_rays, ctx->gpu_rays, ctx->ray_gpu_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_tris, ctx->gpu_tris, ctx->tri_gpu_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const ray_push push = {(uint32_t)ctx->ray_count, ctx->tri_count, 0U, 0U};
        raw_vk_buffer *bufs[3] = {be->vk_rays, be->vk_tris, be->vk_hits};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe, .buffers = bufs, .buffer_count = 3U,
            .push_constants = &push, .push_constant_size = sizeof(push),
            .workgroups = {(uint32_t)((ctx->ray_count - 1U) / 128U + 1U), 1U, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_hits, be->gpu_hits, ctx->hit_gpu_bytes,
                             &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        unpack_hits(ctx, be->gpu_hits, be->hits);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_rays, ctx->gpu_rays, ctx->ray_gpu_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_tris, ctx->gpu_tris, ctx->tri_gpu_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const ray_push push = {(uint32_t)ctx->ray_count, ctx->tri_count, 0U, 0U};
        sulfur_buffer *bufs[3] = {be->sc_rays, be->sc_tris, be->sc_hits};
        const uint64_t sizes[3] = {ctx->ray_gpu_bytes, ctx->tri_gpu_bytes, ctx->hit_gpu_bytes};
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe, .buffers = bufs, .sizes = sizes, .buffer_count = 3U,
            .push_constants = &push, .push_constant_size = sizeof(push),
            .workgroups = {(uint32_t)((ctx->ray_count - 1U) / 128U + 1U), 1U, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_hits, be->gpu_hits, ctx->hit_gpu_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        unpack_hits(ctx, be->gpu_hits, be->hits);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_ray_intersect_triangles_f64(be->math_ctx, ctx->rays, ctx->ray_count,
                                                 ctx->tris, ctx->tri_count, be->hits)
            : sulfur_ray_intersect_triangles_f32(be->math_ctx, ctx->rays, ctx->ray_count,
                                                 ctx->tris, ctx->tri_count, be->hits);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_ray_intersect_triangles: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void intersect_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                             bench_verify_info *out)
{
    (void)backend;
    const intersect_ctx *ctx = raw_ctx;
    const intersect_be *be = raw_be;
    const double tol = ctx->fp64 ? 1.0e-9 : 1.0e-4;
    double max_t_err = 0.0;
    uint64_t total_hits = 0U;
    uint64_t mismatches = 0U;
    bool ok = true;

    for (uint64_t i = 0U; i < ctx->ray_count; ++i) {
        total_hits += ctx->fp64 ? ((const sulfur_ray_hitd *)be->hits)[i].hit_count
                                : ((const sulfur_ray_hitf *)be->hits)[i].hit_count;
    }
    if (ctx->ref_hits != NULL) {
        for (uint64_t i = 0U; i < ctx->ray_count; ++i) {
            uint32_t ghc, rhc, gcl, rcl;
            double gt, rt;
            if (ctx->fp64) {
                const sulfur_ray_hitd g = ((const sulfur_ray_hitd *)be->hits)[i];
                const sulfur_ray_hitd r = ((const sulfur_ray_hitd *)ctx->ref_hits)[i];
                ghc = g.hit_count; rhc = r.hit_count; gcl = g.closest_triangle; rcl = r.closest_triangle;
                gt = g.t; rt = r.t;
            } else {
                const sulfur_ray_hitf g = ((const sulfur_ray_hitf *)be->hits)[i];
                const sulfur_ray_hitf r = ((const sulfur_ray_hitf *)ctx->ref_hits)[i];
                ghc = g.hit_count; rhc = r.hit_count; gcl = g.closest_triangle; rcl = r.closest_triangle;
                gt = g.t; rt = r.t;
            }
            if (ghc != rhc || gcl != rcl) {
                ++mismatches;
            } else if (ghc > 0U) {
                const double e = fabs(gt - rt);
                if (e > max_t_err) max_t_err = e;
                if (e > tol) ok = false;
            }
        }
        /* Allow rare grazing-edge FP32 tie (<0.05% of rays) only for FP32 */
        const uint64_t max_grazing = ctx->fp64 ? 0U : (ctx->ray_count / 2000U + 1U);
        if (mismatches > max_grazing) {
            ok = false;
        }
    } else {
        uint64_t rng = ctx->cfg.seed ^ 0x12345ULL;
        const uint32_t samples = 512U;
        for (uint32_t s = 0U; s < samples; ++s) {
            const uint64_t i = bench_splitmix64(&rng) % ctx->ray_count;
            double best_t = HUGE_VAL;
            uint32_t hc = 0U;
            if (ctx->fp64) {
                const sulfur_rayd ray = ((const sulfur_rayd *)ctx->rays)[i];
                const sulfur_triangled *tris = ctx->tris;
                for (uint32_t j = 0U; j < ctx->tri_count; ++j) {
                    double ht, hu, hv;
                    if (sulfur_ray_intersect_triangle_f64(ray, tris[j], &ht, &hu, &hv)) {
                        ++hc;
                        if (ht < best_t) best_t = ht;
                    }
                }
                const sulfur_ray_hitd g = ((const sulfur_ray_hitd *)be->hits)[i];
                if (g.hit_count != hc) ++mismatches;
                else if (hc > 0U && fabs(g.t - best_t) > tol) ok = false;
            } else {
                const sulfur_rayf ray = ((const sulfur_rayf *)ctx->rays)[i];
                const sulfur_trianglef *tris = ctx->tris;
                for (uint32_t j = 0U; j < ctx->tri_count; ++j) {
                    float ht, hu, hv;
                    if (sulfur_ray_intersect_triangle_f32(ray, tris[j], &ht, &hu, &hv)) {
                        ++hc;
                        if ((double)ht < best_t) best_t = (double)ht;
                    }
                }
                const sulfur_ray_hitf g = ((const sulfur_ray_hitf *)be->hits)[i];
                if (g.hit_count != hc) ++mismatches;
                else if (hc > 0U && fabs((double)g.t - best_t) > tol) ok = false;
            }
        }
        if (mismatches > (ctx->fp64 ? 0U : 2U)) ok = false;
    }
    out->passed = ok;
    out->max_abs_err = max_t_err;
    snprintf(out->summary, sizeof(out->summary), "hits=%llu max_t_err=%.2e",
             (unsigned long long)total_hits, max_t_err);
}

static void intersect_destroy(void *raw_ctx)
{
    intersect_ctx *ctx = raw_ctx;
    if (ctx == NULL) return;
    free(ctx->rays); free(ctx->tris); free(ctx->gpu_rays); free(ctx->gpu_tris);
    free(ctx->ref_hits);
    free(ctx);
}

const bench_descriptor *bench_intersection_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "intersection",
        .title = "Ray-Triangle Intersection (Moller-Trumbore)",
        .discipline = "Computational Geometry",
        .size_summary = "small=1M, medium=16M, large=256M, extreme=1B ray-tri tests",
        .prepare = intersect_prepare,
        .init_backend = intersect_init_backend,
        .run_once = intersect_run_once,
        .verify = intersect_verify,
        .cleanup_backend = intersect_cleanup_backend,
        .destroy = intersect_destroy,
    };
    return &desc;
}
