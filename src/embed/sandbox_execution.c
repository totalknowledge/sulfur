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

#ifdef _WIN32
#include <sulfur/embed/binding.h>
#include <sulfur/embed/javascript.h>

#include <inttypes.h>

typedef struct windows_binding {
    struct windows_binding *next;
    sulfur_sandbox *sandbox;
    char name[256];
} windows_binding;

struct sulfur_sandbox {
    sulfur_embed_context *context;
    sulfur_execution_policy *policy;
    sulfur_sandbox_state state;
    sulfur_sandbox_diagnostic diagnostic;
    sulfur_sandbox_usage usage;
    sulfur_sandbox_handler_function broker;
    void *broker_user;
    void *reply_data;
    size_t reply_size;
    sulfur_status reply_status;
    void *request_state;
    void (*release_request_state)(void *);
    windows_binding *bindings;
    sulfur_event_loop *loop;
    uint32_t sequence;
};

static bool packet_name(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_STRING &&
        memchr(value->as.string.data, '\0', value->as.string.size) == NULL;
}

static bool windows_allow_module(const char *name, void *user)
{
    const sulfur_sandbox *sandbox = user;
    return name != NULL && sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, name, 0);
}

static sulfur_status windows_broker_call(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    windows_binding *endpoint = user;
    sulfur_sandbox *sandbox = endpoint->sandbox;
    if (sandbox->broker == NULL) {
        diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Broker call failed for %s (%s)",
            endpoint->name, sulfur_status_string(SULFUR_STATUS_UNSUPPORTED));
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_embed_value fields[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {endpoint->name, strlen(endpoint->name)}},
        {.kind = SULFUR_EMBED_ARRAY, .as.array = {args, count}},
    };
    const sulfur_embed_value request = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 2}};
    sulfur_embed_value_limits limits;
    sandbox_value_limits(sandbox, &limits);
    unsigned char bytes[SULFUR_SANDBOX_PACKET_BYTES];
    void *encoded = bytes;
    size_t size = 0;
    sulfur_status status = embed_sandbox_encode_packet(&request, &limits, bytes, sizeof(bytes), &size);
    if (status == SULFUR_STATUS_INVALID_RANGE && size > sizeof(bytes)) {
        encoded = malloc(size);
        status = encoded == NULL ? SULFUR_STATUS_ALLOCATION_FAILED :
            embed_sandbox_encode_packet(&request, &limits, encoded, size, &size);
    }
    void *reply = NULL;
    size_t reply_size = 0;
    if (status == SULFUR_STATUS_SUCCESS) {
        reply = malloc(limits.max_encoded_bytes != 0 ? limits.max_encoded_bytes : SULFUR_SANDBOX_PACKET_BYTES);
        if (reply == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            status = sandbox->broker(encoded, size, reply,
                limits.max_encoded_bytes != 0 ? limits.max_encoded_bytes : SULFUR_SANDBOX_PACKET_BYTES,
                &reply_size, sandbox->broker_user);
        }
    }
    if (encoded != bytes) {
        free(encoded);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = embed_sandbox_decode_packet(reply, reply_size, &limits, result);
    }
    free(reply);
    if (status != SULFUR_STATUS_SUCCESS) {
        diagnostic->kind = status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_EMBED_ERROR_POLICY : SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Broker call failed for %s (%s)",
            endpoint->name, sulfur_status_string(status));
    }
    return status;
}

static sulfur_status windows_export_binding(sulfur_sandbox *sandbox, const sulfur_embed_value *fields)
{
    if (!packet_name(&fields[1]) || !packet_name(&fields[2]) || fields[2].as.string.size == 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const size_t space_size = fields[1].as.string.size;
    const size_t name_size = fields[2].as.string.size;
    const size_t length = space_size + (space_size != 0) + name_size;
    if (length >= 256) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    windows_binding *endpoint = calloc(1, sizeof(*endpoint));
    if (endpoint == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    endpoint->sandbox = sandbox;
    snprintf(endpoint->name, sizeof(endpoint->name), "%s%s%s", fields[1].as.string.data,
        space_size != 0 ? "." : "", fields[2].as.string.data);
    if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_BINDING, endpoint->name, 0)) {
        free(endpoint);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_embed_binding binding = {.space = space_size != 0 ? fields[1].as.string.data : NULL,
        .name = fields[2].as.string.data, .kind = SULFUR_EMBED_BIND_FUNCTION,
        .as.function = {.call = windows_broker_call, .user = endpoint}};
    const sulfur_status status = sulfur_embed_register_bindings(sandbox->context, &binding, 1);
    if (status == SULFUR_STATUS_SUCCESS) {
        endpoint->next = sandbox->bindings;
        sandbox->bindings = endpoint;
    } else {
        free(endpoint);
    }
    return status;
}

static sulfur_status windows_execute(sulfur_sandbox *sandbox, const sulfur_embed_value *input,
    sulfur_embed_value *value, sulfur_embed_diagnostic *diagnostic)
{
    if (input->kind != SULFUR_EMBED_ARRAY || (input->as.array.count != 4 && input->as.array.count != 6)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_embed_value *fields = input->as.array.items;
    if (fields[0].kind != SULFUR_EMBED_U64 || fields[0].as.u64 >= SULFUR_EMBED_OPERATION_COUNT) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_embed_request request = {.operation = (sulfur_embed_operation)fields[0].as.u64};
    const char *name = packet_name(&fields[1]) ? fields[1].as.string.data : NULL;
    switch (request.operation) {
    case SULFUR_EMBED_EVALUATE:
        if ((name == NULL && fields[1].kind != SULFUR_EMBED_NULL) ||
            fields[2].kind != SULFUR_EMBED_STRING || fields[3].kind != SULFUR_EMBED_BOOL) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        request.as.evaluate.source = fields[2].as.string.data;
        request.as.evaluate.size = fields[2].as.string.size;
        request.as.evaluate.filename = name;
        request.as.evaluate.expression = fields[3].as.boolean;
        break;
    case SULFUR_EMBED_CALL:
        if ((name == NULL && fields[1].kind != SULFUR_EMBED_CALLABLE) || fields[2].kind != SULFUR_EMBED_ARRAY) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        request.as.call.name = name;
        if (name == NULL) {
            request.as.call.callable = &fields[1];
        }
        request.as.call.arguments = fields[2].as.array.items;
        request.as.call.count = fields[2].as.array.count;
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS:
        return windows_export_binding(sandbox, fields);
    case SULFUR_EMBED_READ:
    case SULFUR_EMBED_WRITE:
        if (name == NULL) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        request.as.variable.name = name;
        request.as.variable.value = &fields[2];
        break;
    case SULFUR_EMBED_PROCESS_TASKS: {
        if (fields[2].kind != SULFUR_EMBED_U64 || fields[2].as.u64 > SIZE_MAX) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        size_t processed = 0;
        request.as.tasks.limit = (size_t)fields[2].as.u64;
        request.as.tasks.processed = &processed;
        const sulfur_status status = sulfur_embed_execute(sandbox->context, &request, NULL);
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = processed};
        return status;
    }
    case SULFUR_EMBED_COLLECT:
    case SULFUR_EMBED_LIST_VARIABLES:
        break;
    default:
        diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_embed_execute(sandbox->context, &request, value);
}

static sulfur_status windows_handle(sulfur_sandbox *sandbox, const void *request, size_t request_size)
{
    free(sandbox->reply_data);
    sandbox->reply_data = NULL;
    sandbox->reply_size = 0;
    sandbox->reply_status = SULFUR_STATUS_SUCCESS;
    if (request_size == 0) {
        sandbox->state = SULFUR_SANDBOX_REPLY;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_embed_value input = {0}, result = {0};
    sulfur_embed_value_limits limits;
    sandbox_value_limits(sandbox, &limits);
    sulfur_status status = embed_value_decode(request, request_size, &limits, &input, decode_callback, sandbox);
    sulfur_embed_diagnostic diagnostic = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = windows_execute(sandbox, &input, &result, &diagnostic);
        if (status != SULFUR_STATUS_SUCCESS && diagnostic.kind == SULFUR_EMBED_ERROR_NONE) {
            diagnostic = *sulfur_embed_last_diagnostic(sandbox->context);
        }
    }
    sulfur_embed_value fields[] = {
        result,
        {.kind = SULFUR_EMBED_U64, .as.u64 = diagnostic.kind},
        {.kind = SULFUR_EMBED_I64, .as.i64 = diagnostic.native_code},
        {.kind = SULFUR_EMBED_STRING, .as.string = {diagnostic.message, strlen(diagnostic.message)}},
        {.kind = SULFUR_EMBED_STRING, .as.string = {diagnostic.detail, strlen(diagnostic.detail)}},
    };
    const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 5}};
    size_t size = 0;
    size_t capacity = limits.max_encoded_bytes != 0 ? limits.max_encoded_bytes : SULFUR_SANDBOX_REQUEST_BYTES;
    sandbox->reply_data = malloc(capacity);
    sulfur_status written = sandbox->reply_data == NULL ? SULFUR_STATUS_ALLOCATION_FAILED :
        embed_value_encode(&encoded, &limits, sandbox->reply_data, capacity, &size, encode_callback, sandbox);
    if (written == SULFUR_STATUS_SUCCESS) {
        sandbox->reply_size = size;
        sandbox->reply_status = status;
        sandbox->state = SULFUR_SANDBOX_REPLY;
    }
    sulfur_embed_value_release(&result);
    sulfur_embed_value_release(&input);
    return written == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_SUCCESS : written;
}

void sandbox_value_limits(const sulfur_sandbox *sandbox, sulfur_embed_value_limits *limits)
{
    sulfur_execution_policy_value_limits(sandbox->policy, limits);
}

size_t sandbox_resource_limit(const sulfur_sandbox *sandbox)
{
    return sandbox->policy->limits.resources;
}

void *sandbox_request_state(const sulfur_sandbox *sandbox)
{
    return sandbox->request_state;
}

void sandbox_set_request_state(sulfur_sandbox *sandbox, void *state, void (*release)(void *))
{
    sandbox->request_state = state;
    sandbox->release_request_state = release;
}

bool sulfur_sandbox_allows(const sulfur_sandbox *sandbox, sulfur_execution_access access,
    const char *name, uint64_t identity)
{
    return sandbox != NULL && sulfur_execution_policy_allows(sandbox->policy, access, name, identity);
}

sulfur_sandbox_capabilities sulfur_sandbox_discover(void)
{
    return (sulfur_sandbox_capabilities){0};
}

sulfur_status sulfur_sandbox_create_with_runtime(const char *worker_path, const char *library_directory,
    const sulfur_execution_policy *policy, sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    sulfur_sandbox_diagnostic local = {0};
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_sandbox_diagnostic){0};
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    (void)library_directory;
    if (worker_path == NULL || worker_path[0] == '\0' || policy == NULL) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status validated = sulfur_execution_policy_validate(policy);
    if (validated != SULFUR_STATUS_SUCCESS || policy->mode != SULFUR_EXECUTION_SANDBOXED) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return validated != SULFUR_STATUS_SUCCESS ? validated : SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_sandbox *sandbox = calloc(1, sizeof(*sandbox));
    if (sandbox == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_execution_policy_copy(policy, &sandbox->policy);
    static const sulfur_embed_javascript_configuration runtime_config = {.stack_limit_bytes = 256U << 10};
    sulfur_embed_value_limits values;
    sulfur_execution_policy_value_limits(policy, &values);
    sulfur_embed_configuration config = {.adapter_config = &runtime_config, .value_limits = &values,
        .allow_module = windows_allow_module, .policy_user = sandbox};
    config.memory_limit_bytes = policy->limits.memory_bytes / 2;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_create(sulfur_embed_javascript_adapter(), &config, &sandbox->context, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(sandbox->context);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
        sulfur_sandbox_destroy(sandbox);
        return status;
    }
    sandbox->state = SULFUR_SANDBOX_IDLE;
    sandbox->diagnostic.profile = policy->profile;
    *out = sandbox;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_create(const char *worker_path, const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    return sulfur_sandbox_create_with_runtime(worker_path, NULL, policy, out, diagnostic);
}

int sulfur_sandbox_fd(const sulfur_sandbox *sandbox)
{
    (void)sandbox;
    return -1;
}

sulfur_sandbox_state sulfur_sandbox_poll(sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? SULFUR_SANDBOX_STOPPED : sandbox->state;
}

sulfur_status sulfur_sandbox_submit(sulfur_sandbox *sandbox, const void *request, size_t size)
{
    if (sandbox == NULL || (request == NULL && size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sandbox->sequence += 1;
    sandbox->usage.requests += 1;
    sandbox->state = SULFUR_SANDBOX_PENDING;
    const sulfur_status status = windows_handle(sandbox, request, size);
    if (status != SULFUR_STATUS_SUCCESS) {
        sandbox->diagnostic.failure = SULFUR_SANDBOX_PROTOCOL;
        sandbox->state = SULFUR_SANDBOX_STOPPED;
    }
    return status;
}

sulfur_status sulfur_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_sandbox_reply *reply)
{
    if (sandbox == NULL || reply == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *reply = (sulfur_sandbox_reply){.status = sandbox->reply_status, .data = sandbox->reply_data,
        .size = sandbox->reply_size};
    sandbox->state = SULFUR_SANDBOX_IDLE;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_set_broker(sulfur_sandbox *sandbox, sulfur_sandbox_handler_function broker, void *user)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sandbox->broker = broker;
    sandbox->broker_user = user;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_attach(sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_ready_function ready, void *user)
{
    if (sandbox == NULL || ready == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sandbox->loop = loop;
    ready(sandbox, sandbox->state, user);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_detach(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sandbox->loop = NULL;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_sandbox_cancel(sulfur_sandbox *sandbox)
{
    if (sandbox != NULL && sandbox->state != SULFUR_SANDBOX_STOPPED) {
        sandbox->diagnostic.failure = SULFUR_SANDBOX_CANCELLED;
        sandbox->state = SULFUR_SANDBOX_STOPPED;
    }
}

sulfur_status sulfur_sandbox_close(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE && sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sandbox->state = SULFUR_SANDBOX_STOPPED;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_sandbox_diagnostic sulfur_sandbox_last_diagnostic(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? (sulfur_sandbox_diagnostic){0} : sandbox->diagnostic;
}

size_t sulfur_sandbox_format_diagnostic(const sulfur_sandbox_diagnostic *diagnostic, char *text, size_t capacity)
{
    static const char *const failures[] = {"ok", "execution policy", "worker launch", "worker descriptors",
        "worker privileges", "resource limits", "Landlock", "seccomp", "worker protocol", "output bytes",
        "broker calls", "cancelled", "wall time", "process CPU time", "worker exit", "live workers"};
    if (diagnostic == NULL || (text == NULL && capacity != 0)) {
        return 0;
    }
    const unsigned failure = diagnostic->failure;
    const char *resource = failure < sizeof(failures) / sizeof(*failures) ? failures[failure] : "unknown failure";
    const int length = snprintf(text, capacity, "%s (errno %d)", resource, diagnostic->system_error);
    return length > 0 ? (size_t)length : 0;
}

sulfur_sandbox_usage sulfur_sandbox_get_usage(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? (sulfur_sandbox_usage){0} : sandbox->usage;
}

void sulfur_sandbox_destroy(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return;
    }
    while (sandbox->bindings != NULL) {
        windows_binding *next = sandbox->bindings->next;
        free(sandbox->bindings);
        sandbox->bindings = next;
    }
    if (sandbox->context != NULL) {
        (void)sulfur_embed_context_destroy(sandbox->context);
    }
    sulfur_execution_policy_destroy(sandbox->policy);
    if (sandbox->release_request_state != NULL) {
        sandbox->release_request_state(sandbox->request_state);
    }
    free(sandbox->reply_data);
    free(sandbox);
}

int sulfur_sandbox_worker_run(int argc, char **argv, sulfur_sandbox_worker_function handle, void *user)
{
    (void)argc;
    (void)argv;
    (void)handle;
    (void)user;
    return 1;
}

int sulfur_sandbox_worker_run_with_setup(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_worker_function handle, void *user)
{
    (void)setup;
    return sulfur_sandbox_worker_run(argc, argv, handle, user);
}

int sulfur_sandbox_worker_run_with_runtime_threads(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_runtime_fd_function runtime_fd, sulfur_sandbox_worker_function handle, void *user)
{
    (void)runtime_fd;
    return sulfur_sandbox_worker_run_with_setup(argc, argv, setup, handle, user);
}

sulfur_status sulfur_sandbox_worker_call(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void *reply, size_t reply_capacity, size_t *reply_size)
{
    (void)worker;
    (void)request;
    (void)request_size;
    (void)reply;
    (void)reply_capacity;
    (void)reply_size;
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_embed_sandbox_worker_call(sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result)
{
    (void)worker;
    (void)name;
    (void)arguments;
    (void)count;
    (void)result;
    return SULFUR_STATUS_UNSUPPORTED;
}
#endif

