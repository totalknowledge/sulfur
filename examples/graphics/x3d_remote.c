#define _POSIX_C_SOURCE 200809L
#include "examples/graphics/x3d_remote.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MAX_DOCUMENT_BYTES = 16 << 20 };

void x3d_remote_http_config(sulfur_http_config *config)
{
    static const char *const hosts[] = {"www.web3d.org", "web3d.org"};
    sulfur_http_config_default(config);
    config->require_https = true;
    config->no_cache = true;
    config->allowed_hosts = hosts;
    config->allowed_host_count = sizeof(hosts) / sizeof(*hosts);
    config->max_response_bytes = MAX_DOCUMENT_BYTES;
    config->connect_timeout_ms = 3000;
    config->transfer_timeout_ms = 7000;
}

static uint64_t remote_time_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static bool remote_load_expired(const x3d_remote_scene *job)
{
    return job->deadline_ms != 0 && remote_time_ms() >= job->deadline_ms;
}

static bool remote_cancelled(void *user)
{
    const x3d_remote_scene *job = user;
    return (job->cancelled != NULL && job->cancelled(job->cancel_user)) || remote_load_expired(job);
}

static sulfur_status fetch_scene_resource(x3d_remote_scene *job, const char *url, size_t limit,
    sulfur_http_response *response)
{
    *response = (sulfur_http_response){0};
    if (remote_cancelled(job)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (limit == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_http_config config = job->http;
    if (config.max_response_bytes == 0 || limit < config.max_response_bytes) {
        config.max_response_bytes = limit;
    }
    sulfur_http_request *request = NULL;
    sulfur_status status = sulfur_http_get(url, &config, &request);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    do {
        if (remote_cancelled(job)) {
            sulfur_http_cancel(request);
            status = SULFUR_STATUS_RESOURCE_BUSY;
            break;
        }
        status = sulfur_http_poll(request, response);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) nanosleep(&(const struct timespec){0, 10000000}, NULL);
    } while (status == SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_http_request_destroy(request);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (response->result == SULFUR_HTTP_RESPONSE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
    return response->result == SULFUR_HTTP_COMPLETE && response->status_code == 200 && response->size != 0 ?
        SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

struct gallery_resource_location {
    struct gallery_resource_location *next;
    char *resolved;
    sulfur_http_response response;
    sulfur_status status;
};

static void clear_gallery_resources(x3d_remote_scene *job)
{
    while (job->resources != NULL) {
        struct gallery_resource_location *resource = job->resources;
        job->resources = resource->next;
        sulfur_http_response_destroy(&resource->response);
        free(resource->resolved);
        free(resource);
    }
}

static void retrieval_reason(char *reason, size_t size, sulfur_status status, const sulfur_http_response *response)
{
    if (response->result == SULFUR_HTTP_TIMEOUT) snprintf(reason,size,"Request timed out");
    else if (response->result == SULFUR_HTTP_RESPONSE_LIMIT) snprintf(reason,size,"Resource exceeds the download limit");
    else if (response->status_code != 0 && response->status_code != 200) snprintf(reason,size,"HTTP %u",response->status_code);
    else if (response->diagnostic[0] != '\0') snprintf(reason,size,"%.*s",(int)size-1,response->diagnostic);
    else snprintf(reason,size,"%s",sulfur_status_string(status));
}

static sulfur_status resolve_gallery_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *output, sulfur_asset_location *location)
{
    x3d_remote_scene *job = user;
    enum { MAX_EXTERNAL_REQUESTS = 64, MAX_EXTERNAL_TRANSFER = 64 << 20 };
    if (remote_cancelled(job)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    char *url = NULL;
    sulfur_status status = sulfur_http_resolve_url(source, reference, &job->http, &url);
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(location->failure_url,sizeof(location->failure_url),"%s",reference);
        snprintf(location->failure_reason,sizeof(location->failure_reason),"URL resolution: %s",sulfur_status_string(status));
        return status;
    }
    for (const struct gallery_resource_location *entry = job->resources; entry != NULL; entry = entry->next) {
        if (strcmp(entry->resolved,url) != 0 &&
            (entry->response.effective_url == NULL || strcmp(entry->response.effective_url,url) != 0)) continue;
        const char *effective = entry->response.effective_url != NULL ? entry->response.effective_url : entry->resolved;
        free(url);
        if (entry->status != SULFUR_STATUS_SUCCESS) {
            snprintf(location->failure_url,sizeof(location->failure_url),"%s",effective);
            retrieval_reason(location->failure_reason,sizeof(location->failure_reason),entry->status,&entry->response);
            return entry->status;
        }
        if (entry->response.size > limit) {
            snprintf(location->failure_url,sizeof(location->failure_url),"%s",effective);
            snprintf(location->failure_reason,sizeof(location->failure_reason),"Resource exceeds the composition limit");
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *location = (sulfur_asset_location){.resolved = entry->resolved,.effective = effective};
        *output = (sulfur_asset_resource){.data = entry->response.body,.size = entry->response.size};
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t available = MAX_EXTERNAL_TRANSFER - job->external_bytes;
    if (job->external_requests == MAX_EXTERNAL_REQUESTS || available == 0) {
        snprintf(location->failure_url,sizeof(location->failure_url),"%s",url);
        snprintf(location->failure_reason,sizeof(location->failure_reason),"Gallery request or transfer limit exceeded");
        free(url);
        return SULFUR_STATUS_INVALID_RANGE;
    }

    ++job->external_requests;
    sulfur_http_response response;
    status = fetch_scene_resource(job, url, limit < available ? limit : available, &response);
    job->external_bytes += response.size;
    if (status == SULFUR_STATUS_SUCCESS) {
        struct gallery_resource_location *owned = malloc(sizeof(*owned));
        if (owned == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            *owned = (struct gallery_resource_location){.next = job->resources,.resolved = url,.response = response,.status = status};
            job->resources = owned;
            *location = (sulfur_asset_location){.resolved = url,.effective = response.effective_url != NULL ? response.effective_url : url};
            *output = (sulfur_asset_resource){.data = response.body,.size = response.size};
            response = (sulfur_http_response){0};
            url = NULL;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(location->failure_url,sizeof(location->failure_url),"%s",response.effective_url != NULL ? response.effective_url : url);
        retrieval_reason(location->failure_reason,sizeof(location->failure_reason),status,&response);
        if (status == SULFUR_STATUS_TRANSFER_FAILED && (response.status_code == 404 || response.status_code == 410)) {
            struct gallery_resource_location *owned = malloc(sizeof(*owned));
            if (owned != NULL) {
                free(response.body);
                response.body = NULL;
                *owned = (struct gallery_resource_location){.next = job->resources,.resolved = url,.response = response,.status = status};
                job->resources = owned;
                response = (sulfur_http_response){0};
                url = NULL;
            }
        }
    }
    sulfur_http_response_destroy(&response);
    free(url);
    return status;
}

static sulfur_status open_document(x3d_remote_scene *job, const char *source, const void *bytes, size_t size)
{
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.resolve_relative = resolve_gallery_asset;
    config.skip_invalid_polygon_faces = true;
    config.allow_nonplanar_polygons = true;
    config.skip_invalid_interpolators = true;
    config.recover_malformed_assets = true;
    config.enable_scripts = !job->disable_scripts;
    config.cancelled = remote_cancelled;
    config.cancel_user = job;
    config.resolve_user = job;
    return sulfur_x3d_document_load_memory(bytes, size, source, &config, &job->diagnostic, &job->document);
}

sulfur_status x3d_remote_open(x3d_remote_scene *job, const char *url)
{
    if (job == NULL || url == NULL || job->document != NULL || job->model != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    job->deadline_ms = 0;
    job->external_requests = 0;
    job->external_bytes = 0;
    job->diagnostic = (sulfur_x3d_document_diagnostic){0};
    const uint64_t started = remote_time_ms();
    if (started != 0) {
        job->deadline_ms = started + 30000;
    }
    sulfur_http_response response = {0};
    char *canonical = NULL;
    sulfur_status status = sulfur_http_resolve_url(url, url, &job->http, &canonical);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = fetch_scene_resource(job, canonical, MAX_DOCUMENT_BYTES, &response);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *source = response.effective_url != NULL ? response.effective_url : canonical;
        job->label = "Parsing failed";
        status = open_document(job, source, response.body, response.size);
        if (status == SULFUR_STATUS_SUCCESS) {
            job->label = "Conversion failed";
            status = remote_cancelled(job) ? SULFUR_STATUS_RESOURCE_BUSY :
                sulfur_x3d_document_convert(job->document, &job->diagnostic, &job->model);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            job->label = "remote XML";
        }
    } else {
        job->label = "Retrieval failed";
        job->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_IO;
        job->diagnostic.occurrences = 1;
        snprintf(job->diagnostic.source, sizeof(job->diagnostic.source), "%s", url);
        snprintf(job->diagnostic.effective_url, sizeof(job->diagnostic.effective_url), "%s",
            response.effective_url != NULL ? response.effective_url : canonical != NULL ? canonical : url);
        retrieval_reason(job->diagnostic.reason,sizeof(job->diagnostic.reason),status,&response);
    }
    sulfur_http_response_destroy(&response);
    clear_gallery_resources(job);
    free(canonical);
    if (remote_load_expired(job)) {
        status = SULFUR_STATUS_INVALID_RANGE;
        job->label = "Loading failed";
        job->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_LIMIT;
        snprintf(job->diagnostic.reason, sizeof(job->diagnostic.reason), "Gallery load duration limit exceeded");
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        x3d_remote_close(job);
    }
    return status;
}

sulfur_status x3d_remote_load_inline(x3d_remote_scene *scene,sulfur_x3d_inline_job *job)
{
    if (scene == NULL || job == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    scene->external_requests = 0;
    scene->external_bytes = 0;
    const uint64_t started = remote_time_ms();
    scene->deadline_ms = started != 0 ? started+30000 : 0;
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.resolve_relative = resolve_gallery_asset;
    config.skip_invalid_polygon_faces = true;
    config.allow_nonplanar_polygons = true;
    config.skip_invalid_interpolators = true;
    config.recover_malformed_assets = true;
    config.enable_scripts = !scene->disable_scripts;
    config.cancelled = remote_cancelled;
    config.cancel_user = scene;
    config.resolve_user = scene;
    const sulfur_status status = sulfur_x3d_inline_job_load(job,&config);
    clear_gallery_resources(scene);
    return status;
}

void x3d_remote_close(x3d_remote_scene *job)
{
    clear_gallery_resources(job);
    sulfur_x3d_destroy(job->model);
    sulfur_x3d_document_destroy(job->document);
    job->model = NULL;
    job->document = NULL;
}
