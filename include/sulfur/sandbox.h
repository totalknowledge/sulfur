#ifndef SULFUR_SANDBOX_H
#define SULFUR_SANDBOX_H

#include <sulfur/execution_policy.h>
#include <sulfur/event.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_SANDBOX_PACKET_BYTES 65536U

typedef struct sulfur_sandbox sulfur_sandbox;
typedef struct sulfur_sandbox_worker sulfur_sandbox_worker;

typedef enum sulfur_sandbox_state {
    SULFUR_SANDBOX_STARTING,
    SULFUR_SANDBOX_IDLE,
    SULFUR_SANDBOX_PENDING,
    SULFUR_SANDBOX_REPLY,
    SULFUR_SANDBOX_STOPPED,
} sulfur_sandbox_state;

typedef enum sulfur_sandbox_failure {
    SULFUR_SANDBOX_OK,
    SULFUR_SANDBOX_POLICY,
    SULFUR_SANDBOX_LAUNCH,
    SULFUR_SANDBOX_DESCRIPTORS,
    SULFUR_SANDBOX_PRIVILEGES,
    SULFUR_SANDBOX_LIMITS,
    SULFUR_SANDBOX_LANDLOCK,
    SULFUR_SANDBOX_SECCOMP,
    SULFUR_SANDBOX_PROTOCOL,
    SULFUR_SANDBOX_OUTPUT_LIMIT,
    SULFUR_SANDBOX_EVENT_LIMIT,
    SULFUR_SANDBOX_CANCELLED,
    SULFUR_SANDBOX_WALL_TIMEOUT,
    SULFUR_SANDBOX_CPU_TIMEOUT,
    SULFUR_SANDBOX_WORKER_EXIT,
} sulfur_sandbox_failure;

typedef struct sulfur_sandbox_diagnostic {
    sulfur_sandbox_failure failure;
    int system_error, exit_code, signal;
} sulfur_sandbox_diagnostic;

typedef struct sulfur_sandbox_capabilities {
    unsigned landlock_abi;
    bool seccomp_filter, pidfd;
} sulfur_sandbox_capabilities;

typedef struct sulfur_sandbox_usage {
    uint64_t user_time_ns, system_time_ns;
    size_t peak_memory_bytes, reply_bytes;
    bool reaped;
} sulfur_sandbox_usage;

typedef struct sulfur_sandbox_reply {
    sulfur_status status;
    const void *data;
    size_t size;
} sulfur_sandbox_reply;

typedef sulfur_status (*sulfur_sandbox_handler_fn)(const void *request, size_t request_size,
    void *reply, size_t reply_capacity, size_t *reply_size, void *user);
typedef sulfur_status (*sulfur_sandbox_worker_fn)(sulfur_sandbox_worker *worker, const void *request,
    size_t request_size, void *reply, size_t reply_capacity, size_t *reply_size, void *user);
typedef int (*sulfur_sandbox_setup_fn)(const sulfur_execution_limits *limits, void *user);
typedef int (*sulfur_sandbox_runtime_fd_fn)(void *user);
typedef void (*sulfur_sandbox_ready_fn)(sulfur_sandbox *sandbox, sulfur_sandbox_state state, void *user);

sulfur_sandbox_capabilities sulfur_sandbox_discover(void);
/* An absolute trusted runtime library directory is passed to the worker's loader only. */
sulfur_status sulfur_sandbox_create_with_runtime(const char *worker_path, const char *library_directory,
    const sulfur_execution_policy *policy, sulfur_sandbox **sandbox, sulfur_sandbox_diagnostic *diagnostic);
sulfur_status sulfur_sandbox_create(const char *worker_path, const sulfur_execution_policy *policy,
    sulfur_sandbox **sandbox, sulfur_sandbox_diagnostic *diagnostic);
int sulfur_sandbox_fd(const sulfur_sandbox *sandbox);
sulfur_sandbox_state sulfur_sandbox_poll(sulfur_sandbox *sandbox);
sulfur_status sulfur_sandbox_submit(sulfur_sandbox *sandbox, const void *request, size_t size);
sulfur_status sulfur_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_sandbox_reply *reply);
sulfur_status sulfur_sandbox_set_broker(sulfur_sandbox *sandbox, sulfur_sandbox_handler_fn broker, void *user);
sulfur_status sulfur_sandbox_attach(sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_ready_fn ready, void *user);
sulfur_status sulfur_sandbox_detach(sulfur_sandbox *sandbox);
void sulfur_sandbox_cancel(sulfur_sandbox *sandbox);
sulfur_sandbox_diagnostic sulfur_sandbox_last_diagnostic(const sulfur_sandbox *sandbox);
sulfur_sandbox_usage sulfur_sandbox_get_usage(const sulfur_sandbox *sandbox);
bool sulfur_sandbox_allows(const sulfur_sandbox *sandbox, sulfur_execution_access access,
    const char *name, uint64_t identity);
void sulfur_sandbox_destroy(sulfur_sandbox *sandbox);
int sulfur_sandbox_worker_run(int argc, char **argv, sulfur_sandbox_worker_fn handle, void *user);
int sulfur_sandbox_worker_run_with_setup(int argc, char **argv, sulfur_sandbox_setup_fn setup,
    sulfur_sandbox_worker_fn handle, void *user);
int sulfur_sandbox_worker_run_with_runtime_threads(int argc, char **argv, sulfur_sandbox_setup_fn setup,
    sulfur_sandbox_runtime_fd_fn runtime_fd, sulfur_sandbox_worker_fn handle, void *user);
sulfur_status sulfur_sandbox_worker_call(sulfur_sandbox_worker *worker, const void *request, size_t request_size,
    void *reply, size_t reply_capacity, size_t *reply_size);

#ifdef __cplusplus
}
#endif
#endif
