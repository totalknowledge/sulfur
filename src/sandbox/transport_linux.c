#define _GNU_SOURCE

#include "transport.h"

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define SANDBOX_PROTOCOL_VERSION UINT32_C(1)

static bool attaches_descriptor(uint32_t type)
{
    return type == SANDBOX_PACKET_REQUEST_PAYLOAD || type == SANDBOX_PACKET_REPLY_BUFFER ||
        type == SANDBOX_PACKET_RETURN_PAYLOAD;
}

/* Packets whose size counts payload bytes held outside the packet, in a memfd. */
static bool external_payload(uint32_t type)
{
    return attaches_descriptor(type) || type == SANDBOX_PACKET_REPLY_PAYLOAD || type == SANDBOX_PACKET_CALL_PAYLOAD;
}

int sandbox_packet_send(int fd, const sandbox_packet *packet, int flags)
{
    const bool external = external_payload(packet->type);
    if ((!external && packet->size > sizeof(packet->data)) || packet->size > UINT32_MAX) {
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
    if (attaches_descriptor(packet->type)) {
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
    /* A peer that exits with unread packets resets the socket once, ahead of the packets it already sent. */
    ssize_t received;
    do {
        received = recvmsg(fd, &message, flags | MSG_CMSG_CLOEXEC | MSG_TRUNC);
    } while (received < 0 && (errno == EINTR || errno == ECONNRESET));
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
    if (payload_fd != NULL && descriptor != NULL && descriptor->cmsg_level == SOL_SOCKET && descriptor->cmsg_type == SCM_RIGHTS &&
        descriptor->cmsg_len == CMSG_LEN(sizeof(int)) && CMSG_NXTHDR(&message, descriptor) == NULL) {
        int received_fd;
        memcpy(&received_fd, CMSG_DATA(descriptor), sizeof(received_fd));
        if (!attaches_descriptor(packet->type) || (size_t)received != sizeof(header)) {
            close(received_fd);
            return EPROTO;
        }
        *payload_fd = received_fd;
    } else if (attaches_descriptor(packet->type)) {
        return EPROTO;
    } else if (descriptor != NULL || (external_payload(packet->type) ? (size_t)received != sizeof(header) :
        packet->size != (size_t)received - sizeof(header))) {
        return EPROTO;
    }
    return (message.msg_flags & MSG_TRUNC) != 0 ? EMSGSIZE : 0;
}

int sandbox_packet_receive(int fd, sandbox_packet *packet, int flags)
{
    return receive_packet(fd, packet, flags, NULL);
}

int sandbox_reply_buffer_receive(int fd, size_t capacity, int *buffer)
{
    sandbox_packet packet;
    *buffer = -1;
    const int error = receive_packet(fd, &packet, 0, buffer);
    if (error != 0 || packet.type != SANDBOX_PACKET_REPLY_BUFFER || packet.size != capacity) {
        if (*buffer >= 0) close(*buffer);
        *buffer = -1;
        return error != 0 ? error : EPROTO;
    }
    struct stat info;
    const int seals = fcntl(*buffer, F_GET_SEALS);
    const int required = F_SEAL_SEAL | F_SEAL_GROW | F_SEAL_SHRINK;
    if (fstat(*buffer, &info) != 0 || !S_ISREG(info.st_mode) || (uint64_t)info.st_size != capacity || seals < 0 ||
        (seals & required) != required || (seals & F_SEAL_WRITE) != 0) {
        close(*buffer);
        *buffer = -1;
        return EPROTO;
    }
    return 0;
}

int sandbox_payload_read(int fd, size_t size, void **data)
{
    *data = NULL;
    unsigned char *bytes = malloc(size != 0 ? size : 1);
    if (bytes == NULL) {
        return ENOMEM;
    }
    for (size_t read = 0; read < size;) {
        const ssize_t count = pread(fd, bytes + read, size - read, (off_t)read);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            free(bytes);
            return EIO;
        }
        read += (size_t)count;
    }
    *data = bytes;
    return 0;
}

int sandbox_payload_stage(const void *data, size_t size)
{
    const int fd = memfd_create("sulfur-sandbox-payload", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    const unsigned char *bytes = data;
    for (size_t done = 0; done < size;) {
        const ssize_t written = write(fd, bytes + done, size - done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            close(fd);
            return -1;
        }
        done += (size_t)written;
    }
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL | F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

size_t sandbox_payload_capacity(size_t memory, uint64_t output, const sulfur_embed_value_limits *values)
{
    size_t capacity = values->max_encoded_bytes < memory / 2 ? values->max_encoded_bytes : memory / 2;
    if (output < capacity) capacity = (size_t)output;
    return capacity < UINT32_MAX ? capacity : UINT32_MAX;
}

/* Receives a request or broker result. One that arrives as an attached memfd is copied into an exact allocation,
 * returned in payload, and reported with its inline packet type. */
int sandbox_request_receive(int fd, sandbox_packet *packet, size_t maximum, int payload_fd, void **payload)
{
    *payload = NULL;
    int descriptor;
    const int error = receive_packet(fd, packet, 0, &descriptor);
    const bool attached = packet->type == SANDBOX_PACKET_REQUEST_PAYLOAD || packet->type == SANDBOX_PACKET_RETURN_PAYLOAD;
    if (error != 0 || !attached) {
        if (error == 0 && descriptor >= 0) close(descriptor);
        return error != 0 ? error : packet->type == SANDBOX_PACKET_REPLY_BUFFER ? EPROTO : 0;
    }
    if (descriptor != payload_fd || packet->size <= SULFUR_SANDBOX_PACKET_BYTES || packet->size > maximum) {
        if (descriptor >= 0) close(descriptor);
        return EPROTO;
    }
    const int read = sandbox_payload_read(descriptor, packet->size, payload);
    close(descriptor);
    if (read != 0) return read;
    packet->type = packet->type == SANDBOX_PACKET_REQUEST_PAYLOAD ? SANDBOX_PACKET_REQUEST : SANDBOX_PACKET_RETURN;
    return 0;
}

bool sandbox_packet_ends_phase(const sandbox_packet *packet, sulfur_sandbox_state state, uint32_t sequence)
{
    return (state == SULFUR_SANDBOX_STARTING && packet->type == SANDBOX_PACKET_READY &&
        packet->status == 0 && packet->sequence == 0 && packet->size == 0) ||
        (state == SULFUR_SANDBOX_PENDING &&
         (packet->type == SANDBOX_PACKET_REPLY || packet->type == SANDBOX_PACKET_REPLY_PAYLOAD) &&
         packet->sequence == sequence && packet->status <= SULFUR_STATUS_COMPUTE_FAILED);
}
