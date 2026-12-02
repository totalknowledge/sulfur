#define _POSIX_C_SOURCE 200809L

#include "adapter_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

sulfur_status sulfur_embed_read_source(const char *path, char **source, size_t *size,
                                        sulfur_embed_diagnostic *diagnostic)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        diagnostic->native_code = errno;
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Could not open source: %s", path);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    if (fseek(file, 0, SEEK_END) == 0) {
        long length = ftell(file);
        if (length >= 0 && (uintmax_t)length < SIZE_MAX && fseek(file, 0, SEEK_SET) == 0) {
            char *data = malloc((size_t)length + 1U);
            if (data == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else if (fread(data, 1U, (size_t)length, file) != (size_t)length) {
                free(data);
            } else {
                data[length] = '\0';
                *source = data;
                *size = (size_t)length;
                status = SULFUR_STATUS_SUCCESS;
            }
        }
    }
    if (status == SULFUR_STATUS_TRANSFER_FAILED) {
        diagnostic->native_code = errno;
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Could not read source: %s", path);
    }
    fclose(file);
    return status;
}

char *sulfur_embed_copy_source(const char *source, size_t size)
{
    if (size == SIZE_MAX) {
        return NULL;
    }
    char *copy = malloc(size + 1U);
    if (copy != NULL) {
        if (size != 0U) {
            memcpy(copy, source, size);
        }
        copy[size] = '\0';
    }
    return copy;
}

uint64_t sulfur_embed_monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

bool sulfur_embed_module_policy_active(const sulfur_embed_config *config)
{
    return config->allow_module != NULL ||
        (config->execution_policy != NULL && !config->execution_policy->unrestricted_module_imports);
}

bool sulfur_embed_module_allowed(const sulfur_embed_config *config, const char *name)
{
    return (config->execution_policy == NULL || sulfur_execution_policy_allows(
        config->execution_policy, SULFUR_EXECUTION_MODULE, name, 0)) &&
        (config->allow_module == NULL || config->allow_module(name, config->policy_user));
}
