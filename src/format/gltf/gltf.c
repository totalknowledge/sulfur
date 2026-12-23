#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include "gltf_internal.h"
#include "dispatch.h"

#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static thread_local locale_t parser_locale;
#define CGLTF_ATOF(text) _atof_l(text, parser_locale)
#endif
#define CGLTF_VALIDATE_SKIP_PARENT_CYCLES
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

typedef union parser_allocation parser_allocation;
union parser_allocation {
    max_align_t alignment;
    struct {
        parser_allocation *previous, *next;
        size_t size;
    } info;
};

void sulfur_gltf_configuration_default(sulfur_gltf_configuration *config)
{
    if (config != NULL) {
        const size_t mib = 1024U * 1024U;
        *config = (sulfur_gltf_configuration){.limits = {
            .max_source_bytes = 128U * mib, .max_resource_bytes = 256U * mib,
            .max_external_bytes = 512U * mib, .max_external_requests = 256,
            .max_embedded_bytes = 256U * mib, .max_retained_bytes = 1536U * mib,
            .max_temporary_bytes = 640U * mib, .max_duration_ms = 30000,
        }, .max_images = 4096, .max_image_source_bytes = 64U * mib, .max_image_decoded_bytes = 128U * mib,
            .max_decoded_image_bytes = 1024U * mib, .max_image_dimension = 8192};
    }
}

static sulfur_gltf_configuration effective_config(const sulfur_gltf_configuration *requested)
{
    sulfur_gltf_configuration result;
    sulfur_gltf_configuration_default(&result);
    if (requested != NULL) {
        const sulfur_gltf_configuration defaults = result;
        result = *requested;
#define LIMIT(name) if (result.limits.name == 0) { result.limits.name = defaults.limits.name; }
        LIMIT(max_source_bytes)
        LIMIT(max_resource_bytes)
        LIMIT(max_external_bytes)
        LIMIT(max_external_requests)
        LIMIT(max_embedded_bytes)
        LIMIT(max_retained_bytes)
        LIMIT(max_temporary_bytes)
        LIMIT(max_duration_ms)
#undef LIMIT
#define IMAGE_LIMIT(name) if (result.name == 0) { result.name = defaults.name; }
        IMAGE_LIMIT(max_images)
        IMAGE_LIMIT(max_image_source_bytes)
        IMAGE_LIMIT(max_image_decoded_bytes)
        IMAGE_LIMIT(max_decoded_image_bytes)
        IMAGE_LIMIT(max_image_dimension)
#undef IMAGE_LIMIT
    }
    return result;
}

sulfur_status gltf_failure(sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_diagnostic_kind kind,
    size_t index, const char *property, sulfur_asset_failure failure, sulfur_status status, const char *reason)
{
    if (diagnostic != NULL) {
        diagnostic->kind = kind;
        diagnostic->index = index;
        snprintf(diagnostic->property, sizeof(diagnostic->property), "%s", property);
    }
    return asset_diagnostic(diagnostic != NULL ? &diagnostic->asset : NULL, failure, status, reason);
}

sulfur_status gltf_checkpoint(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const sulfur_asset_failure failure = asset_deadline_check(&document->budget.deadline);
    if (failure == SULFUR_ASSET_FAILURE_NONE) {
        return SULFUR_STATUS_SUCCESS;
    }
    return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
        failure, failure == SULFUR_ASSET_CANCELLED ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_INVALID_RANGE,
        failure == SULFUR_ASSET_CANCELLED ? "Document load cancelled" : "Document loading deadline expired");
}

static void *parser_allocate(void *user, size_t size)
{
    sulfur_gltf_document *document = user;
    if (gltf_checkpoint(document, NULL) != SULFUR_STATUS_SUCCESS) {
        document->interrupted = true;
        return NULL;
    }
    asset_budget *budget = &document->budget;
    if (size > SIZE_MAX - sizeof(parser_allocation)) {
        document->allocation_limit = true;
        return NULL;
    }
    size += sizeof(parser_allocation);
    if (size > budget->limits.max_temporary_bytes - budget->temporary ||
        size > budget->limits.max_retained_bytes - budget->retained) {
        document->allocation_limit = true;
        return NULL;
    }
    parser_allocation *allocation = malloc(size);
    if (allocation == NULL) {
        return NULL;
    }
    allocation->info = (typeof(allocation->info)){.next = document->parser_allocations, .size = size};
    if (allocation->info.next != NULL) {
        allocation->info.next->info.previous = allocation;
    }
    document->parser_allocations = allocation;
    budget->temporary += size;
    budget->retained += size;
    return allocation + 1;
}

static void parser_free(void *user, void *data)
{
    if (data == NULL) {
        return;
    }
    sulfur_gltf_document *document = user;
    parser_allocation *allocation = (parser_allocation *)data - 1;
    if (allocation->info.previous != NULL) {
        allocation->info.previous->info.next = allocation->info.next;
    } else {
        document->parser_allocations = allocation->info.next;
    }
    if (allocation->info.next != NULL) {
        allocation->info.next->info.previous = allocation->info.previous;
    }
    if (document->parsing) {
        document->budget.temporary -= allocation->info.size;
    }
    document->budget.retained -= allocation->info.size;
    free(allocation);
}

static sulfur_status container(sulfur_gltf_format *format, const uint8_t **json, size_t *json_size,
    const uint8_t **bin, size_t *bin_size, sulfur_gltf_diagnostic *diagnostic)
{
    const uint8_t *bytes = *json;
    const size_t size = *json_size;
    const bool magic = size >= 4 && memcmp(bytes, "glTF", 4) == 0;
    if (*format == SULFUR_GLTF_AUTO) {
        *format = magic ? SULFUR_GLTF_GLB : SULFUR_GLTF_JSON;
    }
    if (!magic && *format == SULFUR_GLTF_JSON) {
        if (size >= 3U && memcmp(bytes, "\xef\xbb\xbf", 3U) == 0) {
            *json += 3U;
            *json_size -= 3U;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const char *reason = "Invalid GLB header or format selection";
    if (magic && *format == SULFUR_GLTF_GLB && size >= 20 && asset_read_le(bytes + 8, 4) == size) {
        if (asset_read_le(bytes + 4, 4) != 2) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_VERSION, SULFUR_GLTF_NO_INDEX, "version",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_UNSUPPORTED, "GLB version is unsupported");
        }
        bool found_json = false;
        bool found_bin = false;
        size_t offset = 12;
        reason = "Invalid GLB chunk length, alignment or order";
        while (size - offset >= 8) {
            const size_t length = asset_read_le(bytes + offset, 4);
            const uint8_t *type = bytes + offset + 4;
            offset += 8;
            if ((length & 3U) != 0 || length > size - offset) {
                break;
            }
            if (!found_json) {
                if (memcmp(type, "JSON", 4) != 0 || length == 0) {
                    break;
                }
                *json = bytes + offset;
                *json_size = length;
                found_json = true;
            } else if (memcmp(type, "BIN\0", 4) == 0) {
                if (found_bin || offset != (size_t)(*json - bytes) + *json_size + 8U) {
                    break;
                }
                *bin = bytes + offset;
                *bin_size = length;
                found_bin = true;
            } else if (memcmp(type, "JSON", 4) == 0) {
                break;
            }
            offset += length;
            if (offset == size) {
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONTAINER, SULFUR_GLTF_NO_INDEX, "chunks",
        SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, reason);
}

static bool known_version(const char *version)
{
    return version != NULL && strcmp(version, "2.0") == 0;
}

static cgltf_result parse_json(sulfur_gltf_document *document, const void *bytes, size_t size)
{
    const cgltf_options options = {.type = cgltf_file_type_gltf,
        .memory = {.alloc_func = parser_allocate, .free_func = parser_free, .user_data = document}};
    locale_t locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (locale == (locale_t)0) {
        return cgltf_result_out_of_memory;
    }
#ifdef _WIN32
    locale_t previous = parser_locale;
    parser_locale = locale;
#else
    locale_t previous = uselocale(locale);
#endif
    document->parsing = true;
    const cgltf_result result = cgltf_parse(&options, bytes, size, &document->parsed);
    document->parsing = false;
    document->budget.temporary = 0;
#ifdef _WIN32
    parser_locale = previous;
#else
    uselocale(previous);
#endif
    freelocale(locale);
    return result;
}

static sulfur_status parse(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, sulfur_gltf_diagnostic *diagnostic)
{
    const uint8_t *json = document->source_bytes.data;
    size_t json_size = document->source_bytes.size;
    const uint8_t *bin = NULL;
    size_t bin_size = 0;
    sulfur_gltf_format format = config->format;
    sulfur_status status = container(&format, &json, &json_size, &bin, &bin_size, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (json_size > INT_MAX || !gltf_json_valid(json, json_size, &document->budget.deadline)) {
        status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_JSON, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid or oversized glTF JSON");
    }
    const cgltf_result parsed = parse_json(document, json, json_size);
    status = gltf_checkpoint(document, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS || document->interrupted) {
        return status != SULFUR_STATUS_SUCCESS ? status : gltf_failure(diagnostic,
            SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "", SULFUR_ASSET_CANCELLED,
            SULFUR_STATUS_RESOURCE_BUSY, "Parser allocation interrupted");
    }
    if (document->allocation_limit || parsed == cgltf_result_out_of_memory) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
            document->allocation_limit ? SULFUR_ASSET_AGGREGATE_LIMIT : SULFUR_ASSET_ALLOCATION_FAILED,
            document->allocation_limit ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_ALLOCATION_FAILED,
            "Cannot allocate glTF parser storage");
    }
    if (parsed == cgltf_result_legacy_gltf || (parsed == cgltf_result_success &&
        (!known_version(document->parsed->asset.version) ||
        (document->parsed->asset.min_version != NULL && !known_version(document->parsed->asset.min_version))))) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_VERSION, SULFUR_GLTF_NO_INDEX, "asset.version",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_UNSUPPORTED, "Expected glTF asset version 2.0");
    }
    if (parsed != cgltf_result_success) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid glTF object structure or references");
    }
    status = gltf_validate_structure(document, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS) {
        gltf_inspect(document, format);
        status = gltf_validate_layout(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_validate_material_variants(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_load_buffers(document, config, file, bin, bin_size, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_decode_meshopt(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_decode_draco(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gltf_validate_values(document, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS && document->warning.asset.status == SULFUR_STATUS_SUCCESS) {
        status = gltf_load_images(document, config, file, diagnostic);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = gltf_load_textures(document, diagnostic);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = gltf_load_materials(document, diagnostic);
        }
    }
    return status == SULFUR_STATUS_SUCCESS ? gltf_checkpoint(document, diagnostic) : status;
}

static sulfur_status load(const void *bytes, size_t size, const char *source, bool file,
    const sulfur_gltf_configuration *requested, sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_document **out)
{
    sulfur_gltf_diagnostic local = {.index = SULFUR_GLTF_NO_INDEX};
    if (diagnostic == NULL) {
        diagnostic = &local;
    } else {
        *diagnostic = local;
    }
    if (out != NULL) {
        *out = NULL;
    }
    if (out == NULL || (file && (source == NULL || *source == '\0')) || (!file && (bytes == NULL || size == 0))) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Expected a source and output handle");
    }
    const sulfur_gltf_configuration config = effective_config(requested);
    if ((unsigned)config.format > SULFUR_GLTF_GLB) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_gltf_document *document = calloc(1, sizeof(*document));
    if (document == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate glTF document");
    }
    document->source = source;
    document->budget = (asset_budget){.limits = config.limits, .retained = sizeof(*document),
        .deadline = asset_deadline_start(config.limits.max_duration_ms, config.cancelled, config.cancel_user)};
    sulfur_status status = gltf_checkpoint(document, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS && sizeof(*document) > config.limits.max_retained_bytes) {
        status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Document exceeds retained byte budget");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const size_t retained = config.limits.max_retained_bytes - sizeof(*document);
        const size_t limit = config.limits.max_source_bytes < retained ? config.limits.max_source_bytes : retained;
        if (file) {
            status = asset_file_resource_cached(open(source, O_RDONLY | O_NONBLOCK | O_CLOEXEC), source, limit, false,
                &document->budget.deadline, &document->source_bytes, &diagnostic->asset);
            if (status != SULFUR_STATUS_SUCCESS) {
                diagnostic->kind = SULFUR_GLTF_DIAGNOSTIC_RESOURCE;
            }
        } else if (size > limit) {
            status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
                SULFUR_ASSET_RESOURCE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Source exceeds byte limit");
        } else {
            void *copy = malloc(size);
            if (copy != NULL) {
                memcpy(copy, bytes, size);
                document->source_bytes = (sulfur_asset_resource){copy, size, asset_release_buffer, NULL};
            } else {
                status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "",
                    SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate source copy");
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        document->budget.retained += document->source_bytes.size;
        status = parse(document, &config, file, diagnostic);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic->asset.source[0] == '\0' && source != NULL) {
            snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s", source);
        }
        sulfur_gltf_document_destroy(document);
        return status;
    }
    snprintf(document->source_label, sizeof(document->source_label), "%s", source != NULL ? source : "");
    document->source = document->source_label;
    document->load_deadline_started = document->budget.deadline.running;
    document->budget.deadline.running = false;
    *out = document;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gltf_document_load_file(const char *path, const sulfur_gltf_configuration *config,
    sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_document **document)
{
    if (!asset_location_is_uri(path)) {
        return load(NULL, 0, path, true, config, diagnostic, document);
    }
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *document = NULL;
    if (strncasecmp(path, "file:", 5) == 0) {
        char *local;
        sulfur_status status = asset_file_uri_path(path, &local);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = load(NULL, 0, local, true, config, diagnostic, document);
        }
        free(local);
        return status;
    }
    const sulfur_gltf_configuration effective = effective_config(config);
    const asset_deadline deadline = asset_deadline_start(effective.limits.max_duration_ms,
        effective.cancelled, effective.cancel_user);
    asset_load_scope scope = {.deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    sulfur_asset_resource resource;
    sulfur_asset_location identity;
    sulfur_status status = asset_load_location(path, effective.limits.max_source_bytes, &deadline, &resource, &identity);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = load(resource.data, resource.size, identity.effective, false, config, diagnostic, document);
    } else if (diagnostic != NULL) {
        *diagnostic = (sulfur_gltf_diagnostic){.kind = SULFUR_GLTF_DIAGNOSTIC_RESOURCE,
            .asset.status = status, .asset.kind = status == SULFUR_STATUS_INVALID_RANGE ?
                SULFUR_ASSET_RESOURCE_LIMIT : SULFUR_ASSET_TRANSFER_FAILED};
        snprintf(diagnostic->asset.source, sizeof(diagnostic->asset.source), "%s", path);
        snprintf(diagnostic->asset.effective, sizeof(diagnostic->asset.effective), "%s", identity.failure_url);
        snprintf(diagnostic->asset.reason, sizeof(diagnostic->asset.reason), "%s", identity.failure_reason);
    }
    sulfur_asset_resource_release(&resource);
    asset_scope_end(&scope, owner);
    return status;
}

sulfur_status sulfur_gltf_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_gltf_configuration *config, sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_document **document)
{
    asset_load_scope scope = {0};
    const bool owner = asset_scope_begin(&scope);
    const sulfur_status status = load(data, size, source, false, config, diagnostic, document);
    asset_scope_end(&scope, owner);
    return status;
}

void sulfur_gltf_document_destroy(sulfur_gltf_document *document)
{
    if (document != NULL) {
        if (document->buffers != NULL) {
            for (size_t i = 0; i < document->parsed->buffers_count; ++i) {
                sulfur_asset_resource_release(&document->buffers[i].resource);
                free(document->buffers[i].local_location);
            }
        }
        gltf_release_images(document->images);
        free(document->buffers);
        for (size_t i = 0; document->decoded_accessors != NULL && i < document->parsed->accessors_count; ++i) {
            free(document->decoded_accessors[i].data);
        }
        free(document->decoded_accessors);
        if (document->parsed != NULL) {
            for (size_t i = 0; i < document->parsed->meshes_count; ++i) {
                for (size_t j = 0; j < document->parsed->meshes[i].primitives_count; ++j) {
                    free(document->parsed->meshes[i].primitives[j].draco_mesh_compression.decoded_indices);
                }
            }
            for (size_t i = 0; i < document->parsed->buffer_views_count; ++i) {
                free(document->parsed->buffer_views[i].data);
                document->parsed->buffer_views[i].data = NULL;
            }
        }
        cgltf_free(document->parsed);
        while (document->parser_allocations != NULL) {
            parser_free(document, document->parser_allocations + 1);
        }
        sulfur_asset_resource_release(&document->source_bytes);
        free(document);
    }
}

sulfur_status gltf_identify_json(const void *bytes, size_t size)
{
    if (bytes == NULL || size > INT_MAX || !gltf_json_valid(bytes, size, NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_gltf_configuration config;
    sulfur_gltf_configuration_default(&config);
    sulfur_gltf_document document = {.budget = {.limits = config.limits}, .parsing = true};
    const cgltf_result result = parse_json(&document, bytes, size);
    const bool identified = result == cgltf_result_legacy_gltf || (result == cgltf_result_success &&
        document.parsed->asset.version != NULL);
    cgltf_free(document.parsed);
    while (document.parser_allocations != NULL) {
        parser_free(&document, document.parser_allocations + 1);
    }
    return identified ? SULFUR_STATUS_SUCCESS : result == cgltf_result_out_of_memory ?
        SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_UNSUPPORTED;
}
