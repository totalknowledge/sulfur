#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <sulfur/math/compaction.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/sorting/compaction_i32.inc"
#include "benchmarks/sorting/compaction_u32.inc"
#include "benchmarks/sorting/compaction_i64.inc"
#include "benchmarks/sorting/compaction_u64.inc"
#include "benchmarks/sorting/compaction_f32.inc"
#include "benchmarks/sorting/compaction_f64.inc"

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define BENCH_COMPACT_LITTLE_ENDIAN 1
#else
#define BENCH_COMPACT_LITTLE_ENDIAN 0
#endif

typedef union bench_compact_val {
    int32_t i32;
    uint32_t u32;
    int64_t i64;
    uint64_t u64;
    float f32;
    double f64;
} bench_compact_val;

typedef struct bench_compact_push_32 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    uint32_t thresh_a;
    uint32_t thresh_b;
} bench_compact_push_32;

typedef struct bench_compact_push_64 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    uint32_t thresh_a_lo;
    uint32_t thresh_a_hi;
    uint32_t thresh_b_lo;
    uint32_t thresh_b_hi;
} bench_compact_push_64;

typedef struct bench_compact_push_f64 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    double thresh_a;
    double thresh_b;
} bench_compact_push_f64;

typedef union bench_compact_push {
    bench_compact_push_32 p32;
    bench_compact_push_64 p64;
    bench_compact_push_f64 pf64;
} bench_compact_push;

static const char *compact_type_name(sulfur_math_type t)
{
    switch (t) {
        case SULFUR_MATH_I32: return "i32";
        case SULFUR_MATH_U32: return "u32";
        case SULFUR_MATH_I64: return "i64";
        case SULFUR_MATH_U64: return "u64";
        case SULFUR_MATH_F32: return "f32";
        case SULFUR_MATH_F64: return "f64";
        default: return "unknown";
    }
}

static uint64_t compact_type_size(sulfur_math_type t)
{
    switch (t) {
        case SULFUR_MATH_I32:
        case SULFUR_MATH_U32:
        case SULFUR_MATH_F32:
            return 4U;
        case SULFUR_MATH_I64:
        case SULFUR_MATH_U64:
        case SULFUR_MATH_F64:
            return 8U;
        default:
            return 0U;
    }
}

typedef struct compaction_ctx {
    bench_config cfg;
    uint64_t count;
    sulfur_math_type type;
    uint32_t density;
    sulfur_compact_op op;
    bench_compact_val thresh_a;
    bench_compact_val thresh_b;
    uint64_t elem_size;
    uint64_t data_bytes;
    void *input;
    void *ref_output;
    uint64_t ref_count;
} compaction_ctx;

typedef struct compaction_be {
    void *output;
    void *gpu_pack;
    uint64_t out_count;
    uint64_t *chunk_counts;
    uint64_t *chunk_offsets;
    uint32_t chunk_cap;
    uint64_t blocks;
    uint64_t g0;
    uint64_t g1;
    uint64_t flags_bytes;
    uint64_t offsets_bytes;
    uint64_t sums0_bytes;
    uint64_t sums1_bytes;
    uint32_t wg_blocks[3];
    uint32_t wg_g0[3];
    uint32_t wg_g1[3];
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_bufs[7];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_bufs[7];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} compaction_be;

static bool bench_dispatch_2d(uint64_t groups, uint32_t max_x, uint32_t max_y, uint32_t out[3])
{
    if (groups == 0U || max_x == 0U || max_y == 0U) {
        return false;
    }
    const uint64_t gx = groups > max_x ? max_x : groups;
    const uint64_t gy = (groups - 1U) / gx + 1U;
    if (gy > max_y) {
        return false;
    }
    out[0] = (uint32_t)gx;
    out[1] = (uint32_t)gy;
    out[2] = 1U;
    return true;
}

static void fill_bench_push(const compaction_ctx *ctx, uint32_t count, uint32_t blocks,
                            uint32_t mode, uint32_t out_cap,
                            bench_compact_push *out, uint32_t *size_out)
{
    memset(out, 0, sizeof(*out));
    if (ctx->type == SULFUR_MATH_I32 || ctx->type == SULFUR_MATH_U32 ||
        ctx->type == SULFUR_MATH_F32) {
        out->p32.count = count;
        out->p32.blocks = blocks;
        out->p32.mode = mode;
        out->p32.op = (uint32_t)ctx->op;
        out->p32.out_capacity = out_cap;
        if (ctx->type == SULFUR_MATH_I32) {
            memcpy(&out->p32.thresh_a, &ctx->thresh_a.i32, 4U);
            memcpy(&out->p32.thresh_b, &ctx->thresh_b.i32, 4U);
        } else if (ctx->type == SULFUR_MATH_U32) {
            out->p32.thresh_a = ctx->thresh_a.u32;
            out->p32.thresh_b = ctx->thresh_b.u32;
        } else {
            memcpy(&out->p32.thresh_a, &ctx->thresh_a.f32, 4U);
            memcpy(&out->p32.thresh_b, &ctx->thresh_b.f32, 4U);
        }
        *size_out = (uint32_t)sizeof(bench_compact_push_32);
    } else if (ctx->type == SULFUR_MATH_F64) {
        out->pf64.count = count;
        out->pf64.blocks = blocks;
        out->pf64.mode = mode;
        out->pf64.op = (uint32_t)ctx->op;
        out->pf64.out_capacity = out_cap;
        out->pf64.thresh_a = ctx->thresh_a.f64;
        out->pf64.thresh_b = ctx->thresh_b.f64;
        *size_out = (uint32_t)sizeof(bench_compact_push_f64);
    } else {
        uint64_t a_bits = 0U;
        uint64_t b_bits = 0U;
        if (ctx->type == SULFUR_MATH_I64) {
            memcpy(&a_bits, &ctx->thresh_a.i64, 8U);
            memcpy(&b_bits, &ctx->thresh_b.i64, 8U);
        } else {
            a_bits = ctx->thresh_a.u64;
            b_bits = ctx->thresh_b.u64;
        }
        out->p64.count = count;
        out->p64.blocks = blocks;
        out->p64.mode = mode;
        out->p64.op = (uint32_t)ctx->op;
        out->p64.out_capacity = out_cap;
        out->p64.thresh_a_lo = (uint32_t)a_bits;
        out->p64.thresh_a_hi = (uint32_t)(a_bits >> 32U);
        out->p64.thresh_b_lo = (uint32_t)b_bits;
        out->p64.thresh_b_hi = (uint32_t)(b_bits >> 32U);
        *size_out = (uint32_t)sizeof(bench_compact_push_64);
    }
}

static uint64_t compact_range_count(const compaction_ctx *ctx, uint64_t begin, uint64_t end)
{
    uint64_t n = 0U;
    switch (ctx->type) {
        case SULFUR_MATH_I32: {
            const int32_t *a = ctx->input;
            const int32_t t = ctx->thresh_a.i32;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *a = ctx->input;
            const uint32_t t = ctx->thresh_a.u32;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *a = ctx->input;
            const int64_t t = ctx->thresh_a.i64;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *a = ctx->input;
            const uint64_t t = ctx->thresh_a.u64;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        case SULFUR_MATH_F32: {
            const float *a = ctx->input;
            const float t = ctx->thresh_a.f32;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        case SULFUR_MATH_F64: {
            const double *a = ctx->input;
            const double t = ctx->thresh_a.f64;
            for (uint64_t i = begin; i < end; ++i) {
                n += (uint64_t)(a[i] < t);
            }
            break;
        }
        default:
            break;
    }
    return n;
}

static uint64_t compact_range_scatter(const compaction_ctx *ctx, uint64_t begin, uint64_t end,
                                      void *dst, uint64_t dst_offset)
{
    uint64_t pos = dst_offset;
    switch (ctx->type) {
        case SULFUR_MATH_I32: {
            const int32_t *a = ctx->input;
            int32_t *o = dst;
            const int32_t t = ctx->thresh_a.i32;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *a = ctx->input;
            uint32_t *o = dst;
            const uint32_t t = ctx->thresh_a.u32;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *a = ctx->input;
            int64_t *o = dst;
            const int64_t t = ctx->thresh_a.i64;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *a = ctx->input;
            uint64_t *o = dst;
            const uint64_t t = ctx->thresh_a.u64;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        case SULFUR_MATH_F32: {
            const float *a = ctx->input;
            float *o = dst;
            const float t = ctx->thresh_a.f32;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        case SULFUR_MATH_F64: {
            const double *a = ctx->input;
            double *o = dst;
            const double t = ctx->thresh_a.f64;
            for (uint64_t i = begin; i < end; ++i) {
                if (a[i] < t) {
                    o[pos++] = a[i];
                }
            }
            break;
        }
        default:
            break;
    }
    return pos - dst_offset;
}

typedef struct compact_mt_arg {
    const compaction_ctx *ctx;
    compaction_be *be;
    uint32_t chunks;
} compact_mt_arg;

static void compact_mt_count_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const compact_mt_arg *arg = raw;
    const uint64_t count = arg->ctx->count;
    const uint32_t chunks = arg->chunks;
    const uint64_t base = count / chunks;
    const uint64_t rem = count % chunks;
    for (uint64_t c = begin; c < end; ++c) {
        const uint64_t lo = c * base + (c < rem ? c : rem);
        const uint64_t hi = lo + base + (c < rem ? 1U : 0U);
        arg->be->chunk_counts[c] = compact_range_count(arg->ctx, lo, hi);
    }
}

static void compact_mt_scatter_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const compact_mt_arg *arg = raw;
    const uint64_t count = arg->ctx->count;
    const uint32_t chunks = arg->chunks;
    const uint64_t base = count / chunks;
    const uint64_t rem = count % chunks;
    for (uint64_t c = begin; c < end; ++c) {
        const uint64_t lo = c * base + (c < rem ? c : rem);
        const uint64_t hi = lo + base + (c < rem ? 1U : 0U);
        (void)compact_range_scatter(arg->ctx, lo, hi, arg->be->output, arg->be->chunk_offsets[c]);
    }
}

static bool compaction_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                               char *err, size_t err_size)
{
    static const uint64_t presets[4] = {100000ULL, 1000000ULL, 16000000ULL, 128000000ULL};
    const uint64_t count = cfg->sort_elements != 0U ? cfg->sort_elements : presets[cfg->size];
    const sulfur_math_type dtype = cfg->data_type_explicit
        ? cfg->data_type
        : (cfg->precision == BENCH_PREC_FP64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32);
    uint32_t density = cfg->compact_density_explicit
        ? cfg->compact_density
        : (cfg->compact_density != 0U ? cfg->compact_density : 50U);
    if (density > 100U) {
        density = 100U;
    }

    const uint64_t esz = compact_type_size(dtype);
    uint64_t bytes = 0U;
    if (count == 0U || esz == 0U || !bench_mul_u64(count, esz, &bytes) || bytes > SIZE_MAX) {
        snprintf(err, err_size, "compaction element count overflow");
        return false;
    }

    compaction_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->count = count;
    ctx->type = dtype;
    ctx->density = density;
    ctx->op = SULFUR_COMPACT_LT;
    ctx->elem_size = esz;
    ctx->data_bytes = bytes;
    ctx->input = malloc((size_t)bytes);
    if (ctx->input == NULL) {
        free(ctx);
        snprintf(err, err_size, "input allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0xC049AC70ULL;
    switch (dtype) {
        case SULFUR_MATH_I32: {
            int32_t *a = ctx->input;
            for (uint64_t i = 0U; i < count; ++i) {
                a[i] = (int32_t)(bench_splitmix64(&rng) % 100000ULL) - 50000;
            }
            ctx->thresh_a.i32 = (int32_t)density * 1000 - 50000;
            break;
        }
        case SULFUR_MATH_U32: {
            uint32_t *a = ctx->input;
            for (uint64_t i = 0U; i < count; ++i) {
                a[i] = (uint32_t)(bench_splitmix64(&rng) % 100000ULL);
            }
            ctx->thresh_a.u32 = density * 1000U;
            break;
        }
        case SULFUR_MATH_I64: {
            int64_t *a = ctx->input;
            for (uint64_t i = 0U; i < count; ++i) {
                const int64_t v = (int64_t)(bench_splitmix64(&rng) % 100000ULL) - 50000LL;
                a[i] = v * 1000000LL;
            }
            ctx->thresh_a.i64 = ((int64_t)density * 1000LL - 50000LL) * 1000000LL;
            break;
        }
        case SULFUR_MATH_U64: {
            uint64_t *a = ctx->input;
            const uint64_t hi_bias = 1ULL << 33U;
            for (uint64_t i = 0U; i < count; ++i) {
                a[i] = (bench_splitmix64(&rng) % 100000ULL) * 1000000ULL + hi_bias;
            }
            ctx->thresh_a.u64 = (uint64_t)density * 1000ULL * 1000000ULL + hi_bias;
            break;
        }
        case SULFUR_MATH_F32: {
            float *a = ctx->input;
            for (uint64_t i = 0U; i < count; ++i) {
                a[i] = (float)((int32_t)(bench_splitmix64(&rng) % 100000ULL) - 50000);
            }
            ctx->thresh_a.f32 = (float)((int32_t)density * 1000 - 50000);
            break;
        }
        case SULFUR_MATH_F64: {
            double *a = ctx->input;
            for (uint64_t i = 0U; i < count; ++i) {
                a[i] = (double)((int64_t)(bench_splitmix64(&rng) % 100000ULL) - 50000LL);
            }
            ctx->thresh_a.f64 = (double)((int64_t)density * 1000LL - 50000LL);
            break;
        }
        default:
            break;
    }

    ctx->ref_count = compact_range_count(ctx, 0U, count);
    if (ctx->ref_count > 0U) {
        ctx->ref_output = malloc((size_t)(ctx->ref_count * esz));
        if (ctx->ref_output == NULL) {
            free(ctx->input);
            free(ctx);
            snprintf(err, err_size, "reference output allocation failed");
            return false;
        }
        (void)compact_range_scatter(ctx, 0U, count, ctx->ref_output, 0U);
    }

    const uint64_t out_bytes = ctx->ref_count * esz;
    snprintf(info->description, sizeof(info->description),
             "%llu %s elements (density=%u%%, selected=%llu)",
             (unsigned long long)count, compact_type_name(dtype),
             density, (unsigned long long)ctx->ref_count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", compact_type_name(dtype));
    info->primary_work = (double)count * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GElem/s");
    info->secondary_work = (double)(bytes + out_bytes) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = bytes;
    info->output_host_bytes = out_bytes;
    *bench_ctx = ctx;
    return true;
}

static void compaction_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    compaction_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->output);
    free(be->gpu_pack);
    free(be->chunk_counts);
    free(be->chunk_offsets);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        for (size_t i = 0U; i < 7U; ++i) {
            raw_vk_buffer_destroy(be->vk, be->vk_bufs[i]);
        }
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        for (size_t i = 0U; i < 7U; ++i) {
            sulfur_buffer_destroy(be->sc_bufs[i]);
        }
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool compaction_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                    bench_init_info *init_info, char *skip_reason,
                                    size_t skip_size)
{
    const compaction_ctx *ctx = raw_ctx;
    compaction_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        return false;
    }
    be->output = malloc((size_t)ctx->data_bytes);
    if (be->output == NULL) {
        compaction_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "output allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->data_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            compaction_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
        uint32_t chunks = bench_pool_size(be->pool) * 4U;
        if (chunks > ctx->count) {
            chunks = (uint32_t)ctx->count;
        }
        if (chunks == 0U) {
            chunks = 1U;
        }
        be->chunk_cap = chunks;
        be->chunk_counts = calloc(chunks, sizeof(uint64_t));
        be->chunk_offsets = calloc(chunks, sizeof(uint64_t));
        if (be->chunk_counts == NULL || be->chunk_offsets == NULL) {
            compaction_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "chunk metadata allocation failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->count > UINT32_MAX) {
            compaction_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "element count exceeds 32-bit shader indexing");
            return false;
        }
        be->blocks = (ctx->count - 1U) / 1024U + 1U;
        be->g0 = (be->blocks - 1U) / 1024U + 1U;
        be->g1 = be->g0 > 1U ? ((be->g0 - 1U) / 1024U + 1U) : 1U;
        if (be->g1 > 1024U) {
            compaction_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "compaction scan hierarchy exceeded");
            return false;
        }
        be->flags_bytes = be->blocks * 32U * sizeof(uint32_t);
        be->offsets_bytes = be->blocks * sizeof(uint32_t);
        be->sums0_bytes = be->g0 * sizeof(uint32_t);
        be->sums1_bytes = be->g1 * sizeof(uint32_t);

        const uint64_t buf_sizes[7] = {
            ctx->data_bytes,
            ctx->data_bytes,
            be->flags_bytes,
            be->offsets_bytes,
            be->sums0_bytes,
            be->sums1_bytes,
            sizeof(uint32_t),
        };
        uint64_t total_dev = 0U;
        uint64_t largest = 0U;
        for (size_t i = 0U; i < 7U; ++i) {
            total_dev += buf_sizes[i];
            if (buf_sizes[i] > largest) {
                largest = buf_sizes[i];
            }
        }

        const void *spirv = NULL;
        size_t spirv_size = 0U;
        uint32_t push_size = (uint32_t)sizeof(bench_compact_push_32);
        const bool req_fp64 = (ctx->type == SULFUR_MATH_F64);
        switch (ctx->type) {
            case SULFUR_MATH_I32:
                spirv = bench_compaction_i32_spirv;
                spirv_size = sizeof(bench_compaction_i32_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_32);
                break;
            case SULFUR_MATH_U32:
                spirv = bench_compaction_u32_spirv;
                spirv_size = sizeof(bench_compaction_u32_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_32);
                break;
            case SULFUR_MATH_I64:
                spirv = bench_compaction_i64_spirv;
                spirv_size = sizeof(bench_compaction_i64_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_64);
                break;
            case SULFUR_MATH_U64:
                spirv = bench_compaction_u64_spirv;
                spirv_size = sizeof(bench_compaction_u64_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_64);
                break;
            case SULFUR_MATH_F32:
                spirv = bench_compaction_f32_spirv;
                spirv_size = sizeof(bench_compaction_f32_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_32);
                break;
            case SULFUR_MATH_F64:
                spirv = bench_compaction_f64_spirv;
                spirv_size = sizeof(bench_compaction_f64_spirv);
                push_size = (uint32_t)sizeof(bench_compact_push_f64);
                break;
            default:
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "unsupported compaction data type");
                return false;
        }
        const uint32_t shared_mem = (uint32_t)(1024U * sizeof(uint32_t) +
                                               256U * sizeof(uint32_t) +
                                               32U * sizeof(uint32_t));

#if !BENCH_COMPACT_LITTLE_ENDIAN
        if (ctx->type == SULFUR_MATH_I64 || ctx->type == SULFUR_MATH_U64) {
            be->gpu_pack = malloc((size_t)ctx->data_bytes);
            if (be->gpu_pack == NULL) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "64-bit staging allocation failed");
                return false;
            }
            init_info->host_bytes += ctx->data_bytes;
        }
#endif

        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, req_fp64, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (largest > vinfo.max_storage_range ||
                !bench_dispatch_2d(be->blocks, vinfo.max_workgroups[0], vinfo.max_workgroups[1],
                                   be->wg_blocks) ||
                !bench_dispatch_2d(be->g0, vinfo.max_workgroups[0], vinfo.max_workgroups[1],
                                   be->wg_g0) ||
                !bench_dispatch_2d(be->g1, vinfo.max_workgroups[0], vinfo.max_workgroups[1],
                                   be->wg_g1)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer or dispatch exceeds Vulkan limits");
                return false;
            }
            for (size_t i = 0U; i < 7U; ++i) {
                if (!raw_vk_buffer_create(be->vk, buf_sizes[i], true, &be->vk_bufs[i])) {
                    compaction_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "raw Vulkan buffer creation failed");
                    return false;
                }
            }
            if (!raw_vk_pipeline_create(be->vk, spirv, spirv_size, 5U, push_size, &be->vk_pipe)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan pipeline creation failed");
                return false;
            }
        } else {
            sulfur_device_information sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, req_fp64, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (largest > sinfo.limits.max_storage_buffer_range ||
                shared_mem > sinfo.limits.max_shared_memory_size ||
                !bench_dispatch_2d(be->blocks, sinfo.limits.max_workgroup_count[0],
                                   sinfo.limits.max_workgroup_count[1], be->wg_blocks) ||
                !bench_dispatch_2d(be->g0, sinfo.limits.max_workgroup_count[0],
                                   sinfo.limits.max_workgroup_count[1], be->wg_g0) ||
                !bench_dispatch_2d(be->g1, sinfo.limits.max_workgroup_count[0],
                                   sinfo.limits.max_workgroup_count[1], be->wg_g1)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer, dispatch or shared memory exceeds limits");
                return false;
            }
            const sulfur_compute_binding_description descs[5] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            for (size_t i = 0U; i < 7U; ++i) {
                if (!sulfur_bench_buffer_create(be->sc, buf_sizes[i], &be->sc_bufs[i])) {
                    compaction_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "Sulfur compute buffer creation failed");
                    return false;
                }
            }
            if (!sulfur_bench_pipeline_create(be->sc, spirv, spirv_size, descs, 5U, push_size,
                                              local, shared_mem, req_fp64, &be->sc_pipe)) {
                compaction_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur compute pipeline creation failed");
                return false;
            }
        }
        init_info->device_bytes = total_dev;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            compaction_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

typedef struct vk_compact_batch {
    raw_vk_dispatch_step steps[8];
    raw_vk_buffer *bufs[8][5];
    bench_compact_push pushes[8];
    uint32_t count;
} vk_compact_batch;

static void add_vk_compact_step(vk_compact_batch *batch, const compaction_ctx *ctx,
                                compaction_be *be, uint32_t count, uint32_t blocks, uint32_t mode,
                                raw_vk_buffer *b3, raw_vk_buffer *b4, const uint32_t wg[3])
{
    const uint32_t idx = batch->count++;
    uint32_t push_size = 0U;
    fill_bench_push(ctx, count, blocks, mode, (uint32_t)ctx->count, &batch->pushes[idx], &push_size);
    batch->bufs[idx][0] = be->vk_bufs[0];
    batch->bufs[idx][1] = be->vk_bufs[1];
    batch->bufs[idx][2] = be->vk_bufs[2];
    batch->bufs[idx][3] = b3;
    batch->bufs[idx][4] = b4;
    batch->steps[idx] = (raw_vk_dispatch_step){
        .pipeline = be->vk_pipe,
        .buffers = batch->bufs[idx],
        .buffer_count = 5U,
        .push_constants = &batch->pushes[idx],
        .push_constant_size = push_size,
        .workgroups = {wg[0], wg[1], wg[2]},
    };
}

typedef struct sc_compact_batch {
    sulfur_bench_step steps[8];
    sulfur_buffer *bufs[8][5];
    uint64_t sizes[8][5];
    bench_compact_push pushes[8];
    uint32_t count;
} sc_compact_batch;

static void add_sc_compact_step(sc_compact_batch *batch, const compaction_ctx *ctx,
                                compaction_be *be, uint32_t count, uint32_t blocks, uint32_t mode,
                                sulfur_buffer *b3, uint64_t s3, sulfur_buffer *b4, uint64_t s4,
                                const uint32_t wg[3])
{
    const uint32_t idx = batch->count++;
    uint32_t push_size = 0U;
    fill_bench_push(ctx, count, blocks, mode, (uint32_t)ctx->count, &batch->pushes[idx], &push_size);
    batch->bufs[idx][0] = be->sc_bufs[0];
    batch->bufs[idx][1] = be->sc_bufs[1];
    batch->bufs[idx][2] = be->sc_bufs[2];
    batch->bufs[idx][3] = b3;
    batch->bufs[idx][4] = b4;
    batch->sizes[idx][0] = ctx->data_bytes;
    batch->sizes[idx][1] = ctx->data_bytes;
    batch->sizes[idx][2] = be->flags_bytes;
    batch->sizes[idx][3] = s3;
    batch->sizes[idx][4] = s4;
    batch->steps[idx] = (sulfur_bench_step){
        .pipe = &be->sc_pipe,
        .buffers = batch->bufs[idx],
        .sizes = batch->sizes[idx],
        .buffer_count = 5U,
        .push_constants = &batch->pushes[idx],
        .push_constant_size = push_size,
        .workgroups = {wg[0], wg[1], wg[2]},
    };
}

static bool compaction_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                                bench_run_timing *timing, char *err, size_t err_size)
{
    const compaction_ctx *ctx = raw_ctx;
    compaction_be *be = raw_be;
    be->out_count = 0U;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        be->out_count = compact_range_scatter(ctx, 0U, ctx->count, be->output, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        compact_mt_arg arg = {ctx, be, be->chunk_cap};
        bench_pool_parallel_for(be->pool, be->chunk_cap, compact_mt_count_worker, &arg);
        uint64_t sum = 0U;
        for (uint32_t c = 0U; c < be->chunk_cap; ++c) {
            be->chunk_offsets[c] = sum;
            sum += be->chunk_counts[c];
        }
        be->out_count = sum;
        if (sum > 0U) {
            bench_pool_parallel_for(be->pool, be->chunk_cap, compact_mt_scatter_worker, &arg);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const void *upload_ptr = ctx->input;
        void *read_ptr = be->output;
#if !BENCH_COMPACT_LITTLE_ENDIAN
        if (be->gpu_pack != NULL) {
            const uint64_t *src64 = ctx->input;
            uint32_t *dst32 = be->gpu_pack;
            for (uint64_t i = 0U; i < ctx->count; ++i) {
                dst32[i * 2U + 0U] = (uint32_t)src64[i];
                dst32[i * 2U + 1U] = (uint32_t)(src64[i] >> 32U);
            }
            upload_ptr = be->gpu_pack;
            read_ptr = be->gpu_pack;
        }
#endif
        const uint32_t wg_one[3] = {1U, 1U, 1U};
        const uint32_t n = (uint32_t)ctx->count;
        const uint32_t nb = (uint32_t)be->blocks;
        const uint32_t g0 = (uint32_t)be->g0;
        const uint32_t g1 = (uint32_t)be->g1;
        uint32_t selected_u32 = 0U;

        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            if (!raw_vk_upload(be->vk, be->vk_bufs[0], upload_ptr, ctx->data_bytes,
                               &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            vk_compact_batch batch = {.count = 0U};
            add_vk_compact_step(&batch, ctx, be, n, nb, 0U,
                                be->vk_bufs[3], be->vk_bufs[6], be->wg_blocks);
            if (g0 == 1U) {
                add_vk_compact_step(&batch, ctx, be, nb, 1U, 1U,
                                    be->vk_bufs[3], be->vk_bufs[6], wg_one);
            } else if (g1 == 1U) {
                add_vk_compact_step(&batch, ctx, be, nb, g0, 1U,
                                    be->vk_bufs[3], be->vk_bufs[4], be->wg_g0);
                add_vk_compact_step(&batch, ctx, be, g0, 1U, 1U,
                                    be->vk_bufs[4], be->vk_bufs[6], wg_one);
                add_vk_compact_step(&batch, ctx, be, nb, g0, 2U,
                                    be->vk_bufs[3], be->vk_bufs[4], be->wg_g0);
            } else {
                add_vk_compact_step(&batch, ctx, be, nb, g0, 1U,
                                    be->vk_bufs[3], be->vk_bufs[4], be->wg_g0);
                add_vk_compact_step(&batch, ctx, be, g0, g1, 1U,
                                    be->vk_bufs[4], be->vk_bufs[5], be->wg_g1);
                add_vk_compact_step(&batch, ctx, be, g1, 1U, 1U,
                                    be->vk_bufs[5], be->vk_bufs[6], wg_one);
                add_vk_compact_step(&batch, ctx, be, g0, g1, 2U,
                                    be->vk_bufs[4], be->vk_bufs[5], be->wg_g1);
                add_vk_compact_step(&batch, ctx, be, nb, g0, 2U,
                                    be->vk_bufs[3], be->vk_bufs[4], be->wg_g0);
            }
            add_vk_compact_step(&batch, ctx, be, n, nb, 3U,
                                be->vk_bufs[3], be->vk_bufs[6], be->wg_blocks);
            if (!raw_vk_execute_steps(be->vk, batch.steps, batch.count,
                                      &timing->compute_host_s, &timing->compute_device_s)) {
                snprintf(err, err_size, "raw Vulkan compaction dispatch failed");
                return false;
            }
            timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            if (!raw_vk_readback(be->vk, be->vk_bufs[6], &selected_u32, sizeof(selected_u32),
                                 &timing->readback_s)) {
                snprintf(err, err_size, "count readback failed");
                return false;
            }
            if (selected_u32 > 0U &&
                !raw_vk_readback(be->vk, be->vk_bufs[1], read_ptr,
                                 (uint64_t)selected_u32 * ctx->elem_size, &timing->readback_s)) {
                snprintf(err, err_size, "output readback failed");
                return false;
            }
        } else {
            if (!sulfur_bench_upload(be->sc, be->sc_bufs[0], upload_ptr, ctx->data_bytes,
                                     &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            sc_compact_batch batch = {.count = 0U};
            add_sc_compact_step(&batch, ctx, be, n, nb, 0U,
                                be->sc_bufs[3], be->offsets_bytes,
                                be->sc_bufs[6], sizeof(uint32_t), be->wg_blocks);
            if (g0 == 1U) {
                add_sc_compact_step(&batch, ctx, be, nb, 1U, 1U,
                                    be->sc_bufs[3], be->offsets_bytes,
                                    be->sc_bufs[6], sizeof(uint32_t), wg_one);
            } else if (g1 == 1U) {
                add_sc_compact_step(&batch, ctx, be, nb, g0, 1U,
                                    be->sc_bufs[3], be->offsets_bytes,
                                    be->sc_bufs[4], be->sums0_bytes, be->wg_g0);
                add_sc_compact_step(&batch, ctx, be, g0, 1U, 1U,
                                    be->sc_bufs[4], be->sums0_bytes,
                                    be->sc_bufs[6], sizeof(uint32_t), wg_one);
                add_sc_compact_step(&batch, ctx, be, nb, g0, 2U,
                                    be->sc_bufs[3], be->offsets_bytes,
                                    be->sc_bufs[4], be->sums0_bytes, be->wg_g0);
            } else {
                add_sc_compact_step(&batch, ctx, be, nb, g0, 1U,
                                    be->sc_bufs[3], be->offsets_bytes,
                                    be->sc_bufs[4], be->sums0_bytes, be->wg_g0);
                add_sc_compact_step(&batch, ctx, be, g0, g1, 1U,
                                    be->sc_bufs[4], be->sums0_bytes,
                                    be->sc_bufs[5], be->sums1_bytes, be->wg_g1);
                add_sc_compact_step(&batch, ctx, be, g1, 1U, 1U,
                                    be->sc_bufs[5], be->sums1_bytes,
                                    be->sc_bufs[6], sizeof(uint32_t), wg_one);
                add_sc_compact_step(&batch, ctx, be, g0, g1, 2U,
                                    be->sc_bufs[4], be->sums0_bytes,
                                    be->sc_bufs[5], be->sums1_bytes, be->wg_g1);
                add_sc_compact_step(&batch, ctx, be, nb, g0, 2U,
                                    be->sc_bufs[3], be->offsets_bytes,
                                    be->sc_bufs[4], be->sums0_bytes, be->wg_g0);
            }
            add_sc_compact_step(&batch, ctx, be, n, nb, 3U,
                                be->sc_bufs[3], be->offsets_bytes,
                                be->sc_bufs[6], sizeof(uint32_t), be->wg_blocks);
            if (!sulfur_bench_execute_steps(batch.steps, batch.count,
                                            &timing->compute_host_s, &timing->compute_device_s,
                                            &timing->has_device_time)) {
                snprintf(err, err_size, "Sulfur compute compaction dispatch failed");
                return false;
            }
            if (!sulfur_bench_readback(be->sc, be->sc_bufs[6], &selected_u32,
                                       sizeof(selected_u32), &timing->readback_s)) {
                snprintf(err, err_size, "count readback failed");
                return false;
            }
            if (selected_u32 > 0U &&
                !sulfur_bench_readback(be->sc, be->sc_bufs[1], read_ptr,
                                       (uint64_t)selected_u32 * ctx->elem_size,
                                       &timing->readback_s)) {
                snprintf(err, err_size, "output readback failed");
                return false;
            }
        }
        be->out_count = (uint64_t)selected_u32;
#if !BENCH_COMPACT_LITTLE_ENDIAN
        if (be->gpu_pack != NULL && selected_u32 > 0U) {
            const uint32_t *src32 = be->gpu_pack;
            uint64_t *dst64 = be->output;
            for (uint64_t i = 0U; i < be->out_count; ++i) {
                dst64[i] = ((uint64_t)src32[i * 2U + 1U] << 32U) | src32[i * 2U + 0U];
            }
        }
#endif
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        sulfur_status st = SULFUR_STATUS_INVALID_ARGUMENT;
        switch (ctx->type) {
            case SULFUR_MATH_I32:
                st = sulfur_compact_i32(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.i32, ctx->thresh_b.i32,
                                        be->output, ctx->count, &be->out_count);
                break;
            case SULFUR_MATH_U32:
                st = sulfur_compact_u32(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.u32, ctx->thresh_b.u32,
                                        be->output, ctx->count, &be->out_count);
                break;
            case SULFUR_MATH_I64:
                st = sulfur_compact_i64(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.i64, ctx->thresh_b.i64,
                                        be->output, ctx->count, &be->out_count);
                break;
            case SULFUR_MATH_U64:
                st = sulfur_compact_u64(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.u64, ctx->thresh_b.u64,
                                        be->output, ctx->count, &be->out_count);
                break;
            case SULFUR_MATH_F32:
                st = sulfur_compact_f32(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.f32, ctx->thresh_b.f32,
                                        be->output, ctx->count, &be->out_count);
                break;
            case SULFUR_MATH_F64:
                st = sulfur_compact_f64(be->math_ctx, ctx->input, ctx->count, ctx->op,
                                        ctx->thresh_a.f64, ctx->thresh_b.f64,
                                        be->output, ctx->count, &be->out_count);
                break;
            default:
                break;
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_compact: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void compaction_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                              bench_verify_info *out)
{
    (void)backend;
    const compaction_ctx *ctx = raw_ctx;
    const compaction_be *be = raw_be;
    if (be->out_count != ctx->ref_count) {
        out->passed = false;
        snprintf(out->summary, sizeof(out->summary),
                 "count mismatch: got %llu expected %llu",
                 (unsigned long long)be->out_count, (unsigned long long)ctx->ref_count);
        return;
    }
    if (ctx->ref_count > 0U &&
        memcmp(be->output, ctx->ref_output, (size_t)(ctx->ref_count * ctx->elem_size)) != 0) {
        uint64_t bad_idx = 0U;
        const char *got = be->output;
        const char *ref = ctx->ref_output;
        for (uint64_t i = 0U; i < ctx->ref_count; ++i) {
            if (memcmp(got + (size_t)(i * ctx->elem_size),
                       ref + (size_t)(i * ctx->elem_size),
                       (size_t)ctx->elem_size) != 0) {
                bad_idx = i;
                break;
            }
        }
        out->passed = false;
        snprintf(out->summary, sizeof(out->summary),
                 "element mismatch at index %llu of %llu",
                 (unsigned long long)bad_idx, (unsigned long long)ctx->ref_count);
        return;
    }
    out->passed = true;
    snprintf(out->summary, sizeof(out->summary), "exact (%llu elements)",
             (unsigned long long)ctx->ref_count);
}

static void compaction_destroy(void *raw_ctx)
{
    compaction_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->input);
    free(ctx->ref_output);
    free(ctx);
}

const bench_descriptor *bench_compaction_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "compaction",
        .title = "Order-Preserving Parallel Stream Compaction",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=100k, medium=1M, large=16M, extreme=128M elements",
        .prepare = compaction_prepare,
        .init_backend = compaction_init_backend,
        .run_once = compaction_run_once,
        .verify = compaction_verify,
        .cleanup_backend = compaction_cleanup_backend,
        .destroy = compaction_destroy,
    };
    return &desc;
}
