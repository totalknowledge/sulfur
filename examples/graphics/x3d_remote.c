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

static sulfur_status resolve_gallery_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    const x3d_remote_scene *scene = user;
    const sulfur_asset_load_options options = {.http = &scene->http,
        .cancelled = remote_cancelled, .cancel_user = user};
    return sulfur_asset_resolve(source, reference, limit, &options, resource, location);
}

static sulfur_status open_document(x3d_remote_scene *job, const char *source, const void *bytes, size_t size)
{
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.resolve_relative = resolve_gallery_asset;
    config.composition.max_requests = 64;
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
    job->diagnostic = (sulfur_x3d_document_diagnostic){0};
    const uint64_t started = remote_time_ms();
    if (started != 0) {
        job->deadline_ms = started + 30000;
    }
    sulfur_asset_resource resource;
    sulfur_asset_location location;
    sulfur_status status = resolve_gallery_asset(NULL, url, MAX_DOCUMENT_BYTES, job, &resource, &location);
    if (status == SULFUR_STATUS_SUCCESS && resource.size == 0) {
        status = SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        job->label = "Parsing failed";
        status = open_document(job, location.effective, resource.data, resource.size);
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
            location.failure_url[0] != '\0' ? location.failure_url : url);
        snprintf(job->diagnostic.reason, sizeof(job->diagnostic.reason), "%s",
            location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
    }
    sulfur_asset_resource_release(&resource);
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
    const uint64_t started = remote_time_ms();
    scene->deadline_ms = started != 0 ? started+30000 : 0;
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.resolve_relative = resolve_gallery_asset;
    config.composition.max_requests = 64;
    config.skip_invalid_polygon_faces = true;
    config.allow_nonplanar_polygons = true;
    config.skip_invalid_interpolators = true;
    config.recover_malformed_assets = true;
    config.enable_scripts = !scene->disable_scripts;
    config.cancelled = remote_cancelled;
    config.cancel_user = scene;
    config.resolve_user = scene;
    return sulfur_x3d_inline_job_load(job,&config);
}

void x3d_remote_close(x3d_remote_scene *job)
{
    sulfur_x3d_destroy(job->model);
    sulfur_x3d_document_destroy(job->document);
    job->model = NULL;
    job->document = NULL;
}
