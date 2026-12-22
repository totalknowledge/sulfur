#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#include <stdio.h>
#include <string.h>
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <sulfur/format/audio/opus_webtransport.h>
#endif
#include <sulfur/webtransport.h>

typedef struct example {
    sulfur_webtransport_endpoint *client, *server;
    sulfur_event_loop *loop;
    sulfur_webtransport_diagnostic diagnostic;
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
    unsigned audio_packets;
#endif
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

#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
enum { AUDIO_FRAMES = 480 };

static uint64_t monotonic_ns(void)
{
    struct timespec stamp;
    if (sulfur_monotonic_time(&stamp) != 0) {
        return 0;
    }
    return (uint64_t)stamp.tv_sec * 1000000000 + (uint64_t)stamp.tv_nsec;
}

static bool audio_control(example *app, sulfur_audio_opus_webtransport *bridge, sulfur_audio_opus_control_kind kind,
    sulfur_audio_opus_control *message)
{
    for (unsigned i = 0; i < 1000; ++i) {
        const sulfur_status status = sulfur_audio_opus_webtransport_control_receive(bridge, message);
        if (status == SULFUR_STATUS_SUCCESS) {
            return message->kind == kind;
        }
        if (status != SULFUR_STATUS_RESOURCE_BUSY || !pump(app)) {
            break;
        }
    }
    return false;
}

static bool audio_receive(example *app, sulfur_audio_opus_webtransport *bridges[2])
{
    size_t received[2] = {0};
    for (unsigned i = 0; i < 1000 && pump(app); ++i) {
        for (unsigned side = 0; side < 2; ++side) {
            size_t routed, discarded;
            if (sulfur_audio_opus_webtransport_receive(bridges[side], 4, &routed, &discarded) != SULFUR_STATUS_SUCCESS ||
                discarded != 0) {
                return false;
            }
            received[side] += routed;
        }
        if (received[0] == 1 && received[1] == 1) {
            return true;
        }
    }
    return false;
}

static bool audio_packets(example *app, sulfur_audio_opus_webtransport *bridge[2], sulfur_audio_opus_sender *sender[2],
    sulfur_audio_renderer *renderer[2])
{
    float mono[AUDIO_FRAMES], stereo[2][AUDIO_FRAMES + 32];
    const sulfur_audio_buffer_view input = {.format = {.sample_rate = 48000, .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .channel_count = 1, .layout = SULFUR_AUDIO_INTERLEAVED, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .frames = AUDIO_FRAMES, .planes = {mono}};
    sulfur_audio_buffer_view output = {.format = {.sample_rate = 48000, .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .channel_count = 2, .layout = SULFUR_AUDIO_PLANAR,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {stereo[0], stereo[1]}};
    uint64_t render_frame[2] = {0};
    float peak = 0.0f;
    const uint64_t start = monotonic_ns();
    for (unsigned packet = 0; packet < app->audio_packets; ++packet) {
        const uint64_t media_frame = (uint64_t)packet * AUDIO_FRAMES;
        for (size_t frame = 0; frame < AUDIO_FRAMES; ++frame) {
            mono[frame] = 0.2f * sinf((float)((media_frame + frame) % 120) * 0.05235988f);
        }
        for (unsigned side = 0; side < 2; ++side) {
            const sulfur_vec3d position = {side == 0 ? -0.5 : 0.5, 0.0, -1.0};
            if (sulfur_audio_opus_webtransport_send(bridge[side], sender[side], media_frame, &input, &position,
                500, NULL) != SULFUR_STATUS_SUCCESS) {
                return false;
            }
        }
        if (!audio_receive(app, bridge)) {
            return false;
        }
        for (unsigned side = 0; side < 2; ++side) {
            const sulfur_audio_clock playback = {.timed = true, .sample_rate = 48000,
                .frame = render_frame[side], .monotonic_ns = monotonic_ns()};
            sulfur_audio_opus_playout playout;
            size_t frames;
            if (sulfur_audio_opus_webtransport_playout(bridge[side], 1, &playback, playback.frame, &playout, &frames) !=
                SULFUR_STATUS_SUCCESS || playout.media_frame != media_frame || playout.kind != SULFUR_AUDIO_OPUS_RECEIVED) {
                return false;
            }
            output.frames = frames;
            if (sulfur_audio_renderer_render(renderer[side], render_frame[side], &output) != SULFUR_STATUS_SUCCESS) {
                return false;
            }
            render_frame[side] += frames;
            for (unsigned channel = 0; channel < 2; ++channel) {
                for (size_t i = 0; i < frames; ++i) {
                    peak = fmaxf(peak, fabsf(stereo[channel][i]));
                }
            }
        }
    }
    const uint64_t elapsed = monotonic_ns() - start;
    if (peak <= 0.0f || elapsed == 0) {
        return false;
    }
    printf("Bidirectional Opus loopback: %u packets, %llu stereo frames, peak %.3f, %.0f packets/s.\n",
        app->audio_packets * 2, (unsigned long long)(render_frame[0] + render_frame[1]),
        (double)peak, app->audio_packets * 2.0 * 1e9 / (double)elapsed);
    return true;
}

static bool exchange_audio(example *app, sulfur_webtransport_session *client, sulfur_webtransport_session *server)
{
    sulfur_webtransport_stream *control[2] = {NULL};
    sulfur_audio_opus_webtransport *bridge[2] = {NULL};
    sulfur_audio_opus_sender *sender[2] = {NULL};
    sulfur_audio_opus_receiver *receiver[2] = {NULL};
    sulfur_audio_renderer *renderer[2] = {NULL};
    bool success = false;
    const sulfur_audio_opus_webtransport_configuration config = {
        .max_tracks = 2, .min_version = 1, .max_version = 1, .positional = true, .voice = true,
    };
    if (sulfur_webtransport_stream_open(client, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &control[0]) != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    for (unsigned i = 0; i < 1000 && pump(app); ++i) {
        if (sulfur_webtransport_stream_accept(server, &control[1]) != SULFUR_STATUS_RESOURCE_BUSY) {
            break;
        }
    }
    if (control[1] == NULL ||
        sulfur_audio_opus_webtransport_create_negotiated(client, control[0], &config, &bridge[0]) != SULFUR_STATUS_SUCCESS ||
        sulfur_audio_opus_webtransport_create_negotiated(server, control[1], &config, &bridge[1]) != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    const sulfur_audio_opus_stream_description desc = {.stream_id = 1, .channel_count = 1, .packet_frames = AUDIO_FRAMES, .positional = true};
    const sulfur_audio_opus_sender_options options = {.voice = true, .expected_loss_percent = 10};
    sulfur_audio_opus_control message;
    for (unsigned side = 0; side < 2; ++side) {
        if (!audio_control(app, bridge[side], SULFUR_AUDIO_OPUS_CONTROL_HELLO, &message) ||
            sulfur_audio_opus_sender_create(&desc, &options, &sender[side]) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_opus_webtransport_offer(bridge[side], sender[side]) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
    }
    sulfur_audio_layout layout;
    if (sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &layout) != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    for (unsigned side = 0; side < 2; ++side) {
        if (!audio_control(app, bridge[side], SULFUR_AUDIO_OPUS_CONTROL_OFFER, &message) ||
            sulfur_audio_opus_receiver_create(&message.stream, 0, &receiver[side]) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_opus_webtransport_bind(bridge[side], message.stream.stream_id, receiver[side]) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_renderer_create(&layout, 48000, 1, &renderer[side]) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_renderer_add(renderer[side], sulfur_audio_opus_receiver_element(receiver[side])) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
        message.kind = SULFUR_AUDIO_OPUS_CONTROL_ACCEPT;
        if (sulfur_audio_opus_webtransport_control_send(bridge[side], &message) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
    }
    for (unsigned side = 0; side < 2; ++side) {
        const sulfur_audio_clock clock = {.timed = true, .sample_rate = 48000, .monotonic_ns = monotonic_ns()};
        if (!audio_control(app, bridge[side], SULFUR_AUDIO_OPUS_CONTROL_ACCEPT, &message) ||
            sulfur_audio_opus_webtransport_publish_clock(bridge[side], 1, &clock) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
    }
    for (unsigned side = 0; side < 2; ++side) {
        if (!audio_control(app, bridge[side], SULFUR_AUDIO_OPUS_CONTROL_CLOCK, &message)) {
            goto cleanup;
        }
    }
    success = audio_packets(app, bridge, sender, renderer);
    if (success) {
        const sulfur_audio_opus_control stop = {.kind = SULFUR_AUDIO_OPUS_CONTROL_STOP, .stream.stream_id = 1};
        success = sulfur_audio_opus_webtransport_control_send(bridge[0], &stop) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_control_send(bridge[1], &stop) == SULFUR_STATUS_SUCCESS &&
            audio_control(app, bridge[0], SULFUR_AUDIO_OPUS_CONTROL_STOP, &message) &&
            audio_control(app, bridge[1], SULFUR_AUDIO_OPUS_CONTROL_STOP, &message);
    }
cleanup:
    for (unsigned side = 0; side < 2; ++side) {
        sulfur_audio_opus_webtransport_destroy(bridge[side]);
        sulfur_audio_renderer_destroy(renderer[side]);
        sulfur_audio_opus_receiver_destroy(receiver[side]);
        sulfur_audio_opus_sender_destroy(sender[side]);
        if (control[side] != NULL && success) {
            success = sulfur_webtransport_stream_finish(control[side]) == SULFUR_STATUS_SUCCESS;
        }
    }
    if (success) {
        success = read_stream(app, control[0], "") && read_stream(app, control[1], "");
    }
    sulfur_webtransport_stream_destroy(control[0]);
    sulfur_webtransport_stream_destroy(control[1]);
    return success;
}
#endif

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
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
        exchange_audio(app, client, server) &&
#endif
        sulfur_webtransport_session_shutdown(client, 0, "demo complete") == SULFUR_STATUS_SUCCESS;
    if (success) {
        for (unsigned i = 0; i < 1000 && pump(app); ++i) {
            if (sulfur_webtransport_session_state(server, &app->diagnostic) != SULFUR_WEBTRANSPORT_OPEN) {
                break;
            }
        }
        uint32_t code;
        const char *reason;
        success = sulfur_webtransport_session_close_information(server, &code, &reason) == SULFUR_STATUS_SUCCESS &&
            code == 0 && strcmp(reason, "demo complete") == 0;
    }
    sulfur_webtransport_session_destroy(server);
    sulfur_webtransport_session_destroy(client);
    return success;
}

int main(int argc, char **argv)
{
    bool events = false;
    example app = {0};
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
    app.audio_packets = 32;
#endif
    int arg = 4;
    for (; arg < argc; ++arg) {
        if (strcmp(argv[arg], "--events") == 0) {
            events = true;
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
        } else if (strcmp(argv[arg], "--packets") == 0 && arg + 1 < argc) {
            char *end;
            unsigned long value = strtoul(argv[++arg], &end, 10);
            if (*end != '\0' || value == 0 || value > 1000000) {
                break;
            }
            app.audio_packets = (unsigned)value;
#endif
        } else {
            break;
        }
    }
    if (argc < 4 || arg < argc) {
        fprintf(stderr, "Usage: %s CA.pem server.pem server.key [--events]"
#ifdef SULFUR_WEBTRANSPORT_EXAMPLE_AUDIO
            " [--packets N]"
#endif
            "\n", argv[0]);
        return 2;
    }
    const sulfur_webtransport_configuration server = {
        .bind_address = "0.0.0.0", .max_sessions = 1, .certificate_file = argv[2], .private_key_file = argv[3],
        .server_path = "/demo", .allow_native_clients = true,
    };
    const sulfur_webtransport_configuration client = {.max_sessions = 1, .ca_file = argv[1]};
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
