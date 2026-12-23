#define _GNU_SOURCE

#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include "adapter_internal.h"
#include "../format/asset_io_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __linux__
#include <dlfcn.h>
#endif

#define EMBED_STRINGIFY_VALUE(value) #value
#define EMBED_STRINGIFY(value) EMBED_STRINGIFY_VALUE(value)

extern const sulfur_embed_adapter *sulfur_embed_javascript_adapter(void) __attribute__((weak));
extern const sulfur_embed_adapter *sulfur_embed_python_adapter(void) __attribute__((weak));
extern const sulfur_embed_adapter *sulfur_embed_webassembly_adapter(void) __attribute__((weak));
extern const sulfur_embed_adapter *sulfur_embed_java_adapter(void) __attribute__((weak));

const sulfur_embed_adapter *sulfur_embed_available_adapter(const char *language, sulfur_embed_diagnostic *diagnostic)
{
    static const struct {
        const char *language;
        const sulfur_embed_adapter *(*adapter)(void);
    } languages[] = {
        {"javascript", sulfur_embed_javascript_adapter},
        {"python", sulfur_embed_python_adapter},
        {"webassembly", sulfur_embed_webassembly_adapter},
        {"java", sulfur_embed_java_adapter},
    };
    for (size_t i = 0; i < sizeof(languages) / sizeof(languages[0]); ++i) {
        if (strcmp(language, languages[i].language) != 0) {
            continue;
        }
        if (languages[i].adapter != NULL) {
            return languages[i].adapter();
        }

#ifdef __linux__
        char library[64], symbol_name[64];
        snprintf(library, sizeof(library), "libsulfur-embed-%s.so." EMBED_STRINGIFY(SULFUR_EMBED_SDK_ABI), language);
        snprintf(symbol_name, sizeof(symbol_name), "sulfur_embed_%s_adapter", language);
        void *module = dlopen(library, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        if (module == NULL) {
            const char *error = dlerror();
            if (error != NULL) {
                snprintf(diagnostic->detail, sizeof(diagnostic->detail), "%s", error);
            }
            break;
        }
        void *symbol = dlsym(module, symbol_name);
        const sulfur_embed_adapter *(*factory)(void);
        static_assert(sizeof(factory) == sizeof(symbol));
        memcpy(&factory, &symbol, sizeof(factory));
        const sulfur_embed_adapter *adapter = symbol != NULL ? factory() : NULL;
        if (symbol == NULL) {
            const char *error = dlerror();
            if (error != NULL) {
                snprintf(diagnostic->detail, sizeof(diagnostic->detail), "%s", error);
            }
        }
        (void)dlclose(module);
        if (adapter != NULL) {
            return adapter;
        }
#endif
        break;
    }
    diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
    snprintf(diagnostic->message, sizeof(diagnostic->message), "No available adapter for language '%s'", language);
    return NULL;
}

bool sulfur_embed_source_suffix(const char *location, const char *suffix)
{
    const size_t length = asset_location_is_uri(location) ? strcspn(location, "?#") : strlen(location);
    const size_t suffix_length = strlen(suffix);
    return length >= suffix_length && strncasecmp(location + length - suffix_length, suffix, suffix_length) == 0;
}

sulfur_status sulfur_embed_read_source(const char *path, char **source, size_t *size,
                                        sulfur_embed_diagnostic *diagnostic)
{
    sulfur_asset_resource resource;
    sulfur_status status = sulfur_asset_load(path, SIZE_MAX - 1U, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        char *copy = sulfur_embed_copy_source(resource.data, resource.size);
        if (copy != NULL) {
            *source = copy;
            *size = resource.size;
        } else {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_asset_resource_release(&resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Could not read source %s (%s)",
            path, sulfur_status_string(status));
    }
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
    if (sulfur_monotonic_time(&now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

bool sulfur_embed_module_policy_active(const sulfur_embed_configuration *config)
{
    return config->allow_module != NULL ||
        (config->execution_policy != NULL && !config->execution_policy->unrestricted_module_imports);
}

bool sulfur_embed_module_allowed(const sulfur_embed_configuration *config, const char *name)
{
    return (config->execution_policy == NULL || sulfur_execution_policy_allows(
        config->execution_policy, SULFUR_EXECUTION_MODULE, name, 0)) &&
        (config->allow_module == NULL || config->allow_module(name, config->policy_user));
}
