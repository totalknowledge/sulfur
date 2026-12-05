#define _POSIX_C_SOURCE 200809L
#include <sulfur/webtransport.h>

#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/pem.h>
#include <openssl/x509.h>
#include "pico_webtransport.h"
#include "picosocks.h"
#include "tls_api.h"

struct sulfur_webtransport_endpoint {
    picoquic_quic_t *quic;
    int socket;
    struct sockaddr_storage address;
    uint16_t port;
    uint32_t max_sessions, session_count;
    sulfur_webtransport_session *sessions;
    picohttp_server_parameters_t server;
    picohttp_server_path_item_t route;
    char *path, *origin;
    bool allow_native;
};

struct sulfur_webtransport_session {
    sulfur_webtransport_endpoint *endpoint;
    sulfur_webtransport_session *next;
    picoquic_cnx_t *connection;
    h3zero_stream_ctx_t *control;
    sulfur_webtransport_state state;
    sulfur_webtransport_diagnostic diagnostic;
    bool accepted;
};

static pthread_once_t backend_once = PTHREAD_ONCE_INIT;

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
    picoquic_cnx_t *connection, h3zero_stream_ctx_t *control, sulfur_webtransport_state state)
{
    sulfur_webtransport_session *session = calloc(1, sizeof(*session));
    if (session != NULL) {
        session->endpoint = endpoint;
        session->connection = connection;
        session->control = control;
        session->state = state;
        session->next = endpoint->sessions;
        endpoint->sessions = session;
        ++endpoint->session_count;
    }
    return session;
}

static int session_event(picoquic_cnx_t *connection, uint8_t *bytes, size_t length,
    picohttp_call_back_event_t event, h3zero_stream_ctx_t *stream, void *user)
{
    (void)connection;
    (void)bytes;
    (void)length;
    sulfur_webtransport_session *session = user;
    switch (event) {
    case picohttp_callback_connect_accepted:
        session->state = SULFUR_WEBTRANSPORT_OPEN;
        break;
    case picohttp_callback_connect_refused:
        session->state = SULFUR_WEBTRANSPORT_FAILED;
        report(&session->diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "Peer rejected WebTransport CONNECT");
        break;
    case picohttp_callback_post_fin:
    case picohttp_callback_reset:
        if (stream == session->control && session->state == SULFUR_WEBTRANSPORT_OPEN) {
            session->state = SULFUR_WEBTRANSPORT_CLOSED;
        }
        break;
    case picohttp_callback_deregister:
        session->control = NULL;
        if (session->state == SULFUR_WEBTRANSPORT_CONNECTING) {
            session->state = SULFUR_WEBTRANSPORT_FAILED;
            report(&session->diagnostic, SULFUR_STATUS_TRANSFER_FAILED,
                "QUIC or TLS handshake ended before WebTransport CONNECT was accepted");
        } else if (session->state == SULFUR_WEBTRANSPORT_OPEN) {
            session->state = SULFUR_WEBTRANSPORT_CLOSED;
        }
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

static int connection_event(picoquic_cnx_t *connection, uint64_t stream_id, uint8_t *bytes, size_t length,
    picoquic_call_back_event_t event, void *h3, void *stream)
{
    if (event == picoquic_callback_close || event == picoquic_callback_application_close ||
        event == picoquic_callback_stateless_reset) {
        picohttp_server_parameters_t *config = picoquic_get_default_callback_context(picoquic_get_quic_ctx(connection));
        sulfur_webtransport_endpoint *endpoint = config->path_table->path_app_ctx;
        for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL; session = session->next) {
            if (session->connection == connection) {
                session->connection = NULL;
                if (session->state == SULFUR_WEBTRANSPORT_CONNECTING) {
                    session->state = SULFUR_WEBTRANSPORT_FAILED;
                    report(&session->diagnostic, SULFUR_STATUS_TRANSFER_FAILED,
                        "QUIC or TLS handshake ended before WebTransport CONNECT was accepted");
                } else if (session->state == SULFUR_WEBTRANSPORT_OPEN) {
                    session->state = SULFUR_WEBTRANSPORT_CLOSED;
                }
                break;
            }
        }
        if (picoquic_is_client(connection)) {
            h3zero_callback_delete_context(connection, h3);
            return 0;
        }
    }
    return h3zero_callback(connection, stream_id, bytes, length, event, h3, stream);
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
    if (event != picohttp_callback_connect || endpoint->session_count >= endpoint->max_sessions ||
        length != strlen(endpoint->path) || memcmp(path, endpoint->path, length) != 0 ||
        !picowt_is_webtransport_connect(stream) || !origin_allowed(endpoint, &stream->ps.stream_state.header)) {
        return -1;
    }
    sulfur_webtransport_session *session = add_session(endpoint, connection, stream, SULFUR_WEBTRANSPORT_OPEN);
    if (session == NULL) {
        return -1;
    }
    h3zero_callback_ctx_t *h3 = picoquic_get_callback_context(connection);
    if (h3zero_declare_stream_prefix(h3, stream->stream_id, session_event, session) != 0) {
        endpoint->sessions = session->next;
        --endpoint->session_count;
        free(session);
        return -1;
    }
    stream->path_callback = session_event;
    stream->path_callback_ctx = session;
    picoquic_set_callback(connection, connection_event, h3);
    return 0;
}

static int bind_socket(sulfur_webtransport_endpoint *endpoint, const char *address, uint16_t port)
{
    char service[6];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    const struct addrinfo hints = {.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV, .ai_socktype = SOCK_DGRAM};
    struct addrinfo *resolved;
    if (getaddrinfo(address, service, &hints, &resolved) != 0) {
        return -1;
    }
    const int fd = socket(resolved->ai_family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);
    socklen_t size = sizeof(endpoint->address);
    const bool bound = fd >= 0 && picoquic_socket_set_pkt_info(fd, resolved->ai_family) == 0 &&
        bind(fd, resolved->ai_addr, resolved->ai_addrlen) == 0 &&
        getsockname(fd, (struct sockaddr *)&endpoint->address, &size) == 0;
    freeaddrinfo(resolved);
    if (!bound) {
        if (fd >= 0) {
            close(fd);
        }
        return -1;
    }
    endpoint->port = endpoint->address.ss_family == AF_INET6
        ? ntohs(((const struct sockaddr_in6 *)&endpoint->address)->sin6_port)
        : ntohs(((const struct sockaddr_in *)&endpoint->address)->sin_port);
    return fd;
}

sulfur_status sulfur_webtransport_endpoint_create(const sulfur_webtransport_config *config,
    sulfur_webtransport_endpoint **out, sulfur_webtransport_diagnostic *diagnostic)
{
    if (out == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing endpoint output");
    }
    *out = NULL;
    if (config == NULL || config->max_sessions == 0) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing endpoint configuration or session limit");
    }
    const bool listening = config->server_path != NULL;
    if ((listening && (!path_valid(config->server_path) || config->certificate_file == NULL ||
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
    endpoint->socket = bind_socket(endpoint, config->bind_address == NULL ? "127.0.0.1" : config->bind_address,
        config->port);
    endpoint->max_sessions = config->max_sessions;
    if (endpoint->socket < 0) {
        sulfur_webtransport_endpoint_destroy(endpoint);
        return report(diagnostic, SULFUR_STATUS_INITIALIZATION_FAILED, "Could not bind the WebTransport UDP socket");
    }
    endpoint->route.path_app_ctx = endpoint;
    endpoint->server.path_table = &endpoint->route;
    if (listening) {
        endpoint->path = strdup(config->server_path);
        endpoint->origin = config->allowed_origin == NULL ? NULL : strdup(config->allowed_origin);
        if (endpoint->path == NULL || (config->allowed_origin != NULL && endpoint->origin == NULL)) {
            sulfur_webtransport_endpoint_destroy(endpoint);
            return report(diagnostic, SULFUR_STATUS_ALLOCATION_FAILED, "Could not copy the WebTransport route");
        }
        endpoint->allow_native = config->allow_native_clients;
        endpoint->route = (picohttp_server_path_item_t){
            .path = endpoint->path, .path_length = strlen(endpoint->path), .path_callback = incoming_session,
            .path_app_ctx = endpoint, .connect_protocol = H3ZERO_WEBTRANSPORT_H3_PROTOCOL,
            .connect_protocol_length = sizeof(H3ZERO_WEBTRANSPORT_H3_PROTOCOL) - 1,
        };
        endpoint->server = (picohttp_server_parameters_t){.path_table = &endpoint->route, .path_table_nb = 1};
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
    *out = endpoint;
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

void sulfur_webtransport_endpoint_destroy(sulfur_webtransport_endpoint *endpoint)
{
    if (endpoint == NULL) {
        return;
    }
    if (endpoint->quic != NULL) {
        picoquic_free(endpoint->quic);
    }
    for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL;) {
        sulfur_webtransport_session *next = session->next;
        free(session);
        session = next;
    }
    if (endpoint->socket >= 0) {
        close(endpoint->socket);
    }
    free(endpoint->path);
    free(endpoint->origin);
    free(endpoint);
}

uint16_t sulfur_webtransport_endpoint_port(const sulfur_webtransport_endpoint *endpoint)
{
    return endpoint == NULL ? 0 : endpoint->port;
}

sulfur_status sulfur_webtransport_endpoint_poll(sulfur_webtransport_endpoint *endpoint, uint32_t timeout_ms,
    sulfur_webtransport_diagnostic *diagnostic)
{
    if (endpoint == NULL || timeout_ms > INT_MAX) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Invalid WebTransport poll arguments");
    }
    const uint64_t now = picoquic_current_time();
    const int64_t delay = picoquic_get_next_wake_delay(endpoint->quic, now, (int64_t)timeout_ms * 1000);
    struct pollfd fd = {.fd = endpoint->socket, .events = POLLIN};
    if (poll(&fd, 1, delay > 0 ? (int)((delay + 999) / 1000) : 0) < 0 && errno != EINTR) {
        return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "WebTransport UDP polling failed");
    }
    uint8_t packet[65536];
    for (unsigned i = 0; (fd.revents & POLLIN) != 0 && i < 64; ++i) {
        struct sockaddr_storage peer, local = endpoint->address;
        int interface = 0;
        unsigned char ecn = 0;
        const int bytes = picoquic_recvmsg(endpoint->socket, &peer, &local, &interface, &ecn, packet, sizeof(packet));
        if (bytes < 0) {
            if (errno == EAGAIN || errno == EINTR) {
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
            socket_error != EAGAIN && socket_error != EINTR && socket_error != ENOBUFS) {
            return report(diagnostic, SULFUR_STATUS_TRANSFER_FAILED, "WebTransport UDP send failed");
        }
    }
    for (sulfur_webtransport_session *session = endpoint->sessions; session != NULL;) {
        sulfur_webtransport_session *next = session->next;
        if (!session->accepted && session->state != SULFUR_WEBTRANSPORT_OPEN) {
            sulfur_webtransport_session_destroy(session);
        }
        session = next;
    }
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

sulfur_status sulfur_webtransport_connect(sulfur_webtransport_endpoint *endpoint, const char *host,
    uint16_t port, const char *path, sulfur_webtransport_session **out, sulfur_webtransport_diagnostic *diagnostic)
{
    if (out == NULL) {
        return report(diagnostic, SULFUR_STATUS_INVALID_ARGUMENT, "Missing session output");
    }
    *out = NULL;
    if (endpoint == NULL || endpoint->path != NULL || host == NULL || host[0] == '\0' || strlen(host) > 253 ||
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
        add_session(endpoint, connection, control, SULFUR_WEBTRANSPORT_CONNECTING);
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
    return report(diagnostic, SULFUR_STATUS_SUCCESS, "");
}

sulfur_status sulfur_webtransport_accept(sulfur_webtransport_endpoint *endpoint, sulfur_webtransport_session **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (endpoint == NULL || endpoint->path == NULL) {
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

sulfur_status sulfur_webtransport_session_close(sulfur_webtransport_session *session)
{
    if (session == NULL || session->state != SULFUR_WEBTRANSPORT_OPEN || session->control == NULL ||
        session->connection == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (picowt_send_close_session_message(session->connection, session->control, 0, NULL) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    session->state = SULFUR_WEBTRANSPORT_CLOSED;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_webtransport_session_destroy(sulfur_webtransport_session *session)
{
    if (session != NULL) {
        sulfur_webtransport_endpoint *endpoint = session->endpoint;
        if (session->connection != NULL) {
            picoquic_delete_cnx(session->connection);
        }
        sulfur_webtransport_session **link = &endpoint->sessions;
        while (*link != session) {
            link = &(*link)->next;
        }
        *link = session->next;
        --endpoint->session_count;
        free(session);
    }
}
