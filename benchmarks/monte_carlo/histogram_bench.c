#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/monte_carlo/histogram_i32.inc"
#include "benchmarks/monte_carlo/histogram_u32.inc"
#include "benchmarks/monte_carlo/histogram_i64.inc"
#include "benchmarks/monte_carlo/histogram_u64.inc"
#include "benchmarks/monte_carlo/histogram_f32.inc"
#include "benchmarks/monte_carlo/histogram_f64.inc"

#define BENCH_HIST_SHARED_BINS 1024U
#define BENCH_HIST_MAX_WG 2048U
#define BENCH_HIST_MAX_CHUNK_BYTES (128ULL * 1024ULL * 1024ULL)

typedef struct hist_push {
    uint32_t count;
    uint32_t bin_count;
    uint32_t workgroups;
    uint32_t mode;
    uint32_t flags;
    uint32_t pad0;
    uint32_t min_lo;
    uint32_t min_hi;
    uint32_t max_lo;
    uint32_t max_hi;
    uint32_t scale_lo;
    uint32_t scale_hi;
} hist_push;

typedef struct hist_ctx {
    bench_config cfg;
    uint64_t count;
    uint32_t bins;
    uint32_t dist;
    sulfur_math_type type;
    uint64_t elem_size;
    uint64_t input_bytes;
    uint64_t bins_bytes;
    uint32_t flags;
    uint32_t min_lo, min_hi;
    uint32_t max_lo, max_hi;
    uint32_t scale_lo, scale_hi;
    int32_t min_i32, max_i32;
    uint32_t min_u32, max_u32;
    int64_t min_i64, max_i64;
    uint64_t min_u64, max_u64;
    float min_f32, max_f32, scale_f32;
    double min_f64, max_f64, scale_f64;
    void *values;
    bool has_ref;
    uint64_t *ref_bins;
} hist_ctx;

typedef struct hist_be {
    uint64_t *bins;
    uint32_t *raw_bins;
    uint64_t *thread_bins;
    bench_thread_pool *pool;
    uint64_t chunk_elems;
    uint64_t chunk_bytes;
    raw_vk_context *vk;
    raw_vk_buffer *vk_in;
    raw_vk_buffer *vk_out;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_in;
    sulfur_buffer *sc_out;
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} hist_be;

typedef struct hist_mt_arg {
    const hist_ctx *ctx;
    uint64_t *thread_bins;
} hist_mt_arg;

static const char *hist_type_label(sulfur_math_type t)
{
    switch (t) {
        case SULFUR_MATH_I32: return "I32";
        case SULFUR_MATH_U32: return "U32";
        case SULFUR_MATH_I64: return "I64";
        case SULFUR_MATH_U64: return "U64";
        case SULFUR_MATH_F32: return "FP32";
        case SULFUR_MATH_F64: return "FP64";
        default: return "UNK";
    }
}

static const char *hist_dist_label(uint32_t d)
{
    switch (d) {
        case 1U: return "clustered";
        case 2U: return "skewed";
        default: return "uniform";
    }
}

static uint32_t hist_bin_u64_offset(uint64_t offset, uint64_t span, uint32_t bin_count)
{
    if (span <= UINT32_MAX) {
        return (uint32_t)((offset * (uint64_t)bin_count) / span);
    }
    const uint64_t lo_prod = (offset & 0xFFFFFFFFULL) * (uint64_t)bin_count;
    const uint64_t hi_prod = (offset >> 32U) * (uint64_t)bin_count + (lo_prod >> 32U);
    uint64_t rem = hi_prod;
    uint32_t q = (uint32_t)(lo_prod & 0xFFFFFFFFULL);
    for (uint32_t i = 0U; i < 32U; ++i) {
        const uint64_t carry = rem >> 63U;
        rem = (rem << 1U) | (uint64_t)(q >> 31U);
        q <<= 1U;
        if (carry != 0U || rem >= span) {
            rem -= span;
            q |= 1U;
        }
    }
    return q;
}

static void hist_native_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    const hist_mt_arg *arg = raw;
    const hist_ctx *ctx = arg->ctx;
    const uint32_t bins = ctx->bins;
    uint64_t *out = arg->thread_bins + (size_t)worker_idx * (size_t)bins;
    memset(out, 0, (size_t)bins * sizeof(uint64_t));

    if (ctx->type == SULFUR_MATH_I32) {
        const int32_t *v = ctx->values;
        const int32_t mn = ctx->min_i32;
        const int32_t mx = ctx->max_i32;
        const uint32_t span = (uint32_t)mx - (uint32_t)mn;
        for (uint64_t i = begin; i < end; ++i) {
            const int32_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            const uint32_t bin = val == mx ? (bins - 1U)
                : (uint32_t)(((uint64_t)((uint32_t)val - (uint32_t)mn) * (uint64_t)bins) /
                             (uint64_t)span);
            ++out[bin];
        }
    } else if (ctx->type == SULFUR_MATH_U32) {
        const uint32_t *v = ctx->values;
        const uint32_t mn = ctx->min_u32;
        const uint32_t mx = ctx->max_u32;
        const uint32_t span = mx - mn;
        for (uint64_t i = begin; i < end; ++i) {
            const uint32_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            const uint32_t bin = val == mx ? (bins - 1U)
                : (uint32_t)(((uint64_t)(val - mn) * (uint64_t)bins) / (uint64_t)span);
            ++out[bin];
        }
    } else if (ctx->type == SULFUR_MATH_I64) {
        const int64_t *v = ctx->values;
        const int64_t mn = ctx->min_i64;
        const int64_t mx = ctx->max_i64;
        const uint64_t span = (uint64_t)mx - (uint64_t)mn;
        for (uint64_t i = begin; i < end; ++i) {
            const int64_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            const uint32_t bin = val == mx ? (bins - 1U)
                : hist_bin_u64_offset((uint64_t)val - (uint64_t)mn, span, bins);
            ++out[bin];
        }
    } else if (ctx->type == SULFUR_MATH_U64) {
        const uint64_t *v = ctx->values;
        const uint64_t mn = ctx->min_u64;
        const uint64_t mx = ctx->max_u64;
        const uint64_t span = mx - mn;
        for (uint64_t i = begin; i < end; ++i) {
            const uint64_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            const uint32_t bin = val == mx ? (bins - 1U)
                : hist_bin_u64_offset(val - mn, span, bins);
            ++out[bin];
        }
    } else if (ctx->type == SULFUR_MATH_F32) {
        const float *v = ctx->values;
        const float mn = ctx->min_f32;
        const float mx = ctx->max_f32;
        const float scale = ctx->scale_f32;
        const bool half_scale = ctx->flags != 0U;
        for (uint64_t i = begin; i < end; ++i) {
            const float val = v[i];
            if (!(val >= mn && val <= mx)) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const float diff = half_scale ? (val * 0.5f - mn * 0.5f) : (val - mn);
                const float scaled = floorf(diff * scale);
                if (scaled <= 0.0f) {
                    bin = 0U;
                } else if (scaled >= (float)bins) {
                    bin = bins - 1U;
                } else {
                    bin = (uint32_t)scaled;
                    if (bin >= bins) {
                        bin = bins - 1U;
                    }
                }
            }
            ++out[bin];
        }
    } else {
        const double *v = ctx->values;
        const double mn = ctx->min_f64;
        const double mx = ctx->max_f64;
        const double scale = ctx->scale_f64;
        const bool half_scale = ctx->flags != 0U;
        for (uint64_t i = begin; i < end; ++i) {
            const double val = v[i];
            if (!(val >= mn && val <= mx)) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const double diff = half_scale ? (val * 0.5 - mn * 0.5) : (val - mn);
                const double scaled = floor(diff * scale);
                if (scaled <= 0.0) {
                    bin = 0U;
                } else if (scaled >= (double)bins) {
                    bin = bins - 1U;
                } else {
                    bin = (uint32_t)scaled;
                    if (bin >= bins) {
                        bin = bins - 1U;
                    }
                }
            }
            ++out[bin];
        }
    }
}

static void hist_select_spirv(sulfur_math_type type, const void **spirv, size_t *size)
{
    switch (type) {
        case SULFUR_MATH_I32:
            *spirv = bench_histogram_i32_spirv;
            *size = sizeof(bench_histogram_i32_spirv);
            break;
        case SULFUR_MATH_U32:
            *spirv = bench_histogram_u32_spirv;
            *size = sizeof(bench_histogram_u32_spirv);
            break;
        case SULFUR_MATH_I64:
            *spirv = bench_histogram_i64_spirv;
            *size = sizeof(bench_histogram_i64_spirv);
            break;
        case SULFUR_MATH_U64:
            *spirv = bench_histogram_u64_spirv;
            *size = sizeof(bench_histogram_u64_spirv);
            break;
        case SULFUR_MATH_F32:
            *spirv = bench_histogram_f32_spirv;
            *size = sizeof(bench_histogram_f32_spirv);
            break;
        case SULFUR_MATH_F64:
        default:
            *spirv = bench_histogram_f64_spirv;
            *size = sizeof(bench_histogram_f64_spirv);
            break;
    }
}

static double hist_sample_t(uint32_t dist, uint64_t *rng, uint64_t idx)
{
    const double u = bench_rand_unit(rng);
    if ((idx & 63ULL) == 0ULL) {
        return -0.05;
    }
    if ((idx & 63ULL) == 1ULL) {
        return 1.05;
    }
    if ((idx & 1023ULL) == 2ULL) {
        return 0.0;
    }
    if ((idx & 1023ULL) == 3ULL) {
        return 1.0;
    }
    if (dist == 1U) {
        static const double centers[4] = {0.15, 0.40, 0.70, 0.85};
        const double tri = (u + bench_rand_unit(rng) + bench_rand_unit(rng)) / 3.0 - 0.5;
        const double t = centers[idx & 3ULL] + tri * 0.16;
        return t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    }
    if (dist == 2U) {
        const double u2 = u * u;
        return u2 * u2;
    }
    return u;
}

typedef struct hist_gen_arg {
    hist_ctx *ctx;
    uint64_t seed;
} hist_gen_arg;

static void hist_generate_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const hist_gen_arg *arg = raw;
    hist_ctx *ctx = arg->ctx;
    uint64_t rng = arg->seed ^ (begin * 0x9E3779B97F4A7C15ULL + 0x517CC1B727220A95ULL);
    for (uint64_t i = begin; i < end; ++i) {
        const double t = hist_sample_t(ctx->dist, &rng, i);
        if (ctx->type == SULFUR_MATH_I32) {
            const double v = (double)ctx->min_i32 + t * ((double)ctx->max_i32 - (double)ctx->min_i32);
            ((int32_t *)ctx->values)[i] = (int32_t)llround(v);
        } else if (ctx->type == SULFUR_MATH_U32) {
            const double v = (double)ctx->min_u32 + t * ((double)ctx->max_u32 - (double)ctx->min_u32);
            ((uint32_t *)ctx->values)[i] = v < 0.0 ? 0U : (uint32_t)llround(v);
        } else if (ctx->type == SULFUR_MATH_I64) {
            const double v = (double)ctx->min_i64 + t * ((double)ctx->max_i64 - (double)ctx->min_i64);
            ((int64_t *)ctx->values)[i] = (int64_t)llround(v);
        } else if (ctx->type == SULFUR_MATH_U64) {
            const double v = (double)ctx->min_u64 + t * ((double)ctx->max_u64 - (double)ctx->min_u64);
            ((uint64_t *)ctx->values)[i] = v < 0.0 ? 0ULL : (uint64_t)llround(v);
        } else if (ctx->type == SULFUR_MATH_F32) {
            if ((i & 4095ULL) == 7ULL) {
                ((float *)ctx->values)[i] = NAN;
            } else {
                const double v = (double)ctx->min_f32 + t * ((double)ctx->max_f32 - (double)ctx->min_f32);
                ((float *)ctx->values)[i] = (float)v;
            }
        } else {
            if ((i & 4095ULL) == 7ULL) {
                ((double *)ctx->values)[i] = NAN;
            } else {
                ((double *)ctx->values)[i] = ctx->min_f64 + t * (ctx->max_f64 - ctx->min_f64);
            }
        }
    }
}

static bool hist_prepare(const bench_config *cfg, void **bench_ctx,
                         bench_workload_info *info, char *err, size_t err_size)
{
    static const uint64_t presets[4] = {1000000ULL, 16000000ULL, 128000000ULL, 512000000ULL};
    const uint64_t count = cfg->sort_elements != 0U ? cfg->sort_elements : presets[cfg->size];
    const uint32_t bins = cfg->hist_bins != 0U ? cfg->hist_bins : 256U;
    if (count == 0U || bins == 0U) {
        snprintf(err, err_size, "element count and bin count must be > 0");
        return false;
    }

    const sulfur_math_type type = cfg->data_type_explicit
        ? cfg->data_type
        : (cfg->precision == BENCH_PREC_FP64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32);
    const uint64_t elem_size = (type == SULFUR_MATH_I32 || type == SULFUR_MATH_U32 ||
                                type == SULFUR_MATH_F32) ? 4U : 8U;

    uint64_t input_bytes = 0U;
    uint64_t bins_bytes = 0U;
    if (!bench_mul_u64(count, elem_size, &input_bytes) ||
        !bench_mul_u64(bins, sizeof(uint64_t), &bins_bytes) ||
        input_bytes > SIZE_MAX || bins_bytes > SIZE_MAX) {
        snprintf(err, err_size, "histogram buffer size overflow");
        return false;
    }

    hist_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "host allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->count = count;
    ctx->bins = bins;
    ctx->dist = cfg->hist_dist;
    ctx->type = type;
    ctx->elem_size = elem_size;
    ctx->input_bytes = input_bytes;
    ctx->bins_bytes = bins_bytes;

    if (type == SULFUR_MATH_I32) {
        ctx->min_i32 = -1000000;
        ctx->max_i32 = 1000000;
        ctx->min_lo = (uint32_t)ctx->min_i32;
        ctx->max_lo = (uint32_t)ctx->max_i32;
    } else if (type == SULFUR_MATH_U32) {
        ctx->min_u32 = 1000U;
        ctx->max_u32 = 2001000U;
        ctx->min_lo = ctx->min_u32;
        ctx->max_lo = ctx->max_u32;
    } else if (type == SULFUR_MATH_I64) {
        ctx->min_i64 = -1000000000000LL;
        ctx->max_i64 = 1000000000000LL;
        const uint64_t umin = (uint64_t)ctx->min_i64;
        const uint64_t umax = (uint64_t)ctx->max_i64;
        ctx->min_lo = (uint32_t)(umin & 0xFFFFFFFFULL);
        ctx->min_hi = (uint32_t)(umin >> 32U);
        ctx->max_lo = (uint32_t)(umax & 0xFFFFFFFFULL);
        ctx->max_hi = (uint32_t)(umax >> 32U);
    } else if (type == SULFUR_MATH_U64) {
        ctx->min_u64 = 1000000000ULL;
        ctx->max_u64 = 2001000000000ULL;
        ctx->min_lo = (uint32_t)(ctx->min_u64 & 0xFFFFFFFFULL);
        ctx->min_hi = (uint32_t)(ctx->min_u64 >> 32U);
        ctx->max_lo = (uint32_t)(ctx->max_u64 & 0xFFFFFFFFULL);
        ctx->max_hi = (uint32_t)(ctx->max_u64 >> 32U);
    } else if (type == SULFUR_MATH_F32) {
        ctx->min_f32 = -100.0f;
        ctx->max_f32 = 100.0f;
        ctx->scale_f32 = (float)((double)bins / ((double)ctx->max_f32 - (double)ctx->min_f32));
        memcpy(&ctx->min_lo, &ctx->min_f32, sizeof(uint32_t));
        memcpy(&ctx->max_lo, &ctx->max_f32, sizeof(uint32_t));
        memcpy(&ctx->scale_lo, &ctx->scale_f32, sizeof(uint32_t));
    } else {
        ctx->min_f64 = -100.0;
        ctx->max_f64 = 100.0;
        ctx->scale_f64 = (double)bins / (ctx->max_f64 - ctx->min_f64);
        uint64_t mb = 0U;
        uint64_t xb = 0U;
        uint64_t sb = 0U;
        memcpy(&mb, &ctx->min_f64, sizeof(uint64_t));
        memcpy(&xb, &ctx->max_f64, sizeof(uint64_t));
        memcpy(&sb, &ctx->scale_f64, sizeof(uint64_t));
        ctx->min_lo = (uint32_t)(mb & 0xFFFFFFFFULL);
        ctx->min_hi = (uint32_t)(mb >> 32U);
        ctx->max_lo = (uint32_t)(xb & 0xFFFFFFFFULL);
        ctx->max_hi = (uint32_t)(xb >> 32U);
        ctx->scale_lo = (uint32_t)(sb & 0xFFFFFFFFULL);
        ctx->scale_hi = (uint32_t)(sb >> 32U);
    }

    ctx->values = malloc((size_t)input_bytes);
    if (ctx->values == NULL) {
        free(ctx);
        snprintf(err, err_size, "failed to allocate %llu MiB input array",
                 (unsigned long long)(input_bytes / (1024ULL * 1024ULL)));
        return false;
    }

    bench_thread_pool *pool = bench_pool_create(cfg->threads);
    hist_gen_arg garg = {.ctx = ctx, .seed = cfg->seed ^ 0x48495354ULL};
    if (pool != NULL) {
        bench_pool_parallel_for(pool, count, hist_generate_slice, &garg);
        bench_pool_destroy(pool);
    } else {
        hist_generate_slice(&garg, 0U, count, 0U);
    }

    snprintf(info->description, sizeof(info->description),
             "%llu %s elements -> %u bins (%s distribution)",
             (unsigned long long)count, hist_type_label(type), bins, hist_dist_label(ctx->dist));
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", hist_type_label(type));
    info->primary_work = (double)count * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GElem/s");
    info->secondary_work = (double)input_bytes * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = input_bytes;
    info->output_host_bytes = bins_bytes;
    *bench_ctx = ctx;
    return true;
}

static void hist_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    hist_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->bins);
    free(be->raw_bins);
    free(be->thread_bins);
    bench_pool_destroy(be->pool);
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
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static uint64_t hist_choose_chunk_elems(uint64_t count, uint64_t elem_size,
                                        uint64_t max_storage_range, uint64_t device_local_bytes)
{
    uint64_t max_bytes = BENCH_HIST_MAX_CHUNK_BYTES;
    if (max_storage_range > 0U && max_storage_range < max_bytes) {
        max_bytes = max_storage_range;
    }
    if (device_local_bytes > 0U && (device_local_bytes / 4U) < max_bytes) {
        max_bytes = device_local_bytes / 4U;
    }
    if (max_bytes < elem_size) {
        return 0U;
    }
    uint64_t elems = max_bytes / elem_size;
    if (elems > UINT32_MAX) {
        elems = UINT32_MAX;
    }
    if (elems > count) {
        elems = count;
    }
    return elems;
}

static bool hist_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                              bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const hist_ctx *ctx = raw_ctx;
    hist_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        return false;
    }
    be->bins = calloc(ctx->bins, sizeof(uint64_t));
    if (be->bins == NULL) {
        hist_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "bins allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->bins_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            hist_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool setup failed");
            return false;
        }
        const uint32_t nw = bench_pool_size(be->pool);
        be->thread_bins = calloc((size_t)nw * (size_t)ctx->bins, sizeof(uint64_t));
        if (be->thread_bins == NULL) {
            hist_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread bin buffer allocation failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const bool require_fp64 = ctx->type == SULFUR_MATH_F64;
        const void *spv = NULL;
        size_t spv_sz = 0U;
        hist_select_spirv(ctx->type, &spv, &spv_sz);
        be->raw_bins = malloc((size_t)ctx->bins_bytes);
        if (be->raw_bins == NULL) {
            hist_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "raw bin staging allocation failed");
            return false;
        }
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, require_fp64, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                hist_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            be->chunk_elems = hist_choose_chunk_elems(ctx->count, ctx->elem_size,
                                                      vinfo.max_storage_range,
                                                      vinfo.device_local_bytes);
            be->chunk_bytes = be->chunk_elems * ctx->elem_size;
            if (be->chunk_elems == 0U || ctx->bins_bytes > vinfo.max_storage_range ||
                !raw_vk_buffer_create(be->vk, be->chunk_bytes, true, &be->vk_in) ||
                !raw_vk_buffer_create(be->vk, ctx->bins_bytes, true, &be->vk_out) ||
                !raw_vk_pipeline_create(be->vk, spv, spv_sz, 2U,
                                        sizeof(hist_push), &be->vk_pipe)) {
                hist_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
                return false;
            }
        } else {
            sulfur_device_information sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, require_fp64, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                hist_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            uint64_t dev_local = 0U;
            for (uint32_t h = 0U; h < sinfo.memory_heap_count; ++h) {
                if (sinfo.memory_heaps[h].device_local && sinfo.memory_heaps[h].size > dev_local) {
                    dev_local = sinfo.memory_heaps[h].size;
                }
            }
            be->chunk_elems = hist_choose_chunk_elems(ctx->count, ctx->elem_size,
                                                      sinfo.limits.max_storage_buffer_range,
                                                      dev_local);
            be->chunk_bytes = be->chunk_elems * ctx->elem_size;
            const sulfur_compute_binding_description descs[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            const uint32_t smem = BENCH_HIST_SHARED_BINS * (uint32_t)sizeof(uint32_t);
            if (be->chunk_elems == 0U ||
                ctx->bins_bytes > sinfo.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(be->sc, be->chunk_bytes, &be->sc_in) ||
                !sulfur_bench_buffer_create(be->sc, ctx->bins_bytes, &be->sc_out) ||
                !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 2U,
                                              sizeof(hist_push), local, smem,
                                              require_fp64, &be->sc_pipe)) {
                hist_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur Compute setup failed");
                return false;
            }
        }
        init_info->device_bytes = be->chunk_bytes + ctx->bins_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            hist_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool hist_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_run_timing *timing, char *err, size_t err_size)
{
    hist_ctx *ctx = raw_ctx;
    hist_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        hist_mt_arg arg = {.ctx = ctx, .thread_bins = be->bins};
        hist_native_slice(&arg, 0U, ctx->count, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (!ctx->has_ref) {
            ctx->ref_bins = malloc((size_t)ctx->bins_bytes);
            if (ctx->ref_bins != NULL) {
                memcpy(ctx->ref_bins, be->bins, (size_t)ctx->bins_bytes);
                ctx->has_ref = true;
            }
        }
        return true;
    }

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        const uint32_t nw = bench_pool_size(be->pool);
        hist_mt_arg arg = {.ctx = ctx, .thread_bins = be->thread_bins};
        bench_pool_parallel_for(be->pool, ctx->count, hist_native_slice, &arg);
        memset(be->bins, 0, (size_t)ctx->bins_bytes);
        for (uint32_t w = 0U; w < nw; ++w) {
            const uint64_t *wb = be->thread_bins + (size_t)w * (size_t)ctx->bins;
            for (uint32_t b = 0U; b < ctx->bins; ++b) {
                be->bins[b] += wb[b];
            }
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t zero_wg = (ctx->bins - 1U) / 256U + 1U;
        uint64_t offset = 0U;
        while (offset < ctx->count) {
            const uint64_t rem = ctx->count - offset;
            const uint32_t cur = (uint32_t)(rem < be->chunk_elems ? rem : be->chunk_elems);
            const uint64_t cur_bytes = (uint64_t)cur * ctx->elem_size;
            const void *src = (const char *)ctx->values + (size_t)(offset * ctx->elem_size);
            bool ok = false;
            if (backend == BENCH_BACKEND_RAW_VULKAN) {
                ok = raw_vk_upload(be->vk, be->vk_in, src, cur_bytes, &timing->upload_s);
            } else {
                ok = sulfur_bench_upload(be->sc, be->sc_in, src, cur_bytes, &timing->upload_s);
            }
            if (!ok) {
                snprintf(err, err_size, "upload failed");
                return false;
            }

            uint32_t acc_wg = (cur - 1U) / 256U + 1U;
            if (acc_wg > BENCH_HIST_MAX_WG) {
                acc_wg = BENCH_HIST_MAX_WG;
            }
            const hist_push push_zero = {
                0U, ctx->bins, zero_wg, 1U, ctx->flags, 0U,
                ctx->min_lo, ctx->min_hi, ctx->max_lo, ctx->max_hi,
                ctx->scale_lo, ctx->scale_hi,
            };
            const hist_push push_acc = {
                cur, ctx->bins, acc_wg, 2U, ctx->flags, 0U,
                ctx->min_lo, ctx->min_hi, ctx->max_lo, ctx->max_hi,
                ctx->scale_lo, ctx->scale_hi,
            };

            if (backend == BENCH_BACKEND_RAW_VULKAN) {
                raw_vk_buffer *bufs[2] = {be->vk_in, be->vk_out};
                raw_vk_dispatch_step steps[2];
                uint32_t nsteps = 0U;
                if (offset == 0U) {
                    steps[nsteps++] = (raw_vk_dispatch_step){
                        be->vk_pipe, bufs, 2U, &push_zero, sizeof(push_zero), {zero_wg, 1U, 1U},
                    };
                }
                steps[nsteps++] = (raw_vk_dispatch_step){
                    be->vk_pipe, bufs, 2U, &push_acc, sizeof(push_acc), {acc_wg, 1U, 1U},
                };
                if (!raw_vk_execute_steps(be->vk, steps, nsteps, &timing->compute_host_s,
                                          &timing->compute_device_s)) {
                    snprintf(err, err_size, "dispatch failed");
                    return false;
                }
                timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            } else {
                sulfur_buffer *bufs[2] = {be->sc_in, be->sc_out};
                const uint64_t sizes[2] = {cur_bytes, ctx->bins_bytes};
                sulfur_bench_step steps[2];
                uint32_t nsteps = 0U;
                if (offset == 0U) {
                    steps[nsteps++] = (sulfur_bench_step){
                        &be->sc_pipe, bufs, sizes, 2U, &push_zero, sizeof(push_zero),
                        {zero_wg, 1U, 1U},
                    };
                }
                steps[nsteps++] = (sulfur_bench_step){
                    &be->sc_pipe, bufs, sizes, 2U, &push_acc, sizeof(push_acc),
                    {acc_wg, 1U, 1U},
                };
                if (!sulfur_bench_execute_steps(steps, nsteps, &timing->compute_host_s,
                                                &timing->compute_device_s,
                                                &timing->has_device_time)) {
                    snprintf(err, err_size, "dispatch failed");
                    return false;
                }
            }
            offset += cur;
        }

        const bool rb_ok = (backend == BENCH_BACKEND_RAW_VULKAN)
            ? raw_vk_readback(be->vk, be->vk_out, be->raw_bins, ctx->bins_bytes, &timing->readback_s)
            : sulfur_bench_readback(be->sc, be->sc_out, be->raw_bins, ctx->bins_bytes,
                                    &timing->readback_s);
        if (!rb_ok) {
            snprintf(err, err_size, "readback failed");
            return false;
        }
        for (uint32_t b = 0U; b < ctx->bins; ++b) {
            const uint64_t lo = (uint64_t)be->raw_bins[(size_t)b * 2U];
            const uint64_t hi = (uint64_t)be->raw_bins[(size_t)b * 2U + 1U];
            be->bins[b] = lo | (hi << 32U);
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        sulfur_status st = SULFUR_STATUS_INVALID_ARGUMENT;
        if (ctx->type == SULFUR_MATH_I32) {
            st = sulfur_histogram_i32(be->math_ctx, (const int32_t *)ctx->values, ctx->count,
                                      ctx->min_i32, ctx->max_i32, ctx->bins, be->bins);
        } else if (ctx->type == SULFUR_MATH_U32) {
            st = sulfur_histogram_u32(be->math_ctx, (const uint32_t *)ctx->values, ctx->count,
                                      ctx->min_u32, ctx->max_u32, ctx->bins, be->bins);
        } else if (ctx->type == SULFUR_MATH_I64) {
            st = sulfur_histogram_i64(be->math_ctx, (const int64_t *)ctx->values, ctx->count,
                                      ctx->min_i64, ctx->max_i64, ctx->bins, be->bins);
        } else if (ctx->type == SULFUR_MATH_U64) {
            st = sulfur_histogram_u64(be->math_ctx, (const uint64_t *)ctx->values, ctx->count,
                                      ctx->min_u64, ctx->max_u64, ctx->bins, be->bins);
        } else if (ctx->type == SULFUR_MATH_F32) {
            st = sulfur_histogram_f32(be->math_ctx, (const float *)ctx->values, ctx->count,
                                      ctx->min_f32, ctx->max_f32, ctx->bins, be->bins);
        } else {
            st = sulfur_histogram_f64(be->math_ctx, (const double *)ctx->values, ctx->count,
                                      ctx->min_f64, ctx->max_f64, ctx->bins, be->bins);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_histogram: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void hist_ensure_ref(hist_ctx *ctx)
{
    if (ctx->has_ref) {
        return;
    }
    ctx->ref_bins = calloc(ctx->bins, sizeof(uint64_t));
    if (ctx->ref_bins == NULL) {
        return;
    }
    bench_thread_pool *pool = bench_pool_create(ctx->cfg.threads);
    if (pool != NULL) {
        const uint32_t nw = bench_pool_size(pool);
        uint64_t *tb = calloc((size_t)nw * (size_t)ctx->bins, sizeof(uint64_t));
        if (tb != NULL) {
            hist_mt_arg arg = {.ctx = ctx, .thread_bins = tb};
            bench_pool_parallel_for(pool, ctx->count, hist_native_slice, &arg);
            for (uint32_t w = 0U; w < nw; ++w) {
                const uint64_t *wb = tb + (size_t)w * (size_t)ctx->bins;
                for (uint32_t b = 0U; b < ctx->bins; ++b) {
                    ctx->ref_bins[b] += wb[b];
                }
            }
            ctx->has_ref = true;
            free(tb);
        }
        bench_pool_destroy(pool);
    }
    if (!ctx->has_ref) {
        hist_mt_arg arg = {.ctx = ctx, .thread_bins = ctx->ref_bins};
        hist_native_slice(&arg, 0U, ctx->count, 0U);
        ctx->has_ref = true;
    }
}

static void hist_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                        bench_verify_info *out)
{
    (void)backend;
    hist_ctx *ctx = raw_ctx;
    const hist_be *be = raw_be;
    hist_ensure_ref(ctx);

    uint64_t total = 0U;
    uint64_t ref_total = 0U;
    uint32_t bad_bins = 0U;
    uint64_t max_diff = 0U;
    for (uint32_t b = 0U; b < ctx->bins; ++b) {
        total += be->bins[b];
        if (ctx->has_ref) {
            ref_total += ctx->ref_bins[b];
            const uint64_t diff = be->bins[b] >= ctx->ref_bins[b]
                ? (be->bins[b] - ctx->ref_bins[b])
                : (ctx->ref_bins[b] - be->bins[b]);
            if (diff != 0U) {
                ++bad_bins;
                if (diff > max_diff) {
                    max_diff = diff;
                }
            }
        }
    }
    const bool ok = ctx->has_ref && bad_bins == 0U && total == ref_total && total <= ctx->count;
    out->passed = ok;
    out->max_abs_err = (double)max_diff;
    out->max_rel_err = ref_total > 0U ? (double)max_diff / (double)ref_total : 0.0;
    snprintf(out->summary, sizeof(out->summary),
             "counted=%llu/%llu bins=%u bad_bins=%u max_diff=%llu",
             (unsigned long long)total, (unsigned long long)ctx->count,
             ctx->bins, bad_bins, (unsigned long long)max_diff);
}

static void hist_destroy(void *raw_ctx)
{
    hist_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->values);
    free(ctx->ref_bins);
    free(ctx);
}

const bench_descriptor *bench_histogram_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "histogram",
        .title = "Multi-Type Histogram Generation",
        .discipline = "Statistics",
        .size_summary = "small=1M, medium=16M, large=128M, extreme=512M elements (bins=256)",
        .prepare = hist_prepare,
        .init_backend = hist_init_backend,
        .run_once = hist_run_once,
        .verify = hist_verify,
        .cleanup_backend = hist_cleanup_backend,
        .destroy = hist_destroy,
    };
    return &desc;
}
