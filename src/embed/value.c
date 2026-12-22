#include "embed_internal.h"
#include "adapter_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_embed_owner {
    atomic_size_t references;
    sulfur_embed_release_function release;
    void *user;
    sulfur_embed_context *context;
};

void *sulfur_embed_value_owner_data(const sulfur_embed_value *value, sulfur_embed_context *context,
                                     sulfur_embed_release_function release)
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
    sulfur_embed_release_function release, void *user)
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
    sulfur_embed_value *value, sulfur_embed_release_function release, void *user)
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
    sulfur_embed_value_kind kind, void *object, sulfur_embed_release_function release,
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

sulfur_status sulfur_embed_value_budget_charge(sulfur_embed_value_budget *budget, size_t depth, size_t items,
    size_t bytes)
{
    const sulfur_embed_value_limits *limits = &budget->limits;
    if (depth >= limits->max_depth || budget->nodes >= limits->max_nodes ||
        items > limits->max_nodes - budget->nodes - 1U || bytes > limits->max_decoded_bytes - budget->bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ++budget->nodes;
    budget->bytes += bytes;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_budget_bytes(sulfur_embed_value_budget *budget, size_t bytes)
{
    if (bytes > budget->limits.max_decoded_bytes - budget->bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    budget->bytes += bytes;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_budget_items(sulfur_embed_value_budget *budget, size_t count, size_t item_size)
{
    if (count > budget->limits.max_nodes - budget->nodes || (item_size != 0U && count > SIZE_MAX / item_size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return sulfur_embed_value_budget_bytes(budget, count * item_size);
}

bool sulfur_embed_value_frames_grow(void **frames, size_t *capacity, size_t frame_size, void *inline_frames)
{
    if (*capacity > SIZE_MAX / 2U / frame_size) {
        return false;
    }
    const size_t grown = *capacity * 2U;
    void *resized = *frames == inline_frames ? malloc(grown * frame_size) : realloc(*frames, grown * frame_size);
    if (resized == NULL) {
        return false;
    }
    if (*frames == inline_frames) {
        memcpy(resized, inline_frames, *capacity * frame_size);
    }
    *frames = resized;
    *capacity = grown;
    return true;
}

static bool grow_frames(void **frames, size_t *capacity, size_t frame_size, void *inline_frames)
{
    return sulfur_embed_value_frames_grow(frames, capacity, frame_size, inline_frames);
}

typedef struct owned_collection {
    size_t count;
    union {
        sulfur_embed_value *array;
        sulfur_embed_pair *map;
    } items;
    bool map;
    struct owned_collection *next;
} owned_collection;

static void release_collection(void *user)
{
    owned_collection *pending = user;
    pending->next = NULL;
    while (pending != NULL) {
        owned_collection *collection = pending;
        pending = collection->next;
        for (size_t i = 0U; i < collection->count; ++i) {
            sulfur_embed_value *item;
            if (collection->map) {
                free((void *)collection->items.map[i].key);
                item = &collection->items.map[i].value;
            } else {
                item = &collection->items.array[i];
            }
            sulfur_embed_owner *owner = item->owner;
            if (owner == NULL || owner->release != release_collection || owner->context != NULL) {
                sulfur_embed_value_release(item);
            } else if (atomic_fetch_sub(&owner->references, 1U) == 1U) {
                owned_collection *child = owner->user;
                child->next = pending;
                pending = child;
                free(owner);
            }
        }
        if (collection->map) {
            free(collection->items.map);
        } else {
            free(collection->items.array);
        }
        free(collection);
    }
}

static sulfur_status retain_node(const sulfur_embed_value *value, sulfur_embed_value *retained, size_t depth,
    sulfur_embed_value_budget *budget, owned_collection **created)
{
    *created = NULL;
    if ((unsigned int)value->kind > SULFUR_EMBED_CALLABLE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value->owner != NULL) {
        sulfur_status status = sulfur_embed_value_budget_charge(budget, depth, 0U, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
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
        const size_t size = string ? value->as.string.size : value->as.bytes.size;
        sulfur_status status = size == SIZE_MAX ? SULFUR_STATUS_INVALID_RANGE :
            sulfur_embed_value_budget_charge(budget, depth, 0U, size + (string ? 1U : 0U));
        void *memory = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = copy_bytes(string ? (const void *)value->as.string.data : value->as.bytes.data, size, string,
                &memory);
        }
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
        if (count > SIZE_MAX / item_size) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_status status = sulfur_embed_value_budget_charge(budget, depth, count, count * item_size);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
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
        status = sulfur_embed_value_own(&copy, release_collection, collection);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_collection(collection);
            return status;
        }
        *created = count != 0U ? collection : NULL;
    } else if (value->kind >= SULFUR_EMBED_BUFFER) {
        return SULFUR_STATUS_UNSUPPORTED;
    } else {
        sulfur_status status = sulfur_embed_value_budget_charge(budget, depth, 0U, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *retained = copy;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct retain_frame {
    const sulfur_embed_value *source;
    owned_collection *collection;
} retain_frame;

enum {INLINE_FRAMES = SULFUR_EMBED_PORTABLE_MAX_DEPTH};

static sulfur_status retain_tree(const sulfur_embed_value *value, sulfur_embed_value *retained,
    sulfur_embed_value_budget *budget)
{
    retain_frame inline_frames[INLINE_FRAMES];
    void *frames = inline_frames;
    size_t capacity = INLINE_FRAMES, depth = 0U;
    sulfur_embed_value copy = {0};
    owned_collection *created = NULL;
    sulfur_status status = retain_node(value, &copy, 0U, budget, &created);
    if (created != NULL) {
        inline_frames[depth++] = (retain_frame){value, created};
    }
    while (status == SULFUR_STATUS_SUCCESS && depth != 0U) {
        retain_frame *frame = (retain_frame *)frames + depth - 1U;
        owned_collection *collection = frame->collection;
        const size_t index = collection->count;
        const sulfur_embed_value *source = frame->source;
        if (index == (collection->map ? source->as.map.count : source->as.array.count)) {
            --depth;
            continue;
        }
        collection->count = index + 1U;
        const sulfur_embed_value *item;
        sulfur_embed_value *target;
        if (collection->map) {
            const sulfur_embed_pair *entry = &source->as.map.items[index];
            sulfur_embed_pair *pair = &collection->items.map[index];
            void *key = NULL;
            status = entry->key_size == SIZE_MAX ? SULFUR_STATUS_INVALID_RANGE :
                sulfur_embed_value_budget_bytes(budget, entry->key_size + 1U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = copy_bytes(entry->key, entry->key_size, true, &key);
            }
            pair->key = key;
            pair->key_size = entry->key_size;
            item = &entry->value;
            target = &pair->value;
        } else {
            item = &source->as.array.items[index];
            target = &collection->items.array[index];
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = retain_node(item, target, depth, budget, &created);
        }
        if (status == SULFUR_STATUS_SUCCESS && created != NULL) {
            if (depth == capacity && !grow_frames(&frames, &capacity, sizeof(retain_frame), inline_frames)) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                ((retain_frame *)frames)[depth++] = (retain_frame){item, created};
            }
        }
    }
    if (frames != inline_frames) {
        free(frames);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_release(&copy);
        return status;
    }
    *retained = copy;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_value_retain(const sulfur_embed_value *value, sulfur_embed_value *retained)
{
    if (value == NULL || retained == NULL || value == retained || retained->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value_budget budget = {.limits = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX}};
    return retain_tree(value, retained, &budget);
}

sulfur_status sulfur_embed_value_retain_with_limits(const sulfur_embed_value *value,
    const sulfur_embed_value_limits *limits, sulfur_embed_value *retained)
{
    if (value == NULL || limits == NULL || retained == NULL || value == retained || retained->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value_budget budget = {.limits = *limits};
    return retain_tree(value, retained, &budget);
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

static_assert(sizeof(double) == sizeof(uint64_t));

sulfur_status sulfur_embed_value_limits_default(sulfur_embed_value_limits *limits)
{
    if (limits == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *limits = (sulfur_embed_value_limits){
        .max_nodes = SULFUR_EMBED_PORTABLE_MAX_NODES,
        .max_depth = SULFUR_EMBED_PORTABLE_MAX_DEPTH,
        .max_encoded_bytes = SULFUR_EMBED_PORTABLE_MAX_BYTES,
        .max_decoded_bytes = SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES,
    };
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_embed_value_limits default_limits = {
    .max_nodes = SULFUR_EMBED_PORTABLE_MAX_NODES,
    .max_depth = SULFUR_EMBED_PORTABLE_MAX_DEPTH,
    .max_encoded_bytes = SULFUR_EMBED_PORTABLE_MAX_BYTES,
    .max_decoded_bytes = SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES,
};

static bool has_items(const sulfur_embed_value *value)
{
    return (value->kind == SULFUR_EMBED_ARRAY && value->as.array.count != 0) ||
        (value->kind == SULFUR_EMBED_MAP && value->as.map.count != 0);
}

typedef struct writer {
    unsigned char *data;
    size_t capacity, size, nodes;
    const sulfur_embed_value_limits *limits;
    embed_encode_callable callable;
    void *user;
    sulfur_status status;
} writer;

typedef struct decoded_callbacks {
    void *arena;
    sulfur_embed_value **values;
    size_t count;
} decoded_callbacks;

typedef struct reader {
    const unsigned char *data;
    size_t remaining, nodes;
    size_t used, capacity;
    unsigned char *arena;
    const sulfur_embed_value_limits *limits;
    embed_decode_callable callable;
    void *user;
    decoded_callbacks *callables;
    size_t callable_count;
    sulfur_status status;
} reader;

static bool fail(sulfur_status *status, sulfur_status reason)
{
    *status = reason;
    return false;
}

static bool put(writer *output, const void *data, size_t size)
{
    if (size != 0 && data == NULL) {
        return fail(&output->status, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    if (size > output->limits->max_encoded_bytes - output->size) {
        return fail(&output->status, SULFUR_STATUS_INVALID_RANGE);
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

static bool put_count(writer *output, size_t count, bool missing)
{
    if (missing) {
        return fail(&output->status, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    return count <= output->limits->max_nodes - output->nodes && count <= UINT32_MAX &&
        put_integer(output, count, 4);
}

static bool encode_node(writer *output, const sulfur_embed_value *value, size_t depth)
{
    if ((unsigned)value->kind > SULFUR_EMBED_BUFFER &&
        (value->kind != SULFUR_EMBED_CALLABLE || output->callable == NULL)) {
        return fail(&output->status, SULFUR_STATUS_INVALID_ARGUMENT);
    }
    if (depth >= output->limits->max_depth || output->nodes >= output->limits->max_nodes ||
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
        return put_count(output, value->as.array.count, value->as.array.count != 0 && value->as.array.items == NULL);
    case SULFUR_EMBED_MAP:
        return put_count(output, value->as.map.count, value->as.map.count != 0 && value->as.map.items == NULL);
    case SULFUR_EMBED_BUFFER: {
        const sulfur_embed_buffer *buffer = &value->as.buffer;
        size_t bytes;
        const sulfur_status contiguous = sulfur_embed_buffer_contiguous(buffer, &bytes);
        if (contiguous != SULFUR_STATUS_SUCCESS) return fail(&output->status, contiguous);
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

typedef struct encode_frame {
    const sulfur_embed_value *container;
    size_t index;
} encode_frame;

static bool encode(writer *output, const sulfur_embed_value *value)
{
    encode_frame inline_frames[INLINE_FRAMES];
    void *frames = inline_frames;
    size_t capacity = INLINE_FRAMES, depth = 0;
    bool valid = encode_node(output, value, 0);
    if (valid && has_items(value)) {
        inline_frames[depth++] = (encode_frame){value, 0};
    }
    while (valid && depth != 0) {
        encode_frame *frame = (encode_frame *)frames + depth - 1U;
        const sulfur_embed_value *container = frame->container;
        const bool map = container->kind == SULFUR_EMBED_MAP;
        if (frame->index == (map ? container->as.map.count : container->as.array.count)) {
            --depth;
            continue;
        }
        const sulfur_embed_value *item;
        if (map) {
            const sulfur_embed_pair *pair = &container->as.map.items[frame->index];
            valid = put_blob(output, pair->key, pair->key_size);
            item = &pair->value;
        } else {
            item = &container->as.array.items[frame->index];
        }
        ++frame->index;
        valid = valid && encode_node(output, item, depth);
        if (valid && has_items(item)) {
            if (depth == capacity && !grow_frames(&frames, &capacity, sizeof(encode_frame), inline_frames)) {
                output->status = SULFUR_STATUS_ALLOCATION_FAILED;
                valid = false;
            } else {
                ((encode_frame *)frames)[depth++] = (encode_frame){item, 0};
            }
        }
    }
    if (frames != inline_frames) {
        free(frames);
    }
    return valid;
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

static bool allocate(reader *input, size_t bytes, size_t alignment, void **memory)
{
    if (input->used > SIZE_MAX - (alignment - 1U)) {
        return fail(&input->status, SULFUR_STATUS_INVALID_RANGE);
    }
    const size_t start = (input->used + alignment - 1U) & ~(alignment - 1U);
    if (start > input->capacity || bytes > input->capacity - start) {
        return input->arena == NULL ? fail(&input->status, SULFUR_STATUS_INVALID_RANGE) : false;
    }
    input->used = start + bytes;
    *memory = input->arena != NULL ? input->arena + start : NULL;
    return true;
}

static bool get_blob(reader *input, size_t *length, bool string, size_t alignment, void **copy)
{
    uint64_t size;
    if (!get_integer(input, 4, &size) || size > input->remaining || (string && size == SIZE_MAX) ||
        !allocate(input, (size_t)size + (string ? 1U : 0U), alignment, copy)) {
        return false;
    }
    unsigned char *target = *copy;
    if (target != NULL) {
        memcpy(target, input->data, (size_t)size);
        if (string) {
            target[size] = '\0';
        }
    }
    input->data += size;
    input->remaining -= size;
    *length = (size_t)size;
    return true;
}

static bool get_items(reader *input, uint64_t count, size_t item_size, size_t alignment, void **items)
{
    if (count > input->limits->max_nodes - input->nodes || count > SIZE_MAX / item_size) {
        return fail(&input->status, SULFUR_STATUS_INVALID_RANGE);
    }
    return allocate(input, (size_t)count * item_size, alignment, items);
}

static bool decode_node(reader *input, sulfur_embed_value *value, size_t depth)
{
    uint64_t kind, bits;
    size_t length;
    void *memory;
    if (!get_integer(input, 1, &kind) ||
        (kind > SULFUR_EMBED_BUFFER && (kind != SULFUR_EMBED_CALLABLE || input->callable == NULL))) {
        return false;
    }
    if (depth >= input->limits->max_depth || input->nodes >= input->limits->max_nodes) {
        return fail(&input->status, SULFUR_STATUS_INVALID_RANGE);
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
        if (!get_blob(input, &length, true, 1, &memory)) {
            return false;
        }
        value->as.string.data = memory;
        value->as.string.size = length;
        return true;
    case SULFUR_EMBED_BYTES:
        if (!get_blob(input, &length, false, 1, &memory)) {
            return false;
        }
        value->as.bytes.data = memory;
        value->as.bytes.size = length;
        return true;
    case SULFUR_EMBED_CALLABLE: {
        if (!get_blob(input, &length, false, 1, &memory)) {
            return false;
        }
        if (input->arena == NULL) {
            ++input->callable_count;
            return true;
        }
        decoded_callbacks *callables = input->callables;
        if (callables->count == input->callable_count) {
            return false;
        }
        *value = (sulfur_embed_value){0};
        callables->values[callables->count++] = value;
        input->status = input->callable(memory, length, value, input->user);
        return input->status == SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_EMBED_ARRAY:
        if (!get_integer(input, 4, &bits) || bits > input->remaining ||
            !get_items(input, bits, sizeof(sulfur_embed_value), alignof(sulfur_embed_value), &memory)) {
            return false;
        }
        value->as.array.items = memory;
        value->as.array.count = (size_t)bits;
        return true;
    case SULFUR_EMBED_MAP:
        if (!get_integer(input, 4, &bits) || bits > input->remaining / 5 ||
            !get_items(input, bits, sizeof(sulfur_embed_pair), alignof(sulfur_embed_pair), &memory)) {
            return false;
        }
        value->as.map.items = memory;
        value->as.map.count = (size_t)bits;
        return true;
    case SULFUR_EMBED_BUFFER: {
        uint64_t element, order, dimensions;
        if (!get_integer(input, 1, &element) || element > SULFUR_EMBED_F64_ELEMENT ||
            !get_integer(input, 1, &order) || order < SULFUR_EMBED_LITTLE_ENDIAN || order > SULFUR_EMBED_BIG_ENDIAN ||
            !get_integer(input, 1, &dimensions) || dimensions > SULFUR_EMBED_MAX_DIMENSIONS ||
            !allocate(input, (size_t)dimensions * sizeof(size_t), alignof(size_t), &memory)) return false;
        size_t measured[SULFUR_EMBED_MAX_DIMENSIONS];
        size_t *shape = memory != NULL ? memory : measured;
        for (size_t i = 0; i < dimensions; ++i) {
            if (!get_integer(input, 8, &bits) || bits > SIZE_MAX) return false;
            shape[i] = (size_t)bits;
        }
        const size_t alignment = sulfur_embed_element_size((sulfur_embed_element)element);
        if (!get_blob(input, &length, false, alignment, &memory)) return false;
        value->as.buffer = (sulfur_embed_buffer){.data = memory, .size = length, .element = element,
            .byte_order = order, .alignment = alignment, .dimensions = dimensions, .shape = shape};
        size_t expected;
        const bool valid = packed_bytes(&value->as.buffer, &expected) == SULFUR_STATUS_SUCCESS && expected == length;
        if (input->arena == NULL) {
            value->as.buffer.shape = NULL;
        }
        return valid;
    }
    default:
        return false;
    }
}

typedef struct decode_frame {
    void *items;
    size_t count, index;
    bool map;
} decode_frame;

static bool decode(reader *input, sulfur_embed_value *value, sulfur_embed_owner *owner)
{
    decode_frame inline_frames[INLINE_FRAMES];
    void *frames = inline_frames;
    size_t capacity = INLINE_FRAMES, depth = 0;
    sulfur_embed_value measured;
    sulfur_embed_value *item = value;
    bool valid = decode_node(input, value, 0);
    while (valid) {
        if (has_items(item)) {
            if (depth == capacity && !grow_frames(&frames, &capacity, sizeof(decode_frame), inline_frames)) {
                input->status = SULFUR_STATUS_ALLOCATION_FAILED;
                valid = false;
                break;
            }
            const bool map = item->kind == SULFUR_EMBED_MAP;
            ((decode_frame *)frames)[depth++] = map ?
                (decode_frame){(void *)item->as.map.items, item->as.map.count, 0, true} :
                (decode_frame){(void *)item->as.array.items, item->as.array.count, 0, false};
        }
        while (depth != 0 && ((decode_frame *)frames)[depth - 1U].index == ((decode_frame *)frames)[depth - 1U].count) {
            --depth;
        }
        if (depth == 0) {
            break;
        }
        decode_frame *frame = (decode_frame *)frames + depth - 1U;
        const size_t index = frame->index++;
        item = &measured;
        if (frame->map) {
            sulfur_embed_pair *pairs = frame->items;
            size_t key_size = 0;
            void *key = NULL;
            valid = get_blob(input, &key_size, true, 1, &key);
            if (pairs != NULL) {
                pairs[index].key = key;
                pairs[index].key_size = key_size;
                item = &pairs[index].value;
            }
        } else if (frame->items != NULL) {
            item = (sulfur_embed_value *)frame->items + index;
        }
        valid = valid && decode_node(input, item, depth);
        if (valid && owner != NULL && item->owner == NULL && item->kind >= SULFUR_EMBED_STRING) {
            item->owner = owner;
        }
    }
    if (frames != inline_frames) {
        free(frames);
    }
    return valid;
}

sulfur_status embed_value_encode(const sulfur_embed_value *value, const sulfur_embed_value_limits *limits,
    void *data, size_t capacity, size_t *size, embed_encode_callable callable, void *user)
{
    if (value == NULL || size == NULL || (data == NULL && capacity != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *size = 0;
    writer output = {.data = data, .capacity = capacity, .limits = limits != NULL ? limits : &default_limits,
        .callable = callable, .user = user};
    if (!encode(&output, value)) {
        return output.status != SULFUR_STATUS_SUCCESS ? output.status : SULFUR_STATUS_INVALID_RANGE;
    }
    *size = output.size;
    return data == NULL || output.size <= capacity ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_value_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size)
{
    return embed_value_encode(value, &default_limits, data, capacity, size, NULL, NULL);
}

sulfur_status sulfur_embed_value_encode_with_limits(const sulfur_embed_value *value,
    const sulfur_embed_value_limits *limits, void *data, size_t capacity, size_t *size)
{
    if (limits == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return embed_value_encode(value, limits, data, capacity, size, NULL, NULL);
}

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

sulfur_status embed_value_decode(const void *data, size_t size, const sulfur_embed_value_limits *limits,
    sulfur_embed_value *value, embed_decode_callable callable, void *user)
{
    if (limits == NULL) {
        limits = &default_limits;
    }
    if (data == NULL || value == NULL || value->owner != NULL || size == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (size > limits->max_encoded_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    reader input = {.data = data, .remaining = size, .capacity = limits->max_decoded_bytes, .limits = limits,
        .callable = callable, .user = user};
    sulfur_embed_value decoded = {0};
    if (!decode(&input, &decoded, NULL) || input.remaining != 0) {
        return input.status != SULFUR_STATUS_SUCCESS ? input.status : SULFUR_STATUS_INVALID_PROGRAM;
    }
    const size_t arena_bytes = input.used;
    const size_t callable_count = input.callable_count;
    const size_t table_bytes = callable_count * sizeof(sulfur_embed_value *);
    if (callable_count > SIZE_MAX / sizeof(sulfur_embed_value *) ||
        table_bytes > limits->max_decoded_bytes - arena_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    decoded_callbacks *callbacks = malloc(sizeof(*callbacks));
    if (callbacks == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *callbacks = (decoded_callbacks){.arena = malloc(arena_bytes != 0 ? arena_bytes : 1U),
        .values = callable_count != 0 ? malloc(table_bytes) : NULL};
    if (callbacks->arena == NULL || (callable_count != 0 && callbacks->values == NULL)) {
        release_decoded_callbacks(callbacks);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_embed_value holder = {0};
    if (decoded.kind != SULFUR_EMBED_CALLABLE) {
        const sulfur_status status = sulfur_embed_value_own(&holder, release_decoded_callbacks, callbacks);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_decoded_callbacks(callbacks);
            return status;
        }
    }
    input = (reader){.data = data, .remaining = size, .arena = callbacks->arena, .capacity = arena_bytes,
        .limits = limits, .callable = callable, .user = user, .callables = callbacks,
        .callable_count = callable_count};
    decoded = (sulfur_embed_value){0};
    const bool valid = decode(&input, &decoded, holder.owner) && input.remaining == 0;
    const sulfur_status status = valid ? SULFUR_STATUS_SUCCESS :
        input.status != SULFUR_STATUS_SUCCESS ? input.status : SULFUR_STATUS_INVALID_PROGRAM;
    if (holder.owner == NULL) {
        if (valid) {
            callbacks->count = 0;
        }
        release_decoded_callbacks(callbacks);
    } else if (!valid) {
        sulfur_embed_value_release(&holder);
    } else {
        decoded.owner = holder.owner;
    }
    if (valid) {
        *value = decoded;
    }
    return status;
}

sulfur_status sulfur_embed_value_decode(const void *data, size_t size, sulfur_embed_value *value)
{
    return embed_value_decode(data, size, &default_limits, value, NULL, NULL);
}

sulfur_status sulfur_embed_value_decode_with_limits(const void *data, size_t size,
    const sulfur_embed_value_limits *limits, sulfur_embed_value *value)
{
    if (limits == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return embed_value_decode(data, size, limits, value, NULL, NULL);
}
