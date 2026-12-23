#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#include "examples/graphics/x3d_remote.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sulfur/format/x3d.h>
#include <time.h>

enum { MAX_DOCUMENT_BYTES = 16 << 20 };

void x3d_remote_http_config(sulfur_http_configuration *config)
{
    static const char *const hosts[] = {"sourceforge.net", "www.web3d.org", "web3d.org"};
    sulfur_http_configuration_default(config);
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
    if (sulfur_monotonic_time(&now) != 0) {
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

static bool query_selects_raw(const char *url)
{
    const char *query = strchr(url, '?');
    return query != NULL && strstr(query, "format=raw") != NULL;
}

static char *with_raw_format(const char *url)
{
    if (query_selects_raw(url)) {
        return strdup(url);
    }
    const char *separator = strchr(url, '?') != NULL ? "&" : "?";
    const size_t length = strlen(url) + strlen(separator) + sizeof("format=raw");
    char *fetch = malloc(length);
    if (fetch != NULL) {
        snprintf(fetch, length, "%s%sformat=raw", url, separator);
    }
    return fetch;
}

static char *archive_fetch_url(const char *url)
{
    static const char *const published[] = {
        "https://www.web3d.org/x3d/content/examples/",
        "https://web3d.org/x3d/content/examples/",
        "http://www.web3d.org/x3d/content/examples/",
        "http://web3d.org/x3d/content/examples/",
    };
    for (size_t i = 0; i < sizeof(published) / sizeof(*published); ++i) {
        const size_t prefix = strlen(published[i]);
        if (strncmp(url, published[i], prefix) != 0) {
            continue;
        }
        const size_t length = sizeof(X3D_EXAMPLES_HTTP2) + strlen(url + prefix);
        char *relocated = malloc(length);
        if (relocated == NULL) {
            return NULL;
        }
        snprintf(relocated, length, "%s%s", X3D_EXAMPLES_HTTP2, url + prefix);
        char *fetch = with_raw_format(relocated);
        free(relocated);
        return fetch;
    }
    if (strncmp(url, "https://sourceforge.net/p/x3d/code/",
            sizeof("https://sourceforge.net/p/x3d/code/") - 1) == 0) {
        return with_raw_format(url);
    }
    return strdup(url);
}

static sulfur_status resolve_gallery_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    const x3d_remote_scene *scene = user;
    const sulfur_asset_load_options options = {.http = &scene->http,
        .cancelled = remote_cancelled, .cancel_user = user};
    char *resolved = NULL;
    const sulfur_status located = sulfur_http_resolve_url(source, reference, &scene->http, &resolved);
    if (located != SULFUR_STATUS_SUCCESS) {
        return sulfur_asset_resolve(source, reference, limit, &options, resource, location);
    }
    char *fetch = archive_fetch_url(resolved);
    free(resolved);
    if (fetch == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_asset_resolve(NULL, fetch, limit, &options, resource, location);
    free(fetch);
    return status;
}

sulfur_status x3d_remote_open(x3d_remote_scene *job, const char *url)
{
    if (job == NULL || url == NULL || job->document != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    sulfur_x3d_configuration compatibility;
    sulfur_x3d_configuration_default(&compatibility);
    compatibility.composition.max_requests = 256;
    compatibility.composition.max_duration_ms = 30000;
    compatibility.skip_invalid_polygon_faces = true;
    compatibility.allow_nonplanar_polygons = true;
    compatibility.skip_invalid_interpolators = true;
    compatibility.recover_malformed_assets = true;
    const sulfur_scene_document_configuration config = {
        .format = SULFUR_SCENE_DOCUMENT_X3D, .x3d = &compatibility, .retain_scripts = !job->disable_scripts,
        .resolver = {.relative = resolve_gallery_asset, .user = job},
        .cancelled = remote_cancelled, .cancel_user = job,
    };
    const uint64_t started = remote_time_ms();
    job->deadline_ms = started != 0 ? started + 30000 : 0;
    sulfur_status status = sulfur_scene_document_load_location(url, &config, &job->diagnostic, &job->document);
    const bool expired = remote_load_expired(job);
    job->deadline_ms = 0;
    if (expired) {
        status = SULFUR_STATUS_INVALID_RANGE;
        job->diagnostic.kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT;
        snprintf(job->diagnostic.reason, sizeof(job->diagnostic.reason), "Gallery load duration limit exceeded");
        x3d_remote_close(job);
    }
    job->label = status == SULFUR_STATUS_SUCCESS ? "remote XML" : "Failed";
    return status;
}

void x3d_remote_close(x3d_remote_scene *job)
{
    sulfur_scene_document_destroy(job->document);
    job->document = NULL;
}
