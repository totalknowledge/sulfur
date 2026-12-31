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
    /* Large payloads reuse the request mechanism. The host gives each worker one sealed, fixed-size reply memfd
     * at startup; the worker writes replies and broker calls larger than a packet into it and sends only the size.
     * Broker results larger than a packet travel like large requests, as a sealed memfd attached to the packet. */
    SANDBOX_PACKET_REPLY_BUFFER,
    SANDBOX_PACKET_REPLY_PAYLOAD,
    SANDBOX_PACKET_CALL_PAYLOAD,
    SANDBOX_PACKET_RETURN_PAYLOAD,
    SANDBOX_PACKET_CLOSE,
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
int sandbox_reply_buffer_receive(int fd, size_t capacity, int *buffer);
int sandbox_payload_stage(const void *data, size_t size);
int sandbox_payload_read(int fd, size_t size, void **data);
size_t sandbox_payload_capacity(size_t memory, uint64_t output, const sulfur_embed_value_limits *values);
bool sandbox_packet_ends_phase(const sandbox_packet *packet, sulfur_sandbox_state state, uint32_t sequence);
size_t sandbox_resource_limit(const sulfur_sandbox *sandbox);
void sandbox_value_limits(const sulfur_sandbox *sandbox, sulfur_embed_value_limits *limits);
void sandbox_worker_value_limits(const sulfur_sandbox_worker *worker, sulfur_embed_value_limits *limits);
void *sandbox_worker_reply(sulfur_sandbox_worker *worker, size_t size);
sulfur_status sandbox_worker_call_payload(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void **reply, size_t *reply_size);
void *sandbox_request_state(const sulfur_sandbox *sandbox);
void sandbox_set_request_state(sulfur_sandbox *sandbox, void *state, void (*release)(void *));

#endif
