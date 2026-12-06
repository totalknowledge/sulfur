#define _POSIX_C_SOURCE 200809L
#include "../asset_io_internal.h"

#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
        return asset_diagnostic(diagnostic, kind, status, reason);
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
    char scheme[];
} asset_provider;

typedef struct asset_record {
    atomic_size_t references;
    sulfur_asset_resource resource;
    asset_provider *provider;
    char *resolved, *effective;
    unsigned missing_status;
} asset_record;

static pthread_mutex_t provider_mutex = PTHREAD_MUTEX_INITIALIZER;
static asset_provider *providers;
static thread_local asset_load_scope *load_scope;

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
    free(record);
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
    sulfur_http_request_destroy(request);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (response.result == SULFUR_HTTP_COMPLETE && response.status_code == 200) {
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
        return read_http(url, limit, deadline, http, record, failure);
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
    status = asset_resolve(source, url, limit, true, record->provider->load, NULL,
        record->provider->user, &record->resource, &location, &diagnostic);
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
    const size_t overhead = sizeof(*record) + strlen(key) + 1U +
        (record->effective != NULL ? strlen(record->effective) + 1U : 0U);
    *bytes = record->resource.size <= SIZE_MAX - overhead ? record->resource.size + overhead : SIZE_MAX;
    return record->missing_status != 0 ? SULFUR_STATUS_SUCCESS : status;
}

static sulfur_status cache_record_destroy(void *user, void *object)
{
    (void)user;
    release_record(NULL, object);
    return SULFUR_STATUS_SUCCESS;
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

static sulfur_status acquire_record(const char *key, const char *source, size_t limit,
    const asset_deadline *deadline, const sulfur_http_config *http, sulfur_asset_location *location, asset_record **result)
{
    asset_load_scope *scope = load_scope;
    if (scope == NULL || (scope->cache != NULL && scope->cache_http != http)) {
        asset_record *record = create_record(key);
        if (record == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sulfur_status status = read_record(record, source, limit, deadline, http, location);
        if (status == SULFUR_STATUS_SUCCESS) {
            *result = record;
        } else {
            release_record(NULL, record);
        }
        return status;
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
        char media[64];
        return sulfur_asset_data_uri_decode(reference, max_bytes, media, resource);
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
        status = asset_file_resource(open(record->resolved, O_RDONLY | O_CLOEXEC | O_NONBLOCK), max_bytes, true,
            deadline, &record->resource, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_record(NULL, record);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *resource = (sulfur_asset_resource){record->resource.data, record->resource.size, release_record, record};
        location->resolved = record->resolved;
        location->effective = record->effective != NULL ? record->effective : record->resolved;
    }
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
