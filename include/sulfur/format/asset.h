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

#ifdef __cplusplus
}
#endif

#endif
