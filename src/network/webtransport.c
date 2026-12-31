#define _POSIX_C_SOURCE 200809L
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#ifndef _WIN32
#include <pthread.h>
#include <unistd.h>
#endif
#include <sulfur/webtransport.h>

#include <errno.h>
#include <limits.h>
#ifndef _WIN32
#include <netdb.h>
#include <stddef.h>
#include <poll.h>
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/pem.h>
#include <openssl/x509.h>
#include "pico_webtransport.h"
#include "picoquic_internal.h"
#include "picosocks.h"
#include "tls_api.h"
#include "platform/platform_internal.h"
#ifdef _WIN32
#undef interface
#endif

typedef struct byte_queue {
    size_t capacity, head, size;
    uint8_t *data;
} byte_queue;

typedef struct datagram {
    struct datagram *next;
    size_t size;
    uint64_t deadline;
    uint64_t arrival_ns;
    uint8_t data[];
} datagram;

typedef struct datagram_queue {
    datagram *first, *last;
    uint32_t count;
} datagram_queue;

struct sulfur_webtransport_endpoint {
    picoquic_quic_t *quic;
    SOCKET_TYPE socket;
    struct sockaddr_storage address;
    uint16_t port;
    uint32_t max_sessions, session_count;
    sulfur_webtransport_session *sessions;
    picohttp_server_parameters_t server;
    picohttp_server_path_item_t *routes;
    size_t route_count;
    char *origin;
    bool allow_native;
    sulfur_webtransport_options options;
    size_t allocated;
    uint64_t id, next_session;
    uint32_t pending_events;
    sulfur_event_loop *loop;
    sulfur_event_context *events;
    sulfur_event_source source;
    sulfur_event_timer timer;
};

struct sulfur_webtransport_session {
    sulfur_webtransport_endpoint *endpoint;
    sulfur_webtransport_session *next;
    picoquic_cnx_t *connection;
    h3zero_stream_ctx_t *control;
    sulfur_webtransport_state state;
    sulfur_webtransport_diagnostic diagnostic;
    bool accepted;
    uint64_t id, deadline;
    sulfur_webtransport_stream *streams;
    size_t allocated;
    uint32_t stream_count, close_code;
    char close_reason[509];
    bool close_sent;
    uint32_t pending_events;
    picowt_capsule_t capsule;
    datagram_queue incoming, outgoing;
    sulfur_webtransport_datagram_stats stats;
    size_t path_size;
    char path[];
};

struct sulfur_webtransport_stream {
    sulfur_webtransport_session *session;
    sulfur_webtransport_stream *next;
    h3zero_stream_ctx_t *backend;
    sulfur_webtransport_stream_information info;
    byte_queue send, receive;
    size_t allocation;
    bool accepted, finish_requested, write_blocked;
    uint32_t pending_events;
    uint8_t storage[];
};

static pthread_once_t backend_once = PTHREAD_ONCE_INIT;
static atomic_uint_fast64_t endpoint_ids = 1;
const sulfur_event_type sulfur_webtransport_event_type = {.size = sizeof(sulfur_webtransport_event)};
static void wake_endpoint(sulfur_webtransport_endpoint *endpoint);

static void notify(sulfur_webtransport_endpoint *endpoint, sulfur_webtransport_session *session,
    sulfur_webtransport_stream *stream, sulfur_webtransport_event_kind kind, sulfur_status status)
{
    if (endpoint->events != NULL) {
        const sulfur_webtransport_event event = {.kind = kind, .endpoint_id = endpoint->id,
            .session_id = session == NULL ? 0 : session->id, .stream_id = stream == NULL ? UINT64_MAX : stream->info.id,
            .status = status};
        if (sulfur_event_enqueue(endpoint->events, &sulfur_webtransport_event_type, &event) != SULFUR_STATUS_SUCCESS) {
            uint32_t *pending = stream != NULL ? &stream->pending_events :
                session != NULL ? &session->pending_events : &endpoint->pending_events;
            *pending |= 1U << kind;
        }
    }
}

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

static void queue_write(byte_queue *queue, const void *data, size_t size)
{
    if (size != 0) {
        const size_t tail = (queue->head + queue->size) % queue->capacity;
        const size_t first = minimum(size, queue->capacity - tail);
        memcpy(queue->data + tail, data, first);
        memcpy(queue->data, (const uint8_t *)data + first, size - first);
        queue->size += size;
    }
}

static void queue_read(byte_queue *queue, void *data, size_t size)
{
    if (size != 0) {
        const size_t first = minimum(size, queue->capacity - queue->head);
        memcpy(data, queue->data + queue->head, first);
        memcpy((uint8_t *)data + first, queue->data, size - first);
        queue->head = (queue->head + size) % queue->capacity;
        queue->size -= size;
    }
}

static bool reserve(sulfur_webtransport_session *session, size_t size)
{
    sulfur_webtransport_endpoint *endpoint = session->endpoint;
    if (size > endpoint->options.limits.session_bytes - session->allocated ||
        size > endpoint->options.limits.endpoint_bytes - endpoint->allocated) {
        return false;
    }
    session->allocated += size;
    endpoint->allocated += size;
    return true;
}

static void release(sulfur_webtransport_session *session, size_t size)
{
    session->allocated -= size;
    session->endpoint->allocated -= size;
}

static sulfur_status enqueue_datagram(sulfur_webtransport_session *session, datagram_queue *queue,
    uint32_t limit, const void *bytes, size_t size, uint64_t deadline)
{
    const size_t allocation = sizeof(datagram) + size;
    if (queue->count >= limit || !reserve(session, allocation)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    datagram *entry = malloc(allocation);
    if (entry == NULL) {
        release(session, allocation);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *entry = (datagram){.size = size, .deadline = deadline};
    if (queue == &session->incoming) {
        struct timespec now;
        if (sulfur_monotonic_time(&now) == 0) {
            entry->arrival_ns = (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
        }
    }
    if (size != 0) {
        memcpy(entry->data, bytes, size);
    }
    if (queue->last != NULL) {
        queue->last->next = entry;
    } else {
        queue->first = entry;
    }
    queue->last = entry;
    ++queue->count;
    return SULFUR_STATUS_SUCCESS;
}

static void pop_datagram(sulfur_webtransport_session *session, datagram_queue *queue)
{
    datagram *entry = queue->first;
    queue->first = entry->next;
    if (queue->first == NULL) {
        queue->last = NULL;
    }
    --queue->count;
    release(session, sizeof(*entry) + entry->size);
    free(entry);
}

static void expire_datagrams(sulfur_webtransport_session *session, uint64_t now)
{
    datagram_queue *queue = &session->outgoing;
    datagram **link = &queue->first;
    queue->last = NULL;
    while (*link != NULL) {
        datagram *entry = *link;
        if ((entry->deadline != 0 && entry->deadline <= now) ||
            entry->size > sulfur_webtransport_datagram_max_payload(session)) {
            *link = entry->next;
            --queue->count;
            release(session, sizeof(*entry) + entry->size);
            free(entry);
            ++session->stats.outgoing_dropped;
        } else {
            queue->last = entry;
            link = &entry->next;
        }
    }
}

static int provide_datagram(sulfur_webtransport_session *session, void *context, size_t space)
{
    expire_datagrams(session, picoquic_current_time());
    datagram *entry = session->outgoing.first;
    if (entry == NULL) {
        (void)picoquic_mark_datagram_ready(session->connection, 0);
        return 0;
    }
    const uint64_t quarter_id = session->control->stream_id >> 2;
    const size_t prefix = picoquic_frames_varint_encode_length(quarter_id);
    if (space < entry->size + prefix) {
        return 0;
    }
    uint8_t *output = picoquic_provide_datagram_buffer_ex(context, prefix + entry->size,
        entry->next == NULL ? picoquic_datagram_not_active : picoquic_datagram_active_any_path);
    if (output != NULL) {
        (void)picoquic_frames_varint_encode(output, output + prefix, quarter_id);
        memcpy(output + prefix, entry->data, entry->size);
        pop_datagram(session, &session->outgoing);
    }
    return 0;
}

static uint64_t encode_stream_error(uint32_t code)
{
    return H3ZERO_WEBTRANSPORT_APPLICATION_ERROR_FIRST + code + code / 30U;
}

static uint32_t decode_stream_error(uint64_t code)
{
    if (code < H3ZERO_WEBTRANSPORT_APPLICATION_ERROR_FIRST ||
        code > H3ZERO_WEBTRANSPORT_APPLICATION_ERROR_LAST) {
        return 0;
    }
    const uint64_t offset = code - H3ZERO_WEBTRANSPORT_APPLICATION_ERROR_FIRST;
    return (uint32_t)(offset - offset / 31U);
}

static void stream_signal(sulfur_webtransport_stream *stream, sulfur_webtransport_event_kind kind)
{
    notify(stream->session->endpoint, stream->session, stream, kind, SULFUR_STATUS_SUCCESS);
}

static int stream_event(picoquic_cnx_t *connection, uint8_t *bytes, size_t size,
    picohttp_call_back_event_t event, h3zero_stream_ctx_t *backend, void *user)
{
    sulfur_webtransport_stream *stream = user;
    switch (event) {
    case picohttp_callback_post_data:
    case picohttp_callback_post_fin:
        if (stream->info.receive != SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            break;
        }
        if (size > stream->receive.capacity - stream->receive.size) {
            stream->info.receive = SULFUR_WEBTRANSPORT_STREAM_FAILED;
            (void)picoquic_stop_sending(connection, stream->info.id, H3ZERO_WEBTRANSPORT_SESSION_GONE);
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET);
            break;
        }
        if (size != 0) {
            const bool was_empty = stream->receive.size == 0;
            queue_write(&stream->receive, bytes, size);
            if (was_empty) {
                stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_READABLE);
            }
        }
        if (event == picohttp_callback_post_fin) {
            backend->ps.stream_state.is_fin_received = 1;
            stream->info.receive = SULFUR_WEBTRANSPORT_STREAM_FINISHED;
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_COMPLETED);
        }
        break;
    case picohttp_callback_provide_data: {
        if (stream->info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            (void)picoquic_provide_stream_data_buffer(bytes, 0, 0, 0);
            break;
        }
        const size_t count = minimum(size, stream->send.size);
        const bool finish = stream->finish_requested && count == stream->send.size;
        uint8_t *output = picoquic_provide_stream_data_buffer(bytes, count, finish, count < stream->send.size);
        if (output == NULL && (count != 0 || finish)) {
            return -1;
        }
        queue_read(&stream->send, output, count);
        if (finish) {
            backend->ps.stream_state.is_fin_sent = 1;
            stream->info.send = SULFUR_WEBTRANSPORT_STREAM_FINISHED;
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_COMPLETED);
        } else if (count != 0 && stream->write_blocked) {
            stream->write_blocked = false;
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_WRITABLE);
        }
        break;
    }
    case picohttp_callback_reset:
        if (stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            stream->info.receive = SULFUR_WEBTRANSPORT_STREAM_RESET;
            stream->info.receive_error = decode_stream_error(picoquic_get_remote_stream_error(connection, stream->info.id));
            backend->ps.stream_state.is_fin_received = 1;
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET);
        }
        break;
    case picohttp_callback_stop_sending:
        if (stream->info.send == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            const picoquic_stream_head_t *quic_stream = picoquic_find_stream(connection, stream->info.id);
            stream->info.send = SULFUR_WEBTRANSPORT_STREAM_RESET;
            stream->info.send_error = quic_stream == NULL ? 0 : decode_stream_error(quic_stream->remote_stop_error);
            stream->send.size = 0;
            (void)picowt_reset_stream(connection, backend, encode_stream_error(stream->info.send_error));
            stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET);
        }
        break;
    case picohttp_callback_free:
        stream->backend = NULL;
        break;
    default:
        break;
    }
    return 0;
}

static int discarded_stream_event(picoquic_cnx_t *connection, uint8_t *bytes, size_t size,
    picohttp_call_back_event_t event, h3zero_stream_ctx_t *backend, void *user)
{
    (void)connection;
    (void)bytes;
    (void)size;
    (void)event;
    (void)backend;
    (void)user;
    return 0;
}

static void reject_stream(picoquic_cnx_t *connection, h3zero_stream_ctx_t *backend, bool can_send, bool can_receive)
{
    backend->path_callback = discarded_stream_event;
    backend->path_callback_ctx = NULL;
    if (can_send) {
        (void)picowt_reset_stream(connection, backend, H3ZERO_WEBTRANSPORT_BUFFERED_STREAM_REJECTED);
    }
    if (can_receive) {
        (void)picoquic_stop_sending(connection, backend->stream_id, H3ZERO_WEBTRANSPORT_BUFFERED_STREAM_REJECTED);
    }
}

static sulfur_status new_stream(sulfur_webtransport_session *session, sulfur_webtransport_direction direction,
    bool incoming, sulfur_webtransport_stream **out)
{
    const sulfur_webtransport_limits *limits = &session->endpoint->options.limits;
    const size_t tx = incoming && direction == SULFUR_WEBTRANSPORT_UNIDIRECTIONAL ? 0 : limits->stream_send_bytes;
    const size_t rx = !incoming && direction == SULFUR_WEBTRANSPORT_UNIDIRECTIONAL ? 0 : limits->stream_receive_bytes;
    const size_t allocation = sizeof(sulfur_webtransport_stream) + tx + rx;
    if (session->stream_count >= limits->max_streams || !reserve(session, allocation)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_webtransport_stream *stream = calloc(1, allocation);
    if (stream == NULL) {
        release(session, allocation);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    stream->session = session;
    stream->allocation = allocation;
    stream->send = (byte_queue){.data = stream->storage, .capacity = tx};
    stream->receive = (byte_queue){.data = stream->storage + tx, .capacity = rx};
    stream->info = (sulfur_webtransport_stream_information){.direction = direction, .incoming = incoming,
        .send = tx == 0 ? SULFUR_WEBTRANSPORT_STREAM_UNAVAILABLE : SULFUR_WEBTRANSPORT_STREAM_OPEN,
        .receive = rx == 0 ? SULFUR_WEBTRANSPORT_STREAM_UNAVAILABLE : SULFUR_WEBTRANSPORT_STREAM_OPEN};
    stream->accepted = !incoming;
    stream->next = session->streams;
    session->streams = stream;
    ++session->stream_count;
    *out = stream;
    return SULFUR_STATUS_SUCCESS;
}

static void bind_stream(sulfur_webtransport_stream *stream, h3zero_stream_ctx_t *backend)
{
    stream->backend = backend;
    stream->info.id = backend->stream_id;
    backend->path_callback = stream_event;
    backend->path_callback_ctx = stream;
    if (stream->receive.capacity != 0) {
        (void)picoquic_set_app_flow_control(stream->session->connection, stream->info.id, 1);
    }
    (void)picoquic_set_stream_priority(stream->session->connection, stream->info.id, 10);
}

static sulfur_webtransport_stream *incoming_stream(sulfur_webtransport_session *session, h3zero_stream_ctx_t *backend)
{
    const bool bidirectional = (backend->stream_id & 2U) == 0;
    sulfur_webtransport_stream *stream;
    if (session->state != SULFUR_WEBTRANSPORT_OPEN ||
        new_stream(session, bidirectional ? SULFUR_WEBTRANSPORT_BIDIRECTIONAL : SULFUR_WEBTRANSPORT_UNIDIRECTIONAL,
            true, &stream) != SULFUR_STATUS_SUCCESS) {
        reject_stream(session->connection, backend, bidirectional, true);
        return NULL;
    }
    bind_stream(stream, backend);
    stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_AVAILABLE);
    return stream;
}

static sulfur_status report(sulfur_webtransport_diagnostic *diagnostic, sulfur_status status, const char *message)
{
    if (diagnostic != NULL) {
        diagnostic->status = status;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "%s", message);
    }
    return status;
}

static bool path_valid(const char *path)
{
    return path != NULL && path[0] == '/' && strlen(path) <= 512 &&
        strpbrk(path, "\r\n\t #") == NULL;
}

static bool identity_valid(const char *certificate, const char *private_key)
{
    BIO *cert_file = BIO_new_file(certificate, "r");
    BIO *key_file = BIO_new_file(private_key, "r");
    X509 *cert = cert_file == NULL ? NULL : PEM_read_bio_X509(cert_file, NULL, NULL, NULL);
    EVP_PKEY *key = key_file == NULL ? NULL : PEM_read_bio_PrivateKey(key_file, NULL, NULL, (void *)"");
    const bool valid = cert != NULL && key != NULL && X509_check_private_key(cert, key) == 1;
    EVP_PKEY_free(key);
    X509_free(cert);
    BIO_free(cert_file);
    BIO_free(key_file);
    return valid;
}

static sulfur_webtransport_session *add_session(sulfur_webtransport_endpoint *endpoint,
    picoquic_cnx_t *connection, h3zero_stream_ctx_t *control, sulfur_webtransport_state state,
    const char *path, size_t path_size)
{
    sulfur_webtransport_session *session = calloc(1, sizeof(*session) + path_size + 1);
    if (session != NULL) {
        session->endpoint = endpoint;
        if (!reserve(session, sizeof(*session) + path_size + 1)) {
            free(session);
            return NULL;
        }
        memcpy(session->path, path, path_size);
        session->path_size = path_size;
        session->connection = connection;
        session->control = control;
        session->state = state;
        if (state == SULFUR_WEBTRANSPORT_CONNECTING) {
            session->deadline = picoquic_get_cnx_start_time(connection) +
                (uint64_t)endpoint->options.limits.connect_timeout_ms * 1000U;
        }
        session->id = ++endpoint->next_session;
        session->next = endpoint->sessions;
        endpoint->sessions = session;
        ++endpoint->session_count;
    }
    return session;
}

static void session_end(sulfur_webtransport_session *session, bool failed, const char *message)
{
    if (session->state == SULFUR_WEBTRANSPORT_CLOSED || session->state == SULFUR_WEBTRANSPORT_FAILED) {
        return;
    }
    const bool connecting = session->state == SULFUR_WEBTRANSPORT_CONNECTING;
    session->state = failed ? SULFUR_WEBTRANSPORT_FAILED : SULFUR_WEBTRANSPORT_CLOSED;
    session->deadline = picoquic_current_time() + (uint64_t)session->endpoint->options.limits.shutdown_timeout_ms * 1000U;
    const sulfur_status status = failed ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_SUCCESS;
    report(&session->diagnostic, status, message);
    const sulfur_webtransport_stream_state terminal = failed ? SULFUR_WEBTRANSPORT_STREAM_FAILED :
        SULFUR_WEBTRANSPORT_STREAM_SESSION_CLOSED;
    for (sulfur_webtransport_stream *stream = session->streams; stream != NULL; stream = stream->next) {
        if (stream->info.send == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            stream->info.send = terminal;
            stream->send.size = 0;
        }
        if (stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            stream->info.receive = terminal;
        }
    }
    while (session->outgoing.first != NULL) {
        pop_datagram(session, &session->outgoing);
        ++session->stats.outgoing_dropped;
    }
    notify(session->endpoint, session, NULL, connecting ? SULFUR_WEBTRANSPORT_EVENT_SESSION_REJECTED :
        SULFUR_WEBTRANSPORT_EVENT_SESSION_CLOSED, status);
    if (failed && !connecting) {
        notify(session->endpoint, session, NULL, SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR, status);
    }
}

static int receive_control(sulfur_webtransport_session *session, const uint8_t *bytes, size_t length, bool fin)
{
    if (length != 0 && picowt_receive_capsule(session->connection, bytes, bytes + length, &session->capsule) != 0) {
        session_end(session, true, "Invalid WebTransport session capsule");
        return -1;
    }
    const bool close = session->capsule.h3_capsule.is_stored &&
        session->capsule.h3_capsule.capsule_type == picowt_capsule_close_webtransport_session;
    if (close && !session->close_sent) {
        session->close_code = session->capsule.error_code;
        const size_t size = minimum(sizeof(session->close_reason) - 1, session->capsule.error_msg_len);
        memcpy(session->close_reason, session->capsule.error_msg, size);
        session->close_reason[size] = '\0';
    }
    if (close || fin) {
        if (!session->close_sent && session->control != NULL) {
            session->close_sent = picowt_send_close_session_message(session->connection, session->control, 0, NULL) == 0;
        }
        session_end(session, session->state == SULFUR_WEBTRANSPORT_CONNECTING, "WebTransport CONNECT stream ended");
    }
    return 0;
}

static int session_event(picoquic_cnx_t *connection, uint8_t *bytes, size_t length,
    picohttp_call_back_event_t event, h3zero_stream_ctx_t *stream, void *user)
{
    sulfur_webtransport_session *session = user;
    if (stream != NULL && stream != session->control &&
        (event == picohttp_callback_post_data || event == picohttp_callback_post_fin)) {
        sulfur_webtransport_stream *incoming = incoming_stream(session, stream);
        return incoming == NULL ? 0 : stream_event(connection, bytes, length, event, stream, incoming);
    }
    switch (event) {
    case picohttp_callback_post_datagram:
        if (session->state == SULFUR_WEBTRANSPORT_OPEN) {
            const bool empty = session->incoming.count == 0;
            if (enqueue_datagram(session, &session->incoming, session->endpoint->options.limits.incoming_datagrams,
                    bytes, length, 0) != SULFUR_STATUS_SUCCESS) {
                ++session->stats.incoming_dropped;
            } else if (empty) {
                notify(session->endpoint, session, NULL, SULFUR_WEBTRANSPORT_EVENT_DATAGRAM_AVAILABLE, SULFUR_STATUS_SUCCESS);
            }
        }
        break;
    case picohttp_callback_connect_accepted:
        session->state = SULFUR_WEBTRANSPORT_OPEN;
        session->deadline = 0;
        notify(session->endpoint, session, NULL, SULFUR_WEBTRANSPORT_EVENT_SESSION_OPEN, SULFUR_STATUS_SUCCESS);
        break;
    case picohttp_callback_connect_refused:
        session_end(session, true, "Peer rejected WebTransport CONNECT");
        break;
    case picohttp_callback_post_data:
    case picohttp_callback_post_fin:
        if (stream == session->control) {
            return receive_control(session, bytes, length, event == picohttp_callback_post_fin);
        }
        break;
    case picohttp_callback_reset:
        if (stream == session->control) {
            session_end(session, true, "Peer reset the WebTransport CONNECT stream");
        }
        break;
    case picohttp_callback_deregister:
        session->control = NULL;
        session_end(session, true, "WebTransport session was deregistered");
        break;
    case picohttp_callback_free:
        if (stream == session->control) {
            session->control = NULL;
        }
        break;
    default:
        break;
    }
    return 0;
}

/* The diagnostic for a session whose establishment or graceful shutdown deadline has passed. A late poll
   can process the QUIC idle close before it services that deadline, so the deadline is reported first. */
static const char *expired_deadline(const sulfur_webtransport_session *session, uint64_t now)
{
    if (session->deadline == 0 || now < session->deadline) {
        return NULL;
    }
    if (session->state == SULFUR_WEBTRANSPORT_CONNECTING) {
        return "WebTransport establishment deadline expired";
    }
    return session->state == SULFUR_WEBTRANSPORT_CLOSING ? "WebTransport graceful shutdown deadline expired" : NULL;
}

static sulfur_webtransport_endpoint *connection_endpoint(picoquic_cnx_t *connection)
{
    picohttp_server_parameters_t *config = picoquic_get_default_callback_context(picoquic_get_quic_ctx(connection));
    return (sulfur_webtransport_endpoint *)((char *)config - offsetof(sulfur_webtransport_endpoint, server));
}

static int connection_event(picoquic_cnx_t *connection, uint64_t stream_id, uint8_t *bytes, size_t length,
    picoquic_call_back_event_t event, void *h3, void *stream)
{
    if (event == picoquic_callback_prepare_datagram) {
        sulfur_webtransport_endpoint *endpoint = connection_endpoint(connection);
        for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
            if (session->connection == connection) {
                return provide_datagram(session, bytes, length);
            }
        }
        return 0;
    }
    if (event == picoquic_callback_close || event == picoquic_callback_application_close ||
        event == picoquic_callback_stateless_reset) {
        sulfur_webtransport_endpoint *endpoint = connection_endpoint(connection);
        for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
            if (session->connection == connection) {
                session->connection = NULL;
                const char *expired = expired_deadline(session, picoquic_current_time());
                session_end(session, true, expired != NULL ? expired :
                    "QUIC connection ended before WebTransport session closure");
                break;
            }
        }
        if (picoquic_is_client(connection)) {
            h3zero_callback_delete_context(connection, h3);
            return 0;
        }
    }
    const bool data = event == picoquic_callback_stream_data || event == picoquic_callback_stream_fin;
    h3zero_stream_ctx_t *backend = stream;
    if (data && backend != NULL &&
        (backend->path_callback == stream_event || backend->path_callback == discarded_stream_event)) {
        return backend->path_callback(connection, bytes, length, event == picoquic_callback_stream_fin
            ? picohttp_callback_post_fin : picohttp_callback_post_data, backend, backend->path_callback_ctx);
    }
    const int result = h3zero_callback(connection, stream_id, bytes, length, event, h3, stream);
    if (data && result == 0) {
        backend = h3zero_find_stream(h3, stream_id);
        if (backend == NULL || backend->path_callback == stream_event || backend->path_callback == discarded_stream_event) {
            return result;
        }
        sulfur_webtransport_session *session = backend->path_callback == session_event ? backend->path_callback_ctx : NULL;
        if (session == NULL && backend->ps.stream_state.is_web_transport) {
            h3zero_stream_prefix_t *prefix = h3zero_find_stream_prefix(h3, backend->ps.stream_state.control_stream_id);
            if (prefix != NULL && prefix->function_call == session_event) {
                session = prefix->function_ctx;
            }
        }
        if (session != NULL && backend != session->control) {
            sulfur_webtransport_stream *incoming = incoming_stream(session, backend);
            if (incoming != NULL && event == picoquic_callback_stream_fin) {
                return stream_event(connection, NULL, 0, picohttp_callback_post_fin, backend, incoming);
            }
        } else if (session != NULL && event == picoquic_callback_stream_fin) {
            return receive_control(session, NULL, 0, true);
        }
    }
    return result;
}

static bool origin_allowed(const sulfur_webtransport_endpoint *endpoint, const h3zero_header_parts_t *header)
{
    if (header->origin == NULL) {
        return endpoint->allow_native;
    }
    return endpoint->origin != NULL && header->origin_length == strlen(endpoint->origin) &&
        memcmp(header->origin, endpoint->origin, header->origin_length) == 0;
}

static int incoming_session(picoquic_cnx_t *connection, uint8_t *path, size_t length,
    picohttp_call_back_event_t event, h3zero_stream_ctx_t *stream, void *user)
{
    sulfur_webtransport_endpoint *endpoint = user;
    bool routed = false;
    for (size_t i = 0; i < endpoint->route_count && !routed && length <= 512; ++i) {
        const size_t route_size = endpoint->routes[i].path_length;
        routed = length >= route_size && memcmp(path, endpoint->routes[i].path, route_size) == 0 &&
            (length == route_size || (endpoint->options.authorize != NULL && path[route_size] == '?'));
    }
    if (event != picohttp_callback_connect || endpoint->session_count >= endpoint->max_sessions || !routed ||
        !picowt_is_webtransport_connect(stream) || !origin_allowed(endpoint, &stream->ps.stream_state.header)) {
        if (event == picohttp_callback_connect) {
            notify(endpoint, NULL, NULL, SULFUR_WEBTRANSPORT_EVENT_SESSION_REJECTED, SULFUR_STATUS_TRANSFER_FAILED);
        }
        return -1;
    }
    const h3zero_header_parts_t *header = &stream->ps.stream_state.header;
    const sulfur_webtransport_session_request request = {
        .authority = (const char *)header->authority, .authority_size = header->authority_length,
        .origin = (const char *)header->origin, .origin_size = header->origin_length,
        .path = (const char *)path, .path_size = length,
    };
    if (endpoint->options.authorize != NULL && !endpoint->options.authorize(&request, endpoint->options.authorize_user)) {
        notify(endpoint, NULL, NULL, SULFUR_WEBTRANSPORT_EVENT_SESSION_REJECTED, SULFUR_STATUS_TRANSFER_FAILED);
        return -1;
    }
    sulfur_webtransport_session *session = add_session(endpoint, connection, stream, SULFUR_WEBTRANSPORT_OPEN,
        (const char *)path, length);
    if (session == NULL) {
        return -1;
    }
    h3zero_callback_ctx_t *h3 = picoquic_get_callback_context(connection);
    if (h3zero_declare_stream_prefix(h3, stream->stream_id, session_event, session) != 0) {
        endpoint->sessions = session->next;
        --endpoint->session_count;
        release(session, sizeof(*session) + session->path_size + 1);
        free(session);
        return -1;
    }
    stream->path_callback = session_event;
    stream->path_callback_ctx = session;
    picoquic_set_callback(connection, connection_event, h3);
    notify(endpoint, session, NULL, SULFUR_WEBTRANSPORT_EVENT_SESSION_AVAILABLE, SULFUR_STATUS_SUCCESS);
    notify(endpoint, session, NULL, SULFUR_WEBTRANSPORT_EVENT_SESSION_OPEN, SULFUR_STATUS_SUCCESS);
    return 0;
}

static sulfur_status startup_failure(sulfur_webtransport_diagnostic *diagnostic, const char *operation, int error)
{
    char message[192];
    snprintf(message, sizeof(message), "%s (socket error %d)", operation, error);
    return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, message);
}

static SOCKET_TYPE bind_socket(sulfur_webtransport_endpoint *endpoint, const char *address, uint16_t port,
    sulfur_webtransport_diagnostic *diagnostic)
{
    char service[6];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    const struct addrinfo hints = {.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV, .ai_socktype = SOCK_DGRAM};
    struct addrinfo *resolved;
    const int resolution = getaddrinfo(address, service, &hints, &resolved);
    if (resolution != 0) {
        startup_failure(diagnostic, "Invalid numeric WebTransport bind address", resolution);
        return INVALID_SOCKET;
    }
#ifdef _WIN32
    SOCKET_TYPE fd = picoquic_socket_open(resolved->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    u_long nonblocking = 1;
    if (fd != INVALID_SOCKET && ioctlsocket(fd, FIONBIO, &nonblocking) != 0) {
        startup_failure(diagnostic, "Could not enable nonblocking WebTransport I/O", WSAGetLastError());
        SOCKET_CLOSE(fd);
        freeaddrinfo(resolved);
        return INVALID_SOCKET;
    }
#else
    const int fd = socket(resolved->ai_family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);
#endif
    socklen_t size = sizeof(endpoint->address);
    const bool bound = fd != INVALID_SOCKET && picoquic_socket_set_pkt_info(fd, resolved->ai_family) == 0 &&
        bind(fd, resolved->ai_addr, resolved->ai_addrlen) == 0 &&
        getsockname(fd, (struct sockaddr *)&endpoint->address, &size) == 0;
    if (!bound) {
#ifdef _WIN32
        const int error = WSAGetLastError();
#else
        const int error = errno;
#endif
        startup_failure(diagnostic, "Could not bind the WebTransport UDP socket", error);
        freeaddrinfo(resolved);
        if (fd != INVALID_SOCKET) {
            SOCKET_CLOSE(fd);
        }
        return INVALID_SOCKET;
    }
    freeaddrinfo(resolved);
    endpoint->port = endpoint->address.ss_family == AF_INET6
        ? ntohs(((const struct sockaddr_in6 *)&endpoint->address)->sin6_port)
        : ntohs(((const struct sockaddr_in *)&endpoint->address)->sin_port);
    return fd;
}

sulfur_status sulfur_webtransport_endpoint_create_with_options(const sulfur_webtransport_configuration *config,
    const sulfur_webtransport_options *options,
    sulfur_webtransport_endpoint **out, sulfur_webtransport_diagnostic *diagnostic)
{
    if (out == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing endpoint output");
    }
    *out = NULL;
    if (config == NULL || config->max_sessions == 0) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing endpoint configuration or session limit");
    }
    sulfur_webtransport_options settings = options == NULL ? (sulfur_webtransport_options){0} : *options;
    sulfur_webtransport_limits *limits = &settings.limits;
    if (limits->max_streams == 0) {
        limits->max_streams = 32;
    }
    if (limits->stream_send_bytes == 0) {
        limits->stream_send_bytes = 32768;
    }
    if (limits->stream_receive_bytes == 0) {
        limits->stream_receive_bytes = 32768;
    }
    if (limits->session_bytes == 0) {
        limits->session_bytes = 4U * 1024 * 1024;
    }
    if (limits->endpoint_bytes == 0) {
        limits->endpoint_bytes = 32U * 1024 * 1024;
    }
    if (limits->incoming_datagrams == 0) {
        limits->incoming_datagrams = 32;
    }
    if (limits->outgoing_datagrams == 0) {
        limits->outgoing_datagrams = 32;
    }
    if (limits->connect_timeout_ms == 0) {
        limits->connect_timeout_ms = 10000;
    }
    if (limits->idle_timeout_ms == 0) {
        limits->idle_timeout_ms = 30000;
    }
    if (limits->shutdown_timeout_ms == 0) {
        limits->shutdown_timeout_ms = 3000;
    }
    if (limits->stream_receive_bytes < 1024 || limits->stream_receive_bytes > UINT32_MAX / 2 ||
        limits->stream_send_bytes > UINT32_MAX / 2 ||
        limits->endpoint_bytes < sizeof(sulfur_webtransport_endpoint) + sizeof(sulfur_webtransport_session) ||
        limits->endpoint_bytes / config->max_sessions < 1024 ||
        limits->session_bytes < sizeof(sulfur_webtransport_session) || limits->session_bytes > UINT32_MAX) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid WebTransport memory limits");
    }
    const char *const *paths = config->server_path_count == 0 ? &config->server_path : config->server_paths;
    const size_t path_count = config->server_path_count == 0 ? (config->server_path == NULL ? 0 : 1) :
        config->server_path_count;
    const bool listening = path_count != 0;
    bool paths_valid = (config->server_paths == NULL) == (config->server_path_count == 0) &&
        (config->server_path == NULL || config->server_paths == NULL);
    size_t path_bytes = 0;
    for (size_t i = 0; i < path_count && paths_valid; ++i) {
        paths_valid = path_valid(paths[i]);
        for (size_t j = 0; j < i && paths_valid; ++j) {
            paths_valid = strcmp(paths[i], paths[j]) != 0;
        }
        path_bytes += paths_valid ? strlen(paths[i]) + 1 : 0;
    }
    if (!paths_valid || path_count > (SIZE_MAX - path_bytes) / sizeof(picohttp_server_path_item_t) ||
        (listening && (config->certificate_file == NULL ||
                      config->private_key_file == NULL || (!config->allow_native_clients && config->allowed_origin == NULL))) ||
        (!listening && (config->certificate_file != NULL || config->private_key_file != NULL))) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid WebTransport server configuration");
    }
    if (listening && !identity_valid(config->certificate_file, config->private_key_file)) {
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Invalid or mismatched TLS certificate and key");
    }
    if (config->ca_file != NULL) {
        X509_STORE *store = X509_STORE_new();
        const bool loaded = store != NULL && X509_STORE_load_file(store, config->ca_file) == 1;
        X509_STORE_free(store);
        if (!loaded) {
            return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not load the configured TLS CA file");
        }
    }
    if (pthread_once(&backend_once, picoquic_tls_api_init) != 0) {
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not initialize the QUIC TLS backend");
    }
    sulfur_webtransport_endpoint *endpoint = calloc(1, sizeof(*endpoint));
    if (endpoint == NULL) {
        return report(diagnostic, SULFUR_STATUS_ALLOCATION_FAILED, "Could not allocate the WebTransport endpoint");
    }
#ifdef _WIN32
    WSADATA wsa;
    const int startup = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (startup != 0) {
        free(endpoint);
        return startup_failure(diagnostic, "Could not initialize Winsock", startup);
    }
#endif
    endpoint->socket = bind_socket(endpoint, config->bind_address == NULL ? "127.0.0.1" : config->bind_address,
        config->port, diagnostic);
    endpoint->max_sessions = config->max_sessions;
    endpoint->options = settings;
    endpoint->allocated = sizeof(*endpoint);
    endpoint->id = atomic_fetch_add_explicit(&endpoint_ids, 1, memory_order_relaxed);
    if (endpoint->socket == INVALID_SOCKET) {
        sulfur_webtransport_endpoint_destroy(endpoint);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (listening) {
        const size_t table_bytes = path_count * sizeof(picohttp_server_path_item_t);
        endpoint->routes = malloc(table_bytes + path_bytes);
        endpoint->origin = config->allowed_origin == NULL ? NULL : strdup(config->allowed_origin);
        if (endpoint->routes == NULL || (config->allowed_origin != NULL && endpoint->origin == NULL)) {
            sulfur_webtransport_endpoint_destroy(endpoint);
            return report(diagnostic, SULFUR_STATUS_ALLOCATION_FAILED, "Could not copy the WebTransport route");
        }
        endpoint->allow_native = config->allow_native_clients;
        const size_t origin_bytes = endpoint->origin == NULL ? 0 : strlen(endpoint->origin) + 1;
        const size_t available = limits->endpoint_bytes - endpoint->allocated - sizeof(sulfur_webtransport_session);
        if (table_bytes + path_bytes > available || origin_bytes > available - table_bytes - path_bytes) {
            sulfur_webtransport_endpoint_destroy(endpoint);
            return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "WebTransport route exceeds the endpoint memory limit");
        }
        endpoint->allocated += table_bytes + path_bytes + origin_bytes;
        char *route_path = (char *)endpoint->routes + table_bytes;
        for (size_t i = 0; i < path_count; ++i) {
            const size_t route_size = strlen(paths[i]);
            memcpy(route_path, paths[i], route_size + 1);
            endpoint->routes[i] = (picohttp_server_path_item_t){
                .path = route_path, .path_length = route_size, .path_callback = incoming_session,
                .path_app_ctx = endpoint, .connect_protocol = H3ZERO_WEBTRANSPORT_H3_PROTOCOL,
                .connect_protocol_length = sizeof(H3ZERO_WEBTRANSPORT_H3_PROTOCOL) - 1,
            };
            route_path += route_size + 1;
        }
        endpoint->route_count = path_count;
        endpoint->server = (picohttp_server_parameters_t){.path_table = endpoint->routes, .path_table_nb = path_count};
    }
    endpoint->quic = picoquic_create(config->max_sessions, config->certificate_file, config->private_key_file,
        config->ca_file, "h3", listening ? h3zero_callback : NULL, &endpoint->server,
        NULL, NULL, NULL, picoquic_current_time(), NULL, NULL, NULL, 0);
    if (endpoint->quic == NULL) {
        sulfur_webtransport_endpoint_destroy(endpoint);
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not create the WebTransport QUIC context");
    }
    picoquic_set_client_cert_verification_policy(endpoint->quic, 1);
    picowt_set_default_transport_parameters(endpoint->quic);
    picoquic_tp_t transport = *picoquic_get_default_tp(endpoint->quic);
    transport.initial_max_stream_data_bidi_local = limits->stream_receive_bytes;
    transport.initial_max_stream_data_bidi_remote = limits->stream_receive_bytes;
    transport.initial_max_stream_data_uni = limits->stream_receive_bytes;
    const size_t connection_window = minimum(limits->session_bytes,
        limits->endpoint_bytes / config->max_sessions);
    const size_t stream_window = minimum(limits->max_streams, connection_window / 1024);
    transport.initial_max_streams_bidi = stream_window + 1;
    transport.initial_max_streams_uni = stream_window + 3;
    transport.initial_max_data = connection_window;
    if (picoquic_set_default_tp(endpoint->quic, &transport) != 0) {
        sulfur_webtransport_endpoint_destroy(endpoint);
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not configure QUIC flow control");
    }
    picoquic_set_default_datagram_priority(endpoint->quic, 10);
    picoquic_set_default_idle_timeout(endpoint->quic, limits->idle_timeout_ms);
    picoquic_set_default_handshake_timeout(endpoint->quic, (uint64_t)limits->connect_timeout_ms * 1000U);
    picoquic_set_max_half_open_retry_threshold(endpoint->quic, config->max_sessions);
    picoquic_set_max_data_control(endpoint->quic, connection_window);
    picoquic_set_cwin_max(endpoint->quic, connection_window < 1536 ? 1536 : connection_window);
    *out = endpoint;
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

sulfur_status sulfur_webtransport_endpoint_create(const sulfur_webtransport_configuration *config,
    sulfur_webtransport_endpoint **out, sulfur_webtransport_diagnostic *diagnostic)
{
    return sulfur_webtransport_endpoint_create_with_options(config, NULL, out, diagnostic);
}

void sulfur_webtransport_endpoint_destroy(sulfur_webtransport_endpoint *endpoint)
{
    if (endpoint == NULL) {
        return;
    }
    if (sulfur_webtransport_endpoint_detach(endpoint) == SULFUR_STATUS_INVALID_ARGUMENT) {
        return;
    }
    if (endpoint->quic != NULL) {
        picoquic_free(endpoint->quic);
    }
    while (endpoint->sessions != NULL) {
        endpoint->sessions->connection = NULL;
        sulfur_webtransport_session_destroy(endpoint->sessions);
    }
    if (endpoint->socket != INVALID_SOCKET) {
        SOCKET_CLOSE(endpoint->socket);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    free(endpoint->routes);
    free(endpoint->origin);
    free(endpoint);
}

uint16_t sulfur_webtransport_endpoint_port(const sulfur_webtransport_endpoint *endpoint)
{
    return endpoint == NULL ? 0 : endpoint->port;
}

static void service_sessions(sulfur_webtransport_endpoint *endpoint, uint64_t now)
{
    sulfur_webtransport_session *session = endpoint->sessions;
    while (session != NULL) {
        sulfur_webtransport_session *next = session->next;
        if (session->state == SULFUR_WEBTRANSPORT_OPEN) {
            expire_datagrams(session, now);
        } else if (session->state == SULFUR_WEBTRANSPORT_CLOSING && !session->close_sent &&
                   session->connection != NULL && session->control != NULL) {
            bool pending = false;
            for (sulfur_webtransport_stream *stream = session->streams; stream != NULL; stream = stream->next) {
                pending |= stream->backend != NULL;
            }
            if (!pending) {
                if (picowt_send_close_session_message(session->connection, session->control, session->close_code,
                        session->close_reason) == 0) {
                    session->close_sent = true;
                } else {
                    session_end(session, true, "Could not send the WebTransport close capsule");
                }
            }
        }
        if (session->deadline != 0 && now >= session->deadline && session->connection != NULL) {
            if (session->state == SULFUR_WEBTRANSPORT_CONNECTING || session->state == SULFUR_WEBTRANSPORT_CLOSING) {
                session_end(session, true, expired_deadline(session, now));
                (void)picoquic_close(session->connection, 0);
            } else {
                picoquic_delete_cnx(session->connection);
                session->connection = NULL;
            }
        }
        if (!session->accepted && session->state != SULFUR_WEBTRANSPORT_OPEN) {
            sulfur_webtransport_session_destroy(session);
        }
        session = next;
    }
}

static int64_t endpoint_delay(sulfur_webtransport_endpoint *endpoint, uint64_t now, int64_t maximum)
{
    int64_t delay = picoquic_get_next_wake_delay(endpoint->quic, now, maximum);
    for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
        uint64_t deadline = session->connection == NULL ? 0 : session->deadline;
        for (datagram *entry = session->outgoing.first; entry != NULL; entry = entry->next) {
            if (entry->deadline != 0 && (deadline == 0 || deadline > entry->deadline)) {
                deadline = entry->deadline;
            }
        }
        if (deadline != 0 && deadline <= now) {
            return 0;
        }
        if (deadline != 0 && deadline - now < (uint64_t)delay) {
            delay = (int64_t)(deadline - now);
        }
    }
    return delay;
}

sulfur_status sulfur_webtransport_endpoint_poll(sulfur_webtransport_endpoint *endpoint, uint32_t timeout_ms,
    sulfur_webtransport_diagnostic *diagnostic)
{
    if (endpoint == NULL || timeout_ms > INT_MAX ||
        (endpoint->loop != NULL && !sulfur_event_loop_is_owner_thread(endpoint->loop))) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid WebTransport poll arguments");
    }
    const uint64_t now = picoquic_current_time();
    service_sessions(endpoint, now);
    const int64_t delay = endpoint_delay(endpoint, now, (int64_t)timeout_ms * 1000);
    struct pollfd fd = {.fd = endpoint->socket, .events = POLLIN};
    const int wait_ms = delay > 0 ? (int)((delay + 999) / 1000) : 0;
#ifdef _WIN32
    if (WSAPoll(&fd, 1, wait_ms) == SOCKET_ERROR && WSAGetLastError() != WSAEINTR) {
#else
    if (poll(&fd, 1, wait_ms) < 0 && errno != EINTR) {
#endif
        return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "WebTransport UDP polling failed");
    }
    uint8_t packet[65536];
    for (unsigned i = 0; (fd.revents & POLLIN) != 0 && i < 64; ++i) {
        struct sockaddr_storage peer, local = endpoint->address;
        int interface = 0;
        unsigned char ecn = 0;
        const int bytes = picoquic_recvmsg(endpoint->socket, &peer, &local, &interface, &ecn, packet, sizeof(packet));
        if (bytes < 0) {
#ifdef _WIN32
            const int error = WSAGetLastError();
            /* Windows reports an earlier datagram to a closed peer here. Other peers still have packets waiting. */
            if (error == WSAECONNRESET) {
                continue;
            }
            if (error == WSAEWOULDBLOCK || error == WSAEINTR) {
#else
            if (errno == EAGAIN || errno == EINTR) {
#endif
                break;
            }
            return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "WebTransport UDP receive failed");
        }
        if (local.ss_family == AF_INET6) {
            ((struct sockaddr_in6 *)&local)->sin6_port = htons(endpoint->port);
        } else if (local.ss_family == AF_INET) {
            ((struct sockaddr_in *)&local)->sin_port = htons(endpoint->port);
        } else {
            local = endpoint->address;
        }
        (void)picoquic_incoming_packet(endpoint->quic, packet, (size_t)bytes, (struct sockaddr *)&peer,
            (struct sockaddr *)&local, interface, ecn, picoquic_current_time());
    }
    service_sessions(endpoint, picoquic_current_time());
    for (unsigned i = 0; i < 64; ++i) {
        size_t bytes = 0;
        struct sockaddr_storage peer, local;
        int interface = 0;
        if (picoquic_prepare_next_packet(endpoint->quic, picoquic_current_time(), packet, sizeof(packet), &bytes,
                &peer, &local, &interface, NULL, NULL) != 0) {
            return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "Could not prepare a WebTransport QUIC packet");
        }
        if (bytes == 0) {
            break;
        }
        int socket_error = 0;
        if (picoquic_send_through_socket(endpoint->socket, (struct sockaddr *)&peer, (struct sockaddr *)&local,
                interface, (const char *)packet, (int)bytes, &socket_error) < 0 &&
#ifdef _WIN32
            socket_error != WSAEWOULDBLOCK && socket_error != WSAEINTR && socket_error != WSAENOBUFS) {
#else
            socket_error != EAGAIN && socket_error != EINTR && socket_error != ENOBUFS) {
#endif
            return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "WebTransport UDP send failed");
        }
    }
    service_sessions(endpoint, picoquic_current_time());
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

sulfur_status sulfur_webtransport_connect(sulfur_webtransport_endpoint *endpoint, const char *host,
    uint16_t port, const char *path, sulfur_webtransport_session **out, sulfur_webtransport_diagnostic *diagnostic)
{
    if (out == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing session output");
    }
    *out = NULL;
    if (endpoint == NULL || endpoint->route_count != 0 || host == NULL || host[0] == '\0' || strlen(host) > 253 ||
        strpbrk(host, " \t\r\n/#@[]%") != NULL || !path_valid(path) || port == 0) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid WebTransport client address or path");
    }
    if (endpoint->session_count >= endpoint->max_sessions) {
        return report(diagnostic, SULFUR_STATUS_RESOURCE_BUSY, "WebTransport endpoint session limit reached");
    }
    char service[6], authority[264];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    snprintf(authority, sizeof(authority), strchr(host, ':') == NULL ? "%s:%s" : "[%s]:%s", host, service);
    const struct addrinfo hints = {.ai_family = endpoint->address.ss_family, .ai_socktype = SOCK_DGRAM,
        .ai_flags = AI_NUMERICSERV};
    struct addrinfo *resolved;
    if (getaddrinfo(host, service, &hints, &resolved) != 0) {
        return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "Could not resolve the WebTransport peer");
    }
    picoquic_cnx_t *connection = picoquic_create_cnx(endpoint->quic, picoquic_null_connection_id,
        picoquic_null_connection_id, resolved->ai_addr, picoquic_current_time(), 0, host, "h3", 1);
    freeaddrinfo(resolved);
    if (connection == NULL) {
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not create the WebTransport connection");
    }
    h3zero_callback_ctx_t *h3 = h3zero_callback_create_context(NULL);
    if (h3 == NULL) {
        picoquic_delete_cnx(connection);
        return report(diagnostic, SULFUR_STATUS_ALLOCATION_FAILED, "Could not create the HTTP/3 client context");
    }
    h3->no_print = 1;
    picoquic_set_callback(connection, connection_event, h3);
    picowt_set_transport_parameters(connection);
    h3zero_stream_ctx_t *control = picowt_set_control_stream(connection, h3);
    sulfur_webtransport_session *session = control == NULL ? NULL :
        add_session(endpoint, connection, control, SULFUR_WEBTRANSPORT_CONNECTING, path, strlen(path));
    if (session == NULL) {
        picoquic_delete_cnx(connection);
        return report(diagnostic, SULFUR_STATUS_ALLOCATION_FAILED, "Could not allocate the WebTransport session");
    }
    session->accepted = true;
    if (picowt_connect(connection, h3, control, authority, path, session_event, session, NULL) != 0 ||
        picoquic_start_client_cnx(connection) != 0) {
        picoquic_delete_cnx(connection);
        session->connection = NULL;
        sulfur_webtransport_session_destroy(session);
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not start WebTransport with verified TLS");
    }
    *out = session;
    wake_endpoint(endpoint);
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

sulfur_status sulfur_webtransport_accept(sulfur_webtransport_endpoint *endpoint, sulfur_webtransport_session **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (endpoint == NULL || endpoint->route_count == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
        if (!session->accepted && session->state == SULFUR_WEBTRANSPORT_OPEN) {
            session->accepted = true;
            *out = session;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_webtransport_state sulfur_webtransport_session_state(const sulfur_webtransport_session *session,
    sulfur_webtransport_diagnostic *diagnostic)
{
    if (session == NULL) {
        report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing WebTransport session");
        return SULFUR_WEBTRANSPORT_FAILED;
    }
    if (diagnostic != NULL) {
        *diagnostic = session->diagnostic;
    }
    return session->state;
}

sulfur_status sulfur_webtransport_session_shutdown(sulfur_webtransport_session *session, uint32_t code, const char *reason)
{
    if (session == NULL || session->state != SULFUR_WEBTRANSPORT_OPEN || session->control == NULL ||
        session->connection == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (reason != NULL && strlen(reason) >= sizeof(session->close_reason)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    session->state = SULFUR_WEBTRANSPORT_CLOSING;
    session->deadline = picoquic_current_time() +
        (uint64_t)session->endpoint->options.limits.shutdown_timeout_ms * 1000U;
    session->close_code = code;
    snprintf(session->close_reason, sizeof(session->close_reason), "%s", reason == NULL ? "" : reason);
    (void)picoquic_mark_datagram_ready(session->connection, 0);
    while (session->outgoing.first != NULL) {
        pop_datagram(session, &session->outgoing);
        ++session->stats.outgoing_dropped;
    }
    wake_endpoint(session->endpoint);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_session_close(sulfur_webtransport_session *session)
{
    return sulfur_webtransport_session_shutdown(session, 0, NULL);
}

sulfur_status sulfur_webtransport_session_close_information(const sulfur_webtransport_session *session,
    uint32_t *code, const char **reason)
{
    if (session == NULL || code == NULL || reason == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (session->state == SULFUR_WEBTRANSPORT_OPEN || session->state == SULFUR_WEBTRANSPORT_CONNECTING) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *code = session->close_code;
    *reason = session->close_reason;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_session_path(const sulfur_webtransport_session *session,
    const char **path, size_t *path_size)
{
    if (session == NULL || path == NULL || path_size == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *path = session->path;
    *path_size = session->path_size;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_webtransport_session_destroy(sulfur_webtransport_session *session)
{
    if (session != NULL) {
        sulfur_webtransport_endpoint *endpoint = session->endpoint;
        if (session->connection != NULL) {
            picoquic_delete_cnx(session->connection);
            session->connection = NULL;
        }
        while (session->streams != NULL) {
            sulfur_webtransport_stream_destroy(session->streams);
        }
        while (session->incoming.first != NULL) {
            pop_datagram(session, &session->incoming);
        }
        while (session->outgoing.first != NULL) {
            pop_datagram(session, &session->outgoing);
        }
        picowt_release_capsule(&session->capsule);
        sulfur_webtransport_session **link = &endpoint->sessions;
        while (*link != session) {
            link = &(*link)->next;
        }
        *link = session->next;
        --endpoint->session_count;
        release(session, sizeof(*session) + session->path_size + 1);
        free(session);
    }
}

sulfur_status sulfur_webtransport_stream_open(sulfur_webtransport_session *session,
    sulfur_webtransport_direction direction, sulfur_webtransport_stream **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (session == NULL || (direction != SULFUR_WEBTRANSPORT_BIDIRECTIONAL &&
            direction != SULFUR_WEBTRANSPORT_UNIDIRECTIONAL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (session->state != SULFUR_WEBTRANSPORT_OPEN || session->connection == NULL || session->control == NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_webtransport_stream *stream;
    sulfur_status status = new_stream(session, direction, false, &stream);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    h3zero_stream_ctx_t *backend = picowt_create_local_stream(session->connection,
        direction == SULFUR_WEBTRANSPORT_BIDIRECTIONAL, picoquic_get_callback_context(session->connection),
        session->control->stream_id);
    if (backend == NULL) {
        sulfur_webtransport_stream_destroy(stream);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    bind_stream(stream, backend);
    *out = stream;
    wake_endpoint(session->endpoint);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_stream_accept(sulfur_webtransport_session *session, sulfur_webtransport_stream **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (session == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (sulfur_webtransport_stream *stream = session->streams; stream != NULL; stream = stream->next) {
        if (!stream->accepted) {
            stream->accepted = true;
            *out = stream;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_webtransport_stream_read(sulfur_webtransport_stream *stream, void *bytes, size_t capacity, size_t *read)
{
    if (read == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *read = 0;
    if (stream == NULL || bytes == NULL || capacity == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->receive.capacity == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t count = minimum(capacity, stream->receive.size);
    if (count != 0) {
        queue_read(&stream->receive, bytes, count);
        *read = count;
        if (stream->backend != NULL && stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
            (void)picoquic_open_flow_control(stream->session->connection, stream->info.id,
                stream->receive.capacity - stream->receive.size);
            wake_endpoint(stream->session->endpoint);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_OPEN) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_FINISHED
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

sulfur_status sulfur_webtransport_stream_write(sulfur_webtransport_stream *stream, const void *bytes, size_t size,
    size_t *written)
{
    if (written == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *written = 0;
    if (stream == NULL || (bytes == NULL && size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->send.capacity == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (stream->backend == NULL || stream->info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN || stream->finish_requested) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    const size_t count = minimum(size, stream->send.capacity - stream->send.size);
    if (count < size) {
        stream->write_blocked = true;
    }
    if (count == 0) {
        return size == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (picoquic_mark_active_stream_v2(stream->session->connection, stream->info.id, 1) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    queue_write(&stream->send, bytes, count);
    wake_endpoint(stream->session->endpoint);
    *written = count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_stream_finish(sulfur_webtransport_stream *stream)
{
    if (stream == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->send.capacity == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (stream->backend == NULL || stream->info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN ||
        picoquic_mark_active_stream_v2(stream->session->connection, stream->info.id, 1) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    stream->finish_requested = true;
    wake_endpoint(stream->session->endpoint);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_stream_reset(sulfur_webtransport_stream *stream, uint32_t code)
{
    if (stream == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->send.capacity == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (stream->backend == NULL || stream->info.send != SULFUR_WEBTRANSPORT_STREAM_OPEN ||
        picowt_reset_stream(stream->session->connection, stream->backend, encode_stream_error(code)) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    stream->info.send = SULFUR_WEBTRANSPORT_STREAM_CANCELLED;
    stream->info.send_error = code;
    stream->send.size = 0;
    stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET);
    wake_endpoint(stream->session->endpoint);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_stream_cancel(sulfur_webtransport_stream *stream, uint32_t code)
{
    if (stream == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->receive.capacity == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (stream->backend == NULL || stream->info.receive != SULFUR_WEBTRANSPORT_STREAM_OPEN ||
        picoquic_stop_sending(stream->session->connection, stream->info.id, encode_stream_error(code)) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    stream->info.receive = SULFUR_WEBTRANSPORT_STREAM_CANCELLED;
    stream->info.receive_error = code;
    stream->receive.size = 0;
    stream_signal(stream, SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET);
    wake_endpoint(stream->session->endpoint);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_stream_get_information(const sulfur_webtransport_stream *stream, sulfur_webtransport_stream_information *info)
{
    if (stream == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = stream->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_webtransport_session *sulfur_webtransport_stream_get_session(const sulfur_webtransport_stream *stream)
{
    return stream == NULL ? NULL : stream->session;
}

void sulfur_webtransport_stream_destroy(sulfur_webtransport_stream *stream)
{
    if (stream == NULL) {
        return;
    }
    sulfur_webtransport_session *session = stream->session;
    if (stream->backend != NULL && session->connection != NULL) {
        reject_stream(session->connection, stream->backend,
            stream->info.send == SULFUR_WEBTRANSPORT_STREAM_OPEN,
            stream->info.receive == SULFUR_WEBTRANSPORT_STREAM_OPEN);
    }
    sulfur_webtransport_stream **entry = &session->streams;
    while (*entry != stream) {
        entry = &(*entry)->next;
    }
    *entry = stream->next;
    --session->stream_count;
    wake_endpoint(session->endpoint);
    release(session, stream->allocation);
    free(stream);
}

size_t sulfur_webtransport_datagram_max_payload(const sulfur_webtransport_session *session)
{
    if (session == NULL || session->state != SULFUR_WEBTRANSPORT_OPEN ||
        session->connection == NULL || session->control == NULL) {
        return 0;
    }
    const picoquic_cnx_t *connection = session->connection;
    const size_t mtu = connection->path[0]->send_mtu;
    const size_t quic_overhead = 1U + PICOQUIC_CONNECTION_ID_MAX_SIZE + 4U + 16U;
    const size_t datagram_overhead = 3U + picoquic_frames_varint_encode_length(session->control->stream_id >> 2);
    const size_t peer_limit = connection->remote_parameters.max_datagram_frame_size;
    const size_t available = mtu > quic_overhead ? minimum(mtu - quic_overhead, peer_limit) : 0;
    return available > datagram_overhead ? available - datagram_overhead : 0;
}

sulfur_status sulfur_webtransport_datagram_send_expiring(sulfur_webtransport_session *session,
    const void *bytes, size_t size, uint32_t lifetime_ms)
{
    if (session == NULL || (bytes == NULL && size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t limit = sulfur_webtransport_datagram_max_payload(session);
    if (limit == 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (size > limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t now = picoquic_current_time();
    expire_datagrams(session, now);
    sulfur_status status = enqueue_datagram(session, &session->outgoing, session->endpoint->options.limits.outgoing_datagrams,
        bytes, size, lifetime_ms == 0 ? 0 : now + (uint64_t)lifetime_ms * 1000U);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)picoquic_mark_datagram_ready(session->connection, 1);
        wake_endpoint(session->endpoint);
    } else {
        ++session->stats.outgoing_dropped;
    }
    return status;
}

sulfur_status sulfur_webtransport_datagram_send(sulfur_webtransport_session *session, const void *bytes, size_t size)
{
    return sulfur_webtransport_datagram_send_expiring(session, bytes, size, 0);
}

sulfur_status sulfur_webtransport_datagram_receive_timed(sulfur_webtransport_session *session,
    void *bytes, size_t capacity, size_t *size, uint64_t *arrival_ns)
{
    if (size == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *size = 0;
    if (arrival_ns != NULL) {
        *arrival_ns = 0;
    }
    if (session == NULL || (bytes == NULL && capacity != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    datagram *entry = session->incoming.first;
    if (entry == NULL) {
        return session->state == SULFUR_WEBTRANSPORT_OPEN ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_TRANSFER_FAILED;
    }
    *size = entry->size;
    if (arrival_ns != NULL) {
        *arrival_ns = entry->arrival_ns;
    }
    if (entry->size > capacity) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (entry->size != 0) {
        memcpy(bytes, entry->data, entry->size);
    }
    pop_datagram(session, &session->incoming);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_datagram_receive(sulfur_webtransport_session *session, void *bytes, size_t capacity,
    size_t *size)
{
    return sulfur_webtransport_datagram_receive_timed(session, bytes, capacity, size, NULL);
}

sulfur_status sulfur_webtransport_datagram_discard(sulfur_webtransport_session *session)
{
    if (session == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (session->incoming.first == NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    pop_datagram(session, &session->incoming);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_webtransport_datagram_get_stats(const sulfur_webtransport_session *session,
    sulfur_webtransport_datagram_stats *stats)
{
    if (session == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stats = session->stats;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_webtransport_endpoint_id(const sulfur_webtransport_endpoint *endpoint)
{
    return endpoint == NULL ? 0 : endpoint->id;
}

uint64_t sulfur_webtransport_session_id(const sulfur_webtransport_session *session)
{
    return session == NULL ? 0 : session->id;
}

static bool flush_notifications(sulfur_webtransport_endpoint *endpoint, sulfur_webtransport_session *session,
    sulfur_webtransport_stream *stream, uint32_t *pending)
{
    const uint32_t queued = *pending;
    *pending = 0;
    for (unsigned kind = 0; kind <= SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR; ++kind) {
        if ((queued & (1U << kind)) != 0) {
            const sulfur_status status = session != NULL ? session->diagnostic.status : SULFUR_STATUS_TRANSFER_FAILED;
            notify(endpoint, session, stream, (sulfur_webtransport_event_kind)kind, status);
        }
    }
    return *pending != 0;
}

static void endpoint_timer(void *user);

static sulfur_status arm_endpoint_timer(sulfur_webtransport_endpoint *endpoint, uint64_t ns)
{
    if (endpoint->timer != 0) {
        return sulfur_event_loop_reschedule_timer(endpoint->loop, endpoint->timer, ns);
    }
    return sulfur_event_loop_after(endpoint->loop, ns, endpoint_timer, endpoint, &endpoint->timer);
}

static void wake_endpoint(sulfur_webtransport_endpoint *endpoint)
{
    if (endpoint->loop != NULL) {
        (void)arm_endpoint_timer(endpoint, 1);
        (void)sulfur_event_loop_wake(endpoint->loop);
    }
}

static sulfur_status service_event_loop(sulfur_webtransport_endpoint *endpoint)
{
    sulfur_webtransport_diagnostic diagnostic;
    if (sulfur_webtransport_endpoint_poll(endpoint, 0, &diagnostic) != SULFUR_STATUS_SUCCESS) {
        notify(endpoint, NULL, NULL, SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR, diagnostic.status);
    }
    bool pending = flush_notifications(endpoint, NULL, NULL, &endpoint->pending_events);
    for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
        pending |= flush_notifications(endpoint, session, NULL, &session->pending_events);
        for (sulfur_webtransport_stream *stream = session->streams; stream != NULL; stream = stream->next) {
            pending |= flush_notifications(endpoint, session, stream, &stream->pending_events);
        }
    }
    const int64_t maximum = INT64_C(86400000000);
    int64_t delay = endpoint_delay(endpoint, picoquic_current_time(), maximum);
#ifdef _WIN32
    if (delay > 2000) delay = 2000;
#endif
    if (pending && delay > 1000) {
        delay = 1000;
    }
    if (delay == maximum) {
        if (endpoint->timer != 0) {
            (void)sulfur_event_loop_cancel_timer(endpoint->loop, endpoint->timer);
            endpoint->timer = 0;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    return arm_endpoint_timer(endpoint, delay > 0 ? (uint64_t)delay * 1000U : 1);
}

static void endpoint_timer(void *user)
{
    sulfur_webtransport_endpoint *endpoint = user;
    endpoint->timer = 0;
    const sulfur_status status = service_event_loop(endpoint);
    if (status != SULFUR_STATUS_SUCCESS) {
        notify(endpoint, NULL, NULL, SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR, status);
    }
}

#ifndef _WIN32
static sulfur_status endpoint_ready(void *user, uint32_t readiness)
{
    sulfur_webtransport_endpoint *endpoint = user;
    if ((readiness & SULFUR_EVENT_ERROR) != 0) {
        notify(endpoint, NULL, NULL, SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR, SULFUR_STATUS_TRANSFER_FAILED);
    }
    return service_event_loop(endpoint);
}

#endif
sulfur_status sulfur_webtransport_endpoint_attach(sulfur_webtransport_endpoint *endpoint, sulfur_event_loop *loop)
{
    if (endpoint == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (endpoint->loop != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_event_context *events;
    sulfur_status status = sulfur_event_loop_get_events(loop, &events);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
#ifndef _WIN32
    status = sulfur_event_loop_add_source(loop, endpoint->socket, SULFUR_EVENT_READABLE, NULL, endpoint_ready,
        NULL, endpoint, &endpoint->source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
#endif
    endpoint->loop = loop;
    endpoint->events = events;
    status = arm_endpoint_timer(endpoint, 1);
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_webtransport_endpoint_detach(endpoint);
    }
    return status;
}

sulfur_status sulfur_webtransport_endpoint_detach(sulfur_webtransport_endpoint *endpoint)
{
    if (endpoint == NULL || (endpoint->loop != NULL && !sulfur_event_loop_is_owner_thread(endpoint->loop))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (endpoint->loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (endpoint->timer != 0) {
        (void)sulfur_event_loop_cancel_timer(endpoint->loop, endpoint->timer);
        endpoint->timer = 0;
    }
#ifdef _WIN32
    const sulfur_status status = SULFUR_STATUS_SUCCESS;
#else
    const sulfur_status status = sulfur_event_loop_remove_source(endpoint->loop, endpoint->source);
#endif
    endpoint->loop = NULL;
    endpoint->events = NULL;
    return status;
}
