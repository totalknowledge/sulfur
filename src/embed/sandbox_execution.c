#include <sulfur/embed/sandbox.h>
#include <sulfur/math/hash.h>

#include "adapter_internal.h"
#include "embed_internal.h"
#include "src/sandbox/transport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct sandbox_callbacks sandbox_callbacks;

typedef struct sandbox_callback {
    struct sandbox_callback *next;
    sandbox_callbacks *session;
    uint64_t id;
} sandbox_callback;

struct sandbox_callbacks {
    mtx_t lock;
    sandbox_callback *released;
    size_t live, pending;
    bool closed;
};

static void free_released(sandbox_callbacks *session)
{
    while (session->released != NULL) {
        sandbox_callback *callback = session->released;
        session->released = callback->next;
        free(callback);
    }
    session->pending = 0;
}

static void close_callbacks(void *user)
{
    sandbox_callbacks *session = user;
    mtx_lock(&session->lock);
    session->closed = true;
    free_released(session);
    const bool destroy = session->live == 0;
    mtx_unlock(&session->lock);
    if (destroy) {
        mtx_destroy(&session->lock);
        free(session);
    }
}

static void release_callback(void *user)
{
    sandbox_callback *callback = user;
    sandbox_callbacks *session = callback->session;
    mtx_lock(&session->lock);
    --session->live;
    const bool closed = session->closed;
    const bool destroy = closed && session->live == 0;
    if (!closed) {
        callback->next = session->released;
        session->released = callback;
        ++session->pending;
    }
    mtx_unlock(&session->lock);
    if (closed) {
        free(callback);
    }
    if (destroy) {
        mtx_destroy(&session->lock);
        free(session);
    }
}

static sulfur_status encode_callback(const sulfur_embed_value *value, const void **data, size_t *size, void *user)
{
    const sandbox_callback *callback = sulfur_embed_value_owner_data(value, NULL, release_callback);
    if (callback == NULL || callback->session != sandbox_request_state(user)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *data = &callback->id;
    *size = sizeof(callback->id);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_callback(const void *data, size_t size, sulfur_embed_value *value, void *user)
{
    sulfur_sandbox *sandbox = user;
    uint64_t id;
    if (size != sizeof(id) || sandbox_resource_limit(sandbox) == 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    memcpy(&id, data, sizeof(id));
    if (id == 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    sandbox_callbacks *session = sandbox_request_state(sandbox);
    if (session == NULL) {
        session = calloc(1, sizeof(*session));
        if (session == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (mtx_init(&session->lock, mtx_plain) != thrd_success) {
            free(session);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sandbox_set_request_state(sandbox, session, close_callbacks);
    }
    mtx_lock(&session->lock);
    const bool full = session->live + session->pending >= sandbox_resource_limit(sandbox);
    mtx_unlock(&session->lock);
    if (full) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sandbox_callback *callback = malloc(sizeof(*callback));
    if (callback == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *callback = (sandbox_callback){.session = session, .id = id};
    sulfur_embed_value handle = {.kind = SULFUR_EMBED_CALLABLE, .as.runtime_object.object = callback};
    const sulfur_status status = sulfur_embed_value_own(&handle, release_callback, callback);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(callback);
        return status;
    }
    mtx_lock(&session->lock);
    ++session->live;
    mtx_unlock(&session->lock);
    *value = handle;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status submit_execution(sulfur_sandbox *sandbox, sulfur_embed_value fields[6])
{
    const size_t allowance = sandbox_resource_limit(sandbox);
    const sulfur_embed_value packet = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, allowance != 0 ? 6 : 4}};
    if (allowance == 0) {
        return sulfur_embed_sandbox_submit(sandbox, &packet);
    }
    fields[4] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = allowance};
    fields[5] = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES};
    sandbox_callbacks *session = sandbox_request_state(sandbox);
    if (session == NULL) {
        return embed_sandbox_submit_packet(sandbox, &packet, encode_callback, sandbox);
    }

    mtx_lock(&session->lock);
    uint64_t *ids = session->pending == 0 ? NULL : calloc(session->pending, sizeof(*ids));
    if (session->pending != 0 && ids == NULL) {
        mtx_unlock(&session->lock);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t count = 0;
    for (const sandbox_callback *callback = session->released; callback != NULL; callback = callback->next) {
        ids[count++] = callback->id;
    }
    fields[5].as.bytes.data = ids;
    fields[5].as.bytes.size = count * sizeof(*ids);
    const sulfur_status status = embed_sandbox_submit_packet(sandbox, &packet, encode_callback, sandbox);
    if (status == SULFUR_STATUS_SUCCESS) {
        free_released(session);
    }
    free(ids);
    mtx_unlock(&session->lock);
    return status;
}

static sulfur_embed_value string(const char *value)
{
    return value == NULL ? (sulfur_embed_value){0} :
        (sulfur_embed_value){.kind = SULFUR_EMBED_STRING, .as.string = {value, strlen(value)}};
}

sulfur_status sulfur_embed_sandbox_artifact_policy_name(const void *artifact, size_t size,
    char name[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES])
{
    if (artifact == NULL || size == 0 || name == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (size > SULFUR_SANDBOX_REQUEST_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_sha256_digest digest;
    const sulfur_status status = sulfur_sha256_single(artifact, size, &digest);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    static const char prefix[] = "artifact.sha256.";
    static const char hex[] = "0123456789abcdef";
    memcpy(name, prefix, sizeof(prefix) - 1);
    size_t offset = sizeof(prefix) - 1;
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        name[offset++] = hex[digest.bytes[i] >> 4];
        name[offset++] = hex[digest.bytes[i] & 15];
    }
    name[offset] = '\0';
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status export_binding(sulfur_sandbox *sandbox, const sulfur_embed_request *request,
    sulfur_embed_value *fields)
{
    if (request->as.bind.count != 1 || request->as.bind.bindings == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_binding *binding = request->as.bind.bindings;
    if (binding->kind != SULFUR_EMBED_BIND_FUNCTION || binding->name == NULL || *binding->name == '\0') {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *space = binding->space == NULL ? "" : binding->space;
    char qualified[256];
    const int length = snprintf(qualified, sizeof(qualified), "%s%s%s", space, *space == '\0' ? "" : ".", binding->name);
    if (length < 0 || (size_t)length >= sizeof(qualified)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_BINDING, qualified, 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    fields[1] = string(space);
    fields[2] = string(binding->name);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_sandbox_submit_request(sulfur_sandbox *sandbox, const sulfur_embed_request *request)
{
    if (sandbox == NULL || request == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value fields[6] = {{.kind = SULFUR_EMBED_U64, .as.u64 = request->operation}};
    sulfur_embed_value types[33], binding_space[2];
    switch (request->operation) {
    case SULFUR_EMBED_EVALUATE:
        if (request->as.evaluate.source == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        fields[1] = string(request->as.evaluate.filename);
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {request->as.evaluate.source, request->as.evaluate.size}};
        fields[3] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL, .as.boolean = request->as.evaluate.expression};
        break;
    case SULFUR_EMBED_LOAD_MODULE:
        if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, request->as.module.name, 0) ||
            request->as.module.source == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        fields[1] = string(request->as.module.name);
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {request->as.module.source, request->as.module.size}};
        break;
    case SULFUR_EMBED_LOAD_ARTIFACT: {
        char name[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES];
        const sulfur_status status = sulfur_embed_sandbox_artifact_policy_name(
            request->as.artifact.data, request->as.artifact.size, name);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        fields[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,
            .as.boolean = sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, name, 0)};
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES,
            .as.bytes = {request->as.artifact.data, request->as.artifact.size}};
        break;
    }
    case SULFUR_EMBED_CALL:
        if ((request->as.call.name == NULL) == (request->as.call.callable == NULL) ||
            (request->as.call.name != NULL && *request->as.call.name == '\0')) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (request->as.call.callable != NULL && request->as.call.callable->kind != SULFUR_EMBED_CALLABLE) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        fields[1] = request->as.call.callable == NULL ? string(request->as.call.name) : *request->as.call.callable;
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,
            .as.array = {request->as.call.arguments, request->as.call.count}};
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS: {
        const sulfur_status status = export_binding(sandbox, request, fields);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        break;
    }
    case SULFUR_EMBED_REGISTER_TYPED_BINDING: {
        const sulfur_embed_binding *binding = request->as.typed_binding.binding;
        const sulfur_embed_signature *signature = request->as.typed_binding.signature;
        if (binding == NULL || signature == NULL || signature->count > 32 || signature->optional_count > signature->count ||
            (signature->count != 0 && signature->parameters == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (binding->space != NULL && !sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE,
            binding->space, 0)) return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_embed_request legacy = {.operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {binding, 1}};
        const sulfur_status status = export_binding(sandbox, &legacy, fields);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (size_t i = 0; i <= signature->count; ++i) {
            const sulfur_embed_value_kind kind = i == 0 ? signature->result : signature->parameters[i - 1];
            if ((unsigned)kind > SULFUR_EMBED_BUFFER || (i != 0 && kind == SULFUR_EMBED_NULL))
                return SULFUR_STATUS_UNSUPPORTED;
            types[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = kind};
        }
        if (signature->optional_count != 0) {
            binding_space[0] = fields[1];
            binding_space[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = signature->optional_count};
            fields[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {binding_space, 2}};
        }
        fields[3] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {types, signature->count + 1}};
        break;
    }
    case SULFUR_EMBED_READ:
    case SULFUR_EMBED_WRITE:
        if (request->as.variable.name == NULL || *request->as.variable.name == '\0' ||
            (request->operation == SULFUR_EMBED_WRITE && request->as.variable.value == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        fields[1] = string(request->as.variable.name);
        if (request->operation == SULFUR_EMBED_WRITE) {
            fields[2] = *request->as.variable.value;
        }
        break;
    case SULFUR_EMBED_PROCESS_TASKS:
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = request->as.tasks.limit};
        break;
    case SULFUR_EMBED_COLLECT:
    case SULFUR_EMBED_LIST_VARIABLES:
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return submit_execution(sandbox, fields);
}

sulfur_status sulfur_embed_sandbox_export_wasm_import(sulfur_sandbox *sandbox,
    const sulfur_embed_binding *binding, const char *signature)
{
    if (sandbox == NULL || binding == NULL || binding->space == NULL || signature == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, binding->space, 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
        .as.bind = {.bindings = binding, .count = 1}};
    sulfur_embed_value fields[4] = {
        {.kind = SULFUR_EMBED_U64, .as.u64 = request.operation},
        {0}, {0}, string(signature),
    };
    const sulfur_status status = export_binding(sandbox, &request, fields);
    const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 4}};
    return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_sandbox_submit(sandbox, &encoded) : status;
}

sulfur_status sulfur_embed_sandbox_take_execution(sulfur_sandbox *sandbox, sulfur_status *operation,
    sulfur_embed_value *value, sulfur_embed_diagnostic *diagnostic)
{
    if (operation == NULL || (value != NULL && value->owner != NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_embed_diagnostic){0};
    }
    sulfur_sandbox_reply reply;
    sulfur_status status = sulfur_sandbox_take_reply(sandbox, &reply);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *operation = reply.status;
    if (reply.size == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_embed_value packet = {0};
    sulfur_embed_value_limits limits;
    sandbox_value_limits(sandbox, &limits);
    status = embed_value_decode(reply.data, reply.size, &limits, &packet, decode_callback, sandbox);
    if (status == SULFUR_STATUS_SUCCESS && packet.kind != SULFUR_EMBED_NULL) {
        if (packet.kind != SULFUR_EMBED_ARRAY || packet.as.array.count != 5) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        } else {
            const sulfur_embed_value *fields = packet.as.array.items;
            if (fields[1].kind != SULFUR_EMBED_U64 || fields[1].as.u64 > SULFUR_EMBED_ERROR_POLICY ||
                fields[2].kind != SULFUR_EMBED_I64 || fields[3].kind != SULFUR_EMBED_STRING ||
                fields[4].kind != SULFUR_EMBED_STRING ||
                fields[3].as.string.size >= sizeof(((sulfur_embed_diagnostic *)0)->message) ||
                fields[4].as.string.size >= sizeof(((sulfur_embed_diagnostic *)0)->detail)) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
            } else {
                if (diagnostic != NULL) {
                    diagnostic->kind = fields[1].as.u64;
                    diagnostic->native_code = fields[2].as.i64;
                    memcpy(diagnostic->message, fields[3].as.string.data, fields[3].as.string.size);
                    memcpy(diagnostic->detail, fields[4].as.string.data, fields[4].as.string.size);
                }
                if (*operation == SULFUR_STATUS_SUCCESS && value != NULL) {
                    status = sulfur_embed_value_retain(&fields[0], value);
                }
            }
        }
    }
    sulfur_embed_value_release(&packet);
    return status;
}
