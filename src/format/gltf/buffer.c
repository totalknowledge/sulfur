#define _XOPEN_SOURCE 700
#include "gltf_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static asset_path_result decode_path(char *out, const char *uri, size_t prefix)
{
    size_t length = prefix;
    for (const char *p = uri; *p != 0; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '%') {
            if (p[1] == 0 || p[2] == 0 || asset_hex_digit((unsigned char)p[1]) < 0 || asset_hex_digit((unsigned char)p[2]) < 0) {
                return ASSET_PATH_INVALID;
            }
            c = (unsigned char)(asset_hex_digit((unsigned char)p[1]) * 16 + asset_hex_digit((unsigned char)p[2]));
            p += 2;
            if (c == '/') {
                return ASSET_PATH_INVALID;
            }
        }
        if (c < 32 || c == 127 || c == '\\' || c == ':' || c == '?' || c == '#') {
            return ASSET_PATH_INVALID;
        }
        out[length++] = (char)c;
    }
    out[length] = 0;
    return asset_normalize_path(out, out + prefix, prefix, true, false);
}

static sulfur_status filesystem_buffer(sulfur_gltf_document *document, const sulfur_gltf_config *config,
    const char *uri, size_t limit, gltf_buffer *destination, sulfur_asset_diagnostic *diagnostic)
{
    const char *source = document->source;
    const char *slash = strrchr(source, '/');
    const size_t dir_size = slash == NULL ? 1U : slash == source ? 1U : (size_t)(slash - source);
    if (dir_size >= sizeof(diagnostic->resolved) || strlen(uri) >= sizeof(diagnostic->resolved)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_RANGE,
            "Asset path is too long");
    }
    char dir[sizeof(diagnostic->resolved)];
    memcpy(dir, slash == NULL ? "." : source, dir_size);
    dir[dir_size] = 0;
    const char *root = dir;
    const char *prefix = "";
    char canonical_dir[4096], canonical_root[4096];
    if (config->asset_root != NULL) {
        if (realpath(config->asset_root, canonical_root) == NULL || realpath(dir, canonical_dir) == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_NOT_FOUND, SULFUR_STATUS_TRANSFER_FAILED,
                "Asset root or source directory was not found");
        }
        root = canonical_root;
        prefix = asset_relative_path(root, canonical_dir);
        if (prefix == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_INVALID_ARGUMENT,
                "Document is outside the configured asset root");
        }
    }
    const size_t prefix_size = strlen(prefix);
    if (prefix_size + strlen(uri) + 2 > sizeof(diagnostic->resolved)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_RANGE,
            "Asset path is too long");
    }
    memcpy(diagnostic->resolved, prefix, prefix_size);
    if (prefix_size != 0) {
        diagnostic->resolved[prefix_size] = '/';
    }
    const asset_path_result path = decode_path(diagnostic->resolved, uri, prefix_size + (prefix_size != 0));
    if (path != ASSET_PATH_VALID) {
        return asset_diagnostic(diagnostic, path == ASSET_PATH_ESCAPES_ROOT ? SULFUR_ASSET_UNAUTHORIZED :
            SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_ARGUMENT, "Expected a relative path inside the asset root");
    }
    const int directory = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int fd = -1;
    if (directory >= 0) {
        fd = open_asset(directory, diagnostic->resolved);
        const int error = errno;
        close(directory);
        errno = error;
    }
    sulfur_status status = asset_file_resource(fd, limit, true, &document->budget.deadline,
        &destination->resource, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS) {
        asset_budget *budget = &document->budget;
        const size_t bytes = strlen(root) + strlen(diagnostic->resolved) + 2;
        const size_t remaining = budget->limits.max_retained_bytes - budget->retained - destination->resource.size;
        if (bytes > remaining) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
                "Resource path exceeds retained memory budget");
        }
        destination->local_location = malloc(bytes);
        if (destination->local_location == NULL) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED,
                "Cannot retain resource location");
        }
        snprintf(destination->local_location, bytes, "%s%s%s", root, strcmp(root, "/") == 0 ? "" : "/",
            diagnostic->resolved);
        destination->resolved = destination->effective = destination->local_location;
        budget->retained += bytes;
    }
    return status;
}

static sulfur_status embedded_buffer(sulfur_gltf_document *document, const cgltf_buffer *buffer,
    gltf_buffer *destination, sulfur_asset_diagnostic *diagnostic)
{
    asset_budget *budget = &document->budget;
    if (!asset_charge(&budget->embedded, buffer->size, budget->limits.max_embedded_bytes)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
            "Embedded buffers exceed their aggregate byte limit");
    }
    const size_t retained = budget->limits.max_retained_bytes - budget->retained;
    if (retained <= buffer->size) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
            "Embedded buffer exceeds retained memory budget");
    }
    uint8_t *bytes;
    size_t length, allocation;
    char media[64];
    const sulfur_status status = asset_data_uri_decode_until(buffer->uri, buffer->size, media,
        &bytes, &length, &allocation, &budget->deadline);
    if (status != SULFUR_STATUS_SUCCESS) {
        const sulfur_asset_failure interrupted = asset_deadline_check(&budget->deadline);
        return asset_diagnostic(diagnostic, interrupted != SULFUR_ASSET_FAILURE_NONE ? interrupted :
            status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_ASSET_ALLOCATION_FAILED : SULFUR_ASSET_INVALID_DATA_URI,
            status, "Cannot decode embedded glTF buffer");
    }
    if (length != buffer->size || (strcasecmp(media, "application/octet-stream") != 0 &&
        strcasecmp(media, "application/gltf-buffer") != 0)) {
        free(bytes);
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_DATA_URI, SULFUR_STATUS_INVALID_ARGUMENT,
            "Embedded buffer has an invalid media type or byte length");
    }
    budget->retained += allocation;
    destination->resource = (sulfur_asset_resource){bytes, length, asset_release_buffer, NULL};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status external_buffer(sulfur_gltf_document *document, const sulfur_gltf_config *config, bool file,
    const cgltf_buffer *buffer, gltf_buffer *destination, sulfur_asset_diagnostic *diagnostic)
{
    asset_budget *budget = &document->budget;
    const char *uri = buffer->uri;
    const size_t scheme = strcspn(uri, ":/?#");
    const bool has_scheme = uri[scheme] == ':';
    const bool http = strncasecmp(uri, "https://", 8) == 0 || strncasecmp(uri, "http://", 7) == 0;
    if (has_scheme && !http) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNSUPPORTED_SCHEME, SULFUR_STATUS_UNSUPPORTED,
            "Unsupported external buffer URI scheme");
    }
    if (uri[0] == '/' || uri[0] == '\\' || uri[0] == 0 || (http && config->resolve_relative == NULL)) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_UNSUPPORTED,
            "External buffer needs an authorized resolver or relative asset path");
    }
    const size_t external = budget->limits.max_external_bytes - budget->external;
    const size_t retained = budget->limits.max_retained_bytes - budget->retained;
    if (!asset_charge(&budget->requests, 1, budget->limits.max_external_requests) ||
        buffer->size > external || buffer->size > retained) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
            "External buffer exceeds aggregate resource limits");
    }
    const size_t limit = budget->limits.max_resource_bytes < external ? budget->limits.max_resource_bytes : external;
    const size_t request_limit = limit < retained ? limit : retained;
    sulfur_asset_location location = {0};
    sulfur_status status;
    if (config->resolve_relative != NULL) {
        status = asset_resolve(document->source, uri, request_limit, true,
            config->resolve_relative, config->resolve, config->resolve_user,
            &destination->resource, &location, diagnostic);
    } else if (config->resolve != NULL) {
        char path[sizeof(diagnostic->resolved)];
        if (strlen(uri) >= sizeof(path) || decode_path(path, uri, 0) != ASSET_PATH_VALID) {
            return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_PATH, SULFUR_STATUS_INVALID_ARGUMENT,
                "Legacy resolver requires a safe relative asset path");
        }
        status = asset_resolve(document->source, path, request_limit, true, NULL,
            config->resolve, config->resolve_user, &destination->resource, &location, diagnostic);
        snprintf(diagnostic->reference, sizeof(diagnostic->reference), "%s", uri);
        snprintf(diagnostic->resolved, sizeof(diagnostic->resolved), "%s", path);
    } else if (file) {
        status = filesystem_buffer(document, config, uri, request_limit, destination, diagnostic);
    } else {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_UNAUTHORIZED, SULFUR_STATUS_UNSUPPORTED,
            "Memory input needs a resolver for external buffers");
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (destination->resource.size < buffer->size) {
        return asset_diagnostic(diagnostic, SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_RANGE,
            "External buffer is shorter than its declared byte length");
    }
    budget->external += destination->resource.size;
    budget->retained += destination->resource.size;
    if (destination->local_location == NULL) {
        destination->resolved = location.resolved;
        destination->effective = location.effective;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_load_buffers(sulfur_gltf_document *document, const sulfur_gltf_config *config,
    bool file, const uint8_t *bin, size_t bin_size, sulfur_gltf_diagnostic *diagnostic)
{
    const size_t count = document->parsed->buffers_count;
    asset_budget *budget = &document->budget;
    if (count > SIZE_MAX / sizeof(gltf_buffer) ||
        !asset_charge(&budget->retained, count * sizeof(gltf_buffer), budget->limits.max_retained_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "buffers",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Buffer table exceeds retained memory budget");
    }
    if (count != 0) {
        document->buffers = calloc(count, sizeof(gltf_buffer));
        if (document->buffers == NULL) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "buffers",
                SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate buffer table");
        }
    }
    if (bin != NULL && (count == 0 || document->parsed->buffers[0].uri != NULL)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONTAINER, 0, "BIN",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "GLB binary chunk must back the first buffer");
    }
    size_t previous_external = SULFUR_GLTF_NO_INDEX;
    for (size_t i = 0; i < count; ++i) {
        sulfur_status status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        cgltf_buffer *buffer = &document->parsed->buffers[i];
        gltf_buffer *destination = &document->buffers[i];
        *diagnostic = (sulfur_gltf_diagnostic){.kind = SULFUR_GLTF_DIAGNOSTIC_RESOURCE, .index = i};
        snprintf(diagnostic->property, sizeof(diagnostic->property), "buffers");
        snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s",
            document->source != NULL ? document->source : "");
        if (buffer->uri != NULL) {
            snprintf(diagnostic->asset.reference, sizeof(diagnostic->asset.reference), "%s", buffer->uri);
        }
        if (buffer->size > budget->limits.max_resource_bytes) {
            return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_RESOURCE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
                "Declared buffer exceeds individual byte limit");
        }
        if (buffer->uri == NULL) {
            if (i != 0 || bin == NULL || bin_size < buffer->size || bin_size - buffer->size > 3) {
                return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_INVALID_RESPONSE,
                    SULFUR_STATUS_INVALID_ARGUMENT, "Missing or incorrectly sized GLB binary chunk");
            }
            for (size_t j = buffer->size; j < bin_size; ++j) {
                if (bin[j] != 0) {
                    return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_INVALID_RESPONSE,
                        SULFUR_STATUS_INVALID_ARGUMENT, "GLB binary padding must be zero");
                }
            }
            if (!asset_charge(&budget->embedded, bin_size, budget->limits.max_embedded_bytes)) {
                return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_AGGREGATE_LIMIT,
                    SULFUR_STATUS_INVALID_RANGE, "GLB binary chunk exceeds embedded byte budget");
            }
            destination->resource = (sulfur_asset_resource){bin, buffer->size, NULL, NULL};
        } else if (strncmp(buffer->uri, "data:", 5) == 0) {
            status = embedded_buffer(document, buffer, destination, &diagnostic->asset);
        } else {
            size_t cached = i;
            for (size_t j = previous_external; j != SULFUR_GLTF_NO_INDEX; j = document->buffers[j].previous_external) {
                if (strcmp(document->parsed->buffers[j].uri, buffer->uri) == 0) {
                    cached = j;
                    break;
                }
            }
            if (cached < i) {
                *destination = document->buffers[cached];
                destination->resource.release = NULL;
                destination->local_location = NULL;
                if (destination->resource.size < buffer->size) {
                    status = asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_INVALID_RESPONSE,
                        SULFUR_STATUS_INVALID_RANGE, "Cached resource is shorter than its declared buffer");
                }
            } else {
                status = external_buffer(document, config, file, buffer, destination, &diagnostic->asset);
                destination->previous_external = previous_external;
                previous_external = i;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        buffer->data = (void *)destination->resource.data;
    }
    *diagnostic = (sulfur_gltf_diagnostic){.index = SULFUR_GLTF_NO_INDEX};
    return SULFUR_STATUS_SUCCESS;
}
