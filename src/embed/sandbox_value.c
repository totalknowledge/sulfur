#include <sulfur/embed/sandbox.h>

#include "embed_internal.h"
#include "src/sandbox/transport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sulfur_status embed_sandbox_encode_packet(const sulfur_embed_value *value, const sulfur_embed_value_limits *limits,
    void *data, size_t capacity, size_t *size)
{
    if (data == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return embed_value_encode(value, limits, data, capacity, size, NULL, NULL);
}

sulfur_status embed_sandbox_decode_packet(const void *data, size_t size, const sulfur_embed_value_limits *limits,
    sulfur_embed_value *value)
{
    if (value == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_embed_value decoded = {0};
    const sulfur_status status = embed_value_decode(data, size, limits, &decoded, NULL, NULL);
    if (status == SULFUR_STATUS_SUCCESS) *value = decoded;
    return status;
}

sulfur_status sulfur_embed_sandbox_encode(const sulfur_embed_value *value, void *data, size_t capacity, size_t *size)
{
    const sulfur_status status = embed_sandbox_encode_packet(value, NULL, data, capacity, size);
    if (status == SULFUR_STATUS_INVALID_RANGE) *size = 0;
    return status;
}

sulfur_status sulfur_embed_sandbox_decode(const void *data, size_t size, sulfur_embed_value *value)
{
    return embed_sandbox_decode_packet(data, size, NULL, value);
}

sulfur_status embed_sandbox_submit_packet(sulfur_sandbox *sandbox, const sulfur_embed_value *request,
    embed_encode_callable callable, void *user)
{
    unsigned char bytes[SULFUR_SANDBOX_PACKET_BYTES];
    size_t size = 0;
    sulfur_embed_value_limits limits;
    sandbox_value_limits(sandbox, &limits);
    sulfur_status status = embed_value_encode(request, &limits, bytes, sizeof(bytes), &size, callable, user);
    if (status == SULFUR_STATUS_SUCCESS) return sulfur_sandbox_submit(sandbox, bytes, size);
    if (status != SULFUR_STATUS_INVALID_RANGE || size <= sizeof(bytes)) return status;
    void *payload = malloc(size);
    if (payload == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    status = embed_value_encode(request, &limits, payload, size, &size, callable, user);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_sandbox_submit(sandbox, payload, size);
    free(payload);
    return status;
}

sulfur_status sulfur_embed_sandbox_submit(sulfur_sandbox *sandbox, const sulfur_embed_value *request)
{
    return embed_sandbox_submit_packet(sandbox, request, NULL, NULL);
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
    sulfur_embed_value_limits limits;
    sandbox_value_limits(sandbox, &limits);
    return embed_sandbox_decode_packet(reply.data, reply.size, &limits, value);
}

static size_t utf8_length(const unsigned char *text, size_t size)
{
    const unsigned char lead = text[0];
    if (lead < 0x80) return 1;
    const size_t length = lead >= 0xc2 && lead <= 0xdf ? 2 : (lead & 0xf0) == 0xe0 ? 3 :
        lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
    if (length == 0 || length > size) return 0;
    for (size_t i = 1; i < length; ++i) {
        if ((text[i] & 0xc0) != 0x80) return 0;
    }
    /* Overlong forms, surrogates and values past U+10FFFF. */
    return (lead == 0xe0 && text[1] < 0xa0) || (lead == 0xed && text[1] > 0x9f) ||
        (lead == 0xf0 && text[1] < 0x90) || (lead == 0xf4 && text[1] > 0x8f) ? 0 : length;
}

static bool diagnostic_text(const sulfur_embed_value *value, size_t capacity)
{
    return value->kind == SULFUR_EMBED_STRING && value->as.string.size < capacity &&
        (value->as.string.size == 0 || memchr(value->as.string.data, '\0', value->as.string.size) == NULL);
}

static void copy_diagnostic_text(char *destination, const sulfur_embed_value *value)
{
    /* A message cut at the diagnostic's size can end inside a character, which Python refuses to raise. */
    const unsigned char *text = (const unsigned char *)value->as.string.data;
    for (size_t i = 0; i < value->as.string.size;) {
        const size_t length = utf8_length(text + i, value->as.string.size - i);
        if (length == 0) {
            destination[i++] = '?';
        } else {
            memcpy(destination + i, text + i, length);
            i += length;
        }
    }
    destination[value->as.string.size] = '\0';
}

void embed_sandbox_call_failed(const char *name, sulfur_status status, const void *reply, size_t size,
    const sulfur_embed_value_limits *limits, sulfur_embed_diagnostic *diagnostic)
{
    *diagnostic = (sulfur_embed_diagnostic){0};
    sulfur_embed_value value = {0};
    if (reply != NULL && size != 0 &&
        embed_sandbox_decode_packet(reply, size, limits, &value) == SULFUR_STATUS_SUCCESS) {
        if (diagnostic_text(&value, sizeof(diagnostic->message))) {
            copy_diagnostic_text(diagnostic->message, &value);
        } else if (value.kind == SULFUR_EMBED_ARRAY && value.as.array.count == 4) {
            const sulfur_embed_value *fields = value.as.array.items;
            if (fields[0].kind == SULFUR_EMBED_U64 && fields[0].as.u64 <= SULFUR_EMBED_ERROR_POLICY &&
                fields[1].kind == SULFUR_EMBED_I64 && diagnostic_text(&fields[2], sizeof(diagnostic->message)) &&
                diagnostic_text(&fields[3], sizeof(diagnostic->detail))) {
                diagnostic->kind = (sulfur_embed_error_kind)fields[0].as.u64;
                diagnostic->native_code = fields[1].as.i64;
                copy_diagnostic_text(diagnostic->message, &fields[2]);
                copy_diagnostic_text(diagnostic->detail, &fields[3]);
            }
        }
    }
    sulfur_embed_value_release(&value);
    if (diagnostic->kind == SULFUR_EMBED_ERROR_NONE) {
        diagnostic->kind = status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_EMBED_ERROR_POLICY : SULFUR_EMBED_ERROR_RUNTIME;
    }
    if (diagnostic->message[0] == '\0') {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Broker call failed for %s (%s)",
            name, sulfur_status_string(status));
    }
}

#ifndef _WIN32
sulfur_status embed_sandbox_worker_call(sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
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
    void *encoded = bytes;
    size_t size;
    sulfur_embed_value_limits limits;
    sandbox_worker_value_limits(worker, &limits);
    sulfur_status status = embed_sandbox_encode_packet(&request, &limits, bytes, sizeof(bytes), &size);
    if (status == SULFUR_STATUS_INVALID_RANGE && size > sizeof(bytes)) {
        encoded = malloc(size);
        status = encoded == NULL ? SULFUR_STATUS_ALLOCATION_FAILED :
            embed_sandbox_encode_packet(&request, &limits, encoded, size, &size);
    }
    void *reply = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sandbox_worker_call_payload(worker, encoded, size, &reply, &size);
    }
    if (encoded != bytes) {
        free(encoded);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = embed_sandbox_decode_packet(reply, size, &limits, result);
    } else if (diagnostic != NULL) {
        embed_sandbox_call_failed(name, status, reply, size, &limits, diagnostic);
    }
    free(reply);
    return status;
}

sulfur_status sulfur_embed_sandbox_worker_call(sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result)
{
    return embed_sandbox_worker_call(worker, name, arguments, count, result, NULL);
}
#endif
