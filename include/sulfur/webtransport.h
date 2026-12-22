#ifndef SULFUR_WEBTRANSPORT_H
#define SULFUR_WEBTRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/event.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_webtransport_endpoint sulfur_webtransport_endpoint;
typedef struct sulfur_webtransport_session sulfur_webtransport_session;
typedef struct sulfur_webtransport_stream sulfur_webtransport_stream;

typedef enum sulfur_webtransport_state {
    SULFUR_WEBTRANSPORT_CONNECTING,
    SULFUR_WEBTRANSPORT_OPEN,
    SULFUR_WEBTRANSPORT_CLOSED,
    SULFUR_WEBTRANSPORT_FAILED,
    SULFUR_WEBTRANSPORT_CLOSING,
} sulfur_webtransport_state;

typedef enum sulfur_webtransport_direction {
    SULFUR_WEBTRANSPORT_BIDIRECTIONAL,
    SULFUR_WEBTRANSPORT_UNIDIRECTIONAL,
} sulfur_webtransport_direction;

typedef enum sulfur_webtransport_stream_state {
    SULFUR_WEBTRANSPORT_STREAM_UNAVAILABLE,
    SULFUR_WEBTRANSPORT_STREAM_OPEN,
    SULFUR_WEBTRANSPORT_STREAM_FINISHED,
    SULFUR_WEBTRANSPORT_STREAM_RESET,
    SULFUR_WEBTRANSPORT_STREAM_CANCELLED,
    SULFUR_WEBTRANSPORT_STREAM_FAILED,
    SULFUR_WEBTRANSPORT_STREAM_SESSION_CLOSED,
} sulfur_webtransport_stream_state;

typedef struct sulfur_webtransport_stream_information {
    uint64_t id;
    sulfur_webtransport_direction direction;
    bool incoming;
    sulfur_webtransport_stream_state send, receive;
    uint32_t send_error, receive_error;
} sulfur_webtransport_stream_information;

typedef struct sulfur_webtransport_limits {
    uint32_t max_streams;
    size_t stream_send_bytes, stream_receive_bytes;
    size_t session_bytes, endpoint_bytes;
    uint32_t incoming_datagrams, outgoing_datagrams;
    uint32_t connect_timeout_ms, idle_timeout_ms, shutdown_timeout_ms;
} sulfur_webtransport_limits;

typedef struct sulfur_webtransport_session_request {
    const char *authority, *path, *origin;
    size_t authority_size, path_size, origin_size;
} sulfur_webtransport_session_request;

typedef bool (*sulfur_webtransport_authorize_function)(const sulfur_webtransport_session_request *, void *user);

typedef enum sulfur_webtransport_event_kind {
    SULFUR_WEBTRANSPORT_EVENT_SESSION_OPEN,
    SULFUR_WEBTRANSPORT_EVENT_SESSION_AVAILABLE,
    SULFUR_WEBTRANSPORT_EVENT_SESSION_REJECTED,
    SULFUR_WEBTRANSPORT_EVENT_STREAM_AVAILABLE,
    SULFUR_WEBTRANSPORT_EVENT_STREAM_READABLE,
    SULFUR_WEBTRANSPORT_EVENT_STREAM_WRITABLE,
    SULFUR_WEBTRANSPORT_EVENT_STREAM_COMPLETED,
    SULFUR_WEBTRANSPORT_EVENT_STREAM_RESET,
    SULFUR_WEBTRANSPORT_EVENT_DATAGRAM_AVAILABLE,
    SULFUR_WEBTRANSPORT_EVENT_SESSION_CLOSED,
    SULFUR_WEBTRANSPORT_EVENT_TRANSPORT_ERROR,
} sulfur_webtransport_event_kind;

typedef struct sulfur_webtransport_event {
    sulfur_webtransport_event_kind kind;
    uint64_t endpoint_id, session_id, stream_id;
    sulfur_status status;
} sulfur_webtransport_event;

extern const sulfur_event_type sulfur_webtransport_event_type;

typedef struct sulfur_webtransport_diagnostic {
    sulfur_status status;
    char message[192];
} sulfur_webtransport_diagnostic;

typedef struct sulfur_webtransport_configuration {
    const char *bind_address;
    uint16_t port;
    uint32_t max_sessions;
    const char *ca_file;
    const char *certificate_file;
    const char *private_key_file;
    const char *server_path;
    const char *allowed_origin;
    bool allow_native_clients;
    const char *const *server_paths;
    size_t server_path_count;
} sulfur_webtransport_configuration;

typedef struct sulfur_webtransport_options {
    sulfur_webtransport_limits limits;
    sulfur_webtransport_authorize_function authorize;
    void *authorize_user;
} sulfur_webtransport_options;

typedef struct sulfur_webtransport_datagram_stats {
    uint64_t incoming_dropped, outgoing_dropped;
} sulfur_webtransport_datagram_stats;

sulfur_status sulfur_webtransport_endpoint_create_with_options(const sulfur_webtransport_configuration *config,
    const sulfur_webtransport_options *options, sulfur_webtransport_endpoint **endpoint,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_endpoint_create(const sulfur_webtransport_configuration *config,
    sulfur_webtransport_endpoint **endpoint, sulfur_webtransport_diagnostic *diagnostic);
void sulfur_webtransport_endpoint_destroy(sulfur_webtransport_endpoint *endpoint);
uint16_t sulfur_webtransport_endpoint_port(const sulfur_webtransport_endpoint *endpoint);
sulfur_status sulfur_webtransport_endpoint_poll(sulfur_webtransport_endpoint *endpoint, uint32_t timeout_milliseconds,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_connect(sulfur_webtransport_endpoint *endpoint, const char *host,
    uint16_t port, const char *path, sulfur_webtransport_session **session,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_accept(sulfur_webtransport_endpoint *endpoint,
    sulfur_webtransport_session **session);
sulfur_webtransport_state sulfur_webtransport_session_state(const sulfur_webtransport_session *session,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_session_close(sulfur_webtransport_session *session);
sulfur_status sulfur_webtransport_session_shutdown(sulfur_webtransport_session *session, uint32_t code, const char *reason);
sulfur_status sulfur_webtransport_session_close_information(const sulfur_webtransport_session *session,
    uint32_t *code, const char **reason);
sulfur_status sulfur_webtransport_session_path(const sulfur_webtransport_session *session,
    const char **path, size_t *path_size);
void sulfur_webtransport_session_destroy(sulfur_webtransport_session *session);

uint64_t sulfur_webtransport_endpoint_id(const sulfur_webtransport_endpoint *endpoint);
uint64_t sulfur_webtransport_session_id(const sulfur_webtransport_session *session);
sulfur_status sulfur_webtransport_endpoint_attach(sulfur_webtransport_endpoint *endpoint, sulfur_event_loop *loop);
sulfur_status sulfur_webtransport_endpoint_detach(sulfur_webtransport_endpoint *endpoint);

sulfur_status sulfur_webtransport_stream_open(sulfur_webtransport_session *session,
    sulfur_webtransport_direction direction, sulfur_webtransport_stream **stream);
sulfur_status sulfur_webtransport_stream_accept(sulfur_webtransport_session *session, sulfur_webtransport_stream **stream);
sulfur_status sulfur_webtransport_stream_read(sulfur_webtransport_stream *stream, void *bytes, size_t capacity, size_t *read);
sulfur_status sulfur_webtransport_stream_write(sulfur_webtransport_stream *stream, const void *bytes, size_t size, size_t *written);
sulfur_status sulfur_webtransport_stream_finish(sulfur_webtransport_stream *stream);
sulfur_status sulfur_webtransport_stream_reset(sulfur_webtransport_stream *stream, uint32_t code);
sulfur_status sulfur_webtransport_stream_cancel(sulfur_webtransport_stream *stream, uint32_t code);
sulfur_status sulfur_webtransport_stream_get_information(const sulfur_webtransport_stream *stream, sulfur_webtransport_stream_information *info);
sulfur_webtransport_session *sulfur_webtransport_stream_get_session(const sulfur_webtransport_stream *stream);
void sulfur_webtransport_stream_destroy(sulfur_webtransport_stream *stream);

size_t sulfur_webtransport_datagram_max_payload(const sulfur_webtransport_session *session);
sulfur_status sulfur_webtransport_datagram_send(sulfur_webtransport_session *session, const void *bytes, size_t size);
sulfur_status sulfur_webtransport_datagram_send_expiring(sulfur_webtransport_session *session,
    const void *bytes, size_t size, uint32_t lifetime_milliseconds);
sulfur_status sulfur_webtransport_datagram_receive(sulfur_webtransport_session *session, void *bytes, size_t capacity, size_t *size);
sulfur_status sulfur_webtransport_datagram_receive_timed(sulfur_webtransport_session *session,
    void *bytes, size_t capacity, size_t *size, uint64_t *arrival_nanoseconds);
sulfur_status sulfur_webtransport_datagram_discard(sulfur_webtransport_session *session);
sulfur_status sulfur_webtransport_datagram_get_stats(const sulfur_webtransport_session *session,
    sulfur_webtransport_datagram_stats *stats);

#ifdef __cplusplus
}
#endif

#endif
