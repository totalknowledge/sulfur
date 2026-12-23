#include <sulfur/format/audio/opus_webtransport.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { CONTROL_SIZE = 16, CLOCK_SIZE = 32, NANOSECONDS = 1000000000, RATE_INTERVAL_NS = 100000000 };

typedef struct receiver_route {
    sulfur_audio_opus_control offer;
    bool local, accepted;
    sulfur_audio_opus_sender *sender;
    sulfur_audio_opus_receiver *receiver;
    uint64_t last_clock_frame, last_clock_time;
    uint64_t rate_frame, rate_time, local_frame, local_time;
    uint64_t anchor_media, anchor_audio;
    uint32_t codec_latency;
    double remote_rate, local_rate, ratio, pending_frames, anchor_delay;
    bool anchored;
} receiver_route;

struct sulfur_audio_opus_webtransport {
    sulfur_webtransport_session *session;
    sulfur_webtransport_stream *control;
    size_t max_receivers, count;
    size_t tx_offset, tx_size, rx_size;
    uint8_t tx[CLOCK_SIZE], rx[CLOCK_SIZE];
    bool control_failed, negotiated;
    uint8_t min_version, max_version, version, capabilities;
    uint32_t highest_id[2];
    bool has_id[2];
    receiver_route routes[];
};

static receiver_route *find_track(sulfur_audio_opus_webtransport *bridge, uint32_t id, bool local)
{
    for (size_t i = 0; i < bridge->count; ++i) {
        if (bridge->routes[i].offer.stream.stream_id == id && bridge->routes[i].local == local) {
            return &bridge->routes[i];
        }
    }
    return NULL;
}

static void remove_track(sulfur_audio_opus_webtransport *bridge, receiver_route *track)
{
    *track = bridge->routes[--bridge->count];
}

static bool same_stream(const sulfur_audio_opus_stream_description *left, const sulfur_audio_opus_stream_description *right)
{
    return left->stream_id == right->stream_id && left->channel_count == right->channel_count &&
        left->packet_frames == right->packet_frames && left->positional == right->positional;
}

static sulfur_status ready(const sulfur_audio_opus_webtransport *bridge)
{
    if (bridge->control_failed || sulfur_webtransport_session_state(bridge->session, NULL) != SULFUR_WEBTRANSPORT_OPEN) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (!bridge->negotiated) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_webtransport_stream_information info;
    if (sulfur_webtransport_stream_get_information(bridge->control, &info) != SULFUR_STATUS_SUCCESS ||
        info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN || info.receive != SULFUR_WEBTRANSPORT_STREAM_OPEN) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return bridge->version == 0 ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_SUCCESS;
}

static uint8_t stream_flags(const sulfur_audio_opus_control *message)
{
    return (message->stream.positional ? 1U : 0) | (message->voice ? 2U : 0);
}

sulfur_status sulfur_audio_opus_webtransport_create(sulfur_webtransport_session *session,
    sulfur_webtransport_stream *control, size_t max_receivers, sulfur_audio_opus_webtransport **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_webtransport_stream_information info;
    if (session == NULL || max_receivers == 0 || max_receivers > (SIZE_MAX - sizeof(**out)) / sizeof(receiver_route) ||
        sulfur_webtransport_stream_get_session(control) != session ||
        sulfur_webtransport_stream_get_information(control, &info) != SULFUR_STATUS_SUCCESS ||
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
    receiver_route *track = find_track(bridge, stream_id, false);
    if (bridge->negotiated) {
        if (track == NULL) {
            return receiver == NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (receiver != NULL) {
            sulfur_audio_opus_stream_description desc;
            if ((track->receiver != NULL && track->receiver != receiver) ||
                sulfur_audio_opus_receiver_get_stream(receiver, &desc) != SULFUR_STATUS_SUCCESS ||
                !same_stream(&desc, &track->offer.stream)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (receiver == NULL) {
            track->anchored = false;
            track->pending_frames = 0.0;
        }
        track->receiver = receiver;
        return SULFUR_STATUS_SUCCESS;
    }
    if (track != NULL) {
        if (receiver == NULL) {
            remove_track(bridge, track);
        } else {
            track->receiver = receiver;
        }
    } else if (receiver != NULL) {
        if (bridge->count == bridge->max_receivers) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        bridge->routes[bridge->count++] = (receiver_route){.offer.stream.stream_id = stream_id, .receiver = receiver};
    }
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
    if (bridge->tx_size == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t written;
    sulfur_status status = sulfur_webtransport_stream_write(bridge->control, bridge->tx + bridge->tx_offset,
        bridge->tx_size - bridge->tx_offset, &written);
    bridge->tx_offset += written;
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY) {
        bridge->control_failed = true;
        return status;
    }
    if (bridge->tx_offset != bridge->tx_size) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    bridge->tx_size = 0;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status queue_control(sulfur_audio_opus_webtransport *bridge, const uint8_t *bytes, size_t size)
{
    sulfur_status status = sulfur_audio_opus_webtransport_flush(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    memcpy(bridge->tx, bytes, size);
    bridge->tx_offset = 0;
    bridge->tx_size = size;
    status = sulfur_audio_opus_webtransport_flush(bridge);
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_audio_opus_webtransport_create_negotiated(sulfur_webtransport_session *session,
    sulfur_webtransport_stream *control, const sulfur_audio_opus_webtransport_configuration *config,
    sulfur_audio_opus_webtransport **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (config == NULL || config->min_version == 0 || config->min_version > config->max_version) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config->min_version > SULFUR_AUDIO_OPUS_WEBTRANSPORT_VERSION) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_opus_webtransport *bridge;
    sulfur_status status = sulfur_audio_opus_webtransport_create(session, control, config->max_tracks, &bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bridge->negotiated = true;
    bridge->min_version = config->min_version;
    bridge->max_version = SULFUR_AUDIO_OPUS_WEBTRANSPORT_VERSION;
    bridge->capabilities = (config->positional ? 1U : 0) | (config->voice ? 2U : 0);
    const uint8_t bytes[CONTROL_SIZE] = {'S', 'A', 'O', 'C', 1, SULFUR_AUDIO_OPUS_CONTROL_HELLO,
        bridge->capabilities, bridge->min_version, bridge->max_version};
    status = queue_control(bridge, bytes, sizeof(bytes));
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = bridge;
    } else {
        sulfur_audio_opus_webtransport_destroy(bridge);
    }
    return status;
}

sulfur_status sulfur_audio_opus_webtransport_get_protocol(const sulfur_audio_opus_webtransport *bridge,
    uint8_t *version, bool *positional, bool *voice)
{
    if (bridge == NULL || !bridge->negotiated || version == NULL || positional == NULL || voice == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ready(bridge);
    if (status == SULFUR_STATUS_SUCCESS) {
        *version = bridge->version;
        *positional = (bridge->capabilities & 1U) != 0;
        *voice = (bridge->capabilities & 2U) != 0;
    }
    return status;
}

static void store_integer(uint8_t *bytes, size_t size, uint64_t value)
{
    while (size != 0) {
        bytes[--size] = (uint8_t)value;
        value >>= 8;
    }
}

static uint64_t load_integer(const uint8_t *bytes, size_t size)
{
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

static void control_header(uint8_t *bytes, const sulfur_audio_opus_control *message)
{
    memcpy(bytes, "SAOC", 4);
    bytes[4] = SULFUR_AUDIO_OPUS_WEBTRANSPORT_VERSION;
    bytes[5] = (uint8_t)message->kind;
    bytes[6] = stream_flags(message);
    bytes[7] = (uint8_t)message->stream.channel_count;
    store_integer(bytes + 8, 4, message->stream.stream_id);
    store_integer(bytes + 12, 2, message->stream.packet_frames);
}

static sulfur_status offer_status(const sulfur_audio_opus_webtransport *bridge, const sulfur_audio_opus_control *offer,
    bool local)
{
    if ((stream_flags(offer) & ~bridge->capabilities) != 0 ||
        sulfur_audio_opus_stream_validate(&offer->stream, offer->voice) != SULFUR_STATUS_SUCCESS ||
        (bridge->has_id[local] && offer->stream.stream_id <= bridge->highest_id[local])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return bridge->count < bridge->max_receivers ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY;
}

static receiver_route *add_offer(sulfur_audio_opus_webtransport *bridge, const sulfur_audio_opus_control *offer,
    bool local)
{
    bridge->has_id[local] = true;
    bridge->highest_id[local] = offer->stream.stream_id;
    receiver_route *track = &bridge->routes[bridge->count++];
    *track = (receiver_route){.offer = *offer, .local = local, .ratio = 1.0};
    return track;
}

sulfur_status sulfur_audio_opus_webtransport_offer(sulfur_audio_opus_webtransport *bridge, sulfur_audio_opus_sender *sender)
{
    sulfur_audio_opus_control offer = {.kind = SULFUR_AUDIO_OPUS_CONTROL_OFFER};
    if (bridge == NULL || !bridge->negotiated ||
        sulfur_audio_opus_sender_get_stream(sender, &offer.stream, &offer.voice) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ready(bridge);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = offer_status(bridge, &offer, true);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint8_t bytes[CONTROL_SIZE] = {0};
    control_header(bytes, &offer);
    uint32_t latency;
    sulfur_audio_opus_sender_get_latency(sender, &latency);
    store_integer(bytes + 14, 2, latency);
    status = queue_control(bridge, bytes, sizeof(bytes));
    if (status == SULFUR_STATUS_SUCCESS) {
        add_offer(bridge, &offer, true)->sender = sender;
    }
    return status;
}

sulfur_status sulfur_audio_opus_webtransport_control_send(sulfur_audio_opus_webtransport *bridge,
    const sulfur_audio_opus_control *message)
{
    if (bridge == NULL || message == NULL || (unsigned)message->kind < SULFUR_AUDIO_OPUS_CONTROL_OFFER ||
        (unsigned)message->kind > SULFUR_AUDIO_OPUS_CONTROL_STOP || message->stream.channel_count > UINT8_MAX ||
        message->stream.packet_frames > UINT16_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    receiver_route *track = NULL;
    if (bridge->negotiated) {
        sulfur_status status = ready(bridge);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        track = find_track(bridge, message->stream.stream_id, message->kind == SULFUR_AUDIO_OPUS_CONTROL_STOP);
        if (message->kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER || track == NULL ||
            (message->kind != SULFUR_AUDIO_OPUS_CONTROL_STOP && track->accepted) ||
            (message->kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT &&
                (track->receiver == NULL || !same_stream(&track->offer.stream, &message->stream) ||
                    message->voice != track->offer.voice))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    uint8_t bytes[CONTROL_SIZE] = {0};
    control_header(bytes, message);
    sulfur_status status = queue_control(bridge, bytes, sizeof(bytes));
    if (status == SULFUR_STATUS_SUCCESS && track != NULL) {
        if (message->kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT) {
            track->accepted = true;
        } else {
            remove_track(bridge, track);
        }
    }
    return status;
}

static void update_rate(uint64_t frame, uint64_t time, uint64_t *base_frame, uint64_t *base_time, double *rate)
{
    if (*base_time == 0) {
        *base_frame = frame;
        *base_time = time;
    } else if (time > *base_time && time - *base_time >= RATE_INTERVAL_NS && frame > *base_frame) {
        const double measured = (double)(frame - *base_frame) * NANOSECONDS / (double)(time - *base_time);
        if (measured >= 0.99 * SULFUR_AUDIO_OPUS_SAMPLE_RATE && measured <= 1.01 * SULFUR_AUDIO_OPUS_SAMPLE_RATE) {
            *rate = *rate == 0 ? measured : 0.75 * *rate + 0.25 * measured;
        }
        *base_frame = frame;
        *base_time = time;
    }
}

static sulfur_status receive_negotiated(sulfur_audio_opus_webtransport *bridge, sulfur_audio_opus_control *message,
    const uint8_t *bytes)
{
    if (message->kind == SULFUR_AUDIO_OPUS_CONTROL_HELLO) {
        const uint8_t min_version = bytes[7], max_version = bytes[8];
        const uint8_t reserved[5] = {0};
        if (memcmp(bytes + 9, reserved, sizeof(reserved)) != 0) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        if (bridge->version != 0 || min_version == 0 || min_version > max_version ||
            max_version < bridge->min_version || min_version > bridge->max_version) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        bridge->version = max_version < bridge->max_version ? max_version : bridge->max_version;
        bridge->capabilities &= bytes[6];
        *message = (sulfur_audio_opus_control){.kind = SULFUR_AUDIO_OPUS_CONTROL_HELLO};
        return SULFUR_STATUS_SUCCESS;
    }
    if (bridge->version == 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    const uint32_t id = message->stream.stream_id;
    if (message->kind == SULFUR_AUDIO_OPUS_CONTROL_OFFER) {
        const uint32_t codec_latency = (uint32_t)load_integer(bytes + 14, 2);
        if (codec_latency > SULFUR_AUDIO_OPUS_SAMPLE_RATE / 50) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        const sulfur_status status = offer_status(bridge, message, false);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            const sulfur_audio_opus_control rejected = {.kind = SULFUR_AUDIO_OPUS_CONTROL_REJECT, .stream.stream_id = id};
            uint8_t reply[CONTROL_SIZE] = {0};
            control_header(reply, &rejected);
            const sulfur_status queued = queue_control(bridge, reply, sizeof(reply));
            if (queued != SULFUR_STATUS_SUCCESS) {
                return queued;
            }
            bridge->has_id[false] = true;
            bridge->highest_id[false] = id;
            message->kind = SULFUR_AUDIO_OPUS_CONTROL_OFFER_REJECTED;
            return SULFUR_STATUS_SUCCESS;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        add_offer(bridge, message, false)->codec_latency = codec_latency;
        return SULFUR_STATUS_SUCCESS;
    }
    const bool local = message->kind == SULFUR_AUDIO_OPUS_CONTROL_ACCEPT || message->kind == SULFUR_AUDIO_OPUS_CONTROL_REJECT;
    receiver_route *track = find_track(bridge, id, local);
    if (track == NULL) {
        if (bridge->has_id[local] && id <= bridge->highest_id[local]) {
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    switch (message->kind) {
    case SULFUR_AUDIO_OPUS_CONTROL_ACCEPT:
        if (track->accepted || !same_stream(&track->offer.stream, &message->stream) ||
            track->offer.voice != message->voice) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        track->accepted = true;
        break;
    case SULFUR_AUDIO_OPUS_CONTROL_CLOCK: {
        const uint64_t frame = load_integer(bytes + 16, 8), time = load_integer(bytes + 24, 8);
        if (!track->accepted || time == 0 || bytes[6] != 0 || bytes[7] != 0 || bytes[12] != 0 || bytes[13] != 0 ||
            (track->last_clock_time != 0 && (time <= track->last_clock_time || frame <= track->last_clock_frame))) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        track->last_clock_time = time;
        track->last_clock_frame = frame;
        update_rate(frame, time, &track->rate_frame, &track->rate_time, &track->remote_rate);
        break;
    }
    case SULFUR_AUDIO_OPUS_CONTROL_REJECT:
        if (track->accepted) {
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        remove_track(bridge, track);
        break;
    case SULFUR_AUDIO_OPUS_CONTROL_STOP:
        if (track->receiver != NULL) {
            const sulfur_status status = sulfur_audio_opus_receiver_reset(track->receiver);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        remove_track(bridge, track);
        break;
    default:
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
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
    uint8_t *bytes = bridge->rx;
    size_t needed = bridge->rx_size >= CONTROL_SIZE && bytes[5] == SULFUR_AUDIO_OPUS_CONTROL_CLOCK ? CLOCK_SIZE : CONTROL_SIZE;
    while (bridge->rx_size < needed) {
        size_t count;
        sulfur_status status = sulfur_webtransport_stream_read(bridge->control, bytes + bridge->rx_size,
            needed - bridge->rx_size, &count);
        if (status != SULFUR_STATUS_SUCCESS || count == 0) {
            if (status != SULFUR_STATUS_RESOURCE_BUSY) {
                bridge->control_failed = true;
            }
            return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_TRANSFER_FAILED : status;
        }
        bridge->rx_size += count;
        if (bridge->rx_size >= CONTROL_SIZE && bytes[5] == SULFUR_AUDIO_OPUS_CONTROL_CLOCK && bridge->negotiated) {
            needed = CLOCK_SIZE;
        }
    }
    bridge->rx_size = 0;
    if (memcmp(bytes, "SAOC", 4) != 0 || bytes[4] != SULFUR_AUDIO_OPUS_WEBTRANSPORT_VERSION ||
        bytes[5] < SULFUR_AUDIO_OPUS_CONTROL_OFFER ||
        bytes[5] > (bridge->negotiated ? SULFUR_AUDIO_OPUS_CONTROL_CLOCK : SULFUR_AUDIO_OPUS_CONTROL_STOP) ||
        bytes[6] > 3 || ((!bridge->negotiated || bytes[5] != SULFUR_AUDIO_OPUS_CONTROL_OFFER) &&
            (bytes[14] != 0 || bytes[15] != 0))) {
        bridge->control_failed = true;
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    *message = (sulfur_audio_opus_control){
        .kind = (sulfur_audio_opus_control_kind)bytes[5],
        .voice = (bytes[6] & 2U) != 0,
        .stream = {.positional = (bytes[6] & 1U) != 0, .channel_count = bytes[7],
            .stream_id = (uint32_t)load_integer(bytes + 8, 4), .packet_frames = (uint32_t)load_integer(bytes + 12, 2)},
    };
    if (!bridge->negotiated) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = receive_negotiated(bridge, message, bytes);
    if (status == SULFUR_STATUS_RESOURCE_BUSY) {
        bridge->rx_size = needed;
    } else if (status != SULFUR_STATUS_SUCCESS) {
        bridge->control_failed = true;
    }
    return status;
}

static size_t audio_datagram_capacity(sulfur_audio_opus_webtransport *bridge)
{
    const size_t limit = sulfur_webtransport_datagram_max_payload(bridge->session);
    return limit < SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE ? limit : SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE;
}

static sulfur_status sender_ready(sulfur_audio_opus_webtransport *bridge, sulfur_audio_opus_sender *sender)
{
    sulfur_status status = ready(bridge);
    if (status != SULFUR_STATUS_SUCCESS || !bridge->negotiated) {
        return status;
    }
    sulfur_audio_opus_stream_description desc;
    bool voice;
    status = sulfur_audio_opus_sender_get_stream(sender, &desc, &voice);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    receiver_route *track = find_track(bridge, desc.stream_id, true);
    return track != NULL && track->sender == sender && track->accepted ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY;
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
    sulfur_status status = sender_ready(bridge, sender);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t size;
    const size_t capacity = audio_datagram_capacity(bridge);
    if (capacity == 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    status = sulfur_audio_opus_sender_encode(sender, media_frame, source, position, bytes, capacity, &size);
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
    sulfur_status status = sender_ready(bridge, sender);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t size;
    const size_t capacity = audio_datagram_capacity(bridge);
    if (capacity == 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    status = sulfur_audio_opus_sender_capture(sender, capture, media_frame, position, bytes, capacity, &size);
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
    sulfur_status status = ready(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0; i < max_datagrams; ++i) {
        uint8_t bytes[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
        uint64_t arrival;
        size_t size;
        status = sulfur_webtransport_datagram_receive_timed(bridge->session, bytes, sizeof(bytes), &size, &arrival);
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
            receiver_route *track = find_track(bridge, id, false);
            if (track != NULL && track->receiver != NULL && (!bridge->negotiated || track->accepted)) {
                pushed = sulfur_audio_opus_receiver_push(track->receiver, bytes, size, arrival) == SULFUR_STATUS_SUCCESS;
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

sulfur_status sulfur_audio_opus_webtransport_publish_clock(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    const sulfur_audio_clock *media_clock)
{
    if (bridge == NULL || !bridge->negotiated || media_clock == NULL || !media_clock->timed ||
        media_clock->monotonic_ns == 0 || media_clock->sample_rate != SULFUR_AUDIO_OPUS_SAMPLE_RATE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ready(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    receiver_route *track = find_track(bridge, stream_id, true);
    if (track == NULL || !track->accepted || (track->last_clock_time != 0 &&
        (media_clock->frame <= track->last_clock_frame || media_clock->monotonic_ns <= track->last_clock_time))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t bytes[CLOCK_SIZE] = {0};
    const sulfur_audio_opus_control clock = {.kind = SULFUR_AUDIO_OPUS_CONTROL_CLOCK, .stream.stream_id = stream_id};
    control_header(bytes, &clock);
    store_integer(bytes + 16, 8, media_clock->frame);
    store_integer(bytes + 24, 8, media_clock->monotonic_ns);
    status = queue_control(bridge, bytes, sizeof(bytes));
    if (status == SULFUR_STATUS_SUCCESS) {
        track->last_clock_frame = media_clock->frame;
        track->last_clock_time = media_clock->monotonic_ns;
    }
    return status;
}

sulfur_status sulfur_audio_opus_webtransport_playout(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    const sulfur_audio_clock *playback_clock, uint64_t audio_frame, sulfur_audio_opus_playout *playout,
    size_t *output_frames)
{
    if (bridge == NULL || !bridge->negotiated || playback_clock == NULL || output_frames == NULL ||
        playback_clock->sample_rate != SULFUR_AUDIO_OPUS_SAMPLE_RATE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *output_frames = 0;
    sulfur_status status = ready(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    receiver_route *track = find_track(bridge, stream_id, false);
    if (track == NULL || !track->accepted || track->receiver == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!playback_clock->timed) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    update_rate(playback_clock->frame, playback_clock->monotonic_ns, &track->local_frame, &track->local_time, &track->local_rate);
    const double remote_rate = track->remote_rate == 0 ? SULFUR_AUDIO_OPUS_SAMPLE_RATE : track->remote_rate;
    const double local_rate = track->local_rate == 0 ? SULFUR_AUDIO_OPUS_SAMPLE_RATE : track->local_rate;
    sulfur_audio_clock clock = *playback_clock;
    clock.sample_rate = (uint32_t)llround(local_rate);
    uint64_t presentation_ns;
    status = sulfur_audio_clock_time_at(&clock, audio_frame, &presentation_ns);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float ratio = (float)fmin(1.005, fmax(0.995, remote_rate / local_rate));
    status = sulfur_audio_opus_receiver_playout_rate(track->receiver, presentation_ns, audio_frame,
        ratio, playout, output_frames);
    if (status == SULFUR_STATUS_SUCCESS) {
        track->anchor_media = playout->media_frame;
        track->anchor_audio = audio_frame;
        track->anchor_delay = track->pending_frames;
        track->pending_frames += track->offer.stream.packet_frames - (double)*output_frames * ratio;
        track->ratio = ratio;
        track->anchored = true;
    }
    return status;
}

sulfur_status sulfur_audio_opus_webtransport_video_sync(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    const sulfur_audio_clock *playback_clock, uint64_t video_pts_ns, uint64_t video_duration_ns,
    uint64_t now_ns, sulfur_audio_video_sync_result *result)
{
    if (bridge == NULL || !bridge->negotiated || playback_clock == NULL ||
        playback_clock->sample_rate != SULFUR_AUDIO_OPUS_SAMPLE_RATE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ready(bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    receiver_route *track = find_track(bridge, stream_id, false);
    if (track == NULL || !track->anchored) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_audio_clock media = {.timed = true, .sample_rate = SULFUR_AUDIO_OPUS_SAMPLE_RATE};
    uint64_t anchor;
    status = sulfur_audio_clock_time_at(&media, track->anchor_media, &anchor);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool earlier = video_pts_ns < anchor;
    const uint64_t delta = earlier ? anchor - video_pts_ns : video_pts_ns - anchor;
    const long double signed_delta = earlier ? -(long double)delta : (long double)delta;
    const long double latency = (track->codec_latency + (long double)track->anchor_delay) * NANOSECONDS / SULFUR_AUDIO_OPUS_SAMPLE_RATE;
    sulfur_audio_clock clock = *playback_clock;
    if (track->local_rate != 0) {
        clock.sample_rate = (uint32_t)llround(track->local_rate);
    }
    const long double adjusted = (signed_delta + latency) * SULFUR_AUDIO_OPUS_SAMPLE_RATE / (clock.sample_rate * track->ratio);
    if (adjusted <= -(long double)UINT64_MAX || adjusted >= (long double)UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t elapsed = (uint64_t)fabsl(adjusted);
    return sulfur_audio_video_sync(&clock, track->anchor_audio, adjusted < 0 ? elapsed : 0,
        adjusted < 0 ? 0 : elapsed, video_duration_ns, now_ns, result);
}
