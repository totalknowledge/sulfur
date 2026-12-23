#include "gltf_internal.h"
#include "../image/image_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum gltf_image_usage {
    GLTF_IMAGE_CORE = 1U,
    GLTF_IMAGE_BASIS = 2U,
    GLTF_IMAGE_WEBP = 4U,
    GLTF_IMAGE_WEBP_REQUIRED = 8U,
    GLTF_IMAGE_FALLBACK = 16U,
    GLTF_IMAGE_BASIS_REQUIRED = 32U,
};

void gltf_release_images(void *resource)
{
    gltf_images *images = resource;
    if (images == NULL || atomic_fetch_sub_explicit(&images->references, 1, memory_order_acq_rel) != 1) {
        return;
    }
    for (uint32_t i = 0; i < images->count; ++i) {
        sulfur_image_destroy((sulfur_image *)images->entries[i].image);
        free((char *)images->entries[i].path);
    }
    for (size_t i = 0; i < images->source_count; ++i) {
        free(images->locations[i].resolved);
        free(images->locations[i].effective);
    }
    free(images->locations);
    free(images->textures);
    for (uint32_t i = 0; i < images->material_count; ++i) free((char *)images->materials[i].name);
    free(images->materials);
    free(images);
}

static size_t smaller(size_t first, size_t second)
{
    return first < second ? first : second;
}

static sulfur_status copy_location(const char *source, char **out, asset_budget *budget, size_t *bytes)
{
    if (source == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t size = strlen(source) + 1;
    const size_t available = budget->limits.max_retained_bytes - budget->retained;
    if (!asset_charge(bytes, size, available)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = malloc(size);
    if (*out == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(*out, source, size);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status load_image(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, size_t index, enum gltf_image_usage kind, size_t *decoded, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_image *source = &document->parsed->images[index];
    *diagnostic = (sulfur_gltf_diagnostic){.kind = SULFUR_GLTF_DIAGNOSTIC_RESOURCE, .index = index};
    snprintf(diagnostic->property, sizeof(diagnostic->property), "images");
    snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s",
        document->source != NULL ? document->source : "");
    if ((source->uri == NULL) == (source->buffer_view == NULL) ||
        (source->buffer_view != NULL && source->mime_type == NULL)) {
        return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_ARGUMENT,
            "Image requires exactly one source and a MIME type for bufferView data");
    }
    const char *media = kind == GLTF_IMAGE_BASIS ? "image/ktx2" : kind == GLTF_IMAGE_WEBP ? "image/webp" : source->mime_type;
    if (source->mime_type != NULL && (kind != GLTF_IMAGE_CORE ? strcmp(source->mime_type, media) != 0 :
        strcmp(media, "image/png") != 0 && strcmp(media, "image/jpeg") != 0)) {
        return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_UNSUPPORTED_SCHEME, SULFUR_STATUS_UNSUPPORTED,
            kind == GLTF_IMAGE_BASIS ? "KHR_texture_basisu requires image/ktx2" :
                kind == GLTF_IMAGE_WEBP ? "EXT_texture_webp requires image/webp" : "Core texture images require PNG or JPEG");
    }

    asset_budget *budget = &document->budget;
    const size_t prior_retained = budget->retained;
    const size_t source_limit = smaller(config->max_image_source_bytes, budget->limits.max_resource_bytes);
    const size_t temporary = budget->limits.max_temporary_bytes - budget->temporary;
    const bool data = source->uri != NULL && strncmp(source->uri, "data:", 5) == 0;
    const char *name = source->name;
    asset_uri_resource acquired = {0};
    size_t allocation = 0, location_bytes = 0;
    gltf_image_location *location = &document->images->locations[index];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (source->buffer_view != NULL) {
        const cgltf_buffer_view *view = source->buffer_view;
        if (view->buffer == NULL || cgltf_buffer_view_data(view) == NULL || view->offset > view->buffer->size ||
            view->size > view->buffer->size - view->offset) {
            return asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_RANGE,
                "Image bufferView exceeds its buffer");
        }
        acquired.resource = (sulfur_asset_resource){.data = cgltf_buffer_view_data(view),
            .size = view->size};
    } else if (data) {
        snprintf(diagnostic->asset.reference, sizeof(diagnostic->asset.reference), "data URI");
    } else {
        snprintf(diagnostic->asset.reference, sizeof(diagnostic->asset.reference), "%s", source->uri);
        const asset_uri_policy uri_policy = {document->source, config->asset_root, config->resolve_relative,
            config->resolve, config->resolve_user, file};
        status = asset_external_uri(budget, &uri_policy, source->uri, 1,
            smaller(source_limit, temporary != 0 ? temporary - 1 : 0), &acquired, &diagnostic->asset);
        if (status == SULFUR_STATUS_SUCCESS) {
            name = acquired.effective != NULL ? acquired.effective :
                acquired.resolved != NULL ? acquired.resolved : source->uri;
            allocation = acquired.resource.size;
        }
    }
    asset_decoded_image candidate = {0};
    uint32_t shared = UINT32_MAX;
    char *path = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        const size_t individual = smaller(budget->limits.max_retained_bytes,
            smaller(config->max_decoded_image_bytes, config->max_image_decoded_bytes));
        if (individual < 4 || allocation >= temporary) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            const sulfur_image_limits limits = {.max_source_bytes = source_limit, .max_decoded_bytes = individual,
                .max_dimension = config->max_image_dimension, .max_temporary_bytes = temporary,
                .max_jpeg_coefficient_bytes = temporary};
            status = asset_image_decode_resource(&acquired.resource, data ? source->uri : NULL, media,
                true, allocation, budget->limits.max_embedded_bytes, &budget->embedded, &limits,
                &budget->deadline, &candidate);
            if (status == SULFUR_STATUS_SUCCESS) {
                if (kind == GLTF_IMAGE_CORE &&
                    (candidate.image->webp_components != 0 || candidate.image->mip_offsets != NULL)) {
                    status = SULFUR_STATUS_UNSUPPORTED;
                } else if (kind == GLTF_IMAGE_BASIS && (!candidate.image->basis_texture || candidate.image->basis_mapping ||
                    candidate.info.width % 4 != 0 || candidate.info.height % 4 != 0)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            shared = sulfur_image_find_equivalent(candidate.image, document->images->count,
                sulfur_mesh_image_at, document->images->entries);
            status = copy_location(acquired.resolved, &location->resolved, budget, &location_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = copy_location(acquired.effective, &location->effective, budget, &location_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS && shared == UINT32_MAX) {
            status = copy_location(name, &path, budget, &location_bytes);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            const sulfur_asset_failure interrupted = asset_deadline_check(&budget->deadline);
            asset_diagnostic(&diagnostic->asset, interrupted != SULFUR_ASSET_FAILURE_NONE ? interrupted :
                status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_ASSET_CANCELLED :
                status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_ASSET_RESOURCE_LIMIT :
                status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_ASSET_ALLOCATION_FAILED :
                data ? SULFUR_ASSET_INVALID_DATA_URI : SULFUR_ASSET_INVALID_RESPONSE,
                status, kind == GLTF_IMAGE_BASIS ? "Cannot transcode KHR_texture_basisu image within limits" :
                    kind == GLTF_IMAGE_WEBP ? "Cannot decode EXT_texture_webp image within limits" :
                    "Cannot decode PNG or JPEG image within limits using its declared MIME type");
        }
    }
    sulfur_asset_resource_release(&acquired.resource);
    free(acquired.local_location);
    budget->retained = prior_retained;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_checkpoint(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        while (shared == UINT32_MAX && candidate.image->gpu_variant != NULL) {
            const size_t pixels = asset_image_retained_bytes(candidate.image);
            size_t retained = prior_retained, decoded_bytes = *decoded;
            const size_t limit = budget->limits.max_retained_bytes;
            if (sulfur_image_charge_retention(candidate.image, location_bytes, limit, &retained) &&
                asset_charge(&decoded_bytes, pixels, config->max_decoded_image_bytes)) {
                break;
            }
            sulfur_image **last = &candidate.image->gpu_variant;
            while ((*last)->gpu_variant != NULL) {
                last = &(*last)->gpu_variant;
            }
            sulfur_image_destroy(*last);
            *last = NULL;
        }
        size_t retained = prior_retained;
        size_t decoded_bytes = *decoded;
        const size_t pixels = shared == UINT32_MAX ? asset_image_retained_bytes(candidate.image) : 0;
        const size_t limit = budget->limits.max_retained_bytes;
        const bool retained_image = shared == UINT32_MAX ?
            sulfur_image_charge_retention(candidate.image, location_bytes, limit, &retained) :
            asset_charge(&retained, location_bytes, limit);
        if (!retained_image || !asset_charge(&decoded_bytes, pixels, config->max_decoded_image_bytes)) {
            status = asset_diagnostic(&diagnostic->asset, SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE,
                "Decoded image exceeds retained image resource budget");
        } else {
            budget->retained = retained;
            *decoded = decoded_bytes;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && shared == UINT32_MAX) {
        shared = document->images->count++;
        document->images->entries[shared] = (sulfur_mesh_image){.path = path, .image = candidate.image,
            .has_transparency = candidate.transparent};
    } else {
        sulfur_image_destroy(candidate.image);
        free(path);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        location->index = shared;
    } else {
        free(location->resolved);
        free(location->effective);
        *location = (gltf_image_location){.index = UINT32_MAX};
    }
    return status;
}

sulfur_status gltf_load_images(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, sulfur_gltf_diagnostic *diagnostic)
{
    const size_t count = document->parsed->images_count;
    if (count == 0 && document->parsed->materials_count == 0 && document->parsed->meshes_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    asset_budget *budget = &document->budget;
    if (count > config->max_images || count > UINT32_MAX ||
        count > (SIZE_MAX - sizeof(gltf_images)) / (sizeof(sulfur_mesh_image) + sizeof(gltf_image_location)) ||
        !asset_charge(&budget->retained, sizeof(gltf_images) + count * (sizeof(sulfur_mesh_image) + sizeof(gltf_image_location)),
            budget->limits.max_retained_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "images",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Image table exceeds configured limits");
    }
    document->images = calloc(1, sizeof(gltf_images) + count * sizeof(sulfur_mesh_image));
    if (document->images == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "images",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate image table");
    }
    atomic_init(&document->images->references, 1);
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    document->images->locations = calloc(count, sizeof(gltf_image_location));
    if (document->images->locations == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "images",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate image locations");
    }
    document->images->source_count = count;
    for (size_t i = 0; i < count; ++i) document->images->locations[i].index = UINT32_MAX;
    const cgltf_data *data = document->parsed;
    if (!asset_charge(&budget->temporary, count, budget->limits.max_temporary_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "images",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Image usage table exceeds temporary memory budget");
    }
    uint8_t *usage = calloc(count, sizeof(*usage));
    if (usage == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "images",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate image usage table");
    }
    bool webp_required = false, basis_required = false;
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        webp_required |= strcmp(data->extensions_required[i], "EXT_texture_webp") == 0;
        basis_required |= strcmp(data->extensions_required[i], "KHR_texture_basisu") == 0;
    }
    for (size_t i = 0; i < data->textures_count; ++i) {
        const cgltf_texture *texture = &data->textures[i];
        if (texture->image != NULL) {
            usage[texture->image - data->images] |= texture->webp_image != NULL || texture->basisu_image != NULL ?
                GLTF_IMAGE_FALLBACK : GLTF_IMAGE_CORE;
        }
        if (texture->basisu_image != NULL) {
            usage[texture->basisu_image - data->images] |= GLTF_IMAGE_BASIS |
                (basis_required || (texture->image == NULL && texture->webp_image == NULL) ? GLTF_IMAGE_BASIS_REQUIRED : 0);
        }
        if (texture->webp_image != NULL) {
            usage[texture->webp_image - data->images] |=
                webp_required || (texture->image == NULL && texture->basisu_image == NULL) ?
                    GLTF_IMAGE_WEBP | GLTF_IMAGE_WEBP_REQUIRED : GLTF_IMAGE_WEBP;
        }
    }
    size_t decoded = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if ((usage[i] & (GLTF_IMAGE_WEBP | GLTF_IMAGE_BASIS)) == 0) {
            continue;
        }
        if ((usage[i] & GLTF_IMAGE_WEBP) != 0 && (usage[i] & GLTF_IMAGE_BASIS) != 0) {
            status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, i, "images",
                SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_ARGUMENT, "WebP and Basis sources require separate images");
            break;
        }
        const enum gltf_image_usage kind = (usage[i] & GLTF_IMAGE_BASIS) != 0 ? GLTF_IMAGE_BASIS : GLTF_IMAGE_WEBP;
        status = gltf_checkpoint(document, diagnostic);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = load_image(document, config, file, i, kind, &decoded, diagnostic);
            if ((usage[i] & (GLTF_IMAGE_WEBP_REQUIRED | GLTF_IMAGE_BASIS_REQUIRED)) == 0 &&
                (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_UNSUPPORTED ||
                 status == SULFUR_STATUS_TRANSFER_FAILED)) {
                status = gltf_checkpoint(document, diagnostic);
            }
        }
    }
    for (size_t i = 0; i < data->textures_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_texture *texture = &data->textures[i];
        if (texture->image != NULL &&
            (texture->webp_image == NULL || document->images->locations[texture->webp_image - data->images].index == UINT32_MAX) &&
            (texture->basisu_image == NULL || document->images->locations[texture->basisu_image - data->images].index == UINT32_MAX)) {
            usage[texture->image - data->images] |= GLTF_IMAGE_CORE;
        }
    }
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = gltf_checkpoint(document, diagnostic);
        if (status == SULFUR_STATUS_SUCCESS && (usage[i] == 0 || (usage[i] & GLTF_IMAGE_CORE) != 0)) {
            if (document->images->locations[i].index != UINT32_MAX) {
                status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, i, "images",
                    SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_ARGUMENT,
                    "A core texture requires PNG or JPEG");
            } else {
                status = load_image(document, config, file, i, GLTF_IMAGE_CORE, &decoded, diagnostic);
            }
        }
    }
    free(usage);
    budget->temporary -= count;
    if (status == SULFUR_STATUS_SUCCESS) {
        *diagnostic = (sulfur_gltf_diagnostic){.index = SULFUR_GLTF_NO_INDEX};
    }
    return status;
}

sulfur_status sulfur_gltf_get_image(const sulfur_gltf_document *document, size_t index, sulfur_gltf_image_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= document->parsed->images_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const cgltf_image *source = &document->parsed->images[index];
    *info = (sulfur_gltf_image_information){.name = source->name, .uri = source->uri, .mime_type = source->mime_type,
        .buffer_view = source->buffer_view != NULL ? (size_t)(source->buffer_view - document->parsed->buffer_views) :
            SULFUR_GLTF_NO_INDEX};
    if (document->images != NULL) {
        const gltf_image_location *location = &document->images->locations[index];
        info->resolved = location->resolved;
        info->effective = location->effective;
        if (location->index != UINT32_MAX) info->image = document->images->entries[location->index].image;
    }
    return SULFUR_STATUS_SUCCESS;
}
