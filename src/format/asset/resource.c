#define _POSIX_C_SOURCE 200809L
#include "../asset_io_internal.h"

#include <stdio.h>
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
