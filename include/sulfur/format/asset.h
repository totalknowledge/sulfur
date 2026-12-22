#ifndef SULFUR_FORMAT_ASSET_H
#define SULFUR_FORMAT_ASSET_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_asset_resource {
    const void *data;
    size_t size;
    void (*release)(const void *data, void *user);
    void *user;
} sulfur_asset_resource;

typedef struct sulfur_asset_cache sulfur_asset_cache;
typedef sulfur_status (*sulfur_asset_cache_operation_function)(void *user);

sulfur_status sulfur_asset_cache_create(size_t budget_bytes, sulfur_asset_cache **cache);
sulfur_status sulfur_asset_cache_run(sulfur_asset_cache *cache, sulfur_asset_cache_operation_function operation, void *user);
sulfur_status sulfur_asset_cache_invalidate(sulfur_asset_cache *cache, const char *source, const char *reference);
sulfur_status sulfur_asset_cache_clear(sulfur_asset_cache *cache);
void sulfur_asset_cache_destroy(sulfur_asset_cache *cache);

typedef sulfur_status (*sulfur_asset_resolve_function)(const char *path, size_t max_bytes,
    void *user, sulfur_asset_resource *resource);

typedef struct sulfur_asset_location {
    const char *resolved;
    const char *effective;
    char failure_url[512];
    char failure_reason[192];
} sulfur_asset_location;

typedef sulfur_status (*sulfur_asset_resolve_relative_function)(const char *source, const char *reference,
    size_t max_bytes, void *user, sulfur_asset_resource *resource, sulfur_asset_location *location);

sulfur_status sulfur_asset_provider_register(const char *scheme, sulfur_asset_resolve_relative_function load, void *user);
sulfur_status sulfur_asset_provider_unregister(const char *scheme);

struct sulfur_http_configuration;

typedef struct sulfur_asset_load_options {
    const struct sulfur_http_configuration *http;
    bool (*cancelled)(void *user);
    void *cancel_user;
    uint32_t max_duration_ms;
} sulfur_asset_load_options;

sulfur_status sulfur_asset_resolve(const char *source, const char *reference, size_t max_bytes,
    const sulfur_asset_load_options *options, sulfur_asset_resource *resource, sulfur_asset_location *location);

sulfur_status sulfur_asset_load(const char *location, size_t max_bytes, sulfur_asset_resource *resource);

typedef struct sulfur_asset_transfer_budget sulfur_asset_transfer_budget;

typedef struct sulfur_asset_transfer_usage {
    size_t requests, bytes;
} sulfur_asset_transfer_usage;

typedef struct sulfur_asset_transfer_scope {
    sulfur_asset_transfer_usage limit, used;
} sulfur_asset_transfer_scope;

typedef struct sulfur_asset_resolver {
    sulfur_asset_resolve_relative_function relative;
    sulfur_asset_resolve_function path;
    void *user;
} sulfur_asset_resolver;

sulfur_status sulfur_asset_transfer_scope_begin(sulfur_asset_transfer_scope *scope, size_t requested_bytes,
    size_t *max_bytes);
bool sulfur_asset_transfer_scope_charge(sulfur_asset_transfer_scope *scope, size_t bytes);

bool sulfur_asset_next_alternative(const char *const *references, size_t count, size_t preferred,
    size_t *attempt, size_t *index);
bool sulfur_asset_location_matches(const sulfur_asset_location *location, const char *fallback, const char *source);
bool sulfur_asset_location_in_ancestry(const sulfur_asset_location *location, const char *fallback,
    const char *nul_delimited_sources, size_t source_bytes);

sulfur_status sulfur_asset_transfer_budget_create(sulfur_asset_transfer_usage limit,
    sulfur_asset_transfer_usage used, sulfur_asset_transfer_budget **budget);
void sulfur_asset_transfer_budget_destroy(sulfur_asset_transfer_budget *budget);
sulfur_asset_transfer_usage sulfur_asset_transfer_remaining(const sulfur_asset_transfer_budget *budget);
bool sulfur_asset_transfer_charge_bytes(sulfur_asset_transfer_budget *budget, size_t bytes);
sulfur_status sulfur_asset_transfer_resolve(sulfur_asset_transfer_budget *budget,
    sulfur_asset_transfer_scope *scope, const sulfur_asset_resolver *resolver, const char *source, const char *reference,
    size_t max_bytes, bool allow_empty, sulfur_asset_resource *resource, sulfur_asset_location *location);

typedef struct sulfur_asset_limits {
    size_t max_source_bytes, max_resource_bytes, max_external_bytes, max_external_requests;
    size_t max_embedded_bytes, max_retained_bytes, max_temporary_bytes;
    uint32_t max_duration_ms;
} sulfur_asset_limits;

typedef enum sulfur_asset_failure {
    SULFUR_ASSET_FAILURE_NONE,
    SULFUR_ASSET_NOT_FOUND,
    SULFUR_ASSET_INVALID_PATH,
    SULFUR_ASSET_UNAUTHORIZED,
    SULFUR_ASSET_UNSUPPORTED_SCHEME,
    SULFUR_ASSET_INVALID_DATA_URI,
    SULFUR_ASSET_TRANSFER_FAILED,
    SULFUR_ASSET_TIMEOUT,
    SULFUR_ASSET_CANCELLED,
    SULFUR_ASSET_RESOURCE_LIMIT,
    SULFUR_ASSET_AGGREGATE_LIMIT,
    SULFUR_ASSET_ALLOCATION_FAILED,
    SULFUR_ASSET_INVALID_RESPONSE,
} sulfur_asset_failure;

typedef struct sulfur_asset_diagnostic {
    sulfur_asset_failure kind;
    sulfur_status status;
    char source[512], reference[512], resolved[512], effective[512], reason[192];
} sulfur_asset_diagnostic;

sulfur_status sulfur_asset_data_uri_decode(const char *uri, size_t max_bytes,
    char media[64], sulfur_asset_resource *resource);

void sulfur_asset_resource_release(sulfur_asset_resource *resource);

#ifdef __cplusplus
}
#endif

#endif
