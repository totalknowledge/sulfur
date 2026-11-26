#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/sorting/bitonic_sort_u32.inc"
#include "benchmarks/sorting/bitonic_sort_u64.inc"
#include "benchmarks/sorting/radix_sort_u32.inc"
#include "benchmarks/sorting/radix_sort_u64.inc"
#include "benchmarks/sorting/radix4_sort_u32.inc"
#include "benchmarks/sorting/radix4_sort_u64.inc"

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define BENCH_SORT_LITTLE_ENDIAN 1
#else
#define BENCH_SORT_LITTLE_ENDIAN 0
#endif

typedef struct bitonic_push {
    uint32_t padded_count, mode, stage_k, step_j;
} bitonic_push;

typedef struct radix_push {
    uint32_t count, shift, blocks, phase, flags, reserved;
} radix_push;

typedef struct sort_checksum {
    uint64_t xor_hash;
    uint64_t sum_hash;
} sort_checksum;

typedef struct sorting_ctx {
    bench_config cfg;
    uint64_t count;
    uint64_t padded_count;
    bench_sort_type type;
    bench_sort_dist dist;
    bench_sort_algo algo;
    uint64_t elem_size;
    uint64_t data_bytes;
    void *input;
    sort_checksum ref_hash;
} sorting_ctx;

typedef struct sorting_be {
    void *data;
    void *tmp;
    void *gpu_keys;
    bool use_radix;
    uint32_t radix_bits;
    uint64_t gpu_buf_count;
    uint64_t gpu_device_bytes;
    uint64_t gpu_host_bytes;
    uint64_t blocks;
    uint64_t hist_elems;
    uint64_t g0;
    uint64_t g1;
    uint64_t hist_bytes;
    uint64_t scan0_bytes;
    uint64_t scan1_bytes;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_bufs[8];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_bufs[8];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} sorting_be;

static uint64_t hash64(uint64_t x)
{
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

static uint32_t f32_to_u32(float v)
{
    uint32_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U);
}

static float u32_to_f32(uint32_t k)
{
    const uint32_t b = k ^ ((k & 0x80000000U) != 0U ? 0x80000000U : 0xFFFFFFFFU);
    float v = 0.0f;
    memcpy(&v, &b, sizeof(v));
    return v;
}

static uint64_t f64_to_u64(double v)
{
    uint64_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x8000000000000000ULL) != 0U ? 0xFFFFFFFFFFFFFFFFULL : 0x8000000000000000ULL);
}

static double u64_to_f64(uint64_t k)
{
    const uint64_t b = k ^ ((k & 0x8000000000000000ULL) != 0U ? 0x8000000000000000ULL : 0xFFFFFFFFFFFFFFFFULL);
    double v = 0.0;
    memcpy(&v, &b, sizeof(v));
    return v;
}

static sort_checksum compute_checksum(const void *data, uint64_t count, bench_sort_type type)
{
    uint64_t xr = 0U, sm = 0U;
    for (uint64_t i = 0U; i < count; ++i) {
        uint64_t bits = 0U;
        if (type == BENCH_SORT_U32 || type == BENCH_SORT_F32) {
            uint32_t b = 0U;
            memcpy(&b, (const char *)data + (size_t)i * 4U, 4U);
            bits = (uint64_t)b;
        } else {
            memcpy(&bits, (const char *)data + (size_t)i * 8U, 8U);
        }
        const uint64_t h = hash64(bits ^ 0xA5A5A5A55A5A5A5AULL);
        xr ^= h;
        sm += h;
    }
    return (sort_checksum){xr, sm};
}

static void radix_u32_range(uint32_t *vals, uint32_t *tmp, uint64_t n)
{
    if (n < 2U) return;
    uint32_t *src = vals, *dst = tmp;
    for (uint32_t shift = 0U; shift < 32U; shift += 8U) {
        uint64_t hist[256] = {0};
        for (uint64_t i = 0U; i < n; ++i) ++hist[(src[i] >> shift) & 0xFFU];
        uint64_t sum = 0U;
        for (uint32_t b = 0U; b < 256U; ++b) { const uint64_t c = hist[b]; hist[b] = sum; sum += c; }
        for (uint64_t i = 0U; i < n; ++i) { const uint32_t v = src[i]; dst[hist[(v >> shift) & 0xFFU]++] = v; }
        uint32_t *sw = src; src = dst; dst = sw;
    }
}

static void radix_u64_range(uint64_t *vals, uint64_t *tmp, uint64_t n)
{
    if (n < 2U) return;
    uint64_t *src = vals, *dst = tmp;
    for (uint32_t shift = 0U; shift < 64U; shift += 8U) {
        uint64_t hist[256] = {0};
        for (uint64_t i = 0U; i < n; ++i) ++hist[(src[i] >> shift) & 0xFFU];
        uint64_t sum = 0U;
        for (uint32_t b = 0U; b < 256U; ++b) { const uint64_t c = hist[b]; hist[b] = sum; sum += c; }
        for (uint64_t i = 0U; i < n; ++i) { const uint64_t v = src[i]; dst[hist[(v >> shift) & 0xFFU]++] = v; }
        uint64_t *sw = src; src = dst; dst = sw;
    }
}

typedef struct sort_mt_arg {
    bench_sort_type type;
    void *data;
    void *tmp;
} sort_mt_arg;

static void sort_mt_chunk(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const sort_mt_arg *arg = raw;
    const uint64_t n = end - begin;
    if (arg->type == BENCH_SORT_U32) {
        radix_u32_range((uint32_t *)arg->data + begin, (uint32_t *)arg->tmp + begin, n);
    } else if (arg->type == BENCH_SORT_F32) {
        float *f = (float *)arg->data + begin;
        uint32_t *k = (uint32_t *)f;
        for (uint64_t i = 0U; i < n; ++i) k[i] = f32_to_u32(f[i]);
        radix_u32_range(k, (uint32_t *)arg->tmp + begin, n);
        for (uint64_t i = 0U; i < n; ++i) f[i] = u32_to_f32(k[i]);
    } else if (arg->type == BENCH_SORT_U64) {
        radix_u64_range((uint64_t *)arg->data + begin, (uint64_t *)arg->tmp + begin, n);
    } else {
        double *d = (double *)arg->data + begin;
        uint64_t *k = (uint64_t *)d;
        for (uint64_t i = 0U; i < n; ++i) k[i] = f64_to_u64(d[i]);
        radix_u64_range(k, (uint64_t *)arg->tmp + begin, n);
        for (uint64_t i = 0U; i < n; ++i) d[i] = u64_to_f64(k[i]);
    }
}

static void merge_two_ranges(const void *src, void *dst, uint64_t l, uint64_t m, uint64_t r,
                             bench_sort_type type)
{
    uint64_t i = l, j = m, k = l;
    if (type == BENCH_SORT_U32) {
        const uint32_t *s = src; uint32_t *d = dst;
        while (i < m && j < r) d[k++] = s[i] <= s[j] ? s[i++] : s[j++];
        while (i < m) d[k++] = s[i++];
        while (j < r) d[k++] = s[j++];
    } else if (type == BENCH_SORT_U64) {
        const uint64_t *s = src; uint64_t *d = dst;
        while (i < m && j < r) d[k++] = s[i] <= s[j] ? s[i++] : s[j++];
        while (i < m) d[k++] = s[i++];
        while (j < r) d[k++] = s[j++];
    } else if (type == BENCH_SORT_F32) {
        const float *s = src; float *d = dst;
        while (i < m && j < r) d[k++] = f32_to_u32(s[i]) <= f32_to_u32(s[j]) ? s[i++] : s[j++];
        while (i < m) d[k++] = s[i++];
        while (j < r) d[k++] = s[j++];
    } else {
        const double *s = src; double *d = dst;
        while (i < m && j < r) d[k++] = f64_to_u64(s[i]) <= f64_to_u64(s[j]) ? s[i++] : s[j++];
        while (i < m) d[k++] = s[i++];
        while (j < r) d[k++] = s[j++];
    }
}

typedef struct merge_level_arg {
    const void *src;
    void *dst;
    const uint64_t *bounds;
    uint32_t cur;
    bench_sort_type type;
    uint64_t elem_size;
} merge_level_arg;

static void merge_level_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const merge_level_arg *arg = raw;
    for (uint64_t p = begin; p < end; ++p) {
        const uint32_t c = (uint32_t)(p * 2U);
        if (c + 1U >= arg->cur) {
            const uint64_t l = arg->bounds[c], e = arg->bounds[c + 1U];
            memcpy((char *)arg->dst + (size_t)(l * arg->elem_size),
                   (const char *)arg->src + (size_t)(l * arg->elem_size),
                   (size_t)((e - l) * arg->elem_size));
        } else {
            merge_two_ranges(arg->src, arg->dst, arg->bounds[c], arg->bounds[c + 1U],
                             arg->bounds[c + 2U], arg->type);
        }
    }
}

static void merge_chunks(bench_thread_pool *pool, void *data, void *tmp, uint64_t count,
                         uint32_t chunks, bench_sort_type type, uint64_t elem_size)
{
    if (chunks <= 1U) return;
    uint64_t bounds[1026];
    if (chunks > 1024U) chunks = 1024U;
    const uint64_t base = count / chunks;
    const uint64_t rem = count % chunks;
    uint64_t pos = 0U;
    for (uint32_t i = 0U; i < chunks; ++i) {
        bounds[i] = pos;
        pos += base + (i < rem ? 1U : 0U);
    }
    bounds[chunks] = count;
    void *src = data, *dst = tmp;
    uint32_t cur = chunks;
    while (cur > 1U) {
        const uint32_t pairs = (cur + 1U) / 2U;
        merge_level_arg marg = {src, dst, bounds, cur, type, elem_size};
        bench_pool_parallel_for(pool, pairs, merge_level_worker, &marg);
        for (uint32_t p = 0U; p < pairs; ++p) {
            bounds[p] = bounds[p * 2U];
        }
        bounds[pairs] = count;
        cur = pairs;
        void *sw = src; src = dst; dst = sw;
    }
    if (src != data) {
        memcpy(data, src, (size_t)(count * elem_size));
    }
}

static uint64_t next_pow2_min1024(uint64_t n)
{
    uint64_t p = 1024U;
    while (p < n && p <= (UINT64_MAX >> 1U)) {
        p <<= 1U;
    }
    return p;
}

static void init_sort_diag_common(const sorting_ctx *ctx, bench_sort_diag *sd, const char *algo)
{
    memset(sd, 0, sizeof(*sd));
    (void)snprintf(sd->algorithm, sizeof(sd->algorithm), "%.47s", algo);
    snprintf(sd->key_type, sizeof(sd->key_type), "%s", bench_sort_type_name(ctx->type));
    snprintf(sd->distribution, sizeof(sd->distribution), "%s", bench_sort_dist_name(ctx->dist));
}

static bool sorting_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                            char *err, size_t err_size)
{
    static const uint64_t presets[4] = {100000ULL, 1000000ULL, 16000000ULL, 128000000ULL};
    const uint64_t count = cfg->sort_elements != 0U ? cfg->sort_elements : presets[cfg->size];
    const bench_sort_type type = cfg->sort_type;
    const uint64_t esz = (type == BENCH_SORT_U64 || type == BENCH_SORT_F64) ? 8U : 4U;
    uint64_t bytes = 0U;
    if (count == 0U || !bench_mul_u64(count, esz, &bytes) || bytes > SIZE_MAX) {
        snprintf(err, err_size, "sorting element count overflow");
        return false;
    }

    sorting_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) return false;
    ctx->cfg = *cfg;
    ctx->count = count;
    ctx->padded_count = next_pow2_min1024(count);
    ctx->type = type;
    ctx->dist = cfg->sort_dist;
    ctx->algo = cfg->sort_algo;
    ctx->elem_size = esz;
    ctx->data_bytes = bytes;
    ctx->input = malloc((size_t)bytes);
    if (ctx->input == NULL) {
        free(ctx);
        snprintf(err, err_size, "allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x50471234ULL;
    for (uint64_t i = 0U; i < count; ++i) {
        uint64_t v = 0U;
        if (ctx->dist == BENCH_DIST_SORTED) v = i;
        else if (ctx->dist == BENCH_DIST_REVERSE) v = count - 1U - i;
        else if (ctx->dist == BENCH_DIST_DUPLICATES) v = bench_splitmix64(&rng) % 64U;
        else v = bench_splitmix64(&rng);

        if (type == BENCH_SORT_U32) {
            ((uint32_t *)ctx->input)[i] = (uint32_t)v;
        } else if (type == BENCH_SORT_U64) {
            ((uint64_t *)ctx->input)[i] = v;
        } else if (type == BENCH_SORT_F32) {
            float fv = 0.0f;
            if (ctx->dist == BENCH_DIST_SORTED) fv = (float)i * 0.01f - 500.0f;
            else if (ctx->dist == BENCH_DIST_REVERSE) fv = (float)(count - 1U - i) * 0.01f - 500.0f;
            else if (ctx->dist == BENCH_DIST_DUPLICATES) fv = (float)((int)(v % 64U) - 32);
            else fv = (float)(bench_rand_unit(&rng) * 2000.0 - 1000.0);
            ((float *)ctx->input)[i] = fv;
        } else {
            double dv = 0.0;
            if (ctx->dist == BENCH_DIST_SORTED) dv = (double)i * 0.01 - 500.0;
            else if (ctx->dist == BENCH_DIST_REVERSE) dv = (double)(count - 1U - i) * 0.01 - 500.0;
            else if (ctx->dist == BENCH_DIST_DUPLICATES) dv = (double)((int)(v % 64U) - 32);
            else dv = bench_rand_unit(&rng) * 2000.0 - 1000.0;
            ((double *)ctx->input)[i] = dv;
        }
    }
    ctx->ref_hash = compute_checksum(ctx->input, count, type);

    snprintf(info->description, sizeof(info->description),
             "%llu %s elements (dist=%s, gpu-algo=%s)",
             (unsigned long long)count, bench_sort_type_name(type),
             bench_sort_dist_name(ctx->dist), bench_sort_algo_name(ctx->algo));
    snprintf(info->precision_label, sizeof(info->precision_label), "%s",
             bench_sort_type_name(type));
    info->primary_work = (double)count * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MElem/s");
    info->secondary_work = (double)(bytes * 2U) * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = bytes;
    info->output_host_bytes = bytes;
    *bench_ctx = ctx;
    return true;
}

static void sorting_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx; (void)backend;
    sorting_be *be = raw_be;
    if (be == NULL) return;
    free(be->data); free(be->tmp); free(be->gpu_keys);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        for (size_t i = 0U; i < 8U; ++i) {
            raw_vk_buffer_destroy(be->vk, be->vk_bufs[i]);
        }
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        for (size_t i = 0U; i < 8U; ++i) {
            sulfur_buffer_destroy(be->sc_bufs[i]);
        }
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool sorting_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                 bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const sorting_ctx *ctx = raw_ctx;
    sorting_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) return false;
    be->data = malloc((size_t)ctx->data_bytes);
    if (be->data == NULL) {
        free(be);
        snprintf(skip_reason, skip_size, "allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->data_bytes;

    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->tmp = malloc((size_t)ctx->data_bytes);
        if (be->tmp == NULL) {
            sorting_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "scratch allocation failed");
            return false;
        }
        init_info->host_bytes += ctx->data_bytes;
        if (backend == BENCH_BACKEND_NATIVE_MULTI) {
            be->pool = bench_pool_create(ctx->cfg.threads);
            if (be->pool == NULL) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "thread pool failed");
                return false;
            }
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const bool wide = (ctx->type == BENCH_SORT_U64 || ctx->type == BENCH_SORT_F64);
        be->use_radix = (ctx->algo != BENCH_SORT_ALGO_BITONIC);
        be->radix_bits = (ctx->algo == BENCH_SORT_ALGO_RADIX4) ? 4U : 8U;

        const void *spirv = NULL;
        size_t spirv_size = 0U;
        uint32_t binding_count = 1U;
        uint32_t push_size = (uint32_t)sizeof(bitonic_push);
        uint32_t shared_mem = (uint32_t)(1024U * ctx->elem_size);
        uint64_t buf_sizes[8] = {0};
        uint64_t largest_buf = 0U;
        uint64_t max_wg_needed = 1U;

        if (!be->use_radix) {
            uint64_t gpu_bytes = 0U;
            if (ctx->padded_count > UINT32_MAX ||
                !bench_mul_u64(ctx->padded_count, ctx->elem_size, &gpu_bytes) ||
                gpu_bytes > SIZE_MAX) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "padded bitonic sort size exceeds GPU limit");
                return false;
            }
            be->gpu_keys = malloc((size_t)gpu_bytes);
            if (be->gpu_keys == NULL) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "host staging key allocation failed");
                return false;
            }
            be->gpu_host_bytes = gpu_bytes;
            be->gpu_buf_count = 1U;
            be->gpu_device_bytes = gpu_bytes;
            buf_sizes[0] = gpu_bytes;
            largest_buf = gpu_bytes;
            max_wg_needed = (ctx->padded_count / 2U) / 256U;
            spirv = wide ? (const void *)bench_bitonic_sort_u64_spirv :
                           (const void *)bench_bitonic_sort_u32_spirv;
            spirv_size = wide ? sizeof(bench_bitonic_sort_u64_spirv) :
                                sizeof(bench_bitonic_sort_u32_spirv);
        } else {
            if (ctx->count > UINT32_MAX) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "radix sort count exceeds 32-bit shader indexing");
                return false;
            }
            const uint64_t bins = 1ULL << be->radix_bits;
            be->blocks = (ctx->count + 1023U) / 1024U;
            be->hist_elems = be->blocks * bins;
            be->g0 = (be->hist_elems + 1023U) / 1024U;
            be->g1 = (be->g0 + 1023U) / 1024U;
            if (be->hist_elems > UINT32_MAX || be->g1 > 1024U) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "radix histogram exceeds scan hierarchy limit");
                return false;
            }
            be->hist_bytes = be->hist_elems * sizeof(uint32_t);
            be->scan0_bytes = (be->g0 > 0U ? be->g0 : 1U) * sizeof(uint32_t);
            be->scan1_bytes = (be->g1 > 0U ? be->g1 : 1U) * sizeof(uint32_t);
            buf_sizes[0] = ctx->data_bytes;
            buf_sizes[1] = ctx->data_bytes;
            buf_sizes[2] = be->hist_bytes;
            buf_sizes[3] = be->hist_bytes;
            buf_sizes[4] = be->scan0_bytes;
            buf_sizes[5] = be->scan0_bytes;
            buf_sizes[6] = be->scan1_bytes;
            buf_sizes[7] = be->scan1_bytes;
            be->gpu_buf_count = 8U;
            be->gpu_device_bytes = 0U;
            for (size_t i = 0U; i < 8U; ++i) {
                be->gpu_device_bytes += buf_sizes[i];
                if (buf_sizes[i] > largest_buf) largest_buf = buf_sizes[i];
            }
            max_wg_needed = be->blocks > be->g0 ? be->blocks : be->g0;
            binding_count = 5U;
            push_size = (uint32_t)sizeof(radix_push);
            shared_mem = (uint32_t)(1024U * sizeof(uint32_t) + 1024U * ctx->elem_size +
                                    512U * sizeof(uint32_t));
            if (be->radix_bits == 8U) {
                spirv = wide ? (const void *)bench_radix_sort_u64_spirv :
                               (const void *)bench_radix_sort_u32_spirv;
                spirv_size = wide ? sizeof(bench_radix_sort_u64_spirv) :
                                    sizeof(bench_radix_sort_u32_spirv);
            } else {
                spirv = wide ? (const void *)bench_radix4_sort_u64_spirv :
                               (const void *)bench_radix4_sort_u32_spirv;
                spirv_size = wide ? sizeof(bench_radix4_sort_u64_spirv) :
                                    sizeof(bench_radix4_sort_u32_spirv);
            }
#if !BENCH_SORT_LITTLE_ENDIAN
            if (wide) {
                be->gpu_keys = malloc((size_t)ctx->data_bytes);
                if (be->gpu_keys == NULL) {
                    sorting_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "host 64-bit pack buffer allocation failed");
                    return false;
                }
                be->gpu_host_bytes = ctx->data_bytes;
            }
#endif
        }

        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, false, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (largest_buf > vinfo.max_storage_range || max_wg_needed > vinfo.max_workgroups[0]) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer or dispatch exceeds Vulkan device limits");
                return false;
            }
            for (size_t i = 0U; i < be->gpu_buf_count; ++i) {
                if (!raw_vk_buffer_create(be->vk, buf_sizes[i], true, &be->vk_bufs[i])) {
                    sorting_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "raw Vulkan buffer creation failed");
                    return false;
                }
            }
            if (!raw_vk_pipeline_create(be->vk, spirv, spirv_size, binding_count, push_size,
                                        &be->vk_pipe)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan pipeline creation failed");
                return false;
            }
        } else {
            sulfur_device_info sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, false, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (largest_buf > sinfo.limits.max_storage_buffer_range ||
                max_wg_needed > sinfo.limits.max_workgroup_count[0] ||
                shared_mem > sinfo.limits.max_shared_memory_size) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer, dispatch or shared memory exceeds device limits");
                return false;
            }
            const sulfur_compute_binding_desc descs[5] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = be->use_radix ? SULFUR_COMPUTE_READ :
                           (SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE)},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_WRITE},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
                {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
                {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            for (size_t i = 0U; i < be->gpu_buf_count; ++i) {
                if (!sulfur_bench_buffer_create(be->sc, buf_sizes[i], &be->sc_bufs[i])) {
                    sorting_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "Sulfur compute buffer creation failed");
                    return false;
                }
            }
            if (!sulfur_bench_pipeline_create(be->sc, spirv, spirv_size, descs, binding_count,
                                              push_size, local, shared_mem, false, &be->sc_pipe)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur compute pipeline creation failed");
                return false;
            }
        }
        init_info->host_bytes += be->gpu_host_bytes;
        init_info->device_bytes = be->gpu_device_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            sorting_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool run_vk_radix_step(raw_vk_context *vk, raw_vk_pipeline *pipe,
                              raw_vk_buffer *b0, raw_vk_buffer *b1, raw_vk_buffer *b2,
                              raw_vk_buffer *b3, raw_vk_buffer *b4,
                              const radix_push *push, uint32_t wg,
                              double *host_s, double *dev_s, uint32_t *dispatches)
{
    raw_vk_buffer *bufs[5] = {b0, b1, b2, b3, b4};
    const raw_vk_dispatch_step step = {pipe, bufs, 5U, push, sizeof(*push), {wg, 1U, 1U}};
    if (!raw_vk_execute_steps(vk, &step, 1U, host_s, dev_s)) {
        return false;
    }
    ++(*dispatches);
    return true;
}

static bool run_sc_radix_step(const sulfur_bench_pipeline *pipe,
                              sulfur_buffer *b0, sulfur_buffer *b1, uint64_t data_bytes,
                              sulfur_buffer *b2, uint64_t s2,
                              sulfur_buffer *b3, uint64_t s3,
                              sulfur_buffer *b4, uint64_t s4,
                              const radix_push *push, uint32_t wg,
                              double *host_s, double *dev_s, bool *has_dev, uint32_t *dispatches)
{
    sulfur_buffer *bufs[5] = {b0, b1, b2, b3, b4};
    const uint64_t sizes[5] = {data_bytes, data_bytes, s2, s3, s4};
    const sulfur_bench_step step = {pipe, bufs, sizes, 5U, push, sizeof(*push), {wg, 1U, 1U}};
    if (!sulfur_bench_execute_steps(&step, 1U, host_s, dev_s, has_dev)) {
        return false;
    }
    ++(*dispatches);
    return true;
}

static bool sorting_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                             bench_run_timing *timing, char *err, size_t err_size)
{
    const sorting_ctx *ctx = raw_ctx;
    sorting_be *be = raw_be;
    const bool wide = (ctx->type == BENCH_SORT_U64 || ctx->type == BENCH_SORT_F64);
    const bool is_float = (ctx->type == BENCH_SORT_F32 || ctx->type == BENCH_SORT_F64);
    memcpy(be->data, ctx->input, (size_t)ctx->data_bytes);

    const double t0 = bench_now_seconds();
    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        double conv_s = 0.0, rec_s = 0.0;
        if (ctx->type == BENCH_SORT_U32) {
            radix_u32_range(be->data, be->tmp, ctx->count);
        } else if (ctx->type == BENCH_SORT_U64) {
            radix_u64_range(be->data, be->tmp, ctx->count);
        } else if (ctx->type == BENCH_SORT_F32) {
            const double ct0 = bench_now_seconds();
            float *f = be->data;
            uint32_t *k = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) k[i] = f32_to_u32(f[i]);
            conv_s = bench_now_seconds() - ct0;
            radix_u32_range(k, be->tmp, ctx->count);
            const double rt0 = bench_now_seconds();
            for (uint64_t i = 0U; i < ctx->count; ++i) f[i] = u32_to_f32(k[i]);
            rec_s = bench_now_seconds() - rt0;
        } else {
            const double ct0 = bench_now_seconds();
            double *d = be->data;
            uint64_t *k = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) k[i] = f64_to_u64(d[i]);
            conv_s = bench_now_seconds() - ct0;
            radix_u64_range(k, be->tmp, ctx->count);
            const double rt0 = bench_now_seconds();
            for (uint64_t i = 0U; i < ctx->count; ++i) d[i] = u64_to_f64(k[i]);
            rec_s = bench_now_seconds() - rt0;
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        timing->has_sort_diag = true;
        init_sort_diag_common(ctx, &timing->sort_diag, "native-radix-8bit");
        timing->sort_diag.has_radix = true;
        timing->sort_diag.radix_bits = 8U;
        timing->sort_diag.radix_passes = wide ? 8U : 4U;
        timing->sort_diag.participating_devices = 1U;
        timing->sort_diag.temp_host_bytes = ctx->data_bytes;
        timing->sort_diag.convert_s = conv_s;
        timing->sort_diag.reconstruct_s = rec_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        sort_mt_arg arg = {ctx->type, be->data, be->tmp};
        bench_pool_parallel_for(be->pool, ctx->count, sort_mt_chunk, &arg);
        const double mt0 = bench_now_seconds();
        merge_chunks(be->pool, be->data, be->tmp, ctx->count, bench_pool_size(be->pool),
                     ctx->type, ctx->elem_size);
        const double merge_s = bench_now_seconds() - mt0;
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        timing->has_sort_diag = true;
        init_sort_diag_common(ctx, &timing->sort_diag, "native-mt-radix-8bit+merge");
        timing->sort_diag.has_radix = true;
        timing->sort_diag.radix_bits = 8U;
        timing->sort_diag.radix_passes = wide ? 8U : 4U;
        timing->sort_diag.participating_devices = 1U;
        timing->sort_diag.temp_host_bytes = ctx->data_bytes;
        timing->sort_diag.has_merge = true;
        timing->sort_diag.merge_s = merge_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!be->use_radix) {
            const uint32_t p = (uint32_t)ctx->padded_count;
            const uint64_t gpu_bytes = (uint64_t)p * ctx->elem_size;
            const double ct0 = bench_now_seconds();
            if (ctx->type == BENCH_SORT_U32) {
                uint32_t *keys = be->gpu_keys;
                memcpy(keys, be->data, (size_t)ctx->data_bytes);
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) keys[i] = 0xFFFFFFFFU;
            } else if (ctx->type == BENCH_SORT_F32) {
                uint32_t *keys = be->gpu_keys;
                const float *src = be->data;
                for (uint64_t i = 0U; i < ctx->count; ++i) keys[i] = f32_to_u32(src[i]);
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) keys[i] = 0xFFFFFFFFU;
            } else if (ctx->type == BENCH_SORT_U64) {
                const uint64_t *src = be->data;
#if BENCH_SORT_LITTLE_ENDIAN
                uint64_t *k64 = be->gpu_keys;
                memcpy(k64, src, (size_t)ctx->data_bytes);
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) k64[i] = UINT64_MAX;
#else
                uint32_t *pairs = be->gpu_keys;
                for (uint64_t i = 0U; i < ctx->count; ++i) {
                    pairs[i * 2U + 0U] = (uint32_t)src[i];
                    pairs[i * 2U + 1U] = (uint32_t)(src[i] >> 32U);
                }
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) {
                    pairs[i * 2U + 0U] = 0xFFFFFFFFU;
                    pairs[i * 2U + 1U] = 0xFFFFFFFFU;
                }
#endif
            } else {
                const double *src = be->data;
#if BENCH_SORT_LITTLE_ENDIAN
                uint64_t *k64 = be->gpu_keys;
                for (uint64_t i = 0U; i < ctx->count; ++i) k64[i] = f64_to_u64(src[i]);
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) k64[i] = UINT64_MAX;
#else
                uint32_t *pairs = be->gpu_keys;
                for (uint64_t i = 0U; i < ctx->count; ++i) {
                    const uint64_t k = f64_to_u64(src[i]);
                    pairs[i * 2U + 0U] = (uint32_t)k;
                    pairs[i * 2U + 1U] = (uint32_t)(k >> 32U);
                }
                for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) {
                    pairs[i * 2U + 0U] = 0xFFFFFFFFU;
                    pairs[i * 2U + 1U] = 0xFFFFFFFFU;
                }
#endif
            }
            const double conv_s = bench_now_seconds() - ct0;
            uint32_t dispatches = 0U;

            if (backend == BENCH_BACKEND_RAW_VULKAN) {
                if (!raw_vk_upload(be->vk, be->vk_bufs[0], be->gpu_keys, gpu_bytes,
                                   &timing->upload_s)) {
                    snprintf(err, err_size, "upload failed");
                    return false;
                }
                raw_vk_buffer *bufs[1] = {be->vk_bufs[0]};
                const bitonic_push p0 = {p, 0U, 0U, 0U};
                const raw_vk_dispatch_step s0 = {
                    be->vk_pipe, bufs, 1U, &p0, sizeof(p0), {p / 1024U, 1U, 1U}};
                if (!raw_vk_execute_steps(be->vk, &s0, 1U, &timing->compute_host_s,
                                          &timing->compute_device_s)) {
                    snprintf(err, err_size, "local block sort failed");
                    return false;
                }
                ++dispatches;
                for (uint32_t k = 2048U; k <= p; k <<= 1U) {
                    for (uint32_t j = k >> 1U; j >= 1024U; j >>= 1U) {
                        const bitonic_push pg = {p, 1U, k, j};
                        const raw_vk_dispatch_step sg = {
                            be->vk_pipe, bufs, 1U, &pg, sizeof(pg), {(p / 2U) / 256U, 1U, 1U}};
                        if (!raw_vk_execute_steps(be->vk, &sg, 1U, &timing->compute_host_s,
                                                  &timing->compute_device_s)) {
                            snprintf(err, err_size, "global bitonic step failed");
                            return false;
                        }
                        ++dispatches;
                    }
                    const bitonic_push pl = {p, 2U, k, 512U};
                    const raw_vk_dispatch_step sl = {
                        be->vk_pipe, bufs, 1U, &pl, sizeof(pl), {p / 1024U, 1U, 1U}};
                    if (!raw_vk_execute_steps(be->vk, &sl, 1U, &timing->compute_host_s,
                                              &timing->compute_device_s)) {
                        snprintf(err, err_size, "local bitonic merge failed");
                        return false;
                    }
                    ++dispatches;
                    if (k == p) break;
                }
                timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
                if (!raw_vk_readback(be->vk, be->vk_bufs[0], be->gpu_keys, gpu_bytes,
                                     &timing->readback_s)) {
                    snprintf(err, err_size, "readback failed");
                    return false;
                }
            } else {
                if (!sulfur_bench_upload(be->sc, be->sc_bufs[0], be->gpu_keys, gpu_bytes,
                                         &timing->upload_s)) {
                    snprintf(err, err_size, "upload failed");
                    return false;
                }
                sulfur_buffer *bufs[1] = {be->sc_bufs[0]};
                const uint64_t sizes[1] = {gpu_bytes};
                const bitonic_push p0 = {p, 0U, 0U, 0U};
                const sulfur_bench_step s0 = {
                    &be->sc_pipe, bufs, sizes, 1U, &p0, sizeof(p0), {p / 1024U, 1U, 1U}};
                if (!sulfur_bench_execute_steps(&s0, 1U, &timing->compute_host_s,
                                                &timing->compute_device_s,
                                                &timing->has_device_time)) {
                    snprintf(err, err_size, "local block sort failed");
                    return false;
                }
                ++dispatches;
                for (uint32_t k = 2048U; k <= p; k <<= 1U) {
                    for (uint32_t j = k >> 1U; j >= 1024U; j >>= 1U) {
                        const bitonic_push pg = {p, 1U, k, j};
                        const sulfur_bench_step sg = {
                            &be->sc_pipe, bufs, sizes, 1U, &pg, sizeof(pg),
                            {(p / 2U) / 256U, 1U, 1U}};
                        if (!sulfur_bench_execute_steps(&sg, 1U, &timing->compute_host_s,
                                                        &timing->compute_device_s,
                                                        &timing->has_device_time)) {
                            snprintf(err, err_size, "global bitonic step failed");
                            return false;
                        }
                        ++dispatches;
                    }
                    const bitonic_push pl = {p, 2U, k, 512U};
                    const sulfur_bench_step sl = {
                        &be->sc_pipe, bufs, sizes, 1U, &pl, sizeof(pl), {p / 1024U, 1U, 1U}};
                    if (!sulfur_bench_execute_steps(&sl, 1U, &timing->compute_host_s,
                                                    &timing->compute_device_s,
                                                    &timing->has_device_time)) {
                        snprintf(err, err_size, "local bitonic merge failed");
                        return false;
                    }
                    ++dispatches;
                    if (k == p) break;
                }
                if (!sulfur_bench_readback(be->sc, be->sc_bufs[0], be->gpu_keys, gpu_bytes,
                                           &timing->readback_s)) {
                    snprintf(err, err_size, "readback failed");
                    return false;
                }
            }

            const double rt0 = bench_now_seconds();
            if (ctx->type == BENCH_SORT_U32) {
                memcpy(be->data, be->gpu_keys, (size_t)ctx->data_bytes);
            } else if (ctx->type == BENCH_SORT_F32) {
                const uint32_t *keys = be->gpu_keys;
                float *dst = be->data;
                for (uint64_t i = 0U; i < ctx->count; ++i) dst[i] = u32_to_f32(keys[i]);
            } else if (ctx->type == BENCH_SORT_U64) {
#if BENCH_SORT_LITTLE_ENDIAN
                memcpy(be->data, be->gpu_keys, (size_t)ctx->data_bytes);
#else
                const uint32_t *pairs = be->gpu_keys;
                uint64_t *dst = be->data;
                for (uint64_t i = 0U; i < ctx->count; ++i) {
                    dst[i] = ((uint64_t)pairs[i * 2U + 1U] << 32U) | pairs[i * 2U + 0U];
                }
#endif
            } else {
                double *dst = be->data;
#if BENCH_SORT_LITTLE_ENDIAN
                const uint64_t *k64 = be->gpu_keys;
                for (uint64_t i = 0U; i < ctx->count; ++i) dst[i] = u64_to_f64(k64[i]);
#else
                const uint32_t *pairs = be->gpu_keys;
                for (uint64_t i = 0U; i < ctx->count; ++i) {
                    const uint64_t k = ((uint64_t)pairs[i * 2U + 1U] << 32U) | pairs[i * 2U + 0U];
                    dst[i] = u64_to_f64(k);
                }
#endif
            }
            const double rec_s = bench_now_seconds() - rt0;
            timing->total_s = bench_now_seconds() - t0;
            timing->has_sort_diag = true;
            init_sort_diag_common(ctx, &timing->sort_diag, "gpu-bitonic");
            timing->sort_diag.dispatches = dispatches;
            timing->sort_diag.submissions = dispatches;
            timing->sort_diag.participating_devices = 1U;
            timing->sort_diag.temp_host_bytes = be->gpu_host_bytes;
            timing->sort_diag.temp_device_bytes = be->gpu_device_bytes;
            timing->sort_diag.convert_s = conv_s;
            timing->sort_diag.reconstruct_s = rec_s;
            timing->sort_diag.has_device_time = timing->has_device_time;
            timing->sort_diag.has_buffer_counts = true;
            timing->sort_diag.buffer_allocations = 0U;
            timing->sort_diag.buffer_reuses = be->gpu_buf_count;
            return true;
        }

        /* Parallel GPU Radix Sort (8-bit or 4-bit, 32-bit or 64-bit) */
        double conv_s = 0.0, rec_s = 0.0;
        void *xfer_ptr = be->data;
#if !BENCH_SORT_LITTLE_ENDIAN
        if (wide) {
            const double ct0 = bench_now_seconds();
            uint32_t *pairs = be->gpu_keys;
            const uint64_t *src64 = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) {
                pairs[i * 2U + 0U] = (uint32_t)src64[i];
                pairs[i * 2U + 1U] = (uint32_t)(src64[i] >> 32U);
            }
            xfer_ptr = pairs;
            conv_s = bench_now_seconds() - ct0;
        }
#endif
        const uint32_t pass_count = (wide ? 64U : 32U) / be->radix_bits;
        double hist_h = 0.0, hist_d = 0.0;
        double pref_h = 0.0, pref_d = 0.0;
        double scat_h = 0.0, scat_d = 0.0;
        uint32_t dispatches = 0U;

        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            if (!raw_vk_upload(be->vk, be->vk_bufs[0], xfer_ptr, ctx->data_bytes,
                               &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            raw_vk_buffer *src_b = be->vk_bufs[0];
            raw_vk_buffer *dst_b = be->vk_bufs[1];
            raw_vk_buffer *cnt_b = be->vk_bufs[2];
            raw_vk_buffer *off_b = be->vk_bufs[3];
            raw_vk_buffer *s0_b = be->vk_bufs[4];
            raw_vk_buffer *sc0_b = be->vk_bufs[5];
            raw_vk_buffer *s1_b = be->vk_bufs[6];
            raw_vk_buffer *sc1_b = be->vk_bufs[7];

            for (uint32_t pass = 0U; pass < pass_count; ++pass) {
                const uint32_t shift = pass * be->radix_bits;
                const uint32_t in_f = (is_float && pass == 0U) ? 1U : 0U;
                const uint32_t out_f = (is_float && pass + 1U == pass_count) ? 2U : 0U;
                const radix_push ph = {(uint32_t)ctx->count, shift, (uint32_t)be->blocks, 0U, in_f, 0U};
                if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, cnt_b, off_b, s0_b,
                                       &ph, (uint32_t)be->blocks, &hist_h, &hist_d, &dispatches)) {
                    snprintf(err, err_size, "radix histogram failed");
                    return false;
                }
                const radix_push ps0 = {(uint32_t)be->hist_elems, 0U, (uint32_t)be->g0, 1U, 0U, 0U};
                if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, cnt_b, off_b, s0_b,
                                       &ps0, (uint32_t)be->g0, &pref_h, &pref_d, &dispatches)) {
                    snprintf(err, err_size, "radix scan0 failed");
                    return false;
                }
                if (be->g0 > 1U) {
                    const radix_push ps1 = {(uint32_t)be->g0, 0U, (uint32_t)be->g1, 1U, 0U, 0U};
                    if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, s0_b, sc0_b, s1_b,
                                           &ps1, (uint32_t)be->g1, &pref_h, &pref_d, &dispatches)) {
                        snprintf(err, err_size, "radix scan1 failed");
                        return false;
                    }
                    if (be->g1 > 1U) {
                        const radix_push ps2 = {(uint32_t)be->g1, 0U, 1U, 1U, 0U, 0U};
                        const radix_push pa1 = {(uint32_t)be->g0, 0U, (uint32_t)be->g1, 2U, 0U, 0U};
                        if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, s1_b, sc1_b, cnt_b,
                                               &ps2, 1U, &pref_h, &pref_d, &dispatches) ||
                            !run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, sc1_b, sc0_b, s1_b,
                                               &pa1, (uint32_t)be->g1, &pref_h, &pref_d, &dispatches)) {
                            snprintf(err, err_size, "radix scan2 failed");
                            return false;
                        }
                    }
                    const radix_push pa0 = {(uint32_t)be->hist_elems, 0U, (uint32_t)be->g0, 2U, 0U, 0U};
                    if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, sc0_b, off_b, s0_b,
                                           &pa0, (uint32_t)be->g0, &pref_h, &pref_d, &dispatches)) {
                        snprintf(err, err_size, "radix add0 failed");
                        return false;
                    }
                }
                const radix_push psc = {(uint32_t)ctx->count, shift, (uint32_t)be->blocks, 3U,
                                        in_f | out_f, 0U};
                if (!run_vk_radix_step(be->vk, be->vk_pipe, src_b, dst_b, off_b, off_b, s0_b,
                                       &psc, (uint32_t)be->blocks, &scat_h, &scat_d, &dispatches)) {
                    snprintf(err, err_size, "radix scatter failed");
                    return false;
                }
                raw_vk_buffer *sw = src_b; src_b = dst_b; dst_b = sw;
            }
            timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            if (!raw_vk_readback(be->vk, src_b, xfer_ptr, ctx->data_bytes, &timing->readback_s)) {
                snprintf(err, err_size, "readback failed");
                return false;
            }
        } else {
            if (!sulfur_bench_upload(be->sc, be->sc_bufs[0], xfer_ptr, ctx->data_bytes,
                                     &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            sulfur_buffer *src_b = be->sc_bufs[0];
            sulfur_buffer *dst_b = be->sc_bufs[1];
            sulfur_buffer *cnt_b = be->sc_bufs[2];
            sulfur_buffer *off_b = be->sc_bufs[3];
            sulfur_buffer *s0_b = be->sc_bufs[4];
            sulfur_buffer *sc0_b = be->sc_bufs[5];
            sulfur_buffer *s1_b = be->sc_bufs[6];
            sulfur_buffer *sc1_b = be->sc_bufs[7];
            bool dev_ok = true;

            for (uint32_t pass = 0U; pass < pass_count; ++pass) {
                const uint32_t shift = pass * be->radix_bits;
                const uint32_t in_f = (is_float && pass == 0U) ? 1U : 0U;
                const uint32_t out_f = (is_float && pass + 1U == pass_count) ? 2U : 0U;
                bool step_dev = false;
                const radix_push ph = {(uint32_t)ctx->count, shift, (uint32_t)be->blocks, 0U, in_f, 0U};
                if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                       cnt_b, be->hist_bytes, off_b, be->hist_bytes,
                                       s0_b, be->scan0_bytes, &ph, (uint32_t)be->blocks,
                                       &hist_h, &hist_d, &step_dev, &dispatches)) {
                    snprintf(err, err_size, "radix histogram failed");
                    return false;
                }
                dev_ok = dev_ok && step_dev;

                const radix_push ps0 = {(uint32_t)be->hist_elems, 0U, (uint32_t)be->g0, 1U, 0U, 0U};
                if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                       cnt_b, be->hist_bytes, off_b, be->hist_bytes,
                                       s0_b, be->scan0_bytes, &ps0, (uint32_t)be->g0,
                                       &pref_h, &pref_d, &step_dev, &dispatches)) {
                    snprintf(err, err_size, "radix scan0 failed");
                    return false;
                }
                dev_ok = dev_ok && step_dev;

                if (be->g0 > 1U) {
                    const radix_push ps1 = {(uint32_t)be->g0, 0U, (uint32_t)be->g1, 1U, 0U, 0U};
                    if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                           s0_b, be->scan0_bytes, sc0_b, be->scan0_bytes,
                                           s1_b, be->scan1_bytes, &ps1, (uint32_t)be->g1,
                                           &pref_h, &pref_d, &step_dev, &dispatches)) {
                        snprintf(err, err_size, "radix scan1 failed");
                        return false;
                    }
                    dev_ok = dev_ok && step_dev;
                    if (be->g1 > 1U) {
                        const radix_push ps2 = {(uint32_t)be->g1, 0U, 1U, 1U, 0U, 0U};
                        const radix_push pa1 = {(uint32_t)be->g0, 0U, (uint32_t)be->g1, 2U, 0U, 0U};
                        if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                               s1_b, be->scan1_bytes, sc1_b, be->scan1_bytes,
                                               cnt_b, be->hist_bytes, &ps2, 1U,
                                               &pref_h, &pref_d, &step_dev, &dispatches)) {
                            snprintf(err, err_size, "radix scan2 failed");
                            return false;
                        }
                        dev_ok = dev_ok && step_dev;
                        if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                               sc1_b, be->scan1_bytes, sc0_b, be->scan0_bytes,
                                               s1_b, be->scan1_bytes, &pa1, (uint32_t)be->g1,
                                               &pref_h, &pref_d, &step_dev, &dispatches)) {
                            snprintf(err, err_size, "radix add1 failed");
                            return false;
                        }
                        dev_ok = dev_ok && step_dev;
                    }
                    const radix_push pa0 = {(uint32_t)be->hist_elems, 0U, (uint32_t)be->g0, 2U, 0U, 0U};
                    if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                           sc0_b, be->scan0_bytes, off_b, be->hist_bytes,
                                           s0_b, be->scan0_bytes, &pa0, (uint32_t)be->g0,
                                           &pref_h, &pref_d, &step_dev, &dispatches)) {
                        snprintf(err, err_size, "radix add0 failed");
                        return false;
                    }
                    dev_ok = dev_ok && step_dev;
                }
                const radix_push psc = {(uint32_t)ctx->count, shift, (uint32_t)be->blocks, 3U,
                                        in_f | out_f, 0U};
                if (!run_sc_radix_step(&be->sc_pipe, src_b, dst_b, ctx->data_bytes,
                                       off_b, be->hist_bytes, off_b, be->hist_bytes,
                                       s0_b, be->scan0_bytes, &psc, (uint32_t)be->blocks,
                                       &scat_h, &scat_d, &step_dev, &dispatches)) {
                    snprintf(err, err_size, "radix scatter failed");
                    return false;
                }
                dev_ok = dev_ok && step_dev;
                sulfur_buffer *sw = src_b; src_b = dst_b; dst_b = sw;
            }
            timing->has_device_time = dev_ok;
            if (!sulfur_bench_readback(be->sc, src_b, xfer_ptr, ctx->data_bytes,
                                       &timing->readback_s)) {
                snprintf(err, err_size, "readback failed");
                return false;
            }
        }
#if !BENCH_SORT_LITTLE_ENDIAN
        if (wide) {
            const double rt0 = bench_now_seconds();
            const uint32_t *pairs = be->gpu_keys;
            uint64_t *dst64 = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) {
                dst64[i] = ((uint64_t)pairs[i * 2U + 1U] << 32U) | pairs[i * 2U + 0U];
            }
            rec_s = bench_now_seconds() - rt0;
        }
#endif
        timing->compute_host_s = hist_h + pref_h + scat_h;
        timing->compute_device_s = timing->has_device_time ? (hist_d + pref_d + scat_d) : 0.0;
        timing->total_s = bench_now_seconds() - t0;
        timing->has_sort_diag = true;
        char algo_label[48];
        snprintf(algo_label, sizeof(algo_label), "gpu-radix-%ubit", be->radix_bits);
        init_sort_diag_common(ctx, &timing->sort_diag, algo_label);
        timing->sort_diag.has_radix = true;
        timing->sort_diag.radix_bits = be->radix_bits;
        timing->sort_diag.radix_passes = pass_count;
        timing->sort_diag.has_histogram = true;
        timing->sort_diag.has_prefix = true;
        timing->sort_diag.has_scatter = true;
        timing->sort_diag.has_device_time = timing->has_device_time;
        timing->sort_diag.histogram_host_s = hist_h;
        timing->sort_diag.histogram_device_s = hist_d;
        timing->sort_diag.prefix_host_s = pref_h;
        timing->sort_diag.prefix_device_s = pref_d;
        timing->sort_diag.scatter_host_s = scat_h;
        timing->sort_diag.scatter_device_s = scat_d;
        timing->sort_diag.convert_s = conv_s;
        timing->sort_diag.reconstruct_s = rec_s;
        timing->sort_diag.dispatches = dispatches;
        timing->sort_diag.submissions = dispatches;
        timing->sort_diag.participating_devices = 1U;
        timing->sort_diag.temp_host_bytes = be->gpu_host_bytes;
        timing->sort_diag.temp_device_bytes = be->gpu_device_bytes;
        timing->sort_diag.has_buffer_counts = true;
        timing->sort_diag.buffer_allocations = 0U;
        timing->sort_diag.buffer_reuses = be->gpu_buf_count;
        return true;
    }
    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        sulfur_status st;
        if (ctx->type == BENCH_SORT_U32) st = sulfur_sort_u32(be->math_ctx, be->data, ctx->count);
        else if (ctx->type == BENCH_SORT_U64) st = sulfur_sort_u64(be->math_ctx, be->data, ctx->count);
        else if (ctx->type == BENCH_SORT_F32) st = sulfur_sort_f32(be->math_ctx, be->data, ctx->count);
        else st = sulfur_sort_f64(be->math_ctx, be->data, ctx->count);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_sort: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        sulfur_sort_diagnostics sdiag = {0};
        if (sulfur_math_last_sort_diagnostics(be->math_ctx, &sdiag) == SULFUR_STATUS_SUCCESS &&
            sdiag.algorithm[0] != '\0') {
            timing->has_sort_diag = true;
            init_sort_diag_common(ctx, &timing->sort_diag, sdiag.algorithm);
            timing->sort_diag.has_radix = sdiag.radix_bits > 0U;
            timing->sort_diag.radix_bits = sdiag.radix_bits;
            timing->sort_diag.radix_passes = sdiag.radix_passes;
            timing->sort_diag.has_histogram = sdiag.has_histogram_time;
            timing->sort_diag.has_prefix = sdiag.has_prefix_time;
            timing->sort_diag.has_scatter = sdiag.has_scatter_time;
            timing->sort_diag.has_merge = sdiag.merge_seconds > 0.0;
            timing->sort_diag.has_device_time = sdiag.has_device_time;
            timing->sort_diag.histogram_host_s = sdiag.histogram_host_seconds;
            timing->sort_diag.histogram_device_s = sdiag.histogram_device_seconds;
            timing->sort_diag.prefix_host_s = sdiag.prefix_host_seconds;
            timing->sort_diag.prefix_device_s = sdiag.prefix_device_seconds;
            timing->sort_diag.scatter_host_s = sdiag.scatter_host_seconds;
            timing->sort_diag.scatter_device_s = sdiag.scatter_device_seconds;
            timing->sort_diag.convert_s = sdiag.convert_seconds;
            timing->sort_diag.reconstruct_s = sdiag.reconstruct_seconds;
            timing->sort_diag.merge_s = sdiag.merge_seconds;
            timing->sort_diag.dispatches = sdiag.dispatches;
            timing->sort_diag.submissions = sdiag.submissions;
            timing->sort_diag.temp_host_bytes = sdiag.temp_host_bytes;
            timing->sort_diag.temp_device_bytes = sdiag.temp_device_bytes;
            timing->sort_diag.participating_devices =
                (timing->has_sulfur_diag &&
                 timing->sulfur_diag.path == SULFUR_MATH_EXECUTION_SCHEDULED)
                ? (uint32_t)timing->sulfur_diag.participating_devices : 1U;
            if (timing->has_sulfur_diag &&
                timing->sulfur_diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
                timing->sort_diag.has_buffer_counts = true;
                timing->sort_diag.buffer_allocations = timing->sulfur_diag.buffer_allocations;
                timing->sort_diag.buffer_reuses = timing->sulfur_diag.buffer_reuses;
            }
        }
        return true;
    }
    return false;
}

static void sorting_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                           bench_verify_info *out)
{
    (void)backend;
    const sorting_ctx *ctx = raw_ctx;
    const sorting_be *be = raw_be;
    bool ordered = true;
    if (ctx->type == BENCH_SORT_U32) {
        const uint32_t *a = be->data;
        for (uint64_t i = 1U; i < ctx->count; ++i) if (a[i] < a[i - 1U]) { ordered = false; break; }
    } else if (ctx->type == BENCH_SORT_U64) {
        const uint64_t *a = be->data;
        for (uint64_t i = 1U; i < ctx->count; ++i) if (a[i] < a[i - 1U]) { ordered = false; break; }
    } else if (ctx->type == BENCH_SORT_F32) {
        const float *a = be->data;
        if (ctx->count > 0U && isnan(a[0])) ordered = false;
        for (uint64_t i = 1U; i < ctx->count && ordered; ++i) {
            if (isnan(a[i]) || f32_to_u32(a[i]) < f32_to_u32(a[i - 1U])) {
                ordered = false;
                break;
            }
        }
    } else {
        const double *a = be->data;
        if (ctx->count > 0U && isnan(a[0])) ordered = false;
        for (uint64_t i = 1U; i < ctx->count && ordered; ++i) {
            if (isnan(a[i]) || f64_to_u64(a[i]) < f64_to_u64(a[i - 1U])) {
                ordered = false;
                break;
            }
        }
    }
    const sort_checksum h = compute_checksum(be->data, ctx->count, ctx->type);
    const bool multiset_ok = h.xor_hash == ctx->ref_hash.xor_hash &&
                             h.sum_hash == ctx->ref_hash.sum_hash;
    out->passed = ordered && multiset_ok;
    snprintf(out->summary, sizeof(out->summary), "ordered=%s multiset=%s",
             ordered ? "yes" : "NO", multiset_ok ? "exact" : "MISMATCH");
}

static void sorting_destroy(void *raw_ctx)
{
    sorting_ctx *ctx = raw_ctx;
    if (ctx == NULL) return;
    free(ctx->input);
    free(ctx);
}

const bench_descriptor *bench_sorting_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "sorting",
        .title = "Global Parallel Sorting (Radix / GPU Bitonic)",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=100k, medium=1M, large=16M, extreme=128M elements",
        .prepare = sorting_prepare,
        .init_backend = sorting_init_backend,
        .run_once = sorting_run_once,
        .verify = sorting_verify,
        .cleanup_backend = sorting_cleanup_backend,
        .destroy = sorting_destroy,
    };
    return &desc;
}
