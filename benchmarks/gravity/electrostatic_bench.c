#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/gravity/electrostatic_fp32.inc"
#include "benchmarks/gravity/electrostatic_fp64.inc"

typedef struct elec_push_f32 {
    uint32_t obs_count;
    uint32_t charge_count;
    uint32_t pad0;
    uint32_t pad1;
    float k_e;
    float softening_sq;
} elec_push_f32;

typedef struct elec_push_f64 {
    uint32_t obs_count;
    uint32_t charge_count;
    uint32_t pad0;
    uint32_t pad1;
    double k_e;
    double softening_sq;
} elec_push_f64;

typedef struct elec_ctx {
    bench_config cfg;
    uint32_t charge_count;
    uint64_t obs_count;
    bool fp64;
    double k_e;
    double softening;
    uint64_t charge_pos_bytes;
    uint64_t charge_q_bytes;
    uint64_t obs_bytes;
    uint64_t field_bytes;
    uint64_t pot_bytes;
    void *charge_pos;
    void *charges;
    void *obs_pos;
    uint64_t ref_count;
    uint64_t *ref_indices;
    void *ref_field;
    void *ref_pot;
} elec_ctx;

typedef struct elec_be {
    void *field_out;
    void *pot_out;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_obs;
    raw_vk_buffer *vk_cpos;
    raw_vk_buffer *vk_cq;
    raw_vk_buffer *vk_field;
    raw_vk_buffer *vk_pot;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_obs;
    sulfur_buffer *sc_cpos;
    sulfur_buffer *sc_cq;
    sulfur_buffer *sc_field;
    sulfur_buffer *sc_pot;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} elec_be;

typedef struct elec_mt_arg {
    const elec_ctx *ctx;
    void *field_out;
    void *pot_out;
} elec_mt_arg;

typedef struct elec_sample_arg {
    const elec_ctx *ctx;
    const uint64_t *indices;
    void *field_out;
    void *pot_out;
} elec_sample_arg;

static void elec_eval_point_f32(const elec_ctx *ctx, uint64_t obs_idx,
                                sulfur_vec3f *field_out, float *pot_out)
{
    const sulfur_vec3f *cpos = ctx->charge_pos;
    const float *q = ctx->charges;
    const sulfur_vec3f obs = ((const sulfur_vec3f *)ctx->obs_pos)[obs_idx];
    const float ke = (float)ctx->k_e;
    const float eps2 = (float)(ctx->softening * ctx->softening);
    float ex = 0.0f;
    float ey = 0.0f;
    float ez = 0.0f;
    float pot = 0.0f;
    for (uint32_t j = 0U; j < ctx->charge_count; ++j) {
        const float dx = obs.x - cpos[j].x;
        const float dy = obs.y - cpos[j].y;
        const float dz = obs.z - cpos[j].z;
        const float inv_r = 1.0f / sqrtf(dx * dx + dy * dy + dz * dz + eps2);
        const float q_inv_r = q[j] * inv_r;
        const float q_inv_r3 = q_inv_r * inv_r * inv_r;
        ex += dx * q_inv_r3;
        ey += dy * q_inv_r3;
        ez += dz * q_inv_r3;
        pot += q_inv_r;
    }
    *field_out = (sulfur_vec3f){ex * ke, ey * ke, ez * ke};
    *pot_out = pot * ke;
}

static void elec_eval_point_f64(const elec_ctx *ctx, uint64_t obs_idx,
                                sulfur_vec3d *field_out, double *pot_out)
{
    const sulfur_vec3d *cpos = ctx->charge_pos;
    const double *q = ctx->charges;
    const sulfur_vec3d obs = ((const sulfur_vec3d *)ctx->obs_pos)[obs_idx];
    const double ke = ctx->k_e;
    const double eps2 = ctx->softening * ctx->softening;
    double ex = 0.0;
    double ey = 0.0;
    double ez = 0.0;
    double pot = 0.0;
    for (uint32_t j = 0U; j < ctx->charge_count; ++j) {
        const double dx = obs.x - cpos[j].x;
        const double dy = obs.y - cpos[j].y;
        const double dz = obs.z - cpos[j].z;
        const double inv_r = 1.0 / sqrt(dx * dx + dy * dy + dz * dz + eps2);
        const double q_inv_r = q[j] * inv_r;
        const double q_inv_r3 = q_inv_r * inv_r * inv_r;
        ex += dx * q_inv_r3;
        ey += dy * q_inv_r3;
        ez += dz * q_inv_r3;
        pot += q_inv_r;
    }
    *field_out = (sulfur_vec3d){ex * ke, ey * ke, ez * ke};
    *pot_out = pot * ke;
}

static void elec_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const elec_mt_arg *arg = raw;
    const elec_ctx *ctx = arg->ctx;
    if (ctx->fp64) {
        sulfur_vec3d *fout = arg->field_out;
        double *vout = arg->pot_out;
        for (uint64_t i = begin; i < end; ++i) {
            elec_eval_point_f64(ctx, i, &fout[i], &vout[i]);
        }
    } else {
        sulfur_vec3f *fout = arg->field_out;
        float *vout = arg->pot_out;
        for (uint64_t i = begin; i < end; ++i) {
            elec_eval_point_f32(ctx, i, &fout[i], &vout[i]);
        }
    }
}

static void elec_sample_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const elec_sample_arg *arg = raw;
    const elec_ctx *ctx = arg->ctx;
    if (ctx->fp64) {
        sulfur_vec3d *fout = arg->field_out;
        double *vout = arg->pot_out;
        for (uint64_t k = begin; k < end; ++k) {
            elec_eval_point_f64(ctx, arg->indices[k], &fout[k], &vout[k]);
        }
    } else {
        sulfur_vec3f *fout = arg->field_out;
        float *vout = arg->pot_out;
        for (uint64_t k = begin; k < end; ++k) {
            elec_eval_point_f32(ctx, arg->indices[k], &fout[k], &vout[k]);
        }
    }
}

static void elec_destroy(void *raw_ctx)
{
    elec_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->charge_pos);
    free(ctx->charges);
    free(ctx->obs_pos);
    free(ctx->ref_indices);
    free(ctx->ref_field);
    free(ctx->ref_pot);
    free(ctx);
}

static bool elec_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                         char *err, size_t err_size)
{
    static const uint32_t charge_presets[4] = {1024U, 4096U, 16384U, 32768U};
    static const uint64_t obs_presets[4] = {1024U, 4096U, 16384U, 32768U};
    const uint32_t charge_count = cfg->electrostatic_charges != 0U
        ? cfg->electrostatic_charges : charge_presets[cfg->size];
    const uint64_t obs_count = cfg->electrostatic_obs != 0U
        ? cfg->electrostatic_obs : obs_presets[cfg->size];
    const double softening = cfg->softening > 0.0 ? cfg->softening : 0.05;
    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t vec3_sz = fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t elem_sz = fp64 ? sizeof(double) : sizeof(float);

    uint64_t charge_pos_bytes = 0U;
    uint64_t charge_q_bytes = 0U;
    uint64_t obs_bytes = 0U;
    uint64_t pot_bytes = 0U;
    if (!bench_mul_u64(charge_count, vec3_sz, &charge_pos_bytes) ||
        !bench_mul_u64(charge_count, elem_sz, &charge_q_bytes) ||
        !bench_mul_u64(obs_count, vec3_sz, &obs_bytes) ||
        !bench_mul_u64(obs_count, elem_sz, &pot_bytes) ||
        charge_pos_bytes > SIZE_MAX || charge_q_bytes > SIZE_MAX ||
        obs_bytes > SIZE_MAX || pot_bytes > SIZE_MAX) {
        snprintf(err, err_size, "electrostatic size overflow");
        return false;
    }

    elec_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->charge_count = charge_count;
    ctx->obs_count = obs_count;
    ctx->fp64 = fp64;
    ctx->k_e = 1.0;
    ctx->softening = softening;
    ctx->charge_pos_bytes = charge_pos_bytes;
    ctx->charge_q_bytes = charge_q_bytes;
    ctx->obs_bytes = obs_bytes;
    ctx->field_bytes = obs_bytes;
    ctx->pot_bytes = pot_bytes;
    ctx->charge_pos = malloc((size_t)charge_pos_bytes);
    ctx->charges = malloc((size_t)charge_q_bytes);
    ctx->obs_pos = malloc((size_t)obs_bytes);
    if (ctx->charge_pos == NULL || ctx->charges == NULL || ctx->obs_pos == NULL) {
        elec_destroy(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xE1EC7057ULL;
    for (uint32_t j = 0U; j < charge_count; ++j) {
        const double x = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double y = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double z = bench_rand_unit(&rng) * 4.0 - 2.0;
        const double sign = (j & 1U) == 0U ? 1.0 : -1.0;
        const double q = sign * (0.25 + bench_rand_unit(&rng) * 0.75);
        if (fp64) {
            ((sulfur_vec3d *)ctx->charge_pos)[j] = (sulfur_vec3d){x, y, z};
            ((double *)ctx->charges)[j] = q;
        } else {
            ((sulfur_vec3f *)ctx->charge_pos)[j] = (sulfur_vec3f){(float)x, (float)y, (float)z};
            ((float *)ctx->charges)[j] = (float)q;
        }
    }
    for (uint64_t i = 0U; i < obs_count; ++i) {
        const double x = bench_rand_unit(&rng) * 5.0 - 2.5;
        const double y = bench_rand_unit(&rng) * 5.0 - 2.5;
        const double z = bench_rand_unit(&rng) * 5.0 - 2.5;
        if (fp64) {
            ((sulfur_vec3d *)ctx->obs_pos)[i] = (sulfur_vec3d){x, y, z};
        } else {
            ((sulfur_vec3f *)ctx->obs_pos)[i] = (sulfur_vec3f){(float)x, (float)y, (float)z};
        }
    }

    uint64_t interactions = 0U;
    const bool full_ref = bench_mul_u64(obs_count, charge_count, &interactions) &&
                          interactions <= (32ULL * 1024ULL * 1024ULL);
    const uint64_t ref_count = full_ref ? obs_count : (obs_count < 512U ? obs_count : 512U);
    ctx->ref_indices = malloc((size_t)(ref_count * sizeof(uint64_t)));
    ctx->ref_field = malloc((size_t)(ref_count * vec3_sz));
    ctx->ref_pot = malloc((size_t)(ref_count * elem_sz));
    if (ctx->ref_indices != NULL && ctx->ref_field != NULL && ctx->ref_pot != NULL) {
        ctx->ref_count = ref_count;
        for (uint64_t k = 0U; k < ref_count; ++k) {
            ctx->ref_indices[k] = full_ref ? k : ((k * obs_count) / ref_count);
        }
        bench_thread_pool *pool = bench_pool_create(cfg->threads);
        if (pool != NULL) {
            elec_sample_arg arg = {ctx, ctx->ref_indices, ctx->ref_field, ctx->ref_pot};
            bench_pool_parallel_for(pool, ref_count, elec_sample_slice, &arg);
            bench_pool_destroy(pool);
        } else {
            elec_sample_arg arg = {ctx, ctx->ref_indices, ctx->ref_field, ctx->ref_pot};
            elec_sample_slice(&arg, 0U, ref_count, 0U);
        }
    } else {
        free(ctx->ref_indices);
        free(ctx->ref_field);
        free(ctx->ref_pot);
        ctx->ref_indices = NULL;
        ctx->ref_field = NULL;
        ctx->ref_pot = NULL;
        ctx->ref_count = 0U;
    }

    snprintf(info->description, sizeof(info->description),
             "%llu obs x %u charges (eps=%.4g)",
             (unsigned long long)obs_count, charge_count, softening);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)obs_count * (double)charge_count * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GInt/s");
    info->secondary_work = 18.0 * (double)obs_count * (double)charge_count * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GFLOP/s");
    info->input_host_bytes = obs_bytes + charge_pos_bytes + charge_q_bytes;
    info->output_host_bytes = obs_bytes + pot_bytes;
    *bench_ctx = ctx;
    return true;
}

static void elec_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    elec_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->field_out);
    free(be->pot_out);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        raw_vk_buffer_destroy(be->vk, be->vk_obs);
        raw_vk_buffer_destroy(be->vk, be->vk_cpos);
        raw_vk_buffer_destroy(be->vk, be->vk_cq);
        raw_vk_buffer_destroy(be->vk, be->vk_field);
        raw_vk_buffer_destroy(be->vk, be->vk_pot);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_obs);
        sulfur_buffer_destroy(be->sc_cpos);
        sulfur_buffer_destroy(be->sc_cq);
        sulfur_buffer_destroy(be->sc_field);
        sulfur_buffer_destroy(be->sc_pot);
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool elec_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                              bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const elec_ctx *ctx = raw_ctx;
    elec_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    be->field_out = malloc((size_t)ctx->field_bytes);
    be->pot_out = malloc((size_t)ctx->pot_bytes);
    if (be->field_out == NULL || be->pot_out == NULL) {
        elec_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->field_bytes + ctx->pot_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (ctx->obs_count > UINT32_MAX / 3U || ctx->charge_count > UINT32_MAX / 3U) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "problem size exceeds shader index range");
            return false;
        }
        raw_vk_device_info vinfo;
        if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                           skip_reason, skip_size)) {
            elec_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const uint64_t wg_x = (ctx->obs_count - 1U) / 128U + 1U;
        if (ctx->obs_bytes > vinfo.max_storage_range ||
            ctx->charge_pos_bytes > vinfo.max_storage_range ||
            wg_x > vinfo.max_workgroups[0]) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "workload exceeds Vulkan device limits");
            return false;
        }
        const void *spv = ctx->fp64 ? (const void *)bench_electrostatic_fp64_spirv
                                    : (const void *)bench_electrostatic_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_electrostatic_fp64_spirv)
                                        : sizeof(bench_electrostatic_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(elec_push_f64)
                                       : (uint32_t)sizeof(elec_push_f32);
        if (!raw_vk_buffer_create(be->vk, ctx->obs_bytes, true, &be->vk_obs) ||
            !raw_vk_buffer_create(be->vk, ctx->charge_pos_bytes, true, &be->vk_cpos) ||
            !raw_vk_buffer_create(be->vk, ctx->charge_q_bytes, true, &be->vk_cq) ||
            !raw_vk_buffer_create(be->vk, ctx->field_bytes, true, &be->vk_field) ||
            !raw_vk_buffer_create(be->vk, ctx->pot_bytes, true, &be->vk_pot) ||
            !raw_vk_pipeline_create(be->vk, spv, spv_sz, 5U, psz, &be->vk_pipe)) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
            return false;
        }
        init_info->device_bytes = ctx->obs_bytes + ctx->charge_pos_bytes + ctx->charge_q_bytes +
                                  ctx->field_bytes + ctx->pot_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->obs_count > UINT32_MAX / 3U || ctx->charge_count > UINT32_MAX / 3U) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "problem size exceeds shader index range");
            return false;
        }
        sulfur_device_information sinfo;
        if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                         skip_reason, skip_size)) {
            elec_cleanup_backend(raw_ctx, backend, be);
            return false;
        }
        const uint64_t wg_x = (ctx->obs_count - 1U) / 128U + 1U;
        if (ctx->obs_bytes > sinfo.limits.max_storage_buffer_range ||
            ctx->charge_pos_bytes > sinfo.limits.max_storage_buffer_range ||
            wg_x > sinfo.limits.max_workgroup_count[0]) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "workload exceeds Sulfur device limits");
            return false;
        }
        const sulfur_compute_binding_description descs[5] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint32_t local[3] = {128U, 1U, 1U};
        const uint32_t smem = (uint32_t)(128U * 4U * (ctx->fp64 ? sizeof(double) : sizeof(float)));
        const void *spv = ctx->fp64 ? (const void *)bench_electrostatic_fp64_spirv
                                    : (const void *)bench_electrostatic_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_electrostatic_fp64_spirv)
                                        : sizeof(bench_electrostatic_fp32_spirv);
        const uint32_t psz = ctx->fp64 ? (uint32_t)sizeof(elec_push_f64)
                                       : (uint32_t)sizeof(elec_push_f32);
        if (!sulfur_bench_buffer_create(be->sc, ctx->obs_bytes, &be->sc_obs) ||
            !sulfur_bench_buffer_create(be->sc, ctx->charge_pos_bytes, &be->sc_cpos) ||
            !sulfur_bench_buffer_create(be->sc, ctx->charge_q_bytes, &be->sc_cq) ||
            !sulfur_bench_buffer_create(be->sc, ctx->field_bytes, &be->sc_field) ||
            !sulfur_bench_buffer_create(be->sc, ctx->pot_bytes, &be->sc_pot) ||
            !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 5U, psz, local, smem,
                                          ctx->fp64, &be->sc_pipe)) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
            return false;
        }
        init_info->device_bytes = ctx->obs_bytes + ctx->charge_pos_bytes + ctx->charge_q_bytes +
                                  ctx->field_bytes + ctx->pot_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            elec_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool elec_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_run_timing *timing, char *err, size_t err_size)
{
    const elec_ctx *ctx = raw_ctx;
    elec_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        elec_mt_arg arg = {ctx, be->field_out, be->pot_out};
        elec_slice(&arg, 0U, ctx->obs_count, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        elec_mt_arg arg = {ctx, be->field_out, be->pot_out};
        bench_pool_parallel_for(be->pool, ctx->obs_count, elec_slice, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_obs, ctx->obs_pos, ctx->obs_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_cpos, ctx->charge_pos, ctx->charge_pos_bytes,
                           &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_cq, ctx->charges, ctx->charge_q_bytes,
                           &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const elec_push_f32 pf32 = {
            .obs_count = (uint32_t)ctx->obs_count,
            .charge_count = ctx->charge_count,
            .pad0 = 0U,
            .pad1 = 0U,
            .k_e = (float)ctx->k_e,
            .softening_sq = (float)(ctx->softening * ctx->softening),
        };
        const elec_push_f64 pf64 = {
            .obs_count = (uint32_t)ctx->obs_count,
            .charge_count = ctx->charge_count,
            .pad0 = 0U,
            .pad1 = 0U,
            .k_e = ctx->k_e,
            .softening_sq = ctx->softening * ctx->softening,
        };
        raw_vk_buffer *bufs[5] = {be->vk_obs, be->vk_cpos, be->vk_cq, be->vk_field, be->vk_pot};
        const uint32_t wg_x = (uint32_t)((ctx->obs_count - 1U) / 128U + 1U);
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe,
            .buffers = bufs,
            .buffer_count = 5U,
            .push_constants = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32,
            .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32),
            .workgroups = {wg_x, 1U, 1U},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U, &timing->compute_host_s,
                                  &timing->compute_device_s)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_field, be->field_out, ctx->field_bytes,
                             &timing->readback_s) ||
            !raw_vk_readback(be->vk, be->vk_pot, be->pot_out, ctx->pot_bytes,
                             &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!sulfur_bench_upload(be->sc, be->sc_obs, ctx->obs_pos, ctx->obs_bytes,
                                 &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_cpos, ctx->charge_pos, ctx->charge_pos_bytes,
                                 &timing->upload_s) ||
            !sulfur_bench_upload(be->sc, be->sc_cq, ctx->charges, ctx->charge_q_bytes,
                                 &timing->upload_s)) {
            snprintf(err, err_size, "upload failed");
            return false;
        }
        const elec_push_f32 pf32 = {
            .obs_count = (uint32_t)ctx->obs_count,
            .charge_count = ctx->charge_count,
            .pad0 = 0U,
            .pad1 = 0U,
            .k_e = (float)ctx->k_e,
            .softening_sq = (float)(ctx->softening * ctx->softening),
        };
        const elec_push_f64 pf64 = {
            .obs_count = (uint32_t)ctx->obs_count,
            .charge_count = ctx->charge_count,
            .pad0 = 0U,
            .pad1 = 0U,
            .k_e = ctx->k_e,
            .softening_sq = ctx->softening * ctx->softening,
        };
        sulfur_buffer *bufs[5] = {be->sc_obs, be->sc_cpos, be->sc_cq, be->sc_field, be->sc_pot};
        const uint64_t sizes[5] = {ctx->obs_bytes, ctx->charge_pos_bytes, ctx->charge_q_bytes,
                                   ctx->field_bytes, ctx->pot_bytes};
        const uint32_t wg_x = (uint32_t)((ctx->obs_count - 1U) / 128U + 1U);
        const sulfur_bench_step step = {
            .pipe = &be->sc_pipe,
            .buffers = bufs,
            .sizes = sizes,
            .buffer_count = 5U,
            .push_constants = ctx->fp64 ? (const void *)&pf64 : (const void *)&pf32,
            .push_constant_size = ctx->fp64 ? (uint32_t)sizeof(pf64) : (uint32_t)sizeof(pf32),
            .workgroups = {wg_x, 1U, 1U},
        };
        if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                        &timing->compute_device_s, &timing->has_device_time)) {
            snprintf(err, err_size, "dispatch failed");
            return false;
        }
        if (!sulfur_bench_readback(be->sc, be->sc_field, be->field_out, ctx->field_bytes,
                                   &timing->readback_s) ||
            !sulfur_bench_readback(be->sc, be->sc_pot, be->pot_out, ctx->pot_bytes,
                                   &timing->readback_s)) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_electrostatic_field_f64(be->math_ctx, ctx->charge_pos, ctx->charges,
                                             ctx->charge_count, ctx->obs_pos, ctx->obs_count,
                                             ctx->k_e, ctx->softening, be->field_out, be->pot_out)
            : sulfur_electrostatic_field_f32(be->math_ctx, ctx->charge_pos, ctx->charges,
                                             ctx->charge_count, ctx->obs_pos, ctx->obs_count,
                                             (float)ctx->k_e, (float)ctx->softening,
                                             be->field_out, be->pot_out);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_electrostatic_field: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }
    return false;
}

static void elec_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_verify_info *out)
{
    (void)backend;
    const elec_ctx *ctx = raw_ctx;
    const elec_be *be = raw_be;
    const double tol = ctx->fp64 ? 1.0e-9 : 2.0e-3;
    double max_abs = 0.0;
    double max_rel = 0.0;
    bool ok = true;

    for (uint64_t i = 0U; i < ctx->obs_count; ++i) {
        if (ctx->fp64) {
            const sulfur_vec3d f = ((const sulfur_vec3d *)be->field_out)[i];
            const double v = ((const double *)be->pot_out)[i];
            if (!isfinite(f.x) || !isfinite(f.y) || !isfinite(f.z) || !isfinite(v)) {
                ok = false;
                break;
            }
        } else {
            const sulfur_vec3f f = ((const sulfur_vec3f *)be->field_out)[i];
            const float v = ((const float *)be->pot_out)[i];
            if (!isfinite(f.x) || !isfinite(f.y) || !isfinite(f.z) || !isfinite(v)) {
                ok = false;
                break;
            }
        }
    }

    for (uint64_t k = 0U; ok && k < ctx->ref_count; ++k) {
        const uint64_t idx = ctx->ref_indices[k];
        double fx, fy, fz, fv;
        double rx, ry, rz, rv;
        if (ctx->fp64) {
            const sulfur_vec3d g = ((const sulfur_vec3d *)be->field_out)[idx];
            const sulfur_vec3d r = ((const sulfur_vec3d *)ctx->ref_field)[k];
            fx = g.x; fy = g.y; fz = g.z;
            rx = r.x; ry = r.y; rz = r.z;
            fv = ((const double *)be->pot_out)[idx];
            rv = ((const double *)ctx->ref_pot)[k];
        } else {
            const sulfur_vec3f g = ((const sulfur_vec3f *)be->field_out)[idx];
            const sulfur_vec3f r = ((const sulfur_vec3f *)ctx->ref_field)[k];
            fx = g.x; fy = g.y; fz = g.z;
            rx = r.x; ry = r.y; rz = r.z;
            fv = ((const float *)be->pot_out)[idx];
            rv = ((const float *)ctx->ref_pot)[k];
        }
        const double fe = fmax(fabs(fx - rx), fmax(fabs(fy - ry), fabs(fz - rz)));
        const double fmag = fmax(1.0, fmax(fabs(rx), fmax(fabs(ry), fabs(rz))));
        const double fre = fe / fmag;
        const double ve = fabs(fv - rv);
        const double vre = ve / fmax(1.0, fabs(rv));
        const double ae = fmax(fe, ve);
        const double re = fmax(fre, vre);
        if (ae > max_abs) {
            max_abs = ae;
        }
        if (re > max_rel) {
            max_rel = re;
        }
        if ((fe > tol && fre > tol) || (ve > tol && vre > tol)) {
            ok = false;
        }
    }

    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    snprintf(out->summary, sizeof(out->summary), "checked=%llu max_abs=%.2e max_rel=%.2e",
             (unsigned long long)ctx->ref_count, max_abs, max_rel);
}

const bench_descriptor *bench_electrostatic_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "electrostatic",
        .title = "3D Electrostatic Field and Potential",
        .discipline = "Physics",
        .size_summary = "small=1024x1024, medium=4096x4096, large=16384x16384, extreme=32768x32768",
        .prepare = elec_prepare,
        .init_backend = elec_init_backend,
        .run_once = elec_run_once,
        .verify = elec_verify,
        .cleanup_backend = elec_cleanup_backend,
        .destroy = elec_destroy,
    };
    return &desc;
}
