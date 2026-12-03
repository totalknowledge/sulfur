#define _POSIX_C_SOURCE 200809L
#include "examples/graphics/x3d_remote.h"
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

static void reply_bytes(int client, const char *response, size_t left)
{
    while (left != 0) {
        const ssize_t sent = send(client, response, left, MSG_NOSIGNAL);
        if (sent <= 0) {
            break;
        }
        response += sent;
        left -= (size_t)sent;
    }
}

static void reply(int client, const char *response)
{
    reply_bytes(client, response, strlen(response));
}

static void reply_xml(int client, const char *body)
{
    char header[160];
    snprintf(header, sizeof(header), "HTTP/1.1 200 OK\r\nContent-Type: model/x3d+xml\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n", strlen(body));
    reply(client, header);
    reply(client, body);
}

static void *serve(void *user)
{
    const server *local = user;
    int client;
    unsigned scene_loads = 0;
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
        } else if (strncmp(request, "GET /scene ", sizeof("GET /scene ") - 1) == 0) {
            reply(client, "HTTP/1.1 302 Found\r\nLocation: /archive/root.x3d\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strncmp(request, "GET /archive/root.x3d ", sizeof("GET /archive/root.x3d ") - 1) == 0) {
            if (strstr(request, "\r\nCache-Control: no-cache, no-store\r\n") == NULL) {
                reply(client, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            } else {
                char body[384];
                snprintf(body, sizeof(body), "<X3D profile='Immersive' version='4.0'>"
                    "<head><meta name='title' content='Load %u'/></head><Scene>"
                    "<Inline url='&quot;absent.x3d&quot; &quot;../good&quot; "
                    "&quot;http://127.0.0.1:%u/archive/panel.x3d&quot;'/></Scene></X3D>", ++scene_loads, local->port);
                reply_xml(client, body);
            }
        } else if (strncmp(request, "GET /archive/panel.x3d ", sizeof("GET /archive/panel.x3d ") - 1) == 0) {
            reply(client, "HTTP/1.1 302 Found\r\nLocation: /published/panel.x3d\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strncmp(request, "GET /published/panel.x3d ", sizeof("GET /published/panel.x3d ") - 1) == 0) {
            char body[256];
            snprintf(body, sizeof(body), "<X3D profile='Immersive' version='4.0'><Scene><Shape><Appearance>"
                "<ImageTexture url='&quot;textures/panel.png&quot;'/></Appearance><Box size='%u 2 2'/></Shape></Scene></X3D>",
                scene_loads);
            reply_xml(client, body);
        } else if (strncmp(request, "GET /published/textures/panel.png ", sizeof("GET /published/textures/panel.png ") - 1) == 0) {
            if (strstr(request, "\r\nCache-Control: no-cache, no-store\r\n") == NULL) {
                reply(client, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                close(client);
                continue;
            }
            static const unsigned char image[] = {
                0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
                0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
                0x0c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x70, 0x74, 0x72, 0x06,
                0x00, 0x01, 0x8e, 0x00, 0xc7, 0xa2, 0x27, 0xb5, 0xb9, 0x00, 0x00, 0x00,
                0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
            };
            char header[128];
            snprintf(header, sizeof(header), "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                "Content-Length: %zu\r\nConnection: close\r\n\r\n", sizeof(image));
            reply(client, header);
            reply_bytes(client, (const char *)image, sizeof(image));
        } else if (strncmp(request, "GET /sphere.x3d ", sizeof("GET /sphere.x3d ") - 1) == 0) {
            reply_xml(client, "<X3D profile='Immersive' version='4.0'><Scene>"
                "<Shape><Sphere/></Shape><Inline url='&quot;missing.x3d&quot;'/></Scene></X3D>");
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
    assert_int_equal(sulfur_http_resolve_url(base, "//www.web3d.org/published/scene.x3d", &config, &url),
        SULFUR_STATUS_SUCCESS);
    assert_string_equal(url, "https://www.web3d.org/published/scene.x3d");
    free(url);
    const char *absolute = "https://www.web3d.org:443/published/scene.x3d?edition=3#entry";
    assert_int_equal(sulfur_http_resolve_url("local.x3d", absolute, &config, &url), SULFUR_STATUS_SUCCESS);
    assert_string_equal(url, "https://www.web3d.org/published/scene.x3d?edition=3");
    free(url);
    assert_int_equal(sulfur_http_resolve_url(NULL, absolute, &config, &url), SULFUR_STATUS_SUCCESS);
    free(url);
    assert_int_equal(sulfur_http_resolve_url("local.x3d", "relative.x3d", &config, &url), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(url);
    const char *blocked[] = {"http://www.web3d.org/image.png", "//outside.example/image.png", "file:///tmp/image.png",
        "https://user@www.web3d.org/image.png", "https://www.web3d.org:4430/image.png"};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); ++i) {
        assert_int_equal(sulfur_http_resolve_url(base, blocked[i], &config, &url), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(url);
    }
}

static sulfur_status open_local_scene(x3d_remote_scene *scene, const server *local, const char *path)
{
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/%s", local->port, path);
    return x3d_remote_open(scene, url);
}

static bool cancel_scene(void *user)
{
    unsigned *polls = user;
    return ++*polls > 2;
}

static void test_x3d_remote(void **state)
{
    x3d_remote_scene scene = {0};
    x3d_remote_http_config(&scene.http);
    scene.http.require_https = false;
    const char *hosts[] = {"127.0.0.1"};
    scene.http.allowed_hosts = hosts;
    scene.http.allowed_host_count = 1;

    assert_int_equal(open_local_scene(&scene, *state, "scene"), SULFUR_STATUS_SUCCESS);
    assert_non_null(strstr(sulfur_x3d_get_info(scene.document)->source, "/archive/root.x3d"));
    assert_int_equal(sulfur_x3d_get_scene_info(scene.model)->document_count, 2);
    assert_int_equal(sulfur_x3d_get_scene_info(scene.model)->unsupported_count, 0);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(scene.model);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(asset->material_image_count, 1);
    assert_int_equal(scene.external_requests, 4);
    const sulfur_x3d_scene_info *loaded = sulfur_x3d_get_scene_info(scene.model);
    assert_int_equal(loaded->diagnostic_count, 2);
    assert_true(loaded->diagnostics[0].recovered);
    assert_string_equal(loaded->diagnostics[0].reason, "HTTP 404");
    assert_non_null(strstr(loaded->diagnostics[0].effective_url, "/archive/absent.x3d"));
    assert_true(loaded->diagnostics[1].recovered);
    assert_non_null(strstr(loaded->diagnostics[1].effective_url, "/good"));
    assert_non_null(strstr(sulfur_x3d_get_document_source(scene.model, 1), "/published/panel.x3d"));
    x3d_remote_close(&scene);
    assert_null(scene.document);
    assert_null(scene.model);

    assert_int_equal(open_local_scene(&scene, *state, "sphere.x3d"), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(scene.model);
    assert_int_equal(info->document_count, 1);
    assert_int_equal(info->inline_failure_count, 1);
    assert_non_null(strstr(info->first_inline_failure.reason, "missing.x3d"));
    assert_int_equal(sulfur_x3d_get_scene(scene.model)->material_image_count, 0);
    assert_int_equal(scene.external_requests, 1);
    x3d_remote_close(&scene);

    assert_int_equal(open_local_scene(&scene, *state, "missing.x3d"), SULFUR_STATUS_TRANSFER_FAILED);
    assert_string_equal(scene.diagnostic.reason, "HTTP 404");
    assert_int_equal(open_local_scene(&scene, *state, "good"), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(scene.label, "Parsing failed");
    scene.http.transfer_timeout_ms = 30;
    scene.http.connect_timeout_ms = 20;
    assert_int_equal(open_local_scene(&scene, *state, "slow"), SULFUR_STATUS_TRANSFER_FAILED);
    assert_string_equal(scene.diagnostic.reason, "Request timed out");
    scene.http.transfer_timeout_ms = 1000;
    unsigned polls = 0;
    scene.cancelled = cancel_scene;
    scene.cancel_user = &polls;
    assert_int_equal(open_local_scene(&scene, *state, "slow"), SULFUR_STATUS_RESOURCE_BUSY);
    assert_null(scene.document);
    assert_null(scene.model);
}

static void test_x3d_remote_reload(void **state)
{
    x3d_remote_scene scene = {0};
    x3d_remote_http_config(&scene.http);
    scene.http.require_https = false;
    const char *hosts[] = {"127.0.0.1"};
    scene.http.allowed_hosts = hosts;
    scene.http.allowed_host_count = 1;
    const char *titles[] = {"Load 1", "Load 2"};
    for (unsigned i = 0; i < sizeof(titles)/sizeof(titles[0]); ++i) {
        assert_int_equal(open_local_scene(&scene, *state, "scene"), SULFUR_STATUS_SUCCESS);
        assert_string_equal(scene.label, "remote XML");
        assert_string_equal(sulfur_x3d_get_info(scene.document)->title, titles[i]);
        assert_int_equal(sulfur_x3d_get_scene_info(scene.model)->document_count, 2);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(scene.model);
        assert_int_equal(asset->material_image_count, 1);
        assert_int_equal(asset->mesh_count, 1);
        assert_float_equal(asset->meshes[0].geometry.bounds.box.max.x, .5f*(i+1), 0);
        assert_int_equal(scene.external_requests, 4);
        assert_int_equal(open_local_scene(&scene, *state, "scene"), SULFUR_STATUS_INVALID_ARGUMENT);
        x3d_remote_close(&scene);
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
        cmocka_unit_test_setup_teardown(test_x3d_remote, server_start, server_stop),
        cmocka_unit_test_setup_teardown(test_x3d_remote_reload, server_start, server_stop),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
