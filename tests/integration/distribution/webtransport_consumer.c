#define _POSIX_C_SOURCE 200809L
#include <sulfur/webtransport.h>
#include <stdio.h>
#include <stdlib.h>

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
    check(sulfur_webtransport_endpoint_poll(server, 1, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "poll server", &diagnostic);
}

static void handshake(sulfur_webtransport_endpoint *server, const char *host, const char *path,
    const char *ca, bool success)
{
    sulfur_webtransport_diagnostic diagnostic = {0};
    sulfur_webtransport_config config = {.max_sessions = 1, .ca_file = ca};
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
        check(sulfur_webtransport_session_close(session) == SULFUR_STATUS_SUCCESS, "close client session", NULL);
        for (size_t i = 0; i < 600 && sulfur_webtransport_session_state(accepted, NULL) == SULFUR_WEBTRANSPORT_OPEN; ++i) {
            pump(client, server);
        }
        check(sulfur_webtransport_session_state(accepted, NULL) == SULFUR_WEBTRANSPORT_CLOSED,
            "observe peer close", NULL);
        sulfur_webtransport_session_destroy(accepted);
    } else {
        check(diagnostic.status == SULFUR_STATUS_TRANSFER_FAILED && diagnostic.message[0] != '\0',
            "require failed-handshake diagnostic", &diagnostic);
    }
    sulfur_webtransport_session_destroy(session);
    sulfur_webtransport_endpoint_destroy(client);
}

int main(int argc, char **argv)
{
    check(argc == 5, "expected CA, certificate, key and unrelated CA paths", NULL);
    sulfur_webtransport_diagnostic diagnostic = {0};
    sulfur_webtransport_config config = {
        .bind_address = "0.0.0.0", .max_sessions = 8, .certificate_file = argv[2], .private_key_file = argv[3],
        .server_path = "/session", .allow_native_clients = true,
    };
    sulfur_webtransport_endpoint *server;
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create server", &diagnostic);
    handshake(server, "localhost", "/session", argv[1], true);
    handshake(server, "127.0.0.1", "/session", argv[1], false);
    handshake(server, "localhost", "/session", argv[4], false);
    handshake(server, "localhost", "/missing", argv[1], false);
    check(setenv("SSL_CERT_FILE", argv[1], 1) == 0, "set default CA fixture", NULL);
    handshake(server, "localhost", "/session", NULL, true);
    sulfur_webtransport_endpoint_destroy(server);

    config.allow_native_clients = false;
    config.allowed_origin = "https://allowed.example";
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_SUCCESS,
        "create browser-Origin-only server", &diagnostic);
    handshake(server, "localhost", "/session", argv[1], false);
    sulfur_webtransport_endpoint_destroy(server);

    config.certificate_file = argv[4];
    check(sulfur_webtransport_endpoint_create(&config, &server, &diagnostic) == SULFUR_STATUS_INITIALIZATION_FAILED &&
        server == NULL, "reject mismatched certificate and key", &diagnostic);
    return 0;
}
