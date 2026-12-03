#include "gltf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

sulfur_status gltf_load_buffers(sulfur_gltf_document *document, const sulfur_gltf_config *config,
    bool file, const uint8_t *bin, size_t bin_size, sulfur_gltf_diagnostic *diagnostic)
{
    const size_t count = document->parsed->buffers_count;
    const asset_uri_policy uri_policy = {document->source, config->asset_root, config->resolve_relative,
        config->resolve, config->resolve_user, file};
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
                asset_uri_resource acquired = {0};
                status = asset_external_uri(budget, &uri_policy, buffer->uri, buffer->size,
                    budget->limits.max_resource_bytes, &acquired, &diagnostic->asset);
                *destination = (gltf_buffer){acquired.resource, acquired.resolved, acquired.effective,
                    acquired.local_location, previous_external};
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
