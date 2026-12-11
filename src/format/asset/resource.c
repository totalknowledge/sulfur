#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "../asset_io_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void note_resolved_resource(const sulfur_asset_resource *resource, sulfur_status status);

void sulfur_asset_resource_release(sulfur_asset_resource *resource)
{
    if (resource == NULL) {
        return;
    }
    sulfur_asset_resource released = *resource;
    *resource = (sulfur_asset_resource){0};
    if (released.release != NULL) {
        released.release(released.data, released.user);
    }
}

bool asset_charge(size_t *used, size_t amount, size_t limit)
{
    if (*used > limit || amount > limit - *used) {
        return false;
    }
    *used += amount;
    return true;
}

sulfur_status sulfur_asset_transfer_scope_begin(sulfur_asset_transfer_scope *scope, size_t requested_bytes,
    size_t *max_bytes)
{
    if (scope == NULL || max_bytes == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (scope->used.requests >= scope->limit.requests || scope->used.bytes >= scope->limit.bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ++scope->used.requests;
    const size_t remaining = scope->limit.bytes-scope->used.bytes;
    *max_bytes = requested_bytes < remaining ? requested_bytes : remaining;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_asset_transfer_scope_charge(sulfur_asset_transfer_scope *scope, size_t bytes)
{
    return scope != NULL && asset_charge(&scope->used.bytes,bytes,scope->limit.bytes);
}

bool sulfur_asset_next_alternative(const char *const *references, size_t count, size_t preferred,
    size_t *attempt, size_t *index)
{
    if (references == NULL || attempt == NULL || index == NULL) return false;
    while (*attempt < count) {
        const size_t order = (*attempt)++;
        const size_t candidate = preferred >= count ? order : order == 0 ? preferred :
            order <= preferred ? order-1 : order;
        if (references[candidate] != NULL && *references[candidate] != '\0') {
            *index = candidate;
            return true;
        }
    }
    return false;
}

bool sulfur_asset_location_matches(const sulfur_asset_location *location, const char *fallback, const char *source)
{
    if (location == NULL || source == NULL) return false;
    const char *resolved = location->resolved;
    const char *effective = location->effective;
    if (effective == NULL && resolved == NULL) return fallback != NULL && strcmp(fallback,source) == 0;
    return (resolved != NULL && strcmp(resolved,source) == 0) || (effective != NULL && strcmp(effective,source) == 0);
}

bool sulfur_asset_location_in_ancestry(const sulfur_asset_location *location, const char *fallback,
    const char *nul_delimited_sources, size_t source_bytes)
{
    if (nul_delimited_sources == NULL) return false;
    for (size_t i = 0; i < source_bytes;) {
        const char *source = nul_delimited_sources+i;
        const char *end = memchr(source,0,source_bytes-i);
        if (end == NULL) return false;
        if (sulfur_asset_location_matches(location,fallback,source)) return true;
        i += (size_t)(end-source)+1;
    }
    return false;
}

asset_deadline asset_deadline_start(uint32_t duration_ms, bool (*cancelled)(void *), void *user)
{
    asset_deadline deadline = {.duration_ms = duration_ms, .cancelled = cancelled, .user = user};
    deadline.running = duration_ms != 0 && clock_gettime(CLOCK_MONOTONIC, &deadline.start) == 0;
    return deadline;
}

sulfur_asset_failure asset_deadline_check(const asset_deadline *deadline)
{
    if (deadline == NULL) {
        return SULFUR_ASSET_FAILURE_NONE;
    }
    if (deadline->cancelled != NULL && deadline->cancelled(deadline->user)) {
        return SULFUR_ASSET_CANCELLED;
    }
    struct timespec now;
    if (deadline->running && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        const time_t seconds = now.tv_sec - deadline->start.tv_sec;
        const time_t limit = deadline->duration_ms / 1000U;
        const int64_t nanos = (int64_t)(seconds - limit) * 1000000000 +
            now.tv_nsec - deadline->start.tv_nsec;
        if (seconds > limit + 1 || (seconds >= limit &&
            nanos >= (int64_t)(deadline->duration_ms % 1000U) * 1000000)) {
            return SULFUR_ASSET_TIMEOUT;
        }
    }
    return SULFUR_ASSET_FAILURE_NONE;
}

sulfur_status asset_diagnostic(sulfur_asset_diagnostic *diagnostic, sulfur_asset_failure kind,
    sulfur_status status, const char *reason)
{
    if (diagnostic != NULL) {
        diagnostic->kind = kind;
        diagnostic->status = status;
        snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s", reason);
    }
    return status;
}

static bool valid_location(const char *location)
{
    if (location == NULL) {
        return true;
    }
    if (*location == '\0') {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)location; *p != 0; ++p) {
        if (*p < 32U || *p == 127U) {
            return false;
        }
    }
    return true;
}

sulfur_status asset_resolve(const char *source, const char *reference, size_t limit, bool allow_empty,
    sulfur_asset_resolve_relative_fn relative, sulfur_asset_resolve_fn legacy, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location, sulfur_asset_diagnostic *diagnostic)
{
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_asset_diagnostic){0};
        snprintf(diagnostic->source, sizeof(diagnostic->source), "%s", source != NULL ? source : "");
        snprintf(diagnostic->reference, sizeof(diagnostic->reference), "%s", reference);
    }
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    const bool embedded = reference != NULL && strncasecmp(reference, "data:", 5) == 0;
    if (embedded) {
        char media[64];
        status = sulfur_asset_data_uri_decode(reference, limit, media, resource);
    } else if (relative != NULL) {
        status = relative(source, reference, limit, user, resource, location);
    } else if (legacy != NULL) {
        status = legacy(reference, limit, user, resource);
    } else if (asset_location_is_remote(source) || asset_location_available(reference)) {
        status = asset_resolve_location(source, reference, limit, NULL, resource, location);
    }
    location->failure_url[sizeof(location->failure_url) - 1] = '\0';
    location->failure_reason[sizeof(location->failure_reason) - 1] = '\0';
    sulfur_asset_failure kind = SULFUR_ASSET_FAILURE_NONE;
    const char *reason = location->failure_reason[0] ? location->failure_reason : "Resource resolver failed";
    if (status == SULFUR_STATUS_SUCCESS) {
        if (resource->size > limit) {
            kind = SULFUR_ASSET_RESOURCE_LIMIT;
            reason = "Resource exceeded the resolver byte limit";
        } else if ((!allow_empty && resource->size == 0) ||
            (resource->size != 0 && resource->data == NULL) ||
            !valid_location(location->resolved) || !valid_location(location->effective)) {
            kind = SULFUR_ASSET_INVALID_RESPONSE;
            reason = "Resolver returned invalid data or location";
        }
        if (kind != SULFUR_ASSET_FAILURE_NONE) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    } else if (status == SULFUR_STATUS_UNSUPPORTED) {
        kind = SULFUR_ASSET_UNAUTHORIZED;
    } else if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        kind = SULFUR_ASSET_ALLOCATION_FAILED;
    } else if (status == SULFUR_STATUS_INVALID_RANGE) {
        kind = SULFUR_ASSET_RESOURCE_LIMIT;
    } else if (status == SULFUR_STATUS_RESOURCE_BUSY) {
        kind = SULFUR_ASSET_CANCELLED;
    } else if (embedded) {
        kind = SULFUR_ASSET_INVALID_DATA_URI;
        reason = "Invalid embedded data URI";
    } else {
        kind = SULFUR_ASSET_TRANSFER_FAILED;
    }
    if (diagnostic != NULL) {
        if (location->resolved != NULL) {
            snprintf(diagnostic->resolved, sizeof(diagnostic->resolved), "%s", location->resolved);
        }
        const char *effective = location->effective != NULL ? location->effective : location->failure_url;
        snprintf(diagnostic->effective, sizeof(diagnostic->effective), "%s", effective);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_asset_resource_release(resource);
        location->resolved = location->effective = NULL;
        note_resolved_resource(NULL, status);
        return asset_diagnostic(diagnostic, kind, status, reason);
    }
    if (!embedded) {
        note_resolved_resource(resource, status);
    }
    return status;
}

struct sulfur_asset_transfer_budget {
    sulfur_asset_transfer_usage limit;
    atomic_size_t requests, bytes;
};

sulfur_status sulfur_asset_transfer_budget_create(sulfur_asset_transfer_usage limit,
    sulfur_asset_transfer_usage used, sulfur_asset_transfer_budget **budget)
{
    if (budget == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *budget = NULL;
    if (used.requests > limit.requests || used.bytes > limit.bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_asset_transfer_budget *created = malloc(sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->limit = limit;
    atomic_init(&created->requests, used.requests);
    atomic_init(&created->bytes, used.bytes);
    *budget = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_asset_transfer_budget_destroy(sulfur_asset_transfer_budget *budget)
{
    free(budget);
}

sulfur_asset_transfer_usage sulfur_asset_transfer_remaining(const sulfur_asset_transfer_budget *budget)
{
    if (budget == NULL) {
        return (sulfur_asset_transfer_usage){0};
    }
    const size_t requests = atomic_load_explicit(&budget->requests, memory_order_relaxed);
    const size_t bytes = atomic_load_explicit(&budget->bytes, memory_order_relaxed);
    return (sulfur_asset_transfer_usage){budget->limit.requests - requests, budget->limit.bytes - bytes};
}

static bool charge_transfer(atomic_size_t *used, size_t amount, size_t limit)
{
    size_t current = atomic_load_explicit(used, memory_order_relaxed);
    do {
        if (amount > limit - current) {
            return false;
        }
    } while (!atomic_compare_exchange_weak_explicit(used, &current, current + amount,
        memory_order_relaxed, memory_order_relaxed));
    return true;
}

bool sulfur_asset_transfer_charge_bytes(sulfur_asset_transfer_budget *budget, size_t bytes)
{
    return budget != NULL && charge_transfer(&budget->bytes, bytes, budget->limit.bytes);
}

sulfur_status sulfur_asset_transfer_resolve(sulfur_asset_transfer_budget *budget,
    sulfur_asset_transfer_scope *scope, const sulfur_asset_resolver *resolver, const char *source, const char *reference,
    size_t max_bytes, bool allow_empty, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    if (resource == NULL || location == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    if (budget == NULL || scope == NULL || resolver == NULL || reference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t shared_bytes = sulfur_asset_transfer_remaining(budget).bytes;
    if (shared_bytes == 0) return SULFUR_STATUS_INVALID_RANGE;
    const sulfur_status begun = sulfur_asset_transfer_scope_begin(scope,max_bytes,&max_bytes);
    if (begun != SULFUR_STATUS_SUCCESS) return begun;
    if (!charge_transfer(&budget->requests,1,budget->limit.requests)) {
        --scope->used.requests;
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (max_bytes > shared_bytes) max_bytes = shared_bytes;
    const sulfur_status status = asset_resolve(source, reference, max_bytes, allow_empty,
        resolver->relative, resolver->path, resolver->user, resource, location, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    (void)sulfur_asset_transfer_scope_charge(scope,resource->size);
    if (!sulfur_asset_transfer_charge_bytes(budget, resource->size)) {
        sulfur_asset_resource_release(resource);
        location->resolved = location->effective = NULL;
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef struct asset_provider {
    struct asset_provider *next;
    sulfur_asset_resolve_relative_fn load;
    void *user;
    size_t active;
    uint64_t generation;
    char scheme[];
} asset_provider;

typedef struct asset_record {
    atomic_size_t references;
    sulfur_asset_resource resource;
    asset_provider *provider;
    char *resolved, *effective, *cache_key;
    struct stat local;
    unsigned missing_status;
    bool prevent_reuse;
} asset_record;

struct asset_derived_value {
    void *object;
    void (*release)(void *object);
    size_t bytes;
    struct asset_record **inputs;
    size_t input_count;
};

struct asset_resource_reads {
    struct asset_resource_reads *previous;
    asset_record **records;
    size_t count, capacity;
    bool complete;
};

struct sulfur_asset_cache {
    atomic_size_t references;
    pthread_mutex_t mutex;
    sulfur_cache *store;
    uint32_t class_id, derived_class_id;
    size_t budget;
    uint64_t generation;
    asset_record *candidate;
    sulfur_cache_entry *alias;
    const struct asset_derived_value *derived;
    sulfur_cache_entry *source;
};

static pthread_mutex_t provider_mutex = PTHREAD_MUTEX_INITIALIZER;
static asset_provider *providers;
static uint64_t provider_generation;
static thread_local asset_load_scope *load_scope;
static thread_local sulfur_asset_cache *shared_cache;
static thread_local const sulfur_asset_resource *document_source;
static thread_local struct asset_resource_reads *resource_reads;

const sulfur_asset_resource *asset_cache_set_document_source(const sulfur_asset_resource *resource)
{
    const sulfur_asset_resource *previous = document_source;
    document_source = resource;
    return previous;
}

const sulfur_asset_resource *asset_cache_document_source(const void *data, size_t size)
{
    return shared_cache != NULL && document_source != NULL && document_source->data == data &&
        document_source->size == size ? document_source : NULL;
}

static size_t scheme_length(const char *location)
{
    if (location == NULL || !isalpha((unsigned char)*location)) {
        return 0;
    }
    return strspn(location, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+.-");
}

bool asset_location_is_uri(const char *location)
{
    const size_t length = scheme_length(location);
    return length != 0 && location[length] == ':';
}

bool asset_location_is_remote(const char *location)
{
    return asset_location_is_uri(location) && strncasecmp(location, "file:", 5) != 0 &&
        strncasecmp(location, "data:", 5) != 0;
}

static asset_provider *find_provider(const char *scheme, size_t length)
{
    for (asset_provider *entry = providers; entry != NULL; entry = entry->next) {
        if (strlen(entry->scheme) == length && strncasecmp(entry->scheme, scheme, length) == 0) {
            return entry;
        }
    }
    return NULL;
}

bool asset_location_available(const char *location)
{
    const size_t length = scheme_length(location);
    if (length == 0 || location[length] != ':') {
        return false;
    }
    if (load_scope != NULL && load_scope->network_references &&
        (strncasecmp(location, "http:", 5) == 0 || strncasecmp(location, "https:", 6) == 0)) {
        return true;
    }
    pthread_mutex_lock(&provider_mutex);
    const bool found = find_provider(location, length) != NULL;
    pthread_mutex_unlock(&provider_mutex);
    return found;
}

static bool builtin_scheme(const char *scheme)
{
    return strcasecmp(scheme, "file") == 0 || strcasecmp(scheme, "data") == 0 ||
        strcasecmp(scheme, "http") == 0 || strcasecmp(scheme, "https") == 0;
}

sulfur_status sulfur_asset_provider_register(const char *scheme, sulfur_asset_resolve_relative_fn load, void *user)
{
    const size_t length = scheme_length(scheme);
    if (length == 0 || scheme[length] != '\0' || builtin_scheme(scheme) || load == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (length > SIZE_MAX - sizeof(asset_provider) - 1U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    asset_provider *provider = malloc(sizeof(*provider) + length + 1U);
    if (provider == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *provider = (asset_provider){.load = load, .user = user};
    memcpy(provider->scheme, scheme, length + 1U);
    pthread_mutex_lock(&provider_mutex);
    if (find_provider(scheme, length) != NULL) {
        pthread_mutex_unlock(&provider_mutex);
        free(provider);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (provider_generation == UINT64_MAX) {
        pthread_mutex_unlock(&provider_mutex);
        free(provider);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    provider->generation = ++provider_generation;
    provider->next = providers;
    providers = provider;
    pthread_mutex_unlock(&provider_mutex);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_asset_provider_unregister(const char *scheme)
{
    if (scheme == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pthread_mutex_lock(&provider_mutex);
    asset_provider **link = &providers;
    while (*link != NULL && strcasecmp((*link)->scheme, scheme) != 0) {
        link = &(*link)->next;
    }
    asset_provider *provider = *link;
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (provider != NULL) {
        status = SULFUR_STATUS_RESOURCE_BUSY;
        if (provider->active == 0) {
            *link = provider->next;
            free(provider);
            status = SULFUR_STATUS_SUCCESS;
        }
    }
    pthread_mutex_unlock(&provider_mutex);
    return status;
}

static void release_record(const void *data, void *user)
{
    (void)data;
    asset_record *record = user;
    if (atomic_fetch_sub_explicit(&record->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    sulfur_asset_resource_release(&record->resource);
    if (record->provider != NULL) {
        pthread_mutex_lock(&provider_mutex);
        --record->provider->active;
        pthread_mutex_unlock(&provider_mutex);
    }
    free(record->resolved);
    free(record->effective);
    free(record->cache_key);
    free(record);
}

static asset_record *resource_record(const sulfur_asset_resource *resource)
{
    if (resource == NULL || resource->release != release_record) {
        return NULL;
    }
    asset_record *record = resource->user;
    while (record->resource.release == release_record) {
        record = record->resource.user;
    }
    return record->resource.data == resource->data && record->resource.size == resource->size ? record : NULL;
}

static void note_record(asset_record *record)
{
    for (struct asset_resource_reads *reads = resource_reads; reads != NULL; reads = reads->previous) {
        if (!reads->complete) {
            continue;
        }
        if (record == NULL || record->cache_key == NULL) {
            reads->complete = false;
            continue;
        }
        size_t i = 0;
        while (i < reads->count && reads->records[i] != record) {
            ++i;
        }
        if (i != reads->count) {
            continue;
        }
        if (reads->count == reads->capacity) {
            if (reads->capacity > SIZE_MAX / sizeof(*reads->records) / 2U) {
                reads->complete = false;
                continue;
            }
            const size_t capacity = reads->capacity != 0 ? reads->capacity * 2U : 8U;
            asset_record **records = realloc(reads->records, capacity * sizeof(*records));
            if (records == NULL) {
                reads->complete = false;
                continue;
            }
            reads->records = records;
            reads->capacity = capacity;
        }
        atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
        reads->records[reads->count++] = record;
    }
}

void asset_cache_note_resource(const sulfur_asset_resource *resource)
{
    if (resource_reads != NULL) {
        note_record(resource_record(resource));
    }
}

static void note_resolved_resource(const sulfur_asset_resource *resource, sulfur_status status)
{
    asset_cache_note_resource(status == SULFUR_STATUS_SUCCESS ? resource : NULL);
}

static sulfur_cache_entry *find_shared_source(sulfur_asset_cache *cache, const asset_record *record);

static bool image_filename(const char *name)
{
    const char *end = strpbrk(name, "?#");
    const size_t length = end != NULL ? (size_t)(end - name) : strlen(name);
    const char *dot = NULL;
    for (size_t i = 0; i < length; ++i) {
        if (name[i] == '.') {
            dot = name + i;
        }
    }
    if (dot == NULL) {
        return false;
    }
    const size_t extension = length - (size_t)(dot - name);
    return (extension == 4 && (strncasecmp(dot, ".jpg", 4) == 0 || strncasecmp(dot, ".png", 4) == 0 ||
            strncasecmp(dot, ".gif", 4) == 0)) ||
        (extension == 5 && (strncasecmp(dot, ".jpeg", 5) == 0 || strncasecmp(dot, ".webp", 5) == 0));
}

/* Archive textures often lowercase the first letter and an internal "Fish" boundary. */
static bool image_case_candidate(const char *url, char *out, size_t capacity)
{
    const char *query = strpbrk(url, "?#");
    const size_t path_length = query != NULL ? (size_t)(query - url) : strlen(url);
    size_t name_at = 0;
    for (size_t i = 0; i < path_length; ++i) {
        if (url[i] == '/') {
            name_at = i + 1;
        }
    }
    if (name_at >= path_length || !image_filename(url + name_at) || path_length >= capacity) {
        return false;
    }
    memcpy(out, url, path_length);
    out[path_length] = '\0';
    char *name = out + name_at;
    if (islower((unsigned char)name[0])) {
        name[0] = (char)toupper((unsigned char)name[0]);
    }
    static const char fish[] = "Fish";
    for (char *cursor = name; *cursor != '\0'; ) {
        if (strncasecmp(cursor, fish, sizeof(fish) - 1) != 0) {
            ++cursor;
            continue;
        }
        if (memcmp(cursor, fish, sizeof(fish) - 1) != 0) {
            memcpy(cursor, fish, sizeof(fish) - 1);
        }
        cursor += sizeof(fish) - 1;
    }
    if (query != NULL) {
        const size_t rest = strlen(query);
        if (path_length + rest >= capacity) {
            return false;
        }
        memcpy(out + path_length, query, rest + 1);
    }
    return strcmp(out, url) != 0;
}

static sulfur_status read_http(const char *url, size_t limit, const asset_deadline *deadline,
    const sulfur_http_config *requested, asset_record *record, sulfur_asset_location *failure)
{
    if (limit == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_http_config config;
    sulfur_http_config_default(&config);
    if (requested != NULL) {
        config = *requested;
    }
    if (requested == NULL || config.max_response_bytes == 0 || config.max_response_bytes > limit) {
        config.max_response_bytes = limit;
    }
    sulfur_http_request *request = NULL;
    sulfur_status status = sulfur_http_get(url, &config, &request);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_http_response response = {0};
    do {
        status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_http_cancel(request);
            break;
        }
        status = sulfur_http_poll(request, &response);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            nanosleep(&(const struct timespec){.tv_nsec = 10000000}, NULL);
        }
    } while (status == SULFUR_STATUS_RESOURCE_BUSY);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (response.result == SULFUR_HTTP_COMPLETE && response.status_code == 200) {
            const sulfur_http_header *headers;
            size_t count;
            if (sulfur_http_response_headers(request, &headers, &count) == SULFUR_STATUS_SUCCESS) {
                for (size_t i = 0; i < count; ++i) {
                    if (strcasecmp(headers[i].name, "Cache-Control") == 0) {
                        const char *directive = headers[i].value;
                        while (*directive != '\0') {
                            directive += strspn(directive, ", \t");
                            const size_t size = strcspn(directive, ",= \t");
                            if (size == 8U && (strncasecmp(directive, "no-cache", size) == 0 ||
                                strncasecmp(directive, "no-store", size) == 0)) {
                                record->prevent_reuse = true;
                            }
                            directive += strcspn(directive, ",");
                        }
                    } else if (strcasecmp(headers[i].name, "Vary") == 0 && strcmp(headers[i].value, "*") == 0) {
                        record->prevent_reuse = true;
                    }
                }
            }
            record->effective = response.effective_url;
            record->resource = (sulfur_asset_resource){response.body, response.size, asset_release_buffer, NULL};
            response.effective_url = NULL;
            response.body = NULL;
        } else {
            status = response.result == SULFUR_HTTP_RESPONSE_LIMIT ?
                SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_TRANSFER_FAILED;
            snprintf(failure->failure_url, sizeof(failure->failure_url), "%s",
                response.effective_url != NULL ? response.effective_url : url);
            if (response.result == SULFUR_HTTP_COMPLETE) {
                snprintf(failure->failure_reason, sizeof(failure->failure_reason), "HTTP %u", response.status_code);
                if (response.status_code == 404 || response.status_code == 410) {
                    record->missing_status = response.status_code;
                    record->effective = response.effective_url;
                    response.effective_url = NULL;
                }
            } else if (response.result == SULFUR_HTTP_TIMEOUT) {
                snprintf(failure->failure_reason, sizeof(failure->failure_reason), "Request timed out");
            } else {
                snprintf(failure->failure_reason, sizeof(failure->failure_reason), "%.191s", response.diagnostic);
            }
        }
    }
    sulfur_http_request_destroy(request);
    sulfur_http_response_destroy(&response);
    return status;
}

static sulfur_status read_record(asset_record *record, const char *source, size_t limit,
    const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_location *failure)
{
    sulfur_status status = asset_deadline_status(deadline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const char *url = record->resolved;
    if (strncasecmp(url, "http:", 5) == 0 || strncasecmp(url, "https:", 6) == 0) {
        sulfur_status status = read_http(url, limit, deadline, http, record, failure);
        if (status == SULFUR_STATUS_TRANSFER_FAILED &&
            (record->missing_status == 404 || record->missing_status == 410)) {
            char candidate[2048];
            if (image_case_candidate(url, candidate, sizeof(candidate))) {
                asset_record alternate = {0};
                sulfur_asset_location ignored = {0};
                const sulfur_status retried = read_http(candidate, limit, deadline, http, &alternate, &ignored);
                if (retried == SULFUR_STATUS_SUCCESS && alternate.missing_status == 0 &&
                    alternate.resource.data != NULL) {
                    free(record->effective);
                    record->effective = alternate.effective;
                    record->resource = alternate.resource;
                    record->prevent_reuse = alternate.prevent_reuse;
                    record->missing_status = 0;
                    failure->failure_reason[0] = '\0';
                    failure->failure_url[0] = '\0';
                    return SULFUR_STATUS_SUCCESS;
                }
                free(alternate.effective);
                sulfur_asset_resource_release(&alternate.resource);
            }
        }
        return status;
    }
    const size_t length = scheme_length(url);
    pthread_mutex_lock(&provider_mutex);
    record->provider = find_provider(url, length);
    if (record->provider != NULL) {
        ++record->provider->active;
    }
    pthread_mutex_unlock(&provider_mutex);
    if (record->provider == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_asset_location location = {0};
    sulfur_asset_diagnostic diagnostic = {0};
    struct asset_resource_reads *previous_reads = resource_reads;
    resource_reads = NULL;
    status = asset_resolve(source, url, limit, true, record->provider->load, NULL,
        record->provider->user, &record->resource, &location, &diagnostic);
    resource_reads = previous_reads;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(failure->failure_url, sizeof(failure->failure_url), "%s", diagnostic.effective);
        snprintf(failure->failure_reason, sizeof(failure->failure_reason), "%s", diagnostic.reason);
        return status;
    }
    const char *effective = location.effective != NULL ? location.effective : location.resolved;
    if (effective != NULL) {
        if (scheme_length(effective) != length || strncasecmp(effective, url, length) != 0 ||
            effective[length] != ':') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return sulfur_url_resolve(NULL, effective, &record->effective);
    }
    return SULFUR_STATUS_SUCCESS;
}

static asset_record *create_record(const char *location)
{
    asset_record *record = calloc(1, sizeof(*record));
    if (record != NULL) {
        atomic_init(&record->references, 1U);
        record->resolved = strdup(location);
        if (record->resolved == NULL) {
            release_record(NULL, record);
            return NULL;
        }
    }
    return record;
}

static size_t record_cache_bytes(const asset_record *record, const char *key)
{
    const size_t overhead = sizeof(*record) + strlen(key) + 1U + strlen(record->resolved) + 1U +
        (record->effective != NULL ? strlen(record->effective) + 1U : 0U) +
        (record->cache_key != NULL ? strlen(record->cache_key) + 1U : 0U);
    return record->resource.size <= SIZE_MAX - overhead ? record->resource.size + overhead : SIZE_MAX;
}

static sulfur_status cache_record_load(void *user, sulfur_cache *cache, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)cache;
    asset_load_scope *scope = user;
    if (scope->alias != NULL) {
        const sulfur_status status = sulfur_cache_add_dependency(entry, scope->alias);
        if (status == SULFUR_STATUS_SUCCESS) {
            asset_record *record = sulfur_cache_entry_object(scope->alias);
            atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
            *object = record;
            *bytes = strlen(key) + 1U;
        }
        return status;
    }
    asset_record *record = create_record(key);
    if (record == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *object = record;
    const sulfur_status status = read_record(record, scope->source, scope->limit, scope->deadline,
        scope->http, scope->failure);
    *bytes = record_cache_bytes(record, key);
    return record->missing_status != 0 ? SULFUR_STATUS_SUCCESS : status;
}

static sulfur_status cache_record_destroy(void *user, void *object)
{
    (void)user;
    release_record(NULL, object);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status shared_record_load(void *user, sulfur_cache *store, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)store;
    sulfur_asset_cache *cache = user;
    asset_record *record = cache->candidate;
    if (cache->alias != NULL) {
        const sulfur_status status = sulfur_cache_add_dependency(entry, cache->alias);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        record = sulfur_cache_entry_object(cache->alias);
        *bytes = strlen(key) + 1U;
    } else {
        *bytes = record_cache_bytes(record, key);
    }
    atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
    *object = record;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status derived_value_load(void *user, sulfur_cache *store, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)store;
    sulfur_asset_cache *cache = user;
    struct asset_derived_value *value = malloc(sizeof(*value));
    if (value == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_cache_add_dependency(entry, cache->source);
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < cache->derived->input_count; ++i) {
        sulfur_cache_entry *input = find_shared_source(cache, cache->derived->inputs[i]);
        status = input != NULL ? sulfur_cache_add_dependency(entry, input) : SULFUR_STATUS_RESOURCE_BUSY;
        sulfur_cache_release(input);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *value = *cache->derived;
        *object = value;
        const size_t overhead = sizeof(*value) + strlen(key) + 1U + value->input_count * sizeof(*value->inputs);
        *bytes = value->bytes <= SIZE_MAX - overhead ? value->bytes + overhead : SIZE_MAX;
    } else {
        free(value);
    }
    return status;
}

static sulfur_status derived_value_destroy(void *user, void *object)
{
    (void)user;
    struct asset_derived_value *value = object;
    value->release(value->object);
    for (size_t i = 0; i < value->input_count; ++i) {
        release_record(NULL, value->inputs[i]);
    }
    free(value->inputs);
    free(value);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status create_shared_store(sulfur_asset_cache *cache, sulfur_cache **out,
    uint32_t *class_id, uint32_t *derived_class_id)
{
    const sulfur_cache_desc desc = {.budget_bytes = cache->budget};
    sulfur_status status = sulfur_cache_create(&desc, out);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_cache_class cls = {.name = "asset bytes", .load = shared_record_load,
            .destroy = cache_record_destroy, .user = cache};
        status = sulfur_cache_register_class(*out, &cls, class_id);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_cache_class derived = {.name = "derived resources", .load = derived_value_load,
                .destroy = derived_value_destroy, .user = cache};
            status = sulfur_cache_register_class(*out, &derived, derived_class_id);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_cache_destroy(*out);
            *out = NULL;
        }
    }
    return status;
}

sulfur_status sulfur_asset_cache_create(size_t budget_bytes, sulfur_asset_cache **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_asset_cache *cache = calloc(1, sizeof(*cache));
    if (cache == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (pthread_mutex_init(&cache->mutex, NULL) != 0) {
        free(cache);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    atomic_init(&cache->references, 1U);
    cache->budget = budget_bytes != 0 ? budget_bytes : 64U << 20;
    const sulfur_status status = create_shared_store(cache, &cache->store, &cache->class_id, &cache->derived_class_id);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = cache;
    } else {
        pthread_mutex_destroy(&cache->mutex);
        free(cache);
    }
    return status;
}

sulfur_asset_cache *asset_cache_capture(void)
{
    if (shared_cache != NULL) {
        atomic_fetch_add_explicit(&shared_cache->references, 1U, memory_order_relaxed);
    }
    return shared_cache;
}

bool asset_cache_active(void)
{
    return shared_cache != NULL;
}

bool asset_scope_allows_network(void)
{
    return load_scope != NULL && load_scope->network_references;
}

sulfur_status sulfur_asset_cache_run(sulfur_asset_cache *cache, sulfur_asset_cache_operation_fn operation, void *user)
{
    if (cache == NULL || operation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_asset_cache *previous = shared_cache;
    shared_cache = cache;
    asset_cache_capture();
    const sulfur_status status = operation(user);
    shared_cache = previous;
    sulfur_asset_cache_destroy(cache);
    return status;
}

sulfur_status sulfur_asset_cache_clear(sulfur_asset_cache *cache)
{
    if (cache == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_cache *replacement;
    uint32_t class_id, derived_class_id;
    sulfur_status status = create_shared_store(cache, &replacement, &class_id, &derived_class_id);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    pthread_mutex_lock(&cache->mutex);
    if (cache->generation != UINT64_MAX) {
        sulfur_cache *previous = cache->store;
        cache->store = replacement;
        cache->class_id = class_id;
        cache->derived_class_id = derived_class_id;
        ++cache->generation;
        replacement = previous;
    } else {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    pthread_mutex_unlock(&cache->mutex);
    (void)sulfur_cache_destroy(replacement);
    return status;
}

void sulfur_asset_cache_destroy(sulfur_asset_cache *cache)
{
    if (cache == NULL || atomic_fetch_sub_explicit(&cache->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    (void)sulfur_cache_destroy(cache->store);
    pthread_mutex_destroy(&cache->mutex);
    free(cache);
}

bool asset_scope_begin(asset_load_scope *scope)
{
    if (load_scope != NULL) {
        scope->previous_root = load_scope->root;
        scope->previous_deadline = load_scope->deadline;
        if (load_scope->root == NULL && scope->root != NULL) {
            load_scope->root = scope->root;
        }
        if (scope->deadline != NULL) {
            load_scope->deadline = scope->deadline;
        }
        return false;
    }
    load_scope = scope;
    return true;
}

void asset_scope_end(asset_load_scope *scope, bool owner)
{
    if (owner) {
        load_scope = NULL;
        if (scope->cache != NULL) {
            (void)sulfur_cache_destroy(scope->cache);
        }
    } else {
        load_scope->root = scope->previous_root;
        load_scope->deadline = scope->previous_deadline;
    }
}

static sulfur_status read_uncached_record(const char *key, const char *source, size_t limit,
    const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_location *location, asset_record **result)
{
    asset_record *record = create_record(key);
    if (record == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = read_record(record, source, limit, deadline, http, location);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = record;
    } else {
        release_record(NULL, record);
    }
    return status;
}

static char *shared_record_key(uint64_t provider, const char *source, const char *url, const sulfur_http_config *http)
{
    if (provider == 0) {
        if (http == NULL) {
            return strdup(url);
        }
        size_t size = strlen(url) + 100U;
        for (size_t i = 0; i < http->allowed_host_count; ++i) {
            const char *host = http->allowed_hosts[i];
            if (host == NULL || strlen(host) > SIZE_MAX - size - 24U) {
                return NULL;
            }
            size += strlen(host) + 24U;
        }
        char *key = malloc(size);
        if (key == NULL) {
            return NULL;
        }
        size_t offset = (size_t)snprintf(key, size, "%s\n%" PRIu32 ":%" PRIu32 ":%u:%d:", url,
            http->connect_timeout_ms, http->transfer_timeout_ms, http->max_redirects, http->require_https);
        for (size_t i = 0; i < http->allowed_host_count; ++i) {
            const char *host = http->allowed_hosts[i];
            offset += (size_t)snprintf(key + offset, size - offset, "%zu:%s", strlen(host), host);
        }
        return key;
    }
    const char *base = source != NULL ? source : "";
    const int length = snprintf(NULL, 0, "%" PRIu64 ":%d:%zu:%s%s", provider, source != NULL,
        strlen(base), base, url);
    if (length < 0) {
        return NULL;
    }
    char *key = malloc((size_t)length + 1U);
    if (key != NULL) {
        snprintf(key, (size_t)length + 1U, "%" PRIu64 ":%d:%zu:%s%s", provider, source != NULL,
            strlen(base), base, url);
    }
    return key;
}

static bool shared_record_provider(const char *url, uint64_t *id)
{
    *id = 0;
    if (strncasecmp(url, "http:", 5) == 0 || strncasecmp(url, "https:", 6) == 0) {
        return true;
    }
    pthread_mutex_lock(&provider_mutex);
    const asset_provider *provider = find_provider(url, scheme_length(url));
    if (provider != NULL) {
        *id = provider->generation;
    }
    pthread_mutex_unlock(&provider_mutex);
    return *id != 0;
}

static asset_record *copy_provider_record(const asset_record *record)
{
    asset_record *copy = create_record(record->resolved);
    if (copy == NULL) {
        return NULL;
    }
    if (record->effective != NULL && (copy->effective = strdup(record->effective)) == NULL) {
        release_record(NULL, copy);
        return NULL;
    }
    void *data = malloc(record->resource.size != 0 ? record->resource.size : 1U);
    if (data == NULL) {
        release_record(NULL, copy);
        return NULL;
    }
    if (record->resource.size != 0) {
        memcpy(data, record->resource.data, record->resource.size);
    }
    copy->resource = (sulfur_asset_resource){data, record->resource.size, asset_release_buffer, NULL};
    return copy;
}

static asset_record *get_shared_record(sulfur_asset_cache *cache, const char *key)
{
    sulfur_cache_entry *entry;
    if (sulfur_cache_lookup(cache->store, cache->class_id, key, &entry) != SULFUR_STATUS_SUCCESS || entry == NULL) {
        return NULL;
    }
    asset_record *record = sulfur_cache_entry_object(entry);
    atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
    sulfur_cache_release(entry);
    return record;
}

static char *local_record_key(const char *path)
{
    char *canonical = realpath(path, NULL);
    if (canonical == NULL) {
        return NULL;
    }
    const size_t size = strlen(canonical) + sizeof("file:");
    char *key = malloc(size);
    if (key != NULL) {
        snprintf(key, size, "file:%s", canonical);
    }
    free(canonical);
    return key;
}

static bool match_http_record(const char *key, const void *object, void *user)
{
    const char *url = user;
    const size_t length = strlen(url);
    const asset_record *record = object;
    const bool http_key = strncasecmp(key, "http:", 5) == 0 || strncasecmp(key, "https:", 6) == 0;
    return http_key && ((strncmp(key, url, length) == 0 && (key[length] == '\0' || key[length] == '\n')) ||
        strcmp(record->resolved, url) == 0 || (record->effective != NULL && strcmp(record->effective, url) == 0));
}

sulfur_status sulfur_asset_cache_invalidate(sulfur_asset_cache *cache, const char *source, const char *reference)
{
    if (cache == NULL || reference == NULL || *reference == '\0' || !valid_location(reference)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strncasecmp(reference, "data:", 5) == 0) {
        pthread_mutex_lock(&cache->mutex);
        const sulfur_status status = cache->generation != UINT64_MAX ?
            sulfur_cache_invalidate(cache->store, cache->class_id, reference) : SULFUR_STATUS_INVALID_RANGE;
        if (status == SULFUR_STATUS_SUCCESS) {
            ++cache->generation;
        }
        pthread_mutex_unlock(&cache->mutex);
        return status;
    }
    char *key = NULL;
    uint64_t provider = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool local = !asset_location_is_remote(source) && !asset_location_is_remote(reference);
    if (local) {
        char *path = NULL;
        if (asset_location_is_uri(reference)) {
            status = asset_file_uri_path(reference, &path);
        } else if (source != NULL && *reference != '/') {
            char *dir = asset_parent_directory(source);
            if (dir == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            const size_t size = strlen(dir) + strlen(reference) + 2U;
            path = malloc(size);
            if (path != NULL) {
                snprintf(path, size, "%s/%s", dir, reference);
            } else {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
            free(dir);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            errno = 0;
            key = local_record_key(path != NULL ? path : reference);
            if (key == NULL) {
                status = errno == ENOENT || errno == ENOTDIR ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        free(path);
        if (key == NULL) {
            return status;
        }
    } else {
        char *url;
        status = sulfur_url_resolve(asset_location_is_remote(source) ? source : NULL, reference, &url);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!shared_record_provider(url, &provider)) {
            free(url);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        key = shared_record_key(provider, source, url, NULL);
        free(url);
    }
    if (key == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    pthread_mutex_lock(&cache->mutex);
    asset_record *record = get_shared_record(cache, key);
    char *effective = record != NULL && !local ?
        shared_record_key(provider, source, record->effective != NULL ? record->effective : record->resolved, NULL) : NULL;
    if (record != NULL && !local && effective == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else if (cache->generation == UINT64_MAX) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else {
        ++cache->generation;
        if (!local && provider == 0) {
            status = sulfur_cache_invalidate_matching(cache->store, cache->class_id, match_http_record, key, true);
            if (status == SULFUR_STATUS_SUCCESS && effective != NULL && strcmp(key, effective) != 0) {
                status = sulfur_cache_invalidate_matching(cache->store, cache->class_id, match_http_record,
                    effective, true);
            }
        } else {
            status = sulfur_cache_invalidate(cache->store, cache->class_id, effective != NULL ? effective : key);
            if (status == SULFUR_STATUS_SUCCESS && effective != NULL) {
                status = sulfur_cache_invalidate(cache->store, cache->class_id, key);
            }
        }
    }
    pthread_mutex_unlock(&cache->mutex);
    if (record != NULL) {
        release_record(NULL, record);
    }
    free(effective);
    free(key);
    return status;
}

static asset_record *publish_shared_record(sulfur_asset_cache *cache, const char *key,
    const char *effective, asset_record *candidate)
{
    asset_record *record = get_shared_record(cache, key);
    if (record != NULL) {
        return record;
    }
    sulfur_cache_entry *entry = NULL;
    cache->candidate = candidate;
    if (sulfur_cache_acquire(cache->store, cache->class_id, effective != NULL ? effective : key, &entry) ==
        SULFUR_STATUS_SUCCESS) {
        if (effective != NULL) {
            cache->alias = entry;
            sulfur_cache_entry *alias;
            if (sulfur_cache_acquire(cache->store, cache->class_id, key, &alias) == SULFUR_STATUS_SUCCESS) {
                sulfur_cache_release(alias);
            }
            cache->alias = NULL;
        }
        record = sulfur_cache_entry_object(entry);
        atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
        sulfur_cache_release(entry);
    }
    cache->candidate = NULL;
    return record;
}

static bool same_file_version(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
        a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

sulfur_status asset_file_resource_cached(int fd, const char *path, size_t limit, bool allow_empty,
    const asset_deadline *deadline, sulfur_asset_resource *resource, sulfur_asset_diagnostic *diagnostic)
{
    sulfur_asset_cache *cache = shared_cache;
    struct stat metadata;
    char descriptor_path[48];
    const char *identity = path;
    if (cache != NULL && identity == NULL && fd >= 0) {
        snprintf(descriptor_path, sizeof(descriptor_path), "/proc/self/fd/%d", fd);
        identity = descriptor_path;
    }
    char *key = cache != NULL && identity != NULL && fd >= 0 && fstat(fd, &metadata) == 0 &&
        S_ISREG(metadata.st_mode) && metadata.st_size >= 0 && (uintmax_t)metadata.st_size <= limit &&
        (allow_empty || metadata.st_size != 0) ? local_record_key(identity) : NULL;
    if (key == NULL) {
        const sulfur_status status = asset_file_resource(fd, limit, allow_empty, deadline, resource, diagnostic);
        note_resolved_resource(resource, status);
        return status;
    }
    pthread_mutex_lock(&cache->mutex);
    const uint64_t generation = cache->generation;
    asset_record *record = get_shared_record(cache, key);
    if (record != NULL && !same_file_version(&record->local, &metadata)) {
        (void)sulfur_cache_invalidate(cache->store, cache->class_id, key);
        release_record(NULL, record);
        record = NULL;
    }
    pthread_mutex_unlock(&cache->mutex);
    if (record != NULL && asset_deadline_status(deadline) == SULFUR_STATUS_SUCCESS) {
        close(fd);
        *resource = (sulfur_asset_resource){record->resource.data, record->resource.size, release_record, record};
        asset_cache_note_resource(resource);
        free(key);
        return SULFUR_STATUS_SUCCESS;
    }
    if (record != NULL) {
        release_record(NULL, record);
    }
    sulfur_status status = asset_file_resource(fd, limit, allow_empty, deadline, resource, diagnostic);
    struct stat current;
    if (status == SULFUR_STATUS_SUCCESS && stat(key + sizeof("file:") - 1U, &current) == 0) {
        if (same_file_version(&metadata, &current) &&
            (uintmax_t)metadata.st_size == resource->size) {
            asset_record *candidate = create_record(key + sizeof("file:") - 1U);
            if (candidate != NULL) {
                candidate->cache_key = strdup(key);
                if (candidate->cache_key != NULL) {
                    candidate->local = metadata;
                    candidate->resource = *resource;
                    pthread_mutex_lock(&cache->mutex);
                    record = generation == cache->generation && record_cache_bytes(candidate, key) <= cache->budget ?
                        publish_shared_record(cache, key, NULL, candidate) : NULL;
                    pthread_mutex_unlock(&cache->mutex);
                    if (record == NULL) {
                        candidate->resource = (sulfur_asset_resource){0};
                    } else {
                        *resource = (sulfur_asset_resource){record->resource.data, record->resource.size,
                            release_record, record};
                    }
                }
                release_record(NULL, candidate);
            }
        }
    }
    free(key);
    note_resolved_resource(resource, status);
    return status;
}

static sulfur_cache_entry *find_shared_source(sulfur_asset_cache *cache, const asset_record *record)
{
    sulfur_cache_entry *entry;
    if (sulfur_cache_lookup(cache->store, cache->class_id, record->cache_key, &entry) != SULFUR_STATUS_SUCCESS ||
        entry == NULL) {
        return NULL;
    }
    if (sulfur_cache_entry_object(entry) != record) {
        sulfur_cache_release(entry);
        return NULL;
    }
    return entry;
}

static bool record_is_current(const asset_record *record)
{
    const char *key = record->cache_key;
    if (strncasecmp(key, "data:", 5) == 0) {
        return true;
    }
    if (strncmp(key, "file:", sizeof("file:") - 1U) == 0) {
        struct stat current;
        return stat(key + sizeof("file:") - 1U, &current) == 0 && same_file_version(&record->local, &current);
    }
    uint64_t provider;
    if (!shared_record_provider(record->resolved, &provider)) {
        return false;
    }
    return provider == 0 || strtoumax(key, NULL, 10) == provider;
}

sulfur_status asset_cache_derive(const sulfur_asset_resource *source, const char *variant,
    const asset_cache_derivation *derivation, void *user, void **object)
{
    size_t bytes;
    sulfur_asset_cache *cache = shared_cache;
    if (cache == NULL) {
        return derivation->create(user, object, &bytes);
    }
    asset_record *record = resource_record(source);
    if (record == NULL || record->cache_key == NULL) {
        return derivation->create(user, object, &bytes);
    }
    note_record(record);
    const size_t variant_length = strlen(variant);
    if (variant_length > SIZE_MAX - 22U) {
        return derivation->create(user, object, &bytes);
    }
    const size_t key_size = variant_length + 22U;
    char key_buffer[256];
    char *key = key_size <= sizeof(key_buffer) ? key_buffer : malloc(key_size);
    if (key == NULL) {
        return derivation->create(user, object, &bytes);
    }
    pthread_mutex_lock(&cache->mutex);
    sulfur_cache_entry *parent = find_shared_source(cache, record);
    const uint64_t version = sulfur_cache_entry_version(parent);
    const bool cacheable = parent != NULL;
    sulfur_cache_entry *entry = NULL;
    if (cacheable) {
        snprintf(key, key_size, "%" PRIu64 ":%s", version, variant);
        (void)sulfur_cache_lookup(cache->store, cache->derived_class_id, key, &entry);
    }
    bool found = entry != NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (found) {
        const struct asset_derived_value *value = sulfur_cache_entry_object(entry);
        for (size_t i = 0; i < value->input_count; ++i) {
            if (!record_is_current(value->inputs[i])) {
                (void)sulfur_cache_invalidate(cache->store, cache->derived_class_id, key);
                found = false;
                break;
            }
        }
        if (found) {
            status = derivation->retain(value->object, object);
            for (size_t i = 0; i < value->input_count; ++i) {
                note_record(value->inputs[i]);
            }
        }
        sulfur_cache_release(entry);
    }
    sulfur_cache_release(parent);
    pthread_mutex_unlock(&cache->mutex);
    if (found) {
        goto done;
    }

    struct asset_resource_reads reads = {.previous = resource_reads, .complete = true};
    if (derivation->track_resources && cacheable) {
        resource_reads = &reads;
    }
    status = derivation->create(user, object, &bytes);
    resource_reads = reads.previous;
    if (status != SULFUR_STATUS_SUCCESS || !cacheable || !reads.complete || bytes == SIZE_MAX || bytes > cache->budget) {
        goto release_inputs;
    }
    pthread_mutex_lock(&cache->mutex);
    parent = find_shared_source(cache, record);
    if (parent != NULL) {
        (void)sulfur_cache_lookup(cache->store, cache->derived_class_id, key, &entry);
        if (entry == NULL) {
            void *reference = NULL;
            if (derivation->retain(*object, &reference) == SULFUR_STATUS_SUCCESS) {
                const struct asset_derived_value value = {.object = reference, .release = derivation->release,
                    .bytes = bytes, .inputs = reads.records, .input_count = reads.count};
                cache->derived = &value;
                cache->source = parent;
                if (sulfur_cache_acquire(cache->store, cache->derived_class_id, key, &entry) != SULFUR_STATUS_SUCCESS) {
                    derivation->release(reference);
                } else {
                    reads.records = NULL;
                    reads.count = 0;
                }
                cache->derived = NULL;
                cache->source = NULL;
            }
        } else if (!derivation->track_resources) {
            const struct asset_derived_value *value = sulfur_cache_entry_object(entry);
            void *reference = NULL;
            if (derivation->retain(value->object, &reference) == SULFUR_STATUS_SUCCESS) {
                derivation->release(*object);
                *object = reference;
            }
        }
        sulfur_cache_release(entry);
        sulfur_cache_release(parent);
    }
    pthread_mutex_unlock(&cache->mutex);
release_inputs:
    for (size_t i = 0; i < reads.count; ++i) {
        release_record(NULL, reads.records[i]);
    }
    free(reads.records);
done:
    if (key != key_buffer) {
        free(key);
    }
    return status;
}

static sulfur_status acquire_shared_record(sulfur_asset_cache *cache, const char *url, const char *source,
    size_t limit, const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_location *location,
    asset_record **result)
{
    uint64_t provider_id;
    if (!shared_record_provider(url, &provider_id)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    char *key = shared_record_key(provider_id, source, url, http);
    if (key == NULL) {
        return read_uncached_record(url, source, limit, deadline, http, location, result);
    }
    pthread_mutex_lock(&cache->mutex);
    const uint64_t generation = cache->generation;
    asset_record *record = get_shared_record(cache, key);
    pthread_mutex_unlock(&cache->mutex);

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (record == NULL) {
        status = read_uncached_record(url, source, limit, deadline, http, location, &record);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = asset_deadline_status(deadline);
        }
        if (status == SULFUR_STATUS_SUCCESS && !record->prevent_reuse && record_cache_bytes(record, key) <= cache->budget) {
            const bool redirected = record->effective != NULL && strcmp(url, record->effective) != 0;
            char *effective = redirected ? shared_record_key(provider_id, source, record->effective, http) : NULL;
            asset_record *copy = provider_id != 0 ? copy_provider_record(record) : NULL;
            asset_record *candidate = provider_id != 0 ? copy : record;
            if (candidate != NULL) {
                candidate->cache_key = strdup(effective != NULL ? effective : key);
            }
            status = asset_deadline_status(deadline);
            if (candidate != NULL && candidate->cache_key != NULL && status == SULFUR_STATUS_SUCCESS) {
                pthread_mutex_lock(&cache->mutex);
                asset_record *published = generation == cache->generation ?
                    publish_shared_record(cache, key, effective, candidate) : NULL;
                pthread_mutex_unlock(&cache->mutex);
                if (published != NULL) {
                    release_record(NULL, record);
                    record = published;
                }
            }
            if (copy != NULL) {
                release_record(NULL, copy);
            }
            free(effective);
        }
    }
    free(key);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = asset_deadline_status(deadline);
        if (status == SULFUR_STATUS_SUCCESS && record->resource.size > limit) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS && strcmp(record->resolved, url) != 0) {
            asset_record *view = create_record(url);
            if (view != NULL) {
                const char *effective = record->effective != NULL ? record->effective : record->resolved;
                view->effective = strdup(effective);
                if (view->effective != NULL) {
                    view->resource = (sulfur_asset_resource){record->resource.data, record->resource.size,
                        release_record, record};
                    record = view;
                } else {
                    release_record(NULL, view);
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                }
            } else {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = record;
    } else if (record != NULL) {
        release_record(NULL, record);
    }
    return status;
}

static sulfur_status acquire_record(const char *key, const char *source, size_t limit,
    const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_location *location, asset_record **result)
{
    asset_load_scope *scope = load_scope;
    if (http != NULL && http->no_cache) {
        return read_uncached_record(key, source, limit, deadline, http, location, result);
    }
    if (shared_cache != NULL) {
        return acquire_shared_record(shared_cache, key, source, limit,
            deadline != NULL || scope == NULL ? deadline : scope->deadline, http, location, result);
    }
    if (scope == NULL || (scope->cache != NULL && scope->cache_http != http)) {
        return read_uncached_record(key, source, limit, deadline, http, location, result);
    }
    if (scope->cache == NULL) {
        scope->cache_http = http;
        const sulfur_cache_desc desc = {.budget_bytes = 64U << 20};
        const sulfur_cache_class cls = {.name = "asset bytes", .load = cache_record_load,
            .destroy = cache_record_destroy, .user = scope};
        sulfur_status status = sulfur_cache_create(&desc, &scope->cache);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_cache_register_class(scope->cache, &cls, &scope->class_id);
            if (status != SULFUR_STATUS_SUCCESS) {
                (void)sulfur_cache_destroy(scope->cache);
                scope->cache = NULL;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const asset_load_scope previous = *scope;
    scope->source = source;
    scope->limit = limit;
    scope->failure = location;
    scope->http = http;
    if (deadline != NULL) {
        scope->deadline = deadline;
    }
    sulfur_cache_entry *entry = NULL;
    sulfur_status status = asset_deadline_status(scope->deadline);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_cache_acquire(scope->cache, scope->class_id, key, &entry);
    }
    scope->source = previous.source;
    scope->limit = previous.limit;
    scope->failure = previous.failure;
    scope->http = previous.http;
    scope->deadline = previous.deadline;
    if (status == SULFUR_STATUS_SUCCESS) {
        asset_record *record = sulfur_cache_entry_object(entry);
        if (record->missing_status != 0) {
            snprintf(location->failure_url, sizeof(location->failure_url), "%s",
                record->effective != NULL ? record->effective : record->resolved);
            snprintf(location->failure_reason, sizeof(location->failure_reason), "HTTP %u", record->missing_status);
            status = SULFUR_STATUS_TRANSFER_FAILED;
        } else if (record->resource.size <= limit) {
            atomic_fetch_add_explicit(&record->references, 1U, memory_order_relaxed);
            *result = record;
        } else {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (record->effective != NULL && strcmp(record->effective, key) != 0) {
            scope->alias = entry;
            sulfur_cache_entry *alias = NULL;
            if (sulfur_cache_acquire(scope->cache, scope->class_id, record->effective, &alias) == SULFUR_STATUS_SUCCESS) {
                sulfur_cache_release(alias);
            }
            scope->alias = NULL;
        }
        sulfur_cache_release(entry);
        (void)sulfur_cache_collect(scope->cache);
    }
    return status;
}

static sulfur_status load_embedded_location(const char *reference, size_t limit, const asset_deadline *deadline,
    sulfur_asset_resource *resource)
{
    char media[64];
    sulfur_asset_cache *cache = shared_cache;
    if (cache == NULL || strlen(reference) >= cache->budget) {
        return sulfur_asset_data_uri_decode(reference, limit, media, resource);
    }
    pthread_mutex_lock(&cache->mutex);
    const uint64_t generation = cache->generation;
    asset_record *record = get_shared_record(cache, reference);
    pthread_mutex_unlock(&cache->mutex);
    if (record == NULL) {
        uint8_t *data;
        size_t size, capacity;
        const sulfur_status status = asset_data_uri_decode_until(reference, limit, media, &data, &size, &capacity,
            deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        *resource = (sulfur_asset_resource){data, size, asset_release_buffer, NULL};
        asset_record *candidate = create_record(reference);
        if (candidate == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        candidate->cache_key = strdup(reference);
        if (candidate->cache_key != NULL) {
            candidate->resource = *resource;
            pthread_mutex_lock(&cache->mutex);
            record = generation == cache->generation && record_cache_bytes(candidate, reference) <= cache->budget ?
                publish_shared_record(cache, reference, NULL, candidate) : NULL;
            pthread_mutex_unlock(&cache->mutex);
            if (record == NULL) {
                candidate->resource = (sulfur_asset_resource){0};
            }
        }
        release_record(NULL, candidate);
        if (record == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_status status = asset_deadline_status(deadline);
    if (status == SULFUR_STATUS_SUCCESS && record->resource.size > limit) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *resource = (sulfur_asset_resource){record->resource.data, record->resource.size, release_record, record};
    } else {
        *resource = (sulfur_asset_resource){0};
        release_record(NULL, record);
    }
    return status;
}

static sulfur_status load_location(const char *source, const char *reference, size_t max_bytes,
    const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_resource *resource,
    sulfur_asset_location *location)
{
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    if (reference == NULL || *reference == '\0' || !valid_location(reference)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status interruption = asset_deadline_status(deadline);
    if (interruption != SULFUR_STATUS_SUCCESS) {
        return interruption;
    }
    if (strncasecmp(reference, "data:", 5) == 0) {
        return load_embedded_location(reference, max_bytes, deadline, resource);
    }
    asset_record *record = NULL;
    sulfur_status status;
    if (http != NULL || asset_location_is_remote(source) || asset_location_is_remote(reference)) {
        if (strncasecmp(reference, "file:", 5) == 0) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        char *url = NULL;
        const char *base = asset_location_is_remote(source) ? source : NULL;
        status = http != NULL ? sulfur_http_resolve_url(base, reference, http, &url) :
            sulfur_url_resolve(base, reference, &url);
        if (http != NULL && http->max_response_bytes != 0 && http->max_response_bytes < max_bytes) {
            max_bytes = http->max_response_bytes;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = acquire_record(url, source, max_bytes, deadline, http, location, &record);
            if (status == SULFUR_STATUS_SUCCESS && http != NULL && record->effective != NULL) {
                char *effective = NULL;
                status = sulfur_http_resolve_url(NULL, record->effective, http, &effective);
                free(effective);
                if (status != SULFUR_STATUS_SUCCESS) {
                    release_record(NULL, record);
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS && location->failure_url[0] == '\0') {
            snprintf(location->failure_url, sizeof(location->failure_url), "%s", url != NULL ? url : reference);
        }
        free(url);
    } else if (source != NULL) {
        asset_budget budget = {.limits.max_retained_bytes = SIZE_MAX};
        if (deadline != NULL) {
            budget.deadline = *deadline;
        }
        const asset_uri_policy policy = {.source = source, .root = load_scope != NULL ? load_scope->root : NULL};
        asset_uri_resource local = {0};
        sulfur_asset_diagnostic diagnostic = {0};
        status = filesystem_resource(&budget, &policy, reference, max_bytes, &local, &diagnostic);
        if (status == SULFUR_STATUS_SUCCESS) {
            record = create_record(local.effective);
            if (record != NULL) {
                record->resource = local.resource;
            } else {
                sulfur_asset_resource_release(&local.resource);
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
            free(local.local_location);
        } else {
            sulfur_asset_resource_release(&local.resource);
            snprintf(location->failure_reason, sizeof(location->failure_reason), "%s", diagnostic.reason);
        }
    } else {
        char *path = NULL;
        if (asset_location_is_uri(reference)) {
            status = asset_file_uri_path(reference, &path);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        record = create_record(path != NULL ? path : reference);
        free(path);
        if (record == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        status = asset_file_resource_cached(open(record->resolved, O_RDONLY | O_CLOEXEC | O_NONBLOCK),
            record->resolved, max_bytes, true, deadline, &record->resource, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_record(NULL, record);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *resource = (sulfur_asset_resource){record->resource.data, record->resource.size, release_record, record};
        location->resolved = record->resolved;
        location->effective = record->effective != NULL ? record->effective : record->resolved;
    }
    note_resolved_resource(resource, status);
    return status;
}

sulfur_status asset_load_location(const char *path, size_t max_bytes, const asset_deadline *deadline,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    return load_location(NULL, path, max_bytes, deadline, NULL, resource, location);
}

sulfur_status asset_resolve_location(const char *source, const char *reference, size_t max_bytes,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    const asset_deadline *deadline = user != NULL ? user : load_scope != NULL ? load_scope->deadline : NULL;
    return load_location(source, reference, max_bytes, deadline, NULL, resource, location);
}

sulfur_status sulfur_asset_resolve(const char *source, const char *reference, size_t max_bytes,
    const sulfur_asset_load_options *options, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    if (resource == NULL || location == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (options == NULL) {
        return asset_resolve_location(source, reference, max_bytes, NULL, resource, location);
    }
    const asset_deadline deadline = asset_deadline_start(options->max_duration_ms, options->cancelled, options->cancel_user);
    return load_location(source, reference, max_bytes, &deadline, options->http, resource, location);
}

sulfur_status sulfur_asset_load(const char *location, size_t max_bytes, sulfur_asset_resource *resource)
{
    if (resource == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_asset_location identity;
    return asset_load_location(location, max_bytes, NULL, resource, &identity);
}
