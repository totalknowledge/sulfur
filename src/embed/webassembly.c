#include <sulfur/embed/webassembly.h>

#include "embed_internal.h"
#include "adapter_internal.h"

#include <wasm_export.h>

#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

bool wasm_check_utf8_str(const uint8_t *bytes, uint32_t size);

enum {WASM_ARGUMENT_LIMIT = 32, WASM_PAGE_BYTES = 65536, WASM_DEFAULT_POOL = 16U << 20};

typedef struct wasm_import_binding {
    struct wasm_import_binding *next;
    sulfur_embed_context *context;
    sulfur_embed_native_function call;
    void *user;
    NativeSymbol symbol;
    char signature[WASM_ARGUMENT_LIMIT + 4];
    sulfur_embed_value_kind parameters[WASM_ARGUMENT_LIMIT], result;
    size_t parameter_count, optional_count;
    bool typed;
    char *module, *name;
} wasm_import_binding;

typedef struct wasm_state {
    sulfur_embed_context *context;
    sulfur_embed_webassembly_configuration config;
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t environment;
    unsigned char *binary;
    size_t memory_limit, allocated;
    wasm_import_binding *bindings;
    mtx_t lock;
    bool engine;
    atomic_bool interrupted;
} wasm_state;

typedef union wasm_allocation {
    max_align_t alignment;
    struct { wasm_state *owner; size_t bytes; } allocation;
} wasm_allocation;

static once_flag runtime_once = ONCE_FLAG_INIT;
static mtx_t runtime_lock;
static bool runtime_lock_ready;
static size_t runtime_users;
static thread_local wasm_state *active_allocator;

static void initialize_runtime_lock(void)
{
    runtime_lock_ready = mtx_init(&runtime_lock, mtx_plain) == thrd_success;
}

static void *allocate_wasm(mem_alloc_usage_t usage, unsigned size)
{
    wasm_state *owner = active_allocator;
    const size_t bytes = sizeof(wasm_allocation) + size;
    if (bytes < sizeof(wasm_allocation) ||
        (owner != NULL && bytes > owner->memory_limit - owner->allocated)) return NULL;
    wasm_allocation *allocation = usage == Alloc_For_LinearMemory ? calloc(1, bytes) : malloc(bytes);
    if (allocation == NULL) return NULL;
    allocation->allocation.owner = owner;
    allocation->allocation.bytes = bytes;
    if (owner != NULL) owner->allocated += bytes;
    return allocation + 1;
}

static void free_wasm(mem_alloc_usage_t usage, void *pointer)
{
    (void)usage;
    if (pointer == NULL) return;
    wasm_allocation *allocation = (wasm_allocation *)pointer - 1;
    if (allocation->allocation.owner != NULL) {
        allocation->allocation.owner->allocated -= allocation->allocation.bytes;
    }
    free(allocation);
}

static void *reallocate_wasm(mem_alloc_usage_t usage, bool mapped, void *pointer, unsigned size)
{
    (void)mapped;
    if (pointer == NULL) return allocate_wasm(usage, size);
    wasm_allocation *allocation = (wasm_allocation *)pointer - 1;
    wasm_state *owner = allocation->allocation.owner;
    const size_t previous = allocation->allocation.bytes;
    const size_t bytes = sizeof(*allocation) + size;
    if (bytes < sizeof(*allocation) ||
        (owner != NULL && bytes > owner->memory_limit - owner->allocated + previous)) return NULL;
    allocation = realloc(allocation, bytes);
    if (allocation == NULL) return NULL;
    if (usage == Alloc_For_LinearMemory && bytes > previous) {
        memset((uint8_t *)allocation + previous, 0, bytes - previous);
    }
    allocation->allocation.bytes = bytes;
    if (owner != NULL) owner->allocated = owner->allocated - previous + bytes;
    return allocation + 1;
}

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config, void **state,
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
        *(const sulfur_embed_webassembly_configuration *)config->adapter_config : (sulfur_embed_webassembly_configuration){0};
    const size_t memory = config->memory_limit_bytes != 0 ? config->memory_limit_bytes : 2U * WASM_DEFAULT_POOL;
    created->memory_limit = memory;
    if (memory / 2 < WASM_PAGE_BYTES || memory / 2 > UINT32_MAX ||
        created->config.instruction_limit > INT32_MAX) {
        mtx_destroy(&created->lock);
        free(created);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t pages = (uint32_t)(memory / 2 / WASM_PAGE_BYTES);
    if (created->config.memory_pages == 0 || created->config.memory_pages > pages) {
        created->config.memory_pages = pages;
    }
    if (created->config.stack_bytes == 0) {
        created->config.stack_bytes = 64U << 10;
    }
    if (created->config.instruction_limit == 0) {
        created->config.instruction_limit = 10000000U;
    }
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status initialize(void *user, sulfur_embed_diagnostic *diagnostic)
{
    wasm_state *state = user;
    (void)diagnostic;
    call_once(&runtime_once, initialize_runtime_lock);
    if (!runtime_lock_ready) return SULFUR_STATUS_INITIALIZATION_FAILED;
    mtx_lock(&runtime_lock);
    if (runtime_users == 0) {
        RuntimeInitArgs args = {.mem_alloc_type = Alloc_With_Allocator, .running_mode = Mode_Interp};
        typeof(&allocate_wasm) allocate = allocate_wasm;
        typeof(&reallocate_wasm) reallocate = reallocate_wasm;
        typeof(&free_wasm) release = free_wasm;
        static_assert(sizeof(allocate) == sizeof(args.mem_alloc_option.allocator.malloc_func));
        memcpy(&args.mem_alloc_option.allocator.malloc_func, &allocate, sizeof(allocate));
        memcpy(&args.mem_alloc_option.allocator.realloc_func, &reallocate, sizeof(reallocate));
        memcpy(&args.mem_alloc_option.allocator.free_func, &release, sizeof(release));
        wasm_state *previous = active_allocator;
        active_allocator = NULL;
        const bool initialized = wasm_runtime_full_init(&args);
        active_allocator = previous;
        if (!initialized) {
            mtx_unlock(&runtime_lock);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    ++runtime_users;
    mtx_unlock(&runtime_lock);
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
        mtx_lock(&runtime_lock);
        release_module(state);
        if (--runtime_users == 0) wasm_runtime_destroy();
        mtx_unlock(&runtime_lock);
    }
    wasm_import_binding *binding = state->bindings;
    while (binding != NULL) {
        wasm_import_binding *next = binding->next;
        free(binding);
        binding = next;
    }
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

static sulfur_status safe_imports_and_exports(wasm_state *state, wasm_module_t module,
    sulfur_embed_diagnostic *diagnostic)
{
    const int32_t imports = wasm_runtime_get_import_count(module);
    const int32_t exports = wasm_runtime_get_export_count(module);
    if (imports < 0 || exports < 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    for (int32_t i = 0; i < imports; ++i) {
        wasm_import_t imported = {0};
        wasm_runtime_get_import_type(module, i, &imported);
        if (imported.kind != WASM_IMPORT_EXPORT_KIND_FUNC || !imported.linked ||
            imported.module_name == NULL || imported.name == NULL) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        const sulfur_embed_configuration *config = &state->context->config;
        const wasm_import_binding *binding = state->bindings;
        while (binding != NULL && (strcmp(binding->module, imported.module_name) != 0 ||
            strcmp(binding->name, imported.name) != 0)) {
            binding = binding->next;
        }
        if (binding == NULL || !sulfur_embed_module_allowed(config, imported.module_name)) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            snprintf(diagnostic->message, sizeof(diagnostic->message), "WebAssembly import denied: %s.%s",
                imported.module_name, imported.name);
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    for (int32_t i = 0; i < exports; ++i) {
        wasm_export_t exported = {0};
        wasm_runtime_get_export_type(module, i, &exported);
        if (exported.kind == WASM_IMPORT_EXPORT_KIND_FUNC && exported.name != NULL &&
            (strcmp(exported.name, "__post_instantiate") == 0 || strcmp(exported.name, "__wasm_call_ctors") == 0)) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static wasm_module_inst_t instantiate(const wasm_state *state, wasm_module_t module, char *error, uint32_t capacity)
{
    InstantiationArgs options = {.default_stack_size = state->config.stack_bytes};
    wasm_module_inst_t instance = wasm_runtime_instantiate_ex(module, &options, error, capacity);
    if (instance == NULL) return NULL;
    // WAMR warns when max_memory_pages exceeds the module's own maximum, which it lowers to one
    // large page when memory cannot grow. Override only a maximum above the limit. No guest code
    // has run yet, so the first instance can be replaced.
    const wasm_memory_inst_t memory = wasm_runtime_get_default_memory(instance);
    if (memory == NULL || wasm_memory_get_max_page_count(memory) <= state->config.memory_pages) return instance;
    wasm_runtime_deinstantiate(instance);
    options.max_memory_pages = state->config.memory_pages;
    return wasm_runtime_instantiate_ex(module, &options, error, capacity);
}

static sulfur_status load(wasm_state *state, const void *data, size_t size, sulfur_embed_diagnostic *diagnostic)
{
    if (state->context->references != 0) return SULFUR_STATUS_RESOURCE_BUSY;
    if (size > UINT32_MAX || size > state->memory_limit || !inspect_binary(data, size, state->config.memory_pages)) {
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, "Expected bounded WebAssembly bytecode without a start section");
    }
    unsigned char *binary = wasm_runtime_malloc((uint32_t)size);
    if (binary == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(binary, data, size);
    char error[sizeof(diagnostic->message)] = {0};
    mtx_lock(&runtime_lock);
    wasm_import_binding *unregistered = state->bindings;
    for (; unregistered != NULL; unregistered = unregistered->next) {
        if (!wasm_runtime_register_natives_raw(unregistered->module, &unregistered->symbol, 1)) break;
    }
    wasm_module_t module = unregistered == NULL ? wasm_runtime_load(binary, (uint32_t)size, error, sizeof(error)) : NULL;
    for (wasm_import_binding *entry = state->bindings; entry != unregistered; entry = entry->next) {
        (void)wasm_runtime_unregister_natives(entry->module, &entry->symbol);
    }
    mtx_unlock(&runtime_lock);
    wasm_module_inst_t instance = NULL;
    wasm_exec_env_t environment = NULL;
    const sulfur_status checked = module != NULL ? safe_imports_and_exports(state, module, diagnostic) : SULFUR_STATUS_INVALID_PROGRAM;
    if (checked == SULFUR_STATUS_SUCCESS) {
        instance = instantiate(state, module, error, sizeof(error));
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
        if (checked == SULFUR_STATUS_UNSUPPORTED) return checked;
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

static const char structured_prefix[] = "__sulfur_embed_v1_";
static const char scratch_export[] = "__sulfur_embed_scratch_v1";

static void *guest_span(wasm_module_inst_t instance, uint32_t offset, uint32_t size);

static sulfur_status find_export(wasm_state *state, const char *name, wasm_function_inst_t *function, bool *structured)
{
    const size_t length = strlen(name);
    if (length == 0 || strcmp(name, scratch_export) == 0 ||
        strncmp(name, structured_prefix, sizeof(structured_prefix) - 1) == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (length > UINT32_MAX - sizeof(structured_prefix) ||
        length > state->memory_limit - sizeof(structured_prefix)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char local[256];
    const size_t size = sizeof(structured_prefix) + length;
    char *exported = size <= sizeof(local) ? local : wasm_runtime_malloc((uint32_t)size);
    if (exported == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(exported, structured_prefix, sizeof(structured_prefix) - 1);
    memcpy(exported + sizeof(structured_prefix) - 1, name, length + 1);
    *function = wasm_runtime_lookup_function(state->instance, exported);
    if (exported != local) {
        wasm_runtime_free(exported);
    }
    *structured = *function != NULL;
    if (!*structured) {
        *function = wasm_runtime_lookup_function(state->instance, name);
    }
    return *function != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_PROGRAM;
}

static sulfur_status encode_callable(const sulfur_embed_value *value, const void **data, size_t *size, void *user)
{
    const char *name = sulfur_embed_value_owner_data(value, user, free);
    if (name == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *data = name;
    *size = strlen(name);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_callable(const void *data, size_t size, sulfur_embed_value *value, void *user)
{
    wasm_state *state = user;
    if (size == 0 || memchr(data, 0, size) != NULL || !wasm_check_utf8_str(data, (uint32_t)size)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *name = sulfur_embed_copy_source(data, size);
    if (name == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    wasm_function_inst_t function;
    bool structured;
    sulfur_status status = find_export(state, name, &function, &structured);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_value_runtime_object(state->context, SULFUR_EMBED_CALLABLE, name, free, name, value);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(name);
    }
    return status;
}

static bool structured_signature(wasm_state *state, wasm_function_inst_t function)
{
    if (wasm_func_get_param_count(function, state->instance) != 2 ||
        wasm_func_get_result_count(function, state->instance) != 1) {
        return false;
    }
    wasm_valkind_t types[2], actual;
    wasm_func_get_param_types(function, state->instance, types);
    wasm_func_get_result_types(function, state->instance, &actual);
    return types[0] == WASM_I32 && types[1] == WASM_I32 && actual == WASM_I64;
}

static sulfur_status execution_failed(wasm_state *state, sulfur_embed_diagnostic *diagnostic)
{
    if (atomic_exchange(&state->interrupted, false)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_INTERRUPTED;
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const char *error = wasm_runtime_get_exception(state->instance);
    return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, error != NULL ? error : "WebAssembly execution failed");
}

static sulfur_status call_structured(wasm_state *state, wasm_function_inst_t function,
    const sulfur_embed_request *request, sulfur_embed_value *value, sulfur_embed_diagnostic *diagnostic)
{
    wasm_global_inst_t scratch;
    if (!structured_signature(state, function) ||
        !wasm_runtime_get_export_global_inst(state->instance, scratch_export, &scratch) ||
        scratch.kind != WASM_I32 || scratch.is_mutable || scratch.global_data == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_PROGRAM, "Invalid WebAssembly structured export signature");
    }
    const sulfur_embed_value input = {.kind = SULFUR_EMBED_ARRAY,
        .as.array = {request->as.call.arguments, request->as.call.count}};
    size_t size;
    sulfur_status status = embed_value_encode(&input, &state->context->value_limits, NULL, 0, &size, encode_callable, state->context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t descriptor_offset;
    memcpy(&descriptor_offset, scratch.global_data, sizeof(descriptor_offset));
    const uint8_t *descriptor = guest_span(state->instance, descriptor_offset, 8);
    if (descriptor == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t offset = (uint32_t)descriptor[0] | (uint32_t)descriptor[1] << 8 |
        (uint32_t)descriptor[2] << 16 | (uint32_t)descriptor[3] << 24;
    const uint32_t capacity = (uint32_t)descriptor[4] | (uint32_t)descriptor[5] << 8 |
        (uint32_t)descriptor[6] << 16 | (uint32_t)descriptor[7] << 24;
    if (size > capacity) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *memory = guest_span(state->instance, offset, (uint32_t)size);
    if (memory == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    status = embed_value_encode(&input, &state->context->value_limits, memory, size, &size, encode_callable,
        state->context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    wasm_val_t arguments[] = {{.kind = WASM_I32, .of.i32 = (int32_t)offset},
        {.kind = WASM_I32, .of.i32 = (int32_t)size}};
    wasm_val_t returned;
    if (!wasm_runtime_call_wasm_a(state->environment, function, 1, &returned, 2, arguments) ||
        atomic_load(&state->interrupted)) {
        return execution_failed(state, diagnostic);
    }
    const uint64_t span = (uint64_t)returned.of.i64;
    const uint32_t bytes = (uint32_t)(span >> 32);
    if (bytes == 0 || bytes > state->context->value_limits.max_encoded_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const void *result = guest_span(state->instance, (uint32_t)span, bytes);
    if (result == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return embed_value_decode(result, bytes, &state->context->value_limits, value, decode_callable, state);
}

static sulfur_status call(wasm_state *state, const sulfur_embed_request *request, sulfur_embed_value *value,
    sulfur_embed_diagnostic *diagnostic)
{
    const char *name = request->as.call.name;
    if (request->as.call.callable != NULL) {
        name = sulfur_embed_value_owner_data(request->as.call.callable, state->context, free);
    }
    if (state->module == NULL || name == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    wasm_function_inst_t function;
    bool structured;
    const sulfur_status status = find_export(state, name, &function, &structured);
    if (status != SULFUR_STATUS_SUCCESS) {
        return report(diagnostic, status, "Unknown or invalid WebAssembly function");
    }
    wasm_runtime_clear_exception(state->instance);
    wasm_runtime_set_instruction_count_limit(state->environment, (int)state->config.instruction_limit);
    if (atomic_exchange(&state->interrupted, false)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_INTERRUPTED;
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (structured) {
        return call_structured(state, function, request, value, diagnostic);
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
    const bool executed = wasm_runtime_call_wasm_a(state->environment, function, results, returned, count, arguments);
    if (!executed || atomic_load(&state->interrupted)) {
        return execution_failed(state, diagnostic);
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

static sulfur_status register_typed(wasm_state *state, const sulfur_embed_binding *binding,
    const sulfur_embed_signature *signature);

static sulfur_status execute(void *user, const sulfur_embed_request *request, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic)
{
    wasm_state *state = user;
    wasm_state *previous = active_allocator;
    active_allocator = state;
    sulfur_status status;
    switch (request->operation) {
    case SULFUR_EMBED_LOAD_ARTIFACT:
        status = load(state, request->as.artifact.data, request->as.artifact.size, diagnostic);
        break;
    case SULFUR_EMBED_CALL:
        status = call(state, request, result, diagnostic);
        break;
    case SULFUR_EMBED_REGISTER_TYPED_BINDING:
        status = register_typed(state, request->as.typed_binding.binding, request->as.typed_binding.signature);
        break;
    default:
        status = SULFUR_STATUS_UNSUPPORTED;
        break;
    }
    active_allocator = previous;
    return status;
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

static sulfur_status acquire_thread(void *user)
{
    (void)user;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_embed_adapter adapter = {
    .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter), .name = "webassembly", .version = "2.4.6",
    .capabilities = SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_LOAD_ARTIFACT) | SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL) |
        SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_TYPED_BINDING) |
        SULFUR_EMBED_INTERRUPTIBLE | SULFUR_EMBED_MEMORY_LIMIT | SULFUR_EMBED_ISOLATED_CONTEXTS |
        SULFUR_EMBED_MULTIPLE_CONTEXTS | SULFUR_EMBED_CONCURRENT_CONTEXTS | SULFUR_EMBED_THREAD_HANDOFF |
        SULFUR_EMBED_MODULE_POLICY | SULFUR_EMBED_POLICY_ARTIFACTS | SULFUR_EMBED_RESTRICTED_EXECUTION |
        SULFUR_EMBED_TYPED_ARRAYS | SULFUR_EMBED_TYPED_MAPS | SULFUR_EMBED_TYPED_BUFFERS |
        SULFUR_EMBED_TYPED_OPTIONALS | SULFUR_EMBED_TYPED_CALLABLES,
    .create = create, .initialize = initialize, .destroy = destroy, .execute = execute, .interrupt = interrupt,
    .native = native, .acquire_thread = acquire_thread,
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

static bool structured_kind(sulfur_embed_value_kind kind)
{
    return kind == SULFUR_EMBED_ARRAY || kind == SULFUR_EMBED_MAP || kind == SULFUR_EMBED_BUFFER;
}

static bool span_kind(sulfur_embed_value_kind kind)
{
    return kind == SULFUR_EMBED_STRING || kind == SULFUR_EMBED_BYTES || kind == SULFUR_EMBED_CALLABLE ||
        structured_kind(kind);
}

static char typed_operand(sulfur_embed_value_kind kind)
{
    switch (kind) {
    case SULFUR_EMBED_BOOL: return 'i';
    case SULFUR_EMBED_I64:
    case SULFUR_EMBED_U64: return 'I';
    case SULFUR_EMBED_F64: return 'F';
    default: return span_kind(kind) ? 'i' : '\0';
    }
}

static void *guest_span(wasm_module_inst_t instance, uint32_t offset, uint32_t size)
{
    return wasm_runtime_get_default_memory(instance) != NULL && wasm_runtime_validate_app_addr(instance, offset, size) ?
        wasm_runtime_addr_app_to_native(instance, offset) : NULL;
}

static sulfur_status typed_argument(const wasm_import_binding *binding, wasm_module_inst_t instance,
    sulfur_embed_value_kind kind, const uint64_t *slots, sulfur_embed_value *value)
{
    *value = (sulfur_embed_value){.kind = kind};
    switch (kind) {
    case SULFUR_EMBED_BOOL:
        if ((uint32_t)slots[0] > 1) return SULFUR_STATUS_INVALID_ARGUMENT;
        value->as.boolean = (uint32_t)slots[0] == 1;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_I64:
        memcpy(&value->as.i64, slots, sizeof(value->as.i64));
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_U64:
        value->as.u64 = slots[0];
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_F64:
        memcpy(&value->as.f64, slots, sizeof(value->as.f64));
        return SULFUR_STATUS_SUCCESS;
    default:
        break;
    }
    const uint32_t size = (uint32_t)slots[1];
    const char *bytes = size == 0 ? "" : guest_span(instance, (uint32_t)slots[0], size);
    if (structured_kind(kind)) {
        *value = (sulfur_embed_value){0};
        const sulfur_status status = embed_value_decode(bytes, size, &binding->context->value_limits, value,
            decode_callable, binding->context->state);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return value->kind == kind ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bytes == NULL || (kind != SULFUR_EMBED_BYTES && !wasm_check_utf8_str((const uint8_t *)bytes, size))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (kind == SULFUR_EMBED_CALLABLE) {
        *value = (sulfur_embed_value){0};
        return decode_callable(bytes, size, value, binding->context->state);
    }
    sulfur_embed_value borrowed = {.kind = kind};
    if (kind == SULFUR_EMBED_BYTES) {
        borrowed.as.bytes.data = bytes;
        borrowed.as.bytes.size = size;
    } else {
        borrowed.as.string.data = bytes;
        borrowed.as.string.size = size;
    }
    return sulfur_embed_value_retain(&borrowed, value);
}

static sulfur_status typed_result(const wasm_import_binding *binding, wasm_module_inst_t instance,
    const sulfur_embed_value *result, size_t consumed, uint64_t *slots)
{
    const sulfur_embed_value_kind kind = binding->result;
    if (kind == SULFUR_EMBED_NULL) {
        return result->kind == kind ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (kind == SULFUR_EMBED_BOOL && result->kind == kind) {
        slots[0] = result->as.boolean;
        return SULFUR_STATUS_SUCCESS;
    }
    if (kind == SULFUR_EMBED_U64) return sulfur_embed_value_to_u64(result, slots);
    if (kind == SULFUR_EMBED_I64 || kind == SULFUR_EMBED_F64) {
        wasm_val_t value;
        if (!put_operand(signature_kind(typed_operand(kind)), result, &value)) return SULFUR_STATUS_INVALID_ARGUMENT;
        memcpy(slots, &value.of, sizeof(*slots));
        return SULFUR_STATUS_SUCCESS;
    }
    if (result->kind != kind) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t capacity = (uint32_t)slots[consumed + 1];
    if (structured_kind(kind)) {
        size_t size;
        sulfur_status status = embed_value_encode(result, &binding->context->value_limits, NULL, 0, &size, encode_callable,
            binding->context);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (size > capacity) return SULFUR_STATUS_INVALID_RANGE;
        void *target = guest_span(instance, (uint32_t)slots[consumed], (uint32_t)size);
        if (target == NULL) return SULFUR_STATUS_INVALID_RANGE;
        status = embed_value_encode(result, &binding->context->value_limits, target, size, &size,
            encode_callable, binding->context);
        if (status == SULFUR_STATUS_SUCCESS) slots[0] = size;
        return status;
    }
    const void *data;
    size_t bytes;
    if (kind == SULFUR_EMBED_STRING) {
        data = result->as.string.data;
        bytes = result->as.string.size;
    } else if (kind == SULFUR_EMBED_BYTES) {
        data = result->as.bytes.data;
        bytes = result->as.bytes.size;
    } else {
        data = sulfur_embed_value_owner_data(result, binding->context, free);
        if (data == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        bytes = strlen(data);
    }
    if (bytes > capacity || (bytes != 0 && data == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    if (kind == SULFUR_EMBED_STRING && bytes != 0 && !wasm_check_utf8_str(data, (uint32_t)bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bytes != 0) {
        void *target = guest_span(instance, (uint32_t)slots[consumed], (uint32_t)bytes);
        if (target == NULL) return SULFUR_STATUS_INVALID_RANGE;
        memmove(target, data, bytes);
    }
    slots[0] = bytes;
    return SULFUR_STATUS_SUCCESS;
}

static void invoke_import(wasm_exec_env_t environment, uint64_t *values)
{
    const wasm_import_binding *binding = wasm_runtime_get_function_attachment(environment);
    sulfur_embed_value arguments[WASM_ARGUMENT_LIMIT] = {0}, result = {0};
    wasm_module_inst_t instance = wasm_runtime_get_module_inst(environment);
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    size_t count = 0;
    size_t consumed = 0;
    if (binding->typed) {
        const size_t required = binding->parameter_count - binding->optional_count;
        for (; count < binding->parameter_count && status == SULFUR_STATUS_SUCCESS; ++count) {
            const sulfur_embed_value_kind kind = binding->parameters[count];
            bool present = true;
            if (count >= required) {
                const uint32_t flag = (uint32_t)values[consumed++];
                if (flag > 1) status = SULFUR_STATUS_INVALID_ARGUMENT;
                present = flag == 1;
            }
            if (present) status = typed_argument(binding, instance, kind, values + consumed, &arguments[count]);
            consumed += span_kind(kind) ? 2U : 1U;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            while (count > required && arguments[count - 1].kind == SULFUR_EMBED_NULL) --count;
        }
    } else {
        while (binding->signature[count + 1] != ')') {
            wasm_val_t wasm = {.kind = signature_kind(binding->signature[count + 1])};
            memcpy(&wasm.of, &values[count], sizeof(values[count]));
            (void)get_operand(&wasm, &arguments[count]);
            ++count;
        }
    }
    const char result_type = binding->signature[count + 2];
    if (status == SULFUR_STATUS_SUCCESS)
        status = binding->call(binding->context, NULL, arguments, count, &result, &diagnostic, binding->user);
    if (status == SULFUR_STATUS_SUCCESS && binding->typed) {
        status = typed_result(binding, instance, &result, consumed, values);
    } else if (status == SULFUR_STATUS_SUCCESS && result_type != '\0') {
        wasm_val_t wasm;
        if (put_operand(signature_kind(result_type), &result, &wasm)) {
            memcpy(values, &wasm.of, sizeof(*values));
        } else {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_embed_value_release(&result);
    for (size_t i = 0; i < count; ++i) sulfur_embed_value_release(&arguments[i]);
    if (status != SULFUR_STATUS_SUCCESS) {
        wasm_runtime_set_exception(instance,
            diagnostic.message[0] != '\0' ? diagnostic.message : "WebAssembly import call failed");
    }
}

static sulfur_status register_import(wasm_state *state, const sulfur_embed_binding *binding,
    const char *signature, const sulfur_embed_signature *typed)
{
    if (state == NULL || !state->engine || state->module != NULL ||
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
    const sulfur_embed_configuration *policy = &state->context->config;
    if (typed == NULL && ((policy->execution_policy != NULL &&
            !sulfur_execution_policy_allows(policy->execution_policy, SULFUR_EXECUTION_BINDING, qualified, 0)) ||
        (policy->allow_binding != NULL && !policy->allow_binding(qualified, policy->policy_user)))) {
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
    entry->context = state->context;
    entry->call = binding->as.function.call;
    entry->user = binding->as.function.user;
    entry->module = (char *)(entry + 1);
    entry->name = entry->module + module_size + 1;
    memcpy(entry->module, binding->space, module_size + 1);
    memcpy(entry->name, binding->name, name_size + 1);
    memcpy(entry->signature, signature, strlen(signature) + 1);
    if (typed != NULL) {
        entry->typed = true;
        entry->parameter_count = typed->count;
        entry->optional_count = typed->optional_count;
        entry->result = typed->result;
        if (typed->count != 0) memcpy(entry->parameters, typed->parameters, typed->count * sizeof(*entry->parameters));
    }
    entry->symbol = (NativeSymbol){.symbol = entry->name, .signature = entry->signature, .attachment = entry};
    void (*function)(wasm_exec_env_t, uint64_t *) = invoke_import;
    static_assert(sizeof(function) == sizeof(entry->symbol.func_ptr));
    memcpy(&entry->symbol.func_ptr, &function, sizeof(function));
    entry->next = state->bindings;
    state->bindings = entry;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status register_typed(wasm_state *state, const sulfur_embed_binding *binding,
    const sulfur_embed_signature *signature)
{
    if (signature->count > WASM_ARGUMENT_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
    char lowered[WASM_ARGUMENT_LIMIT + 4] = {'('};
    size_t slots = 0;
    for (size_t i = 0; i < signature->count; ++i) {
        const sulfur_embed_value_kind kind = signature->parameters[i];
        const char operand = typed_operand(kind);
        const size_t width = span_kind(kind) ? 2 : 1;
        const bool optional = i >= signature->count - signature->optional_count;
        if (operand == '\0') return SULFUR_STATUS_UNSUPPORTED;
        if (width + optional > WASM_ARGUMENT_LIMIT - slots) return SULFUR_STATUS_INVALID_RANGE;
        if (optional) lowered[++slots] = 'i';
        lowered[++slots] = operand;
        if (width == 2) lowered[++slots] = 'i';
    }
    const char result = typed_operand(signature->result);
    if (result == '\0' && signature->result != SULFUR_EMBED_NULL) return SULFUR_STATUS_UNSUPPORTED;
    if (span_kind(signature->result)) {
        if (slots > WASM_ARGUMENT_LIMIT - 2) return SULFUR_STATUS_INVALID_RANGE;
        lowered[++slots] = 'i';
        lowered[++slots] = 'i';
    }
    lowered[++slots] = ')';
    lowered[++slots] = result;
    return register_import(state, binding, lowered, signature);
}

sulfur_status sulfur_embed_webassembly_register_import(sulfur_embed_context *context,
    const sulfur_embed_binding *binding, const char *signature)
{
    if (sulfur_embed_context_adapter(context) != &adapter || !sulfur_embed_context_is_owner(context) ||
        context->execution_depth != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    return register_import(context->state, binding, signature, NULL);
}

static void *memory_address(sulfur_embed_context *context, uint32_t offset, size_t size)
{
    const wasm_state *state = sulfur_embed_context_adapter(context) == &adapter && sulfur_embed_context_is_owner(context) ?
        context->state : NULL;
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
