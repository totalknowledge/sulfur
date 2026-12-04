#define _POSIX_C_SOURCE 200809L
#include "../asset_io_internal.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    const bool embedded = reference != NULL && strncmp(reference, "data:", 5) == 0;
    if (embedded) {
        char media[64];
        status = sulfur_asset_data_uri_decode(reference, limit, media, resource);
    } else if (relative != NULL) {
        status = relative(source, reference, limit, user, resource, location);
    } else if (legacy != NULL) {
        status = legacy(reference, limit, user, resource);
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
