#ifndef SULFUR_MATH_HASH_H
#define SULFUR_MATH_HASH_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_sha256_digest {
    uint8_t bytes[32];
} sulfur_sha256_digest;

typedef struct sulfur_sha256_stream {
    uint32_t state[8];
    uint64_t length;
    uint8_t block[64];
} sulfur_sha256_stream;

sulfur_status sulfur_sha256_init(sulfur_sha256_stream *stream);
sulfur_status sulfur_sha256_update(sulfur_sha256_stream *stream, const void *data, size_t size);
sulfur_status sulfur_sha256_finish(const sulfur_sha256_stream *stream, sulfur_sha256_digest *out);
sulfur_status sulfur_ed25519_verify(const uint8_t public_key[32], const uint8_t signature[64],
    const void *message, size_t size, bool *valid);

/*
 * Integer-only FIPS 180-4 SHA-256 hashing (single message, fixed-length batch, variable-length batch).
 *
 * Contract:
 * - Pure 32-bit integer arithmetic with exact big-endian digest byte order.
 * - Supports empty messages (length == 0), arbitrary byte offsets, and multi-block messages.
 * - Rejects NULL required pointers, zero message_count, out-of-range offsets/lengths, and
 *   overlapping input/output buffers in batch operations.
 */
sulfur_status sulfur_sha256_single(const void *data, uint64_t length,
                                   sulfur_sha256_digest *out);

sulfur_status sulfur_sha256_batch_fixed(sulfur_math_context *context,
                                        const void *messages,
                                        uint64_t message_count,
                                        uint64_t message_length,
                                        sulfur_sha256_digest *digests_out);

sulfur_status sulfur_sha256_batch_variable(sulfur_math_context *context,
                                           const void *buffer,
                                           uint64_t buffer_bytes,
                                           const uint64_t *offsets,
                                           const uint64_t *lengths,
                                           uint64_t message_count,
                                           sulfur_sha256_digest *digests_out);

#ifdef __cplusplus
}
#endif

#endif
