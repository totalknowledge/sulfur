#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/gravity/nbody_fp32.inc"
#include "benchmarks/gravity/nbody_fp64.inc"

typedef struct nbody_push_f32 {
    uint32_t count, pad0, pad1, pad2;
    float g, softening_sq, dt, pad3;
} nbody_push_f32;

typedef struct nbody_push_f64 {
    uint32_t count, pad0, pad1, pad2;
    double g, softening_sq, dt, pad3;
} nbody_push_f64;

typedef struct gravity_ctx {
    bench_config cfg;
    uint64_t count;
    uint32_t steps;
    bool fp64;
    bool solar;
    double g;
    double softening;
    double dt;
    void *init_pos3;
    void *init_vel3;
    void *masses;
    void *init_pos4;
    void *init_vel4;
    uint64_t vec4_bytes;
    void *ref_pos3;
    void *ref_vel3;
} gravity_ctx;

typedef struct gravity_be {
    void *pos3;
    void *vel3;
    void *tmp_pos3;
    void *pos4;
    void *vel4;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_pos[2];
    raw_vk_buffer *vk_vel[2];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_pos[2];
    sulfur_buffer *sc_vel[2];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} gravity_be;

typedef struct nbody_mt_arg {
    const gravity_ctx *ctx;
    const void *pos_in;
    void *pos_out;
    void *vel;
} nbody_mt_arg;

static void nbody_step_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const nbody_mt_arg *arg = raw;
    const gravity_ctx *ctx = arg->ctx;
    const uint64_t n = ctx->count;
    if (ctx->fp64) {
        const sulfur_vec3d *pin = arg->pos_in;
        sulfur_vec3d *pout = arg->pos_out;
        sulfur_vec3d *vel = arg->vel;
        const double *m = ctx->masses;
        const double eps2 = ctx->softening * ctx->softening;
        const double g = ctx->g;
        const double dt = ctx->dt;
        for (uint64_t i = begin; i < end; ++i) {
            double ax = 0.0, ay = 0.0, az = 0.0;
            const double px = pin[i].x, py = pin[i].y, pz = pin[i].z;
            for (uint64_t j = 0U; j < n; ++j) {
                const double dx = pin[j].x - px;
                const double dy = pin[j].y - py;
                const double dz = pin[j].z - pz;
                const double inv = 1.0 / sqrt(dx * dx + dy * dy + dz * dz + eps2);
                const double s = inv * inv * inv * m[j];
                ax += dx * s;
                ay += dy * s;
                az += dz * s;
            }
            vel[i].x += ax * g * dt;
            vel[i].y += ay * g * dt;
            vel[i].z += az * g * dt;
            pout[i].x = px + vel[i].x * dt;
            pout[i].y = py + vel[i].y * dt;
            pout[i].z = pz + vel[i].z * dt;
        }
    } else {
        const sulfur_vec3f *pin = arg->pos_in;
        sulfur_vec3f *pout = arg->pos_out;
        sulfur_vec3f *vel = arg->vel;
        const float *m = ctx->masses;
        const float eps2 = (float)(ctx->softening * ctx->softening);
        const float g = (float)ctx->g;
        const float dt = (float)ctx->dt;
        for (uint64_t i = begin; i < end; ++i) {
            float ax = 0.0f, ay = 0.0f, az = 0.0f;
            const float px = pin[i].x, py = pin[i].y, pz = pin[i].z;
            for (uint64_t j = 0U; j < n; ++j) {
                const float dx = pin[j].x - px;
                const float dy = pin[j].y - py;
                const float dz = pin[j].z - pz;
                const float inv = 1.0f / sqrtf(dx * dx + dy * dy + dz * dz + eps2);
                const float s = inv * inv * inv * m[j];
                ax += dx * s;
                ay += dy * s;
                az += dz * s;
            }
            vel[i].x += ax * g * dt;
            vel[i].y += ay * g * dt;
            vel[i].z += az * g * dt;
            pout[i].x = px + vel[i].x * dt;
            pout[i].y = py + vel[i].y * dt;
            pout[i].z = pz + vel[i].z * dt;
        }
    }
}

static bool gravity_prepare_shared(const bench_config *cfg, bool solar,
                                   void **bench_ctx, bench_workload_info *info,
                                   char *err, size_t err_size)
{
    static const uint64_t body_presets[4] = {1024U, 4096U, 16384U, 65536U};
    static const uint32_t step_presets[4] = {10U, 10U, 4U, 2U};
    static const uint64_t solar_body_presets[4] = {10U, 100U, 1000U, 10000U};
    static const uint32_t solar_step_presets[4] = {365U, 365U, 180U, 90U};
    const uint64_t count = cfg->gravity_bodies != 0U ? cfg->gravity_bodies :
        (solar ? solar_body_presets[cfg->size] : body_presets[cfg->size]);
    const uint32_t steps = cfg->gravity_steps != 0U ? cfg->gravity_steps :
        (solar ? solar_step_presets[cfg->size] : step_presets[cfg->size]);
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t vec3_sz = fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t elem_sz = fp64 ? sizeof(double) : sizeof(float);
    const uint64_t vec4_sz = elem_sz * 4U;

    uint64_t vec3_bytes = 0U, mass_bytes = 0U, vec4_bytes = 0U;
    if (!bench_mul_u64(count, vec3_sz, &vec3_bytes) ||
        !bench_mul_u64(count, elem_sz, &mass_bytes) ||
        !bench_mul_u64(count, vec4_sz, &vec4_bytes) || vec4_bytes > SIZE_MAX) {
        snprintf(err, err_size, "body count overflow");
        return false;
    }

    gravity_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        return false;
    }
    ctx->cfg = *cfg;
    ctx->count = count;
    ctx->steps = steps;
    ctx->fp64 = fp64;
    ctx->solar = solar;
    ctx->g = solar ? 39.47841760435743 : 1.0;
    ctx->softening = solar ? 0.001 : 0.05;
    ctx->dt = solar ? 1.0 / 365.25 : 0.005;
    ctx->vec4_bytes = vec4_bytes;
    ctx->init_pos3 = malloc((size_t)vec3_bytes);
    ctx->init_vel3 = malloc((size_t)vec3_bytes);
    ctx->masses = malloc((size_t)mass_bytes);
    ctx->init_pos4 = malloc((size_t)vec4_bytes);
    ctx->init_vel4 = malloc((size_t)vec4_bytes);
    if (ctx->init_pos3 == NULL || ctx->init_vel3 == NULL || ctx->masses == NULL ||
        ctx->init_pos4 == NULL || ctx->init_vel4 == NULL) {
        free(ctx->init_pos3); free(ctx->init_vel3); free(ctx->masses);
        free(ctx->init_pos4); free(ctx->init_vel4); free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x9B0D1E5ULL;
    for (uint64_t i = 0U; i < count; ++i) {
        double px, py, pz, vx, vy, vz, ms;
        if (solar) {
            static const double radii[8] = {0.387, 0.723, 1.0, 1.524, 5.203,
                                            9.58, 19.2, 30.05};
            static const double planet_masses[8] = {1.66e-7, 2.45e-6, 3.00e-6,
                                                     3.23e-7, 9.55e-4, 2.86e-4,
                                                     4.37e-5, 5.15e-5};
            if (i == 0U) {
                px = py = pz = vx = vy = vz = 0.0;
                ms = 1.0;
            } else {
                const double radius = i <= 8U ? radii[i - 1U] :
                                      2.1 + 1.2 * bench_rand_unit(&rng);
                const double angle = 6.283185307179586 * bench_rand_unit(&rng);
                const double speed = sqrt(ctx->g / radius);
                px = radius * cos(angle);
                py = radius * sin(angle);
                pz = 0.0;
                vx = -speed * sin(angle);
                vy = speed * cos(angle);
                vz = 0.0;
                ms = i <= 8U ? planet_masses[i - 1U] : 1.0e-12;
            }
        } else {
            px = bench_rand_unit(&rng) * 4.0 - 2.0;
            py = bench_rand_unit(&rng) * 4.0 - 2.0;
            pz = bench_rand_unit(&rng) * 4.0 - 2.0;
            vx = bench_rand_unit(&rng) * 0.2 - 0.1;
            vy = bench_rand_unit(&rng) * 0.2 - 0.1;
            vz = bench_rand_unit(&rng) * 0.2 - 0.1;
            ms = 0.5 + bench_rand_unit(&rng) * 2.0;
        }
        if (fp64) {
            ((sulfur_vec3d *)ctx->init_pos3)[i] = (sulfur_vec3d){px, py, pz};
            ((sulfur_vec3d *)ctx->init_vel3)[i] = (sulfur_vec3d){vx, vy, vz};
            ((double *)ctx->masses)[i] = ms;
            double *p4 = (double *)ctx->init_pos4 + i * 4U;
            double *v4 = (double *)ctx->init_vel4 + i * 4U;
            p4[0] = px; p4[1] = py; p4[2] = pz; p4[3] = ms;
            v4[0] = vx; v4[1] = vy; v4[2] = vz; v4[3] = 0.0;
        } else {
            ((sulfur_vec3f *)ctx->init_pos3)[i] = (sulfur_vec3f){(float)px, (float)py, (float)pz};
            ((sulfur_vec3f *)ctx->init_vel3)[i] = (sulfur_vec3f){(float)vx, (float)vy, (float)vz};
            ((float *)ctx->masses)[i] = (float)ms;
            float *p4 = (float *)ctx->init_pos4 + i * 4U;
            float *v4 = (float *)ctx->init_vel4 + i * 4U;
            p4[0] = (float)px; p4[1] = (float)py; p4[2] = (float)pz; p4[3] = (float)ms;
            v4[0] = (float)vx; v4[1] = (float)vy; v4[2] = (float)vz; v4[3] = 0.0f;
        }
    }

    if (solar) {
        double star_vx = 0.0, star_vy = 0.0;
        for (uint64_t i = 1U; i < count; ++i) {
            const double mass = fp64 ? ((const double *)ctx->masses)[i] :
                                       ((const float *)ctx->masses)[i];
            const double vx = fp64 ? ((const sulfur_vec3d *)ctx->init_vel3)[i].x :
                                     ((const sulfur_vec3f *)ctx->init_vel3)[i].x;
            const double vy = fp64 ? ((const sulfur_vec3d *)ctx->init_vel3)[i].y :
                                     ((const sulfur_vec3f *)ctx->init_vel3)[i].y;
            star_vx -= mass * vx;
            star_vy -= mass * vy;
        }
        if (fp64) {
            ((sulfur_vec3d *)ctx->init_vel3)[0] = (sulfur_vec3d){star_vx, star_vy, 0.0};
            ((double *)ctx->init_vel4)[0] = star_vx;
            ((double *)ctx->init_vel4)[1] = star_vy;
        } else {
            ((sulfur_vec3f *)ctx->init_vel3)[0] =
                (sulfur_vec3f){(float)star_vx, (float)star_vy, 0.0f};
            ((float *)ctx->init_vel4)[0] = (float)star_vx;
            ((float *)ctx->init_vel4)[1] = (float)star_vy;
        }
    }

    if (count <= 4096U) {
        ctx->ref_pos3 = malloc((size_t)vec3_bytes);
        ctx->ref_vel3 = malloc((size_t)vec3_bytes);
        void *tmp = malloc((size_t)vec3_bytes);
        if (ctx->ref_pos3 != NULL && ctx->ref_vel3 != NULL && tmp != NULL) {
            memcpy(ctx->ref_pos3, ctx->init_pos3, (size_t)vec3_bytes);
            memcpy(ctx->ref_vel3, ctx->init_vel3, (size_t)vec3_bytes);
            bench_thread_pool *pool = bench_pool_create(cfg->threads);
            for (uint32_t s = 0U; s < steps; ++s) {
                nbody_mt_arg arg = {ctx, ctx->ref_pos3, tmp, ctx->ref_vel3};
                bench_pool_parallel_for(pool, count, nbody_step_slice, &arg);
                memcpy(ctx->ref_pos3, tmp, (size_t)vec3_bytes);
            }
            bench_pool_destroy(pool);
        }
        free(tmp);
    }

    snprintf(info->description, sizeof(info->description),
             solar ? "%llu bodies x %u orbital steps (AU, years, solar masses)" :
                     "%llu bodies x %u steps (all-pairs leapfrog)",
             (unsigned long long)count, steps);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = solar ? (double)count * steps * 1.0e-6 :
                                 (double)count * count * steps * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "%s",
             solar ? "MUpdates/s" : "GInteract/s");
    info->secondary_work = solar ? (double)steps :
                                   20.0 * (double)count * count * steps * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "%s",
             solar ? "Steps/s" : "GFLOP/s");
    info->input_host_bytes = vec3_bytes * 2U + mass_bytes;
    info->output_host_bytes = vec3_bytes * 2U;
    *bench_ctx = ctx;
    return true;
}

static bool gravity_prepare(const bench_config *cfg, void **bench_ctx,
                            bench_workload_info *info, char *err, size_t err_size)
{
    return gravity_prepare_shared(cfg, false, bench_ctx, info, err, err_size);
}

static bool solar_prepare(const bench_config *cfg, void **bench_ctx,
                          bench_workload_info *info, char *err, size_t err_size)
{
    return gravity_prepare_shared(cfg, true, bench_ctx, info, err, err_size);
}

static void gravity_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    gravity_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->pos3); free(be->vel3); free(be->tmp_pos3);
    free(be->pos4); free(be->vel4);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        for (int i = 0; i < 2; ++i) {
            raw_vk_buffer_destroy(be->vk, be->vk_pos[i]);
            raw_vk_buffer_destroy(be->vk, be->vk_vel[i]);
        }
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        for (int i = 0; i < 2; ++i) {
            sulfur_buffer_destroy(be->sc_pos[i]);
            sulfur_buffer_destroy(be->sc_vel[i]);
        }
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool gravity_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                 bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const gravity_ctx *ctx = raw_ctx;
    const uint64_t vec3_bytes = ctx->count * (ctx->fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    gravity_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        return false;
    }
    be->pos3 = malloc((size_t)vec3_bytes);
    be->vel3 = malloc((size_t)vec3_bytes);
    be->tmp_pos3 = malloc((size_t)vec3_bytes);
    if (be->pos3 == NULL || be->vel3 == NULL || be->tmp_pos3 == NULL) {
        gravity_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = vec3_bytes * 3U;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        be->pos4 = malloc((size_t)ctx->vec4_bytes);
        be->vel4 = malloc((size_t)ctx->vec4_bytes);
        raw_vk_device_info vinfo;
        if (be->pos4 == NULL || be->vel4 == NULL ||
            !raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_nbody_fp64_spirv
                                    : (const void *)bench_nbody_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_nbody_fp64_spirv)
                                        : sizeof(bench_nbody_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(nbody_push_f64)
                                       : (uint32_t)sizeof(nbody_push_f32);
        if (!raw_vk_buffer_create(be->vk, ctx->vec4_bytes, true, &be->vk_pos[0]) ||
            !raw_vk_buffer_create(be->vk, ctx->vec4_bytes, true, &be->vk_pos[1]) ||
            !raw_vk_buffer_create(be->vk, ctx->vec4_bytes, true, &be->vk_vel[0]) ||
            !raw_vk_buffer_create(be->vk, ctx->vec4_bytes, true, &be->vk_vel[1]) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 4U, psz, &be->vk_pipe)) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->vec4_bytes * 4U;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        be->pos4 = malloc((size_t)ctx->vec4_bytes);
        be->vel4 = malloc((size_t)ctx->vec4_bytes);
        sulfur_device_information sinfo;
        if (be->pos4 == NULL || be->vel4 == NULL ||
            !sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const sulfur_compute_binding_description descs[4] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {128U, 1U, 1U};
        const uint32_t smem = (uint32_t)(128U * 4U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_nbody_fp64_spirv
                                    : (const void *)bench_nbody_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_nbody_fp64_spirv)
                                        : sizeof(bench_nbody_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(nbody_push_f64)
                                       : (uint32_t)sizeof(nbody_push_f32);
        if (!sulfur_bench_buffer_create(be->sc, ctx->vec4_bytes, &be->sc_pos[0]) ||
            !sulfur_bench_buffer_create(be->sc, ctx->vec4_bytes, &be->sc_pos[1]) ||
            !sulfur_bench_buffer_create(be->sc, ctx->vec4_bytes, &be->sc_vel[0]) ||
            !sulfur_bench_buffer_create(be->sc, ctx->vec4_bytes, &be->sc_vel[1]) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 4U, psz, local, smem,
                                          ctx->fp64, &be->sc_pipe)) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->vec4_bytes * 4U;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            gravity_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static void unpack_vec4_to_vec3(const gravity_ctx *ctx, const void *p4, const void *v4,
                                void *p3, void *v3)
{
    if (ctx->fp64) {
        const double *sp = p4, *sv = v4;
        sulfur_vec3d *dp = p3, *dv = v3;
        for (uint64_t i = 0U; i < ctx->count; ++i) {
            dp[i] = (sulfur_vec3d){sp[i * 4U], sp[i * 4U + 1U], sp[i * 4U + 2U]};
            dv[i] = (sulfur_vec3d){sv[i * 4U], sv[i * 4U + 1U], sv[i * 4U + 2U]};
        }
    } else {
        const float *sp = p4, *sv = v4;
        sulfur_vec3f *dp = p3, *dv = v3;
        for (uint64_t i = 0U; i < ctx->count; ++i) {
            dp[i] = (sulfur_vec3f){sp[i * 4U], sp[i * 4U + 1U], sp[i * 4U + 2U]};
            dv[i] = (sulfur_vec3f){sv[i * 4U], sv[i * 4U + 1U], sv[i * 4U + 2U]};
        }
    }
}

static bool gravity_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                             bench_run_timing *timing, char *err, size_t err_size)
{
    const gravity_ctx *ctx = raw_ctx;
    gravity_be *be = raw_be;
    const uint64_t vec3_bytes = ctx->count * (ctx->fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    memcpy(be->pos3, ctx->init_pos3, (size_t)vec3_bytes);
    memcpy(be->vel3, ctx->init_vel3, (size_t)vec3_bytes);

    const double t0 = bench_now_seconds();
    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            nbody_mt_arg arg = {ctx, be->pos3, be->tmp_pos3, be->vel3};
            nbody_step_slice(&arg, 0U, ctx->count, 0U);
            memcpy(be->pos3, be->tmp_pos3, (size_t)vec3_bytes);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            nbody_mt_arg arg = {ctx, be->pos3, be->tmp_pos3, be->vel3};
            bench_pool_parallel_for(be->pool, ctx->count, nbody_step_slice, &arg);
            memcpy(be->pos3, be->tmp_pos3, (size_t)vec3_bytes);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_pos[0], ctx->init_pos4, ctx->vec4_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_vel[0], ctx->init_vel4, ctx->vec4_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const nbody_push_f32 pf32 = {(uint32_t)ctx->count, 0U, 0U, 0U, (float)ctx->g,
                                     (float)(ctx->softening * ctx->softening), (float)ctx->dt, 0.0f};
        const nbody_push_f64 pf64 = {(uint32_t)ctx->count, 0U, 0U, 0U, ctx->g,
                                     ctx->softening * ctx->softening, ctx->dt, 0.0};
        const void *push = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32;
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32);
        const uint32_t wg = (uint32_t)((ctx->count - 1U) / 128U + 1U);
        raw_vk_dispatch_step *steps = calloc(ctx->steps, sizeof(*steps));
        raw_vk_buffer *(*bufs)[4] = calloc(ctx->steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps); free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        uint32_t cur = 0U;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            const uint32_t nxt = cur ^ 1U;
            bufs[s][0] = be->vk_pos[cur];
            bufs[s][1] = be->vk_vel[cur];
            bufs[s][2] = be->vk_pos[nxt];
            bufs[s][3] = be->vk_vel[nxt];
            steps[s] = (raw_vk_dispatch_step){
                .pipeline = be->vk_pipe, .buffers = bufs[s], .buffer_count = 4U,
                .push_constants = push, .push_constant_size = psz, .workgroups = {wg, 1U, 1U},
            };
            cur = nxt;
        }
        const bool ok = raw_vk_execute_steps(be->vk, steps, ctx->steps,
                                             &timing->compute_host_s, &timing->compute_device_s);
        free(steps); free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_pos[cur], be->pos4, ctx->vec4_bytes, &timing->readback_s) ||
            !raw_vk_readback(be->vk, be->vk_vel[cur], be->vel4, ctx->vec4_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        unpack_vec4_to_vec3(ctx, be->pos4, be->vel4, be->pos3, be->vel3);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_pos[0], ctx->init_pos4, ctx->vec4_bytes, &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_vel[0], ctx->init_vel4, ctx->vec4_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const nbody_push_f32 pf32 = {(uint32_t)ctx->count, 0U, 0U, 0U, (float)ctx->g,
                                     (float)(ctx->softening * ctx->softening), (float)ctx->dt, 0.0f};
        const nbody_push_f64 pf64 = {(uint32_t)ctx->count, 0U, 0U, 0U, ctx->g,
                                     ctx->softening * ctx->softening, ctx->dt, 0.0};
        const void *push = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32;
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32);
        const uint32_t wg = (uint32_t)((ctx->count - 1U) / 128U + 1U);
        const uint64_t sizes[4] = {ctx->vec4_bytes, ctx->vec4_bytes,
                                   ctx->vec4_bytes, ctx->vec4_bytes};
        sulfur_bench_step *steps = calloc(ctx->steps, sizeof(*steps));
        sulfur_buffer *(*bufs)[4] = calloc(ctx->steps, sizeof(*bufs));
        if (steps == NULL || bufs == NULL) {
            free(steps); free(bufs);
            snprintf(err, err_size, "allocation failed");
            return false;
        }
        uint32_t cur = 0U;
        for (uint32_t s = 0U; s < ctx->steps; ++s) {
            const uint32_t nxt = cur ^ 1U;
            bufs[s][0] = be->sc_pos[cur];
            bufs[s][1] = be->sc_vel[cur];
            bufs[s][2] = be->sc_pos[nxt];
            bufs[s][3] = be->sc_vel[nxt];
            steps[s] = (sulfur_bench_step){
                .pipe = &be->sc_pipe, .buffers = bufs[s], .sizes = sizes, .buffer_count = 4U,
                .push_constants = push, .push_constant_size = psz, .workgroups = {wg, 1U, 1U},
            };
            cur = nxt;
        }
        const bool ok = sulfur_bench_execute_steps(steps, ctx->steps, &timing->compute_host_s,
                                                   &timing->compute_device_s,
                                                   &timing->has_device_time);
        free(steps); free(bufs);
        if (!ok) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_pos[cur], be->pos4, ctx->vec4_bytes, &timing->readback_s) ||
            !sulfur_bench_readback(be->sc, be->sc_vel[cur], be->vel4, ctx->vec4_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        unpack_vec4_to_vec3(ctx, be->pos4, be->vel4, be->pos3, be->vel3);
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_nbody_step_f64(be->math_ctx, ctx->count, be->pos3, be->vel3, ctx->masses,
                                    ctx->g, ctx->softening, ctx->dt, ctx->steps)
            : sulfur_nbody_step_f32(be->math_ctx, ctx->count, be->pos3, be->vel3, ctx->masses,
                                    (float)ctx->g, (float)ctx->softening, (float)ctx->dt, ctx->steps);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_nbody_step: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void solar_invariants(const gravity_ctx *ctx, const void *positions,
                             const void *velocities, double *energy, double *angular)
{
    long double kinetic = 0.0L, potential = 0.0L, momentum_z = 0.0L;
    const double eps2 = ctx->softening * ctx->softening;
    for (uint64_t i = 0U; i < ctx->count; ++i) {
        const sulfur_vec3d p = ctx->fp64 ? ((const sulfur_vec3d *)positions)[i] :
            (sulfur_vec3d){((const sulfur_vec3f *)positions)[i].x,
                            ((const sulfur_vec3f *)positions)[i].y,
                            ((const sulfur_vec3f *)positions)[i].z};
        const sulfur_vec3d v = ctx->fp64 ? ((const sulfur_vec3d *)velocities)[i] :
            (sulfur_vec3d){((const sulfur_vec3f *)velocities)[i].x,
                            ((const sulfur_vec3f *)velocities)[i].y,
                            ((const sulfur_vec3f *)velocities)[i].z};
        const double mass = ctx->fp64 ? ((const double *)ctx->masses)[i] :
                                       ((const float *)ctx->masses)[i];
        kinetic += 0.5L * mass * (v.x * v.x + v.y * v.y + v.z * v.z);
        momentum_z += mass * (p.x * v.y - p.y * v.x);
        for (uint64_t j = i + 1U; j < ctx->count; ++j) {
            const sulfur_vec3d other = ctx->fp64 ? ((const sulfur_vec3d *)positions)[j] :
                (sulfur_vec3d){((const sulfur_vec3f *)positions)[j].x,
                                ((const sulfur_vec3f *)positions)[j].y,
                                ((const sulfur_vec3f *)positions)[j].z};
            const double other_mass = ctx->fp64 ? ((const double *)ctx->masses)[j] :
                                                 ((const float *)ctx->masses)[j];
            const double dx = other.x - p.x, dy = other.y - p.y, dz = other.z - p.z;
            potential -= ctx->g * mass * other_mass /
                         sqrt(dx * dx + dy * dy + dz * dz + eps2);
        }
    }
    *energy = (double)(kinetic + potential);
    *angular = (double)momentum_z;
}

static void gravity_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                           bench_verify_info *out)
{
    (void)backend;
    const gravity_ctx *ctx = raw_ctx;
    const gravity_be *be = raw_be;
    const double tol = ctx->fp64 ? 1.0e-7 : 1.0e-2;
    double max_abs = 0.0;
    double max_rel = 0.0;
    bool ok = true;

    double px_init = 0.0, px_final = 0.0;
    for (uint64_t i = 0U; i < ctx->count; ++i) {
        const double vx = ctx->fp64 ? ((const sulfur_vec3d *)be->vel3)[i].x
                                    : (double)((const sulfur_vec3f *)be->vel3)[i].x;
        const double px = ctx->fp64 ? ((const sulfur_vec3d *)be->pos3)[i].x
                                    : (double)((const sulfur_vec3f *)be->pos3)[i].x;
        const double ivx = ctx->fp64 ? ((const sulfur_vec3d *)ctx->init_vel3)[i].x
                                     : (double)((const sulfur_vec3f *)ctx->init_vel3)[i].x;
        const double ms = ctx->fp64 ? ((const double *)ctx->masses)[i]
                                    : (double)((const float *)ctx->masses)[i];
        if (!isfinite(vx) || !isfinite(px)) {
            ok = false;
            break;
        }
        px_init += ms * ivx;
        px_final += ms * vx;
        if (ctx->ref_pos3 != NULL) {
            double gx, gy, gz, rx, ry, rz;
            if (ctx->fp64) {
                const sulfur_vec3d g = ((const sulfur_vec3d *)be->pos3)[i];
                const sulfur_vec3d r = ((const sulfur_vec3d *)ctx->ref_pos3)[i];
                gx = g.x; gy = g.y; gz = g.z; rx = r.x; ry = r.y; rz = r.z;
            } else {
                const sulfur_vec3f g = ((const sulfur_vec3f *)be->pos3)[i];
                const sulfur_vec3f r = ((const sulfur_vec3f *)ctx->ref_pos3)[i];
                gx = g.x; gy = g.y; gz = g.z; rx = r.x; ry = r.y; rz = r.z;
            }
            const double ae = fmax(fabs(gx - rx), fmax(fabs(gy - ry), fabs(gz - rz)));
            const double re = ae / fmax(1.0, fmax(fabs(rx), fmax(fabs(ry), fabs(rz))));
            if (ae > max_abs) max_abs = ae;
            if (re > max_rel) max_rel = re;
            if (ae > tol && re > tol) {
                ok = false;
            }
        }
    }
    const double mom_err = fabs(px_final - px_init) / fmax(1.0, (double)ctx->count);
    if (mom_err > (ctx->fp64 ? 1.0e-8 : 1.0e-2)) {
        ok = false;
    }
    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    if (ctx->solar && ok) {
        double initial_energy = 0.0, final_energy = 0.0;
        double initial_angular = 0.0, final_angular = 0.0;
        solar_invariants(ctx, ctx->init_pos3, ctx->init_vel3,
                         &initial_energy, &initial_angular);
        solar_invariants(ctx, be->pos3, be->vel3, &final_energy, &final_angular);
        const double energy_drift = fabs(final_energy - initial_energy) /
                                    fmax(1.0e-12, fabs(initial_energy));
        const double angular_drift = fabs(final_angular - initial_angular) /
                                     fmax(1.0e-12, fabs(initial_angular));
        out->passed = energy_drift < 0.05 && angular_drift < 0.05;
        snprintf(out->summary, sizeof(out->summary),
                 "max_pos_err=%.2e energy_drift=%.2e angular_drift=%.2e",
                 max_abs, energy_drift, angular_drift);
    } else {
        snprintf(out->summary, sizeof(out->summary), "max_pos_err=%.2e mom_drift=%.2e",
                 max_abs, mom_err);
    }
}

static void gravity_destroy(void *raw_ctx)
{
    gravity_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->init_pos3); free(ctx->init_vel3); free(ctx->masses);
    free(ctx->init_pos4); free(ctx->init_vel4);
    free(ctx->ref_pos3); free(ctx->ref_vel3);
    free(ctx);
}

const bench_descriptor *bench_gravity_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "gravity",
        .title = "Direct N-Body Gravitational Simulation",
        .discipline = "Physics / N-Body",
        .size_summary = "small=1024, medium=4096, large=16384, extreme=65536 bodies",
        .prepare = gravity_prepare,
        .init_backend = gravity_init_backend,
        .run_once = gravity_run_once,
        .verify = gravity_verify,
        .cleanup_backend = gravity_cleanup_backend,
        .destroy = gravity_destroy,
    };
    return &desc;
}

const bench_descriptor *bench_solar_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "solar",
        .title = "Solar-System Orbital Simulation",
        .discipline = "Physics / Astronomy",
        .size_summary = "small=10, medium=100, large=1000, extreme=10000 bodies",
        .prepare = solar_prepare,
        .init_backend = gravity_init_backend,
        .run_once = gravity_run_once,
        .verify = gravity_verify,
        .cleanup_backend = gravity_cleanup_backend,
        .destroy = gravity_destroy,
    };
    return &desc;
}
