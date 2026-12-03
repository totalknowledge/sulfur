#include <sulfur/embed/sandbox.h>

#include "embed_internal.h"

#include <stdlib.h>
#include <string.h>

enum {MAX_VALUE_DEPTH = 32, MAX_VALUE_NODES = 4096};

static_assert(sizeof(double) == sizeof(uint64_t));

typedef struct writer {
    unsigned char *data;
    size_t capacity, size, nodes;
} writer;

typedef struct reader {
    const unsigned char *data;
    size_t remaining, nodes;
    size_t used, capacity;
    unsigned char *arena;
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
    return put_integer(output, size, 4) && put(output, data, size);
}

static bool encode(writer *output, const sulfur_embed_value *value, unsigned depth)
{
    if (depth >= MAX_VALUE_DEPTH || output->nodes == MAX_VALUE_NODES ||
        (unsigned)value->kind > SULFUR_EMBED_MAP || !put_integer(output, value->kind, 1)) {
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

static void *get_blob(reader *input, size_t *length, bool string)
{
    uint64_t size;
    if (!get_integer(input, 4, &size) || size > input->remaining) {
        return NULL;
    }
    unsigned char *copy = allocate(input, (size_t)size + (string ? 1U : 0U), 1);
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
        !get_integer(input, 1, &kind) || kind > SULFUR_EMBED_MAP) {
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
        value->as.string.data = get_blob(input, &length, true);
        if (value->as.string.data != NULL) {
            value->as.string.size = length;
            return true;
        }
        return false;
    case SULFUR_EMBED_BYTES:
        value->as.bytes.data = get_blob(input, &length, false);
        if (value->as.bytes.data != NULL) {
            value->as.bytes.size = length;
            return true;
        }
        return false;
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
            items[i].key = get_blob(input, &items[i].key_size, true);
            if (items[i].key == NULL || !decode(input, &items[i].value, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

sulfur_status embed_sandbox_encode_packet(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size)
{
    if (value == NULL || data == NULL || size == NULL || capacity > SULFUR_SANDBOX_PACKET_BYTES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *size = 0;
    writer output = {.data = data, .capacity = capacity};
    if (!encode(&output, value, 0)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *size = output.size;
    return output.size <= capacity ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_embed_sandbox_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size)
{
    const sulfur_status status = embed_sandbox_encode_packet(value, data, capacity, size);
    if (status == SULFUR_STATUS_INVALID_RANGE) {
        *size = 0;
    }
    return status;
}

sulfur_status sulfur_embed_sandbox_decode(const void *data, size_t size, sulfur_embed_value *value)
{
    if (data == NULL || value == NULL || size == 0 || size > SULFUR_SANDBOX_PACKET_BYTES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t nodes = size < MAX_VALUE_NODES ? size : MAX_VALUE_NODES;
    const size_t capacity = size + nodes * (sizeof(sulfur_embed_pair) + alignof(max_align_t) + 1U);
    void *arena = malloc(capacity);
    if (arena == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    reader input = {.data = data, .remaining = size, .arena = arena, .capacity = capacity};
    sulfur_embed_value decoded;
    if (!decode(&input, &decoded, 0) || input.remaining != 0) {
        free(arena);
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_status status = sulfur_embed_value_own(&decoded, free, arena);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(arena);
        return status;
    }
    *value = decoded;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_sandbox_submit(sulfur_sandbox *sandbox, const sulfur_embed_value *request)
{
    unsigned char bytes[SULFUR_SANDBOX_PACKET_BYTES];
    size_t size = 0;
    const sulfur_status status = sulfur_embed_sandbox_encode(request, bytes, sizeof(bytes), &size);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_sandbox_submit(sandbox, bytes, size) : status;
}

sulfur_status sulfur_embed_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_status *operation, sulfur_embed_value *value)
{
    if (operation == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_sandbox_reply reply;
    const sulfur_status status = sulfur_sandbox_take_reply(sandbox, &reply);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *operation = reply.status;
    if (reply.size == 0) {
        *value = (sulfur_embed_value){0};
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_embed_sandbox_decode(reply.data, reply.size, value);
}

sulfur_status sulfur_embed_sandbox_worker_call(sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result)
{
    if (worker == NULL || name == NULL || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_value fields[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {name, strlen(name)}},
        {.kind = SULFUR_EMBED_ARRAY, .as.array = {arguments, count}},
    };
    const sulfur_embed_value request = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 2}};
    unsigned char bytes[SULFUR_SANDBOX_PACKET_BYTES];
    size_t size;
    sulfur_status status = embed_sandbox_encode_packet(&request, bytes, sizeof(bytes), &size);
    if (status == SULFUR_STATUS_SUCCESS || (status == SULFUR_STATUS_INVALID_RANGE && size > sizeof(bytes))) {
        status = sulfur_sandbox_worker_call(worker, bytes, size, bytes, sizeof(bytes), &size);
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_sandbox_decode(bytes, size, result) : status;
}
