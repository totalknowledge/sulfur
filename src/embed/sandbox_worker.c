#define _DEFAULT_SOURCE

#include <sulfur/embed/sandbox.h>
#include "embed_internal.h"

#ifdef SULFUR_SANDBOX_PYTHON
#include <sulfur/embed/python.h>
#elif defined(SULFUR_SANDBOX_WEBASSEMBLY)
#include <sulfur/embed/webassembly.h>
#elif defined(SULFUR_SANDBOX_JAVA)
#include <sulfur/embed/java.h>
#else
#include <sulfur/embed/javascript.h>
#endif

#ifndef _WIN32
#include <endian.h>
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct script_worker script_worker;

typedef struct script_name {
    struct script_name *next;
    script_worker *state;
    size_t space_size;
    char name[];
} script_name;

typedef struct worker_callback {
    struct worker_callback *next;
    uint64_t id;
    sulfur_embed_value value;
} worker_callback;

struct script_worker {
    sulfur_embed_context *context;
    sulfur_sandbox_worker *active;
    script_name *bindings, *modules;
    const char *loading_module;
    worker_callback *callbacks;
    uint64_t next_callback;
    size_t callback_count, callback_limit;
};

static void callbacks_pop(script_worker *state, worker_callback **entry)
{
    worker_callback *removed = *entry;
    *entry = removed->next;
    sulfur_embed_value_release(&removed->value);
    free(removed);
    --state->callback_count;
}

static worker_callback **find_callback(script_worker *state, uint64_t id)
{
    worker_callback **entry = &state->callbacks;
    while (*entry != NULL && (*entry)->id != id) {
        entry = &(*entry)->next;
    }
    return entry;
}

static sulfur_status decode_callback(const void *data, size_t size, sulfur_embed_value *value, void *user)
{
    uint64_t id;
    if (size != sizeof(id)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    memcpy(&id, data, sizeof(id));
    const worker_callback *callback = *find_callback(user, id);
    return callback != NULL ? sulfur_embed_value_retain(&callback->value, value) : SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_status encode_callback(const sulfur_embed_value *value, const void **data, size_t *size, void *user)
{
    script_worker *state = user;
    if (state->callback_limit == 0 || value->as.runtime_object.context != state->context) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (state->callback_count >= state->callback_limit || state->next_callback == UINT64_MAX) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    worker_callback *callback = calloc(1, sizeof(*callback));
    if (callback == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_embed_value_retain(value, &callback->value);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(callback);
        return status;
    }
#ifdef _WIN32
    callback->id = ++state->next_callback;
#else
    callback->id = htole64(++state->next_callback);
#endif
    callback->next = state->callbacks;
    state->callbacks = callback;
    ++state->callback_count;
    *data = &callback->id;
    *size = sizeof(callback->id);
    return SULFUR_STATUS_SUCCESS;
}

static bool name_valid(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_STRING &&
        memchr(value->as.string.data, '\0', value->as.string.size) == NULL;
}

#if defined(SULFUR_SANDBOX_WEBASSEMBLY) || (!defined(SULFUR_SANDBOX_PYTHON) && !defined(SULFUR_SANDBOX_JAVA))
static bool allow_module(const char *name, void *user)
{
    const script_worker *state = user;
#ifdef SULFUR_SANDBOX_WEBASSEMBLY
    const size_t length = strlen(name);
    for (const script_name *entry = state->bindings; entry != NULL; entry = entry->next) {
        if (entry->space_size == length && strncmp(name, entry->name, length) == 0) return true;
    }
#else
    if (state->loading_module != NULL && strcmp(state->loading_module, name) == 0) {
        return true;
    }
    for (const script_name *module = state->modules; module != NULL; module = module->next) {
        if (strcmp(module->name, name) == 0) {
            return true;
        }
    }
#endif
    return false;
}
#endif

static int setup(const sulfur_execution_limits *limits, void *user)
{
    script_worker *state = user;
    sulfur_embed_configuration config = {.value_limits = &limits->values};
#ifdef SULFUR_SANDBOX_PYTHON
    static const sulfur_embed_python_configuration runtime_config = {.skip_site = true};
    const sulfur_embed_adapter *adapter = sulfur_embed_python_adapter();
#elif defined(SULFUR_SANDBOX_WEBASSEMBLY)
    static const sulfur_embed_webassembly_configuration runtime_config = {0};
    const sulfur_embed_adapter *adapter = sulfur_embed_webassembly_adapter();
    config.memory_limit_bytes = limits->memory_bytes / 2;
    config.allow_module = allow_module;
    config.policy_user = state;
#elif defined(SULFUR_SANDBOX_JAVA)
    (void)limits;
    const sulfur_embed_adapter *adapter = sulfur_embed_java_adapter();
    config.adapter_config = &sulfur_embed_java_worker_thread;
#else
    static const sulfur_embed_javascript_configuration runtime_config = {.stack_limit_bytes = 256U << 10};
    static sulfur_embed_adapter isolated;
    isolated = *sulfur_embed_javascript_adapter();
    isolated.capabilities |= SULFUR_EMBED_POLICY_ARTIFACTS;
    const sulfur_embed_adapter *adapter = &isolated;
    config.allow_module = allow_module;
    config.policy_user = state;
    config.memory_limit_bytes = limits->memory_bytes / 2;
#endif
#ifndef SULFUR_SANDBOX_JAVA
    config.adapter_config = &runtime_config;
#endif
    sulfur_status status = sulfur_embed_context_create(adapter, &config, &state->context, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(state->context);
    }
#ifdef SULFUR_SANDBOX_PYTHON
    if (status == SULFUR_STATUS_SUCCESS) {
        static const char setup_imports[] =
            "def _prepare_imports():\n"
            "    import sys, __future__, base64, bisect, collections.abc, contextlib, copy\n"
            "    import dataclasses, datetime, decimal, enum, fractions, functools, heapq\n"
            "    import inspect, json, operator, random, re, statistics, string, struct\n"
            "    import textwrap, types, typing, warnings, weakref\n"
            "    class SandboxImports:\n"
            "        def find_spec(self, fullname, path=None, target=None):\n"
            "            if fullname in sys.stdlib_module_names:\n"
            "                raise ModuleNotFoundError(\n"
            "                    f'Standard library module {fullname!r} is unavailable in the Python sandbox',\n"
            "                    name=fullname)\n"
            "    sys.meta_path.append(SandboxImports())\n"
            "_prepare_imports()\n"
            "del _prepare_imports\n";
        status = sulfur_embed_execute(state->context, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {.source = setup_imports, .size = sizeof(setup_imports) - 1}}, NULL);
    }
#endif
    return status == SULFUR_STATUS_SUCCESS ? 0 :
        status == SULFUR_STATUS_ALLOCATION_FAILED ? ENOMEM : EPROTO;
}

static sulfur_status broker_call(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    const script_name *endpoint = user;
    return embed_sandbox_worker_call(endpoint->state->active, endpoint->name, args, count, result, diagnostic);
}

static sulfur_status export_binding(script_worker *state, const sulfur_embed_value *fields, bool typed)
{
    const sulfur_embed_value *space = &fields[1];
    size_t optional_count = 0;
    if (typed && space->kind == SULFUR_EMBED_ARRAY && space->as.array.count == 2) {
        space = space->as.array.items;
        if (space[1].kind != SULFUR_EMBED_U64 || space[1].as.u64 > 32) return SULFUR_STATUS_INVALID_PROGRAM;
        optional_count = space[1].as.u64;
    }
    if (!name_valid(space) || !name_valid(&fields[2]) || fields[2].as.string.size == 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const size_t space_size = space->as.string.size;
    const size_t name_size = fields[2].as.string.size;
    const size_t length = space_size + (space_size != 0) + name_size;
    if (length >= 256) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    script_name *endpoint = malloc(sizeof(*endpoint) + length + 1);
    if (endpoint == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    endpoint->state = state;
    endpoint->space_size = space_size;
    snprintf(endpoint->name, length + 1, "%s%s%s", space->as.string.data,
        space_size != 0 ? "." : "", fields[2].as.string.data);
    const sulfur_embed_binding binding = {.space = space_size != 0 ? space->as.string.data : NULL,
        .name = fields[2].as.string.data, .kind = SULFUR_EMBED_BIND_FUNCTION,
        .as.function = {.call = broker_call, .user = endpoint}};
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (typed) {
        const size_t count = fields[3].kind == SULFUR_EMBED_ARRAY ? fields[3].as.array.count : 0;
        if (count > 0 && count <= 33) {
            const sulfur_embed_value *values = fields[3].as.array.items;
            sulfur_embed_value_kind types[33];
            size_t i = 0;
            for (; i < count; ++i) {
                if (values[i].kind != SULFUR_EMBED_U64 || values[i].as.u64 > SULFUR_EMBED_BUFFER ||
                    (i != 0 && values[i].as.u64 == SULFUR_EMBED_NULL)) break;
                types[i] = values[i].as.u64;
            }
            if (i == count)
                status = sulfur_embed_register_typed_binding(state->context, &binding,
                    &(sulfur_embed_signature){.parameters = types + 1, .count = count - 1,
                        .result = types[0], .optional_count = optional_count});
        }
    } else {
#ifdef SULFUR_SANDBOX_WEBASSEMBLY
        if (name_valid(&fields[3]))
            status = sulfur_embed_webassembly_register_import(state->context, &binding, fields[3].as.string.data);
#else
        if (fields[3].kind == SULFUR_EMBED_NULL)
            status = sulfur_embed_register_bindings(state->context, &binding, 1);
#endif
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        endpoint->next = state->bindings;
        state->bindings = endpoint;
    } else {
        free(endpoint);
    }
    return status;
}

static sulfur_status load_module(script_worker *state, const sulfur_embed_request *request)
{
    const char *name = request->as.module.name;
    const size_t length = strlen(name);
    script_name *module = malloc(sizeof(*module) + length + 1);
    if (module == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(module->name, name, length + 1);
    state->loading_module = module->name;
    const sulfur_status status = sulfur_embed_execute(state->context, request, NULL);
    state->loading_module = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        module->next = state->modules;
        state->modules = module;
    } else {
        free(module);
    }
    return status;
}

static sulfur_status execute(script_worker *state, const sulfur_embed_value *input, sulfur_embed_value *value,
    sulfur_embed_diagnostic *diagnostic)
{
    if (input->kind != SULFUR_EMBED_ARRAY || (input->as.array.count != 4 && input->as.array.count != 6)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_embed_value *fields = input->as.array.items;
    state->callback_limit = 0;
    if (input->as.array.count == 6) {
        const size_t size = fields[5].kind == SULFUR_EMBED_BYTES ? fields[5].as.bytes.size : 0;
        if (fields[4].kind != SULFUR_EMBED_U64 || fields[4].as.u64 > SIZE_MAX ||
            fields[5].kind != SULFUR_EMBED_BYTES || size % sizeof(uint64_t) != 0 ||
            size / sizeof(uint64_t) > fields[4].as.u64) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        state->callback_limit = (size_t)fields[4].as.u64;
        const unsigned char *ids = fields[5].as.bytes.data;
        for (size_t i = 0; i < size; i += sizeof(uint64_t)) {
            uint64_t id;
            memcpy(&id, ids + i, sizeof(id));
            worker_callback **callback = find_callback(state, id);
            if (*callback != NULL) {
                callbacks_pop(state, callback);
            }
        }
    }
    if (fields[0].kind != SULFUR_EMBED_U64 || fields[0].as.u64 >= SULFUR_EMBED_OPERATION_COUNT) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_embed_request request = {.operation = fields[0].as.u64};
    const char *name = name_valid(&fields[1]) ? fields[1].as.string.data : NULL;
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
    case SULFUR_EMBED_LOAD_MODULE:
        if (name == NULL || fields[2].kind != SULFUR_EMBED_STRING) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        request.as.module.name = name;
        request.as.module.source = fields[2].as.string.data;
        request.as.module.size = fields[2].as.string.size;
        return load_module(state, &request);
    case SULFUR_EMBED_LOAD_ARTIFACT:
        if (fields[2].kind != SULFUR_EMBED_BYTES || fields[2].as.bytes.size == 0) {
            diagnostic->kind = SULFUR_EMBED_ERROR_CONVERSION;
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
#if !defined(SULFUR_SANDBOX_WEBASSEMBLY) && !defined(SULFUR_SANDBOX_JAVA)
        if (fields[1].kind != SULFUR_EMBED_BOOL || !fields[1].as.boolean) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic->message, "Artifact digest was not approved by the execution policy");
            return SULFUR_STATUS_UNSUPPORTED;
        }
#endif
        request.as.artifact.data = fields[2].as.bytes.data;
        request.as.artifact.size = fields[2].as.bytes.size;
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS:
    case SULFUR_EMBED_REGISTER_TYPED_BINDING:
        return export_binding(state, fields, request.operation == SULFUR_EMBED_REGISTER_TYPED_BINDING);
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
        const sulfur_status status = sulfur_embed_execute(state->context, &request, NULL);
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = processed};
        return status;
    }
    case SULFUR_EMBED_COLLECT:
    case SULFUR_EMBED_LIST_VARIABLES:
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_embed_execute(state->context, &request, value);
}

static sulfur_status handle(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void *reply, size_t capacity, size_t *reply_size, void *user)
{
    if (request_size == 0) {
        *reply_size = 0;
        return SULFUR_STATUS_SUCCESS;
    }
    script_worker *state = user;
    sulfur_embed_value input = {0}, result = {0};
    sulfur_status status = embed_value_decode(request, request_size, &state->context->value_limits, &input, decode_callback, state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    state->active = worker;
    sulfur_embed_diagnostic diagnostic = {0};
    status = execute(state, &input, &result, &diagnostic);
    state->active = NULL;
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic.kind == SULFUR_EMBED_ERROR_NONE) {
            diagnostic = *sulfur_embed_last_diagnostic(state->context);
        }
    } else if (result.kind > SULFUR_EMBED_BUFFER &&
        (result.kind != SULFUR_EMBED_CALLABLE || state->callback_limit == 0)) {
        sulfur_embed_value_release(&result);
        status = SULFUR_STATUS_UNSUPPORTED;
        diagnostic.kind = SULFUR_EMBED_ERROR_CONVERSION;
        snprintf(diagnostic.message, sizeof(diagnostic.message), "Result type cannot cross the sandbox boundary");
    }
    sulfur_embed_value fields[] = {
        result,
        {.kind = SULFUR_EMBED_U64, .as.u64 = diagnostic.kind},
        {.kind = SULFUR_EMBED_I64, .as.i64 = diagnostic.native_code},
        {.kind = SULFUR_EMBED_STRING, .as.string = {diagnostic.message, strlen(diagnostic.message)}},
        {.kind = SULFUR_EMBED_STRING, .as.string = {diagnostic.detail, strlen(diagnostic.detail)}},
    };
    const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 5}};
    worker_callback *previous = state->callbacks;
    sulfur_status written = embed_value_encode(&encoded, &state->context->value_limits, reply, capacity, reply_size, encode_callback, state);
    if (written == SULFUR_STATUS_INVALID_RANGE && *reply_size > capacity) {
        /* Larger than a packet: encode again into an exact buffer that the transport sends as a payload. */
        while (state->callbacks != previous) {
            callbacks_pop(state, &state->callbacks);
        }
        void *large = sandbox_worker_reply(worker, *reply_size);
        if (large != NULL) {
            const size_t needed = *reply_size;
            written = embed_value_encode(&encoded, &state->context->value_limits, large, needed, reply_size,
                encode_callback, state);
        }
    }
    if (written != SULFUR_STATUS_SUCCESS) {
        while (state->callbacks != previous) {
            callbacks_pop(state, &state->callbacks);
        }
        if (written == SULFUR_STATUS_RESOURCE_BUSY || written == SULFUR_STATUS_UNSUPPORTED) {
            status = written;
            fields[0] = (sulfur_embed_value){0};
            fields[1].as.u64 = SULFUR_EMBED_ERROR_CONVERSION;
            static const char message[] = "Could not retain worker callback";
            fields[3].as.string.data = message;
            fields[3].as.string.size = sizeof(message) - 1;
            written = embed_sandbox_encode_packet(&encoded, &state->context->value_limits, reply, capacity, reply_size);
        }
    }
    sulfur_embed_value_release(&result);
    sulfur_embed_value_release(&input);
    return written == SULFUR_STATUS_SUCCESS ? status : written;
}

static void names_destroy(script_name *names)
{
    while (names != NULL) {
        script_name *next = names->next;
        free(names);
        names = next;
    }
}

#ifdef SULFUR_SANDBOX_JAVA
static int java_runtime_fd(void *user)
{
    (void)user;
    return sulfur_embed_java_runtime_image_fd();
}
#endif

int main(int argc, char **argv)
{
    script_worker state = {0};
#ifdef SULFUR_SANDBOX_JAVA
    const int result = sulfur_sandbox_worker_run_with_runtime_threads(argc, argv, setup, java_runtime_fd, handle, &state);
#else
    const int result = sulfur_sandbox_worker_run_with_setup(argc, argv, setup, handle, &state);
#endif
    if (state.context != NULL) {
        while (state.callbacks != NULL) {
            callbacks_pop(&state, &state.callbacks);
        }
        (void)sulfur_embed_context_destroy(state.context);
    }
    names_destroy(state.modules);
    names_destroy(state.bindings);
    return result;
}
