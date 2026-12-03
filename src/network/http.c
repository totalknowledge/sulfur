#define _POSIX_C_SOURCE 200809L
#include <sulfur/network.h>

#include <curl/curl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

struct sulfur_http_request {
    pthread_t worker;
    atomic_bool cancelled, completed;
    bool consumed;
    sulfur_http_config config;
    char *url;
    char **hosts;
    size_t capacity;
    sulfur_http_response response;
};

static pthread_once_t curl_once = PTHREAD_ONCE_INIT;
static CURLcode curl_status;

static void initialize_curl(void)
{
    curl_status = curl_global_init(CURL_GLOBAL_DEFAULT);
}

void sulfur_http_config_default(sulfur_http_config *config)
{
    if (config != NULL) {
        *config = (sulfur_http_config){.connect_timeout_ms = 5000, .transfer_timeout_ms = 15000,
            .max_response_bytes = 16U << 20, .max_redirects = 4};
    }
}

static bool allowed_url(const sulfur_http_config *config, const char *url)
{
    CURLU *parts = curl_url();
    if (parts == NULL) {
        return false;
    }
    char *scheme = NULL, *host = NULL, *port = NULL;
    bool valid = curl_url_set(parts, CURLUPART_URL, url, CURLU_DISALLOW_USER) == CURLUE_OK &&
        curl_url_get(parts, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        curl_url_get(parts, CURLUPART_HOST, &host, 0) == CURLUE_OK &&
        (strcmp(scheme, "https") == 0 || (!config->require_https && strcmp(scheme, "http") == 0));
    if (valid && config->allowed_host_count != 0) {
        valid = false;
        for (size_t i = 0; i < config->allowed_host_count; ++i) {
            if (config->allowed_hosts[i] != NULL && strcasecmp(config->allowed_hosts[i], host) == 0) {
                valid = true;
                break;
            }
        }
        if (valid && config->require_https) {
            valid = curl_url_get(parts, CURLUPART_PORT, &port, CURLU_DEFAULT_PORT) == CURLUE_OK &&
                strcmp(port, "443") == 0;
        }
    }
    curl_free(port);
    curl_free(host);
    curl_free(scheme);
    curl_url_cleanup(parts);
    return valid;
}

sulfur_status sulfur_http_resolve_url(const char *base, const char *reference,
    const sulfur_http_config *config, char **url)
{
    if (url == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *url = NULL;
    if (reference == NULL || *reference == '\0' || config == NULL ||
        (config->allowed_host_count != 0 && config->allowed_hosts == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (pthread_once(&curl_once, initialize_curl) != 0 || curl_status != CURLE_OK) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    CURLU *parts = curl_url();
    if (parts == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    char *resolved = NULL;
    CURLUcode result = curl_url_set(parts, CURLUPART_URL, reference, CURLU_DISALLOW_USER);
    if ((result == CURLUE_BAD_SCHEME || result == CURLUE_NO_SCHEME) && base != NULL) {
        result = curl_url_set(parts, CURLUPART_URL, base, CURLU_DISALLOW_USER);
        if (result == CURLUE_OK) result = curl_url_set(parts, CURLUPART_URL, reference, CURLU_DISALLOW_USER);
    }
    if (result == CURLUE_OK) result = curl_url_set(parts, CURLUPART_FRAGMENT, NULL, 0);
    if (result == CURLUE_OK) result = curl_url_get(parts, CURLUPART_URL, &resolved, CURLU_NO_DEFAULT_PORT);
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (result == CURLUE_OK && allowed_url(config, resolved)) {
        *url = strdup(resolved);
        status = *url != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
    } else if (result == CURLUE_OUT_OF_MEMORY) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    curl_free(resolved);
    curl_url_cleanup(parts);
    return status;
}

static void result(sulfur_http_response *response, sulfur_http_result outcome, const char *diagnostic)
{
    response->result = outcome;
    snprintf(response->diagnostic, sizeof(response->diagnostic), "%s", diagnostic);
}

static size_t receive(char *bytes, size_t size, size_t count, void *user)
{
    sulfur_http_request *request = user;
    sulfur_http_response *response = &request->response;
    size_t limit = request->config.max_response_bytes;
    if (size != 0 && count > (limit - response->size) / size) {
        result(response, SULFUR_HTTP_RESPONSE_LIMIT, "HTTP response exceeds the configured byte limit");
        return 0;
    }
    const size_t received = size * count;
    if (received == 0) {
        return 0;
    }
    const size_t needed = response->size + received;
    if (needed > request->capacity) {
        size_t capacity = request->capacity == 0 ? 4096 : request->capacity;
        if (capacity > limit) {
            capacity = limit;
        }
        while (capacity < needed) {
            capacity += capacity > limit - capacity ? limit - capacity : capacity;
        }
        unsigned char *body = realloc(response->body, capacity);
        if (body == NULL) {
            result(response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not allocate HTTP response buffer");
            return 0;
        }
        response->body = body;
        request->capacity = capacity;
    }
    memcpy(response->body + response->size, bytes, received);
    response->size = needed;
    return received;
}

static int cancelled(void *user, curl_off_t download_total, curl_off_t downloaded,
    curl_off_t upload_total, curl_off_t uploaded)
{
    (void)download_total;
    (void)downloaded;
    (void)upload_total;
    (void)uploaded;
    sulfur_http_request *request = user;
    return atomic_load_explicit(&request->cancelled, memory_order_relaxed) ? 1 : 0;
}

static CURLcode transfer(CURLM *multi, CURL *easy, sulfur_http_request *request)
{
    CURLMcode status = curl_multi_add_handle(multi, easy);
    if (status != CURLM_OK) {
        return CURLE_FAILED_INIT;
    }
    unsigned running = 1;
    CURLcode outcome = CURLE_FAILED_INIT;
    while (running != 0 && status == CURLM_OK) {
        if (atomic_load_explicit(&request->cancelled, memory_order_relaxed)) {
            outcome = CURLE_ABORTED_BY_CALLBACK;
            break;
        }
        int handles;
        status = curl_multi_perform(multi, &handles);
        running = status == CURLM_OK && handles > 0 ? (unsigned)handles : 0;
        if (running != 0) {
            status = curl_multi_poll(multi, NULL, 0, 50, NULL);
        }
    }
    if (status == CURLM_OK && running == 0) {
        int pending;
        CURLMsg *message = curl_multi_info_read(multi, &pending);
        if (message != NULL && message->msg == CURLMSG_DONE) {
            outcome = message->data.result;
        }
    }
    curl_multi_remove_handle(multi, easy);
    return outcome;
}

static uint64_t now_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}

static bool redirect_status(unsigned status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static CURLcode prepare(CURL *easy, sulfur_http_request *request, char *error)
{
    CURLcode status = CURLE_OK;
#define SET(option, value) if (status == CURLE_OK) status = curl_easy_setopt(easy, option, value)
    SET(CURLOPT_ERRORBUFFER, error);
    SET(CURLOPT_HTTPGET, 1L);
    SET(CURLOPT_FOLLOWLOCATION, 0L);
    SET(CURLOPT_PROTOCOLS_STR, request->config.require_https ? "https" : "http,https");
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_SSL_VERIFYPEER, 1L);
    SET(CURLOPT_SSL_VERIFYHOST, 2L);
    SET(CURLOPT_WRITEFUNCTION, receive);
    SET(CURLOPT_WRITEDATA, request);
    SET(CURLOPT_XFERINFOFUNCTION, cancelled);
    SET(CURLOPT_XFERINFODATA, request);
    SET(CURLOPT_NOPROGRESS, 0L);
    SET(CURLOPT_USERAGENT, "Sulfur/0.0");
#undef SET
    return status;
}

static void perform(sulfur_http_request *request, CURLM *multi, CURL *easy, char *error)
{
    sulfur_http_response *response = &request->response;
    CURLcode status = prepare(easy, request, error);
    if (status != CURLE_OK) {
        result(response, SULFUR_HTTP_TRANSPORT_ERROR, curl_easy_strerror(status));
        return;
    }
    const uint64_t start = now_ms();
    for (unsigned redirects = 0; ; ++redirects) {
        const uint64_t elapsed = now_ms() - start;
        if (elapsed >= request->config.transfer_timeout_ms) {
            result(response, SULFUR_HTTP_TIMEOUT, "HTTP transfer deadline expired");
            break;
        }
        const long remaining = (long)(request->config.transfer_timeout_ms - elapsed);
        const long connect = (long)request->config.connect_timeout_ms;
        const long max_time = connect < remaining ? connect : remaining;
        error[0] = '\0';
        if ((status = curl_easy_setopt(easy, CURLOPT_URL, request->url)) == CURLE_OK &&
            (status = curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, remaining)) == CURLE_OK &&
            (status = curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, max_time)) == CURLE_OK) {
            status = transfer(multi, easy, request);
        }
        long code = 0;
        char *effective = NULL, *content_type = NULL, *location = NULL;
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_getinfo(easy, CURLINFO_EFFECTIVE_URL, &effective);
        curl_easy_getinfo(easy, CURLINFO_CONTENT_TYPE, &content_type);
        response->status_code = (unsigned)code;
        if (status == CURLE_OK && redirect_status((unsigned)code) &&
            curl_easy_getinfo(easy, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location != NULL) {
            if (redirects == request->config.max_redirects) {
                result(response, SULFUR_HTTP_REDIRECT_LIMIT, "HTTP redirect limit exceeded");
            } else if (!allowed_url(&request->config, location)) {
                result(response, SULFUR_HTTP_URL_REJECTED, "HTTP redirect target is outside the configured URL policy");
            } else {
                char *next = strdup(location);
                if (next == NULL) {
                    result(response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not copy HTTP redirect URL");
                } else {
                    free(request->url);
                    request->url = next;
                    response->size = 0;
                    continue;
                }
            }
        } else if (status == CURLE_OPERATION_TIMEDOUT) {
            result(response, SULFUR_HTTP_TIMEOUT, error[0] != '\0' ? error : curl_easy_strerror(status));
        } else if (status != CURLE_OK && response->diagnostic[0] == '\0') {
            result(response, SULFUR_HTTP_TRANSPORT_ERROR, error[0] != '\0' ? error : curl_easy_strerror(status));
        }
        response->effective_url = effective == NULL ? NULL : strdup(effective);
        response->content_type = content_type == NULL ? NULL : strdup(content_type);
        if ((effective != NULL && response->effective_url == NULL) ||
            (content_type != NULL && response->content_type == NULL)) {
            result(response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not copy HTTP response metadata");
        }
        break;
    }
}

static void *worker(void *user)
{
    sulfur_http_request *request = user;
    CURLM *multi = curl_multi_init();
    CURL *easy = curl_easy_init();
    struct curl_slist *headers = NULL;
    char error[CURL_ERROR_SIZE] = {0};
    if (multi == NULL || easy == NULL) {
        result(&request->response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not initialize HTTP transfer");
    } else if (request->config.no_cache &&
        ((headers = curl_slist_append(NULL, "Cache-Control: no-cache, no-store")) == NULL ||
            curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers) != CURLE_OK)) {
        result(&request->response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not configure HTTP cache control");
    } else {
        perform(request, multi, easy, error);
    }
    if (easy != NULL) {
        curl_easy_cleanup(easy);
    }
    curl_slist_free_all(headers);
    if (multi != NULL) {
        curl_multi_cleanup(multi);
    }
    if (atomic_load_explicit(&request->cancelled, memory_order_relaxed)) {
        result(&request->response, SULFUR_HTTP_CANCELLED, "HTTP request cancelled");
    }
    atomic_store_explicit(&request->completed, true, memory_order_release);
    return NULL;
}

static void free_request(sulfur_http_request *request)
{
    sulfur_http_response_destroy(&request->response);
    if (request->hosts != NULL) {
        for (size_t i = 0; i < request->config.allowed_host_count; ++i) {
            free(request->hosts[i]);
        }
    }
    free(request->hosts);
    free(request->url);
    free(request);
}

sulfur_status sulfur_http_get(const char *url, const sulfur_http_config *requested, sulfur_http_request **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_http_config config;
    sulfur_http_config_default(&config);
    if (requested != NULL) {
        config = *requested;
    }
    if (url == NULL || config.connect_timeout_ms == 0 || config.transfer_timeout_ms == 0 ||
        config.connect_timeout_ms > INT32_MAX || config.transfer_timeout_ms > INT32_MAX ||
        config.max_response_bytes == 0 || config.allowed_host_count > SIZE_MAX / sizeof(char *) ||
        (config.allowed_host_count != 0 && config.allowed_hosts == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < config.allowed_host_count; ++i) {
        if (config.allowed_hosts[i] == NULL || *config.allowed_hosts[i] == '\0') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (pthread_once(&curl_once, initialize_curl) != 0 || curl_status != CURLE_OK) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (!allowed_url(&config, url)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_http_request *request = calloc(1, sizeof(*request));
    if (request == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&request->cancelled, false);
    atomic_init(&request->completed, false);
    request->config = config;
    request->url = strdup(url);
    if (config.allowed_host_count != 0) {
        request->hosts = calloc(config.allowed_host_count, sizeof(*request->hosts));
    }
    bool allocated = request->url != NULL && (config.allowed_host_count == 0 || request->hosts != NULL);
    for (size_t i = 0; allocated && i < config.allowed_host_count; ++i) {
        request->hosts[i] = strdup(config.allowed_hosts[i]);
        allocated = request->hosts[i] != NULL;
    }
    if (!allocated) {
        free_request(request);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    request->config.allowed_hosts = (const char *const *)request->hosts;
    if (pthread_create(&request->worker, NULL, worker, request) != 0) {
        free_request(request);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    *out = request;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_http_cancel(sulfur_http_request *request)
{
    if (request != NULL) {
        atomic_store_explicit(&request->cancelled, true, memory_order_relaxed);
    }
}

sulfur_status sulfur_http_poll(sulfur_http_request *request, sulfur_http_response *response)
{
    if (request == NULL || response == NULL || request->consumed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!atomic_load_explicit(&request->completed, memory_order_acquire)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (atomic_load_explicit(&request->cancelled, memory_order_relaxed)) {
        result(&request->response, SULFUR_HTTP_CANCELLED, "HTTP request cancelled");
    }
    *response = request->response;
    request->response = (sulfur_http_response){0};
    request->consumed = true;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_http_response_destroy(sulfur_http_response *response)
{
    if (response == NULL) {
        return;
    }
    free(response->effective_url);
    free(response->content_type);
    free(response->body);
    *response = (sulfur_http_response){0};
}

void sulfur_http_request_destroy(sulfur_http_request *request)
{
    if (request == NULL) {
        return;
    }
    sulfur_http_cancel(request);
    pthread_join(request->worker, NULL);
    free_request(request);
}
