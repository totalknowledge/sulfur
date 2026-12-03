#define _GNU_SOURCE

#include "transport.h"

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/landlock.h>
#include <limits.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct sulfur_sandbox {
    int socket, pidfd;
    pid_t pid;
    sulfur_sandbox_state state;
    sulfur_sandbox_diagnostic diagnostic;
    sulfur_sandbox_usage usage;
    sulfur_execution_policy *policy;
    size_t output_limit, remaining_events;
    uint64_t launched_ns;
    uint32_t sequence;
    sulfur_sandbox_handler_fn broker;
    void *broker_user;
    sulfur_event_loop *loop;
    sulfur_event_source source;
    sulfur_sandbox_ready_fn ready;
    void *ready_user;
    sandbox_packet packet;
};

sulfur_sandbox_capabilities sulfur_sandbox_discover(void)
{
    const long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    uint32_t action = SECCOMP_RET_ERRNO;
    const bool seccomp = syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action) == 0;
    const int pidfd = (int)syscall(SYS_pidfd_open, getpid(), 0);
    if (pidfd >= 0) {
        close(pidfd);
    }
    return (sulfur_sandbox_capabilities){.landlock_abi = abi > 0 ? (unsigned)abi : 0,
        .seccomp_filter = seccomp, .pidfd = pidfd >= 0};
}

static sulfur_status validate_policy(const sulfur_execution_policy *policy, sulfur_sandbox_diagnostic *diagnostic)
{
    if (sulfur_execution_policy_validate(policy) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (policy->mode != SULFUR_EXECUTION_SANDBOXED || policy->limits.memory_bytes == 0 ||
        policy->limits.cpu_time_ns == 0 || policy->limits.wall_time_ns == 0 || policy->limits.output_bytes == 0) {
        diagnostic->failure = SULFUR_SANDBOX_POLICY;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0; i < policy->grant_count; ++i) {
        const sulfur_execution_access access = policy->grants[i].access;
        if (access <= SULFUR_EXECUTION_THREAD && access != SULFUR_EXECUTION_MODULE) {
            diagnostic->failure = SULFUR_SANDBOX_POLICY;
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static int launch_worker(const char *path, const char *runtime_directory,
    const sulfur_execution_limits *limits, int worker_fd, pid_t *pid)
{
    posix_spawn_file_actions_t files;
    int error = posix_spawn_file_actions_init(&files);
    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_adddup2(&files, worker_fd, SANDBOX_WORKER_FD);
    for (int fd = 0; error == 0 && fd < SANDBOX_WORKER_FD; ++fd) {
        error = posix_spawn_file_actions_addopen(&files, fd, "/dev/null", O_RDWR, 0);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_addclosefrom_np(&files, SANDBOX_WORKER_FD + 1);
    }
    posix_spawnattr_t attr;
    const int attr_error = posix_spawnattr_init(&attr);
    if (error == 0) {
        error = attr_error;
    }
    if (error == 0) {
        sigset_t empty, defaults;
        sigemptyset(&empty);
        sigemptyset(&defaults);
        sigaddset(&defaults, SIGALRM);
        sigaddset(&defaults, SIGXCPU);
        error = posix_spawnattr_setsigmask(&attr, &empty);
        if (error == 0) {
            error = posix_spawnattr_setsigdefault(&attr, &defaults);
        }
        if (error == 0) {
            error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        }
    }
    if (error == 0) {
        char parent[32], memory[32], cpu[32], wall[32], output[32];
        snprintf(parent, sizeof(parent), "%jd", (intmax_t)getpid());
        snprintf(memory, sizeof(memory), "%zu", limits->memory_bytes);
        snprintf(cpu, sizeof(cpu), "%" PRIu64, limits->cpu_time_ns);
        snprintf(wall, sizeof(wall), "%" PRIu64, limits->wall_time_ns);
        snprintf(output, sizeof(output), "%zu", limits->output_bytes);
        char *argv[] = {(char *)path, parent, memory, cpu, wall, output, NULL};
        char search[sizeof("LD_LIBRARY_PATH=") + PATH_MAX];
        if (runtime_directory != NULL) {
            snprintf(search, sizeof(search), "LD_LIBRARY_PATH=%s", runtime_directory);
        }
        char *environment[] = {"LANG=C", runtime_directory != NULL ? search : NULL, NULL};
        error = posix_spawn(pid, path, &files, &attr, argv, environment);
    }
    if (attr_error == 0) {
        posix_spawnattr_destroy(&attr);
    }
    posix_spawn_file_actions_destroy(&files);
    return error;
}

static uint64_t duration_ns(struct timeval time)
{
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_usec * 1000U;
}

static uint64_t monotonic_ns(void)
{
    struct timespec time = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static void reap(sulfur_sandbox *sandbox, int options)
{
    if (sandbox->usage.reaped) {
        return;
    }
    int status = 0;
    struct rusage usage;
    pid_t result;
    do {
        result = wait4(sandbox->pid, &status, options, &usage);
    } while (result < 0 && errno == EINTR);
    if (result == 0) {
        return;
    }
    sandbox->usage.reaped = true;
    if (result < 0) {
        if (sandbox->diagnostic.failure == SULFUR_SANDBOX_OK) {
            sandbox->diagnostic.failure = SULFUR_SANDBOX_WORKER_EXIT;
            sandbox->diagnostic.system_error = errno;
        }
        return;
    }
    sandbox->usage.user_time_ns = duration_ns(usage.ru_utime);
    sandbox->usage.system_time_ns = duration_ns(usage.ru_stime);
    sandbox->usage.peak_memory_bytes = (size_t)usage.ru_maxrss * 1024U;
    sandbox->diagnostic.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
    sandbox->diagnostic.signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    if (sandbox->diagnostic.failure == SULFUR_SANDBOX_OK) {
        sandbox->diagnostic.failure = sandbox->diagnostic.signal == SIGALRM ? SULFUR_SANDBOX_WALL_TIMEOUT :
            sandbox->diagnostic.signal == SIGXCPU ? SULFUR_SANDBOX_CPU_TIMEOUT : SULFUR_SANDBOX_WORKER_EXIT;
        if (sandbox->diagnostic.signal == SIGKILL) {
            const sulfur_execution_limits *limits = &sandbox->policy->limits;
            if (sandbox->usage.user_time_ns + sandbox->usage.system_time_ns >= limits->cpu_time_ns) {
                sandbox->diagnostic.failure = SULFUR_SANDBOX_CPU_TIMEOUT;
            } else if (monotonic_ns() - sandbox->launched_ns >= limits->wall_time_ns) {
                sandbox->diagnostic.failure = SULFUR_SANDBOX_WALL_TIMEOUT;
            }
        }
    }
}

static void stop(sulfur_sandbox *sandbox, sulfur_sandbox_failure failure, int error)
{
    sandbox->diagnostic.failure = failure;
    sandbox->diagnostic.system_error = error;
    sandbox->state = SULFUR_SANDBOX_STOPPED;
    if (!sandbox->usage.reaped) {
        (void)syscall(SYS_pidfd_send_signal, sandbox->pidfd, SIGKILL, NULL, 0);
    }
    shutdown(sandbox->socket, SHUT_RDWR);
    reap(sandbox, WNOHANG);
}

sulfur_status sulfur_sandbox_create_with_runtime(const char *worker_path, const char *library_directory,
    const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    sulfur_sandbox_diagnostic local;
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_sandbox_diagnostic){0};
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (worker_path == NULL || worker_path[0] != '/') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char canonical[PATH_MAX];
    if (library_directory != NULL) {
        if (library_directory[0] != '/' || strpbrk(library_directory, ":;$") != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        struct stat info;
        if (realpath(library_directory, canonical) == NULL || stat(canonical, &info) != 0) {
            diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
            diagnostic->system_error = errno;
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (!S_ISDIR(info.st_mode) || strpbrk(canonical, ":;$") != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_status status = validate_policy(policy, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_sandbox_capabilities caps = sulfur_sandbox_discover();
    if (caps.landlock_abi < 3 || !caps.seccomp_filter || !caps.pidfd) {
        diagnostic->failure = caps.landlock_abi < 3 ? SULFUR_SANDBOX_LANDLOCK :
            !caps.seccomp_filter ? SULFUR_SANDBOX_SECCOMP : SULFUR_SANDBOX_LAUNCH;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_sandbox *sandbox = calloc(1, sizeof(*sandbox));
    if (sandbox == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status copied = sulfur_execution_policy_copy(policy, &sandbox->policy);
    if (copied != SULFUR_STATUS_SUCCESS) {
        free(sandbox);
        return copied;
    }
    int pair[2];
    int error = socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0 ? 0 : errno;
    if (error == 0) {
        const int worker_fd = fcntl(pair[1], F_DUPFD_CLOEXEC, SANDBOX_WORKER_FD + 1);
        sandbox->launched_ns = monotonic_ns();
        error = worker_fd < 0 ? errno : launch_worker(worker_path,
            library_directory != NULL ? canonical : NULL, &policy->limits, worker_fd, &sandbox->pid);
        if (worker_fd >= 0) {
            close(worker_fd);
        }
        close(pair[1]);
        if (error == 0) {
            sandbox->pidfd = (int)syscall(SYS_pidfd_open, sandbox->pid, 0);
            error = sandbox->pidfd < 0 ? errno : 0;
        }
        if (error != 0) {
            close(pair[0]);
        }
    }
    if (error != 0) {
        if (sandbox->pid > 0) {
            reap(sandbox, 0);
        }
        diagnostic->failure = SULFUR_SANDBOX_LAUNCH;
        diagnostic->system_error = error;
        sulfur_execution_policy_destroy(sandbox->policy);
        free(sandbox);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sandbox->socket = pair[0];
    sandbox->output_limit = policy->limits.output_bytes;
    sandbox->remaining_events = policy->limits.events;
    *out = sandbox;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_create(const char *worker_path, const sulfur_execution_policy *policy,
    sulfur_sandbox **out, sulfur_sandbox_diagnostic *diagnostic)
{
    return sulfur_sandbox_create_with_runtime(worker_path, NULL, policy, out, diagnostic);
}

int sulfur_sandbox_fd(const sulfur_sandbox *sandbox)
{
    return sandbox == NULL ? -1 : sandbox->socket;
}

static void broker_call(sulfur_sandbox *sandbox)
{
    if (sandbox->remaining_events == 0) {
        stop(sandbox, SULFUR_SANDBOX_EVENT_LIMIT, 0);
        return;
    }
    --sandbox->remaining_events;
    const sandbox_packet *request = &sandbox->packet;
    sandbox_packet reply = {.type = SANDBOX_PACKET_RETURN, .sequence = request->sequence,
        .status = SULFUR_STATUS_UNSUPPORTED};
    if (sandbox->broker != NULL) {
        reply.status = sandbox->broker(request->data, request->size, reply.data, sizeof(reply.data),
            &reply.size, sandbox->broker_user);
    }
    if (reply.status > SULFUR_STATUS_COMPUTE_FAILED || reply.size > sizeof(reply.data)) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
        return;
    }
    const int error = sandbox_packet_send(sandbox->socket, &reply, MSG_DONTWAIT);
    if (error != 0) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, error);
    }
}

sulfur_sandbox_state sulfur_sandbox_poll(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_SANDBOX_STOPPED;
    }
    if (sandbox->state == SULFUR_SANDBOX_STOPPED) {
        reap(sandbox, WNOHANG);
        return sandbox->state;
    }
    if (sandbox->state == SULFUR_SANDBOX_REPLY) {
        return sandbox->state;
    }
    sandbox_packet *packet = &sandbox->packet;
    const int error = sandbox_packet_receive(sandbox->socket, packet, MSG_DONTWAIT);
    if (error == EAGAIN || error == EPIPE || error == ECONNRESET) {
        reap(sandbox, WNOHANG);
        if (sandbox->usage.reaped) {
            sandbox->state = SULFUR_SANDBOX_STOPPED;
        }
    } else if (error != 0) {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, error);
    } else if (packet->type == SANDBOX_PACKET_FAILURE && packet->size == sizeof(uint32_t) &&
        packet->sequence == sandbox->sequence && packet->status > SULFUR_SANDBOX_OK &&
        packet->status <= SULFUR_SANDBOX_OUTPUT_LIMIT) {
        uint32_t detail;
        memcpy(&detail, packet->data, sizeof(detail));
        stop(sandbox, packet->status, (int)le32toh(detail));
    } else if (sandbox->state == SULFUR_SANDBOX_STARTING && packet->type == SANDBOX_PACKET_READY &&
        packet->status == 0 && packet->sequence == 0 && packet->size == 0) {
        sandbox->state = SULFUR_SANDBOX_IDLE;
    } else if (sandbox->state == SULFUR_SANDBOX_PENDING && packet->sequence == sandbox->sequence &&
        ((packet->type == SANDBOX_PACKET_REPLY && packet->status <= SULFUR_STATUS_COMPUTE_FAILED) ||
         (packet->type == SANDBOX_PACKET_CALL && packet->status == 0))) {
        if (packet->size > sandbox->output_limit - sandbox->usage.reply_bytes) {
            stop(sandbox, SULFUR_SANDBOX_OUTPUT_LIMIT, 0);
        } else {
            sandbox->usage.reply_bytes += packet->size;
            if (packet->type == SANDBOX_PACKET_CALL) {
                broker_call(sandbox);
            } else {
                sandbox->state = SULFUR_SANDBOX_REPLY;
            }
        }
    } else {
        stop(sandbox, SULFUR_SANDBOX_PROTOCOL, EPROTO);
    }
    return sandbox->state;
}

sulfur_status sulfur_sandbox_submit(sulfur_sandbox *sandbox, const void *request, size_t size)
{
    if (sandbox == NULL || (request == NULL && size != 0) || size > SULFUR_SANDBOX_PACKET_BYTES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (sandbox->sequence == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sandbox_packet *packet = &sandbox->packet;
    packet->type = SANDBOX_PACKET_REQUEST;
    packet->size = size;
    packet->sequence = sandbox->sequence + 1;
    packet->status = 0;
    if (size != 0) {
        memmove(packet->data, request, size);
    }
    const int error = sandbox_packet_send(sandbox->socket, packet, MSG_DONTWAIT);
    if (error != 0) {
        return error == EAGAIN ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_TRANSFER_FAILED;
    }
    sandbox->sequence = packet->sequence;
    sandbox->state = SULFUR_SANDBOX_PENDING;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_sandbox_reply *reply)
{
    if (sandbox == NULL || reply == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_REPLY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *reply = (sulfur_sandbox_reply){.status = sandbox->packet.status,
        .size = sandbox->packet.size, .data = sandbox->packet.data};
    sandbox->state = SULFUR_SANDBOX_IDLE;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_set_broker(sulfur_sandbox *sandbox, sulfur_sandbox_handler_fn broker, void *user)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->state != SULFUR_SANDBOX_STARTING && sandbox->state != SULFUR_SANDBOX_IDLE) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sandbox->broker = broker;
    sandbox->broker_user = user;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status socket_ready(void *user, uint32_t readiness)
{
    (void)readiness;
    sulfur_sandbox *sandbox = user;
    const sulfur_sandbox_state before = sandbox->state;
    const sulfur_sandbox_state after = sulfur_sandbox_poll(sandbox);
    if (after == SULFUR_SANDBOX_STOPPED) {
        sulfur_sandbox_ready_fn ready = sandbox->ready;
        void *ready_user = sandbox->ready_user;
        const sulfur_status status = sulfur_sandbox_detach(sandbox);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        ready(sandbox, after, ready_user);
    } else if (after != before) {
        sandbox->ready(sandbox, after, sandbox->ready_user);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sandbox_attach(sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_ready_fn ready, void *user)
{
    if (sandbox == NULL || ready == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop != NULL || sandbox->state == SULFUR_SANDBOX_REPLY || sandbox->state == SULFUR_SANDBOX_STOPPED) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_status status = sulfur_event_loop_add_source(loop, sandbox->socket, SULFUR_EVENT_READABLE,
        NULL, socket_ready, NULL, sandbox, &sandbox->source);
    if (status == SULFUR_STATUS_SUCCESS) {
        sandbox->loop = loop;
        sandbox->ready = ready;
        sandbox->ready_user = user;
    }
    return status;
}

sulfur_status sulfur_sandbox_detach(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sandbox->loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_event_loop_remove_source(sandbox->loop, sandbox->source);
    if (status == SULFUR_STATUS_SUCCESS) {
        sandbox->loop = NULL;
        sandbox->ready = NULL;
        sandbox->ready_user = NULL;
    }
    return status;
}

void sulfur_sandbox_cancel(sulfur_sandbox *sandbox)
{
    if (sandbox != NULL && sandbox->state != SULFUR_SANDBOX_STOPPED) {
        stop(sandbox, SULFUR_SANDBOX_CANCELLED, 0);
    }
}

sulfur_sandbox_diagnostic sulfur_sandbox_last_diagnostic(const sulfur_sandbox *sandbox)
{
    return sandbox != NULL ? sandbox->diagnostic : (sulfur_sandbox_diagnostic){0};
}

sulfur_sandbox_usage sulfur_sandbox_get_usage(const sulfur_sandbox *sandbox)
{
    return sandbox != NULL ? sandbox->usage : (sulfur_sandbox_usage){0};
}

bool sulfur_sandbox_allows(const sulfur_sandbox *sandbox, sulfur_execution_access access,
    const char *name, uint64_t identity)
{
    return sandbox != NULL && sulfur_execution_policy_allows(sandbox->policy, access, name, identity);
}

void sulfur_sandbox_destroy(sulfur_sandbox *sandbox)
{
    if (sandbox == NULL || sulfur_sandbox_detach(sandbox) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    sulfur_sandbox_cancel(sandbox);
    reap(sandbox, 0);
    close(sandbox->pidfd);
    close(sandbox->socket);
    sulfur_execution_policy_destroy(sandbox->policy);
    free(sandbox);
}
