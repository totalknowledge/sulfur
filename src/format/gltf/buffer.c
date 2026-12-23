#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include "gltf_internal.h"
#include "dispatch.h"
#include <meshoptimizer.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

sulfur_status gltf_load_buffers(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, const uint8_t *bin, size_t bin_size, sulfur_gltf_diagnostic *diagnostic)
{
    const size_t count = document->parsed->buffers_count;
    cgltf_data *data = document->parsed;
    bool ext_meshopt_required = false, khr_meshopt_required = false;
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        ext_meshopt_required |= strcmp(data->extensions_required[i], "EXT_meshopt_compression") == 0;
        khr_meshopt_required |= strcmp(data->extensions_required[i], "KHR_meshopt_compression") == 0;
    }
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
            if ((ext_meshopt_required || khr_meshopt_required) && (i != 0 || bin == NULL)) {
                bool fallback = false;
                for (size_t j = 0; j < data->buffer_views_count; ++j) {
                    const cgltf_buffer_view *view = &data->buffer_views[j];
                    const bool required = view->khr_meshopt_compression ? khr_meshopt_required : ext_meshopt_required;
                    if ((view->buffer == buffer && (!view->has_meshopt_compression || !required)) ||
                        (view->has_meshopt_compression && view->meshopt_compression.buffer == buffer)) {
                        fallback = false;
                        break;
                    }
                    fallback |= view->buffer == buffer;
                }
                if (fallback) {
                    continue;
                }
            }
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

sulfur_status gltf_decode_meshopt(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    asset_budget *budget = &document->budget;
    for (size_t i = 0; i < document->parsed->buffer_views_count; ++i) {
        cgltf_buffer_view *view = &document->parsed->buffer_views[i];
        if (!view->has_meshopt_compression) {
            continue;
        }
        const sulfur_status status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const cgltf_meshopt_compression *encoded = &view->meshopt_compression;
        const char *extension = view->khr_meshopt_compression ? "KHR_meshopt_compression" : "EXT_meshopt_compression";
        const bool attributes = encoded->mode == cgltf_meshopt_compression_mode_attributes;
        const bool triangles = encoded->mode == cgltf_meshopt_compression_mode_triangles;
        const size_t stride = encoded->stride, count = encoded->count;
        if (encoded->buffer->data == NULL || encoded->size == 0 || count == 0 ||
            stride * count != view->size || (view->stride != 0 && view->stride != stride) ||
            (attributes ? stride % 4 != 0 || stride > 256 :
                (stride != 2 && stride != 4) || (triangles ? count % 3 != 0 :
                    encoded->mode != cgltf_meshopt_compression_mode_indices)) ||
            encoded->filter >= cgltf_meshopt_compression_filter_max_enum ||
            (!attributes && encoded->filter != cgltf_meshopt_compression_filter_none) ||
            (encoded->filter == cgltf_meshopt_compression_filter_octahedral && stride != 4 && stride != 8) ||
            (encoded->filter == cgltf_meshopt_compression_filter_quaternion && stride != 8) ||
            (encoded->filter == cgltf_meshopt_compression_filter_color &&
                (!view->khr_meshopt_compression || (stride != 4 && stride != 8)))) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i, extension,
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid meshopt mode, filter or decoded layout");
        }
        if (!asset_charge(&budget->retained, view->size, budget->limits.max_retained_bytes)) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i, extension,
                SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Decoded meshopt view exceeds retained memory");
        }
        void *decoded = malloc(view->size);
        if (decoded == NULL) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i, extension,
                SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate decoded meshopt view");
        }
        const unsigned char *bytes = (const unsigned char *)encoded->buffer->data + encoded->offset;
        const int error = attributes ? meshopt_decodeVertexBuffer(decoded, count, stride, bytes, encoded->size) :
            triangles ? meshopt_decodeIndexBuffer(decoded, count, stride, bytes, encoded->size) :
            meshopt_decodeIndexSequence(decoded, count, stride, bytes, encoded->size);
        if (error != 0) {
            free(decoded);
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW, i, extension,
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid meshopt bitstream");
        }
        switch (encoded->filter) {
        case cgltf_meshopt_compression_filter_octahedral: meshopt_decodeFilterOct(decoded, count, stride); break;
        case cgltf_meshopt_compression_filter_quaternion: meshopt_decodeFilterQuat(decoded, count, stride); break;
        case cgltf_meshopt_compression_filter_exponential: meshopt_decodeFilterExp(decoded, count, stride); break;
        case cgltf_meshopt_compression_filter_color: meshopt_decodeFilterColor(decoded, count, stride); break;
        default: break;
        }
        view->data = decoded;
    }
    return gltf_checkpoint(document, diagnostic);
}

static bool draco_cancelled(void *user)
{
    return gltf_checkpoint(user, NULL) != SULFUR_STATUS_SUCCESS;
}

static sulfur_status store_draco_accessor(sulfur_gltf_document *document, const cgltf_accessor *accessor,
    const void *mesh, uint32_t id, bool indices)
{
    const size_t components = cgltf_num_components(accessor->type);
    const size_t width = cgltf_component_size(accessor->component_type);
    const size_t stride = width * components;
    const size_t index = accessor - document->parsed->accessors;
    asset_budget *budget = &document->budget;
    if (stride == 0 || accessor->count > SIZE_MAX / stride || components > 4 ||
        (indices && (components != 1 || width > 4))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t bytes = accessor->count * stride;
    gltf_decoded_accessor *entry = &document->decoded_accessors[index];
    const uint8_t *existing = entry->data;
    if ((existing == NULL && !asset_charge(&budget->retained, bytes, budget->limits.max_retained_bytes)) ||
        (existing != NULL && bytes > budget->limits.max_temporary_bytes - budget->temporary)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint8_t *decoded = malloc(bytes);
    if (decoded == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const bool valid = indices ? gltf_draco_indices(mesh, width, decoded, draco_cancelled, document) :
        gltf_draco_attribute(mesh, id, gltf_component(accessor->component_type), components, decoded,
            draco_cancelled, document);
    if (!valid || existing != NULL) {
        const bool equal = valid && memcmp(existing, decoded, bytes) == 0;
        free(decoded);
        return equal ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    entry->data = decoded;
    entry->unavailable = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_draco_primitive(sulfur_gltf_document *document, cgltf_primitive *primitive)
{
    cgltf_draco_mesh_compression *compression = &primitive->draco_mesh_compression;
    const cgltf_accessor *position = cgltf_find_accessor(primitive, cgltf_attribute_type_position, 0);
    const cgltf_buffer_view *view = compression->buffer_view;
    const uint8_t *source = cgltf_buffer_view_data(view);
    const bool strip = primitive->type == cgltf_primitive_type_triangle_strip;
    if (!strip && primitive->type != cgltf_primitive_type_triangles) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source == NULL || position == NULL ||
        compression->attributes_count == 0 || compression->attributes_count > primitive->attributes_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t corners = primitive->indices != NULL ? primitive->indices->count : position->count;
    if (corners < 3 || corners > UINT32_MAX || (!strip && corners % 3 != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t triangles = strip ? corners - 2 : corners / 3;
    const size_t maximum = document->budget.limits.max_temporary_bytes - document->budget.temporary;
    if (position->count > maximum / 128 || triangles > (maximum - position->count * 128) / 128 ||
        compression->attributes_count > (maximum - position->count * 128 - triangles * 128) / position->count / 16) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *mesh = NULL;
    const int decoded = gltf_draco_open(source, view->size, position->count, &triangles, &mesh);
    if (decoded != 0) {
        return decoded == 2 ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = !strip && triangles * 3 != corners ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    bool has_positions = false;
    for (size_t i = 0; i < compression->attributes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_attribute *attribute = &compression->attributes[i];
        const cgltf_accessor *target = NULL;
        for (size_t j = 0; j < primitive->attributes_count; ++j) {
            if (strcmp(primitive->attributes[j].name, attribute->name) == 0) {
                target = primitive->attributes[j].data;
                break;
            }
        }
        const uintptr_t encoded_id = (uintptr_t)attribute->data;
        if (target == NULL || target->count != position->count || encoded_id == 0 || encoded_id - 1 > UINT32_MAX) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else {
            has_positions |= target == position;
            status = store_draco_accessor(document, target, mesh, (uint32_t)(encoded_id - 1), false);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !has_positions) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool needs_triangle_list = strip || primitive->indices == NULL;
    if (status == SULFUR_STATUS_SUCCESS && primitive->indices != NULL &&
        (!strip || (corners == 3 && triangles == 1))) {
        status = store_draco_accessor(document, primitive->indices, mesh, 0, true);
    } else if (status == SULFUR_STATUS_SUCCESS && primitive->indices != NULL && primitive->indices->buffer_view == NULL) {
        gltf_decoded_accessor *indices = &document->decoded_accessors[primitive->indices - document->parsed->accessors];
        indices->unavailable = indices->data == NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS && needs_triangle_list) {
        const size_t count = triangles * 3;
        if (count > UINT32_MAX || count > SIZE_MAX / sizeof(uint32_t) ||
            !asset_charge(&document->budget.retained, count * sizeof(uint32_t), document->budget.limits.max_retained_bytes)) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            compression->decoded_indices = malloc(count * sizeof(uint32_t));
            if (compression->decoded_indices == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else if (!gltf_draco_indices(mesh, sizeof(uint32_t), compression->decoded_indices, draco_cancelled, document)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                compression->decoded_indices_count = count;
            }
        }
    }
    gltf_draco_close(mesh);
    return status;
}

sulfur_status gltf_decode_draco(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    cgltf_data *data = document->parsed;
    for (size_t mesh = 0; mesh < data->meshes_count; ++mesh) {
        for (size_t i = 0; i < data->meshes[mesh].primitives_count; ++i) {
            cgltf_primitive *primitive = &data->meshes[mesh].primitives[i];
            if (!primitive->has_draco_mesh_compression) {
                continue;
            }
            if (document->decoded_accessors == NULL) {
                const size_t count = data->accessors_count;
                if (count > SIZE_MAX / sizeof(*document->decoded_accessors) ||
                    !asset_charge(&document->budget.retained, count * sizeof(*document->decoded_accessors),
                        document->budget.limits.max_retained_bytes)) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                document->decoded_accessors = calloc(count, sizeof(*document->decoded_accessors));
                if (document->decoded_accessors == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
            }
            sulfur_status status = gltf_checkpoint(document, diagnostic);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = decode_draco_primitive(document, primitive);
            }
            const sulfur_status checkpoint = gltf_checkpoint(document, diagnostic);
            if (checkpoint != SULFUR_STATUS_SUCCESS) {
                return checkpoint;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, mesh, "KHR_draco_mesh_compression",
                    status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_AGGREGATE_LIMIT :
                    status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_ASSET_ALLOCATION_FAILED : SULFUR_ASSET_FAILURE_NONE,
                    status, status == SULFUR_STATUS_UNSUPPORTED ? "Draco primitive requires triangles or a triangle strip" :
                    "Cannot decode Draco geometry matching its accessors");
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
