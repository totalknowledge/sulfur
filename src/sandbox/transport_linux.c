#define _DEFAULT_SOURCE

#include "transport.h"

#include <endian.h>
#include <errno.h>
#include <sys/socket.h>

#define SANDBOX_PROTOCOL_VERSION UINT32_C(1)

int sandbox_packet_send(int fd, const sandbox_packet *packet, int flags)
{
    if (packet->size > sizeof(packet->data)) {
        return EMSGSIZE;
    }
    uint32_t header[] = {htole32(SANDBOX_PROTOCOL_VERSION), htole32(packet->type),
        htole32(packet->sequence), htole32(packet->status), htole32((uint32_t)packet->size)};
    struct iovec vectors[] = {{.iov_base = header, .iov_len = sizeof(header)},
        {.iov_base = (void *)packet->data, .iov_len = packet->size}};
    const struct msghdr message = {.msg_iov = vectors, .msg_iovlen = 2};
    ssize_t sent;
    do {
        sent = sendmsg(fd, &message, flags | MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    return sent < 0 ? errno : (size_t)sent != sizeof(header) + packet->size ? EPROTO : 0;
}

int sandbox_packet_receive(int fd, sandbox_packet *packet, int flags)
{
    uint32_t header[5];
    struct iovec vectors[] = {{.iov_base = header, .iov_len = sizeof(header)},
        {.iov_base = packet->data, .iov_len = sizeof(packet->data)}};
    struct msghdr message = {.msg_iov = vectors, .msg_iovlen = 2};
    ssize_t received;
    do {
        received = recvmsg(fd, &message, flags | MSG_CMSG_CLOEXEC | MSG_TRUNC);
    } while (received < 0 && errno == EINTR);
    if (received <= 0) {
        return received < 0 ? errno : EPIPE;
    }
    if ((message.msg_flags & MSG_CTRUNC) != 0 || (size_t)received < sizeof(header) ||
        le32toh(header[0]) != SANDBOX_PROTOCOL_VERSION || le32toh(header[4]) != (size_t)received - sizeof(header)) {
        return EPROTO;
    }
    packet->type = le32toh(header[1]);
    packet->sequence = le32toh(header[2]);
    packet->status = le32toh(header[3]);
    packet->size = le32toh(header[4]);
    return (message.msg_flags & MSG_TRUNC) != 0 ? EMSGSIZE : 0;
}

bool sandbox_packet_ends_phase(const sandbox_packet *packet, sulfur_sandbox_state state, uint32_t sequence)
{
    return (state == SULFUR_SANDBOX_STARTING && packet->type == SANDBOX_PACKET_READY &&
        packet->status == 0 && packet->sequence == 0 && packet->size == 0) ||
        (state == SULFUR_SANDBOX_PENDING && packet->type == SANDBOX_PACKET_REPLY &&
         packet->sequence == sequence && packet->status <= SULFUR_STATUS_COMPUTE_FAILED);
}
