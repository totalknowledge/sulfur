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

typedef sulfur_status (*sulfur_asset_resolve_fn)(const char *path, size_t max_bytes,
    void *user, sulfur_asset_resource *resource);

typedef struct sulfur_asset_location {
    const char *resolved;
    const char *effective;
    char failure_url[512];
    char failure_reason[192];
} sulfur_asset_location;

/* Locations are canonical when available and borrowed for the lifetime of resource. */
typedef sulfur_status (*sulfur_asset_resolve_relative_fn)(const char *source, const char *reference,
    size_t max_bytes, void *user, sulfur_asset_resource *resource, sulfur_asset_location *location);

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

/* On success resource owns the binary bytes. Release it with sulfur_asset_resource_release.
 * The byte limit is literal, including zero. media identifies the explicit type, or is empty. */
sulfur_status sulfur_asset_data_uri_decode(const char *uri, size_t max_bytes,
    char media[64], sulfur_asset_resource *resource);

/* Release once and zero the resource. Its accompanying location becomes invalid. */
void sulfur_asset_resource_release(sulfur_asset_resource *resource);

#ifdef __cplusplus
}
#endif

#endif
