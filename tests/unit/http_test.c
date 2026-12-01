#define _POSIX_C_SOURCE 200809L
#include <sulfur/network.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

typedef struct server {
    int listener;
    uint16_t port;
    pthread_t worker;
} server;

static void pause_ms(long ms)
{
    struct timespec delay = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    nanosleep(&delay, NULL);
}

static void reply(int client, const char *response)
{
    size_t left = strlen(response);
    while (left != 0) {
        const ssize_t sent = send(client, response, left, MSG_NOSIGNAL);
        if (sent <= 0) {
            break;
        }
        response += sent;
        left -= (size_t)sent;
    }
}

static void *serve(void *user)
{
    const server *local = user;
    int client;
    while ((client = accept(local->listener, NULL, NULL)) >= 0) {
        const struct timeval timeout = {.tv_usec = 250000};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        char request[4096] = {0};
        size_t used = 0;
        while (used < sizeof(request) - 1 && strstr(request, "\r\n\r\n") == NULL) {
            const ssize_t received = recv(client, request + used, sizeof(request) - 1 - used, 0);
            if (received <= 0) {
                break;
            }
            used += (size_t)received;
        }
        if (strncmp(request, "GET /good ", 10) == 0) {
            reply(client, "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\nContent-Length: 5\r\n"
                "Connection: close\r\n\r\n<X3D>");
        } else if (strncmp(request, "GET /redirect ", 14) == 0) {
            reply(client, "HTTP/1.1 302 Found\r\nLocation: /good\r\nContent-Length: 3\r\nConnection: close\r\n\r\nold");
        } else if (strncmp(request, "GET /loop ", 10) == 0) {
            reply(client, "HTTP/1.1 307 Temporary Redirect\r\nLocation: /loop\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strncmp(request, "GET /forbidden ", 15) == 0) {
            reply(client, "HTTP/1.1 302 Found\r\nLocation: http://localhost:1/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strncmp(request, "GET /file ", 10) == 0) {
            reply(client, "HTTP/1.1 302 Found\r\nLocation: file:///missing\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strncmp(request, "GET /large ", 11) == 0) {
            reply(client, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n"
                "\r\n8\r\n12345678\r\n8\r\n12345678\r\n0\r\n\r\n");
        } else if (strncmp(request, "GET /slow ", 10) == 0) {
            pause_ms(230);
            reply(client, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nslow");
        } else {
            reply(client, "HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\nConnection: close\r\n\r\nmissing");
        }
        close(client);
    }
    return NULL;
}

static int server_start(void **state)
{
    server *local = calloc(1, sizeof(*local));
    assert_non_null(local);
    local->listener = socket(AF_INET, SOCK_STREAM, 0);
    assert_true(local->listener >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert_int_equal(bind(local->listener, (struct sockaddr *)&address, sizeof(address)), 0);
    socklen_t size = sizeof(address);
    assert_int_equal(getsockname(local->listener, (struct sockaddr *)&address, &size), 0);
    assert_int_equal(listen(local->listener, 8), 0);
    local->port = ntohs(address.sin_port);
    assert_int_equal(pthread_create(&local->worker, NULL, serve, local), 0);
    *state = local;
    return 0;
}

static int server_stop(void **state)
{
    server *local = *state;
    shutdown(local->listener, SHUT_RDWR);
    pthread_join(local->worker, NULL);
    close(local->listener);
    free(local);
    return 0;
}

static sulfur_http_request *get(const server *local, const char *path, const sulfur_http_config *config)
{
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/%s", local->port, path);
    sulfur_http_request *request;
    assert_int_equal(sulfur_http_get(url, config, &request), SULFUR_STATUS_SUCCESS);
    return request;
}

static sulfur_http_response completed(sulfur_http_request *request)
{
    sulfur_http_response response = {0};
    sulfur_status status = SULFUR_STATUS_RESOURCE_BUSY;
    for (unsigned i = 0; status == SULFUR_STATUS_RESOURCE_BUSY && i < 1000; ++i) {
        status = sulfur_http_poll(request, &response);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            pause_ms(2);
        }
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_http_response unwanted;
    assert_int_equal(sulfur_http_poll(request, &unwanted), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_http_request_destroy(request);
    return response;
}

static void test_completion(void **state)
{
    sulfur_http_response response = completed(get(*state, "good", NULL));
    assert_int_equal(response.result, SULFUR_HTTP_COMPLETE);
    assert_int_equal(response.status_code, 200);
    assert_int_equal(response.size, 5);
    assert_memory_equal(response.body, "<X3D>", 5);
    assert_string_equal(response.content_type, "application/xml");
    assert_non_null(strstr(response.effective_url, "/good"));
    sulfur_http_response_destroy(&response);
    assert_null(response.body);
    sulfur_http_response_destroy(&response);
    response = completed(get(*state, "missing", NULL));
    assert_int_equal(response.result, SULFUR_HTTP_COMPLETE);
    assert_int_equal(response.status_code, 404);
    assert_int_equal(response.size, 7);
    assert_memory_equal(response.body, "missing", 7);
    sulfur_http_response_destroy(&response);
}

static void test_limits(void **state)
{
    sulfur_http_config config;
    sulfur_http_config_default(&config);
    config.max_response_bytes = 10;
    sulfur_http_response response = completed(get(*state, "large", &config));
    assert_int_equal(response.result, SULFUR_HTTP_RESPONSE_LIMIT);
    assert_true(response.size <= 10);
    assert_non_null(strstr(response.diagnostic, "byte limit"));
    sulfur_http_response_destroy(&response);

    config.transfer_timeout_ms = 30;
    config.connect_timeout_ms = 10;
    response = completed(get(*state, "slow", &config));
    assert_int_equal(response.result, SULFUR_HTTP_TIMEOUT);
    assert_true(response.diagnostic[0] != '\0');
    sulfur_http_response_destroy(&response);
}

static void test_cancel(void **state)
{
    sulfur_http_request *request = get(*state, "slow", NULL);
    sulfur_http_response response;
    assert_int_equal(sulfur_http_poll(request, &response), SULFUR_STATUS_RESOURCE_BUSY);
    pause_ms(15);
    sulfur_http_cancel(request);
    response = completed(request);
    assert_int_equal(response.result, SULFUR_HTTP_CANCELLED);
    sulfur_http_response_destroy(&response);
    sulfur_http_request_destroy(get(*state, "slow", NULL));
    sulfur_http_request_destroy(NULL);
}

static void test_redirects(void **state)
{
    sulfur_http_config config;
    sulfur_http_config_default(&config);
    const char *hosts[] = {"127.0.0.1"};
    config.allowed_hosts = hosts;
    config.allowed_host_count = 1;
    config.max_redirects = 1;

    sulfur_http_response response = completed(get(*state, "redirect", &config));
    assert_int_equal(response.result, SULFUR_HTTP_COMPLETE);
    assert_int_equal(response.status_code, 200);
    assert_non_null(strstr(response.effective_url, "/good"));
    assert_memory_equal(response.body, "<X3D>", 5);
    sulfur_http_response_destroy(&response);
    response = completed(get(*state, "loop", &config));
    assert_int_equal(response.result, SULFUR_HTTP_REDIRECT_LIMIT);
    assert_int_equal(response.status_code, 307);
    sulfur_http_response_destroy(&response);
    response = completed(get(*state, "forbidden", &config));
    assert_int_equal(response.result, SULFUR_HTTP_URL_REJECTED);
    sulfur_http_response_destroy(&response);
    response = completed(get(*state, "file", NULL));
    assert_int_equal(response.result, SULFUR_HTTP_URL_REJECTED);
    sulfur_http_response_destroy(&response);

    config.require_https = true;
    sulfur_http_request *bad;
    assert_int_equal(sulfur_http_get("http://127.0.0.1/", &config, &bad), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(bad);
    assert_int_equal(sulfur_http_get("https://127.0.0.1:444/", &config, &bad), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_http_get("https://user@127.0.0.1/", &config, &bad), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_http_get("file:///tmp/missing", NULL, &bad), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_url_resolution(void **state)
{
    (void)state;
    sulfur_http_config config;
    sulfur_http_config_default(&config);
    const char *hosts[] = {"www.web3d.org"};
    config.require_https = true;
    config.allowed_hosts = hosts;
    config.allowed_host_count = 1;
    const char *base = "https://www.web3d.org/archive/redirect/chapter/model.x3d";
    char *url = NULL;
    assert_int_equal(sulfur_http_resolve_url(base, "../images/earth.png#fragment", &config, &url), SULFUR_STATUS_SUCCESS);
    assert_string_equal(url, "https://www.web3d.org/archive/redirect/images/earth.png");
    free(url);
    const char *blocked[] = {"http://www.web3d.org/image.png", "//outside.example/image.png", "file:///tmp/image.png",
        "https://user@www.web3d.org/image.png", "https://www.web3d.org:4430/image.png"};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); ++i) {
        assert_int_equal(sulfur_http_resolve_url(base, blocked[i], &config, &url), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(url);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_url_resolution),
        cmocka_unit_test_setup_teardown(test_completion, server_start, server_stop),
        cmocka_unit_test_setup_teardown(test_limits, server_start, server_stop),
        cmocka_unit_test_setup_teardown(test_cancel, server_start, server_stop),
        cmocka_unit_test_setup_teardown(test_redirects, server_start, server_stop),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
