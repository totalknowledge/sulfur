#ifndef SULFUR_EXECUTION_POLICY_H
#define SULFUR_EXECUTION_POLICY_H

#include <sulfur/status.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_execution_mode {
    SULFUR_EXECUTION_TRUSTED,
    SULFUR_EXECUTION_RESTRICTED,
    SULFUR_EXECUTION_SANDBOXED,
} sulfur_execution_mode;

typedef enum sulfur_execution_profile {
    SULFUR_EXECUTION_X3D,
    SULFUR_EXECUTION_GAME_MOD,
    SULFUR_EXECUTION_ENGINE,
    SULFUR_EXECUTION_SCIENTIFIC,
} sulfur_execution_profile;

typedef enum sulfur_execution_lifetime {
    SULFUR_EXECUTION_FINITE,
    SULFUR_EXECUTION_PERSISTENT,
} sulfur_execution_lifetime;

typedef enum sulfur_execution_access {
    SULFUR_EXECUTION_FILE_READ,
    SULFUR_EXECUTION_FILE_WRITE,
    SULFUR_EXECUTION_FILE_EXECUTE,
    SULFUR_EXECUTION_NETWORK_CONNECT,
    SULFUR_EXECUTION_NETWORK_LISTEN,
    SULFUR_EXECUTION_ENVIRONMENT,
    SULFUR_EXECUTION_MODULE,
    SULFUR_EXECUTION_NATIVE_LIBRARY,
    SULFUR_EXECUTION_PROCESS,
    SULFUR_EXECUTION_THREAD,
    SULFUR_EXECUTION_SUBSYSTEM,
    SULFUR_EXECUTION_BINDING,
    SULFUR_EXECUTION_RESOURCE,
    SULFUR_EXECUTION_SCENE,
} sulfur_execution_access;

typedef struct sulfur_execution_grant {
    sulfur_execution_access access;
    const char *name;
    uint64_t identity;
    bool descendants;
} sulfur_execution_grant;

#define SULFUR_EMBED_PORTABLE_MAX_BYTES (16U * 1024U * 1024U)
#define SULFUR_EMBED_PORTABLE_MAX_NODES 1048576U
#define SULFUR_EMBED_PORTABLE_MAX_DEPTH 64U
#define SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES (128U * 1024U * 1024U)
/* The tighter value budget of the sandboxed X3D and game-mod default policies. */
#define SULFUR_EXECUTION_SANDBOX_VALUE_NODES 4096U
#define SULFUR_EXECUTION_SANDBOX_VALUE_DEPTH 32U

/* Portable value budgets; see sulfur/embed/value.h. */
typedef struct sulfur_embed_value_limits {
    size_t max_nodes;
    size_t max_depth;
    size_t max_encoded_bytes;
    size_t max_decoded_bytes;
} sulfur_embed_value_limits;

/*
 * values bounds every portable value the execution exchanges with the host. A zero field
 * selects that field's default; sulfur_execution_policy_value_limits returns the effective
 * limits. In-process contexts use the smaller of these and sulfur_embed_configuration.value_limits.
 */
typedef struct sulfur_execution_limits {
    size_t memory_bytes, output_bytes, resources, events;
    uint64_t cpu_time_ns, wall_time_ns;
    sulfur_embed_value_limits values;
} sulfur_execution_limits;

typedef struct sulfur_execution_rate {
    uint64_t burst, per_second;
} sulfur_execution_rate;

typedef struct sulfur_execution_session_limits {
    size_t broker_calls_per_request, output_bytes_per_request;
    uint64_t request_cpu_ns, request_wall_ns;
    uint64_t startup_cpu_ns, startup_wall_ns, idle_wall_ns, shutdown_wall_ns;
    sulfur_execution_rate broker_calls, output_bytes, cpu_ns;
} sulfur_execution_session_limits;

typedef struct sulfur_execution_policy {
    sulfur_execution_mode mode;
    const sulfur_execution_grant *grants;
    size_t grant_count;
    sulfur_execution_limits limits;
    bool unrestricted_module_imports;
    sulfur_execution_lifetime lifetime;
    sulfur_execution_profile profile;
    sulfur_execution_session_limits session;
} sulfur_execution_policy;

sulfur_status sulfur_execution_policy_default(sulfur_execution_profile profile, sulfur_execution_policy *policy);
sulfur_status sulfur_execution_policy_default_with_lifetime(sulfur_execution_profile profile,
    sulfur_execution_lifetime lifetime, sulfur_execution_policy *policy);
sulfur_status sulfur_execution_policy_validate(const sulfur_execution_policy *policy);
sulfur_status sulfur_execution_policy_copy(const sulfur_execution_policy *policy, sulfur_execution_policy **copy);
void sulfur_execution_policy_destroy(sulfur_execution_policy *copy);
sulfur_status sulfur_execution_policy_value_limits(const sulfur_execution_policy *policy,
    sulfur_embed_value_limits *limits);
bool sulfur_execution_policy_allows(const sulfur_execution_policy *policy, sulfur_execution_access access,
    const char *name, uint64_t identity);

#ifdef __cplusplus
}
#endif
#endif
