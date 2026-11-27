#include "sulfur/math/hash.h"
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/hash/sha256.inc"

static const uint32_t SHA256_K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

static uint32_t sha256_rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

static uint32_t sha256_load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) |
           ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U)  |
           ((uint32_t)p[3]);
}

static void sha256_store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24U);
    p[1] = (uint8_t)(v >> 16U);
    p[2] = (uint8_t)(v >> 8U);
    p[3] = (uint8_t)(v);
}

static void sha256_compress_block(uint32_t state[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (uint32_t i = 0U; i < 16U; ++i) {
        w[i] = sha256_load_be32(block + (size_t)i * 4U);
    }
    for (uint32_t i = 16U; i < 64U; ++i) {
        const uint32_t s0 = sha256_rotr(w[i - 15U], 7U) ^
                            sha256_rotr(w[i - 15U], 18U) ^
                            (w[i - 15U] >> 3U);
        const uint32_t s1 = sha256_rotr(w[i - 2U], 17U) ^
                            sha256_rotr(w[i - 2U], 19U) ^
                            (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    for (uint32_t i = 0U; i < 64U; ++i) {
        const uint32_t s1 = sha256_rotr(e, 6U) ^ sha256_rotr(e, 11U) ^ sha256_rotr(e, 25U);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + s1 + ch + SHA256_K[i] + w[i];
        const uint32_t s0 = sha256_rotr(a, 2U) ^ sha256_rotr(a, 13U) ^ sha256_rotr(a, 22U);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void sha256_compute_native(const uint8_t *data, uint64_t length, sulfur_sha256_digest *out)
{
    uint32_t state[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };

    uint64_t full_blocks = length >> 6U;
    uint64_t offset = 0U;
    for (uint64_t b = 0U; b < full_blocks; ++b) {
        sha256_compress_block(state, data + (size_t)offset);
        offset += 64U;
    }

    uint8_t tail[64];
    memset(tail, 0, sizeof(tail));
    const uint64_t rem = length - offset;
    if (rem > 0U) {
        memcpy(tail, data + (size_t)offset, (size_t)rem);
    }
    tail[rem] = 0x80U;
    if (rem >= 56U) {
        sha256_compress_block(state, tail);
        memset(tail, 0, sizeof(tail));
    }

    const uint64_t bit_len = length << 3U;
    sha256_store_be32(tail + 56U, (uint32_t)(bit_len >> 32U));
    sha256_store_be32(tail + 60U, (uint32_t)(bit_len));
    sha256_compress_block(state, tail);

    for (uint32_t i = 0U; i < 8U; ++i) {
        sha256_store_be32(out->bytes + (size_t)i * 4U, state[i]);
    }
}

typedef struct sha256_push {
    uint32_t message_count;
    uint32_t fixed_length;
    uint32_t fixed_stride;
    uint32_t mode;
} sha256_push;

static_assert(sizeof(sha256_push) == 16U, "sha256_push size");

typedef struct sha256_meta_entry {
    uint32_t offset;
    uint32_t length;
} sha256_meta_entry;

static_assert(sizeof(sha256_meta_entry) == 8U, "sha256_meta_entry size");

typedef struct sha256_partition_state {
    uint32_t fixed_length;
    uint32_t fixed_stride;
    uint32_t mode;
} sha256_partition_state;

static sulfur_status sha256_partition(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    const sha256_partition_state *state = user;
    if (state == NULL || size != sizeof(sha256_push) || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (state->mode == 0U && (uint64_t)count * (uint64_t)state->fixed_stride > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *(sha256_push *)push = (sha256_push){
        .message_count = count,
        .fixed_length = state->fixed_length,
        .fixed_stride = state->fixed_stride,
        .mode = state->mode,
    };
    const uint32_t groups = (count - 1U) / 256U + 1U;
    workgroups[0] = groups > 65535U ? 65535U : groups;
    workgroups[1] = (groups - 1U) / workgroups[0] + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sha256_get_program(sulfur_math_context *context,
                                        sulfur_compute_program **program)
{
    static const sulfur_compute_binding_desc bindings[3] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    const sulfur_compute_program_desc desc = {
        .spirv = sulfur_math_sha256_spirv,
        .spirv_size = sizeof(sulfur_math_sha256_spirv),
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = 3U,
        .push_constant_size = (uint32_t)sizeof(sha256_push),
        .local_size = {256U, 1U, 1U},
    };
    return sulfur_math_get_program(context, SULFUR_MATH_PROG_SHA256, &desc, program);
}

sulfur_status sulfur_sha256_single(const void *data, uint64_t length,
                                   sulfur_sha256_digest *out)
{
    if (out == NULL || (length > 0U && data == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (length > (UINT64_MAX >> 3U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sha256_compute_native((const uint8_t *)data, length, out);
    return SULFUR_STATUS_SUCCESS;
}

typedef struct sha256_native_ctx {
    const uint8_t *buffer;
    const uint64_t *offsets;
    const uint64_t *lengths;
    uint64_t fixed_length;
    sulfur_sha256_digest *digests_out;
    bool variable;
} sha256_native_ctx;

static void sha256_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const sha256_native_ctx *c = user;
    if (c->variable) {
        for (uint64_t i = begin; i < end; ++i) {
            const uint8_t *msg = c->lengths[i] > 0U ? (c->buffer + (size_t)c->offsets[i]) : NULL;
            sha256_compute_native(msg, c->lengths[i], &c->digests_out[i]);
        }
    } else {
        for (uint64_t i = begin; i < end; ++i) {
            sha256_compute_native(c->buffer + (size_t)(i * c->fixed_length),
                                  c->fixed_length, &c->digests_out[i]);
        }
    }
}

sulfur_status sulfur_sha256_batch_fixed(sulfur_math_context *context,
                                        const void *messages,
                                        uint64_t message_count,
                                        uint64_t message_length,
                                        sulfur_sha256_digest *digests_out)
{
    if (digests_out == NULL || message_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (message_length > (UINT64_MAX >> 3U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t total_in_bytes = 0U;
    uint64_t total_out_bytes = 0U;
    if (!sulfur_math_mul_u64(message_count, message_length, &total_in_bytes) ||
        total_in_bytes > SIZE_MAX ||
        !sulfur_math_mul_u64(message_count, sizeof(sulfur_sha256_digest), &total_out_bytes) ||
        total_out_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (total_in_bytes > 0U && messages == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (total_in_bytes > 0U &&
        sulfur_math_ranges_overlap(messages, total_in_bytes, digests_out, total_out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t blocks_per_msg = ((message_length + 8U) >> 6U) + 1U;
    const double work_ops = (double)message_count * (double)blocks_per_msg * 512.0;
    const uint64_t transfer_bytes = total_in_bytes + total_out_bytes;

    if (message_length == 0U) {
        const double native_started = sulfur_math_now();
        sulfur_sha256_digest empty_digest;
        sha256_compute_native(NULL, 0U, &empty_digest);
        for (uint64_t i = 0U; i < message_count; ++i) {
            digests_out[i] = empty_digest;
        }
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_HASH, false,
                                  work_ops, transfer_bytes,
                                  sulfur_math_now() - native_started);
        return SULFUR_STATUS_SUCCESS;
    }

    const double op_started = sulfur_math_now();
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_HASH, 0U, SULFUR_MATH_U32, message_count, message_length);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, message_count >= 256U,
        message_length <= UINT32_MAX - 8U, reason, sizeof(reason));
    const char *excl = NULL;
    if (context != NULL && message_length <= UINT32_MAX - 8U &&
        strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
        sulfur_compute_program *program = NULL;
        sulfur_status status = sha256_get_program(context, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint64_t stride = (message_length + 3U) & ~3ULL;
            uint8_t *padded = NULL;
            const void *input_ptr = messages;
            bool pack_ok = true;
            if (stride != message_length) {
                uint64_t padded_bytes = 0U;
                if (!sulfur_math_mul_u64(message_count, stride, &padded_bytes) ||
                    padded_bytes > SIZE_MAX) {
                    pack_ok = false;
                } else {
                    padded = calloc(1U, (size_t)padded_bytes);
                    if (padded == NULL) {
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    const uint8_t *src = messages;
                    for (uint64_t i = 0U; i < message_count; ++i) {
                        memcpy(padded + (size_t)(i * stride),
                               src + (size_t)(i * message_length),
                               (size_t)message_length);
                    }
                    input_ptr = padded;
                }
            }
            if (pack_ok && stride <= UINT32_MAX) {
                const sha256_meta_entry dummy_meta = {0U, 0U};
                const sulfur_scheduler_binding bindings[3] = {
                    {.binding = 0U, .input = input_ptr, .bytes_per_element = stride},
                    {.binding = 1U, .input = &dummy_meta, .shared_bytes = sizeof(dummy_meta)},
                    {.binding = 2U, .output = digests_out,
                     .bytes_per_element = sizeof(sulfur_sha256_digest)},
                };
                sha256_partition_state state = {
                    .fixed_length = (uint32_t)message_length,
                    .fixed_stride = (uint32_t)stride,
                    .mode = 0U,
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = message_count,
                    .bindings = bindings,
                    .binding_count = 3U,
                    .partition = sha256_partition,
                    .user = &state,
                    .profile_key = 0x53484132ULL ^ (message_length << 8U),
                };
                sulfur_math_begin_operation(context);
                status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_HASH, false,
                                                       work_ops, transfer_bytes, &workload);
                free(padded);
                if (status == SULFUR_STATUS_SUCCESS) {
                    sulfur_math_end_operation(context, op_started);
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005 ||
                                          context->last_diagnostics.partitions >
                                              context->last_diagnostics.participating_devices;
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_observe_strategy(
                        context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                        rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                    return SULFUR_STATUS_SUCCESS;
                }
                sulfur_math_end_operation(context, op_started);
                if (status != SULFUR_STATUS_UNSUPPORTED) {
                    return status;
                }
            } else {
                free(padded);
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled SHA-256 execution unsupported";
    }

    const double native_started = sulfur_math_now();
    sha256_native_ctx nctx = {
        .buffer = messages,
        .fixed_length = message_length,
        .digests_out = digests_out,
        .variable = false,
    };
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && message_count >= 256U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), message_count, 128U, sha256_native_slice, &nctx);
    } else {
        sha256_native_slice(&nctx, 0U, message_count, 0U);
    }
    const double elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_HASH, false, work_ops,
                                 transfer_bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sha256_batch_variable(sulfur_math_context *context,
                                           const void *buffer,
                                           uint64_t buffer_bytes,
                                           const uint64_t *offsets,
                                           const uint64_t *lengths,
                                           uint64_t message_count,
                                           sulfur_sha256_digest *digests_out)
{
    if (offsets == NULL || lengths == NULL || digests_out == NULL || message_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (buffer_bytes > 0U && buffer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t total_out_bytes = 0U;
    uint64_t meta_bytes = 0U;
    if (!sulfur_math_mul_u64(message_count, sizeof(sulfur_sha256_digest), &total_out_bytes) ||
        total_out_bytes > SIZE_MAX ||
        !sulfur_math_mul_u64(message_count, sizeof(uint64_t), &meta_bytes) ||
        meta_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if ((buffer_bytes > 0U &&
         sulfur_math_ranges_overlap(buffer, buffer_bytes, digests_out, total_out_bytes)) ||
        sulfur_math_ranges_overlap(offsets, meta_bytes, digests_out, total_out_bytes) ||
        sulfur_math_ranges_overlap(lengths, meta_bytes, digests_out, total_out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    uint64_t total_blocks = 0U;
    uint64_t total_msg_bytes = 0U;
    uint64_t max_len = 0U;
    for (uint64_t i = 0U; i < message_count; ++i) {
        const uint64_t off = offsets[i];
        const uint64_t len = lengths[i];
        if (len > (UINT64_MAX >> 3U) || off > buffer_bytes || len > buffer_bytes - off) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        total_blocks += ((len + 8U) >> 6U) + 1U;
        total_msg_bytes += len;
        if (len > max_len) {
            max_len = len;
        }
    }

    const double work_ops = (double)total_blocks * 512.0;
    const uint64_t transfer_bytes = buffer_bytes + message_count * sizeof(sha256_meta_entry) +
                                    total_out_bytes;
    const double op_started = sulfur_math_now();
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_HASH, 1U, SULFUR_MATH_U32, message_count, total_blocks);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, message_count >= 256U,
        max_len <= UINT32_MAX - 8U, reason, sizeof(reason));
    const char *excl = NULL;

    if (context != NULL && max_len <= UINT32_MAX - 8U &&
        strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
        sulfur_compute_program *program = NULL;
        sulfur_status status = sha256_get_program(context, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            /* Direct single-shot path when buffer fits in 32-bit byte addressing. */
            if (buffer_bytes <= (uint64_t)(UINT32_MAX - 4U)) {
                const uint64_t aligned_bytes = buffer_bytes == 0U
                    ? 4U : ((buffer_bytes + 3U) & ~3ULL);
                uint8_t *padded_buf = NULL;
                const void *buf_ptr = buffer;
                if (buffer_bytes == 0U || aligned_bytes != buffer_bytes) {
                    padded_buf = calloc(1U, (size_t)aligned_bytes);
                    if (padded_buf == NULL) {
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    if (buffer_bytes > 0U) {
                        memcpy(padded_buf, buffer, (size_t)buffer_bytes);
                    }
                    buf_ptr = padded_buf;
                }
                sha256_meta_entry *meta = malloc((size_t)(message_count * sizeof(*meta)));
                if (meta == NULL) {
                    free(padded_buf);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                for (uint64_t i = 0U; i < message_count; ++i) {
                    meta[i].offset = (uint32_t)offsets[i];
                    meta[i].length = (uint32_t)lengths[i];
                }
                const sulfur_scheduler_binding bindings[3] = {
                    {.binding = 0U, .input = buf_ptr, .shared_bytes = aligned_bytes},
                    {.binding = 1U, .input = meta, .bytes_per_element = sizeof(sha256_meta_entry)},
                    {.binding = 2U, .output = digests_out,
                     .bytes_per_element = sizeof(sulfur_sha256_digest)},
                };
                sha256_partition_state state = {
                    .fixed_length = 0U,
                    .fixed_stride = 0U,
                    .mode = 1U,
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = message_count,
                    .bindings = bindings,
                    .binding_count = 3U,
                    .partition = sha256_partition,
                    .user = &state,
                    .profile_key = 0x53484132ULL ^ 0x10000ULL,
                };
                sulfur_math_begin_operation(context);
                status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_HASH, false,
                                                       work_ops, transfer_bytes, &workload);
                free(meta);
                free(padded_buf);
                if (status == SULFUR_STATUS_SUCCESS) {
                    sulfur_math_end_operation(context, op_started);
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005 ||
                                          context->last_diagnostics.partitions >
                                              context->last_diagnostics.participating_devices;
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_observe_strategy(
                        context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                        rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                    return SULFUR_STATUS_SUCCESS;
                }
                sulfur_math_end_operation(context, op_started);
                if (status != SULFUR_STATUS_UNSUPPORTED) {
                    return status;
                }
            }

            /* Chunked variable-length fallback for huge buffers exceeding single storage range. */
            const uint64_t chunk_byte_cap = 64ULL * 1024ULL * 1024ULL;
            if (max_len <= chunk_byte_cap && total_msg_bytes > chunk_byte_cap) {
                uint8_t *chunk_buf = malloc((size_t)(chunk_byte_cap + 4U));
                sha256_meta_entry *chunk_meta = NULL;
                uint64_t chunk_meta_cap = 0U;
                if (chunk_buf == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                sulfur_math_begin_operation(context);
                sulfur_status chunk_status = SULFUR_STATUS_SUCCESS;
                uint64_t idx = 0U;
                while (idx < message_count && chunk_status == SULFUR_STATUS_SUCCESS) {
                    uint64_t start = idx;
                    uint64_t used_bytes = 0U;
                    while (idx < message_count) {
                        const uint64_t len = lengths[idx];
                        if (idx > start && used_bytes + len > chunk_byte_cap) {
                            break;
                        }
                        used_bytes += len;
                        ++idx;
                    }
                    const uint64_t chunk_count = idx - start;
                    if (chunk_count > chunk_meta_cap) {
                        sha256_meta_entry *grown = realloc(
                            chunk_meta, (size_t)(chunk_count * sizeof(*grown)));
                        if (grown == NULL) {
                            chunk_status = SULFUR_STATUS_ALLOCATION_FAILED;
                            break;
                        }
                        chunk_meta = grown;
                        chunk_meta_cap = chunk_count;
                    }
                    uint64_t pos = 0U;
                    const uint8_t *src_bytes = buffer;
                    for (uint64_t k = 0U; k < chunk_count; ++k) {
                        const uint64_t len = lengths[start + k];
                        chunk_meta[k].offset = (uint32_t)pos;
                        chunk_meta[k].length = (uint32_t)len;
                        if (len > 0U) {
                            memcpy(chunk_buf + (size_t)pos,
                                   src_bytes + (size_t)offsets[start + k],
                                   (size_t)len);
                            pos += len;
                        }
                    }
                    const uint64_t aligned = pos == 0U ? 4U : ((pos + 3U) & ~3ULL);
                    memset(chunk_buf + (size_t)pos, 0, (size_t)(aligned - pos));

                    const sulfur_scheduler_binding bindings[3] = {
                        {.binding = 0U, .input = chunk_buf, .shared_bytes = aligned},
                        {.binding = 1U, .input = chunk_meta,
                         .bytes_per_element = sizeof(sha256_meta_entry)},
                        {.binding = 2U, .output = digests_out + start,
                         .bytes_per_element = sizeof(sulfur_sha256_digest)},
                    };
                    sha256_partition_state state = {.mode = 1U};
                    const sulfur_scheduler_workload workload = {
                        .program = program,
                        .element_count = chunk_count,
                        .bindings = bindings,
                        .binding_count = 3U,
                        .partition = sha256_partition,
                        .user = &state,
                        .profile_key = 0x53484132ULL ^ 0x20000ULL,
                    };
                    chunk_status = sulfur_math_execute_scheduled(
                        context, SULFUR_MATH_CLASS_HASH, false,
                        work_ops * ((double)chunk_count / (double)message_count),
                        aligned + chunk_count * (sizeof(sha256_meta_entry) +
                                                 sizeof(sulfur_sha256_digest)),
                        &workload);
                }
                free(chunk_meta);
                free(chunk_buf);
                sulfur_math_end_operation(context, op_started);
                if (chunk_status == SULFUR_STATUS_SUCCESS) {
                    return SULFUR_STATUS_SUCCESS;
                }
                if (chunk_status != SULFUR_STATUS_UNSUPPORTED) {
                    return chunk_status;
                }
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled variable SHA-256 execution unsupported";
    }

    const double native_started = sulfur_math_now();
    sha256_native_ctx nctx = {
        .buffer = buffer,
        .offsets = offsets,
        .lengths = lengths,
        .digests_out = digests_out,
        .variable = true,
    };
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && message_count >= 256U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), message_count, 128U, sha256_native_slice, &nctx);
    } else {
        sha256_native_slice(&nctx, 0U, message_count, 0U);
    }
    const double elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_HASH, false, work_ops,
                                 transfer_bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
    return SULFUR_STATUS_SUCCESS;
}
