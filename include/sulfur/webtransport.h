#ifndef SULFUR_WEBTRANSPORT_H
#define SULFUR_WEBTRANSPORT_H

#include <stdbool.h>
#include <stdint.h>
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
} sulfur_webtransport_state;

typedef struct sulfur_webtransport_diagnostic {
    sulfur_status status;
    char message[192];
} sulfur_webtransport_diagnostic;

typedef struct sulfur_webtransport_config {
    const char *bind_address;
    uint16_t port;
    uint32_t max_sessions;
    const char *ca_file;
    const char *certificate_file;
    const char *private_key_file;
    const char *server_path;
    const char *allowed_origin;
    bool allow_native_clients;
} sulfur_webtransport_config;

sulfur_status sulfur_webtransport_endpoint_create(const sulfur_webtransport_config *config,
    sulfur_webtransport_endpoint **endpoint, sulfur_webtransport_diagnostic *diagnostic);
void sulfur_webtransport_endpoint_destroy(sulfur_webtransport_endpoint *endpoint);
uint16_t sulfur_webtransport_endpoint_port(const sulfur_webtransport_endpoint *endpoint);
sulfur_status sulfur_webtransport_endpoint_poll(sulfur_webtransport_endpoint *endpoint, uint32_t timeout_ms,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_connect(sulfur_webtransport_endpoint *endpoint, const char *host,
    uint16_t port, const char *path, sulfur_webtransport_session **session,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_accept(sulfur_webtransport_endpoint *endpoint,
    sulfur_webtransport_session **session);
sulfur_webtransport_state sulfur_webtransport_session_state(const sulfur_webtransport_session *session,
    sulfur_webtransport_diagnostic *diagnostic);
sulfur_status sulfur_webtransport_session_close(sulfur_webtransport_session *session);
void sulfur_webtransport_session_destroy(sulfur_webtransport_session *session);

#ifdef __cplusplus
}
#endif

#endif
