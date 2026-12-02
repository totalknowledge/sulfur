#include <sulfur/execution_policy.h>

#include <stdlib.h>
#include <string.h>

static bool file_access(sulfur_execution_access access)
{
    return access <= SULFUR_EXECUTION_FILE_EXECUTE || access == SULFUR_EXECUTION_NATIVE_LIBRARY;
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
    if (policy == NULL || (unsigned)profile > SULFUR_EXECUTION_SCIENTIFIC) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *policy = (sulfur_execution_policy){.mode = SULFUR_EXECUTION_TRUSTED, .unrestricted_module_imports = true};
    if (profile == SULFUR_EXECUTION_X3D || profile == SULFUR_EXECUTION_GAME_MOD) {
        const bool x3d = profile == SULFUR_EXECUTION_X3D;
        *policy = (sulfur_execution_policy){.mode = SULFUR_EXECUTION_SANDBOXED,
            .limits = {.memory_bytes = (x3d ? 64U : 256U) << 20, .output_bytes = 1U << 20,
                .resources = x3d ? 64U : 256U, .events = x3d ? 256U : 1024U,
                .cpu_time_ns = UINT64_C(1000000000), .wall_time_ns = UINT64_C(2000000000)}};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_execution_policy_validate(const sulfur_execution_policy *policy)
{
    if (policy == NULL || (unsigned)policy->mode > SULFUR_EXECUTION_SANDBOXED ||
        (policy->grant_count != 0 && policy->grants == NULL) ||
        (policy->mode == SULFUR_EXECUTION_SANDBOXED && policy->unrestricted_module_imports)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const sulfur_execution_grant *grant = &policy->grants[i];
        if ((unsigned)grant->access > SULFUR_EXECUTION_SCENE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool identity = grant->access == SULFUR_EXECUTION_RESOURCE || grant->access == SULFUR_EXECUTION_SCENE;
        const bool unnamed = identity || grant->access == SULFUR_EXECUTION_PROCESS || grant->access == SULFUR_EXECUTION_THREAD;
        if (identity != (grant->identity != 0) || unnamed != (grant->name == NULL) ||
            (grant->name != NULL && *grant->name == '\0') ||
            (grant->descendants && !file_access(grant->access)) ||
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
            if (strncmp(name, grant->name, prefix) == 0 &&
                (name[prefix] == '\0' || (grant->descendants && (prefix == 1 || name[prefix] == '/')))) {
                return true;
            }
        }
    }
    return false;
}
