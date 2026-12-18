#include <sulfur/execution_policy.h>

#include <stdlib.h>
#include <string.h>

static bool file_access(sulfur_execution_access access)
{
    return access <= SULFUR_EXECUTION_FILE_EXECUTE || access == SULFUR_EXECUTION_NATIVE_LIBRARY;
}

static bool namespace_access(sulfur_execution_access access)
{
    return access == SULFUR_EXECUTION_BINDING || access == SULFUR_EXECUTION_MODULE;
}

static bool namespace_name(const char *name, char separator)
{
    if (name == NULL || *name == '\0') {
        return false;
    }
    while (*name != '\0') {
        const char *end = strchr(name, separator);
        const size_t length = end == NULL ? strlen(name) : (size_t)(end - name);
        if (length == 0 || (name[0] == '.' && (length == 1 || (length == 2 && name[1] == '.')))) {
            return false;
        }
        if (end == NULL) {
            return true;
        }
        name = end + 1;
    }
    return false;
}

static char namespace_separator(sulfur_execution_access access, const char *name)
{
    return access == SULFUR_EXECUTION_MODULE && name != NULL && strchr(name, '/') != NULL ? '/' : '.';
}

static bool normalized_path(const char *path)
{
    if (path == NULL || *path++ != '/') {
        return false;
    }
    while (*path != '\0') {
        const size_t length = strcspn(path, "/");
        if (length == 0 || (length == 1 && path[0] == '.') || (length == 2 && memcmp(path, "..", 2) == 0)) {
            return false;
        }
        path += length;
        if (*path == '/' && *++path == '\0') {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_execution_policy_default(sulfur_execution_profile profile, sulfur_execution_policy *policy)
{
    return sulfur_execution_policy_default_with_lifetime(profile,
        profile == SULFUR_EXECUTION_X3D ? SULFUR_EXECUTION_PERSISTENT : SULFUR_EXECUTION_FINITE, policy);
}

sulfur_status sulfur_execution_policy_default_with_lifetime(sulfur_execution_profile profile,
    sulfur_execution_lifetime lifetime, sulfur_execution_policy *policy)
{
    if (policy == NULL || (unsigned)profile > SULFUR_EXECUTION_SCIENTIFIC ||
        (unsigned)lifetime > SULFUR_EXECUTION_PERSISTENT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *policy = (sulfur_execution_policy){.mode = SULFUR_EXECUTION_TRUSTED, .unrestricted_module_imports = true};
    if (profile == SULFUR_EXECUTION_X3D || profile == SULFUR_EXECUTION_GAME_MOD) {
        const bool x3d = profile == SULFUR_EXECUTION_X3D;
        *policy = (sulfur_execution_policy){.mode = SULFUR_EXECUTION_SANDBOXED,
            .limits = {.memory_bytes = (x3d ? 64U : 256U) << 20, .output_bytes = 1U << 20,
                .resources = x3d ? 64U : 256U, .events = x3d ? 256U : 1024U,
                .cpu_time_ns = UINT64_C(1000000000), .wall_time_ns = UINT64_C(2000000000),
                .values = {.max_nodes = SULFUR_EXECUTION_SANDBOX_VALUE_NODES,
                    .max_depth = SULFUR_EXECUTION_SANDBOX_VALUE_DEPTH}}};
    }
    policy->profile = profile;
    policy->lifetime = lifetime;
    if (lifetime == SULFUR_EXECUTION_PERSISTENT) {
        if (policy->limits.memory_bytes == 0) {
            policy->limits.memory_bytes = 256U << 20;
            policy->limits.resources = 256;
        }
        policy->limits.output_bytes = 0;
        policy->limits.events = 0;
        policy->limits.cpu_time_ns = 0;
        policy->limits.wall_time_ns = 0;
        policy->session = (sulfur_execution_session_limits){
            .broker_calls_per_request = profile == SULFUR_EXECUTION_X3D ? 256 : 1024,
            .output_bytes_per_request = 256U << 10,
            .request_cpu_ns = profile == SULFUR_EXECUTION_X3D ? 100000000 : 250000000,
            .request_wall_ns = UINT64_C(2000000000),
            .startup_cpu_ns = UINT64_C(1000000000),
            .startup_wall_ns = UINT64_C(2000000000),
            .shutdown_wall_ns = 500000000,
            .broker_calls = {2048, 1024},
            .output_bytes = {4U << 20, 2U << 20},
            .cpu_ns = {UINT64_C(1250000000), 250000000},
        };
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_rate(sulfur_execution_rate rate)
{
    return rate.burst != 0 && rate.per_second != 0 &&
        rate.per_second < UINT64_MAX / UINT64_C(1000000000);
}

sulfur_status sulfur_execution_policy_validate(const sulfur_execution_policy *policy)
{
    if (policy == NULL || (unsigned)policy->mode > SULFUR_EXECUTION_SANDBOXED ||
        (unsigned)policy->lifetime > SULFUR_EXECUTION_PERSISTENT ||
        (unsigned)policy->profile > SULFUR_EXECUTION_SCIENTIFIC ||
        (policy->grant_count != 0 && policy->grants == NULL) ||
        (policy->mode == SULFUR_EXECUTION_SANDBOXED && policy->unrestricted_module_imports)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (policy->lifetime == SULFUR_EXECUTION_PERSISTENT) {
        const sulfur_execution_session_limits *session = &policy->session;
        if (session->broker_calls_per_request == 0 || session->output_bytes_per_request == 0 ||
            session->request_cpu_ns == 0 || session->request_wall_ns == 0 ||
            session->startup_cpu_ns == 0 || session->startup_wall_ns == 0 ||
            session->shutdown_wall_ns == 0 || session->request_cpu_ns > INT64_MAX ||
            session->request_wall_ns > INT64_MAX || session->startup_cpu_ns > INT64_MAX ||
            session->startup_wall_ns > INT64_MAX || session->idle_wall_ns > INT64_MAX ||
            session->shutdown_wall_ns > INT64_MAX || policy->limits.cpu_time_ns > INT64_MAX ||
            policy->limits.wall_time_ns > INT64_MAX || !valid_rate(session->broker_calls) ||
            !valid_rate(session->output_bytes) || !valid_rate(session->cpu_ns)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const sulfur_execution_grant *grant = &policy->grants[i];
        if ((unsigned)grant->access > SULFUR_EXECUTION_SCENE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool identity = grant->access == SULFUR_EXECUTION_RESOURCE || grant->access == SULFUR_EXECUTION_SCENE;
        const bool unnamed = identity || grant->access == SULFUR_EXECUTION_PROCESS || grant->access == SULFUR_EXECUTION_THREAD;
        /* A SCENE grant with identity 0 is scene-wide: X3D Scripts may reach every node their own fields
         * reference. Broker handles never carry identity 0, so it authorizes no single resource. */
        const bool scene_wide = grant->access == SULFUR_EXECUTION_SCENE && grant->identity == 0;
        if ((identity != (grant->identity != 0) && !scene_wide) || unnamed != (grant->name == NULL) ||
            (grant->name != NULL && *grant->name == '\0') ||
            (grant->descendants && !file_access(grant->access) &&
             (!namespace_access(grant->access) ||
              !namespace_name(grant->name, namespace_separator(grant->access, grant->name)))) ||
            (file_access(grant->access) && !normalized_path(grant->name))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_execution_policy_copy(const sulfur_execution_policy *policy, sulfur_execution_policy **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_status status = sulfur_execution_policy_validate(policy);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (policy->grant_count > (SIZE_MAX - sizeof(*policy)) / sizeof(sulfur_execution_grant)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t bytes = sizeof(*policy) + policy->grant_count * sizeof(sulfur_execution_grant);
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const char *name = policy->grants[i].name;
        if (name != NULL) {
            const size_t length = strlen(name);
            if (length >= SIZE_MAX - bytes) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            bytes += length + 1;
        }
    }
    sulfur_execution_policy *copy = malloc(bytes);
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_execution_grant *grants = (void *)(copy + 1);
    char *names = (void *)(grants + policy->grant_count);
    *copy = *policy;
    copy->grants = policy->grant_count != 0 ? grants : NULL;
    for (size_t i = 0; i < policy->grant_count; ++i) {
        grants[i] = policy->grants[i];
        if (grants[i].name != NULL) {
            const size_t count = strlen(grants[i].name) + 1;
            memcpy(names, grants[i].name, count);
            grants[i].name = names;
            names += count;
        }
    }
    *out = copy;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_execution_policy_destroy(sulfur_execution_policy *copy)
{
    free(copy);
}

sulfur_status sulfur_execution_policy_value_limits(const sulfur_execution_policy *policy,
    sulfur_embed_value_limits *limits)
{
    if (policy == NULL || limits == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_value_limits *values = &policy->limits.values;
    *limits = (sulfur_embed_value_limits){
        .max_nodes = values->max_nodes != 0 ? values->max_nodes : SULFUR_EMBED_PORTABLE_MAX_NODES,
        .max_depth = values->max_depth != 0 ? values->max_depth : SULFUR_EMBED_PORTABLE_MAX_DEPTH,
        .max_encoded_bytes = values->max_encoded_bytes != 0 ? values->max_encoded_bytes : SULFUR_EMBED_PORTABLE_MAX_BYTES,
        .max_decoded_bytes = values->max_decoded_bytes != 0 ? values->max_decoded_bytes :
            SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES,
    };
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_execution_policy_allows(const sulfur_execution_policy *policy, sulfur_execution_access access,
    const char *name, uint64_t identity)
{
    if (policy == NULL || (unsigned)access > SULFUR_EXECUTION_SCENE ||
        (file_access(access) && !normalized_path(name))) {
        return false;
    }
    if (access == SULFUR_EXECUTION_MODULE && policy->unrestricted_module_imports &&
        policy->mode != SULFUR_EXECUTION_SANDBOXED && identity == 0 && name != NULL && *name != '\0') {
        return true;
    }
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const sulfur_execution_grant *grant = &policy->grants[i];
        if (grant->access != access || grant->identity != identity) {
            continue;
        }
        if (name == NULL || grant->name == NULL) {
            if (name == grant->name) {
                return true;
            }
        } else {
            const size_t prefix = strlen(grant->name);
            if (strncmp(name, grant->name, prefix) != 0) {
                continue;
            }
            if (name[prefix] == '\0') {
                return true;
            }
            if (grant->descendants && file_access(access) && (prefix == 1 || name[prefix] == '/')) {
                return true;
            }
            const char separator = namespace_separator(access, name);
            if (grant->descendants && namespace_access(access) && name[prefix] == separator &&
                namespace_name(name, separator)) {
                return true;
            }
        }
    }
    return false;
}
