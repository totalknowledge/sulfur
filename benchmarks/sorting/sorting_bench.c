#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/sorting/bitonic_sort_u32.inc"

typedef struct sort_push {
    uint32_t padded_count, mode, stage_k, step_j;
} sort_push;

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
    uint64_t elem_size;
    uint64_t data_bytes;
    void *input;
    sort_checksum ref_hash;
} sorting_ctx;

typedef struct sorting_be {
    void *data;
    void *tmp;
    uint32_t *gpu_keys;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_buf;
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_buf;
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
        while (i < m && j < r) d[k++] = s[i] <= s[j] ? s[i++] : s[j++];
        while (i < m) d[k++] = s[i++];
        while (j < r) d[k++] = s[j++];
    } else {
        const double *s = src; double *d = dst;
        while (i < m && j < r) d[k++] = s[i] <= s[j] ? s[i++] : s[j++];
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
             "%llu %s elements (dist=%s)",
             (unsigned long long)count, bench_sort_type_name(type),
             bench_sort_dist_name(ctx->dist));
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
        raw_vk_buffer_destroy(be->vk, be->vk_buf);
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        sulfur_buffer_destroy(be->sc_buf);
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
        if (ctx->type == BENCH_SORT_U64 || ctx->type == BENCH_SORT_F64) {
            sorting_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "32-bit GPU bitonic shader does not support %s",
                     bench_sort_type_name(ctx->type));
            return false;
        }
        if (ctx->padded_count > UINT32_MAX || ctx->padded_count * 4U > SIZE_MAX) {
            sorting_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "padded sort size exceeds 32-bit GPU limit");
            return false;
        }
        const uint64_t gpu_bytes = ctx->padded_count * 4U;
        be->gpu_keys = malloc((size_t)gpu_bytes);
        if (be->gpu_keys == NULL) {
            sorting_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "host staging key allocation failed");
            return false;
        }
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, false, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (gpu_bytes > vinfo.max_storage_range) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "padded buffer exceeds maxStorageBufferRange");
                return false;
            }
            if (!raw_vk_buffer_create(be->vk, gpu_bytes, true, &be->vk_buf) ||
                !raw_vk_pipeline_create(be->vk, bench_bitonic_sort_u32_spirv,
                                        sizeof(bench_bitonic_sort_u32_spirv), 1U,
                                        sizeof(sort_push), &be->vk_pipe)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
                return false;
            }
        } else {
            sulfur_device_info sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, false, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (gpu_bytes > sinfo.limits.max_storage_buffer_range) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "padded buffer exceeds max_storage_buffer_range");
                return false;
            }
            const sulfur_compute_binding_desc descs[1] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            if (!sulfur_bench_buffer_create(be->sc, gpu_bytes, &be->sc_buf) ||
                !sulfur_bench_pipeline_create(be->sc, bench_bitonic_sort_u32_spirv,
                                              sizeof(bench_bitonic_sort_u32_spirv), descs, 1U,
                                              sizeof(sort_push), local, 1024U * 4U, false,
                                              &be->sc_pipe)) {
                sorting_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur compute setup failed");
                return false;
            }
        }
        init_info->device_bytes = gpu_bytes;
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

static bool sorting_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                             bench_run_timing *timing, char *err, size_t err_size)
{
    const sorting_ctx *ctx = raw_ctx;
    sorting_be *be = raw_be;
    memcpy(be->data, ctx->input, (size_t)ctx->data_bytes);

    const double t0 = bench_now_seconds();
    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        sort_mt_arg arg = {ctx->type, be->data, be->tmp};
        sort_mt_chunk(&arg, 0U, ctx->count, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        sort_mt_arg arg = {ctx->type, be->data, be->tmp};
        bench_pool_parallel_for(be->pool, ctx->count, sort_mt_chunk, &arg);
        merge_chunks(be->pool, be->data, be->tmp, ctx->count, bench_pool_size(be->pool),
                     ctx->type, ctx->elem_size);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }
    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t p = (uint32_t)ctx->padded_count;
        const uint64_t gpu_bytes = (uint64_t)p * 4U;
        if (ctx->type == BENCH_SORT_U32) {
            memcpy(be->gpu_keys, be->data, (size_t)ctx->data_bytes);
        } else {
            const float *src = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) be->gpu_keys[i] = f32_to_u32(src[i]);
        }
        for (uint64_t i = ctx->count; i < ctx->padded_count; ++i) be->gpu_keys[i] = 0xFFFFFFFFU;

        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            if (!raw_vk_upload(be->vk, be->vk_buf, be->gpu_keys, gpu_bytes, &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            raw_vk_buffer *bufs[1] = {be->vk_buf};
            const sort_push p0 = {p, 0U, 0U, 0U};
            const raw_vk_dispatch_step s0 = {be->vk_pipe, bufs, 1U, &p0, sizeof(p0), {p / 1024U, 1U, 1U}};
            if (!raw_vk_execute_steps(be->vk, &s0, 1U, &timing->compute_host_s,
                                      &timing->compute_device_s)) {
                snprintf(err, err_size, "local block sort failed");
                return false;
            }
            for (uint32_t k = 2048U; k <= p; k <<= 1U) {
                for (uint32_t j = k >> 1U; j >= 1024U; j >>= 1U) {
                    const sort_push pg = {p, 1U, k, j};
                    const raw_vk_dispatch_step sg = {
                        be->vk_pipe, bufs, 1U, &pg, sizeof(pg), {(p / 2U) / 256U, 1U, 1U}};
                    if (!raw_vk_execute_steps(be->vk, &sg, 1U, &timing->compute_host_s,
                                              &timing->compute_device_s)) {
                        snprintf(err, err_size, "global bitonic step failed");
                        return false;
                    }
                }
                const sort_push pl = {p, 2U, k, 512U};
                const raw_vk_dispatch_step sl = {
                    be->vk_pipe, bufs, 1U, &pl, sizeof(pl), {p / 1024U, 1U, 1U}};
                if (!raw_vk_execute_steps(be->vk, &sl, 1U, &timing->compute_host_s,
                                          &timing->compute_device_s)) {
                    snprintf(err, err_size, "local bitonic merge failed");
                    return false;
                }
                if (k == p) break;
            }
            timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            if (!raw_vk_readback(be->vk, be->vk_buf, be->gpu_keys, gpu_bytes, &timing->readback_s)) {
                snprintf(err, err_size, "readback failed");
                return false;
            }
        } else {
            if (!sulfur_bench_upload(be->sc, be->sc_buf, be->gpu_keys, gpu_bytes, &timing->upload_s)) {
                snprintf(err, err_size, "upload failed");
                return false;
            }
            sulfur_buffer *bufs[1] = {be->sc_buf};
            const uint64_t sizes[1] = {gpu_bytes};
            const sort_push p0 = {p, 0U, 0U, 0U};
            const sulfur_bench_step s0 = {&be->sc_pipe, bufs, sizes, 1U, &p0, sizeof(p0), {p / 1024U, 1U, 1U}};
            if (!sulfur_bench_execute_steps(&s0, 1U, &timing->compute_host_s,
                                            &timing->compute_device_s, &timing->has_device_time)) {
                snprintf(err, err_size, "local block sort failed");
                return false;
            }
            for (uint32_t k = 2048U; k <= p; k <<= 1U) {
                for (uint32_t j = k >> 1U; j >= 1024U; j >>= 1U) {
                    const sort_push pg = {p, 1U, k, j};
                    const sulfur_bench_step sg = {
                        &be->sc_pipe, bufs, sizes, 1U, &pg, sizeof(pg), {(p / 2U) / 256U, 1U, 1U}};
                    if (!sulfur_bench_execute_steps(&sg, 1U, &timing->compute_host_s,
                                                    &timing->compute_device_s,
                                                    &timing->has_device_time)) {
                        snprintf(err, err_size, "global bitonic step failed");
                        return false;
                    }
                }
                const sort_push pl = {p, 2U, k, 512U};
                const sulfur_bench_step sl = {
                    &be->sc_pipe, bufs, sizes, 1U, &pl, sizeof(pl), {p / 1024U, 1U, 1U}};
                if (!sulfur_bench_execute_steps(&sl, 1U, &timing->compute_host_s,
                                                &timing->compute_device_s,
                                                &timing->has_device_time)) {
                    snprintf(err, err_size, "local bitonic merge failed");
                    return false;
                }
                if (k == p) break;
            }
            if (!sulfur_bench_readback(be->sc, be->sc_buf, be->gpu_keys, gpu_bytes, &timing->readback_s)) {
                snprintf(err, err_size, "readback failed");
                return false;
            }
        }
        if (ctx->type == BENCH_SORT_U32) {
            memcpy(be->data, be->gpu_keys, (size_t)ctx->data_bytes);
        } else {
            float *dst = be->data;
            for (uint64_t i = 0U; i < ctx->count; ++i) dst[i] = u32_to_f32(be->gpu_keys[i]);
        }
        timing->total_s = bench_now_seconds() - t0;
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
        for (uint64_t i = 1U; i < ctx->count; ++i) {
            if (isnan(a[i]) || a[i] < a[i - 1U]) { ordered = false; break; }
        }
    } else {
        const double *a = be->data;
        for (uint64_t i = 1U; i < ctx->count; ++i) {
            if (isnan(a[i]) || a[i] < a[i - 1U]) { ordered = false; break; }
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
