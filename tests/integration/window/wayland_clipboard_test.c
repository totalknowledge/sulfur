#define _GNU_SOURCE

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "input/input_internal.h"
#include "window/wayland_clipboard.h"

#include <wayland-server.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* A compositor with one client, one seat and a clipboard, driven from the test's own thread. */
typedef struct compositor {
    struct wl_display *display;
    struct wl_client *client;
    struct wl_resource *device;
    struct wl_resource *source;
    char *mimes[16];
    size_t mime_count;
    uint32_t serial;
    char received_mime[64];
    int received_fd;
} compositor;

typedef struct fixture {
    compositor server;
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_data_device_manager *manager;
    sulfur_wayland_clipboard *clipboard;
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    unsigned counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED + 1];
    char *data;
    size_t size;
} fixture;

static void destroy_resource(struct wl_client *client, struct wl_resource *resource)
{
    (void)client;
    wl_resource_destroy(resource);
}

static void offer_accept(struct wl_client *client, struct wl_resource *resource, uint32_t serial, const char *mime)
{
    (void)client;
    (void)resource;
    (void)serial;
    (void)mime;
}

static void offer_receive(struct wl_client *client, struct wl_resource *resource, const char *mime, int32_t fd)
{
    (void)client;
    compositor *server = wl_resource_get_user_data(resource);
    (void)strncpy(server->received_mime, mime, sizeof(server->received_mime) - 1U);
    server->received_fd = fd;
}

static void offer_finish(struct wl_client *client, struct wl_resource *resource)
{
    (void)client;
    (void)resource;
}

static void offer_actions(struct wl_client *client, struct wl_resource *resource, uint32_t actions, uint32_t preferred)
{
    (void)client;
    (void)resource;
    (void)actions;
    (void)preferred;
}

static const struct wl_data_offer_interface offer_implementation = {
    .accept = offer_accept, .receive = offer_receive, .destroy = destroy_resource,
    .finish = offer_finish, .set_actions = offer_actions,
};

static void send_selection(compositor *server, char *const *mimes, size_t count)
{
    struct wl_resource *offer = NULL;
    if (count != 0U) {
        offer = wl_resource_create(server->client, &wl_data_offer_interface, 3, 0U);
        assert_non_null(offer);
        wl_resource_set_implementation(offer, &offer_implementation, server, NULL);
        wl_data_device_send_data_offer(server->device, offer);
        for (size_t i = 0U; i < count; ++i) {
            wl_data_offer_send_offer(offer, mimes[i]);
        }
    }
    wl_data_device_send_selection(server->device, offer);
}

/* Another application copies something. */
static void copy_elsewhere(compositor *server, char *mime)
{
    if (server->source != NULL) {
        wl_data_source_send_cancelled(server->source);
        server->source = NULL;
    }
    send_selection(server, &mime, 1U);
}

static void source_offer(struct wl_client *client, struct wl_resource *resource, const char *mime)
{
    (void)client;
    compositor *server = wl_resource_get_user_data(resource);
    assert_true(server->mime_count < sizeof(server->mimes) / sizeof(*server->mimes));
    server->mimes[server->mime_count++] = strdup(mime);
}

static void source_actions(struct wl_client *client, struct wl_resource *resource, uint32_t actions)
{
    (void)client;
    (void)resource;
    (void)actions;
}

static const struct wl_data_source_interface source_implementation = {
    .offer = source_offer, .destroy = destroy_resource, .set_actions = source_actions,
};

static void source_destroyed(struct wl_resource *resource)
{
    compositor *server = wl_resource_get_user_data(resource);
    if (server->source == resource) {
        server->source = NULL;
        send_selection(server, NULL, 0U);
    }
}

static void device_start_drag(struct wl_client *client, struct wl_resource *resource, struct wl_resource *source,
    struct wl_resource *origin, struct wl_resource *icon, uint32_t serial)
{
    (void)client;
    (void)resource;
    (void)source;
    (void)origin;
    (void)icon;
    (void)serial;
}

static void device_set_selection(struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *source, uint32_t serial)
{
    (void)client;
    compositor *server = wl_resource_get_user_data(resource);
    if (server->source != NULL) {
        wl_data_source_send_cancelled(server->source);
    }
    server->source = source;
    server->serial = serial;
    send_selection(server, server->mimes, server->mime_count);
}

static const struct wl_data_device_interface device_implementation = {
    .start_drag = device_start_drag, .set_selection = device_set_selection, .release = destroy_resource,
};

static void manager_create_source(struct wl_client *client, struct wl_resource *resource, uint32_t id)
{
    compositor *server = wl_resource_get_user_data(resource);
    while (server->mime_count != 0U) {
        free(server->mimes[--server->mime_count]);
    }
    struct wl_resource *source = wl_resource_create(client, &wl_data_source_interface, 3, id);
    wl_resource_set_implementation(source, &source_implementation, server, source_destroyed);
}

static void device_destroyed(struct wl_resource *resource)
{
    ((compositor *)wl_resource_get_user_data(resource))->device = NULL;
}

static void manager_get_device(struct wl_client *client, struct wl_resource *resource, uint32_t id,
    struct wl_resource *seat)
{
    (void)seat;
    compositor *server = wl_resource_get_user_data(resource);
    server->device = wl_resource_create(client, &wl_data_device_interface, 3, id);
    wl_resource_set_implementation(server->device, &device_implementation, server, device_destroyed);
}

static const struct wl_data_device_manager_interface manager_implementation = {
    .create_data_source = manager_create_source, .get_data_device = manager_get_device,
};

static void bind_manager(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    struct wl_resource *manager = wl_resource_create(client, &wl_data_device_manager_interface, (int)version, id);
    wl_resource_set_implementation(manager, &manager_implementation, data, NULL);
}

static void bind_seat(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    static const struct wl_seat_interface implementation = {.release = destroy_resource};
    struct wl_resource *seat = wl_resource_create(client, &wl_seat_interface, (int)version, id);
    wl_resource_set_implementation(seat, &implementation, data, NULL);
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
    uint32_t version)
{
    fixture *test = data;
    if (strcmp(interface, wl_seat_interface.name) == 0) {
        test->seat = wl_registry_bind(registry, name, &wl_seat_interface, version);
    } else if (strcmp(interface, wl_data_device_manager_interface.name) == 0) {
        test->manager = wl_registry_bind(registry, name, &wl_data_device_manager_interface, version);
    }
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global, .global_remove = registry_remove,
};

static sulfur_event_flow observe(const void *payload, void *user)
{
    fixture *test = user;
    const sulfur_input_clipboard_event *event = payload;
    ++test->counts[event->kind];
    if (event->kind == SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE) {
        free(test->data);
        test->data = malloc(event->size + 1U);
        assert_non_null(test->data);
        if (event->size != 0U) {
            memcpy(test->data, event->data, event->size);
        }
        test->data[event->size] = '\0';
        test->size = event->size;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void pump(fixture *test)
{
    for (unsigned i = 0U; i < 4U; ++i) {
        assert_true(wl_display_flush(test->display) >= 0);
        assert_int_equal(wl_event_loop_dispatch(wl_display_get_event_loop(test->server.display), 0), 0);
        wl_display_flush_clients(test->server.display);
        struct pollfd readable = {.fd = wl_display_get_fd(test->display), .events = POLLIN};
        if (poll(&readable, 1U, 0) == 1) {
            assert_true(wl_display_dispatch(test->display) >= 0);
        }
        assert_int_equal(sulfur_event_loop_poll(test->loop), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_event_loop_dispatch(test->loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    }
}

static int set_up(void **state)
{
    fixture *test = calloc(1U, sizeof(*test));
    assert_non_null(test);
    *state = test;
    compositor *server = &test->server;
    server->received_fd = -1;
    server->display = wl_display_create();
    assert_non_null(server->display);
    assert_non_null(wl_global_create(server->display, &wl_seat_interface, 5, server, bind_seat));
    assert_non_null(wl_global_create(server->display, &wl_data_device_manager_interface, 3, server, bind_manager));
    int sockets[2];
    assert_int_equal(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets), 0);
    server->client = wl_client_create(server->display, sockets[0]);
    test->display = wl_display_connect_to_fd(sockets[1]);
    assert_non_null(server->client);
    assert_non_null(test->display);
    assert_int_equal(sulfur_event_context_create(NULL, &test->events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(test->events, NULL, &test->loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&test->input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(test->input, test->loop), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(test->events, &sulfur_input_clipboard_event_type, 0, observe, test,
        &subscription), SULFUR_STATUS_SUCCESS);
    test->registry = wl_display_get_registry(test->display);
    assert_int_equal(wl_registry_add_listener(test->registry, &registry_listener, test), 0);
    pump(test);
    assert_non_null(test->seat);
    assert_non_null(test->manager);
    assert_int_equal(sulfur_wayland_clipboard_create(test->manager, test->seat, &test->clipboard),
        SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_non_null(server->device);
    assert_int_equal(sulfur_wayland_clipboard_attach(test->clipboard, test->input, test->loop),
        SULFUR_STATUS_SUCCESS);
    sulfur_wayland_clipboard_set_focus(test->clipboard, true);
    return 0;
}

static int tear_down(void **state)
{
    fixture *test = *state;
    sulfur_wayland_clipboard_destroy(test->clipboard);
    pump(test);
    assert_null(test->server.source);
    assert_null(test->server.device);
    sulfur_input_context_destroy(test->input);
    sulfur_event_loop_destroy(test->loop);
    sulfur_event_context_destroy(test->events);
    wl_seat_destroy(test->seat);
    wl_registry_destroy(test->registry);
    wl_display_disconnect(test->display);
    wl_display_destroy_clients(test->server.display);
    wl_display_destroy(test->server.display);
    while (test->server.mime_count != 0U) {
        free(test->server.mimes[--test->server.mime_count]);
    }
    free(test->data);
    free(test);
    return 0;
}

static sulfur_status copy_text(fixture *test, const char *text, size_t size)
{
    return sulfur_input_clipboard_offer(test->input, 1U, NULL, 0U, SULFUR_CLIPBOARD_TEXT, text, size);
}

static bool advertises(const compositor *server, const char *mime)
{
    for (size_t i = 0U; i < server->mime_count; ++i) {
        if (strcmp(server->mimes[i], mime) == 0) {
            return true;
        }
    }
    return false;
}

static void copies_to_other_applications(void **state)
{
    fixture *test = *state;
    assert_int_equal(copy_text(test, "early", 5U), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_wayland_clipboard_note_serial(test->clipboard, 77U);

    /* More than a pipe holds, so that the write has to wait for the reader. */
    const char line[] = "h\xC3\xA9llo\n\xE6\x9D\xB1\xE4\xBA\xAC\r\n";
    const size_t size = 40000U * (sizeof(line) - 1U);
    char *text = malloc(size), *result = malloc(size);
    assert_non_null(text);
    assert_non_null(result);
    for (size_t i = 0U; i < size; ++i) {
        text[i] = line[i % (sizeof(line) - 1U)];
    }
    assert_int_equal(copy_text(test, text, size), SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_int_equal(test->server.serial, 77U);
    assert_true(advertises(&test->server, SULFUR_CLIPBOARD_TEXT));
    assert_true(advertises(&test->server, SULFUR_CLIPBOARD_PLAIN_TEXT));
    assert_true(advertises(&test->server, "UTF8_STRING"));

    int pipes[2];
    assert_int_equal(pipe2(pipes, O_CLOEXEC | O_NONBLOCK), 0);
    wl_data_source_send_send(test->server.source, "UTF8_STRING", pipes[1]);
    close(pipes[1]);
    size_t received = 0U;
    for (unsigned i = 0U; i < 1000U; ++i) {
        pump(test);
        const ssize_t count = read(pipes[0], result + received, size - received);
        if (count > 0) {
            received += (size_t)count;
        } else if (count == 0) {
            break;
        }
    }
    close(pipes[0]);
    assert_int_equal(received, size);
    assert_memory_equal(text, result, size);

    /* A reader that goes away must not end the process with SIGPIPE. */
    assert_int_equal(pipe2(pipes, O_CLOEXEC), 0);
    wl_data_source_send_send(test->server.source, SULFUR_CLIPBOARD_TEXT, pipes[1]);
    close(pipes[1]);
    pump(test);
    close(pipes[0]);
    pump(test);

    /* The compositor announces the application's own copy, which stays local. */
    sulfur_input_clipboard_request_id request = 0U;
    assert_int_equal(sulfur_input_clipboard_request(test->input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_int_equal(test->size, size);
    assert_int_equal(test->server.received_fd, -1);
    assert_int_equal(test->counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST], 0U);
    assert_int_equal(sulfur_input_clipboard_clear(test->input, 1U), SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_null(test->server.source);
    assert_int_equal(test->counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST], 1U);
    free(text);
    free(result);
}

static sulfur_input_clipboard_request_id begin_paste(fixture *test)
{
    sulfur_input_clipboard_request_id request = 0U;
    test->server.received_fd = -1;
    assert_int_equal(sulfur_input_clipboard_request(test->input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_true(test->server.received_fd >= 0);
    return request;
}

static sulfur_input_clipboard_status request_status(fixture *test, sulfur_input_clipboard_request_id request)
{
    sulfur_input_clipboard_status status;
    assert_int_equal(sulfur_input_clipboard_get_status(test->input, request, &status), SULFUR_STATUS_SUCCESS);
    return status;
}

static void pastes_from_other_applications(void **state)
{
    fixture *test = *state;
    sulfur_wayland_clipboard_note_serial(test->clipboard, 5U);
    assert_int_equal(copy_text(test, "mine", 4U), SULFUR_STATUS_SUCCESS);
    pump(test);
    copy_elsewhere(&test->server, "UTF8_STRING");
    pump(test);
    assert_int_equal(test->counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST], 1U);
    bool available = false;
    const char *mimes[4] = {0};
    size_t count = 0U;
    assert_int_equal(sulfur_input_clipboard_query(test->input, 1U, &available, mimes, 4U, &count),
        SULFUR_STATUS_SUCCESS);
    assert_true(available);
    assert_int_equal(count, 2U);
    assert_string_equal(mimes[0], SULFUR_CLIPBOARD_TEXT);

    /* A slow application leaves the loop running. */
    const char text[] = "one\n\xE4\xBA\x8C\n";
    sulfur_input_clipboard_request_id request = begin_paste(test);
    assert_string_equal(test->server.received_mime, "UTF8_STRING");
    assert_int_equal(write(test->server.received_fd, text, 5U), 5);
    pump(test);
    assert_int_equal(request_status(test, request), SULFUR_INPUT_CLIPBOARD_PENDING);
    assert_int_equal(write(test->server.received_fd, text + 5, sizeof(text) - 6U), (int)sizeof(text) - 6);
    close(test->server.received_fd);
    pump(test);
    assert_int_equal(request_status(test, request), SULFUR_INPUT_CLIPBOARD_COMPLETE);
    assert_string_equal(test->data, text);

    assert_int_equal(sulfur_input_clipboard_set_limits(test->input, 4U, 4U, 64U, 20000000U), SULFUR_STATUS_SUCCESS);
    request = begin_paste(test);
    assert_int_equal(write(test->server.received_fd, "large", 5U), 5);
    pump(test);
    close(test->server.received_fd);
    assert_int_equal(request_status(test, request), SULFUR_INPUT_CLIPBOARD_FAILED);

    request = begin_paste(test);
    usleep(30000U);
    pump(test);
    close(test->server.received_fd);
    assert_int_equal(request_status(test, request), SULFUR_INPUT_CLIPBOARD_FAILED);
    assert_int_equal(test->counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_FAILED], 2U);

    request = begin_paste(test);
    assert_int_equal(sulfur_input_clipboard_cancel(test->input, request), SULFUR_STATUS_SUCCESS);
    pump(test);
    close(test->server.received_fd);
    assert_int_equal(request_status(test, request), SULFUR_INPUT_CLIPBOARD_CANCELLED);

    sulfur_wayland_clipboard_set_focus(test->clipboard, false);
    assert_int_equal(sulfur_input_clipboard_request(test->input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_wayland_clipboard_set_focus(test->clipboard, true);

    /* A transfer still pending at teardown is cancelled. */
    assert_int_equal(sulfur_input_clipboard_set_limits(test->input, 64U, 4U, 64U, 1000000000U), SULFUR_STATUS_SUCCESS);
    (void)begin_paste(test);
    close(test->server.received_fd);
}

static void follows_the_compositor(void **state)
{
    fixture *test = *state;
    sulfur_wayland_clipboard_note_serial(test->clipboard, 5U);
    assert_int_equal(copy_text(test, "mine", 4U), SULFUR_STATUS_SUCCESS);
    /* This selection was on its way before the copy. The compositor then confirms the copy. */
    char *plain = "text/plain";
    send_selection(&test->server, &plain, 1U);
    pump(test);
    sulfur_input_clipboard_request_id request = 0U;
    assert_int_equal(sulfur_input_clipboard_request(test->input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    pump(test);
    assert_string_equal(test->data, "mine");

    copy_elsewhere(&test->server, plain);
    pump(test);
    send_selection(&test->server, NULL, 0U);
    pump(test);
    bool available = true;
    size_t count = 1U;
    assert_int_equal(sulfur_input_clipboard_query(test->input, 1U, &available, NULL, 0U, &count),
        SULFUR_STATUS_SUCCESS);
    assert_false(available);
    assert_int_equal(count, 0U);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(copies_to_other_applications, set_up, tear_down),
        cmocka_unit_test_setup_teardown(pastes_from_other_applications, set_up, tear_down),
        cmocka_unit_test_setup_teardown(follows_the_compositor, set_up, tear_down),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
