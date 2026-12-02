#include <sulfur/embed/webassembly.h>

#include "embed_internal.h"

#include <wasm_export.h>

#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

enum {WASM_ARGUMENT_LIMIT = 32, WASM_PAGE_BYTES = 65536, WASM_DEFAULT_POOL = 16U << 20};

typedef struct wasm_import_binding {
    struct wasm_import_binding *next;
    sulfur_embed_context *context;
    sulfur_embed_native_fn call;
    void *user;
    NativeSymbol symbol;
    char signature[WASM_ARGUMENT_LIMIT + 4];
    char *module, *name;
} wasm_import_binding;

typedef struct wasm_state {
    sulfur_embed_context *context;
    sulfur_embed_webassembly_config config;
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t environment;
    unsigned char *binary, *pool;
    size_t pool_size;
    wasm_import_binding *bindings;
    mtx_t lock;
    bool engine;
    atomic_bool interrupted;
} wasm_state;

static atomic_flag engine_active = ATOMIC_FLAG_INIT;

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_config *config, void **state,
    sulfur_embed_diagnostic *diagnostic)
{
    (void)diagnostic;
    wasm_state *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (mtx_init(&created->lock, mtx_plain) != thrd_success) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    atomic_init(&created->interrupted, false);
    created->context = context;
    created->config = config->adapter_config != NULL ?
        *(const sulfur_embed_webassembly_config *)config->adapter_config : (sulfur_embed_webassembly_config){0};
    const size_t memory = config->memory_limit_bytes != 0 ? config->memory_limit_bytes : 2U * WASM_DEFAULT_POOL;
    created->pool_size = memory / 2;
    if (created->pool_size < WASM_PAGE_BYTES || created->pool_size > UINT32_MAX ||
        created->config.instruction_limit > INT32_MAX) {
        mtx_destroy(&created->lock);
        free(created);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t pages = (uint32_t)(created->pool_size / WASM_PAGE_BYTES);
    if (created->config.memory_pages == 0 || created->config.memory_pages > pages) {
        created->config.memory_pages = pages;
    }
    if (created->config.stack_bytes == 0) {
        created->config.stack_bytes = 64U << 10;
    }
    if (created->config.instruction_limit == 0) {
        created->config.instruction_limit = 1000000U;
    }
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status initialize(void *user, sulfur_embed_diagnostic *diagnostic)
{
    wasm_state *state = user;
    if (atomic_flag_test_and_set(&engine_active)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "A WebAssembly context is already initialized");
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    state->pool = malloc(state->pool_size);
    if (state->pool == NULL) {
        atomic_flag_clear(&engine_active);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    RuntimeInitArgs args = {.mem_alloc_type = Alloc_With_Pool, .running_mode = Mode_Interp,
        .mem_alloc_option.pool = {.heap_buf = state->pool, .heap_size = (uint32_t)state->pool_size}};
    if (!wasm_runtime_full_init(&args)) {
        free(state->pool);
        state->pool = NULL;
        atomic_flag_clear(&engine_active);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    state->engine = true;
    return SULFUR_STATUS_SUCCESS;
}

static void release_module(wasm_state *state)
{
    if (state->environment != NULL) {
        wasm_runtime_destroy_exec_env(state->environment);
    }
    if (state->instance != NULL) {
        wasm_runtime_deinstantiate(state->instance);
    }
    if (state->module != NULL) {
        wasm_runtime_unload(state->module);
    }
    if (state->binary != NULL) {
        wasm_runtime_free(state->binary);
    }
}

static void destroy(void *user)
{
    wasm_state *state = user;
    if (state->engine) {
        release_module(state);
        wasm_runtime_destroy();
        atomic_flag_clear(&engine_active);
    }
    wasm_import_binding *binding = state->bindings;
    while (binding != NULL) {
        wasm_import_binding *next = binding->next;
        free(binding);
        binding = next;
    }
    free(state->pool);
    mtx_destroy(&state->lock);
    free(state);
}

static sulfur_status report(sulfur_embed_diagnostic *error, sulfur_status status, const char *message)
{
    error->kind = SULFUR_EMBED_ERROR_RUNTIME;
    snprintf(error->message, sizeof(error->message), "%s", message);
    return status;
}

static bool leb32(const unsigned char **cursor, const unsigned char *end, uint32_t *number)
{
    uint32_t value = 0;
    for (unsigned shift = 0; shift < 32 && *cursor < end; shift += 7) {
        const uint32_t part = *(*cursor)++;
        if (shift == 28 && part > 15) {
            return false;
        }
        value |= (part & 127U) << shift;
        if (part < 128U) {
            *number = value;
            return true;
        }
    }
    return false;
}

static bool inspect_binary(const unsigned char *binary, size_t size, uint32_t pages)
{
    if (size < 8 || memcmp(binary, "\0asm\1\0\0\0", 8) != 0) {
        return false;
    }
    const unsigned char *cursor = binary + 8, *end = binary + size;
    while (cursor < end) {
        const unsigned section = *cursor++;
        uint32_t length;
        if (!leb32(&cursor, end, &length) || length > (size_t)(end - cursor) || section == 8) {
            return false;
        }
        const unsigned char *next = cursor + length;
        if (section == 5) {
            uint32_t count, flags, minimum;
            if (!leb32(&cursor, next, &count) || count > 1 ||
                (count != 0 && (!leb32(&cursor, next, &flags) || flags > 1 ||
                    !leb32(&cursor, next, &minimum) || minimum > pages))) {
                return false;
            }
        }
        cursor = next;
    }
    return true;
}

static bool safe_imports_and_exports(wasm_module_t module)
{
    const int32_t imports = wasm_runtime_get_import_count(module);
    const int32_t exports = wasm_runtime_get_export_count(module);
    if (imports < 0 || exports < 0) {
        return false;
    }
    for (int32_t i = 0; i < imports; ++i) {
        wasm_import_t imported = {0};
        wasm_runtime_get_import_type(module, i, &imported);
        if (imported.kind != WASM_IMPORT_EXPORT_KIND_FUNC || !imported.linked) {
            return false;
        }
    }
    for (int32_t i = 0; i < exports; ++i) {
        wasm_export_t exported = {0};
        wasm_runtime_get_export_type(module, i, &exported);
        if (exported.kind == WASM_IMPORT_EXPORT_KIND_FUNC && exported.name != NULL &&
            (strcmp(exported.name, "__post_instantiate") == 0 || strcmp(exported.name, "__wasm_call_ctors") == 0)) {
            return false;
        }
    }
    return true;
}

static sulfur_status load(wasm_state *state, const void *data, size_t size, sulfur_embed_diagnostic *diagnostic)
{
    if (size > UINT32_MAX || size > state->pool_size || !inspect_binary(data, size, state->config.memory_pages)) {
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, "Expected bounded WebAssembly bytecode without a start section");
    }
    unsigned char *binary = wasm_runtime_malloc((uint32_t)size);
    if (binary == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(binary, data, size);
    char error[sizeof(diagnostic->message)] = {0};
    wasm_module_t module = wasm_runtime_load(binary, (uint32_t)size, error, sizeof(error));
    wasm_module_inst_t instance = NULL;
    wasm_exec_env_t environment = NULL;
    if (module != NULL && safe_imports_and_exports(module)) {
        const InstantiationArgs options = {.default_stack_size = state->config.stack_bytes,
            .max_memory_pages = state->config.memory_pages};
        instance = wasm_runtime_instantiate_ex(module, &options, error, sizeof(error));
        if (instance != NULL) {
            environment = wasm_runtime_create_exec_env(instance, state->config.stack_bytes);
        }
    }
    if (environment == NULL) {
        if (instance != NULL) {
            wasm_runtime_deinstantiate(instance);
        }
        if (module != NULL) {
            wasm_runtime_unload(module);
        }
        wasm_runtime_free(binary);
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM,
            error[0] != '\0' ? error : "Unavailable WebAssembly imports or unsupported startup functions");
    }
    mtx_lock(&state->lock);
    release_module(state);
    state->module = module;
    state->instance = instance;
    state->environment = environment;
    state->binary = binary;
    mtx_unlock(&state->lock);
    return SULFUR_STATUS_SUCCESS;
}

static bool put_operand(wasm_valkind_t kind, const sulfur_embed_value *value, wasm_val_t *operand)
{
    *operand = (wasm_val_t){.kind = kind};
    int64_t integer;
    double real;
    switch (kind) {
    case WASM_I32:
        if (sulfur_embed_value_to_i64(value, &integer) != SULFUR_STATUS_SUCCESS || integer < INT32_MIN || integer > INT32_MAX) {
            return false;
        }
        operand->of.i32 = (int32_t)integer;
        return true;
    case WASM_I64:
        return sulfur_embed_value_to_i64(value, &operand->of.i64) == SULFUR_STATUS_SUCCESS;
    case WASM_F32:
        if (sulfur_embed_value_to_f64(value, &real) != SULFUR_STATUS_SUCCESS || (isfinite(real) && fabs(real) > FLT_MAX)) {
            return false;
        }
        operand->of.f32 = (float)real;
        return true;
    case WASM_F64:
        return sulfur_embed_value_to_f64(value, &operand->of.f64) == SULFUR_STATUS_SUCCESS;
    default:
        return false;
    }
}

static bool get_operand(const wasm_val_t *operand, sulfur_embed_value *value)
{
    switch (operand->kind) {
    case WASM_I32:
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = operand->of.i32};
        return true;
    case WASM_I64:
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = operand->of.i64};
        return true;
    case WASM_F32:
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = operand->of.f32};
        return true;
    case WASM_F64:
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = operand->of.f64};
        return true;
    default:
        return false;
    }
}

static sulfur_status call(wasm_state *state, const sulfur_embed_request *request, sulfur_embed_value *value,
    sulfur_embed_diagnostic *diagnostic)
{
    if (state->module == NULL || request->as.call.name == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    wasm_function_inst_t function = wasm_runtime_lookup_function(state->instance, request->as.call.name);
    if (function == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, "Unknown WebAssembly function");
    }
    const unsigned count = wasm_func_get_param_count(function, state->instance);
    const unsigned results = wasm_func_get_result_count(function, state->instance);
    if (count != request->as.call.count || count > WASM_ARGUMENT_LIMIT || results > WASM_ARGUMENT_LIMIT) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    wasm_valkind_t kinds[WASM_ARGUMENT_LIMIT];
    wasm_val_t arguments[WASM_ARGUMENT_LIMIT], returned[WASM_ARGUMENT_LIMIT];
    wasm_func_get_param_types(function, state->instance, kinds);
    for (unsigned i = 0; i < count; ++i) {
        if (!put_operand(kinds[i], &request->as.call.arguments[i], &arguments[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    wasm_runtime_clear_exception(state->instance);
    wasm_runtime_set_instruction_count_limit(state->environment, (int)state->config.instruction_limit);
    if (atomic_exchange(&state->interrupted, false)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_INTERRUPTED;
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const bool executed = wasm_runtime_call_wasm_a(state->environment, function, results, returned, count, arguments);
    if (atomic_exchange(&state->interrupted, false)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_INTERRUPTED;
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (!executed) {
        const char *error = wasm_runtime_get_exception(state->instance);
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, error != NULL ? error : "WebAssembly execution failed");
    }
    sulfur_embed_value values[WASM_ARGUMENT_LIMIT];
    for (unsigned i = 0; i < results; ++i) {
        if (!get_operand(&returned[i], &values[i])) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (results <= 1) {
        *value = results == 1 ? values[0] : (sulfur_embed_value){0};
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {values, results}};
    return sulfur_embed_value_retain(&array, value);
}

static sulfur_status execute(void *user, const sulfur_embed_request *request, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic)
{
    wasm_state *state = user;
    switch (request->operation) {
    case SULFUR_EMBED_LOAD_ARTIFACT:
        return load(state, request->as.artifact.data, request->as.artifact.size, diagnostic);
    case SULFUR_EMBED_CALL:
        return call(state, request, result, diagnostic);
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
}

static void interrupt(void *user)
{
    wasm_state *state = user;
    atomic_store(&state->interrupted, true);
    mtx_lock(&state->lock);
    if (state->instance != NULL) {
        wasm_runtime_terminate(state->instance);
    }
    mtx_unlock(&state->lock);
}

static void *native(void *user)
{
    return user;
}

static const sulfur_embed_adapter adapter = {
    .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter), .name = "webassembly", .version = "2.4.6",
    .capabilities = SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_LOAD_ARTIFACT) | SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL) |
        SULFUR_EMBED_INTERRUPTIBLE | SULFUR_EMBED_MEMORY_LIMIT | SULFUR_EMBED_ISOLATED_CONTEXTS,
    .create = create, .initialize = initialize, .destroy = destroy, .execute = execute, .interrupt = interrupt,
    .native = native,
};

const sulfur_embed_adapter *sulfur_embed_webassembly_adapter(void)
{
    return &adapter;
}

static unsigned signature_kind(char code)
{
    switch (code) {
    case 'i': return WASM_I32;
    case 'I': return WASM_I64;
    case 'f': return WASM_F32;
    case 'F': return WASM_F64;
    default: return UINT8_MAX;
    }
}

static void invoke_import(wasm_exec_env_t environment, uint64_t *values)
{
    const wasm_import_binding *binding = wasm_runtime_get_function_attachment(environment);
    sulfur_embed_value arguments[WASM_ARGUMENT_LIMIT], result = {0};
    size_t count = 0;
    while (binding->signature[count + 1] != ')') {
        wasm_val_t wasm = {.kind = signature_kind(binding->signature[count + 1])};
        memcpy(&wasm.of, &values[count], sizeof(values[count]));
        (void)get_operand(&wasm, &arguments[count]);
        ++count;
    }
    const char result_type = binding->signature[count + 2];
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_status status = binding->call(binding->context, NULL, arguments, count, &result, &diagnostic, binding->user);
    if (status == SULFUR_STATUS_SUCCESS && result_type != '\0') {
        wasm_val_t wasm;
        if (put_operand(signature_kind(result_type), &result, &wasm)) {
            memcpy(values, &wasm.of, sizeof(*values));
        } else {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_embed_value_release(&result);
    if (status != SULFUR_STATUS_SUCCESS) {
        wasm_runtime_set_exception(wasm_runtime_get_module_inst(environment),
            diagnostic.message[0] != '\0' ? diagnostic.message : "WebAssembly import call failed");
    }
}

sulfur_status sulfur_embed_webassembly_register_import(sulfur_embed_context *context,
    const sulfur_embed_binding *binding, const char *signature)
{
    wasm_state *state = sulfur_embed_context_adapter(context) == &adapter ? sulfur_embed_native(context) : NULL;
    if (state == NULL || !state->engine || state->module != NULL || context->execution_depth != 0 ||
        binding == NULL || binding->kind != SULFUR_EMBED_BIND_FUNCTION || binding->as.function.call == NULL ||
        binding->space == NULL || *binding->space == '\0' || binding->name == NULL ||
        *binding->name == '\0' || signature == NULL || *signature != '(') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t module_size = strlen(binding->space), name_size = strlen(binding->name);
    char qualified[256];
    const int length = snprintf(qualified, sizeof(qualified), "%s.%s", binding->space, binding->name);
    if (length < 0 || (size_t)length >= sizeof(qualified) || strncmp(binding->space, "wasi", 4) == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_embed_config *policy = &context->config;
    if ((policy->execution_policy != NULL &&
            !sulfur_execution_policy_allows(policy->execution_policy, SULFUR_EXECUTION_BINDING, qualified, 0)) ||
        (policy->allow_binding != NULL && !policy->allow_binding(qualified, policy->policy_user))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *end = signature + 1;
    while (signature_kind(*end) != UINT8_MAX && end - signature <= WASM_ARGUMENT_LIMIT) {
        ++end;
    }
    if (*end++ != ')' || (*end != '\0' && (signature_kind(*end) == UINT8_MAX || end[1] != '\0'))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (const wasm_import_binding *entry = state->bindings; entry != NULL; entry = entry->next) {
        if (strcmp(entry->module, binding->space) == 0 && strcmp(entry->name, binding->name) == 0) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    wasm_import_binding *entry = calloc(1, sizeof(*entry) + module_size + name_size + 2);
    if (entry == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    entry->context = context;
    entry->call = binding->as.function.call;
    entry->user = binding->as.function.user;
    entry->module = (char *)(entry + 1);
    entry->name = entry->module + module_size + 1;
    memcpy(entry->module, binding->space, module_size + 1);
    memcpy(entry->name, binding->name, name_size + 1);
    memcpy(entry->signature, signature, strlen(signature) + 1);
    entry->symbol = (NativeSymbol){.symbol = entry->name, .signature = entry->signature, .attachment = entry};
    void (*function)(wasm_exec_env_t, uint64_t *) = invoke_import;
    static_assert(sizeof(function) == sizeof(entry->symbol.func_ptr));
    memcpy(&entry->symbol.func_ptr, &function, sizeof(function));
    if (!wasm_runtime_register_natives_raw(entry->module, &entry->symbol, 1)) {
        free(entry);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    entry->next = state->bindings;
    state->bindings = entry;
    return SULFUR_STATUS_SUCCESS;
}

static void *memory_address(sulfur_embed_context *context, uint32_t offset, size_t size)
{
    const wasm_state *state = sulfur_embed_context_adapter(context) == &adapter ? sulfur_embed_native(context) : NULL;
    if (state == NULL || state->instance == NULL || size == 0 || wasm_runtime_get_default_memory(state->instance) == NULL ||
        !wasm_runtime_validate_app_addr(state->instance, offset, size)) {
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(state->instance, offset);
}

sulfur_status sulfur_embed_webassembly_read_memory(sulfur_embed_context *context, uint32_t offset, void *data, size_t size)
{
    const void *address = data != NULL ? memory_address(context, offset, size) : NULL;
    if (address == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(data, address, size);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_webassembly_write_memory(sulfur_embed_context *context, uint32_t offset, const void *data, size_t size)
{
    void *address = data != NULL ? memory_address(context, offset, size) : NULL;
    if (address == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(address, data, size);
    return SULFUR_STATUS_SUCCESS;
}
