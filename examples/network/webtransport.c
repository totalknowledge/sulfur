#include <stdio.h>
#include <string.h>
#include <sulfur/webtransport.h>

typedef struct example {
    sulfur_webtransport_endpoint *client, *server;
    sulfur_event_loop *loop;
    sulfur_webtransport_diagnostic diagnostic;
} example;

static bool pump(example *app)
{
    if (app->loop != NULL) {
        return sulfur_event_loop_wait_timeout(app->loop, 2000000) == SULFUR_STATUS_SUCCESS &&
            sulfur_event_loop_dispatch(app->loop, 0, NULL) == SULFUR_STATUS_SUCCESS;
    }
    return sulfur_webtransport_endpoint_poll(app->client, 1, &app->diagnostic) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_endpoint_poll(app->server, 1, &app->diagnostic) == SULFUR_STATUS_SUCCESS;
}

static bool send_stream(sulfur_webtransport_stream *stream, const char *message)
{
    const size_t size = strlen(message);
    size_t written;
    return sulfur_webtransport_stream_write(stream, message, size, &written) == SULFUR_STATUS_SUCCESS &&
        written == size && sulfur_webtransport_stream_finish(stream) == SULFUR_STATUS_SUCCESS;
}

static bool read_stream(example *app, sulfur_webtransport_stream *stream, const char *message)
{
    char data[32];
    size_t length = 0;
    for (unsigned i = 0; i < 1000; ++i) {
        size_t read;
        sulfur_status status = sulfur_webtransport_stream_read(stream, data + length, sizeof(data) - length, &read);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (read == 0) {
                return length == strlen(message) && memcmp(message, data, length) == 0;
            }
            length += read;
            if (length == sizeof(data)) {
                return false;
            }
        } else if (status != SULFUR_STATUS_RESOURCE_BUSY || !pump(app)) {
            break;
        }
    }
    return false;
}

static bool exchange_stream(example *app, sulfur_webtransport_session *sender,
    sulfur_webtransport_session *receiver, sulfur_webtransport_direction direction)
{
    sulfur_webtransport_stream *outgoing = NULL, *incoming = NULL;
    bool success = sulfur_webtransport_stream_open(sender, direction, &outgoing) == SULFUR_STATUS_SUCCESS &&
        send_stream(outgoing, "request");
    if (success) {
        for (unsigned i = 0; i < 1000 && pump(app); ++i) {
            if (sulfur_webtransport_stream_accept(receiver, &incoming) != SULFUR_STATUS_RESOURCE_BUSY) {
                break;
            }
        }
        success = incoming != NULL && read_stream(app, incoming, "request");
        if (success && direction == SULFUR_WEBTRANSPORT_BIDIRECTIONAL) {
            success = send_stream(incoming, "reply") && read_stream(app, outgoing, "reply");
        }
    }
    sulfur_webtransport_stream_destroy(incoming);
    sulfur_webtransport_stream_destroy(outgoing);
    return success;
}

static bool exchange_datagram(example *app, sulfur_webtransport_session *sender,
    sulfur_webtransport_session *receiver)
{
    const uint8_t payload[] = {0, 28, 255};
    if (sulfur_webtransport_datagram_send(sender, payload, sizeof(payload)) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    for (unsigned i = 0; i < 1000 && pump(app); ++i) {
        uint8_t data[sizeof(payload)];
        size_t size;
        sulfur_status status = sulfur_webtransport_datagram_receive(receiver, data, sizeof(data), &size);
        if (status == SULFUR_STATUS_SUCCESS) {
            return size == sizeof(payload) && memcmp(data, payload, size) == 0;
        }
        if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            break;
        }
    }
    return false;
}

static bool run(example *app)
{
    sulfur_webtransport_session *client = NULL, *server = NULL;
    if (sulfur_webtransport_connect(app->client, "localhost", sulfur_webtransport_endpoint_port(app->server),
        "/demo", &client, &app->diagnostic) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    for (unsigned i = 0; i < 1000 && pump(app); ++i) {
        if (sulfur_webtransport_session_state(client, &app->diagnostic) != SULFUR_WEBTRANSPORT_CONNECTING) {
            sulfur_webtransport_accept(app->server, &server);
            break;
        }
    }
    bool success = server != NULL &&
        exchange_stream(app, client, server, SULFUR_WEBTRANSPORT_BIDIRECTIONAL) &&
        exchange_stream(app, server, client, SULFUR_WEBTRANSPORT_UNIDIRECTIONAL) &&
        exchange_datagram(app, client, server) && exchange_datagram(app, server, client) &&
        sulfur_webtransport_session_shutdown(client, 0, "demo complete") == SULFUR_STATUS_SUCCESS;
    if (success) {
        for (unsigned i = 0; i < 1000 && pump(app); ++i) {
            if (sulfur_webtransport_session_state(server, &app->diagnostic) != SULFUR_WEBTRANSPORT_OPEN) {
                break;
            }
        }
        uint32_t code;
        const char *reason;
        success = sulfur_webtransport_session_close_info(server, &code, &reason) == SULFUR_STATUS_SUCCESS &&
            code == 0 && strcmp(reason, "demo complete") == 0;
    }
    sulfur_webtransport_session_destroy(server);
    sulfur_webtransport_session_destroy(client);
    return success;
}

int main(int argc, char **argv)
{
    const bool events = argc == 5 && strcmp(argv[4], "--events") == 0;
    if (argc != 4 && !events) {
        fprintf(stderr, "Usage: %s CA.pem server.pem server.key [--events]\n", argv[0]);
        return 2;
    }
    example app = {0};
    const sulfur_webtransport_config server = {
        .bind_address = "0.0.0.0", .max_sessions = 1, .certificate_file = argv[2], .private_key_file = argv[3],
        .server_path = "/demo", .allow_native_clients = true,
    };
    const sulfur_webtransport_config client = {.max_sessions = 1, .ca_file = argv[1]};
    sulfur_event_context *context = NULL;
    bool success = sulfur_webtransport_endpoint_create(&server, &app.server, &app.diagnostic) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_endpoint_create(&client, &app.client, &app.diagnostic) == SULFUR_STATUS_SUCCESS;
    if (success && events) {
        success = sulfur_event_context_create(NULL, &context) == SULFUR_STATUS_SUCCESS &&
            sulfur_event_loop_create(context, NULL, &app.loop) == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_endpoint_attach(app.server, app.loop) == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_endpoint_attach(app.client, app.loop) == SULFUR_STATUS_SUCCESS;
    }
    success = success && run(&app);
    sulfur_webtransport_endpoint_destroy(app.client);
    sulfur_webtransport_endpoint_destroy(app.server);
    sulfur_event_loop_destroy(app.loop);
    sulfur_event_context_destroy(context);
    if (!success) {
        fprintf(stderr, "WebTransport exchange failed. %s\n", app.diagnostic.message);
        return 1;
    }
    puts("Verified bidirectional and unidirectional streams, datagrams in both directions, and graceful shutdown.");
    return 0;
}
