#define _POSIX_C_SOURCE 200809L
#ifdef _WIN32
#include <winsock2.h>
#endif
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <pthread.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <unistd.h>
#endif
#ifdef SULFUR_HTTP_EVENT_BRIDGE
#include <sulfur/event.h>
#endif
#include <sulfur/network.h>

#include <curl/curl.h>
#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct sulfur_http_client {
    pthread_mutex_t mutex;
    CURLM **idle;
    unsigned maximum, active, idle_count;
};

struct sulfur_http_request {
    pthread_t worker;
    atomic_bool cancelled, completed;
    bool consumed;
    atomic_int completion_fd;
    sulfur_event_loop *loop;
    uint64_t source;
    sulfur_status (*detach)(sulfur_http_request *request);
    sulfur_http_ready_function ready;
    void *ready_user;
    sulfur_http_client *client;
    CURLM *multi;
    sulfur_http_configuration config;
    sulfur_http_request_description desc;
    char *url;
    char **hosts;
    struct curl_slist *headers;
    void *body;
    size_t capacity, uploaded;
    sulfur_http_header *response_headers;
    size_t response_header_count;
    bool custom_headers, redirect_response, redirect_body;
    sulfur_http_response response;
};

#if !defined(_WIN32) || !defined(SULFUR_HTTP_EVENT_BRIDGE)
static void signal_completion(int fd)
{
#ifdef _WIN32
    (void)fd;
#else
    if (fd >= 0) {
        while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
        }
    }
#endif
}
#endif

#ifndef SULFUR_HTTP_EVENT_BRIDGE
static pthread_once_t curl_once = PTHREAD_ONCE_INIT;
static CURLcode curl_status;

static void initialize_curl(void)
{
    curl_status = curl_global_init(CURL_GLOBAL_DEFAULT);
}

void sulfur_http_configuration_default(sulfur_http_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_http_configuration){.connect_timeout_ms = 5000, .transfer_timeout_ms = 15000,
            .max_response_bytes = 16U << 20, .max_redirects = 4};
    }
}

static bool allowed_url(const sulfur_http_configuration *config, const char *url)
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

sulfur_status sulfur_url_resolve(const char *base, const char *reference, char **url)
{
    if (url == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *url = NULL;
    if (reference == NULL || *reference == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pthread_once(&curl_once, initialize_curl) != 0 || curl_status != CURLE_OK) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    CURLU *parts = curl_url();
    if (parts == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const unsigned flags = CURLU_DISALLOW_USER | CURLU_NON_SUPPORT_SCHEME | CURLU_ALLOW_SPACE | CURLU_URLENCODE;
    CURLUcode result = curl_url_set(parts, CURLUPART_URL, reference, flags);
    if ((result == CURLUE_BAD_SCHEME || result == CURLUE_NO_SCHEME) && base != NULL) {
        result = curl_url_set(parts, CURLUPART_URL, base, flags);
        if (result == CURLUE_OK) {
            result = curl_url_set(parts, CURLUPART_URL, reference, flags);
        }
    }
    if (result == CURLUE_OK) {
        result = curl_url_set(parts, CURLUPART_FRAGMENT, NULL, 0);
    }
    char *resolved = NULL;
    if (result == CURLUE_OK) {
        result = curl_url_get(parts, CURLUPART_URL, &resolved, CURLU_NO_DEFAULT_PORT);
    }
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (result == CURLUE_OK) {
        *url = strdup(resolved);
        status = *url != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
    } else if (result == CURLUE_OUT_OF_MEMORY) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    curl_free(resolved);
    curl_url_cleanup(parts);
    return status;
}

sulfur_status sulfur_http_resolve_url(const char *base, const char *reference,
    const sulfur_http_configuration *config, char **url)
{
    if (url == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config == NULL || (config->allowed_host_count != 0 && config->allowed_hosts == NULL)) {
        *url = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = sulfur_url_resolve(base, reference, url);
    if (status == SULFUR_STATUS_SUCCESS && !allowed_url(config, *url)) {
        free(*url);
        *url = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return status;
}

static void result(sulfur_http_response *response, sulfur_http_result outcome, const char *diagnostic)
{
    response->result = outcome;
    snprintf(response->diagnostic, sizeof(response->diagnostic), "%s", diagnostic);
}

static bool redirect_status(unsigned status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static size_t receive_header(char *bytes, size_t size, size_t count, void *user)
{
    sulfur_http_request *request = user;
    const size_t length = size * count;
    if (length >= 5 && memcmp(bytes, "HTTP/", 5) == 0) {
        const char *space = memchr(bytes, ' ', length);
        request->redirect_response = false;
        if (space != NULL && bytes + length - space >= 4 && space[1] == '3' && space[2] == '0') {
            request->redirect_response = redirect_status((unsigned)(300 + space[3] - '0'));
        }
        request->redirect_body = false;
    } else if (request->redirect_response && length > 11 && strncasecmp(bytes, "Location:", 9) == 0) {
        request->redirect_body = true;
    }
    return length;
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
    if (request->desc.download != NULL) {
        if (!request->redirect_body && !request->desc.download(request->desc.user, bytes, received)) {
            result(response, SULFUR_HTTP_CANCELLED, "HTTP download callback stopped the transfer");
            return 0;
        }
        response->size = needed;
        return received;
    }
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

static size_t send_body(char *bytes, size_t size, size_t count, void *user)
{
    sulfur_http_request *request = user;
    size_t available = request->desc.body_size - request->uploaded;
    if (available == 0) {
        return 0;
    }
    const size_t capacity = size * count;
    if (available > capacity) {
        available = capacity;
    }
    if (request->desc.upload != NULL) {
        const size_t supplied = request->desc.upload(request->desc.user, bytes, available);
        if (supplied == 0 || supplied > available) {
            result(&request->response, SULFUR_HTTP_TRANSPORT_ERROR, "HTTP upload callback returned an invalid size");
            return CURL_READFUNC_ABORT;
        }
        available = supplied;
    } else {
        memcpy(bytes, (const unsigned char *)request->body + request->uploaded, available);
    }
    request->uploaded += available;
    return available;
}

static int seek_body(void *user, curl_off_t offset, int origin)
{
    sulfur_http_request *request = user;
    if (origin != SEEK_SET || offset < 0 || (uintmax_t)offset > request->desc.body_size ||
        (request->desc.upload != NULL && (uintmax_t)offset != request->uploaded)) {
        return CURL_SEEKFUNC_CANTSEEK;
    }
    request->uploaded = (size_t)offset;
    return CURL_SEEKFUNC_OK;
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
    if (sulfur_monotonic_time(&time) != 0) {
        return 0;
    }
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}

static CURLcode prepare(CURL *easy, sulfur_http_request *request, char *error)
{
    CURLcode status = CURLE_OK;
#define SET(option, value) if (status == CURLE_OK) status = curl_easy_setopt(easy, option, value)
    SET(CURLOPT_ERRORBUFFER, error);
    SET(CURLOPT_FOLLOWLOCATION, 0L);
    SET(CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
    SET(CURLOPT_PROTOCOLS_STR, request->config.require_https ? "https" : "http,https");
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_SSL_VERIFYPEER, 1L);
    SET(CURLOPT_SSL_VERIFYHOST, 2L);
    SET(CURLOPT_WRITEFUNCTION, receive);
    SET(CURLOPT_WRITEDATA, request);
    SET(CURLOPT_READFUNCTION, send_body);
    SET(CURLOPT_READDATA, request);
    SET(CURLOPT_SEEKFUNCTION, seek_body);
    SET(CURLOPT_SEEKDATA, request);
    SET(CURLOPT_HTTPHEADER, request->headers);
    if (request->desc.download != NULL) {
        SET(CURLOPT_HEADERFUNCTION, receive_header);
        SET(CURLOPT_HEADERDATA, request);
    }
    SET(CURLOPT_XFERINFOFUNCTION, cancelled);
    SET(CURLOPT_XFERINFODATA, request);
    SET(CURLOPT_NOPROGRESS, 0L);
    SET(CURLOPT_USERAGENT, "Sulfur/0.0");
#undef SET
    return status;
}

static CURLcode prepare_method(CURL *easy, sulfur_http_method method, size_t body_size)
{
    static const char *const names[] = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"};
    CURLcode status = CURLE_OK;
#define SET(option, value) if (status == CURLE_OK) status = curl_easy_setopt(easy, option, value)
    SET(CURLOPT_HTTPGET, 1L);
    SET(CURLOPT_CUSTOMREQUEST, names[method]);
    if (method == SULFUR_HTTP_HEAD) {
        SET(CURLOPT_NOBODY, 1L);
    } else if (method == SULFUR_HTTP_POST) {
        SET(CURLOPT_POST, 1L);
        SET(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_size);
    } else if (body_size != 0 || method == SULFUR_HTTP_PUT || method == SULFUR_HTTP_PATCH) {
        SET(CURLOPT_UPLOAD, 1L);
        SET(CURLOPT_INFILESIZE_LARGE, (curl_off_t)body_size);
    }
#undef SET
    return status;
}

static bool same_origin(const char *first, const char *second)
{
    CURLU *a = curl_url(), *b = curl_url();
    bool same = a != NULL && b != NULL &&
        curl_url_set(a, CURLUPART_URL, first, CURLU_DISALLOW_USER) == CURLUE_OK &&
        curl_url_set(b, CURLUPART_URL, second, CURLU_DISALLOW_USER) == CURLUE_OK;
    const CURLUPart part[] = {CURLUPART_SCHEME, CURLUPART_HOST, CURLUPART_PORT};
    for (size_t i = 0; same && i < sizeof(part) / sizeof(part[0]); ++i) {
        char *left = NULL, *right = NULL;
        same = curl_url_get(a, part[i], &left, CURLU_DEFAULT_PORT) == CURLUE_OK &&
            curl_url_get(b, part[i], &right, CURLU_DEFAULT_PORT) == CURLUE_OK &&
            strcasecmp(left, right) == 0;
        curl_free(left);
        curl_free(right);
    }
    curl_url_cleanup(a);
    curl_url_cleanup(b);
    return same;
}

static bool copy_response_headers(sulfur_http_request *request, CURL *easy)
{
    struct curl_header *header = NULL;
    size_t count = 0;
    while ((header = curl_easy_nextheader(easy, CURLH_HEADER, -1, header)) != NULL) {
        ++count;
    }
    if (count == 0) {
        return true;
    }
    request->response_headers = calloc(count, sizeof(*request->response_headers));
    if (request->response_headers == NULL) {
        return false;
    }
    while ((header = curl_easy_nextheader(easy, CURLH_HEADER, -1, header)) != NULL) {
        char *name = strdup(header->name), *value = strdup(header->value);
        if (name == NULL || value == NULL) {
            free(name);
            free(value);
            return false;
        }
        request->response_headers[request->response_header_count++] = (sulfur_http_header){name, value};
    }
    return true;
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
        request->redirect_body = false;
        request->redirect_response = false;
        request->uploaded = 0;
        if ((status = prepare_method(easy, request->desc.method, request->desc.body_size)) == CURLE_OK &&
            (status = curl_easy_setopt(easy, CURLOPT_URL, request->url)) == CURLE_OK &&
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
        if (request->redirect_body) {
            response->size = 0;
        }
        if (status == CURLE_OK && redirect_status((unsigned)code) &&
            curl_easy_getinfo(easy, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location != NULL) {
            const bool get = (code == 303 && request->desc.method != SULFUR_HTTP_HEAD) ||
                ((code == 301 || code == 302) && request->desc.method == SULFUR_HTTP_POST);
            if (redirects == request->config.max_redirects) {
                result(response, SULFUR_HTTP_REDIRECT_LIMIT, "HTTP redirect limit exceeded");
            } else if (!allowed_url(&request->config, location) ||
                ((request->custom_headers || request->desc.body_size != 0 ||
                  (request->desc.method != SULFUR_HTTP_GET && request->desc.method != SULFUR_HTTP_HEAD)) &&
                 !same_origin(request->url, location))) {
                result(response, SULFUR_HTTP_URL_REJECTED, "HTTP redirect target is outside the configured URL policy");
            } else if (!get && request->desc.upload != NULL && request->uploaded != 0) {
                result(response, SULFUR_HTTP_TRANSPORT_ERROR, "HTTP redirect requires replaying the streaming upload");
            } else {
                char *next = strdup(location);
                if (next == NULL) {
                    result(response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not copy HTTP redirect URL");
                } else {
                    free(request->url);
                    request->url = next;
                    if (get) {
                        request->desc.method = SULFUR_HTTP_GET;
                        request->desc.body_size = 0;
                        request->desc.upload = NULL;
                    }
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
            (content_type != NULL && response->content_type == NULL) ||
            !copy_response_headers(request, easy)) {
            result(response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not copy HTTP response metadata");
        }
        break;
    }
}

static void release_connection(sulfur_http_request *request, CURLM *multi)
{
    if (request->client != NULL) {
        sulfur_http_client *client = request->client;
        pthread_mutex_lock(&client->mutex);
        if (multi != NULL) {
            client->idle[client->idle_count++] = multi;
        }
        --client->active;
        pthread_mutex_unlock(&client->mutex);
    } else if (multi != NULL) {
        curl_multi_cleanup(multi);
    }
}


static void *worker(void *user)
{
    sulfur_http_request *request = user;
    CURLM *multi = request->multi;
    if (multi == NULL) {
        multi = curl_multi_init();
        if (multi != NULL && request->client != NULL && curl_multi_setopt(multi, CURLMOPT_MAXCONNECTS, 1L) != CURLM_OK) {
            curl_multi_cleanup(multi);
            multi = NULL;
        }
    }
    CURL *easy = curl_easy_init();
    char error[CURL_ERROR_SIZE] = {0};
    if (multi == NULL || easy == NULL) {
        result(&request->response, SULFUR_HTTP_TRANSPORT_ERROR, "Could not initialize HTTP transfer");
    } else {
        perform(request, multi, easy, error);
    }
    if (easy != NULL) {
        curl_easy_cleanup(easy);
    }
    release_connection(request, multi);
    if (atomic_load_explicit(&request->cancelled, memory_order_relaxed)) {
        result(&request->response, SULFUR_HTTP_CANCELLED, "HTTP request cancelled");
    }
    atomic_store(&request->completed, true);
    signal_completion(atomic_load(&request->completion_fd));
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
    for (size_t i = 0; i < request->response_header_count; ++i) {
        free((void *)request->response_headers[i].name);
        free((void *)request->response_headers[i].value);
    }
    free(request->response_headers);
    curl_slist_free_all(request->headers);
    free(request->body);
    free(request->hosts);
    free(request->url);
    const int fd = atomic_load(&request->completion_fd);
    if (fd >= 0) {
        close(fd);
    }
    free(request);
}

sulfur_status sulfur_http_client_create(unsigned max_concurrent, sulfur_http_client **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (max_concurrent == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_http_client *client = calloc(1, sizeof(*client));
    if (client == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    client->idle = calloc(max_concurrent, sizeof(*client->idle));
    if (client->idle == NULL) {
        free(client);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (pthread_mutex_init(&client->mutex, NULL) != 0) {
        free(client->idle);
        free(client);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    client->maximum = max_concurrent;
    *out = client;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_http_client_destroy(sulfur_http_client *client)
{
    if (client == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    pthread_mutex_lock(&client->mutex);
    const bool busy = client->active != 0;
    pthread_mutex_unlock(&client->mutex);
    if (busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (unsigned i = 0; i < client->idle_count; ++i) {
        curl_multi_cleanup(client->idle[i]);
    }
    pthread_mutex_destroy(&client->mutex);
    free(client->idle);
    free(client);
    return SULFUR_STATUS_SUCCESS;
}

static bool header_valid(const sulfur_http_header *header)
{
    const char *token = "!#$%&'*+-.^_`|~0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    if (header->name == NULL || header->name[0] == '\0' || header->value == NULL ||
        header->name[strspn(header->name, token)] != '\0' ||
        strcasecmp(header->name, "Host") == 0 || strcasecmp(header->name, "Content-Length") == 0 ||
        strcasecmp(header->name, "Transfer-Encoding") == 0) {
        return false;
    }
    for (const unsigned char *c = (const unsigned char *)header->value; *c != '\0'; ++c) {
        if ((*c < 32 && *c != '\t') || *c == 127) {
            return false;
        }
    }
    return true;
}

static sulfur_status copy_request_headers(sulfur_http_request *request)
{
    const sulfur_http_request_description *desc = &request->desc;
    for (size_t i = 0; i < desc->header_count; ++i) {
        const sulfur_http_header *header = &desc->headers[i];
        if (!header_valid(header)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (request->config.no_cache && strcasecmp(header->name, "Cache-Control") == 0) {
            continue;
        }
        const size_t name = strlen(header->name), value = strlen(header->value);
        if (name > SIZE_MAX - 3 || value > SIZE_MAX - 3 - name) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        char *line = malloc(name + value + 3);
        if (line == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        snprintf(line, name + value + 3, value == 0 ? "%s;" : "%s: %s", header->name, header->value);
        struct curl_slist *headers = curl_slist_append(request->headers, line);
        free(line);
        if (headers == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        request->headers = headers;
    }
    if (request->config.no_cache) {
        struct curl_slist *headers = curl_slist_append(request->headers, "Cache-Control: no-cache, no-store");
        if (headers == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        request->headers = headers;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_http_submit(sulfur_http_client *client, const char *url, const sulfur_http_configuration *requested,
    const sulfur_http_request_description *desc, sulfur_http_request **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_http_configuration config;
    sulfur_http_configuration_default(&config);
    if (requested != NULL) {
        config = *requested;
    }
    const sulfur_http_request_description options = desc == NULL ? (sulfur_http_request_description){0} : *desc;
    if (url == NULL || (unsigned)options.method > SULFUR_HTTP_OPTIONS ||
        (options.header_count != 0 && options.headers == NULL) || (uintmax_t)options.body_size > INT64_MAX ||
        (options.body != NULL && options.upload != NULL) ||
        (options.body_size != 0 && (options.method == SULFUR_HTTP_GET || options.method == SULFUR_HTTP_HEAD ||
            (options.body == NULL && options.upload == NULL))) ||
        config.connect_timeout_ms == 0 || config.transfer_timeout_ms == 0 ||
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
    atomic_init(&request->completion_fd, -1);
    request->client = client;
    request->config = config;
    request->desc = options;
    request->custom_headers = options.header_count != 0;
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
    sulfur_status status = copy_request_headers(request);
    request->desc.headers = NULL;
    request->desc.body = NULL;
    if (status == SULFUR_STATUS_SUCCESS && options.body_size != 0 && options.body != NULL) {
        request->body = malloc(options.body_size);
        if (request->body == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            memcpy(request->body, options.body, options.body_size);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free_request(request);
        return status;
    }
    if (client != NULL) {
        pthread_mutex_lock(&client->mutex);
        const bool busy = client->active == client->maximum;
        if (!busy) {
            ++client->active;
            if (client->idle_count != 0) {
                request->multi = client->idle[--client->idle_count];
            }
        }
        pthread_mutex_unlock(&client->mutex);
        if (busy) {
            free_request(request);
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    if (pthread_create(&request->worker, NULL, worker, request) != 0) {
        release_connection(request, request->multi);
        free_request(request);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    *out = request;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_http_get(const char *url, const sulfur_http_configuration *config, sulfur_http_request **out)
{
    return sulfur_http_submit(NULL, url, config, NULL, out);
}

sulfur_status sulfur_http_response_headers(const sulfur_http_request *request,
    const sulfur_http_header **headers, size_t *count)
{
    if (headers == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *headers = NULL;
    *count = 0;
    if (request == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!atomic_load(&request->completed)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *headers = request->response_headers;
    *count = request->response_header_count;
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
    if (request->detach != NULL && request->detach(request) == SULFUR_STATUS_INVALID_ARGUMENT) {
        return;
    }
    sulfur_http_cancel(request);
    pthread_join(request->worker, NULL);
    free_request(request);
}

#else
sulfur_status sulfur_http_request_detach_event_loop(sulfur_http_request *request)
{
    if (request == NULL || (request->loop != NULL && !sulfur_event_loop_is_owner_thread(request->loop))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (request->loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
#ifdef _WIN32
    sulfur_status status = sulfur_event_loop_cancel_timer(request->loop, request->source);
#else
    sulfur_status status = sulfur_event_loop_remove_source(request->loop, request->source);
#endif
    request->loop = NULL;
    request->detach = NULL;
    return status;
}

#ifdef _WIN32
static void completion_ready(void *user)
{
    sulfur_http_request *request = user;
    if (atomic_load(&request->completed) &&
        sulfur_http_request_detach_event_loop(request) == SULFUR_STATUS_SUCCESS) {
        request->ready(request, request->ready_user);
    }
}
#else
static sulfur_status completion_ready(void *user, uint32_t readiness)
{
    sulfur_http_request *request = user;
    if ((readiness & SULFUR_EVENT_READABLE) == 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    eventfd_t value;
    int status;
    do {
        status = eventfd_read(atomic_load(&request->completion_fd), &value);
    } while (status != 0 && errno == EINTR);
    if (status != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    sulfur_status detached = sulfur_http_request_detach_event_loop(request);
    if (detached == SULFUR_STATUS_SUCCESS) {
        request->ready(request, request->ready_user);
    }
    return detached;
}
#endif

sulfur_status sulfur_http_request_attach_event_loop(sulfur_http_request *request, sulfur_event_loop *loop,
    sulfur_http_ready_function ready, void *user)
{
    if (request == NULL || ready == NULL || !sulfur_event_loop_is_owner_thread(loop) || request->consumed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (request->loop != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
#ifdef _WIN32
    sulfur_status status = sulfur_event_loop_every(loop, 10000000, completion_ready, request, &request->source);
#else
    int fd = atomic_load(&request->completion_fd);
    if (fd < 0) {
        fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (fd < 0) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        atomic_store(&request->completion_fd, fd);
    }
    sulfur_status status = sulfur_event_loop_add_source(loop, fd, SULFUR_EVENT_READABLE, NULL,
        completion_ready, NULL, request, &request->source);
#endif
    if (status == SULFUR_STATUS_SUCCESS) {
        request->loop = loop;
        request->detach = sulfur_http_request_detach_event_loop;
        request->ready = ready;
        request->ready_user = user;
#ifndef _WIN32
        if (atomic_load(&request->completed)) {
            signal_completion(fd);
        }
#endif
    }
    return status;
}
#endif
