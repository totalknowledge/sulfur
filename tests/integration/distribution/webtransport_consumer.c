#define _POSIX_C_SOURCE 200809L
#include <sulfur/webtransport.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef SULFUR_WEBTRANSPORT_TEST_AUDIO
#include <sulfur/format/audio/opus_webtransport.h>
#endif

#ifdef SULFUR_WEBTRANSPORT_TEST_AUDIO
static void pause_milliseconds(unsigned milliseconds)
{
#ifdef _WIN32
    Sleep(milliseconds);
#else
    const struct timespec pause = {.tv_nsec = (long)milliseconds * 1000000L};
    (void)nanosleep(&pause, NULL);
#endif
}

static int read_monotonic_clock(struct timespec *now)
{
#ifdef _WIN32
    LARGE_INTEGER counter;
    LARGE_INTEGER frequency;
    if (!QueryPerformanceCounter(&counter) || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart == 0) {
        return -1;
    }
    now->tv_sec = (time_t)(counter.QuadPart / frequency.QuadPart);
    now->tv_nsec = (long)((counter.QuadPart % frequency.QuadPart) * 1000000000LL / frequency.QuadPart);
    return 0;
#else
    return clock_gettime(CLOCK_MONOTONIC, now);
#endif
}
#endif

static int set_environment(const char *name, const char *value)
{
#ifdef _WIN32
    return _putenv_s(name, value);
#else
    return setenv(name, value, 1);
#endif
}

static void check(bool condition, const char *what, const sulfur_webtransport_diagnostic *diagnostic)
{
    if (!condition) {
        fprintf(stderr, "%s: %s\n", what, diagnostic == NULL ? "" : diagnostic->message);
        exit(1);
    }
}

static void pump(sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server)
{
    sulfur_webtransport_diagnostic diagnostic;
    check(sulfur_webtransport_endpoint_poll(client, 1, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "poll client", &diagnostic);
    if (server) check(sulfur_webtransport_endpoint_poll(server, 1, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "poll server", &diagnostic);
}

static sulfur_webtransport_stream *accept_stream(sulfur_webtransport_session *session,
    sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server)
{
    sulfur_webtransport_stream *stream = NULL;
    for (unsigned i = 0; i < 400 && sulfur_webtransport_stream_accept(session, &stream) == SULFUR_STATUS_RESOURCE_BUSY; ++i) {
        pump(client, server);
    }
    check(stream != NULL, "accept stream", NULL);
    return stream;
}

static void stream_bytes(sulfur_webtransport_stream *stream, const uint8_t *expected, size_t size,
    sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server)
{
    size_t offset = 0;
    for (unsigned i = 0; i < 800; ++i) {
        uint8_t bytes[19];
        size_t read = 0;
        sulfur_status status = sulfur_webtransport_stream_read(stream, bytes, sizeof(bytes), &read);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (read == 0) {
                check(offset == size, "stream ends after exact byte count", NULL);
                return;
            }
            check(read <= size - offset && memcmp(bytes, expected + offset, read) == 0, "compare stream bytes", NULL);
            offset += read;
        } else {
            check(status == SULFUR_STATUS_RESOURCE_BUSY, "stream read waits or succeeds", NULL);
            pump(client, server);
        }
    }
    check(false, "stream did not finish", NULL);
}

static void stream_round_trip(sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server,
    sulfur_webtransport_session *left, sulfur_webtransport_session *right)
{
    const uint8_t binary[] = {0, 2, 255, 7, 0};
    sulfur_webtransport_stream *outgoing[2][2], *incoming[2][2] = {{NULL}};
    const size_t count = sizeof(binary);
    for (unsigned side = 0; side < 2; ++side) {
        sulfur_webtransport_session *origin = side == 0 ? left : right;
        for (unsigned kind = 0; kind < 2; ++kind) {
            check(sulfur_webtransport_stream_open(origin, (sulfur_webtransport_direction)kind,
                &outgoing[side][kind]) == SULFUR_STATUS_SUCCESS, "open stream", NULL);
            size_t written;
            check(sulfur_webtransport_stream_write(outgoing[side][kind], binary, count, &written) == SULFUR_STATUS_SUCCESS &&
                written == count, "write binary stream payload", NULL);
            check(sulfur_webtransport_stream_finish(outgoing[side][kind]) == SULFUR_STATUS_SUCCESS, "finish send", NULL);
        }
    }
    for (unsigned side = 0; side < 2; ++side) {
        for (unsigned i = 0; i < 2; ++i) {
            sulfur_webtransport_stream *stream = accept_stream(side == 0 ? right : left, client, server);
            sulfur_webtransport_stream_information info, original;
            check(sulfur_webtransport_stream_get_information(stream, &info) == SULFUR_STATUS_SUCCESS && info.incoming,
                "incoming stream info", NULL);
            const unsigned kind = info.direction;
            check(incoming[side][kind] == NULL, "distinct streams", NULL);
            incoming[side][kind] = stream;
            check(sulfur_webtransport_stream_get_information(outgoing[side][kind], &original) == SULFUR_STATUS_SUCCESS &&
                original.id == info.id, "stream identity matches", NULL);
            stream_bytes(stream, binary, count, client, server);
            size_t written;
            sulfur_status status = sulfur_webtransport_stream_write(stream, binary, count, &written);
            if (kind == SULFUR_WEBTRANSPORT_BIDIRECTIONAL) {
                check(status == SULFUR_STATUS_SUCCESS && written == count &&
                    sulfur_webtransport_stream_finish(stream) == SULFUR_STATUS_SUCCESS, "write independent reverse half", NULL);
                stream_bytes(outgoing[side][kind], binary, count, client, server);
            } else {
                uint8_t byte;
                size_t read;
                check(status == SULFUR_STATUS_UNSUPPORTED &&
                    sulfur_webtransport_stream_read(outgoing[side][kind], &byte, 1, &read) == SULFUR_STATUS_UNSUPPORTED,
                    "enforce unidirectional capabilities", NULL);
            }
            sulfur_webtransport_stream_destroy(stream);
            sulfur_webtransport_stream_destroy(outgoing[side][kind]);
        }
    }
    sulfur_webtransport_stream *sending;
    check(sulfur_webtransport_stream_open(left, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &sending) == SULFUR_STATUS_SUCCESS,
        "open header-only stream", NULL);
    sulfur_webtransport_stream *receiving = accept_stream(right, client, server);
    check(sulfur_webtransport_stream_reset(sending, 73) == SULFUR_STATUS_SUCCESS, "reset stream", NULL);
    sulfur_webtransport_stream_information info;
    for (unsigned i = 0; i < 400; ++i) {
        sulfur_webtransport_stream_get_information(receiving, &info);
        if (info.receive != SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            break;
        }
        pump(client, server);
    }
    check(info.receive == SULFUR_WEBTRANSPORT_STREAM_RESET && info.receive_error == 73, "receive application reset code", NULL);
    check(sulfur_webtransport_stream_cancel(sending, 74) == SULFUR_STATUS_SUCCESS, "cancel receive half", NULL);
    for (unsigned i = 0; i < 400; ++i) {
        sulfur_webtransport_stream_get_information(receiving, &info);
        if (info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            break;
        }
        pump(client, server);
    }
    check(info.send == SULFUR_WEBTRANSPORT_STREAM_RESET && info.send_error == 74 &&
        sulfur_webtransport_stream_get_information(sending, &info) == SULFUR_STATUS_SUCCESS &&
        info.receive == SULFUR_WEBTRANSPORT_STREAM_CANCELLED && info.receive_error == 74, "preserve cancellation codes", NULL);
    sulfur_webtransport_stream_destroy(sending);
    sulfur_webtransport_stream_destroy(receiving);
}

static void datagram_round_trip(sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server,
    sulfur_webtransport_session *left, sulfur_webtransport_session *right)
{
    const uint8_t bytes[] = {0, 33, 255, 8, 12};
    for (unsigned side = 0; side < 2; ++side) {
        sulfur_webtransport_session *send = side == 0 ? left : right;
        sulfur_webtransport_session *receive = side == 0 ? right : left;
        uint8_t buffer[10];
        size_t size;
        size_t limit = sulfur_webtransport_datagram_max_payload(send);
        check(limit >= sizeof(bytes) &&
            sulfur_webtransport_datagram_send(send, bytes, limit + 1) == SULFUR_STATUS_INVALID_RANGE,
            "reject oversize datagram", NULL);
        check(sulfur_webtransport_datagram_send(send, bytes, sizeof(bytes)) == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_datagram_send(send, NULL, 0) == SULFUR_STATUS_SUCCESS,
            "queue independent binary and empty datagrams", NULL);
        bool seen_payload = false, seen_empty = false;
        for (unsigned i = 0; i < 400 && (!seen_payload || !seen_empty); ++i) {
            pump(client, server);
            sulfur_status status = sulfur_webtransport_datagram_receive(receive, buffer, 1, &size);
            if (status == SULFUR_STATUS_INVALID_RANGE) {
                check(!seen_payload && size == sizeof(bytes) &&
                    sulfur_webtransport_datagram_receive(receive, buffer, sizeof(buffer), &size) == SULFUR_STATUS_SUCCESS &&
                    size == sizeof(bytes) && memcmp(buffer, bytes, size) == 0, "receive full datagram after short read", NULL);
                seen_payload = true;
            } else if (status == SULFUR_STATUS_SUCCESS) {
                check(!seen_empty && size == 0, "preserve empty datagram boundary", NULL);
                seen_empty = true;
            } else {
                check(status == SULFUR_STATUS_RESOURCE_BUSY, "no currently available datagram", NULL);
            }
        }
        check(seen_payload && seen_empty, "receive both datagrams", NULL);
    }
}

static sulfur_event_flow on_webtransport(const void *data, void *user)
{
    const sulfur_webtransport_event *event = data;
    uint32_t *seen = user;
    check(event->endpoint_id != 0, "event identifies endpoint", NULL);
    *seen |= 1U << event->kind;
    return SULFUR_EVENT_CONTINUE;
}

static void event_tick(sulfur_event_loop *loop)
{
    check(sulfur_event_loop_wait_timeout(loop, 2000000) == SULFUR_STATUS_SUCCESS &&
        sulfur_event_loop_dispatch(loop, 0, NULL) == SULFUR_STATUS_SUCCESS, "drive Event Loop", NULL);
}

static bool authorize(const sulfur_webtransport_session_request *request, void *user)
{
    unsigned *count = user;
    ++*count;
    return request->path_size == sizeof("/session?allow") - 1 &&
        memcmp(request->path, "/session?allow", request->path_size) == 0;
}

static void constrained_transport(const sulfur_webtransport_configuration *config, const char *ca)
{
    uint32_t seen = 0;
    unsigned attempts = 0;
    const sulfur_webtransport_options options = {
        .limits = {.max_streams = 2, .stream_send_bytes = 256, .stream_receive_bytes = 1024,
            .session_bytes = 4096, .endpoint_bytes = 16384, .incoming_datagrams = 2, .outgoing_datagrams = 4,
            .connect_timeout_ms = 100, .idle_timeout_ms = 3000, .shutdown_timeout_ms = 50},
        .authorize = authorize, .authorize_user = &attempts,
    };
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_event_subscription subscription;
    const sulfur_event_configuration event_config = {.queue_capacity = 2};
    check(sulfur_event_context_create(&event_config, &events) == SULFUR_STATUS_SUCCESS &&
        sulfur_event_loop_create(events, NULL, &loop) == SULFUR_STATUS_SUCCESS &&
        sulfur_event_on(events, &sulfur_webtransport_event_type, 0, on_webtransport, &seen,
            &subscription) == SULFUR_STATUS_SUCCESS, "create bounded Event Loop", NULL);
    sulfur_webtransport_endpoint *server;
    check(sulfur_webtransport_endpoint_create_with_options(config, &options, &server, NULL) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_endpoint_attach(server, loop) == SULFUR_STATUS_SUCCESS, "attach server", NULL);
    sulfur_webtransport_endpoint *client[3];
    sulfur_webtransport_session *local[3], *remote[2];
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_webtransport_configuration client_config = {.max_sessions = 1, .ca_file = ca};
        check(sulfur_webtransport_endpoint_create_with_options(&client_config, &options, &client[i], NULL) ==
            SULFUR_STATUS_SUCCESS && sulfur_webtransport_endpoint_attach(client[i], loop) == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_connect(client[i], "localhost", sulfur_webtransport_endpoint_port(server),
                i == 2 ? "/session?reject" : "/session?allow", &local[i], NULL) == SULFUR_STATUS_SUCCESS,
            "start three attached clients", NULL);
    }
    for (unsigned i = 0; i < 200; ++i) {
        event_tick(loop);
        if (sulfur_webtransport_session_state(local[0], NULL) == SULFUR_WEBTRANSPORT_OPEN &&
            sulfur_webtransport_session_state(local[1], NULL) == SULFUR_WEBTRANSPORT_OPEN &&
            sulfur_webtransport_session_state(local[2], NULL) == SULFUR_WEBTRANSPORT_FAILED) {
            break;
        }
    }
    check(attempts == 3 && sulfur_webtransport_session_state(local[2], NULL) == SULFUR_WEBTRANSPORT_FAILED &&
        sulfur_webtransport_accept(server, &remote[0]) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_accept(server, &remote[1]) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_session_id(remote[0]) != sulfur_webtransport_session_id(remote[1]),
        "authorize two sessions and reject the third", NULL);

    sulfur_webtransport_stream *outgoing, *other, *denied, *incoming = NULL;
    check(sulfur_webtransport_stream_open(local[0], SULFUR_WEBTRANSPORT_UNIDIRECTIONAL, &outgoing) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_stream_open(local[0], SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &other) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_stream_open(local[0], SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &denied) == SULFUR_STATUS_RESOURCE_BUSY,
        "enforce simultaneous stream limit", NULL);
    uint8_t payload[8192], buffer[137];
    for (size_t i = 0; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)(i * 73U);
    }
    size_t sent;
    check(sulfur_webtransport_stream_write(outgoing, payload, sizeof(payload), &sent) == SULFUR_STATUS_SUCCESS &&
        sent == 256, "write reports partial bytes", NULL);

    for (unsigned i = 0; i < 100; ++i) {
        event_tick(loop);
        size_t written;
        const sulfur_status status = sulfur_webtransport_stream_write(outgoing, payload + sent,
            sizeof(payload) - sent, &written);
        check(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_RESOURCE_BUSY, "bounded write status", NULL);
        sent += written;
    }
    check(sent >= 1024 && sent <= 1280, "reader stall exhausts bounded receive credit", NULL);
    for (unsigned i = 0; i < 4; ++i) {
        check(sulfur_webtransport_datagram_send(local[0], payload + i, 1) == SULFUR_STATUS_SUCCESS,
            "datagram progresses during stream backpressure", NULL);
    }
    check(sulfur_webtransport_datagram_send(local[0], payload, 1) == SULFUR_STATUS_RESOURCE_BUSY,
        "full queue rejects whole datagram", NULL);
    sulfur_webtransport_session *peer = NULL;
    for (unsigned i = 0; i < 200; ++i) {
        event_tick(loop);
        for (unsigned j = 0; j < 2; ++j) {
            sulfur_webtransport_stream *candidate;
            if (sulfur_webtransport_stream_accept(remote[j], &candidate) == SULFUR_STATUS_SUCCESS) {
                sulfur_webtransport_stream_information info;
                sulfur_webtransport_stream_get_information(candidate, &info);
                if (info.direction == SULFUR_WEBTRANSPORT_UNIDIRECTIONAL) {
                    incoming = candidate;
                    peer = remote[j];
                } else {
                    sulfur_webtransport_stream_destroy(candidate);
                }
            }
        }
        if (incoming != NULL) {
            break;
        }
    }
    check(incoming != NULL, "incoming stream on one of two clients", NULL);
    sulfur_webtransport_datagram_stats stats;
    check(sulfur_webtransport_datagram_get_stats(local[0], &stats) == SULFUR_STATUS_SUCCESS && stats.outgoing_dropped == 1,
        "count rejected outgoing datagram", NULL);
    for (unsigned i = 0; i < 20; ++i) {
        event_tick(loop);
    }
    check(sulfur_webtransport_datagram_get_stats(peer, &stats) == SULFUR_STATUS_SUCCESS && stats.incoming_dropped == 2,
        "count datagrams dropped by full receive queue", NULL);

    size_t received = 0;
    for (unsigned i = 0; i < 800 && received < sizeof(payload); ++i) {
        size_t read, written;
        sulfur_status status = sulfur_webtransport_stream_read(incoming, buffer, sizeof(buffer), &read);
        check((status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_RESOURCE_BUSY) &&
            read <= sizeof(payload) - received && memcmp(buffer, payload + received, read) == 0,
            "resume bounded stream with binary integrity", NULL);
        received += read;
        if (sent < sizeof(payload)) {
            status = sulfur_webtransport_stream_write(outgoing, payload + sent, sizeof(payload) - sent, &written);
            check(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_RESOURCE_BUSY, "resume write", NULL);
            sent += written;
            if (sent == sizeof(payload)) {
                check(sulfur_webtransport_stream_finish(outgoing) == SULFUR_STATUS_SUCCESS, "finish after resuming", NULL);
            }
        }
        if (i % 3 == 0) {
            size_t datagram_size;
            (void)sulfur_webtransport_datagram_receive(peer, buffer, sizeof(buffer), &datagram_size);
            (void)sulfur_webtransport_datagram_send(local[0], payload, 1);
        }
        event_tick(loop);
    }
    check(received == sizeof(payload), "receive sustained traffic after restoring flow credit", NULL);
    const uint32_t required = (1U << SULFUR_WEBTRANSPORT_EVENT_SESSION_OPEN) |
        (1U << SULFUR_WEBTRANSPORT_EVENT_SESSION_AVAILABLE) | (1U << SULFUR_WEBTRANSPORT_EVENT_SESSION_REJECTED) |
        (1U << SULFUR_WEBTRANSPORT_EVENT_STREAM_AVAILABLE) | (1U << SULFUR_WEBTRANSPORT_EVENT_STREAM_READABLE) |
        (1U << SULFUR_WEBTRANSPORT_EVENT_STREAM_WRITABLE) | (1U << SULFUR_WEBTRANSPORT_EVENT_DATAGRAM_AVAILABLE);
    check((seen & required) == required, "receive typed events despite Event queue pressure", NULL);
    check(sulfur_webtransport_endpoint_detach(client[0]) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_endpoint_attach(client[0], loop) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_endpoint_detach(server) == SULFUR_STATUS_SUCCESS, "detach and reattach without losing state", NULL);
    sulfur_webtransport_stream_destroy(incoming);
    sulfur_webtransport_stream_destroy(outgoing);
    sulfur_webtransport_stream_destroy(other);
    for (unsigned i = 0; i < 3; ++i) {
        sulfur_webtransport_endpoint_destroy(client[i]);
    }
    sulfur_webtransport_endpoint_destroy(server);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

#ifdef SULFUR_WEBTRANSPORT_TEST_AUDIO
static sulfur_audio_opus_control receive_opus_control(sulfur_audio_opus_webtransport *bridge,
    sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server)
{
    sulfur_audio_opus_control message = {0};
    for (unsigned i = 0; i < 400; ++i) {
        const sulfur_status status = sulfur_audio_opus_webtransport_control_receive(bridge, &message);
        if (status == SULFUR_STATUS_SUCCESS) {
            return message;
        }
        check(status == SULFUR_STATUS_RESOURCE_BUSY, "read reliable audio control", NULL);
        pump(client, server);
    }
    check(false, "receive audio control before deadline", NULL);
    return message;
}

static void opus_round_trip(sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server,
    sulfur_webtransport_session *left, sulfur_webtransport_session *right)
{
    sulfur_webtransport_stream *control;
    check(sulfur_webtransport_stream_open(left, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &control) == SULFUR_STATUS_SUCCESS,
        "open reliable audio control stream", NULL);
    sulfur_webtransport_stream *peer_control = accept_stream(right, client, server);
    sulfur_audio_opus_webtransport *sender, *receiver;
    check(sulfur_audio_opus_webtransport_create(left, control, 2, &sender) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_create(right, peer_control, 2, &receiver) == SULFUR_STATUS_SUCCESS,
        "create audio session bridges", NULL);
    sulfur_audio_opus_sender *sources[2];
    sulfur_audio_opus_receiver *sinks[2];
    sulfur_audio_opus_control offers[2];
    for (unsigned i = 0; i < 2; ++i) {
        offers[i] = (sulfur_audio_opus_control){.kind = SULFUR_AUDIO_OPUS_CONTROL_OFFER, .voice = i == 0,
            .stream = {.stream_id = 19 + i, .channel_count = 1, .packet_frames = 480, .positional = i == 0}};
        const sulfur_audio_opus_sender_options options = {.bitrate = 24000, .voice = offers[i].voice,
            .expected_loss_percent = i == 0 ? 15 : 0};
        check(sulfur_audio_opus_sender_create(&offers[i].stream, &options, &sources[i]) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_control_send(sender, &offers[i]) == SULFUR_STATUS_SUCCESS,
            "offer independent Opus tracks", NULL);
        sulfur_audio_opus_control offer = receive_opus_control(receiver, client, server);
        check(offer.kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER && offer.stream.stream_id == offers[i].stream.stream_id &&
            offer.voice == offers[i].voice && offer.stream.positional == offers[i].stream.positional &&
            sulfur_audio_opus_receiver_create(&offer.stream, 0, &sinks[i]) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_bind(receiver, offer.stream.stream_id, sinks[i]) == SULFUR_STATUS_SUCCESS,
            "negotiate and route receiver by stream ID", NULL);
        offer.kind = SULFUR_AUDIO_OPUS_CONTROL_ACCEPT;
        check(sulfur_audio_opus_webtransport_control_send(receiver, &offer) == SULFUR_STATUS_SUCCESS &&
            receive_opus_control(sender, client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT,
            "receive reliable acceptance before sending audio", NULL);
    }
    float pcm[480] = {0};
    const sulfur_audio_buffer_view input = {
        .format = {.sample_rate = 48000, .channel_count = 1, .sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .planes = {pcm}, .frames = 480,
    };
    const sulfur_vec3d position = {-0.5, 0.125, -1.0};
    sulfur_audio_context *context = NULL;
    sulfur_audio_stream *capture = NULL;
    const sulfur_audio_capture_description capture_desc = {.format = input.format, .queue_frames = input.frames};
    check(sulfur_audio_context_create(&context) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_capture_create(context, &capture_desc, &capture) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_stream_start(capture) == SULFUR_STATUS_SUCCESS, "start offline voice capture", NULL);
    sulfur_audio_buffer_view half = input;
    half.frames /= 2;
    bool consumed;
    check(sulfur_audio_offline_capture(capture, &half) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_capture(sender, sources[0], capture, 0, &position, 200, &consumed) ==
            SULFUR_STATUS_RESOURCE_BUSY && !consumed, "retain timestamp while capture accumulates", NULL);
    check(sulfur_audio_offline_capture(capture, &half) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_capture(sender, sources[0], capture, 0, &position, 200, &consumed) ==
            SULFUR_STATUS_SUCCESS && consumed, "send positional voice capture", NULL);
    check(sulfur_audio_opus_webtransport_send(sender, sources[1], 960, &input,
        NULL, 200, &consumed) == SULFUR_STATUS_SUCCESS && consumed, "send media track over QUIC datagram", NULL);
    size_t total = 0;
    for (unsigned i = 0; i < 300 && total != 2; ++i) {
        size_t routed, discarded;
        pump(client, server);
        check(sulfur_audio_opus_webtransport_receive(receiver, 8, &routed, &discarded) == SULFUR_STATUS_SUCCESS &&
            discarded == 0, "route Opus packets without changing their format", NULL);
        total += routed;
    }
    check(total == 2, "receive both simultaneous audio tracks", NULL);
    check(sulfur_audio_opus_webtransport_send(sender, sources[0], 480, &input, &position, 1, NULL) == SULFUR_STATUS_SUCCESS,
        "queue expiring audio packet", NULL);
    pause_milliseconds(5);
    pump(client, server);
    sulfur_webtransport_datagram_stats stats;
    check(sulfur_webtransport_datagram_get_stats(left, &stats) == SULFUR_STATUS_SUCCESS && stats.outgoing_dropped == 1,
        "drop stale audio before sending", NULL);

    for (unsigned i = 0; i < 32; ++i) {
        check(sulfur_webtransport_datagram_send(left, NULL, 0) == SULFUR_STATUS_SUCCESS, "fill datagram queue", NULL);
    }
    check(sulfur_audio_offline_capture(capture, &input) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_capture(sender, sources[0], capture, 960, &position, 200, &consumed) ==
            SULFUR_STATUS_RESOURCE_BUSY && consumed, "drop captured packet under backpressure and advance media time", NULL);
    sulfur_audio_stream_destroy(capture);
    sulfur_audio_context_destroy(context);

    struct timespec now;
    check(read_monotonic_clock(&now) == 0, "read playout clock", NULL);
    const uint64_t presentation = (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_audio_opus_playout result;
        check(sulfur_audio_opus_receiver_playout(sinks[i], presentation, 0, &result) == SULFUR_STATUS_SUCCESS &&
            result.media_frame == i * UINT64_C(960) && result.kind == SULFUR_AUDIO_OPUS_RECEIVED,
            "retain original audio media timestamps through transport", NULL);
        offers[i].kind = SULFUR_AUDIO_OPUS_CONTROL_STOP;
        check(sulfur_audio_opus_webtransport_control_send(sender, &offers[i]) == SULFUR_STATUS_SUCCESS &&
            receive_opus_control(receiver, client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_STOP &&
            sulfur_audio_opus_webtransport_bind(receiver, offers[i].stream.stream_id, NULL) == SULFUR_STATUS_SUCCESS,
            "stop audio tracks reliably before releasing receivers", NULL);
        sulfur_audio_opus_sender_destroy(sources[i]);
        sulfur_audio_opus_receiver_destroy(sinks[i]);
    }
    sulfur_audio_opus_webtransport_destroy(receiver);
    sulfur_audio_opus_webtransport_destroy(sender);
    check(sulfur_webtransport_stream_finish(control) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_stream_finish(peer_control) == SULFUR_STATUS_SUCCESS, "finish audio control stream", NULL);
    stream_bytes(control, NULL, 0, client, server);
    stream_bytes(peer_control, NULL, 0, client, server);
    sulfur_webtransport_stream_destroy(control);
    sulfur_webtransport_stream_destroy(peer_control);
    while (sulfur_webtransport_datagram_discard(right) == SULFUR_STATUS_SUCCESS) {
    }
}
static void managed_round_trip(sulfur_webtransport_endpoint *client, sulfur_webtransport_endpoint *server,
    sulfur_webtransport_session *left, sulfur_webtransport_session *right)
{
    enum { FRAMES = 960 };
    sulfur_audio_opus_webtransport_configuration config = {
        .max_tracks = 2, .min_version = 1, .max_version = 2, .positional = true, .voice = true,
    };
    sulfur_webtransport_stream *control[2] = {NULL};
    sulfur_audio_opus_webtransport *bridge[2] = {NULL};
    sulfur_audio_opus_sender *source[2] = {NULL};
    sulfur_audio_opus_receiver *sink[2] = {NULL};
    sulfur_webtransport_session *session[] = {left, right};
    check(sulfur_webtransport_stream_open(left, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &control[0]) == SULFUR_STATUS_SUCCESS,
        "open negotiated Opus control", NULL);
    control[1] = accept_stream(right, client, server);
    for (unsigned side = 0; side < 2; ++side) {
        config.max_tracks = side == 0 ? 3 : 2;
        check(sulfur_audio_opus_webtransport_create_negotiated(session[side], control[side], &config, &bridge[side]) ==
            SULFUR_STATUS_SUCCESS, "start SAOC capability negotiation", NULL);
    }

    float tone[FRAMES];
    for (unsigned i = 0; i < FRAMES; ++i) {
        tone[i] = (float)((int)(i % 80) - 40) / 128;
    }
    const sulfur_audio_buffer_view pcm = {
        .format = {.sample_rate = 48000, .channel_count = 1, .sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .planes = {tone}, .frames = FRAMES,
    };
    const sulfur_vec3d position = {-0.5, 0, -1};
    const sulfur_audio_opus_sender_options voice = {.voice = true, .expected_loss_percent = 20, .bitrate = 24000};
    for (unsigned side = 0; side < 2; ++side) {
        const sulfur_audio_opus_stream_description desc = {.stream_id = 42, .packet_frames = FRAMES, .channel_count = 1,
            .positional = side == 0};
        check(sulfur_audio_opus_sender_create(&desc, &voice, &source[side]) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_offer(bridge[side], source[side]) == SULFUR_STATUS_RESOURCE_BUSY,
            "gate track creation on protocol negotiation", NULL);
        check(receive_opus_control(bridge[side], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_HELLO,
            "receive reliable protocol capabilities", NULL);
        uint8_t version;
        bool positional, interactive_voice;
        check(sulfur_audio_opus_webtransport_get_protocol(bridge[side], &version, &positional, &interactive_voice) ==
            SULFUR_STATUS_SUCCESS && version == 1 && positional && interactive_voice, "select common SAOC version and features", NULL);
        check(sulfur_audio_opus_webtransport_offer(bridge[side], source[side]) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_send(bridge[side], source[side], 0, &pcm, side == 0 ? &position : NULL, 500, NULL) ==
                SULFUR_STATUS_RESOURCE_BUSY, "register outgoing track, gate datagrams until acceptance", NULL);
    }
    for (unsigned side = 0; side < 2; ++side) {
        sulfur_audio_opus_control offer = receive_opus_control(bridge[side], client, server);
        check(offer.kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER && offer.stream.stream_id == 42 &&
            offer.stream.positional == (side == 1) && offer.voice &&
            sulfur_audio_opus_receiver_create(&offer.stream, 0, &sink[side]) == SULFUR_STATUS_SUCCESS,
            "register independent ownership of the same stream ID in both directions", NULL);
        offer.kind = SULFUR_AUDIO_OPUS_CONTROL_ACCEPT;
        check(sulfur_audio_opus_webtransport_control_send(bridge[side], &offer) == SULFUR_STATUS_INVALID_ARGUMENT &&
            sulfur_audio_opus_webtransport_bind(bridge[side], 42, sink[side]) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_control_send(bridge[side], &offer) == SULFUR_STATUS_SUCCESS,
            "accept only after binding the configured receiver", NULL);
    }
    for (unsigned side = 0; side < 2; ++side) {
        check(receive_opus_control(bridge[side], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT,
            "complete bidirectional track acceptance", NULL);
        check(sulfur_audio_opus_webtransport_send(bridge[side], source[side], 0, &pcm, side == 0 ? &position : NULL, 500, NULL) ==
            SULFUR_STATUS_SUCCESS, "send Opus in both directions", NULL);
        const sulfur_audio_clock remote = {.timed = true, .sample_rate = 48000, .frame = 0,
            .monotonic_ns = UINT64_C(900000000000) * (side + 1)};
        sulfur_audio_clock later = remote;
        later.monotonic_ns += 1000000000;
        later.frame = 48200;
        check(sulfur_audio_opus_webtransport_publish_clock(bridge[side], 42, &remote) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_publish_clock(bridge[side], 42, &later) == SULFUR_STATUS_SUCCESS,
            "publish drift samples from each peer clock", NULL);
    }
    sulfur_audio_opus_sender *excess;
    const sulfur_audio_opus_stream_description extra = {.stream_id = 43, .channel_count = 1, .packet_frames = FRAMES};
    check(sulfur_audio_opus_sender_create(&extra, NULL, &excess) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_offer(bridge[1], excess) == SULFUR_STATUS_RESOURCE_BUSY &&
        sulfur_audio_opus_webtransport_offer(bridge[0], excess) == SULFUR_STATUS_SUCCESS,
        "bound the combined registry and offer into a full peer registry", NULL);

    uint8_t packets[3][SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t sizes[3];
    for (unsigned i = 0; i < 3; ++i) {
        check(sulfur_audio_opus_sender_encode(source[0], FRAMES * (i + 1), &pcm, &position,
            packets[i], sizeof(packets[i]), &sizes[i]) == SULFUR_STATUS_SUCCESS, "encode impairment fixture", NULL);
    }
    check(sulfur_webtransport_datagram_send(left, packets[2], sizes[2]) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_datagram_send(left, packets[1], sizes[1]) == SULFUR_STATUS_SUCCESS &&
        sulfur_webtransport_datagram_send(left, packets[1], sizes[1]) == SULFUR_STATUS_SUCCESS,
        "simulate dropped, reordered and duplicated Opus records on loopback", NULL);
    packets[0][19] = 1;
    check(sulfur_webtransport_datagram_send(left, packets[0], sizes[0]) == SULFUR_STATUS_SUCCESS,
        "inject invalid SAO1 metadata", NULL);

    size_t routed[2] = {0}, discarded[2] = {0};
    for (unsigned i = 0; i < 400 && (routed[0] < 1 || routed[1] < 4 || discarded[1] < 1); ++i) {
        pump(client, server);
        for (unsigned side = 0; side < 2; ++side) {
            size_t n, bad;
            check(sulfur_audio_opus_webtransport_receive(bridge[side], 8, &n, &bad) == SULFUR_STATUS_SUCCESS,
                "drain bounded network audio batches", NULL);
            routed[side] += n;
            discarded[side] += bad;
        }
    }
    if (routed[0] != 1 || routed[1] != 4 || discarded[1] != 1) {
        fprintf(stderr, "Expected 1/4 routed and 1 malformed audio datagram. Got %zu/%zu routed and %zu malformed.\n",
            routed[0], routed[1], discarded[1]);
        exit(1);
    }
    for (unsigned side = 0; side < 2; ++side) {
        check(receive_opus_control(bridge[side], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_CLOCK &&
            receive_opus_control(bridge[side], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_CLOCK,
            "transport timestamped peer clock samples reliably", NULL);
    }
    check(receive_opus_control(bridge[1], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER_REJECTED &&
        receive_opus_control(bridge[0], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_REJECT &&
        sulfur_audio_opus_webtransport_send(bridge[0], excess, 0, &pcm, NULL, 500, NULL) == SULFUR_STATUS_RESOURCE_BUSY,
        "reject an excess remote offer without authorizing its media", NULL);
    sulfur_audio_opus_sender_destroy(excess);

    struct timespec now;
    check(read_monotonic_clock(&now) == 0, "read local clock", NULL);
    const sulfur_audio_clock playback = {.timed = true, .sample_rate = 48000, .frame = 48000,
        .monotonic_ns = (uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec};
    sulfur_audio_layout layout;
    check(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &layout) == SULFUR_STATUS_SUCCESS,
        "select the existing renderer layout", NULL);
    sulfur_audio_renderer *renderer;
    sulfur_audio_element *element = sulfur_audio_opus_receiver_element(sink[1]);
    check(sulfur_audio_renderer_create(&layout, 48000, 1, &renderer) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_renderer_add(renderer, element) == SULFUR_STATUS_SUCCESS, "render received positional voice", NULL);
    float stereo[2][FRAMES + 32];
    sulfur_audio_buffer_view output = {.format = {.sample_rate = 48000, .channel_count = 2,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_PLANAR,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {stereo[0], stereo[1]}};
    uint64_t frame = playback.frame;
    for (unsigned i = 0; i < 5; ++i) {
        sulfur_audio_opus_playout result;
        size_t produced;
        check(sulfur_audio_opus_webtransport_playout(bridge[1], 42, &playback, frame, &result, &produced) ==
            SULFUR_STATUS_SUCCESS && result.media_frame == i * FRAMES && produced < FRAMES && produced > FRAMES - 32,
            "resample for measured clock drift while preserving the media timeline", NULL);
        if (i == 1 || i == 4) {
            check(result.kind == SULFUR_AUDIO_OPUS_RECOVERED || result.kind == SULFUR_AUDIO_OPUS_CONCEALED,
                "use existing loss recovery on the missing timeline position", NULL);
        } else {
            check(result.kind == SULFUR_AUDIO_OPUS_RECEIVED, "play reordered packets once in media order", NULL);
        }
        output.frames = produced;
        check(sulfur_audio_renderer_render(renderer, frame, &output) == SULFUR_STATUS_SUCCESS,
            "render the clock-adjusted frames", NULL);
        frame += produced;
    }
    sulfur_audio_video_sync_result video;
    check(sulfur_audio_opus_webtransport_video_sync(bridge[1], 42, &playback, 80000000, 16000000,
        playback.monotonic_ns, &video) == SULFUR_STATUS_SUCCESS && video.action == SULFUR_AUDIO_VIDEO_HOLD &&
        video.presentation_ns - playback.monotonic_ns > 85000000 &&
        video.presentation_ns - playback.monotonic_ns < 90000000 &&
        sulfur_audio_opus_webtransport_video_sync(bridge[1], 42, &playback, 80000000, 16000000,
            video.presentation_ns, &video) == SULFUR_STATUS_SUCCESS && video.action == SULFUR_AUDIO_VIDEO_PRESENT,
        "schedule video from corrected audio playout and codec latency", NULL);
    check(sulfur_audio_renderer_remove(renderer, element) == SULFUR_STATUS_SUCCESS, "remove borrowed voice element", NULL);
    sulfur_audio_renderer_destroy(renderer);

    for (unsigned side = 0; side < 2; ++side) {
        const sulfur_audio_opus_control stop = {.kind = SULFUR_AUDIO_OPUS_CONTROL_STOP, .stream.stream_id = 42};
        check(sulfur_audio_opus_webtransport_control_send(bridge[side], &stop) == SULFUR_STATUS_SUCCESS &&
            sulfur_audio_opus_webtransport_offer(bridge[side], source[side]) == SULFUR_STATUS_INVALID_ARGUMENT,
            "retire each owner's ID for the rest of this session", NULL);
    }
    for (unsigned side = 0; side < 2; ++side) {
        check(receive_opus_control(bridge[side], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_STOP,
            "terminate both stream directions reliably", NULL);
    }
    const sulfur_audio_opus_stream_description replacement = {.stream_id = 44, .packet_frames = FRAMES, .channel_count = 1};
    sulfur_audio_opus_sender *restart_sender;
    sulfur_audio_opus_receiver *restart_receiver = NULL;
    check(sulfur_audio_opus_sender_create(&replacement, NULL, &restart_sender) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_offer(bridge[0], restart_sender) == SULFUR_STATUS_SUCCESS,
        "register a fresh stream ID for a timeline discontinuity", NULL);
    sulfur_audio_opus_control restart = receive_opus_control(bridge[1], client, server);
    check(restart.kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER && restart.stream.stream_id == 44 &&
        sulfur_audio_opus_receiver_create(&restart.stream, 0, &restart_receiver) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_bind(bridge[1], 44, restart_receiver) == SULFUR_STATUS_SUCCESS,
        "bind a receiver with a fresh decoder and jitter window", NULL);
    restart.kind = SULFUR_AUDIO_OPUS_CONTROL_ACCEPT;
    check(sulfur_audio_opus_webtransport_control_send(bridge[1], &restart) == SULFUR_STATUS_SUCCESS &&
        receive_opus_control(bridge[0], client, server).kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT &&
        sulfur_webtransport_datagram_send(left, packets[2], sizes[2]) == SULFUR_STATUS_SUCCESS &&
        sulfur_audio_opus_webtransport_send(bridge[0], restart_sender, 0, &pcm, NULL, 500, NULL) == SULFUR_STATUS_SUCCESS,
        "start from media frame zero while an old datagram is in flight", NULL);
    size_t restarted = 0, retired = 0;
    for (unsigned i = 0; i < 400 && restarted + retired < 2; ++i) {
        size_t n, bad;
        pump(client, server);
        check(sulfur_audio_opus_webtransport_receive(bridge[1], 8, &n, &bad) == SULFUR_STATUS_SUCCESS,
            "filter media from stopped tracks", NULL);
        restarted += n;
        retired += bad;
    }
    check(restarted == 1 && retired == 1, "discard delayed packets from the retired ID", NULL);
    check(sulfur_audio_opus_webtransport_bind(bridge[1], 44, NULL) == SULFUR_STATUS_SUCCESS,
        "release the borrowed receiver while the peer can still send", NULL);
    for (unsigned side = 0; side < 2; ++side) {
        sulfur_audio_opus_webtransport_destroy(bridge[side]);
        sulfur_audio_opus_receiver_destroy(sink[side]);
        sulfur_audio_opus_sender_destroy(source[side]);
        check(sulfur_webtransport_stream_finish(control[side]) == SULFUR_STATUS_SUCCESS, "finish negotiated control stream", NULL);
    }
    sulfur_audio_opus_receiver_destroy(restart_receiver);
    sulfur_audio_opus_sender_destroy(restart_sender);
    for (unsigned side = 0; side < 2; ++side) {
        stream_bytes(control[side], NULL, 0, client, server);
        sulfur_webtransport_stream_destroy(control[side]);
    }
}
#endif

static void handshake(sulfur_webtransport_endpoint *server, const char *host, const char *path,
    const char *ca, bool success)
{
    sulfur_webtransport_diagnostic diagnostic = {0};
    sulfur_webtransport_configuration config = {.max_sessions = 1, .ca_file = ca};
    sulfur_webtransport_endpoint *client;
    check(sulfur_webtransport_endpoint_create(&config, &client, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create client", &diagnostic);
    sulfur_webtransport_session *session;
    check(sulfur_webtransport_connect(client, host, sulfur_webtransport_endpoint_port(server), path,
        &session, &diagnostic) == SULFUR_STATUS_SUCCESS, "start verified client", &diagnostic);
    sulfur_webtransport_state state = SULFUR_WEBTRANSPORT_CONNECTING;
    for (size_t i = 0; i < 600 && state == SULFUR_WEBTRANSPORT_CONNECTING; ++i) {
        pump(client, server);
        state = sulfur_webtransport_session_state(session, &diagnostic);
    }
    if (state != (success ? SULFUR_WEBTRANSPORT_OPEN : SULFUR_WEBTRANSPORT_FAILED)) {
        fprintf(stderr, "Unexpected WebTransport state %d for %s%s using %s (expected %s): %s\n",
            state, host, path, ca == NULL ? "default trust" : ca, success ? "open" : "failure", diagnostic.message);
        exit(1);
    }
    if (success) {
        sulfur_webtransport_session *accepted;
        check(sulfur_webtransport_accept(server, &accepted) == SULFUR_STATUS_SUCCESS,
            "accept server session", NULL);
        stream_round_trip(client, server, session, accepted);
        datagram_round_trip(client, server, session, accepted);
#ifdef SULFUR_WEBTRANSPORT_TEST_AUDIO
        opus_round_trip(client, server, session, accepted);
        managed_round_trip(client, server, session, accepted);
#endif
        sulfur_webtransport_stream *final_stream = NULL;
        check(sulfur_webtransport_stream_open(session, SULFUR_WEBTRANSPORT_UNIDIRECTIONAL, &final_stream) ==
            SULFUR_STATUS_SUCCESS, "open stream before graceful shutdown", NULL);
        sulfur_webtransport_stream *final_peer = accept_stream(accepted, client, server);
        check(sulfur_webtransport_session_shutdown(session, 47, "finished") == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_session_state(session, NULL) == SULFUR_WEBTRANSPORT_CLOSING,
            "close client session", NULL);
        const uint8_t final_bytes[] = {32, 0, 130};
        size_t written;
        check(sulfur_webtransport_stream_write(final_stream, final_bytes, sizeof(final_bytes), &written) ==
            SULFUR_STATUS_SUCCESS && written == sizeof(final_bytes) &&
            sulfur_webtransport_stream_finish(final_stream) == SULFUR_STATUS_SUCCESS,
            "finish existing stream during graceful shutdown", NULL);
        stream_bytes(final_peer, final_bytes, sizeof(final_bytes), client, server);
        for (size_t i = 0; i < 600 && sulfur_webtransport_session_state(accepted, NULL) == SULFUR_WEBTRANSPORT_OPEN; ++i) {
            pump(client, server);
        }
        check(sulfur_webtransport_session_state(accepted, NULL) == SULFUR_WEBTRANSPORT_CLOSED,
            "observe peer close", NULL);
        uint32_t code;
        const char *reason;
        check(sulfur_webtransport_session_close_information(accepted, &code, &reason) == SULFUR_STATUS_SUCCESS &&
            code == 47 && strcmp(reason, "finished") == 0, "observe peer close code and reason", NULL);
        sulfur_webtransport_stream_destroy(final_peer);
        sulfur_webtransport_stream_destroy(final_stream);
        sulfur_webtransport_session_destroy(accepted);
        sulfur_webtransport_session_destroy(session);
        check(sulfur_webtransport_connect(client, host, sulfur_webtransport_endpoint_port(server), path,
            &session, &diagnostic) == SULFUR_STATUS_SUCCESS, "reconnect using the same client endpoint", &diagnostic);
        for (unsigned i = 0; i < 400 && sulfur_webtransport_session_state(session, NULL) == SULFUR_WEBTRANSPORT_CONNECTING; ++i) {
            pump(client, server);
        }
        check(sulfur_webtransport_session_state(session, &diagnostic) == SULFUR_WEBTRANSPORT_OPEN &&
            sulfur_webtransport_accept(server, &accepted) == SULFUR_STATUS_SUCCESS, "accept replacement session", &diagnostic);
        datagram_round_trip(client, server, session, accepted);
#ifdef SULFUR_WEBTRANSPORT_TEST_AUDIO
        managed_round_trip(client, server, session, accepted);
#endif
        sulfur_webtransport_session_destroy(accepted);
    } else {
        check(diagnostic.status == SULFUR_STATUS_TRANSFER_FAILED && diagnostic.message[0] != '\0',
            "require failed-handshake diagnostic", &diagnostic);
    }
    sulfur_webtransport_session_destroy(session);
    sulfur_webtransport_endpoint_destroy(client);
}

static void deadline_tests(const sulfur_webtransport_configuration *server_config, const char *ca)
{
    const sulfur_webtransport_configuration client_config = {.max_sessions = 1, .ca_file = ca};
    const sulfur_webtransport_options options = {
        .limits = {.connect_timeout_ms = 150, .idle_timeout_ms = 100, .shutdown_timeout_ms = 35},
    };
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        sulfur_webtransport_diagnostic diagnostic = {0};
        sulfur_webtransport_endpoint *server, *client = NULL;
        sulfur_webtransport_session *left, *right = NULL;
        sulfur_webtransport_stream *stream = NULL;
        check(sulfur_webtransport_endpoint_create_with_options(server_config, &options, &server, &diagnostic) == SULFUR_STATUS_SUCCESS &&
            sulfur_webtransport_endpoint_create_with_options(&client_config, &options, &client, &diagnostic) == SULFUR_STATUS_SUCCESS,
            "create deadline test endpoints", &diagnostic);
        const uint16_t port = sulfur_webtransport_endpoint_port(server);
        check(sulfur_webtransport_connect(client, "localhost", port, "/session", &left, &diagnostic) == SULFUR_STATUS_SUCCESS,
            "start deadline test session", &diagnostic);
        sulfur_webtransport_session *blocked = NULL;
        check(sulfur_webtransport_connect(client, "localhost", port, "/session", &blocked, &diagnostic) == SULFUR_STATUS_RESOURCE_BUSY &&
            blocked == NULL, "bound outstanding client sessions", &diagnostic);

        const char *message = "establishment deadline";
        if (scenario != 0) {
            for (unsigned i = 0; i < 400 && sulfur_webtransport_session_state(left, NULL) == SULFUR_WEBTRANSPORT_CONNECTING; ++i) {
                pump(client, server);
            }
            check(sulfur_webtransport_session_state(left, &diagnostic) == SULFUR_WEBTRANSPORT_OPEN &&
                sulfur_webtransport_accept(server, &right) == SULFUR_STATUS_SUCCESS, "establish deadline test session", &diagnostic);
            if (scenario == 1) {
                message = "QUIC connection ended";
                sulfur_webtransport_endpoint_destroy(server);
                server = NULL;
                right = NULL;
            } else {
                message = "graceful shutdown deadline";
                check(sulfur_webtransport_stream_open(left, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &stream) == SULFUR_STATUS_SUCCESS &&
                    sulfur_webtransport_session_shutdown(left, 49, "timeout") == SULFUR_STATUS_SUCCESS,
                    "leave a stream open during graceful shutdown", NULL);
            }
        }
        for (unsigned i = 0; i < 450 && sulfur_webtransport_session_state(left, NULL) != SULFUR_WEBTRANSPORT_FAILED; ++i) {
            check(sulfur_webtransport_endpoint_poll(client, 2, &diagnostic) == SULFUR_STATUS_SUCCESS, "poll deadline", &diagnostic);
        }
        check(sulfur_webtransport_session_state(left, &diagnostic) == SULFUR_WEBTRANSPORT_FAILED &&
            strstr(diagnostic.message, message) != NULL, "retain expected timeout diagnostic", &diagnostic);
        if (stream != NULL) {
            sulfur_webtransport_stream_information info;
            check(sulfur_webtransport_stream_get_information(stream, &info) == SULFUR_STATUS_SUCCESS &&
                info.send == SULFUR_WEBTRANSPORT_STREAM_FAILED && info.receive == SULFUR_WEBTRANSPORT_STREAM_FAILED,
                "retain stream outcome after forced shutdown", NULL);
        }
        sulfur_webtransport_stream_destroy(stream);
        sulfur_webtransport_session_destroy(left);
        sulfur_webtransport_session_destroy(right);
        sulfur_webtransport_endpoint_destroy(client);
        sulfur_webtransport_endpoint_destroy(server);
    }
}

static bool authorize_service(const sulfur_webtransport_session_request *request, void *user)
{
    unsigned *count = user;
    ++*count;
    static const char denied[] = "/chat?deny";
    return request->path_size != sizeof(denied) - 1 || memcmp(request->path, denied, request->path_size) != 0;
}

static bool session_path_is(const sulfur_webtransport_session *session, const char *expected)
{
    const char *path;
    size_t size;
    return sulfur_webtransport_session_path(session, &path, &size) == SULFUR_STATUS_SUCCESS &&
        size == strlen(expected) && memcmp(path, expected, size) == 0 && path[size] == '\0';
}

static void multiple_paths(const sulfur_webtransport_configuration *single, const char *ca)
{
    sulfur_webtransport_diagnostic diagnostic = {0};
    sulfur_webtransport_endpoint *server = NULL;
    const char *const services[] = {"/chat", "/game"};
    const char *const duplicated[] = {"/chat", "/chat"};
    const char *const malformed[] = {"/chat", "game"};
    sulfur_webtransport_configuration config = *single;
    config.server_path = NULL;
    config.server_paths = duplicated;
    config.server_path_count = 2;
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT &&
        server == NULL, "reject duplicated server paths", &diagnostic);
    config.server_paths = malformed;
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT &&
        server == NULL, "reject malformed server path in list", &diagnostic);
    config.server_paths = NULL;
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT &&
        server == NULL, "reject server path count without paths", &diagnostic);
    config.server_paths = services;
    config.server_path = "/session";
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT &&
        server == NULL, "reject single and multiple server paths together", &diagnostic);
    config.server_path = NULL;

    unsigned attempts = 0;
    const sulfur_webtransport_options options = {.authorize = authorize_service, .authorize_user = &attempts};
    check(sulfur_webtransport_endpoint_create_with_options(&config, &options, &server, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create multiple-path server", &diagnostic);
    const char *const requested[] = {"/chat", "/game", "/game?token", "/chat?deny", "/missing", "/chatroom"};
    const sulfur_webtransport_state expected[] = {SULFUR_WEBTRANSPORT_OPEN, SULFUR_WEBTRANSPORT_OPEN,
        SULFUR_WEBTRANSPORT_OPEN, SULFUR_WEBTRANSPORT_FAILED, SULFUR_WEBTRANSPORT_FAILED, SULFUR_WEBTRANSPORT_FAILED};
    enum { REQUESTS = sizeof(requested) / sizeof(requested[0]) };
    const sulfur_webtransport_configuration client_config = {.max_sessions = REQUESTS, .ca_file = ca};
    sulfur_webtransport_endpoint *client;
    check(sulfur_webtransport_endpoint_create(&client_config, &client, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create multiple-session client", &diagnostic);
    sulfur_webtransport_session *local[REQUESTS], *remote[REQUESTS] = {NULL};
    for (unsigned i = 0; i < REQUESTS; ++i) {
        check(sulfur_webtransport_connect(client, "localhost", sulfur_webtransport_endpoint_port(server), requested[i],
            &local[i], &diagnostic) == SULFUR_STATUS_SUCCESS && session_path_is(local[i], requested[i]),
            "start concurrent sessions on one endpoint", &diagnostic);
    }
    bool settled = false;
    for (unsigned i = 0; i < 600 && !settled; ++i) {
        pump(client, server);
        settled = true;
        for (unsigned j = 0; j < REQUESTS; ++j) {
            settled = settled && sulfur_webtransport_session_state(local[j], NULL) != SULFUR_WEBTRANSPORT_CONNECTING;
        }
    }
    for (unsigned i = 0; i < REQUESTS; ++i) {
        if (sulfur_webtransport_session_state(local[i], &diagnostic) != expected[i]) {
            fprintf(stderr, "Unexpected WebTransport state for %s: %s\n", requested[i], diagnostic.message);
            exit(1);
        }
    }
    check(attempts == 4, "authorize every routed path including the rejected one", NULL);

    sulfur_webtransport_session *accepted;
    unsigned accepted_count = 0;
    while (sulfur_webtransport_accept(server, &accepted) == SULFUR_STATUS_SUCCESS) {
        bool matched = false;
        for (unsigned i = 0; i < REQUESTS && !matched; ++i) {
            if (expected[i] == SULFUR_WEBTRANSPORT_OPEN && remote[i] == NULL && session_path_is(accepted, requested[i])) {
                remote[i] = accepted;
                matched = true;
            }
        }
        check(matched, "accepted session preserves its requested path", NULL);
        ++accepted_count;
    }
    check(accepted_count == 3, "accept only the sessions on configured paths", NULL);
    const char *path;
    size_t path_size;
    check(sulfur_webtransport_session_path(NULL, &path, &path_size) == SULFUR_STATUS_INVALID_ARGUMENT &&
        sulfur_webtransport_session_path(remote[0], NULL, &path_size) == SULFUR_STATUS_INVALID_ARGUMENT &&
        sulfur_webtransport_session_path(remote[0], &path, NULL) == SULFUR_STATUS_INVALID_ARGUMENT,
        "validate session path arguments", NULL);
    for (unsigned i = 0; i < REQUESTS; ++i) {
        if (remote[i] != NULL) {
            stream_round_trip(client, server, local[i], remote[i]);
            datagram_round_trip(client, server, local[i], remote[i]);
        }
    }
    for (unsigned i = 0; i < REQUESTS; ++i) {
        sulfur_webtransport_session_destroy(remote[i]);
        sulfur_webtransport_session_destroy(local[i]);
    }
    sulfur_webtransport_endpoint_destroy(client);
    sulfur_webtransport_endpoint_destroy(server);
}

static void send_stream(sulfur_webtransport_stream *stream, const uint8_t *data, size_t size)
{
    size_t written = 0;
    check(sulfur_webtransport_stream_write(stream, data, size, &written) == SULFUR_STATUS_SUCCESS &&
        written == size && sulfur_webtransport_stream_finish(stream) == SULFUR_STATUS_SUCCESS,
        "send peer stream", NULL);
}

static int peer(bool listening, char **argv)
{
    sulfur_webtransport_configuration config = {.max_sessions = 2, .bind_address = "0.0.0.0"};
    if (listening) {
        config.certificate_file = argv[2];
        config.private_key_file = argv[3];
        config.server_path = "/session";
        config.allow_native_clients = true;
    } else {
        config.ca_file = argv[4];
    }
    sulfur_webtransport_endpoint *endpoint;
    sulfur_webtransport_diagnostic diagnostic = {0};
    check(sulfur_webtransport_endpoint_create(&config, &endpoint, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "start peer", &diagnostic);
    sulfur_webtransport_session *session = NULL;
    if (listening) {
        printf("%u%c", (unsigned)sulfur_webtransport_endpoint_port(endpoint), 10);
        fflush(stdout);
        for (unsigned i = 0; i < 30000 && !session; ++i) {
            pump(endpoint, NULL);
            sulfur_status status = sulfur_webtransport_accept(endpoint, &session);
            check(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_RESOURCE_BUSY, "accept peer", NULL);
        }
        check(session != NULL, "peer connection timed out", NULL);
    } else {
        unsigned long port = strtoul(argv[3], NULL, 10);
        check(port && port <= UINT16_MAX && sulfur_webtransport_connect(endpoint, argv[2], (uint16_t)port,
            "/session", &session, &diagnostic) == SULFUR_STATUS_SUCCESS, "connect peer", &diagnostic);
        for (unsigned i = 0; i < 5000 && sulfur_webtransport_session_state(session, NULL) ==
            SULFUR_WEBTRANSPORT_CONNECTING; ++i) pump(endpoint, NULL);
        check(sulfur_webtransport_session_state(session, &diagnostic) == SULFUR_WEBTRANSPORT_OPEN,
            "open peer", &diagnostic);
    }
    const uint8_t request[] = {0, 146, 255}, response[] = {2, 0, 6, 7};
    sulfur_webtransport_stream *bidi, *uni;
    if (listening) {
        bidi = accept_stream(session, endpoint, NULL);
        stream_bytes(bidi, request, sizeof(request), endpoint, NULL);
        send_stream(bidi, response, sizeof(response));
        check(sulfur_webtransport_stream_open(session, SULFUR_WEBTRANSPORT_UNIDIRECTIONAL, &uni) ==
            SULFUR_STATUS_SUCCESS, "open unidirectional peer stream", NULL);
        send_stream(uni, request, sizeof(request));
    } else {
        check(sulfur_webtransport_stream_open(session, SULFUR_WEBTRANSPORT_BIDIRECTIONAL, &bidi) ==
            SULFUR_STATUS_SUCCESS, "open bidirectional peer stream", NULL);
        send_stream(bidi, request, sizeof(request));
        stream_bytes(bidi, response, sizeof(response), endpoint, NULL);
        uni = accept_stream(session, endpoint, NULL);
        stream_bytes(uni, request, sizeof(request), endpoint, NULL);
    }
    sulfur_webtransport_stream_destroy(bidi);
    sulfur_webtransport_stream_destroy(uni);
    uint8_t bytes[sizeof(response)];
    size_t received = 0;
    for (unsigned i = 0; i < 2000 && received == 0; ++i) {
        if (!listening && i % 100 == 0)
            check(sulfur_webtransport_datagram_send(session, request, sizeof(request)) == SULFUR_STATUS_SUCCESS,
                "send peer datagram", NULL);
        pump(endpoint, NULL);
        sulfur_status status = sulfur_webtransport_datagram_receive(session, bytes, sizeof(bytes), &received);
        check(status == SULFUR_STATUS_RESOURCE_BUSY || status == SULFUR_STATUS_SUCCESS, "read peer datagram", NULL);
    }
    check(received == sizeof(request) && !memcmp(bytes, request, received), "compare peer datagram", NULL);
    if (listening) {
        check(sulfur_webtransport_datagram_send(session, bytes, received) == SULFUR_STATUS_SUCCESS,
            "echo peer datagram", NULL);
        for (unsigned i = 0; i < 3000 && sulfur_webtransport_session_state(session, NULL) ==
            SULFUR_WEBTRANSPORT_OPEN; ++i) pump(endpoint, NULL);
        check(sulfur_webtransport_session_state(session, NULL) == SULFUR_WEBTRANSPORT_CLOSED, "peer close", NULL);
    } else {
        check(sulfur_webtransport_session_shutdown(session, 47, "finished") == SULFUR_STATUS_SUCCESS,
            "close peer", NULL);
        for (unsigned i = 0; i < 100; ++i) pump(endpoint, NULL);
    }
    sulfur_webtransport_session_destroy(session);
    sulfur_webtransport_endpoint_destroy(endpoint);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--listen")) return peer(true, argv);
    if (argc == 5 && !strcmp(argv[1], "--connect")) return peer(false, argv);
    check(argc == 5, "expected CA, certificate, key and unrelated CA paths", NULL);
    sulfur_webtransport_diagnostic diagnostic = {0};
    sulfur_webtransport_configuration config = {
        .bind_address = "0.0.0.0", .max_sessions = 8, .certificate_file = argv[2], .private_key_file = argv[3],
        .server_path = "/session", .allow_native_clients = true,
    };
    sulfur_webtransport_endpoint *server;
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create server", &diagnostic);
    sulfur_webtransport_endpoint *invalid = server;
    const sulfur_webtransport_configuration bad = {.max_sessions = 1, .bind_address = "invalid-address"};
    check(sulfur_webtransport_endpoint_create(&bad, &invalid, &diagnostic) == SULFUR_STATUS_INITIALIZATION_FAILED &&
        !invalid && diagnostic.status == SULFUR_STATUS_INITIALIZATION_FAILED &&
        strstr(diagnostic.message, "bind address") != NULL, "report invalid bind address", &diagnostic);
    handshake(server, "localhost", "/session", argv[1], true);
    handshake(server, "127.0.0.1", "/session", argv[1], false);
    handshake(server, "localhost", "/session", argv[4], false);
    handshake(server, "localhost", "/missing", argv[1], false);
    check(set_environment("SSL_CERT_FILE", argv[1]) == 0, "set default CA fixture", NULL);
    handshake(server, "localhost", "/session", NULL, true);
    sulfur_webtransport_endpoint_destroy(server);
    constrained_transport(&config, argv[1]);
    deadline_tests(&config, argv[1]);
    multiple_paths(&config, argv[1]);

    config.allow_native_clients = false;
    config.allowed_origin = "https://allowed.example";
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create browser-Origin-only server", &diagnostic);
    handshake(server, "localhost", "/session", argv[1], false);
    sulfur_webtransport_endpoint_destroy(server);

    config.certificate_file = argv[4];
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INITIALIZATION_FAILED &&
        server == NULL && diagnostic.status == SULFUR_STATUS_INITIALIZATION_FAILED && diagnostic.message[0],
        "reject mismatched certificate and key", &diagnostic);
    return 0;
}
