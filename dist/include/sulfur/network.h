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

typedef struct sulfur_http_config {
    uint32_t connect_timeout_ms, transfer_timeout_ms;
    size_t max_response_bytes;
    unsigned max_redirects;
    bool require_https;
    const char *const *allowed_hosts;
    size_t allowed_host_count;
    bool no_cache;
} sulfur_http_config;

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

void sulfur_http_config_default(sulfur_http_config *config);
sulfur_status sulfur_http_resolve_url(const char *base, const char *reference,
    const sulfur_http_config *config, char **url);
sulfur_status sulfur_http_get(const char *url, const sulfur_http_config *config, sulfur_http_request **request);
void sulfur_http_cancel(sulfur_http_request *request);
sulfur_status sulfur_http_poll(sulfur_http_request *request, sulfur_http_response *response);
void sulfur_http_response_destroy(sulfur_http_response *response);
void sulfur_http_request_destroy(sulfur_http_request *request);

#ifdef __cplusplus
}
#endif

#endif
