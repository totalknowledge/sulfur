#ifndef SULFUR_EMBED_VALUE_H
#define SULFUR_EMBED_VALUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sulfur/device.h>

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

/* CPU-accessible storage. Offset is from data to the first logical element.
 * Strides are in bytes and may be negative. NULL strides mean packed row-major.
 * The exporter synchronizes access and keeps storage live through its last use. */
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

typedef void (*sulfur_embed_release_fn)(void *user);

size_t sulfur_embed_element_size(sulfur_embed_element element);
sulfur_status sulfur_embed_buffer_validate(const sulfur_embed_buffer *buffer);
sulfur_status sulfur_embed_buffer_contiguous(const sulfur_embed_buffer *buffer, size_t *bytes);

/* Zero initialization makes a null value. Plain assignment borrows; retain creates
 * an owned reference or copies borrowed data. Outputs must be empty. Release on
 * the originating runtime thread when a value contains runtime-owned objects. */
sulfur_status sulfur_embed_value_retain(const sulfur_embed_value *value, sulfur_embed_value *retained);
void sulfur_embed_value_release(sulfur_embed_value *value);
sulfur_status sulfur_embed_value_own(sulfur_embed_value *value,
    sulfur_embed_release_fn release, void *user);
sulfur_status sulfur_embed_value_runtime_object(sulfur_embed_context *context,
    sulfur_embed_value_kind kind, void *object, sulfur_embed_release_fn release,
    void *user, sulfur_embed_value *value);
sulfur_status sulfur_embed_value_to_i64(const sulfur_embed_value *value, int64_t *number);
sulfur_status sulfur_embed_value_to_u64(const sulfur_embed_value *value, uint64_t *number);
sulfur_status sulfur_embed_value_to_f64(const sulfur_embed_value *value, double *number);

#ifdef __cplusplus
}
#endif

#endif
