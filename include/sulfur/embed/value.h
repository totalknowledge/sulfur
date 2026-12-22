#ifndef SULFUR_EMBED_VALUE_H
#define SULFUR_EMBED_VALUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sulfur/device.h>
#include <sulfur/execution_policy.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_context sulfur_embed_context;
typedef struct sulfur_embed_value sulfur_embed_value;
typedef struct sulfur_embed_pair sulfur_embed_pair;
typedef struct sulfur_embed_owner sulfur_embed_owner;
typedef struct sulfur_embed_native_class sulfur_embed_native_class;

typedef enum sulfur_embed_value_kind {
    SULFUR_EMBED_NULL,
    SULFUR_EMBED_BOOL,
    SULFUR_EMBED_I64,
    SULFUR_EMBED_U64,
    SULFUR_EMBED_F64,
    SULFUR_EMBED_STRING,
    SULFUR_EMBED_BYTES,
    SULFUR_EMBED_ARRAY,
    SULFUR_EMBED_MAP,
    SULFUR_EMBED_BUFFER,
    SULFUR_EMBED_NATIVE_OBJECT,
    SULFUR_EMBED_RUNTIME_OBJECT,
    SULFUR_EMBED_CALLABLE,
} sulfur_embed_value_kind;

typedef enum sulfur_embed_element {
    SULFUR_EMBED_I8_ELEMENT,
    SULFUR_EMBED_U8_ELEMENT,
    SULFUR_EMBED_I16_ELEMENT,
    SULFUR_EMBED_U16_ELEMENT,
    SULFUR_EMBED_I32_ELEMENT,
    SULFUR_EMBED_U32_ELEMENT,
    SULFUR_EMBED_I64_ELEMENT,
    SULFUR_EMBED_U64_ELEMENT,
    SULFUR_EMBED_F32_ELEMENT,
    SULFUR_EMBED_F64_ELEMENT,
} sulfur_embed_element;

typedef enum sulfur_embed_byte_order {
    SULFUR_EMBED_NATIVE_ENDIAN,
    SULFUR_EMBED_LITTLE_ENDIAN,
    SULFUR_EMBED_BIG_ENDIAN,
} sulfur_embed_byte_order;

#define SULFUR_EMBED_MAX_DIMENSIONS 32U

typedef struct sulfur_embed_buffer {
    void *data;
    size_t size;
    size_t offset;
    sulfur_embed_element element;
    sulfur_embed_byte_order byte_order;
    size_t alignment;
    size_t dimensions;
    const size_t *shape;
    const ptrdiff_t *strides;
    bool writable;
} sulfur_embed_buffer;

struct sulfur_embed_value {
    sulfur_embed_value_kind kind;
    union {
        bool boolean;
        int64_t i64;
        uint64_t u64;
        double f64;
        struct { const char *data; size_t size; } string;
        struct { const void *data; size_t size; } bytes;
        struct { const sulfur_embed_value *items; size_t count; } array;
        struct { const sulfur_embed_pair *items; size_t count; } map;
        sulfur_embed_buffer buffer;
        struct { const sulfur_embed_native_class *type; void *object; } native_object;
        struct { sulfur_embed_context *context; void *object; } runtime_object;
    } as;
    sulfur_embed_owner *owner;
};

struct sulfur_embed_pair {
    const char *key;
    size_t key_size;
    sulfur_embed_value value;
};

typedef void (*sulfur_embed_release_function)(void *user);

size_t sulfur_embed_element_size(sulfur_embed_element element);
sulfur_status sulfur_embed_buffer_validate(const sulfur_embed_buffer *buffer);
sulfur_status sulfur_embed_buffer_contiguous(const sulfur_embed_buffer *buffer, size_t *bytes);

sulfur_status sulfur_embed_value_retain(const sulfur_embed_value *value, sulfur_embed_value *retained);
sulfur_status sulfur_embed_value_retain_with_limits(const sulfur_embed_value *value,
    const sulfur_embed_value_limits *limits, sulfur_embed_value *retained);
void sulfur_embed_value_release(sulfur_embed_value *value);
sulfur_status sulfur_embed_value_own(sulfur_embed_value *value,
    sulfur_embed_release_function release, void *user);
sulfur_status sulfur_embed_value_runtime_object(sulfur_embed_context *context,
    sulfur_embed_value_kind kind, void *object, sulfur_embed_release_function release,
    void *user, sulfur_embed_value *value);
sulfur_status sulfur_embed_value_to_i64(const sulfur_embed_value *value, int64_t *number);
sulfur_status sulfur_embed_value_to_u64(const sulfur_embed_value *value, uint64_t *number);
sulfur_status sulfur_embed_value_to_f64(const sulfur_embed_value *value, double *number);
sulfur_status sulfur_embed_value_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size);
sulfur_status sulfur_embed_value_decode(const void *data, size_t size, sulfur_embed_value *value);

/*
 * Portable value limits. sulfur_embed_value_limits (declared in sulfur/execution_policy.h) holds
 * four independent budgets, each enforced before memory is allocated for it:
 *
 *   max_nodes          values in the tree, the root, every array item and every map value
 *                      included (default SULFUR_EMBED_PORTABLE_MAX_NODES).
 *   max_depth          nesting levels; a scalar root uses one level and every array or map
 *                      adds one (default SULFUR_EMBED_PORTABLE_MAX_DEPTH).
 *   max_encoded_bytes  size of the encoded form, for encoding, size calculation and decoder
 *                      input (default SULFUR_EMBED_PORTABLE_MAX_BYTES).
 *   max_decoded_bytes  memory a decoded, retained or converted value holds: its strings, bytes,
 *                      buffers, keys and item arrays, and its table of decoded callables
 *                      (default SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES).
 *
 * Any limit may be raised up to SIZE_MAX or lowered to zero independently. The wire encoding
 * is the same for every budget, so a single array, map, string, bytes or buffer remains
 * limited to UINT32_MAX items or bytes. Memory follows the value actually processed, never
 * the configured budget: decoding measures its input, then makes one allocation of exactly
 * the size the value needs. Encoding, decoding, retaining and releasing walk nested values
 * without recursion, keeping working storage proportional to the actual nesting depth.
 *
 * sulfur_embed_value_encode and sulfur_embed_value_decode use the defaults;
 * sulfur_embed_value_retain copies without limits. The _with_limits variants take the limits
 * for that call only; the structure is read during the call and not retained, there is no
 * process-wide setting, and concurrent calls may use different limits. Values that already
 * have an owner, such as every decoded value and its items, are retained by reference and
 * cost one node. A decoded or retained value is owned by the caller and released with
 * sulfur_embed_value_release whatever limits produced it.
 *
 * Status codes separate budgets from bad data:
 *   SULFUR_STATUS_INVALID_RANGE     the value or input exceeds a configured limit, including
 *                                   decoder input larger than max_encoded_bytes, or a single
 *                                   item exceeds the UINT32_MAX wire format limit. Encoding sets
 *                                   *size to zero; an output buffer that is merely too small
 *                                   also returns this status with *size set to the size needed.
 *   SULFUR_STATUS_INVALID_PROGRAM   decoder input is malformed: truncated, trailing bytes,
 *                                   unknown kinds, invalid booleans, counts larger than the
 *                                   remaining input, or buffers whose data does not match
 *                                   their shape. Checks for malformed input come before budget
 *                                   checks on the same item.
 *   SULFUR_STATUS_INVALID_ARGUMENT  invalid API arguments or an invalid in-memory value, such
 *                                   as a collection with a NULL items pointer or a value kind
 *                                   that has no portable form.
 *
 * Embedding contexts take their limits from sulfur_embed_configuration.value_limits, capped by the
 * execution policy's limits.values; language adapters apply the same budget to every value
 * they convert. Sandboxed workers receive their limits from the trusted host's execution
 * policy, so a script cannot raise its own budget.
 */
sulfur_status sulfur_embed_value_limits_default(sulfur_embed_value_limits *limits);
sulfur_status sulfur_embed_value_encode_with_limits(const sulfur_embed_value *value,
    const sulfur_embed_value_limits *limits, void *data, size_t capacity, size_t *size);
sulfur_status sulfur_embed_value_decode_with_limits(const void *data, size_t size,
    const sulfur_embed_value_limits *limits, sulfur_embed_value *value);

#ifdef __cplusplus
}
#endif

#endif
