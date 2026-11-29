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
