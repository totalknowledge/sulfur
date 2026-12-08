#include "embed_internal.h"
#include "adapter_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_embed_owner {
    atomic_size_t references;
    sulfur_embed_release_fn release;
    void *user;
    sulfur_embed_context *context;
};

void *sulfur_embed_value_owner_data(const sulfur_embed_value *value, sulfur_embed_context *context,
                                     sulfur_embed_release_fn release)
{
    sulfur_embed_owner *owner = value->owner;
    return owner != NULL && owner->context == context && owner->release == release
        ? owner->user : NULL;
}

size_t sulfur_embed_element_size(sulfur_embed_element element)
{
    static const size_t sizes[] = {1U, 1U, 2U, 2U, 4U, 4U, 8U, 8U, 4U, 8U};
    return (unsigned int)element < sizeof(sizes) / sizeof(sizes[0]) ? sizes[element] : 0U;
}

static sulfur_status packed_bytes(const sulfur_embed_buffer *buffer, size_t *bytes)
{
    *bytes = sulfur_embed_element_size(buffer->element);
    for (size_t i = 0U; i < buffer->dimensions; ++i) {
        if (buffer->shape[i] == 0U) {
            *bytes = 0U;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    for (size_t i = 0U; i < buffer->dimensions; ++i) {
        if (*bytes > SIZE_MAX / buffer->shape[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *bytes *= buffer->shape[i];
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_buffer_validate(const sulfur_embed_buffer *buffer)
{
    if (buffer == NULL || (buffer->data == NULL && buffer->size != 0U) ||
        buffer->dimensions > SULFUR_EMBED_MAX_DIMENSIONS ||
        (buffer->dimensions != 0U && buffer->shape == NULL) ||
        sulfur_embed_element_size(buffer->element) == 0U ||
        (unsigned int)buffer->byte_order > SULFUR_EMBED_BIG_ENDIAN ||
        (buffer->alignment & (buffer->alignment - 1U)) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (buffer->offset > buffer->size ||
        (buffer->alignment != 0U &&
         (((uintptr_t)buffer->data + buffer->offset) & (buffer->alignment - 1U)) != 0U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t bytes = 0U;
    sulfur_status status = packed_bytes(buffer, &bytes);
    if (status != SULFUR_STATUS_SUCCESS || bytes == 0U) {
        return status;
    }
    size_t lower = buffer->offset;
    size_t upper = buffer->size - buffer->offset;
    if (buffer->strides == NULL) {
        return bytes <= upper ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0U; i < buffer->dimensions; ++i) {
        ptrdiff_t stride = buffer->strides[i];
        size_t distance = stride < 0 ? (size_t)(-(stride + 1)) + 1U : (size_t)stride;
        size_t *available = stride < 0 ? &lower : &upper;
        size_t intervals = buffer->shape[i] - 1U;
        if (distance != 0U && intervals > *available / distance) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *available -= intervals * distance;
    }
    return sulfur_embed_element_size(buffer->element) <= upper
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_buffer_contiguous(const sulfur_embed_buffer *buffer, size_t *bytes)
{
    if (bytes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bytes = 0U;
    sulfur_status status = sulfur_embed_buffer_validate(buffer);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t total = 0U;
    status = packed_bytes(buffer, &total);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (buffer->strides != NULL && total != 0U) {
        size_t stride = sulfur_embed_element_size(buffer->element);
        for (size_t i = buffer->dimensions; i > 0U; --i) {
            ptrdiff_t actual = buffer->strides[i - 1U];
            if (buffer->shape[i - 1U] > 1U && (actual < 0 || (size_t)actual != stride)) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            stride *= buffer->shape[i - 1U];
        }
    }
    *bytes = total;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_own(sulfur_embed_value *value,
    sulfur_embed_release_fn release, void *user)
{
    if (value == NULL || value->owner != NULL || release == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_owner *owner = malloc(sizeof(*owner));
    if (owner == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *owner = (sulfur_embed_owner){.release = release, .user = user};
    atomic_init(&owner->references, 1U);
    value->owner = owner;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_own_context(sulfur_embed_context *context,
    sulfur_embed_value *value, sulfur_embed_release_fn release, void *user)
{
    if (!sulfur_embed_context_is_owner(context) || context->destroying) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->references == SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = sulfur_embed_value_own(value, release, user);
    if (status == SULFUR_STATUS_SUCCESS) {
        value->owner->context = context;
        ++context->references;
    }
    return status;
}

sulfur_status sulfur_embed_value_runtime_object(sulfur_embed_context *context,
    sulfur_embed_value_kind kind, void *object, sulfur_embed_release_fn release,
    void *user, sulfur_embed_value *value)
{
    if ((kind != SULFUR_EMBED_RUNTIME_OBJECT && kind != SULFUR_EMBED_CALLABLE) ||
        object == NULL || value == NULL || value->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value handle = {.kind = kind, .as.runtime_object = {context, object}};
    sulfur_status status = sulfur_embed_value_own_context(context, &handle, release, user);
    if (status == SULFUR_STATUS_SUCCESS) {
        *value = handle;
    }
    return status;
}

void sulfur_embed_value_release(sulfur_embed_value *value)
{
    if (value == NULL) {
        return;
    }
    sulfur_embed_owner *owner = value->owner;
    *value = (sulfur_embed_value){0};
    if (owner != NULL && atomic_fetch_sub(&owner->references, 1U) == 1U) {
        owner->release(owner->user);
        if (owner->context != NULL) {
            --owner->context->references;
        }
        free(owner);
    }
}

static sulfur_status copy_bytes(const void *data, size_t size, bool terminate, void **memory)
{
    if ((size != 0U && data == NULL) || (terminate && size == SIZE_MAX)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *memory = malloc(size == 0U ? 1U : size + (terminate ? 1U : 0U));
    if (*memory == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (size != 0U) {
        memcpy(*memory, data, size);
    }
    if (terminate) {
        ((char *)*memory)[size] = '\0';
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef struct owned_collection {
    size_t count;
    union {
        sulfur_embed_value *array;
        sulfur_embed_pair *map;
    } items;
    bool map;
} owned_collection;

static void release_collection(void *user)
{
    owned_collection *collection = user;
    for (size_t i = 0U; i < collection->count; ++i) {
        if (collection->map) {
            free((void *)collection->items.map[i].key);
            sulfur_embed_value_release(&collection->items.map[i].value);
        } else {
            sulfur_embed_value_release(&collection->items.array[i]);
        }
    }
    if (collection->map) {
        free(collection->items.map);
    } else {
        free(collection->items.array);
    }
    free(collection);
}

static sulfur_status retain(const sulfur_embed_value *value, sulfur_embed_value *retained,
                            unsigned int depth)
{
    if ((unsigned int)value->kind > SULFUR_EMBED_CALLABLE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value->owner != NULL) {
        atomic_size_t *references = &value->owner->references;
        size_t current = atomic_load(references);
        do {
            if (current == SIZE_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        } while (!atomic_compare_exchange_weak(references, &current, current + 1U));
        *retained = *value;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_embed_value copy = *value;
    if (value->kind == SULFUR_EMBED_STRING || value->kind == SULFUR_EMBED_BYTES) {
        bool string = value->kind == SULFUR_EMBED_STRING;
        void *memory = NULL;
        sulfur_status status = copy_bytes(string ? (const void *)value->as.string.data :
            value->as.bytes.data, string ? value->as.string.size : value->as.bytes.size, string, &memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_embed_value_own(&copy, free, memory);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            free(memory);
            return status;
        }
        if (string) {
            copy.as.string.data = memory;
        } else {
            copy.as.bytes.data = memory;
        }
    } else if (value->kind == SULFUR_EMBED_ARRAY || value->kind == SULFUR_EMBED_MAP) {
        bool map = value->kind == SULFUR_EMBED_MAP;
        size_t count = map ? value->as.map.count : value->as.array.count;
        size_t item_size = map ? sizeof(sulfur_embed_pair) : sizeof(sulfur_embed_value);
        if (count != 0U && (map ? value->as.map.items == NULL : value->as.array.items == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (depth >= 64U || count > SIZE_MAX / item_size) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        owned_collection *collection = calloc(1U, sizeof(*collection));
        if (collection == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        void *items = calloc(count == 0U ? 1U : count, item_size);
        if (items == NULL) {
            free(collection);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        collection->map = map;
        if (map) {
            collection->items.map = items;
            copy.as.map.items = items;
        } else {
            collection->items.array = items;
            copy.as.array.items = items;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            ++collection->count;
            if (map) {
                const sulfur_embed_pair *entry = &value->as.map.items[i];
                sulfur_embed_pair *target = &collection->items.map[i];
                void *key = NULL;
                status = copy_bytes(entry->key, entry->key_size, true, &key);
                target->key = key;
                target->key_size = entry->key_size;
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = retain(&entry->value, &target->value, depth + 1U);
                }
            } else {
                status = retain(&value->as.array.items[i], &collection->items.array[i], depth + 1U);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_embed_value_own(&copy, release_collection, collection);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            release_collection(collection);
            return status;
        }
    } else if (value->kind >= SULFUR_EMBED_BUFFER) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *retained = copy;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_retain(const sulfur_embed_value *value, sulfur_embed_value *retained)
{
    if (value == NULL || retained == NULL || value == retained || retained->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return retain(value, retained, 0U);
}

sulfur_status sulfur_embed_value_to_i64(const sulfur_embed_value *value, int64_t *number)
{
    if (value == NULL || number == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (value->kind) {
    case SULFUR_EMBED_I64:
        *number = value->as.i64;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_U64:
        if (value->as.u64 <= INT64_MAX) {
            *number = (int64_t)value->as.u64;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    case SULFUR_EMBED_F64: {
        double real = value->as.f64;
        if (real >= -0x1p63 && real < 0x1p63 && (double)(int64_t)real == real) {
            *number = (int64_t)real;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    }
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_value_to_u64(const sulfur_embed_value *value, uint64_t *number)
{
    if (value == NULL || number == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (value->kind) {
    case SULFUR_EMBED_U64:
        *number = value->as.u64;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_I64:
        if (value->as.i64 >= 0) {
            *number = (uint64_t)value->as.i64;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    case SULFUR_EMBED_F64: {
        double real = value->as.f64;
        if (real >= 0.0 && real < 0x1p64 && (double)(uint64_t)real == real) {
            *number = (uint64_t)real;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    }
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_value_to_f64(const sulfur_embed_value *value, double *number)
{
    if (value == NULL || number == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (value->kind) {
    case SULFUR_EMBED_F64:
        *number = value->as.f64;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_I64: {
        double real = (double)value->as.i64;
        if (real < 0x1p63 && (int64_t)real == value->as.i64) {
            *number = real;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    }
    case SULFUR_EMBED_U64: {
        double real = (double)value->as.u64;
        if (real < 0x1p64 && (uint64_t)real == value->as.u64) {
            *number = real;
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    }
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

enum {MAX_VALUE_DEPTH = 32, MAX_VALUE_NODES = 4096};

static_assert(sizeof(double) == sizeof(uint64_t));

typedef struct writer {
    unsigned char *data;
    size_t capacity, size, nodes;
    embed_encode_callable callable;
    void *user;
    sulfur_status status;
} writer;

typedef struct reader {
    const unsigned char *data;
    size_t remaining, nodes;
    size_t used, capacity;
    unsigned char *arena;
    embed_decode_callable callable;
    void *user;
    sulfur_embed_value **callables;
    size_t callable_count, callable_capacity;
    sulfur_status status;
} reader;

static bool put(writer *output, const void *data, size_t size)
{
    if (size > SIZE_MAX - output->size || (size != 0 && data == NULL)) {
        return false;
    }
    if (size != 0 && output->size <= output->capacity && size <= output->capacity - output->size) {
        memcpy(output->data + output->size, data, size);
    }
    output->size += size;
    return true;
}

static bool put_integer(writer *output, uint64_t integer, unsigned length)
{
    unsigned char bytes[sizeof(integer)];
    for (unsigned i = 0; i < length; ++i) {
        bytes[i] = (unsigned char)(integer >> (8U * i));
    }
    return put(output, bytes, length);
}

static bool put_blob(writer *output, const void *data, size_t size)
{
    return size <= UINT32_MAX && put_integer(output, size, 4) && put(output, data, size);
}

static bool encode(writer *output, const sulfur_embed_value *value, unsigned depth)
{
    if (depth >= MAX_VALUE_DEPTH || output->nodes == MAX_VALUE_NODES ||
        ((unsigned)value->kind > SULFUR_EMBED_BUFFER &&
            (value->kind != SULFUR_EMBED_CALLABLE || output->callable == NULL)) ||
        !put_integer(output, value->kind, 1)) {
        return false;
    }
    ++output->nodes;
    uint64_t bits;
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
        return true;
    case SULFUR_EMBED_BOOL:
        return put_integer(output, value->as.boolean, 1);
    case SULFUR_EMBED_I64:
        return put_integer(output, (uint64_t)value->as.i64, 8);
    case SULFUR_EMBED_U64:
        return put_integer(output, value->as.u64, 8);
    case SULFUR_EMBED_F64:
        memcpy(&bits, &value->as.f64, sizeof(bits));
        return put_integer(output, bits, 8);
    case SULFUR_EMBED_STRING:
        return put_blob(output, value->as.string.data, value->as.string.size);
    case SULFUR_EMBED_BYTES:
        return put_blob(output, value->as.bytes.data, value->as.bytes.size);
    case SULFUR_EMBED_CALLABLE: {
        const void *data = NULL;
        size_t size = 0;
        output->status = output->callable(value, &data, &size, output->user);
        return output->status == SULFUR_STATUS_SUCCESS && put_blob(output, data, size);
    }
    case SULFUR_EMBED_ARRAY:
        if (value->as.array.count > MAX_VALUE_NODES - output->nodes ||
            (value->as.array.count != 0 && value->as.array.items == NULL) ||
            !put_integer(output, value->as.array.count, 4)) {
            return false;
        }
        for (size_t i = 0; i < value->as.array.count; ++i) {
            if (!encode(output, &value->as.array.items[i], depth + 1)) {
                return false;
            }
        }
        return true;
    case SULFUR_EMBED_MAP:
        if (value->as.map.count > MAX_VALUE_NODES - output->nodes ||
            (value->as.map.count != 0 && value->as.map.items == NULL) ||
            !put_integer(output, value->as.map.count, 4)) {
            return false;
        }
        for (size_t i = 0; i < value->as.map.count; ++i) {
            const sulfur_embed_pair *pair = &value->as.map.items[i];
            if (!put_blob(output, pair->key, pair->key_size) || !encode(output, &pair->value, depth + 1)) {
                return false;
            }
        }
        return true;
    case SULFUR_EMBED_BUFFER: {
        const sulfur_embed_buffer *buffer = &value->as.buffer;
        size_t bytes;
        if (sulfur_embed_buffer_contiguous(buffer, &bytes) != SULFUR_STATUS_SUCCESS) return false;
        const uint16_t one = 1;
        const sulfur_embed_byte_order order = buffer->byte_order != SULFUR_EMBED_NATIVE_ENDIAN ?
            buffer->byte_order : *(const unsigned char *)&one == 1 ? SULFUR_EMBED_LITTLE_ENDIAN : SULFUR_EMBED_BIG_ENDIAN;
        if (!put_integer(output, buffer->element, 1) || !put_integer(output, order, 1) ||
            !put_integer(output, buffer->dimensions, 1)) return false;
        for (size_t i = 0; i < buffer->dimensions; ++i) {
            if (!put_integer(output, buffer->shape[i], 8)) return false;
        }
        const void *data = bytes != 0 ? (const unsigned char *)buffer->data + buffer->offset : NULL;
        return put_blob(output, data, bytes);
    }
    default:
        return false;
    }
}

static bool get_integer(reader *input, unsigned length, uint64_t *integer)
{
    if (input->remaining < length) {
        return false;
    }
    uint64_t result = 0;
    for (unsigned i = 0; i < length; ++i) {
        result |= (uint64_t)input->data[i] << (8U * i);
    }
    input->data += length;
    input->remaining -= length;
    *integer = result;
    return true;
}

static void *allocate(reader *input, size_t bytes, size_t alignment)
{
    const size_t start = (input->used + alignment - 1U) & ~(alignment - 1U);
    if (start > input->capacity || bytes > input->capacity - start) {
        return NULL;
    }
    input->used = start + bytes;
    return input->arena + start;
}

static void *get_blob(reader *input, size_t *length, bool string, size_t alignment)
{
    uint64_t size;
    if (!get_integer(input, 4, &size) || size > input->remaining) {
        return NULL;
    }
    unsigned char *copy = allocate(input, (size_t)size + (string ? 1U : 0U), alignment);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, input->data, (size_t)size);
    if (string) {
        copy[size] = '\0';
    }
    input->data += size;
    input->remaining -= size;
    *length = (size_t)size;
    return copy;
}

static bool decode(reader *input, sulfur_embed_value *value, unsigned depth)
{
    uint64_t kind, bits;
    size_t length;
    if (depth >= MAX_VALUE_DEPTH || input->nodes == MAX_VALUE_NODES ||
        !get_integer(input, 1, &kind) ||
        (kind > SULFUR_EMBED_BUFFER && (kind != SULFUR_EMBED_CALLABLE || input->callable == NULL))) {
        return false;
    }
    ++input->nodes;
    *value = (sulfur_embed_value){.kind = (sulfur_embed_value_kind)kind};
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
        return true;
    case SULFUR_EMBED_BOOL:
        if (!get_integer(input, 1, &bits) || bits > 1U) {
            return false;
        }
        value->as.boolean = bits != 0;
        return true;
    case SULFUR_EMBED_I64:
        if (!get_integer(input, 8, &bits)) {
            return false;
        }
        memcpy(&value->as.i64, &bits, sizeof(bits));
        return true;
    case SULFUR_EMBED_U64:
        return get_integer(input, 8, &value->as.u64);
    case SULFUR_EMBED_F64:
        if (!get_integer(input, 8, &bits)) {
            return false;
        }
        memcpy(&value->as.f64, &bits, sizeof(bits));
        return true;
    case SULFUR_EMBED_STRING:
        value->as.string.data = get_blob(input, &length, true, 1);
        if (value->as.string.data != NULL) {
            value->as.string.size = length;
            return true;
        }
        return false;
    case SULFUR_EMBED_BYTES:
        value->as.bytes.data = get_blob(input, &length, false, 1);
        if (value->as.bytes.data != NULL) {
            value->as.bytes.size = length;
            return true;
        }
        return false;
    case SULFUR_EMBED_CALLABLE: {
        const void *data = get_blob(input, &length, false, 1);
        if (data == NULL) {
            return false;
        }
        if (input->callables == NULL) {
            input->callables = malloc(input->callable_capacity * sizeof(*input->callables));
            if (input->callables == NULL) {
                input->status = SULFUR_STATUS_ALLOCATION_FAILED;
                return false;
            }
        }
        *value = (sulfur_embed_value){0};
        input->callables[input->callable_count++] = value;
        input->status = input->callable(data, length, value, input->user);
        return input->status == SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_EMBED_ARRAY: {
        if (!get_integer(input, 4, &bits) || bits > MAX_VALUE_NODES - input->nodes || bits > input->remaining) {
            return false;
        }
        sulfur_embed_value *items = allocate(input, (size_t)bits * sizeof(*items), alignof(sulfur_embed_value));
        if (items == NULL) {
            return false;
        }
        value->as.array.items = items;
        value->as.array.count = (size_t)bits;
        for (size_t i = 0; i < bits; ++i) {
            if (!decode(input, &items[i], depth + 1)) {
                return false;
            }
        }
        return true;
    }
    case SULFUR_EMBED_MAP: {
        if (!get_integer(input, 4, &bits) || bits > MAX_VALUE_NODES - input->nodes || bits > input->remaining / 5) {
            return false;
        }
        sulfur_embed_pair *items = allocate(input, (size_t)bits * sizeof(*items), alignof(sulfur_embed_pair));
        if (items == NULL) {
            return false;
        }
        value->as.map.items = items;
        value->as.map.count = (size_t)bits;
        for (size_t i = 0; i < bits; ++i) {
            items[i].key = get_blob(input, &items[i].key_size, true, 1);
            if (items[i].key == NULL || !decode(input, &items[i].value, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    case SULFUR_EMBED_BUFFER: {
        uint64_t element, order, dimensions;
        if (!get_integer(input, 1, &element) || element > SULFUR_EMBED_F64_ELEMENT ||
            !get_integer(input, 1, &order) || order < SULFUR_EMBED_LITTLE_ENDIAN || order > SULFUR_EMBED_BIG_ENDIAN ||
            !get_integer(input, 1, &dimensions) || dimensions > SULFUR_EMBED_MAX_DIMENSIONS) return false;
        size_t *shape = allocate(input, (size_t)dimensions * sizeof(*shape), alignof(size_t));
        if (shape == NULL) return false;
        for (size_t i = 0; i < dimensions; ++i) {
            if (!get_integer(input, 8, &bits) || bits > SIZE_MAX) return false;
            shape[i] = (size_t)bits;
        }
        const size_t alignment = sulfur_embed_element_size((sulfur_embed_element)element);
        void *data = get_blob(input, &length, false, alignment);
        if (data == NULL) return false;
        value->as.buffer = (sulfur_embed_buffer){.data = data, .size = length, .element = element,
            .byte_order = order, .alignment = alignment, .dimensions = dimensions, .shape = shape};
        size_t expected;
        return sulfur_embed_buffer_contiguous(&value->as.buffer, &expected) == SULFUR_STATUS_SUCCESS && expected == length;
    }
    default:
        return false;
    }
}

sulfur_status embed_value_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size,
    embed_encode_callable callable, void *user)
{
    if (value == NULL || size == NULL || (data == NULL && capacity != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *size = 0;
    writer output = {.data = data, .capacity = capacity, .callable = callable, .user = user};
    if (!encode(&output, value, 0) || output.size > SULFUR_EMBED_PORTABLE_MAX_BYTES) {
        return output.status != SULFUR_STATUS_SUCCESS ? output.status : SULFUR_STATUS_INVALID_RANGE;
    }
    *size = output.size;
    return data == NULL || output.size <= capacity ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_value_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size)
{
    return embed_value_encode(value, data, capacity, size, NULL, NULL);
}

typedef struct decoded_callbacks {
    void *arena;
    sulfur_embed_value **values;
    size_t count;
} decoded_callbacks;

static void release_decoded_callbacks(void *user)
{
    decoded_callbacks *callbacks = user;
    for (size_t i = 0; i < callbacks->count; ++i) {
        sulfur_embed_value_release(callbacks->values[i]);
    }
    free(callbacks->values);
    free(callbacks->arena);
    free(callbacks);
}

static void set_decoded_owner(sulfur_embed_value *value, sulfur_embed_owner *owner)
{
    if (value->owner == NULL && value->kind >= SULFUR_EMBED_STRING) {
        value->owner = owner;
    }
    if (value->kind == SULFUR_EMBED_ARRAY) {
        sulfur_embed_value *items = (sulfur_embed_value *)value->as.array.items;
        for (size_t i = 0; i < value->as.array.count; ++i) {
            set_decoded_owner(&items[i], owner);
        }
    }
    if (value->kind == SULFUR_EMBED_MAP) {
        sulfur_embed_pair *items = (sulfur_embed_pair *)value->as.map.items;
        for (size_t i = 0; i < value->as.map.count; ++i) {
            set_decoded_owner(&items[i].value, owner);
        }
    }
}

sulfur_status embed_value_decode(const void *data, size_t size, sulfur_embed_value *value,
    embed_decode_callable callable, void *user)
{
    if (data == NULL || value == NULL || value->owner != NULL || size == 0 || size > SULFUR_EMBED_PORTABLE_MAX_BYTES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t nodes = size < MAX_VALUE_NODES ? size : MAX_VALUE_NODES;
    const size_t capacity = size + nodes * (sizeof(sulfur_embed_pair) + alignof(max_align_t) + 1U);
    void *arena = malloc(capacity);
    if (arena == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    reader input = {.data = data, .remaining = size, .arena = arena, .capacity = capacity,
        .callable = callable, .user = user, .callable_capacity = nodes};
    sulfur_embed_value decoded = {0};
    const bool valid = decode(&input, &decoded, 0) && input.remaining == 0;
    sulfur_status status;
    if (!valid) {
        status = input.status != SULFUR_STATUS_SUCCESS ? input.status : SULFUR_STATUS_INVALID_PROGRAM;
    } else if (decoded.kind == SULFUR_EMBED_CALLABLE) {
        *value = decoded;
        decoded = (sulfur_embed_value){0};
        status = SULFUR_STATUS_SUCCESS;
    } else {
        decoded_callbacks *callbacks = NULL;
        if (input.callable_count == 0) {
            status = sulfur_embed_value_own(&decoded, free, arena);
        } else {
            callbacks = malloc(sizeof(*callbacks));
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            if (callbacks != NULL) {
                *callbacks = (decoded_callbacks){arena, input.callables, input.callable_count};
                status = sulfur_embed_value_own(&decoded, release_decoded_callbacks, callbacks);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            set_decoded_owner(&decoded, decoded.owner);
            *value = decoded;
            return status;
        }
        free(callbacks);
    }
    for (size_t i = 0; i < input.callable_count; ++i) {
        sulfur_embed_value_release(input.callables[i]);
    }
    free(input.callables);
    free(arena);
    return status;
}

sulfur_status sulfur_embed_value_decode(const void *data, size_t size, sulfur_embed_value *value)
{
    return embed_value_decode(data, size, value, NULL, NULL);
}
