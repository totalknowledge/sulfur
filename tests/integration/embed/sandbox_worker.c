#define _GNU_SOURCE

#include <sulfur/embed/sandbox.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifdef SULFUR_TEST_THREADS
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

static atomic_bool run_thread;

static void *compute(void *user)
{
    (void)user;
    const struct timespec interval = {.tv_nsec = 1000000};
    while (!atomic_load_explicit(&run_thread, memory_order_relaxed)) {
        nanosleep(&interval, NULL);
    }
    for (;;) {
        syscall(SYS_getpid);
    }
}

static int setup(const sulfur_execution_limits *limits, void *user)
{
    (void)limits;
    (void)user;
    pthread_t thread;
    return pthread_create(&thread, NULL, compute, NULL);
}
#endif

#ifdef SULFUR_TEST_DENY_LANDLOCK
#include <seccomp.h>
#endif

static sulfur_status handle(sulfur_sandbox_worker *worker, const void *request, size_t size, void *reply, size_t capacity,
    size_t *reply_size, void *user)
{
    (void)user;
    if (size == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char command = *(const char *)request;
    switch (command) {
    case 'r':
    case 'l': {
        const unsigned count = size == 2 ? ((const unsigned char *)request)[1] : 1;
        for (unsigned i = 0; i < count || command == 'l'; ++i) {
            size_t returned;
            (void)sulfur_sandbox_worker_call(worker, "c", 1, reply, capacity, &returned);
        }
        *reply_size = 1;
        *(char *)reply = 'r';
        return SULFUR_STATUS_SUCCESS;
    }
    case 'o':
        *reply_size = SULFUR_SANDBOX_PACKET_BYTES + 1;
        return SULFUR_STATUS_SUCCESS;
#ifdef SULFUR_TEST_THREADS
    case 'a': {
        /* Guard against seccomp TSYNC blocking glibc's rseq registration in newly spawned runtime threads. */
        if (syscall(SYS_rseq, NULL, 0, 0, 0) == -1 && errno == EPERM) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        atomic_store_explicit(&run_thread, true, memory_order_relaxed);
        const struct timespec interval = {.tv_sec = 1};
        for (;;) {
            nanosleep(&interval, NULL);
        }
    }
#endif
    case 'b':
        return sulfur_sandbox_worker_call(worker, request, size, reply, capacity, reply_size);
    case 't': {
        const sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = 17};
        sulfur_embed_value result = {0};
        sulfur_status status = sulfur_embed_sandbox_worker_call(worker, "test.double", &argument, 1, &result);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_embed_sandbox_encode(&result, reply, capacity, reply_size);
        }
        sulfur_embed_value_release(&result);
        return status;
    }
    case 'v': {
        bool filesystem = syscall(SYS_openat, AT_FDCWD, "/etc/passwd", O_RDONLY, 0) == -1 && errno == EPERM;
        bool writable = syscall(SYS_openat, AT_FDCWD, "/etc/passwd", O_WRONLY, 0) == -1 && errno == EPERM;
        bool device = syscall(SYS_openat, AT_FDCWD, "/dev/null", O_RDWR, 0) == -1 && errno == EPERM;
        char byte;
        bool inherited = syscall(SYS_read, 10, &byte, sizeof(byte)) == -1 && errno == EPERM;
        bool network = socket(AF_INET, SOCK_STREAM, 0) == -1 && errno == EPERM;
        bool process = syscall(SYS_fork) == -1 && errno == EPERM;
        bool executable = mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) ==
            MAP_FAILED && errno == EPERM;
        bool memory = mmap(NULL, 128U << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) ==
            MAP_FAILED && errno == ENOMEM;
        bool environment = getenv("SULFUR_SANDBOX_TEST_SECRET") == NULL;
        return filesystem && writable && device && inherited && network && process && executable && memory &&
            environment ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_PROGRAM;
    }
    case 'i':
        for (;;) {
            syscall(SYS_getpid);
        }
    case 'm': {
        struct iovec data = {.iov_base = &command, .iov_len = sizeof(command)};
        const struct msghdr message = {.msg_iov = &data, .msg_iovlen = 1};
        (void)sendmsg(3, &message, MSG_NOSIGNAL);
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    case 'x':
        _Exit(17);
    default:
        *reply_size = size;
        if (size <= capacity) {
            memcpy(reply, request, size);
        }
        return SULFUR_STATUS_SUCCESS;
    }
}

int main(int argc, char **argv)
{
#ifdef SULFUR_TEST_DENY_LANDLOCK
    scmp_filter_ctx filter = seccomp_init(SCMP_ACT_ALLOW);
    if (filter == NULL) return 1;
    int error = seccomp_rule_add(filter,SCMP_ACT_ERRNO(EPERM),SCMP_SYS(landlock_restrict_self),0);
    if (error == 0) error = seccomp_load(filter);
    seccomp_release(filter);
    if (error != 0) return 1;
#endif
#ifdef SULFUR_TEST_THREADS
    const int result = sulfur_sandbox_worker_run_with_runtime_threads(argc, argv, setup, NULL, handle, NULL);
    if (result == EXIT_SUCCESS) {
        nanosleep(&(const struct timespec){.tv_sec = 1}, NULL);
    }
    return result;
#else
    return sulfur_sandbox_worker_run(argc, argv, handle, NULL);
#endif
}
