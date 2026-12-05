#include <sulfur/format/audio/opus_webtransport.h>

#include <stdlib.h>
#include <string.h>

enum { CONTROL_SIZE = 16 };

typedef struct receiver_route {
    uint32_t id;
    sulfur_audio_opus_receiver *receiver;
} receiver_route;

struct sulfur_audio_opus_webtransport {
    sulfur_webtransport_session *session;
    sulfur_webtransport_stream *control;
    size_t max_receivers, count;
    size_t tx_offset, rx_size;
    uint8_t tx[CONTROL_SIZE], rx[CONTROL_SIZE];
    bool tx_pending, control_failed;
    receiver_route routes[];
};

sulfur_status sulfur_audio_opus_webtransport_create(sulfur_webtransport_session *session,
    sulfur_webtransport_stream *control, size_t max_receivers, sulfur_audio_opus_webtransport **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_webtransport_stream_info info;
    if (session == NULL || max_receivers == 0 || max_receivers > (SIZE_MAX - sizeof(**out)) / sizeof(receiver_route) ||
        sulfur_webtransport_stream_get_session(control) != session ||
        sulfur_webtransport_stream_get_info(control, &info) != SULFUR_STATUS_SUCCESS ||
        info.direction != SULFUR_WEBTRANSPORT_BIDIRECTIONAL || info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN ||
        info.receive != SULFUR_WEBTRANSPORT_STREAM_OPEN ||
        sulfur_webtransport_session_state(session, NULL) != SULFUR_WEBTRANSPORT_OPEN) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_opus_webtransport *bridge = calloc(1, sizeof(*bridge) + max_receivers * sizeof(receiver_route));
    if (bridge == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    bridge->session = session;
    bridge->control = control;
    bridge->max_receivers = max_receivers;
    *out = bridge;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_opus_webtransport_destroy(sulfur_audio_opus_webtransport *bridge)
{
    free(bridge);
}

sulfur_status sulfur_audio_opus_webtransport_bind(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    sulfur_audio_opus_receiver *receiver)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < bridge->count; ++i) {
        if (bridge->routes[i].id == stream_id) {
            if (receiver == NULL) {
                bridge->routes[i] = bridge->routes[--bridge->count];
            } else {
                bridge->routes[i].receiver = receiver;
            }
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (receiver == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (bridge->count == bridge->max_receivers) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    bridge->routes[bridge->count++] = (receiver_route){.id = stream_id, .receiver = receiver};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_webtransport_flush(sulfur_audio_opus_webtransport *bridge)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bridge->control_failed) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (!bridge->tx_pending) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t written;
    sulfur_status status = sulfur_webtransport_stream_write(bridge->control, bridge->tx + bridge->tx_offset,
        sizeof(bridge->tx) - bridge->tx_offset, &written);
    bridge->tx_offset += written;
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY) {
        bridge->control_failed = true;
        return status;
    }
    bridge->tx_pending = bridge->tx_offset != sizeof(bridge->tx);
    return bridge->tx_pending ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_webtransport_control_send(sulfur_audio_opus_webtransport *bridge,
    const sulfur_audio_opus_control *message)
{
    if (bridge == NULL || message == NULL || (unsigned)message->kind < SULFUR_AUDIO_OPUS_CONTROL_OFFER ||
        (unsigned)message->kind > SULFUR_AUDIO_OPUS_CONTROL_STOP || message->stream.channel_count > UINT8_MAX ||
        message->stream.packet_frames > UINT16_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_opus_webtransport_flush(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t id = message->stream.stream_id;
    const uint32_t frames = message->stream.packet_frames;
    const uint8_t bytes[CONTROL_SIZE] = {'S', 'A', 'O', 'C', 1, (uint8_t)message->kind,
        (uint8_t)((message->stream.positional ? 1U : 0) | (message->voice ? 2U : 0)),
        (uint8_t)message->stream.channel_count, (uint8_t)(id >> 24), (uint8_t)(id >> 16), (uint8_t)(id >> 8),
        (uint8_t)id, (uint8_t)(frames >> 8), (uint8_t)frames, 0, 0};
    memcpy(bridge->tx, bytes, sizeof(bytes));
    bridge->tx_offset = 0;
    bridge->tx_pending = true;
    status = sulfur_audio_opus_webtransport_flush(bridge);
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_audio_opus_webtransport_control_receive(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_control *message)
{
    if (bridge == NULL || message == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bridge->control_failed) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    size_t count;
    sulfur_status status = sulfur_webtransport_stream_read(bridge->control, bridge->rx + bridge->rx_size,
        sizeof(bridge->rx) - bridge->rx_size, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (count == 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    bridge->rx_size += count;
    if (bridge->rx_size != sizeof(bridge->rx)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    bridge->rx_size = 0;
    const uint8_t *bytes = bridge->rx;
    if (memcmp(bytes, "SAOC", 4) != 0 || bytes[4] != 1 ||
        bytes[5] < SULFUR_AUDIO_OPUS_CONTROL_OFFER || bytes[5] > SULFUR_AUDIO_OPUS_CONTROL_STOP ||
        bytes[6] > 3 || bytes[14] != 0 || bytes[15] != 0) {
        bridge->control_failed = true;
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    *message = (sulfur_audio_opus_control){
        .kind = (sulfur_audio_opus_control_kind)bytes[5],
        .voice = (bytes[6] & 2U) != 0,
        .stream = {.positional = (bytes[6] & 1U) != 0, .channel_count = bytes[7],
            .stream_id = (uint32_t)bytes[8] << 24 | (uint32_t)bytes[9] << 16 | (uint32_t)bytes[10] << 8 | bytes[11],
            .packet_frames = (uint32_t)bytes[12] << 8 | bytes[13]},
    };
    return SULFUR_STATUS_SUCCESS;
}

static size_t audio_datagram_capacity(sulfur_audio_opus_webtransport *bridge)
{
    const size_t limit = sulfur_webtransport_datagram_max_payload(bridge->session);
    return limit < SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE ? limit : SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE;
}

sulfur_status sulfur_audio_opus_webtransport_send(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_sender *sender, uint64_t media_frame, const sulfur_audio_buffer_view *source,
    const sulfur_vec3d *position, uint32_t lifetime_ms, bool *packet_consumed)
{
    if (packet_consumed != NULL) {
        *packet_consumed = false;
    }
    if (bridge == NULL || lifetime_ms == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t size;
    const size_t capacity = audio_datagram_capacity(bridge);
    if (capacity == 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_audio_opus_sender_encode(sender, media_frame, source, position, bytes, capacity, &size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (packet_consumed != NULL) {
        *packet_consumed = true;
    }
    return sulfur_webtransport_datagram_send_expiring(bridge->session, bytes, size, lifetime_ms);
}

sulfur_status sulfur_audio_opus_webtransport_capture(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_sender *sender, sulfur_audio_stream *capture, uint64_t media_frame,
    const sulfur_vec3d *position, uint32_t lifetime_ms, bool *packet_consumed)
{
    if (packet_consumed != NULL) {
        *packet_consumed = false;
    }
    if (bridge == NULL || lifetime_ms == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t size;
    const size_t capacity = audio_datagram_capacity(bridge);
    if (capacity == 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_audio_opus_sender_capture(sender, capture, media_frame, position, bytes, capacity, &size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (packet_consumed != NULL) {
        *packet_consumed = true;
    }
    return sulfur_webtransport_datagram_send_expiring(bridge->session, bytes, size, lifetime_ms);
}

sulfur_status sulfur_audio_opus_webtransport_receive(sulfur_audio_opus_webtransport *bridge,
    size_t max_datagrams, size_t *routed, size_t *discarded)
{
    if (bridge == NULL || max_datagrams == 0 || routed == NULL || discarded == NULL || routed == discarded) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *routed = 0;
    *discarded = 0;
    for (size_t i = 0; i < max_datagrams; ++i) {
        uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
        uint64_t arrival;
        size_t size;
        sulfur_status status = sulfur_webtransport_datagram_receive_timed(bridge->session, bytes, sizeof(bytes), &size, &arrival);
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            (void)sulfur_webtransport_datagram_discard(bridge->session);
            ++*discarded;
            continue;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
        }
        uint32_t id;
        bool pushed = false;
        if (sulfur_audio_opus_datagram_stream_id(bytes, size, &id) == SULFUR_STATUS_SUCCESS) {
            for (size_t route = 0; route < bridge->count; ++route) {
                if (bridge->routes[route].id == id) {
                    pushed = sulfur_audio_opus_receiver_push(bridge->routes[route].receiver, bytes, size, arrival) ==
                        SULFUR_STATUS_SUCCESS;
                    break;
                }
            }
        }
        if (pushed) {
            ++*routed;
        } else {
            ++*discarded;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
