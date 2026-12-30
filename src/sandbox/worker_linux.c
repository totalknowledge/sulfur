#define _GNU_SOURCE

#include "transport.h"

#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/capability.h>
#include <linux/landlock.h>
#include <seccomp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/personality.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

struct sulfur_sandbox_worker {
    uint64_t output;
    sulfur_embed_value_limits values;
    size_t payload_capacity, large_size;
    void *large;
    int reply_fd, payload_fd;
    uint32_t sequence;
    bool persistent;
};

static bool parse_number(const char *text, uint64_t *value)
{
    if (*text < '0' || *text > '9') {
        return false;
    }
    char *end;
    errno = 0;
    const uintmax_t parsed = strtoumax(text, &end, 10);
    if (errno != 0 || *end != '\0' || parsed > UINT64_MAX) {
        return false;
    }
    *value = (uint64_t)parsed;
    return true;
}

static int privileges(pid_t parent)
{
    if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0L, 0L, 0L) != 0) {
        return errno;
    }
    if (getppid() != parent || getuid() == 0 || geteuid() != getuid() || getegid() != getgid()) {
        return EPERM;
    }
    const int attributes = personality(0xffffffffUL);
    if (attributes < 0) {
        return errno;
    }
    if ((attributes & READ_IMPLIES_EXEC) != 0) {
        return EPERM;
    }
    struct __user_cap_header_struct header = {.version = _LINUX_CAPABILITY_VERSION_3};
    struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3] = {0};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1L, 0L, 0L, 0L) != 0 ||
        prctl(PR_SET_DUMPABLE, 0L, 0L, 0L, 0L) != 0 ||
        prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0L, 0L, 0L) != 0 ||
        syscall(SYS_capset, &header, data) != 0) {
        return errno;
    }
    return 0;
}

static int close_descriptors(unsigned first, unsigned last, int retained)
{
    if (retained < 0 || (unsigned)retained < first || (unsigned)retained > last) {
        return syscall(SYS_close_range, first, last, 0U) == 0 ? 0 : errno;
    }
    const unsigned fd = (unsigned)retained;
    if ((first < fd && syscall(SYS_close_range, first, fd - 1U, 0U) != 0) ||
        (fd < last && syscall(SYS_close_range, fd + 1U, last, 0U) != 0)) {
        return errno;
    }
    return 0;
}

static int descriptors(int retained)
{
    if (retained >= 0) {
        struct stat info;
        const int flags = fcntl(retained, F_GETFL);
        if (retained == SANDBOX_WORKER_FD || flags < 0 || (flags & (O_ACCMODE | O_PATH)) != O_RDONLY ||
            fstat(retained, &info) != 0 || !S_ISREG(info.st_mode)) {
            return EACCES;
        }
    }
    const int error = close_descriptors(0U, SANDBOX_WORKER_FD - 1U, retained);
    return error != 0 ? error : close_descriptors(SANDBOX_WORKER_FD + 1U, UINT_MAX, retained);
}

static int verify_thread_count(void)
{
    DIR *tasks = opendir("/proc/self/task");
    if (tasks == NULL) {
        return errno;
    }
    size_t count = 0;
    errno = 0;
    for (struct dirent *entry = readdir(tasks); entry != NULL; entry = readdir(tasks)) {
        count += entry->d_name[0] != '.';
    }
    const int error = errno;
    closedir(tasks);
    return error != 0 ? error : count == 1 ? 0 : EBUSY;
}

static int budget_timer(clockid_t clock, int signal, uint64_t ns)
{
    struct sigevent event = {.sigev_notify = SIGEV_SIGNAL, .sigev_signo = signal};
    const struct itimerspec duration = {.it_value = {.tv_sec = (time_t)(ns / 1000000000U),
        .tv_nsec = (long)(ns % 1000000000U)}};
    timer_t timer;
    if (timer_create(clock, &event, &timer) != 0 ||
        timer_settime(timer, 0, &duration, NULL) != 0) {
        return errno;
    }
    return 0;
}

static int limits(rlim_t memory, uint64_t cpu, uint64_t wall, rlim_t file, bool runtime_threads, bool persistent)
{
    const rlim_t seconds = cpu == 0 ? RLIM_INFINITY : (rlim_t)(cpu / 1000000000U + 1U);
    const struct rlimit cpu_limit = {seconds, seconds};
    const struct rlimit memory_limit = {memory, memory};
    const struct rlimit disabled = {0, 0};
    /* Runtime setup may not write files. After Landlock denies every file write and seccomp allows pwrite only on
     * the reply memfd, the soft limit is raised to that memfd's sealed size. */
    const struct rlimit file_limit = {0, file};
    if (setrlimit(RLIMIT_CORE, &disabled) != 0 || setrlimit(RLIMIT_AS, &memory_limit) != 0 ||
        (cpu != 0 && setrlimit(RLIMIT_CPU, &cpu_limit) != 0) || setrlimit(RLIMIT_FSIZE, &file_limit) != 0) {
        return errno;
    }
    if (persistent) {
        return 0;
    }
    const int result = budget_timer(CLOCK_MONOTONIC, runtime_threads ? SIGKILL : SIGALRM, wall);
    return result != 0 ? result : budget_timer(CLOCK_PROCESS_CPUTIME_ID, runtime_threads ? SIGKILL : SIGXCPU, cpu);
}

static int landlock(bool runtime_threads)
{
    const long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 3) {
        return abi < 0 ? errno : ENOTSUP;
    }
    unsigned flags = 0;
    if (runtime_threads) {
#ifdef LANDLOCK_RESTRICT_SELF_TSYNC
        if (abi < 8) {
            return ENOTSUP;
        }
        flags = LANDLOCK_RESTRICT_SELF_TSYNC;
#else
        return ENOTSUP;
#endif
    }
    struct landlock_ruleset_attr rules = {.handled_access_fs = (LANDLOCK_ACCESS_FS_TRUNCATE << 1U) - 1U};
    if (abi >= 5) {
        rules.handled_access_fs |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
    }
    if (abi >= 4) {
        rules.handled_access_net = LANDLOCK_ACCESS_NET_BIND_TCP | LANDLOCK_ACCESS_NET_CONNECT_TCP;
    }
    const int fd = (int)syscall(SYS_landlock_create_ruleset, &rules, sizeof(rules), 0);
    if (fd < 0) {
        return errno;
    }
    const int error = syscall(SYS_landlock_restrict_self, fd, flags) == 0 ? 0 : errno;
    close(fd);
    return error;
}

static int syscall_filter(bool runtime_threads, int read_fd, int payload_fd, int reply_fd)
{
    scmp_filter_ctx filter = seccomp_init(SCMP_ACT_ERRNO(EPERM));
    if (filter == NULL) {
        return ENOMEM;
    }
    int error = seccomp_attr_set(filter, SCMP_FLTATR_CTL_TSYNC, 1);
    const int syscalls[] = {SCMP_SYS(brk), SCMP_SYS(munmap), SCMP_SYS(mremap), SCMP_SYS(madvise),
        SCMP_SYS(futex), SCMP_SYS(clock_gettime), SCMP_SYS(clock_getres), SCMP_SYS(gettimeofday),
        SCMP_SYS(getrandom), SCMP_SYS(getpid), SCMP_SYS(gettid), SCMP_SYS(sched_yield),
        SCMP_SYS(exit), SCMP_SYS(exit_group)};
    for (size_t i = 0; error == 0 && i < sizeof(syscalls) / sizeof(syscalls[0]); ++i) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, syscalls[i], 0);
    }
    if (runtime_threads) {
        const int runtime_syscalls[] = {SCMP_SYS(rt_sigreturn), SCMP_SYS(rt_sigprocmask), SCMP_SYS(clock_nanosleep),
            SCMP_SYS(nanosleep), SCMP_SYS(getcpu), SCMP_SYS(restart_syscall), SCMP_SYS(rseq)};
        for (size_t i = 0; error == 0 && i < sizeof(runtime_syscalls) / sizeof(runtime_syscalls[0]); ++i) {
            error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, runtime_syscalls[i], 0);
        }
        if (error == 0) {
            error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(tgkill), 1,
                SCMP_A0(SCMP_CMP_EQ, (uint64_t)getpid(), 0));
        }
    }
    if (error == 0 && read_fd >= 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(pread64), 1,
            SCMP_A0(SCMP_CMP_EQ, (uint64_t)read_fd, 0));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(pread64), 1,
            SCMP_A0(SCMP_CMP_EQ, (uint64_t)payload_fd, 0));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(close), 1,
            SCMP_A0(SCMP_CMP_EQ, (uint64_t)payload_fd, 0));
    }
    if (error == 0 && reply_fd >= 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(pwrite64), 1,
            SCMP_A0(SCMP_CMP_EQ, (uint64_t)reply_fd, 0));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(sendmsg), 1,
            SCMP_A0(SCMP_CMP_EQ, SANDBOX_WORKER_FD, 0));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(recvmsg), 1,
            SCMP_A0(SCMP_CMP_EQ, SANDBOX_WORKER_FD, 0));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(mmap), 2,
            SCMP_A2(SCMP_CMP_MASKED_EQ, PROT_EXEC, 0),
            SCMP_A3(SCMP_CMP_MASKED_EQ, MAP_TYPE | MAP_ANONYMOUS, MAP_PRIVATE | MAP_ANONYMOUS));
    }
    if (error == 0) {
        error = seccomp_rule_add(filter, SCMP_ACT_ALLOW, SCMP_SYS(mprotect), 1,
            SCMP_A2(SCMP_CMP_MASKED_EQ, PROT_EXEC, 0));
    }
    if (error == 0) {
        error = seccomp_load(filter);
    }
    seccomp_release(filter);
    return -error;
}

static int fail(sandbox_packet *packet, sulfur_sandbox_failure failure, int error)
{
    const uint32_t detail = htole32((uint32_t)error);
    memcpy(packet->data, &detail, sizeof(detail));
    packet->type = SANDBOX_PACKET_FAILURE;
    packet->status = failure;
    packet->size = sizeof(detail);
    (void)sandbox_packet_send(SANDBOX_WORKER_FD, packet, 0);
    return EXIT_FAILURE;
}

static int output_failed(sandbox_packet *packet, size_t size)
{
    const uint64_t attempted = htole64(size);
    memcpy(packet->data, &attempted, sizeof(attempted));
    packet->type = SANDBOX_PACKET_FAILURE;
    packet->status = SULFUR_SANDBOX_OUTPUT_LIMIT;
    packet->size = sizeof(attempted);
    (void)sandbox_packet_send(SANDBOX_WORKER_FD, packet, 0);
    return EXIT_FAILURE;
}

static bool write_payload(int fd, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t done = 0; done < size;) {
        const ssize_t written = pwrite(fd, bytes + done, size - done, (off_t)done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        done += (size_t)written;
    }
    return true;
}

sulfur_status sandbox_worker_call_payload(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void **reply, size_t *reply_size)
{
    if (worker == NULL || reply == NULL || reply_size == NULL || (request == NULL && request_size != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reply = NULL;
    *reply_size = 0;
    const bool external = request_size > SULFUR_SANDBOX_PACKET_BYTES;
    if (external && (worker->reply_fd < 0 || request_size > worker->payload_capacity)) {
        if (worker->persistent) {
            sandbox_packet packet = {.sequence = worker->sequence};
            _Exit(output_failed(&packet, request_size));
        }
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (!worker->persistent && request_size > worker->output) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sandbox_packet packet = {.type = external ? SANDBOX_PACKET_CALL_PAYLOAD : SANDBOX_PACKET_CALL,
        .sequence = worker->sequence, .size = request_size};
    if (external ? !write_payload(worker->reply_fd, request, request_size) : false) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (!external && request_size != 0) {
        memcpy(packet.data, request, request_size);
    }
    if (sandbox_packet_send(SANDBOX_WORKER_FD, &packet, 0) != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (!worker->persistent) {
        worker->output -= request_size;
    }
    void *payload;
    if (sandbox_request_receive(SANDBOX_WORKER_FD, &packet, worker->payload_capacity, worker->payload_fd,
        &payload) != 0 || packet.type != SANDBOX_PACKET_RETURN || packet.sequence != worker->sequence ||
        packet.status > SULFUR_STATUS_COMPUTE_FAILED) {
        free(payload);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (worker->persistent) {
        if (request_size > worker->output || packet.size > worker->output - request_size) {
            free(payload);
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        worker->output -= request_size + packet.size;
    }
    if (payload == NULL) {
        payload = malloc(packet.size != 0 ? packet.size : 1);
        if (payload == NULL) {
            return packet.status != SULFUR_STATUS_SUCCESS ? packet.status : SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (packet.size != 0) {
            memcpy(payload, packet.data, packet.size);
        }
    }
    *reply = payload;
    *reply_size = packet.size;
    return packet.status;
}

sulfur_status sulfur_sandbox_worker_call(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void *reply, size_t reply_capacity, size_t *reply_size)
{
    if (worker == NULL || reply_size == NULL || (request == NULL && request_size != 0) ||
        (reply == NULL && reply_capacity != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reply_size = 0;
    void *payload;
    size_t size;
    sulfur_status status = sandbox_worker_call_payload(worker, request, request_size, &payload, &size);
    if (payload != NULL && size > reply_capacity) {
        if (status == SULFUR_STATUS_SUCCESS) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    } else if (payload != NULL) {
        if (size != 0) {
            memcpy(reply, payload, size);
        }
        *reply_size = size;
    }
    free(payload);
    return status;
}

void *sandbox_worker_reply(sulfur_sandbox_worker *worker, size_t size)
{
    free(worker->large);
    worker->large = NULL;
    worker->large_size = 0;
    if (worker->reply_fd < 0 || size <= SULFUR_SANDBOX_PACKET_BYTES || size > worker->payload_capacity ||
        size > worker->output) {
        return NULL;
    }
    worker->large = malloc(size);
    worker->large_size = worker->large != NULL ? size : 0;
    return worker->large;
}

void sandbox_worker_value_limits(const sulfur_sandbox_worker *worker, sulfur_embed_value_limits *limits)
{
    *limits = worker->values;
}

static int run_worker(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_runtime_fd_function runtime_fd, sulfur_sandbox_worker_function handle, void *user, bool runtime_threads)
{
    uint64_t parent, memory, cpu, wall, output, values[4];
    const bool persistent = argc == 11 && strcmp(argv[10], "persistent") == 0;
    if ((!persistent && argc != 10) || handle == NULL || !parse_number(argv[1], &parent) ||
        parent == 0 || parent > INT_MAX || !parse_number(argv[2], &memory) || memory == 0 ||
        memory >= RLIM_INFINITY || !parse_number(argv[3], &cpu) || !parse_number(argv[4], &wall) ||
        (!persistent && (cpu == 0 || wall == 0)) || !parse_number(argv[5], &output) ||
        output == 0 || output > SIZE_MAX) {
        return EXIT_FAILURE;
    }
    for (size_t i = 0; i < 4; ++i) {
        if (!parse_number(argv[6 + i], &values[i]) || values[i] > SIZE_MAX) {
            return EXIT_FAILURE;
        }
    }
    const sulfur_embed_value_limits value_limits = {(size_t)values[0], (size_t)values[1], (size_t)values[2],
        (size_t)values[3]};
    const size_t request_limit = value_limits.max_encoded_bytes < (size_t)memory / 2 ?
        value_limits.max_encoded_bytes : (size_t)memory / 2;
    const size_t payload_capacity = sandbox_payload_capacity((size_t)memory, output, &value_limits);
    const bool large_replies = payload_capacity > SULFUR_SANDBOX_PACKET_BYTES;
    sandbox_packet reply = {0};
    int error = descriptors(-1);
    if (error != 0) {
        return fail(&reply, SULFUR_SANDBOX_DESCRIPTORS, error);
    }
    error = privileges((pid_t)parent);
    if (error != 0) {
        return fail(&reply, SULFUR_SANDBOX_PRIVILEGES, error);
    }
    if (runtime_threads && syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION) < 8) {
        return fail(&reply, SULFUR_SANDBOX_LANDLOCK, ENOTSUP);
    }
    error = limits((rlim_t)memory, cpu, wall, large_replies ? (rlim_t)payload_capacity : 0, runtime_threads,
        persistent);
    if (error != 0) {
        return fail(&reply, SULFUR_SANDBOX_LIMITS, error);
    }
    int retained = -1;
    if (setup != NULL) {
        const sulfur_execution_limits applied = {.memory_bytes = (size_t)memory,
            .cpu_time_ns = cpu, .wall_time_ns = wall, .output_bytes = (size_t)output, .values = value_limits};
        error = setup(&applied, user);
        if (error == 0 && !runtime_threads) {
            error = verify_thread_count();
        }
        if (error != 0) {
            return fail(&reply, SULFUR_SANDBOX_LAUNCH, error);
        }
        if (runtime_fd != NULL) {
            retained = runtime_fd(user);
            if (retained < 0) {
                return fail(&reply, SULFUR_SANDBOX_DESCRIPTORS, ENOENT);
            }
        }
        error = descriptors(retained);
        if (error != 0) {
            return fail(&reply, SULFUR_SANDBOX_DESCRIPTORS, error);
        }
    }
    int reply_fd = -1;
    if (large_replies) {
        error = sandbox_reply_buffer_receive(SANDBOX_WORKER_FD, payload_capacity, &reply_fd);
        if (error != 0) {
            return fail(&reply, SULFUR_SANDBOX_DESCRIPTORS, error);
        }
    }
    error = landlock(runtime_threads);
    if (error != 0) {
        return fail(&reply, SULFUR_SANDBOX_LANDLOCK, error);
    }
    const struct rlimit file_limit = {SANDBOX_WORKER_FD + 1, SANDBOX_WORKER_FD + 1};
    const struct rlimit reply_limit = {large_replies ? (rlim_t)payload_capacity : 0,
        large_replies ? (rlim_t)payload_capacity : 0};
    if (setrlimit(RLIMIT_NOFILE, &file_limit) != 0 || setrlimit(RLIMIT_FSIZE, &reply_limit) != 0) {
        return fail(&reply, SULFUR_SANDBOX_LIMITS, errno);
    }
    int payload_fd = 0;
    while (payload_fd == retained || payload_fd == reply_fd) {
        ++payload_fd;
    }
    error = syscall_filter(runtime_threads, retained, payload_fd, reply_fd);
    if (error != 0) {
        return fail(&reply, SULFUR_SANDBOX_SECCOMP, error);
    }
    reply.type = SANDBOX_PACKET_READY;
    if (sandbox_packet_send(SANDBOX_WORKER_FD, &reply, 0) != 0) {
        return EXIT_FAILURE;
    }
    sandbox_packet request;
    sulfur_sandbox_worker worker = {.output = output, .values = value_limits, .payload_capacity = payload_capacity,
        .reply_fd = reply_fd, .payload_fd = payload_fd, .persistent = persistent};
    while (persistent || reply.sequence < UINT32_MAX) {
        void *payload;
        error = sandbox_request_receive(SANDBOX_WORKER_FD, &request, request_limit, payload_fd, &payload);
        if (error == EPIPE) {
            return EXIT_SUCCESS;
        }
        if (error != 0 || request.type != SANDBOX_PACKET_REQUEST || request.status != 0 ||
            request.sequence != reply.sequence + 1U) {
            free(payload);
            return fail(&reply, SULFUR_SANDBOX_PROTOCOL, EPROTO);
        }
        reply.sequence = request.sequence;
        reply.type = SANDBOX_PACKET_REPLY;
        reply.size = 0;
        worker.sequence = reply.sequence;
        if (persistent) {
            worker.output = output;
        }
        const size_t capacity = !persistent && worker.output < sizeof(reply.data) ?
            (size_t)worker.output : sizeof(reply.data);
        reply.status = handle(&worker, payload != NULL ? payload : request.data, request.size,
            reply.data, capacity, &reply.size, user);
        free(payload);
        const bool external = worker.large != NULL && reply.size == worker.large_size;
        if (external) {
            const bool written = write_payload(reply_fd, worker.large, reply.size);
            free(worker.large);
            worker.large = NULL;
            if (!written) {
                return fail(&reply, SULFUR_SANDBOX_PROTOCOL, EIO);
            }
            reply.type = SANDBOX_PACKET_REPLY_PAYLOAD;
        } else {
            free(worker.large);
            worker.large = NULL;
        }
        if ((!external && reply.size > capacity) || reply.size > worker.output) {
            if (persistent) {
                return output_failed(&reply, reply.size);
            }
            return fail(&reply, SULFUR_SANDBOX_OUTPUT_LIMIT, EMSGSIZE);
        }
        worker.output -= reply.size;
        if (sandbox_packet_send(SANDBOX_WORKER_FD, &reply, 0) != 0) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

int sulfur_sandbox_worker_run(int argc, char **argv, sulfur_sandbox_worker_function handle, void *user)
{
    return run_worker(argc, argv, NULL, NULL, handle, user, false);
}

int sulfur_sandbox_worker_run_with_setup(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_worker_function handle, void *user)
{
    return run_worker(argc, argv, setup, NULL, handle, user, false);
}

int sulfur_sandbox_worker_run_with_runtime_threads(int argc, char **argv, sulfur_sandbox_setup_function setup,
    sulfur_sandbox_runtime_fd_function runtime_fd, sulfur_sandbox_worker_function handle, void *user)
{
    return run_worker(argc, argv, setup, runtime_fd, handle, user, true);
}
