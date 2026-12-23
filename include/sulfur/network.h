#ifndef SULFUR_NETWORK_H
#define SULFUR_NETWORK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_http_request sulfur_http_request;
typedef struct sulfur_http_client sulfur_http_client;
typedef struct sulfur_event_loop sulfur_event_loop;

typedef enum sulfur_http_method {
    SULFUR_HTTP_GET,
    SULFUR_HTTP_HEAD,
    SULFUR_HTTP_POST,
    SULFUR_HTTP_PUT,
    SULFUR_HTTP_PATCH,
    SULFUR_HTTP_DELETE,
    SULFUR_HTTP_OPTIONS,
} sulfur_http_method;

typedef struct sulfur_http_header {
    const char *name, *value;
} sulfur_http_header;

typedef size_t (*sulfur_http_upload_function)(void *user, void *buffer, size_t capacity);
typedef bool (*sulfur_http_download_function)(void *user, const void *bytes, size_t size);
typedef void (*sulfur_http_ready_function)(sulfur_http_request *request, void *user);

typedef struct sulfur_http_request_description {
    sulfur_http_method method;
    const sulfur_http_header *headers;
    size_t header_count;
    const void *body;
    size_t body_size;
    sulfur_http_upload_function upload;
    sulfur_http_download_function download;
    void *user;
} sulfur_http_request_description;

typedef struct sulfur_http_configuration {
    uint32_t connect_timeout_ms, transfer_timeout_ms;
    size_t max_response_bytes;
    unsigned max_redirects;
    bool require_https;
    const char *const *allowed_hosts;
    size_t allowed_host_count;
    bool no_cache;
} sulfur_http_configuration;

typedef enum sulfur_http_result {
    SULFUR_HTTP_COMPLETE,
    SULFUR_HTTP_CANCELLED,
    SULFUR_HTTP_TIMEOUT,
    SULFUR_HTTP_RESPONSE_LIMIT,
    SULFUR_HTTP_REDIRECT_LIMIT,
    SULFUR_HTTP_URL_REJECTED,
    SULFUR_HTTP_TRANSPORT_ERROR,
} sulfur_http_result;

typedef struct sulfur_http_response {
    sulfur_http_result result;
    unsigned status_code;
    unsigned char *body;
    size_t size;
    char *content_type, *effective_url;
    char diagnostic[256];
} sulfur_http_response;

void sulfur_http_configuration_default(sulfur_http_configuration *config);
sulfur_status sulfur_url_resolve(const char *base, const char *reference, char **url);
sulfur_status sulfur_http_resolve_url(const char *base, const char *reference,
    const sulfur_http_configuration *config, char **url);
sulfur_status sulfur_http_get(const char *url, const sulfur_http_configuration *config, sulfur_http_request **request);
sulfur_status sulfur_http_client_create(unsigned max_concurrent, sulfur_http_client **client);
sulfur_status sulfur_http_client_destroy(sulfur_http_client *client);
sulfur_status sulfur_http_submit(sulfur_http_client *client, const char *url, const sulfur_http_configuration *config,
    const sulfur_http_request_description *desc, sulfur_http_request **request);
sulfur_status sulfur_http_response_headers(const sulfur_http_request *request,
    const sulfur_http_header **headers, size_t *count);
sulfur_status sulfur_http_request_attach_event_loop(sulfur_http_request *request, sulfur_event_loop *loop,
    sulfur_http_ready_function ready, void *user);
sulfur_status sulfur_http_request_detach_event_loop(sulfur_http_request *request);
void sulfur_http_cancel(sulfur_http_request *request);
sulfur_status sulfur_http_poll(sulfur_http_request *request, sulfur_http_response *response);
void sulfur_http_response_destroy(sulfur_http_response *response);
void sulfur_http_request_destroy(sulfur_http_request *request);

#ifdef __cplusplus
}
#endif

#endif
