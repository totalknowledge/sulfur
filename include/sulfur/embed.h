#ifndef SULFUR_EMBED_H
#define SULFUR_EMBED_H

#include <sulfur/embed/value.h>
#include <sulfur/execution_policy.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_registry sulfur_embed_registry;
typedef struct sulfur_embed_binding sulfur_embed_binding;
typedef struct sulfur_embed_signature sulfur_embed_signature;

#define SULFUR_EMBED_ABI_VERSION 1U

typedef enum sulfur_embed_operation {
    SULFUR_EMBED_LOAD_SOURCE_FILE,
    SULFUR_EMBED_LOAD_MODULE,
    SULFUR_EMBED_LOAD_ARTIFACT,
    SULFUR_EMBED_EVALUATE,
    SULFUR_EMBED_CALL,
    SULFUR_EMBED_REGISTER_BINDINGS,
    SULFUR_EMBED_READ,
    SULFUR_EMBED_WRITE,
    SULFUR_EMBED_PROCESS_TASKS,
    SULFUR_EMBED_COLLECT,
    SULFUR_EMBED_REGISTER_TYPED_BINDING,
    SULFUR_EMBED_LIST_VARIABLES,
    SULFUR_EMBED_OPERATION_COUNT,
} sulfur_embed_operation;

#define SULFUR_EMBED_SUPPORTS(operation) (UINT64_C(1) << (operation))
#define SULFUR_EMBED_MULTIPLE_CONTEXTS (UINT64_C(1) << 32)
#define SULFUR_EMBED_INTERRUPTIBLE (UINT64_C(1) << 33)
#define SULFUR_EMBED_REENTRANT (UINT64_C(1) << 34)
#define SULFUR_EMBED_TIME_LIMIT (UINT64_C(1) << 35)
#define SULFUR_EMBED_MEMORY_LIMIT (UINT64_C(1) << 36)
#define SULFUR_EMBED_MODULE_POLICY (UINT64_C(1) << 37)
#define SULFUR_EMBED_ISOLATED_CONTEXTS (UINT64_C(1) << 38)
#define SULFUR_EMBED_CONCURRENT_CONTEXTS (UINT64_C(1) << 39)
#define SULFUR_EMBED_PROCESS_ISOLATION (UINT64_C(1) << 40)
#define SULFUR_EMBED_THREAD_HANDOFF (UINT64_C(1) << 41)
#define SULFUR_EMBED_RESTRICTED_EXECUTION (UINT64_C(1) << 42)
#define SULFUR_EMBED_POLICY_ARTIFACTS (UINT64_C(1) << 43)
#define SULFUR_EMBED_TYPED_ARRAYS (UINT64_C(1) << 44)
#define SULFUR_EMBED_TYPED_MAPS (UINT64_C(1) << 45)
#define SULFUR_EMBED_TYPED_BUFFERS (UINT64_C(1) << 46)
#define SULFUR_EMBED_TYPED_OPTIONALS (UINT64_C(1) << 47)
#define SULFUR_EMBED_TYPED_CALLABLES (UINT64_C(1) << 48)

typedef enum sulfur_embed_error_kind {
    SULFUR_EMBED_ERROR_NONE,
    SULFUR_EMBED_ERROR_RUNTIME,
    SULFUR_EMBED_ERROR_CONVERSION,
    SULFUR_EMBED_ERROR_INTERRUPTED,
    SULFUR_EMBED_ERROR_TIME_LIMIT,
    SULFUR_EMBED_ERROR_POLICY,
} sulfur_embed_error_kind;

typedef struct sulfur_embed_diagnostic {
    sulfur_embed_error_kind kind;
    int64_t native_code;
    char message[512];
    char detail[1024];
} sulfur_embed_diagnostic;

typedef bool (*sulfur_embed_allow_function)(const char *name, void *user);

typedef struct sulfur_embed_configuration {
    uint64_t time_limit_ns;
    size_t memory_limit_bytes;
    bool require_isolated_context;
    bool require_concurrent_contexts;
    sulfur_embed_allow_function allow_module;
    sulfur_embed_allow_function allow_binding;
    void *policy_user;
    const void *adapter_config;
    const sulfur_execution_policy *execution_policy;
    /* Serialization limits for the context's portable values; NULL selects the defaults
     * of sulfur_embed_value_limits_default. Copied when the context is created. */
    const sulfur_embed_value_limits *value_limits;
} sulfur_embed_configuration;

typedef struct sulfur_embed_request {
    sulfur_embed_operation operation;
    union {
        struct { const char *path; } file;
        struct { const char *name; const char *source; size_t size; } module;
        struct { const void *data; size_t size; } artifact;
        struct { const char *source; size_t size; const char *filename; bool expression; } evaluate;
        struct {
            const char *name;
            const sulfur_embed_value *callable;
            const sulfur_embed_value *arguments;
            size_t count;
        } call;
        struct { const sulfur_embed_binding *bindings; size_t count; } bind;
        struct { const char *name; const sulfur_embed_value *value; } variable;
        struct { size_t limit; size_t *processed; } tasks;
        struct { const sulfur_embed_binding *binding; const sulfur_embed_signature *signature; } typed_binding;
    } as;
} sulfur_embed_request;

typedef struct sulfur_embed_adapter {
    uint32_t abi_version;
    size_t struct_size;
    const char *name;
    const char *version;
    uint64_t capabilities;
    sulfur_status (*create)(sulfur_embed_context *context, const sulfur_embed_configuration *config,
                             void **state, sulfur_embed_diagnostic *diagnostic);
    sulfur_status (*initialize)(void *state, sulfur_embed_diagnostic *diagnostic);
    void (*destroy)(void *state);
    sulfur_status (*execute)(void *state, const sulfur_embed_request *request,
        sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic);
    void (*interrupt)(void *state);
    void *(*native)(void *state);
    sulfur_status (*acquire_thread)(void *state);
    sulfur_status (*release_thread)(void *state);
} sulfur_embed_adapter;

sulfur_status sulfur_embed_registry_create(sulfur_embed_registry **registry);
void sulfur_embed_registry_destroy(sulfur_embed_registry *registry);
sulfur_status sulfur_embed_registry_register(sulfur_embed_registry *registry,
                                             const sulfur_embed_adapter *adapter);
const sulfur_embed_adapter *sulfur_embed_registry_find(const sulfur_embed_registry *registry,
                                                        const char *name);
size_t sulfur_embed_registry_count(const sulfur_embed_registry *registry);
const sulfur_embed_adapter *sulfur_embed_registry_at(const sulfur_embed_registry *registry,
                                                      size_t index);

sulfur_status sulfur_embed_context_create(const sulfur_embed_adapter *adapter,
    const sulfur_embed_configuration *config, sulfur_embed_context **context,
    sulfur_embed_diagnostic *diagnostic);
sulfur_status sulfur_embed_context_open(const char *language, const sulfur_embed_configuration *config,
    sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic);
sulfur_status sulfur_embed_load(const char *location, const sulfur_embed_configuration *config,
    sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic);
sulfur_status sulfur_embed_load_memory(const char *language, const void *data, size_t size,
    const sulfur_embed_configuration *config, sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic);
sulfur_status sulfur_embed_context_initialize(sulfur_embed_context *context);
sulfur_status sulfur_embed_context_destroy(sulfur_embed_context *context);
sulfur_status sulfur_embed_context_release_thread(sulfur_embed_context *context);
sulfur_status sulfur_embed_context_acquire_thread(sulfur_embed_context *context);
bool sulfur_embed_context_is_owner(const sulfur_embed_context *context);
const sulfur_embed_adapter *sulfur_embed_context_adapter(const sulfur_embed_context *context);
sulfur_status sulfur_embed_execute(sulfur_embed_context *context,
    const sulfur_embed_request *request, sulfur_embed_value *result);
sulfur_status sulfur_embed_interrupt(sulfur_embed_context *context);
void *sulfur_embed_native(sulfur_embed_context *context);
const sulfur_embed_diagnostic *sulfur_embed_last_diagnostic(const sulfur_embed_context *context);

/*
 * Script state. A state is a SULFUR_EMBED_MAP from variable name to a portable value:
 * null, boolean, integer, floating-point, string, bytes, array, map or buffer, so plain
 * data structures such as lists, dictionaries and objects are captured whole.
 *
 * With names NULL, capture is automatic: the language adapter lists the script's own
 * global variables through SULFUR_EMBED_LIST_VARIABLES (module-level names in Python,
 * global object properties in JavaScript), leaving out host bindings, modules, functions
 * and classes, and each is read through SULFUR_EMBED_READ. With a names array only those
 * variables are captured. Restore writes each variable back through SULFUR_EMBED_WRITE.
 *
 * State the runtime cannot reach or represent, such as class instances, closures or
 * JavaScript top-level let and const bindings, is supplied by explicit hooks: when the
 * script defines a function sulfur_capture_state(), its portable result is stored under
 * that name, and restore passes it to the script's sulfur_restore_state(value) after the
 * variables are written. Interpreter environments, execution stacks, callables, runtime
 * and native objects and operating-system resources are never state.
 *
 * An adapter without READ and WRITE returns SULFUR_STATUS_UNSUPPORTED, as does automatic
 * capture from an adapter that neither lists variables nor finds a capture hook. Variables
 * that hold non-portable values, and hooks that fail, are left out and counted in the
 * report, never dropped silently. A captured state is owned by the caller and released
 * with sulfur_embed_value_release. The encoded form is versioned by
 * SULFUR_EMBED_STATE_VERSION. Capture and restore copy state within the context's
 * sulfur_embed_configuration.value_limits; sulfur_embed_state_encode and sulfur_embed_state_decode
 * use the default serialization limits and the _with_limits variants take them per call.
 */
#define SULFUR_EMBED_STATE_VERSION 1U

typedef struct sulfur_embed_state_report {
    size_t captured, restored, unsupported;
    char first_unsupported[128];
} sulfur_embed_state_report;

bool sulfur_embed_state_portable(const sulfur_embed_value *value);
sulfur_status sulfur_embed_state_capture(sulfur_embed_context *context, const char *const *names, size_t count,
    sulfur_embed_value *state, sulfur_embed_state_report *report);
sulfur_status sulfur_embed_state_restore(sulfur_embed_context *context, const sulfur_embed_value *state,
    sulfur_embed_state_report *report);
sulfur_status sulfur_embed_state_encode(const sulfur_embed_value *state, void *data, size_t capacity, size_t *size);
sulfur_status sulfur_embed_state_decode(const void *data, size_t size, sulfur_embed_value *state);
sulfur_status sulfur_embed_state_encode_with_limits(const sulfur_embed_value *state,
    const sulfur_embed_value_limits *limits, void *data, size_t capacity, size_t *size);
sulfur_status sulfur_embed_state_decode_with_limits(const void *data, size_t size,
    const sulfur_embed_value_limits *limits, sulfur_embed_value *state);

#ifdef __cplusplus
}
#endif

#endif
