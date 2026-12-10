#ifndef SULFUR_SANDBOX_TRANSPORT_H
#define SULFUR_SANDBOX_TRANSPORT_H

#include <sulfur/sandbox.h>

#define SANDBOX_WORKER_FD 3

enum sandbox_packet_type {
    SANDBOX_PACKET_READY = 1,
    SANDBOX_PACKET_FAILURE,
    SANDBOX_PACKET_REQUEST,
    SANDBOX_PACKET_REPLY,
    SANDBOX_PACKET_CALL,
    SANDBOX_PACKET_RETURN,
    SANDBOX_PACKET_REQUEST_PAYLOAD,
};

typedef struct sandbox_packet {
    unsigned char data[SULFUR_SANDBOX_PACKET_BYTES];
    uint32_t type, sequence, status;
    size_t size;
    int payload_fd;
} sandbox_packet;

int sandbox_packet_send(int fd, const sandbox_packet *packet, int flags);
int sandbox_packet_receive(int fd, sandbox_packet *packet, int flags);
int sandbox_request_receive(int fd, sandbox_packet *packet, size_t maximum, int payload_fd, void **payload);
bool sandbox_packet_ends_phase(const sandbox_packet *packet, sulfur_sandbox_state state, uint32_t sequence);
size_t sandbox_resource_limit(const sulfur_sandbox *sandbox);
void sandbox_value_limits(const sulfur_sandbox *sandbox, sulfur_embed_value_limits *limits);
void sandbox_worker_value_limits(const sulfur_sandbox_worker *worker, sulfur_embed_value_limits *limits);
void *sandbox_request_state(const sulfur_sandbox *sandbox);
void sandbox_set_request_state(sulfur_sandbox *sandbox, void *state, void (*release)(void *));

#endif
