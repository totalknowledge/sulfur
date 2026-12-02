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

typedef struct sulfur_execution_limits {
    size_t memory_bytes, output_bytes, resources, events;
    uint64_t cpu_time_ns, wall_time_ns;
} sulfur_execution_limits;

typedef struct sulfur_execution_policy {
    sulfur_execution_mode mode;
    const sulfur_execution_grant *grants;
    size_t grant_count;
    sulfur_execution_limits limits;
    bool unrestricted_module_imports;
} sulfur_execution_policy;

sulfur_status sulfur_execution_policy_default(sulfur_execution_profile profile, sulfur_execution_policy *policy);
sulfur_status sulfur_execution_policy_validate(const sulfur_execution_policy *policy);
sulfur_status sulfur_execution_policy_copy(const sulfur_execution_policy *policy, sulfur_execution_policy **copy);
void sulfur_execution_policy_destroy(sulfur_execution_policy *copy);
bool sulfur_execution_policy_allows(const sulfur_execution_policy *policy, sulfur_execution_access access,
    const char *name, uint64_t identity);

#ifdef __cplusplus
}
#endif
#endif
