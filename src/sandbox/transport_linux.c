#define _GNU_SOURCE

#include "transport.h"

#include <endian.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define SANDBOX_PROTOCOL_VERSION UINT32_C(1)

int sandbox_packet_send(int fd, const sandbox_packet *packet, int flags)
{
    const bool external = packet->type == SANDBOX_PACKET_REQUEST_PAYLOAD;
    if ((!external && packet->size > sizeof(packet->data)) || packet->size > SULFUR_SANDBOX_REQUEST_BYTES) {
        return EMSGSIZE;
    }
    uint32_t header[] = {htole32(SANDBOX_PROTOCOL_VERSION), htole32(packet->type),
        htole32(packet->sequence), htole32(packet->status), htole32((uint32_t)packet->size)};
    const size_t inline_size = external ? 0 : packet->size;
    struct iovec vectors[] = {{.iov_base = header, .iov_len = sizeof(header)},
        {.iov_base = (void *)packet->data, .iov_len = inline_size}};
    union {
        struct cmsghdr alignment;
        unsigned char data[CMSG_SPACE(sizeof(int))];
    } control = {0};
    struct msghdr message = {.msg_iov = vectors, .msg_iovlen = 2};
    if (external) {
        message.msg_control = control.data;
        message.msg_controllen = sizeof(control.data);
        struct cmsghdr *descriptor = CMSG_FIRSTHDR(&message);
        descriptor->cmsg_level = SOL_SOCKET;
        descriptor->cmsg_type = SCM_RIGHTS;
        descriptor->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(descriptor), &packet->payload_fd, sizeof(int));
    }
    ssize_t sent;
    do {
        sent = sendmsg(fd, &message, flags | MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    return sent < 0 ? errno : (size_t)sent != sizeof(header) + inline_size ? EPROTO : 0;
}

static int receive_packet(int fd, sandbox_packet *packet, int flags, int *payload_fd)
{
    uint32_t header[5];
    struct iovec vectors[] = {{.iov_base = header, .iov_len = sizeof(header)},
        {.iov_base = packet->data, .iov_len = sizeof(packet->data)}};
    struct msghdr message = {.msg_iov = vectors, .msg_iovlen = 2};
    union {
        struct cmsghdr alignment;
        unsigned char data[CMSG_SPACE(sizeof(int))];
    } control;
    if (payload_fd != NULL) {
        *payload_fd = -1;
        message.msg_control = control.data;
        message.msg_controllen = sizeof(control.data);
    }
    ssize_t received;
    do {
        received = recvmsg(fd, &message, flags | MSG_CMSG_CLOEXEC | MSG_TRUNC);
    } while (received < 0 && errno == EINTR);
    if (received <= 0) {
        return received < 0 ? errno : EPIPE;
    }
    if ((message.msg_flags & MSG_CTRUNC) != 0 || (size_t)received < sizeof(header) ||
        le32toh(header[0]) != SANDBOX_PROTOCOL_VERSION) {
        return EPROTO;
    }
    packet->type = le32toh(header[1]);
    packet->sequence = le32toh(header[2]);
    packet->status = le32toh(header[3]);
    packet->size = le32toh(header[4]);
    struct cmsghdr *descriptor = CMSG_FIRSTHDR(&message);
    if (packet->type == SANDBOX_PACKET_REQUEST_PAYLOAD) {
        if (payload_fd == NULL || (size_t)received != sizeof(header) || descriptor == NULL ||
            descriptor->cmsg_level != SOL_SOCKET || descriptor->cmsg_type != SCM_RIGHTS ||
            descriptor->cmsg_len != CMSG_LEN(sizeof(int)) || CMSG_NXTHDR(&message, descriptor) != NULL) {
            return EPROTO;
        }
        memcpy(payload_fd, CMSG_DATA(descriptor), sizeof(*payload_fd));
    } else if (descriptor != NULL || packet->size != (size_t)received - sizeof(header)) {
        return EPROTO;
    }
    return (message.msg_flags & MSG_TRUNC) != 0 ? EMSGSIZE : 0;
}

int sandbox_packet_receive(int fd, sandbox_packet *packet, int flags)
{
    return receive_packet(fd, packet, flags, NULL);
}

int sandbox_request_receive(int fd, sandbox_packet *packet, size_t maximum, int payload_fd, void **payload)
{
    *payload = NULL;
    int descriptor;
    const int error = receive_packet(fd, packet, 0, &descriptor);
    if (error != 0 || packet->type != SANDBOX_PACKET_REQUEST_PAYLOAD) return error;
    if (descriptor != payload_fd || packet->size <= SULFUR_SANDBOX_PACKET_BYTES || packet->size > maximum ||
        packet->size > SULFUR_SANDBOX_REQUEST_BYTES) return EPROTO;
    unsigned char *data = malloc(packet->size);
    if (data == NULL) {
        close(descriptor);
        return ENOMEM;
    }
    for (size_t read = 0; read < packet->size;) {
        const ssize_t bytes = pread(descriptor, data + read, packet->size - read, (off_t)read);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes <= 0) {
            free(data);
            close(descriptor);
            return EIO;
        }
        read += (size_t)bytes;
    }
    close(descriptor);
    packet->type = SANDBOX_PACKET_REQUEST;
    *payload = data;
    return 0;
}

bool sandbox_packet_ends_phase(const sandbox_packet *packet, sulfur_sandbox_state state, uint32_t sequence)
{
    return (state == SULFUR_SANDBOX_STARTING && packet->type == SANDBOX_PACKET_READY &&
        packet->status == 0 && packet->sequence == 0 && packet->size == 0) ||
        (state == SULFUR_SANDBOX_PENDING && packet->type == SANDBOX_PACKET_REPLY &&
         packet->sequence == sequence && packet->status <= SULFUR_STATUS_COMPUTE_FAILED);
}
