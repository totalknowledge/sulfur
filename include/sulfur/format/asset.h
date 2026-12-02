#ifndef SULFUR_FORMAT_ASSET_H
#define SULFUR_FORMAT_ASSET_H

#include <stddef.h>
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

#ifdef __cplusplus
}
#endif

#endif
