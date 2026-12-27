#define _DEFAULT_SOURCE

#include <sulfur/embed/sandbox.h>
#include "embed_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

enum {MAX_BROKER_NAME = 255, MAX_BROKER_ARGS = 32};

typedef struct broker_binding {
    char name[MAX_BROKER_NAME + 1];
    sulfur_embed_native_function call;
    void *user;
    size_t count, optional_count;
    sulfur_embed_value_kind result, arguments[MAX_BROKER_ARGS];
} broker_binding;

typedef struct broker_handle {
    sulfur_embed_sandbox_handle token;
    uint64_t identity;
    sulfur_execution_access access;
} broker_handle;

struct sulfur_embed_sandbox_broker {
    sulfur_execution_policy *policy;
    broker_binding *bindings;
    size_t binding_count;
    broker_handle *handles;
    size_t handle_count;
    void *pending_request;
    size_t pending_size;
    sulfur_embed_value pending_result;
};

static broker_binding *find_binding(sulfur_embed_sandbox_broker *broker, const char *name)
{
    for (size_t i = 0; i < broker->binding_count; ++i) {
        if (strcmp(broker->bindings[i].name, name) == 0) {
            return &broker->bindings[i];
        }
    }
    return NULL;
}

sulfur_status sulfur_embed_sandbox_broker_create(const sulfur_execution_policy *policy,
    sulfur_embed_sandbox_broker **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (policy == NULL || policy->mode != SULFUR_EXECUTION_SANDBOXED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_sandbox_broker *broker = calloc(1, sizeof(*broker));
    if (broker == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_execution_policy_copy(policy, &broker->policy);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(broker);
        return status;
    }
    *out = broker;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_binding(sulfur_embed_sandbox_broker *broker,
    const sulfur_embed_binding *binding, const sulfur_embed_value_kind *arguments, size_t count,
    sulfur_embed_value_kind result, size_t optional_count)
{
    if (broker == NULL || binding == NULL || binding->kind != SULFUR_EMBED_BIND_FUNCTION ||
        binding->as.function.call == NULL || binding->name == NULL || *binding->name == '\0' ||
        count > MAX_BROKER_ARGS || optional_count > count || (count != 0 && arguments == NULL) ||
        ((unsigned)result > SULFUR_EMBED_BUFFER && result != SULFUR_EMBED_SANDBOX_ANY_VALUE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t name_size = strlen(binding->name);
    const size_t space_size = binding->space == NULL ? 0 : strlen(binding->space);
    if (name_size > MAX_BROKER_NAME || space_size > MAX_BROKER_NAME ||
        space_size + (space_size != 0) + name_size > MAX_BROKER_NAME) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < count; ++i) {
        if ((unsigned)arguments[i] > SULFUR_EMBED_BUFFER) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    broker_binding entry = {.call = binding->as.function.call, .user = binding->as.function.user,
        .count = count, .optional_count = optional_count, .result = result};
    if (count != 0) {
        memcpy(entry.arguments, arguments, count * sizeof(*arguments));
    }
    if (space_size != 0) {
        memcpy(entry.name, binding->space, space_size);
        entry.name[space_size] = '.';
    }
    memcpy(entry.name + space_size + (space_size != 0), binding->name, name_size + 1U);
    if (!sulfur_execution_policy_allows(broker->policy, SULFUR_EXECUTION_BINDING, entry.name, 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (find_binding(broker, entry.name) != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (broker->binding_count >= SIZE_MAX / sizeof(entry)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    broker_binding *bindings = realloc(broker->bindings, (broker->binding_count + 1) * sizeof(entry));
    if (bindings == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    broker->bindings = bindings;
    bindings[broker->binding_count++] = entry;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_sandbox_broker_add(sulfur_embed_sandbox_broker *broker,
    const sulfur_embed_binding *binding, const sulfur_embed_value_kind *arguments, size_t count,
    sulfur_embed_value_kind result)
{
    return add_binding(broker, binding, arguments, count, result, 0);
}

sulfur_status sulfur_embed_sandbox_broker_add_typed(sulfur_embed_sandbox_broker *broker,
    const sulfur_embed_binding *binding, const sulfur_embed_signature *signature)
{
    const sulfur_status status = sulfur_embed_typed_binding_validate(signature);
    return status == SULFUR_STATUS_SUCCESS ? add_binding(broker, binding, signature->parameters,
        signature->count, signature->result, signature->optional_count) : status;
}

sulfur_status sulfur_embed_sandbox_broker_remove(sulfur_embed_sandbox_broker *broker, const char *name)
{
    if (broker == NULL || name == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    broker_binding *entry = find_binding(broker, name);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *entry = broker->bindings[--broker->binding_count];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status invoke(sulfur_embed_sandbox_broker *broker, const sulfur_embed_value *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    if (request->kind != SULFUR_EMBED_ARRAY || request->as.array.count != 2) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_value *name = &request->as.array.items[0], *args = &request->as.array.items[1];
    if (name->kind != SULFUR_EMBED_STRING || name->as.string.size == 0 || name->as.string.size > MAX_BROKER_NAME ||
        memchr(name->as.string.data, '\0', name->as.string.size) != NULL || args->kind != SULFUR_EMBED_ARRAY) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const broker_binding *selected = find_binding(broker, name->as.string.data);
    if (selected == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const broker_binding binding = *selected;
    const size_t count = args->as.array.count;
    const size_t required = binding.count - binding.optional_count;
    if (count < required || count > binding.count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (args->as.array.items[i].kind != binding.arguments[i] &&
            (i < required || args->as.array.items[i].kind != SULFUR_EMBED_NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_status status = binding.call(NULL, NULL, args->as.array.items, count, result,
        diagnostic, binding.user);
    const bool valid = binding.result == SULFUR_EMBED_SANDBOX_ANY_VALUE ?
        (unsigned)result->kind <= SULFUR_EMBED_BUFFER : result->kind == binding.result;
    return status == SULFUR_STATUS_SUCCESS && !valid ? SULFUR_STATUS_INVALID_PROGRAM : status;
}

static void drop_pending(sulfur_embed_sandbox_broker *broker)
{
    sulfur_embed_value_release(&broker->pending_result);
    free(broker->pending_request);
    broker->pending_request = NULL;
    broker->pending_size = 0;
}

/* A result larger than the reply buffer is kept with a copy of its request and reported as INVALID_RANGE with the
 * size it needs. The sandbox then repeats the same request with a buffer of that size, and the kept result is
 * encoded without calling the binding again. A failure carries a diagnostic, a message alone, or no payload. */
sulfur_status sulfur_embed_sandbox_broker_handle(const void *request, size_t request_size, void *reply,
    size_t capacity, size_t *reply_size, void *user)
{
    sulfur_embed_sandbox_broker *broker = user;
    if (broker == NULL || reply == NULL || reply_size == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reply_size = 0;
    sulfur_embed_value_limits limits;
    sulfur_execution_policy_value_limits(broker->policy, &limits);
    if (broker->pending_request != NULL) {
        const bool repeated = request_size == broker->pending_size &&
            (request_size == 0 || memcmp(request, broker->pending_request, request_size) == 0);
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (repeated) {
            status = embed_sandbox_encode_packet(&broker->pending_result, &limits, reply, capacity, reply_size);
        }
        drop_pending(broker);
        if (repeated) {
            return status;
        }
    }
    sulfur_embed_value input = {0}, result = {0};
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_status status = embed_sandbox_decode_packet(request, request_size, &limits, &input);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = invoke(broker, &input, &result, &diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = embed_sandbox_encode_packet(&result, &limits, reply, capacity, reply_size);
        if (status == SULFUR_STATUS_INVALID_RANGE && *reply_size > capacity &&
            (broker->pending_request = malloc(request_size != 0 ? request_size : 1)) != NULL) {
            if (request_size != 0) {
                memcpy(broker->pending_request, request, request_size);
            }
            broker->pending_size = request_size;
            broker->pending_result = result;
            result = (sulfur_embed_value){0};
        }
    } else {
        const sulfur_embed_value message = {.kind = SULFUR_EMBED_STRING,
            .as.string = {diagnostic.message, strnlen(diagnostic.message, sizeof(diagnostic.message) - 1)}};
        if (diagnostic.kind != SULFUR_EMBED_ERROR_NONE || diagnostic.native_code != 0 || diagnostic.detail[0] != '\0') {
            const sulfur_embed_value fields[] = {
                {.kind = SULFUR_EMBED_U64, .as.u64 = diagnostic.kind},
                {.kind = SULFUR_EMBED_I64, .as.i64 = diagnostic.native_code},
                message,
                {.kind = SULFUR_EMBED_STRING,
                    .as.string = {diagnostic.detail, strnlen(diagnostic.detail, sizeof(diagnostic.detail) - 1)}},
            };
            const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 4}};
            if (embed_sandbox_encode_packet(&encoded, &limits, reply, capacity, reply_size) != SULFUR_STATUS_SUCCESS) {
                *reply_size = 0;
            }
        }
        if (*reply_size == 0 && message.as.string.size != 0 &&
            embed_sandbox_encode_packet(&message, &limits, reply, capacity, reply_size) != SULFUR_STATUS_SUCCESS) {
            *reply_size = 0;
        }
    }
    sulfur_embed_value_release(&result);
    sulfur_embed_value_release(&input);
    return status;
}

static bool handle_access(sulfur_execution_access access)
{
    return access == SULFUR_EXECUTION_RESOURCE || access == SULFUR_EXECUTION_SCENE;
}

static bool token_matches(const unsigned char *left, const unsigned char *right)
{
    unsigned char difference = 0;
    for (size_t i = 0; i < SULFUR_EMBED_SANDBOX_HANDLE_BYTES; ++i) {
        difference |= left[i] ^ right[i];
    }
    return difference == 0;
}

sulfur_status sulfur_embed_sandbox_broker_issue(sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, uint64_t identity, sulfur_embed_sandbox_handle *handle)
{
    if (broker == NULL || handle == NULL || !handle_access(access) || identity == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    /* A scene-wide grant, SCENE identity 0, lets the host issue a handle for any Scene identity it chooses. */
    if (!sulfur_execution_policy_allows(broker->policy, access, NULL, identity) &&
        !(access == SULFUR_EXECUTION_SCENE && sulfur_execution_policy_allows(broker->policy, access, NULL, 0))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (broker->handle_count >= broker->policy->limits.resources ||
        broker->handle_count >= SIZE_MAX / sizeof(*broker->handles)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    broker_handle entry = {.identity = identity, .access = access};
#ifdef _WIN32
    if (BCryptGenRandom(NULL, entry.token.bytes, sizeof(entry.token.bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
#else
    ssize_t length;
    do {
        length = getrandom(entry.token.bytes, sizeof(entry.token.bytes), GRND_NONBLOCK);
    } while (length < 0 && errno == EINTR);
    if (length != sizeof(entry.token.bytes)) {
#endif
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    for (size_t i = 0; i < broker->handle_count; ++i) {
        if (token_matches(broker->handles[i].token.bytes, entry.token.bytes)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    broker_handle *handles = realloc(broker->handles, (broker->handle_count + 1) * sizeof(entry));
    if (handles == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    broker->handles = handles;
    handles[broker->handle_count++] = entry;
    *handle = entry.token;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_sandbox_broker_resolve(const sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, const sulfur_embed_value *handle, uint64_t *identity)
{
    if (broker == NULL || handle == NULL || identity == NULL || !handle_access(access) ||
        handle->kind != SULFUR_EMBED_BYTES || handle->as.bytes.size != SULFUR_EMBED_SANDBOX_HANDLE_BYTES ||
        handle->as.bytes.data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *identity = 0;
    for (size_t i = 0; i < broker->handle_count; ++i) {
        const broker_handle *entry = &broker->handles[i];
        if (entry->access == access && token_matches(entry->token.bytes, handle->as.bytes.data)) {
            *identity = entry->identity;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

void sulfur_embed_sandbox_broker_revoke(sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, uint64_t identity)
{
    if (broker == NULL) {
        return;
    }
    size_t i = 0;
    while (i < broker->handle_count) {
        broker_handle *entry = &broker->handles[i];
        if (entry->access == access && entry->identity == identity) {
            *entry = broker->handles[--broker->handle_count];
        } else {
            ++i;
        }
    }
}

void sulfur_embed_sandbox_broker_destroy(sulfur_embed_sandbox_broker *broker)
{
    if (broker != NULL) {
        drop_pending(broker);
        sulfur_execution_policy_destroy(broker->policy);
        free(broker->handles);
        free(broker->bindings);
        free(broker);
    }
}
