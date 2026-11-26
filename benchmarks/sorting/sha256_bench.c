#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <sulfur/math/hash.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/sorting/sha256.inc"

typedef struct bench_sha256_push {
    uint32_t message_count;
    uint32_t fixed_length;
    uint32_t fixed_stride;
    uint32_t mode;
} bench_sha256_push;

typedef struct bench_sha256_meta {
    uint32_t offset;
    uint32_t length;
} bench_sha256_meta;

typedef struct sha256_bench_ctx {
    bench_config cfg;
    uint64_t message_count;
    uint32_t fixed_length;
    bool variable_mode;
    uint8_t *buffer;
    uint64_t buffer_bytes;
    uint64_t aligned_buffer_bytes;
    uint64_t total_input_bytes;
    uint64_t *offsets;
    uint64_t *lengths;
    sulfur_sha256_digest *ref_digests;
} sha256_bench_ctx;

typedef struct sha256_bench_be {
    sulfur_sha256_digest *digests;
    uint8_t *chunk_msg_buf;
    bench_sha256_meta *chunk_meta;
    uint64_t chunk_max_msgs;
    uint64_t chunk_msg_bytes;
    uint64_t chunk_meta_bytes;
    uint64_t chunk_out_bytes;
    uint64_t fixed_stride;
    uint32_t max_wg_x;
    uint32_t max_wg_y;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_bufs[3];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_bufs[3];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} sha256_bench_be;

static bool sha256_dispatch_2d(uint64_t messages, uint32_t max_x, uint32_t max_y, uint32_t out[3])
{
    if (messages == 0U || max_x == 0U || max_y == 0U) {
        return false;
    }
    const uint64_t groups = (messages - 1U) / 256U + 1U;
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

typedef struct sha256_mt_arg {
    const sha256_bench_ctx *ctx;
    sulfur_sha256_digest *out;
} sha256_mt_arg;

static void sha256_mt_worker(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const sha256_mt_arg *arg = raw;
    const sha256_bench_ctx *ctx = arg->ctx;
    if (ctx->variable_mode) {
        for (uint64_t i = begin; i < end; ++i) {
            const uint64_t len = ctx->lengths[i];
            const uint8_t *msg = len > 0U ? (ctx->buffer + (size_t)ctx->offsets[i]) : NULL;
            (void)sulfur_sha256_single(msg, len, &arg->out[i]);
        }
    } else {
        const uint64_t len = ctx->fixed_length;
        for (uint64_t i = begin; i < end; ++i) {
            (void)sulfur_sha256_single(ctx->buffer + (size_t)(i * len), len, &arg->out[i]);
        }
    }
}

static bool sha256_prepare(const bench_config *cfg, void **bench_ctx, bench_workload_info *info,
                           char *err, size_t err_size)
{
    static const uint64_t presets[4] = {10000ULL, 100000ULL, 1000000ULL, 10000000ULL};
    static const uint32_t boundary_lengths[17] = {
        0U, 1U, 3U, 7U, 16U, 31U, 32U, 55U, 56U, 63U, 64U, 65U, 96U, 119U, 120U, 127U, 128U
    };
    const uint64_t msg_count = cfg->sha256_messages != 0U ? cfg->sha256_messages : presets[cfg->size];
    const uint32_t msg_len = cfg->sha256_msg_len;
    const bool variable = (msg_len == 0U);

    uint64_t out_bytes = 0U;
    if (msg_count == 0U ||
        !bench_mul_u64(msg_count, sizeof(sulfur_sha256_digest), &out_bytes) ||
        out_bytes > SIZE_MAX) {
        snprintf(err, err_size, "SHA-256 message count overflow");
        return false;
    }

    sha256_bench_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->message_count = msg_count;
    ctx->fixed_length = msg_len;
    ctx->variable_mode = variable;

    uint64_t rng = cfg->seed ^ 0x54A25600ULL;
    if (variable) {
        uint64_t meta_bytes = 0U;
        if (!bench_mul_u64(msg_count, sizeof(uint64_t), &meta_bytes) || meta_bytes > SIZE_MAX) {
            free(ctx);
            snprintf(err, err_size, "SHA-256 metadata overflow");
            return false;
        }
        ctx->offsets = malloc((size_t)meta_bytes);
        ctx->lengths = malloc((size_t)meta_bytes);
        if (ctx->offsets == NULL || ctx->lengths == NULL) {
            free(ctx->offsets);
            free(ctx->lengths);
            free(ctx);
            snprintf(err, err_size, "SHA-256 metadata allocation failed");
            return false;
        }
        uint64_t total_bytes = 0U;
        for (uint64_t i = 0U; i < msg_count; ++i) {
            uint32_t len = 0U;
            if (i < 17U) {
                len = boundary_lengths[i];
            } else {
                const uint64_t r = bench_splitmix64(&rng);
                if ((r & 7U) == 0U) {
                    len = boundary_lengths[(r >> 3U) % 17U];
                } else {
                    len = (uint32_t)(r % 129U);
                }
            }
            ctx->offsets[i] = total_bytes;
            ctx->lengths[i] = len;
            total_bytes += len;
        }
        ctx->buffer_bytes = total_bytes;
        ctx->total_input_bytes = total_bytes;
    } else {
        uint64_t total_bytes = 0U;
        if (!bench_mul_u64(msg_count, msg_len, &total_bytes) || total_bytes > SIZE_MAX) {
            free(ctx);
            snprintf(err, err_size, "SHA-256 input size overflow");
            return false;
        }
        ctx->buffer_bytes = total_bytes;
        ctx->total_input_bytes = total_bytes;
    }

    ctx->aligned_buffer_bytes = ctx->buffer_bytes == 0U
        ? 4U : ((ctx->buffer_bytes + 3U) & ~3ULL);
    if (ctx->aligned_buffer_bytes > SIZE_MAX) {
        free(ctx->offsets);
        free(ctx->lengths);
        free(ctx);
        snprintf(err, err_size, "SHA-256 aligned buffer overflow");
        return false;
    }
    ctx->buffer = calloc(1U, (size_t)ctx->aligned_buffer_bytes);
    ctx->ref_digests = malloc((size_t)out_bytes);
    if (ctx->buffer == NULL || ctx->ref_digests == NULL) {
        free(ctx->buffer);
        free(ctx->ref_digests);
        free(ctx->offsets);
        free(ctx->lengths);
        free(ctx);
        snprintf(err, err_size, "SHA-256 buffer allocation failed");
        return false;
    }

    uint64_t w = 0U;
    for (; w + 8U <= ctx->buffer_bytes; w += 8U) {
        const uint64_t v = bench_splitmix64(&rng);
        memcpy(ctx->buffer + (size_t)w, &v, 8U);
    }
    if (w < ctx->buffer_bytes) {
        const uint64_t v = bench_splitmix64(&rng);
        memcpy(ctx->buffer + (size_t)w, &v, (size_t)(ctx->buffer_bytes - w));
    }

    /* Reference digests via pure-integer native-single FIPS 180-4 SHA-256. */
    if (variable) {
        for (uint64_t i = 0U; i < msg_count; ++i) {
            const uint64_t len = ctx->lengths[i];
            const uint8_t *msg = len > 0U ? (ctx->buffer + (size_t)ctx->offsets[i]) : NULL;
            (void)sulfur_sha256_single(msg, len, &ctx->ref_digests[i]);
        }
    } else {
        for (uint64_t i = 0U; i < msg_count; ++i) {
            (void)sulfur_sha256_single(ctx->buffer + (size_t)(i * msg_len), msg_len,
                                       &ctx->ref_digests[i]);
        }
    }

    if (variable) {
        snprintf(info->description, sizeof(info->description),
                 "%llu variable-length messages (0..128B, total=%llu B)",
                 (unsigned long long)msg_count, (unsigned long long)ctx->total_input_bytes);
    } else {
        snprintf(info->description, sizeof(info->description),
                 "%llu fixed %uB messages (total=%llu B)",
                 (unsigned long long)msg_count, msg_len,
                 (unsigned long long)ctx->total_input_bytes);
    }
    /* SHA-256 is strictly integer-only regardless of --precision. */
    snprintf(info->precision_label, sizeof(info->precision_label), "u32");
    info->primary_work = (double)msg_count * 1.0e-6;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "MHash/s");
    info->secondary_work = (double)ctx->total_input_bytes * 1.0e-9;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "GB/s");
    info->input_host_bytes = ctx->total_input_bytes;
    info->output_host_bytes = out_bytes;
    *bench_ctx = ctx;
    return true;
}

static void sha256_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    sha256_bench_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->digests);
    free(be->chunk_msg_buf);
    free(be->chunk_meta);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        for (size_t i = 0U; i < 3U; ++i) {
            raw_vk_buffer_destroy(be->vk, be->vk_bufs[i]);
        }
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        for (size_t i = 0U; i < 3U; ++i) {
            sulfur_buffer_destroy(be->sc_bufs[i]);
        }
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool sha256_plan_gpu_buffers(const sha256_bench_ctx *ctx, sha256_bench_be *be,
                                    uint64_t max_storage_range, uint32_t max_wg_x,
                                    uint32_t max_wg_y)
{
    be->max_wg_x = max_wg_x;
    be->max_wg_y = max_wg_y;
    const uint64_t range_cap = max_storage_range < (uint64_t)(UINT32_MAX - 4U)
        ? max_storage_range : (uint64_t)(UINT32_MAX - 4U);
    if (range_cap < 1024U) {
        return false;
    }

    if (!ctx->variable_mode) {
        be->fixed_stride = ((uint64_t)ctx->fixed_length + 3U) & ~3ULL;
        if (be->fixed_stride > range_cap) {
            return false;
        }
        uint64_t max_msgs_in = range_cap / be->fixed_stride;
        uint64_t max_msgs_out = range_cap / sizeof(sulfur_sha256_digest);
        uint64_t cap = ctx->message_count;
        if (cap > max_msgs_in) cap = max_msgs_in;
        if (cap > max_msgs_out) cap = max_msgs_out;
        if (cap > UINT32_MAX) cap = UINT32_MAX;
        if (cap == 0U) {
            return false;
        }
        be->chunk_max_msgs = cap;
        be->chunk_msg_bytes = cap * be->fixed_stride;
        be->chunk_meta_bytes = sizeof(bench_sha256_meta);
        be->chunk_out_bytes = cap * sizeof(sulfur_sha256_digest);
        if (be->fixed_stride != ctx->fixed_length) {
            be->chunk_msg_buf = calloc(1U, (size_t)be->chunk_msg_bytes);
            if (be->chunk_msg_buf == NULL) {
                return false;
            }
        }
        be->chunk_meta = calloc(1U, sizeof(bench_sha256_meta));
        return be->chunk_meta != NULL;
    }

    /* Variable-length mode: single-shot if entire buffer & metadata fit in range_cap, else chunked. */
    const uint64_t total_meta_bytes = ctx->message_count * sizeof(bench_sha256_meta);
    const uint64_t total_out_bytes = ctx->message_count * sizeof(sulfur_sha256_digest);
    if (ctx->aligned_buffer_bytes <= range_cap &&
        total_meta_bytes <= range_cap &&
        total_out_bytes <= range_cap &&
        ctx->message_count <= UINT32_MAX) {
        be->chunk_max_msgs = ctx->message_count;
        be->chunk_msg_bytes = ctx->aligned_buffer_bytes;
        be->chunk_meta_bytes = total_meta_bytes;
        be->chunk_out_bytes = total_out_bytes;
        be->chunk_meta = malloc((size_t)total_meta_bytes);
        if (be->chunk_meta == NULL) {
            return false;
        }
        for (uint64_t i = 0U; i < ctx->message_count; ++i) {
            be->chunk_meta[i].offset = (uint32_t)ctx->offsets[i];
            be->chunk_meta[i].length = (uint32_t)ctx->lengths[i];
        }
        return true;
    }

    const uint64_t msg_cap = range_cap < (64ULL * 1024ULL * 1024ULL)
        ? (range_cap & ~3ULL) : (64ULL * 1024ULL * 1024ULL);
    uint64_t max_msgs = range_cap / sizeof(sulfur_sha256_digest);
    if (max_msgs > (2ULL * 1024ULL * 1024ULL)) {
        max_msgs = 2ULL * 1024ULL * 1024ULL;
    }
    if (max_msgs > ctx->message_count) {
        max_msgs = ctx->message_count;
    }
    if (max_msgs == 0U || msg_cap < 256U) {
        return false;
    }
    be->chunk_max_msgs = max_msgs;
    be->chunk_msg_bytes = msg_cap;
    be->chunk_meta_bytes = max_msgs * sizeof(bench_sha256_meta);
    be->chunk_out_bytes = max_msgs * sizeof(sulfur_sha256_digest);
    be->chunk_msg_buf = malloc((size_t)msg_cap);
    be->chunk_meta = malloc((size_t)be->chunk_meta_bytes);
    return be->chunk_msg_buf != NULL && be->chunk_meta != NULL;
}

static bool sha256_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const sha256_bench_ctx *ctx = raw_ctx;
    sha256_bench_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        return false;
    }
    const uint64_t out_bytes = ctx->message_count * sizeof(sulfur_sha256_digest);
    be->digests = malloc((size_t)out_bytes);
    if (be->digests == NULL) {
        sha256_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "digest output allocation failed");
        return false;
    }
    init_info->host_bytes = out_bytes;

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->pool = bench_pool_create(ctx->cfg.threads);
        if (be->pool == NULL) {
            sha256_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "thread pool creation failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, false, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (!sha256_plan_gpu_buffers(ctx, be, vinfo.max_storage_range,
                                         vinfo.max_workgroups[0], vinfo.max_workgroups[1])) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "SHA-256 buffers exceed Vulkan device limits");
                return false;
            }
            const uint64_t sizes[3] = {
                be->chunk_msg_bytes, be->chunk_meta_bytes, be->chunk_out_bytes
            };
            for (size_t i = 0U; i < 3U; ++i) {
                if (!raw_vk_buffer_create(be->vk, sizes[i], true, &be->vk_bufs[i])) {
                    sha256_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "raw Vulkan buffer creation failed");
                    return false;
                }
            }
            if (!raw_vk_pipeline_create(be->vk, bench_sha256_spirv, sizeof(bench_sha256_spirv),
                                        3U, (uint32_t)sizeof(bench_sha256_push), &be->vk_pipe)) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan pipeline creation failed");
                return false;
            }
        } else {
            sulfur_device_info sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, false, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (!sha256_plan_gpu_buffers(ctx, be, sinfo.limits.max_storage_buffer_range,
                                         sinfo.limits.max_workgroup_count[0],
                                         sinfo.limits.max_workgroup_count[1])) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "SHA-256 buffers exceed Sulfur device limits");
                return false;
            }
            const uint64_t sizes[3] = {
                be->chunk_msg_bytes, be->chunk_meta_bytes, be->chunk_out_bytes
            };
            for (size_t i = 0U; i < 3U; ++i) {
                if (!sulfur_bench_buffer_create(be->sc, sizes[i], &be->sc_bufs[i])) {
                    sha256_cleanup_backend(raw_ctx, backend, be);
                    snprintf(skip_reason, skip_size, "Sulfur compute buffer creation failed");
                    return false;
                }
            }
            const sulfur_compute_binding_desc descs[3] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {256U, 1U, 1U};
            if (!sulfur_bench_pipeline_create(be->sc, bench_sha256_spirv,
                                              sizeof(bench_sha256_spirv), descs, 3U,
                                              (uint32_t)sizeof(bench_sha256_push), local, 0U,
                                              false, &be->sc_pipe)) {
                sha256_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur compute pipeline creation failed");
                return false;
            }
        }
        init_info->device_bytes = be->chunk_msg_bytes + be->chunk_meta_bytes + be->chunk_out_bytes;
        if (be->chunk_msg_buf != NULL) {
            init_info->host_bytes += be->chunk_msg_bytes;
        }
        init_info->host_bytes += be->chunk_meta_bytes;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            sha256_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }
    *be_ctx = be;
    return true;
}

static bool sha256_gpu_dispatch_chunk(bench_backend_id backend, sha256_bench_be *be,
                                      const void *msg_ptr, uint64_t msg_bytes,
                                      const bench_sha256_meta *meta_ptr, uint64_t meta_bytes,
                                      sulfur_sha256_digest *out_ptr, uint32_t chunk_msgs,
                                      const bench_sha256_push *push, bench_run_timing *timing,
                                      char *err, size_t err_size)
{
    uint32_t wg[3] = {1U, 1U, 1U};
    if (!sha256_dispatch_2d(chunk_msgs, be->max_wg_x, be->max_wg_y, wg)) {
        snprintf(err, err_size, "SHA-256 dispatch dimensions exceed device limit");
        return false;
    }
    const uint64_t out_bytes = (uint64_t)chunk_msgs * sizeof(sulfur_sha256_digest);

    if (backend == BENCH_BACKEND_RAW_VULKAN) {
        if (!raw_vk_upload(be->vk, be->vk_bufs[0], msg_ptr, msg_bytes, &timing->upload_s) ||
            !raw_vk_upload(be->vk, be->vk_bufs[1], meta_ptr, meta_bytes, &timing->upload_s)) {
            snprintf(err, err_size, "raw Vulkan upload failed");
            return false;
        }
        raw_vk_buffer *bufs[3] = {be->vk_bufs[0], be->vk_bufs[1], be->vk_bufs[2]};
        const raw_vk_dispatch_step step = {
            .pipeline = be->vk_pipe,
            .buffers = bufs,
            .buffer_count = 3U,
            .push_constants = push,
            .push_constant_size = (uint32_t)sizeof(*push),
            .workgroups = {wg[0], wg[1], wg[2]},
        };
        if (!raw_vk_execute_steps(be->vk, &step, 1U,
                                  &timing->compute_host_s, &timing->compute_device_s)) {
            snprintf(err, err_size, "raw Vulkan SHA-256 dispatch failed");
            return false;
        }
        timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
        if (!raw_vk_readback(be->vk, be->vk_bufs[2], out_ptr, out_bytes, &timing->readback_s)) {
            snprintf(err, err_size, "raw Vulkan readback failed");
            return false;
        }
        return true;
    }

    if (!sulfur_bench_upload(be->sc, be->sc_bufs[0], msg_ptr, msg_bytes, &timing->upload_s) ||
        !sulfur_bench_upload(be->sc, be->sc_bufs[1], meta_ptr, meta_bytes, &timing->upload_s)) {
        snprintf(err, err_size, "Sulfur compute upload failed");
        return false;
    }
    sulfur_buffer *bufs[3] = {be->sc_bufs[0], be->sc_bufs[1], be->sc_bufs[2]};
    const uint64_t sizes[3] = {msg_bytes, meta_bytes, out_bytes};
    const sulfur_bench_step step = {
        .pipe = &be->sc_pipe,
        .buffers = bufs,
        .sizes = sizes,
        .buffer_count = 3U,
        .push_constants = push,
        .push_constant_size = (uint32_t)sizeof(*push),
        .workgroups = {wg[0], wg[1], wg[2]},
    };
    if (!sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                    &timing->compute_device_s, &timing->has_device_time)) {
        snprintf(err, err_size, "Sulfur compute SHA-256 dispatch failed");
        return false;
    }
    if (!sulfur_bench_readback(be->sc, be->sc_bufs[2], out_ptr, out_bytes, &timing->readback_s)) {
        snprintf(err, err_size, "Sulfur compute readback failed");
        return false;
    }
    return true;
}

static bool sha256_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                            bench_run_timing *timing, char *err, size_t err_size)
{
    const sha256_bench_ctx *ctx = raw_ctx;
    sha256_bench_be *be = raw_be;
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE) {
        sha256_mt_arg arg = {ctx, be->digests};
        sha256_mt_worker(&arg, 0U, ctx->message_count, 0U);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (backend == BENCH_BACKEND_NATIVE_MULTI) {
        sha256_mt_arg arg = {ctx, be->digests};
        bench_pool_parallel_for(be->pool, ctx->message_count, sha256_mt_worker, &arg);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (!ctx->variable_mode) {
            uint64_t idx = 0U;
            while (idx < ctx->message_count) {
                uint64_t n = ctx->message_count - idx;
                if (n > be->chunk_max_msgs) {
                    n = be->chunk_max_msgs;
                }
                const void *msg_ptr = NULL;
                const uint64_t msg_bytes = n * be->fixed_stride;
                if (be->chunk_msg_buf != NULL) {
                    memset(be->chunk_msg_buf, 0, (size_t)msg_bytes);
                    for (uint64_t k = 0U; k < n; ++k) {
                        memcpy(be->chunk_msg_buf + (size_t)(k * be->fixed_stride),
                               ctx->buffer + (size_t)((idx + k) * ctx->fixed_length),
                               ctx->fixed_length);
                    }
                    msg_ptr = be->chunk_msg_buf;
                } else {
                    msg_ptr = ctx->buffer + (size_t)(idx * ctx->fixed_length);
                }
                const bench_sha256_push push = {
                    .message_count = (uint32_t)n,
                    .fixed_length = ctx->fixed_length,
                    .fixed_stride = (uint32_t)be->fixed_stride,
                    .mode = 0U,
                };
                if (!sha256_gpu_dispatch_chunk(backend, be, msg_ptr, msg_bytes,
                                               be->chunk_meta, sizeof(bench_sha256_meta),
                                               be->digests + idx, (uint32_t)n,
                                               &push, timing, err, err_size)) {
                    return false;
                }
                idx += n;
            }
        } else if (be->chunk_msg_buf == NULL) {
            const bench_sha256_push push = {
                .message_count = (uint32_t)ctx->message_count,
                .fixed_length = 0U,
                .fixed_stride = 0U,
                .mode = 1U,
            };
            if (!sha256_gpu_dispatch_chunk(backend, be, ctx->buffer, ctx->aligned_buffer_bytes,
                                           be->chunk_meta, be->chunk_meta_bytes,
                                           be->digests, (uint32_t)ctx->message_count,
                                           &push, timing, err, err_size)) {
                return false;
            }
        } else {
            uint64_t idx = 0U;
            while (idx < ctx->message_count) {
                const uint64_t start = idx;
                uint64_t pos = 0U;
                while (idx < ctx->message_count && (idx - start) < be->chunk_max_msgs) {
                    const uint64_t len = ctx->lengths[idx];
                    if (idx > start && pos + len > be->chunk_msg_bytes - 4U) {
                        break;
                    }
                    be->chunk_meta[idx - start].offset = (uint32_t)pos;
                    be->chunk_meta[idx - start].length = (uint32_t)len;
                    if (len > 0U) {
                        memcpy(be->chunk_msg_buf + (size_t)pos,
                               ctx->buffer + (size_t)ctx->offsets[idx],
                               (size_t)len);
                        pos += len;
                    }
                    ++idx;
                }
                const uint64_t n = idx - start;
                const uint64_t aligned = pos == 0U ? 4U : ((pos + 3U) & ~3ULL);
                memset(be->chunk_msg_buf + (size_t)pos, 0, (size_t)(aligned - pos));
                const bench_sha256_push push = {
                    .message_count = (uint32_t)n,
                    .fixed_length = 0U,
                    .fixed_stride = 0U,
                    .mode = 1U,
                };
                if (!sha256_gpu_dispatch_chunk(backend, be, be->chunk_msg_buf, aligned,
                                               be->chunk_meta, n * sizeof(bench_sha256_meta),
                                               be->digests + start, (uint32_t)n,
                                               &push, timing, err, err_size)) {
                    return false;
                }
            }
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        sulfur_status st;
        if (ctx->variable_mode) {
            st = sulfur_sha256_batch_variable(be->math_ctx, ctx->buffer, ctx->buffer_bytes,
                                              ctx->offsets, ctx->lengths,
                                              ctx->message_count, be->digests);
        } else {
            st = sulfur_sha256_batch_fixed(be->math_ctx, ctx->buffer,
                                           ctx->message_count, ctx->fixed_length, be->digests);
        }
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_sha256: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void sha256_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_verify_info *out)
{
    (void)backend;
    const sha256_bench_ctx *ctx = raw_ctx;
    const sha256_bench_be *be = raw_be;
    for (uint64_t i = 0U; i < ctx->message_count; ++i) {
        if (memcmp(be->digests[i].bytes, ctx->ref_digests[i].bytes, 32U) != 0) {
            out->passed = false;
            snprintf(out->summary, sizeof(out->summary),
                     "digest mismatch at message %llu of %llu",
                     (unsigned long long)i, (unsigned long long)ctx->message_count);
            return;
        }
    }
    out->passed = true;
    snprintf(out->summary, sizeof(out->summary), "exact (%llu 256-bit digests)",
             (unsigned long long)ctx->message_count);
}

static void sha256_destroy(void *raw_ctx)
{
    sha256_bench_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->buffer);
    free(ctx->offsets);
    free(ctx->lengths);
    free(ctx->ref_digests);
    free(ctx);
}

const bench_descriptor *bench_sha256_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "sha256",
        .title = "Batched Integer-Only SHA-256 Hashing (FIPS 180-4)",
        .discipline = "Parallel Algorithms",
        .size_summary = "small=10k, medium=100k, large=1M, extreme=10M messages",
        .prepare = sha256_prepare,
        .init_backend = sha256_init_backend,
        .run_once = sha256_run_once,
        .verify = sha256_verify,
        .cleanup_backend = sha256_cleanup_backend,
        .destroy = sha256_destroy,
    };
    return &desc;
}
