#define _GNU_SOURCE

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/sandbox.h>
#include <sulfur/embed/runtime.h>
#include <sulfur/embed/webassembly.h>
#include <sulfur/embed/java.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>
#include <sulfur/scheduler_native.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#include <quickjs.h>
#pragma GCC diagnostic pop

#include "src/embed/embed_internal.h"
#include "src/sandbox/budget.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <threads.h>
#include <unistd.h>

static char worker_path[4096];
static char denied_landlock_path[4096];
static char thread_worker_path[4096];
static char javascript_path[4096];
static char python_path[4096];
static char webassembly_path[4096];
static char workload_path[4096];
static char java_path[4096];
static char java_class_path[4096];
static char java_jar_path[4096];

static sulfur_sandbox_state await(sulfur_sandbox *sandbox, sulfur_sandbox_state pending)
{
    sulfur_sandbox_state state;
    struct pollfd fd = {.fd = sulfur_sandbox_fd(sandbox), .events = POLLIN};
    while ((state = sulfur_sandbox_poll(sandbox)) == pending) {
        assert_int_equal(poll(&fd, 1, 3000), 1);
    }
    return state;
}

static sulfur_sandbox *start_worker(const char *path, const sulfur_execution_policy *policy)
{
    sulfur_sandbox *sandbox = NULL;
    sulfur_sandbox_diagnostic diagnostic;
    const sulfur_status status = sulfur_sandbox_create(path, policy, &sandbox, &diagnostic);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    const sulfur_sandbox_state state = await(sandbox, SULFUR_SANDBOX_STARTING);
    if (state == SULFUR_SANDBOX_STOPPED) {
        diagnostic = sulfur_sandbox_last_diagnostic(sandbox);
        print_error("Sandbox bootstrap failed: %d (errno %d)\n", diagnostic.failure, diagnostic.system_error);
    }
    assert_int_equal(state, SULFUR_SANDBOX_IDLE);
    return sandbox;
}

static sulfur_sandbox *start(const sulfur_execution_policy *policy)
{
    return start_worker(worker_path, policy);
}

static void expect_limit_at(sulfur_sandbox *sandbox, sulfur_sandbox_state state, sulfur_sandbox_failure failure,
    sulfur_sandbox_limit_scope scope, int line)
{
    assert_int_equal(await(sandbox, state), SULFUR_SANDBOX_STOPPED);
    sulfur_sandbox_cancel(sandbox);
    const sulfur_sandbox_diagnostic diagnostic = sulfur_sandbox_last_diagnostic(sandbox);
    char reason[192];
    sulfur_sandbox_format_diagnostic(&diagnostic, reason, sizeof(reason));
    if (diagnostic.failure != failure || diagnostic.scope != scope) {
        print_error("line %d: %s\n", line, reason);
    }
    assert_int_equal(diagnostic.failure, failure);
    assert_int_equal(diagnostic.scope, scope);
    assert_true(diagnostic.consumption >= diagnostic.allowance);
    sulfur_sandbox_destroy(sandbox);
}

#define expect_limit(sandbox, state, failure, scope) expect_limit_at(sandbox, state, failure, scope, __LINE__)

static sulfur_sandbox_reply request_reply(sulfur_sandbox *sandbox, const void *data, size_t size)
{
    assert_int_equal(sulfur_sandbox_submit(sandbox, data, size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply reply;
    assert_int_equal(sulfur_sandbox_take_reply(sandbox, &reply), SULFUR_STATUS_SUCCESS);
    assert_int_equal(reply.status, SULFUR_STATUS_SUCCESS);
    return reply;
}

static sulfur_status echo_broker(const void *request, size_t size, void *reply, size_t capacity,
    size_t *written, void *user)
{
    (void)user;
    assert_true(size <= capacity);
    memcpy(reply, request, size);
    *written = size;
    return SULFUR_STATUS_SUCCESS;
}

static void test_bucket(void **unused)
{
    (void)unused;
    sandbox_bucket bucket = {{4, 2}, 4, 100, 0};
    assert_int_equal(sandbox_bucket_charge(&bucket, 100, 4), 0);
    assert_int_equal(sandbox_bucket_charge(&bucket, 250000100, 0), 0);
    assert_int_equal(bucket.available, 0);
    assert_int_equal(sandbox_bucket_charge(&bucket, 500000100, 1), 0);
    assert_int_equal(sandbox_bucket_charge(&bucket, 500000099, 1), 5);
    assert_int_equal(sandbox_bucket_charge(&bucket, UINT64_MAX, 5), 5);
    assert_int_equal(bucket.available, 0);
    bucket = (sandbox_bucket){{UINT64_MAX, 1000000000}, UINT64_MAX, 0, 0};
    assert_int_equal(sandbox_bucket_charge(&bucket, 0, UINT64_MAX), 0);
    assert_int_equal(sandbox_bucket_charge(&bucket, UINT64_MAX, UINT64_MAX), 0);
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.session.broker_calls.per_second = 0;
    assert_int_equal(sulfur_execution_policy_validate(&policy), SULFUR_STATUS_INVALID_RANGE);
    policy.session.broker_calls.per_second = UINT64_MAX;
    assert_int_equal(sulfur_execution_policy_validate(&policy), SULFUR_STATUS_INVALID_RANGE);
}

static void test_persistent_requests(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.session.request_wall_ns = 80000000;
    policy.session.broker_calls_per_request = 8;
    sulfur_sandbox *sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_set_broker(sandbox, echo_broker, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(request_reply(sandbox, "v", 1).size, 0);
    nanosleep(&(const struct timespec){.tv_nsec = 100000000}, NULL);
    assert_int_equal(sulfur_sandbox_poll(sandbox), SULFUR_SANDBOX_IDLE);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "echo", 4), SULFUR_STATUS_SUCCESS);
    nanosleep(&(const struct timespec){.tv_nsec = 100000000}, NULL);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply delayed;
    assert_int_equal(sulfur_sandbox_take_reply(sandbox, &delayed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(delayed.size, 4);
    for (size_t i = 0; i < 40; ++i) {
        assert_int_equal(request_reply(sandbox, "r\010", 2).size, 1);
    }
    const sulfur_sandbox_usage usage = sulfur_sandbox_get_usage(sandbox);
    assert_int_equal(usage.broker_calls, 320);
    assert_int_equal(usage.broker_response_bytes, 320);
    assert_int_equal(usage.reply_bytes, 364);
    assert_int_equal(usage.requests, 42);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "r\011", 2), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_BROKER_LIMIT, SULFUR_SANDBOX_SCOPE_REQUEST);

    sandbox = start(&policy);
    assert_int_equal(request_reply(sandbox, "r\010", 2).size, 1);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "l", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_BROKER_LIMIT, SULFUR_SANDBOX_SCOPE_REQUEST);
}

static void test_persistent_rate_and_output(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.session.broker_calls = (sulfur_execution_rate){2, 1};
    sulfur_sandbox *first = start(&policy);
    sulfur_sandbox *second = start(&policy);
    assert_int_equal(request_reply(first, "r\002", 2).size, 1);
    assert_int_equal(request_reply(second, "r\002", 2).size, 1);
    assert_int_equal(sulfur_sandbox_submit(first, "r", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(first, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_BROKER_LIMIT, SULFUR_SANDBOX_SCOPE_SUSTAINED);
    sulfur_sandbox_destroy(second);

    policy.session.broker_calls = (sulfur_execution_rate){16, 8};
    policy.session.output_bytes_per_request = 3;
    first = start(&policy);
    assert_int_equal(sulfur_sandbox_set_broker(first, echo_broker, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(request_reply(first, "r", 1).size, 1);
    assert_int_equal(sulfur_sandbox_submit(first, "r\002", 2), SULFUR_STATUS_SUCCESS);
    expect_limit(first, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_OUTPUT_LIMIT, SULFUR_SANDBOX_SCOPE_REQUEST);

    first = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(first, "o", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(first, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_OUTPUT_LIMIT, SULFUR_SANDBOX_SCOPE_PACKET);

    policy.session.output_bytes = (sulfur_execution_rate){3, 1};
    first = start(&policy);
    assert_int_equal(request_reply(first, "abc", 3).size, 3);
    assert_int_equal(sulfur_sandbox_submit(first, "z", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(first, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_OUTPUT_LIMIT, SULFUR_SANDBOX_SCOPE_SUSTAINED);

    policy.session.output_bytes = (sulfur_execution_rate){64, 32};
    policy.limits.output_bytes = 3;
    first = start(&policy);
    assert_int_equal(request_reply(first, "abc", 3).size, 3);
    assert_int_equal(sulfur_sandbox_submit(first, "z", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(first, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_OUTPUT_LIMIT, SULFUR_SANDBOX_SCOPE_LIFETIME);
}

static void test_persistent_timeouts(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.session.request_wall_ns = 15000000;
    sulfur_sandbox *sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "i", 1), SULFUR_STATUS_SUCCESS);
    struct pollfd fd = {.fd = sulfur_sandbox_fd(sandbox), .events = POLLIN};
    assert_int_equal(poll(&fd, 1, 3000), 1);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_REQUEST);
    sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "r", 1), SULFUR_STATUS_SUCCESS);
    nanosleep(&(const struct timespec){.tv_nsec = 40000000}, NULL);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_REQUEST);

    policy.session.request_wall_ns = 10000000000;
    policy.session.request_cpu_ns = 20000000;
    sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "i", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_CPU_TIMEOUT, SULFUR_SANDBOX_SCOPE_REQUEST);
    if (sulfur_sandbox_discover().landlock_abi >= 8) {
        sandbox = start_worker(thread_worker_path, &policy);
        assert_int_equal(sulfur_sandbox_submit(sandbox, "a", 1), SULFUR_STATUS_SUCCESS);
        expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_CPU_TIMEOUT, SULFUR_SANDBOX_SCOPE_REQUEST);
        policy.session.shutdown_wall_ns = 15000000;
        sandbox = start_worker(thread_worker_path, &policy);
        assert_int_equal(sulfur_sandbox_close(sandbox), SULFUR_STATUS_SUCCESS);
        expect_limit(sandbox, SULFUR_SANDBOX_CLOSING, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_SHUTDOWN);
    }

    policy.session.request_cpu_ns = 1000000000;
    policy.session.cpu_ns = (sulfur_execution_rate){250000000, 1};
    sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "i", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_CPU_TIMEOUT, SULFUR_SANDBOX_SCOPE_SUSTAINED);

    policy.session.startup_wall_ns = 1;
    assert_int_equal(sulfur_sandbox_create(worker_path, &policy, &sandbox, NULL), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_STARTING, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_STARTUP);

    policy.session.startup_wall_ns = 2000000000;
    policy.session.idle_wall_ns = 200000000;
    sandbox = start(&policy);
    expect_limit(sandbox, SULFUR_SANDBOX_IDLE, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_IDLE);

    policy.session.idle_wall_ns = 0;
    policy.session.cpu_ns = (sulfur_execution_rate){1250000000, 250000000};
    policy.limits.cpu_time_ns = 250000000;
    sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "i", 1), SULFUR_STATUS_SUCCESS);
    expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_CPU_TIMEOUT, SULFUR_SANDBOX_SCOPE_LIFETIME);
    policy.limits.cpu_time_ns = 0;
    policy.limits.wall_time_ns = 1000000000;
    sandbox = start(&policy);
    expect_limit(sandbox, SULFUR_SANDBOX_IDLE, SULFUR_SANDBOX_WALL_TIMEOUT, SULFUR_SANDBOX_SCOPE_LIFETIME);
}

static void test_application_output_limit(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    policy.session.output_bytes = (sulfur_execution_rate){128U << 20, 64U << 20};
    sulfur_sandbox *workers[] = {start(&policy), start(&policy)};
    static const unsigned char chunk[SULFUR_SANDBOX_PACKET_BYTES] = {0};
    bool stopped = false;
    for (size_t i = 0; i < 4096; ++i) {
        sulfur_sandbox *worker = workers[i % 2];
        assert_int_equal(sulfur_sandbox_submit(worker, chunk, sizeof(chunk)), SULFUR_STATUS_SUCCESS);
        const sulfur_sandbox_state state = await(worker, SULFUR_SANDBOX_PENDING);
        if (state == SULFUR_SANDBOX_STOPPED) {
            const sulfur_sandbox_diagnostic failure = sulfur_sandbox_last_diagnostic(worker);
            assert_int_equal(failure.failure, SULFUR_SANDBOX_OUTPUT_LIMIT);
            assert_int_equal(failure.scope, SULFUR_SANDBOX_SCOPE_APPLICATION);
            assert_true(sulfur_sandbox_get_usage(workers[0]).reply_bytes > 16U << 20);
            assert_true(sulfur_sandbox_get_usage(workers[1]).reply_bytes > 16U << 20);
            stopped = true;
            break;
        }
        sulfur_sandbox_reply reply;
        assert_int_equal(state, SULFUR_SANDBOX_REPLY);
        assert_int_equal(sulfur_sandbox_take_reply(worker, &reply), SULFUR_STATUS_SUCCESS);
        assert_int_equal(reply.size, sizeof(chunk));
    }
    assert_true(stopped);
    for (size_t i = 0; i < 2; ++i) {
        if (sulfur_sandbox_poll(workers[i]) == SULFUR_SANDBOX_IDLE) {
            assert_int_equal(sulfur_sandbox_close(workers[i]), SULFUR_STATUS_SUCCESS);
            assert_int_equal(await(workers[i], SULFUR_SANDBOX_CLOSING), SULFUR_SANDBOX_STOPPED);
            assert_int_equal(sulfur_sandbox_last_diagnostic(workers[i]).failure, SULFUR_SANDBOX_OK);
            assert_true(sulfur_sandbox_get_usage(workers[i]).reaped);
        }
        sulfur_sandbox_destroy(workers[i]);
    }
}

static void test_enforcement(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_X3D, SULFUR_EXECUTION_FINITE, &policy), SULFUR_STATUS_SUCCESS);
    const int fd = open("/dev/null", O_RDONLY);
    assert_true(fd >= 0);
    assert_int_equal(dup2(fd, 10), 10);
    if (fd != 10) {
        close(fd);
    }
    assert_int_equal(setenv("SULFUR_SANDBOX_TEST_SECRET", "visible only to the host", 1), 0);
    sulfur_sandbox *sandbox = start(&policy);
    close(10);
    unsetenv("SULFUR_SANDBOX_TEST_SECRET");
    assert_int_equal(sulfur_sandbox_submit(sandbox, "v", 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "z", 1), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply reply;
    assert_int_equal(sulfur_sandbox_take_reply(sandbox, &reply), SULFUR_STATUS_SUCCESS);
    assert_int_equal(reply.status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "echo", 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    assert_int_equal(sulfur_sandbox_take_reply(sandbox, &reply), SULFUR_STATUS_SUCCESS);
    assert_int_equal(reply.status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(reply.size, 4);
    assert_memory_equal(reply.data, "echo", 4);
    const sulfur_sandbox_usage usage = sulfur_sandbox_get_usage(sandbox);
    assert_int_equal(usage.reply_bytes, 4);
    sulfur_sandbox_destroy(sandbox);
}

static void test_final_packet_survives_exit(void **unused)
{
    (void)unused;
    int pair[2];
    assert_int_equal(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), 0);
    const sandbox_packet unread = {.type = SANDBOX_PACKET_REQUEST};
    const sandbox_packet failure = {.type = SANDBOX_PACKET_FAILURE, .status = SULFUR_SANDBOX_LANDLOCK};
    assert_int_equal(sandbox_packet_send(pair[0], &unread, 0), 0);
    assert_int_equal(sandbox_packet_send(pair[1], &failure, 0), 0);
    close(pair[1]);
    sandbox_packet received;
    assert_int_equal(sandbox_packet_receive(pair[0], &received, MSG_DONTWAIT), 0);
    assert_int_equal(received.type, SANDBOX_PACKET_FAILURE);
    assert_int_equal(received.status, SULFUR_SANDBOX_LANDLOCK);
    assert_int_equal(sandbox_packet_receive(pair[0], &received, MSG_DONTWAIT), EPIPE);
    close(pair[0]);
}

static void test_worker_failures(void **unused)
{
    (void)unused;
    const struct {char command; sulfur_sandbox_failure failure;} cases[] = {
        {'m', SULFUR_SANDBOX_PROTOCOL}, {'x', SULFUR_SANDBOX_WORKER_EXIT},
        {'i', SULFUR_SANDBOX_CPU_TIMEOUT}, {'e', SULFUR_SANDBOX_OUTPUT_LIMIT},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_X3D, SULFUR_EXECUTION_FINITE, &policy), SULFUR_STATUS_SUCCESS);
        policy.limits.cpu_time_ns = 200000000U;
        if (cases[i].command == 'e') {
            policy.limits.output_bytes = 1;
        }
        sulfur_sandbox *sandbox = start(&policy);
        const char request[] = {cases[i].command, '!'};
        assert_int_equal(sulfur_sandbox_submit(sandbox, request, sizeof(request)), SULFUR_STATUS_SUCCESS);
        assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_STOPPED);
        assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).failure, cases[i].failure);
        if (cases[i].command == 'x') {
            assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).exit_code, 17);
        }
        sulfur_sandbox_destroy(sandbox);
    }
}

static void test_cancel_timeout_and_policy(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_X3D, SULFUR_EXECUTION_FINITE, &policy), SULFUR_STATUS_SUCCESS);
    sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_NETWORK_CONNECT, .name = "localhost:80"};
    policy.grants = &grant;
    policy.grant_count = 1;
    sulfur_sandbox *sandbox = NULL;
    sulfur_sandbox_diagnostic diagnostic;
    assert_int_equal(sulfur_sandbox_create(worker_path, &policy, &sandbox, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
    assert_null(sandbox);
    assert_int_equal(diagnostic.failure, SULFUR_SANDBOX_POLICY);
    policy.grant_count = 0;
    assert_int_equal(sulfur_sandbox_create("/nonexistent/sulfur-worker", &policy, &sandbox, &diagnostic),
        SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_int_equal(diagnostic.system_error, ENOENT);
    assert_int_equal(sulfur_sandbox_create(denied_landlock_path,&policy,&sandbox,&diagnostic),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sandbox_submit(sandbox,"v",1),SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(await(sandbox,SULFUR_SANDBOX_STARTING),SULFUR_SANDBOX_STOPPED);
    diagnostic = sulfur_sandbox_last_diagnostic(sandbox);
    assert_int_equal(diagnostic.failure,SULFUR_SANDBOX_LANDLOCK);
    assert_int_equal(diagnostic.system_error,EPERM);
    sulfur_sandbox_destroy(sandbox);
    sandbox = start(&policy);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "i", 1), SULFUR_STATUS_SUCCESS);
    sulfur_sandbox_cancel(sandbox);
    assert_int_equal(sulfur_sandbox_poll(sandbox), SULFUR_SANDBOX_STOPPED);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).failure, SULFUR_SANDBOX_CANCELLED);
    sulfur_sandbox_destroy(sandbox);
    policy.limits.wall_time_ns = 200000000U;
    sandbox = start(&policy);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_IDLE), SULFUR_SANDBOX_STOPPED);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).failure, SULFUR_SANDBOX_WALL_TIMEOUT);
    assert_true(sulfur_sandbox_get_usage(sandbox).reaped);
    sulfur_sandbox_destroy(sandbox);
}

static sulfur_status double_value(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)diagnostic;
    assert_null(context);
    assert_null(object);
    assert_int_equal(count, 1);
    assert_int_equal(args[0].kind, SULFUR_EMBED_I64);
    ++*(size_t *)user;
    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = args[0].as.i64 * 2};
    return SULFUR_STATUS_SUCCESS;
}

static void observe(sulfur_sandbox *sandbox, sulfur_sandbox_state state, void *user)
{
    (void)sandbox;
    *(sulfur_sandbox_state *)user = state;
}

static void await_event(sulfur_event_loop *loop, const sulfur_sandbox_state *observed, sulfur_sandbox_state wanted)
{
    for (unsigned i = 0; i < 8 && *observed != wanted; ++i) {
        assert_int_equal(sulfur_event_loop_wait_timeout(loop, 300000000U), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(*observed, wanted);
}

static void test_typed_broker(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_X3D, SULFUR_EXECUTION_FINITE, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"},
        {.access = SULFUR_EXECUTION_SCENE, .identity = 31},
    };
    policy.grants = grants;
    policy.grant_count = 2;
    policy.limits.events = 1;
    policy.limits.resources = 1;
    sulfur_embed_sandbox_broker *broker = NULL;
    assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
    size_t calls = 0;
    sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "unknown", .space = "test",
        .as.function = {.call = double_value, .user = &calls}};
    const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
        SULFUR_STATUS_UNSUPPORTED);
    binding.name = "double";
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
        SULFUR_STATUS_SUCCESS);

    sulfur_embed_sandbox_handle handle;
    assert_int_equal(sulfur_embed_sandbox_broker_issue(broker, SULFUR_EXECUTION_SCENE, 32, &handle),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_sandbox_broker_issue(broker, SULFUR_EXECUTION_SCENE, 31, &handle),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_sandbox_broker_issue(broker, SULFUR_EXECUTION_SCENE, 31, &handle),
        SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_embed_value token = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {handle.bytes, sizeof(handle.bytes)}};
    uint64_t identity;
    assert_int_equal(sulfur_embed_sandbox_broker_resolve(broker, SULFUR_EXECUTION_RESOURCE, &token, &identity),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_sandbox_broker_resolve(broker, SULFUR_EXECUTION_SCENE, &token, &identity),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(identity, 31);
    handle.bytes[0] ^= 1;
    assert_int_equal(sulfur_embed_sandbox_broker_resolve(broker, SULFUR_EXECUTION_SCENE, &token, &identity),
        SULFUR_STATUS_UNSUPPORTED);
    handle.bytes[0] ^= 1;
    sulfur_embed_sandbox_broker_revoke(broker, SULFUR_EXECUTION_SCENE, 31);
    assert_int_equal(sulfur_embed_sandbox_broker_resolve(broker, SULFUR_EXECUTION_SCENE, &token, &identity),
        SULFUR_STATUS_UNSUPPORTED);

    sulfur_sandbox *sandbox = NULL;
    assert_int_equal(sulfur_sandbox_create(worker_path, &policy, &sandbox, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
        SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop), SULFUR_STATUS_SUCCESS);
    sulfur_sandbox_state observed = SULFUR_SANDBOX_STARTING;
    assert_int_equal(sulfur_sandbox_attach(sandbox, loop, observe, &observed), SULFUR_STATUS_SUCCESS);
    await_event(loop, &observed, SULFUR_SANDBOX_IDLE);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "t", 1), SULFUR_STATUS_SUCCESS);
    await_event(loop, &observed, SULFUR_SANDBOX_REPLY);
    sulfur_status operation;
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_embed_sandbox_take_reply(sandbox, &operation, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_I64);
    assert_int_equal(result.as.i64, 34);
    sulfur_embed_value_release(&result);
    assert_int_equal(sulfur_sandbox_submit(sandbox, "t", 1), SULFUR_STATUS_SUCCESS);
    await_event(loop, &observed, SULFUR_SANDBOX_STOPPED);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).failure, SULFUR_SANDBOX_EVENT_LIMIT);
    assert_int_equal(calls, 1);
    sulfur_sandbox_destroy(sandbox);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_embed_sandbox_broker_destroy(broker);
}

static sulfur_status script_request(sulfur_sandbox *sandbox, const sulfur_embed_request *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, request), SULFUR_STATUS_SUCCESS);
    const sulfur_sandbox_state state = await(sandbox, SULFUR_SANDBOX_PENDING);
    if (state == SULFUR_SANDBOX_STOPPED) {
        const sulfur_sandbox_diagnostic failure = sulfur_sandbox_last_diagnostic(sandbox);
        char reason[192];
        sulfur_sandbox_format_diagnostic(&failure, reason, sizeof(reason));
        print_error("Worker operation %d stopped: %d (errno %d, code %d, signal %d): %s\n", request->operation,
            failure.failure, failure.system_error, failure.exit_code, failure.signal, reason);
    }
    assert_int_equal(state, SULFUR_SANDBOX_REPLY);
    sulfur_status operation;
    assert_int_equal(sulfur_embed_sandbox_take_execution(sandbox, &operation, result, diagnostic),
        SULFUR_STATUS_SUCCESS);
    return operation;
}

static void test_script_workers(void **unused)
{
    (void)unused;
    const char *paths[] = {javascript_path, python_path};
    const char *programs[] = {
        "let calls = 0; function invoke(values) { return test.double(values[0]) + calls++; }",
        "calls = 0\ndef invoke(values):\n    global calls\n    calls += 1\n    return test.double(values[0]) + calls - 1\n",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD, SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
        if (i == 1) {
            policy.limits.memory_bytes = (size_t)1 << 30;
        }
        const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"};
        policy.grants = &grant;
        policy.grant_count = 1;
        sulfur_embed_sandbox_broker *broker = NULL;
        assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
        size_t calls = 0;
        const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
            .as.function = {.call = double_value, .user = &calls}};
        const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
        assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
            SULFUR_STATUS_SUCCESS);
        sulfur_sandbox *sandbox = start_worker(paths[i], &policy);
        assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
            SULFUR_STATUS_SUCCESS);
        sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
            .as.bind = {.bindings = &binding, .count = 1}};
        sulfur_embed_diagnostic diagnostic;
        assert_int_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {.source = programs[i], .size = strlen(programs[i])}};
        assert_int_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
        const sulfur_embed_value number = {.kind = SULFUR_EMBED_I64, .as.i64 = 19};
        const sulfur_embed_value argument = {.kind = SULFUR_EMBED_ARRAY, .as.array = {&number, 1}};
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
            .as.call = {.name = "invoke", .arguments = &argument, .count = 1}};
        sulfur_embed_value result = {0};
        assert_int_equal(script_request(sandbox, &request, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.kind, SULFUR_EMBED_I64);
        assert_int_equal(result.as.i64, 38);
        sulfur_embed_value_release(&result);
        assert_int_equal(script_request(sandbox, &request, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.as.i64, 39);
        assert_int_equal(calls, 2);
        sulfur_embed_value_release(&result);

        if (i == 0) {
            const char source[] = "import 'unauthorized';";
            request = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_MODULE,
                .as.module = {.name = "unauthorized", .source = source, .size = sizeof(source) - 1}};
            assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &request), SULFUR_STATUS_UNSUPPORTED);
        } else {
            const char source[] = "open('/etc/passwd').read()";
            request = (sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
                .as.evaluate = {.source = source, .size = sizeof(source) - 1, .expression = true}};
            assert_int_not_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
            assert_non_null(strstr(diagnostic.message, "Operation not permitted"));
        }
        sulfur_sandbox_destroy(sandbox);
        sulfur_embed_sandbox_broker_destroy(broker);
    }
}

static bool allow_worker_signal(const char *origin, const char *name, void *user)
{
    (void)user;
    return strcmp(origin, "worker") == 0 && strcmp(name, "sensor") == 0;
}

static sulfur_status submit_worker_batch(const sulfur_embed_request *request, void *user)
{
    return sulfur_embed_sandbox_submit_request(user, request);
}

static void test_sxi_worker(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "sxi"},
        {.access = SULFUR_EXECUTION_BINDING, .name = "sensor"},
    };
    policy.grants = grants;
    policy.grant_count = 2;
    sulfur_embed_sandbox_broker *broker = NULL;
    assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
    sulfur_sandbox *sandbox = start_worker(javascript_path, &policy);
    assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
        SULFUR_STATUS_SUCCESS);
    sulfur_runtime *runtime = NULL;
    const sulfur_runtime_configuration clock = {.mode = SULFUR_RUNTIME_MANUAL};
    assert_int_equal(sulfur_runtime_create(&clock, &runtime), SULFUR_STATUS_SUCCESS);
    const sulfur_sxi_endpoint endpoint = {.name = "sensor"};
    const sulfur_sxi_configuration config = {.origin = "worker", .endpoints = &endpoint,
        .endpoint_count = 1, .capacity = 4, .authorize = allow_worker_signal, .sandbox_policy = &policy,
        .submit = submit_worker_batch, .user = sandbox};
    sulfur_sxi_scope *scope = NULL;
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &scope), SULFUR_STATUS_SUCCESS);
    sulfur_embed_binding binding;
    assert_int_equal(sulfur_sxi_sandbox_binding(scope, &binding), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_value_kind type = SULFUR_EMBED_ARRAY;
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, &type, 1, type), SULFUR_STATUS_SUCCESS);
    sulfur_embed_diagnostic diagnostic;
    const sulfur_embed_request install = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
        .as.bind = {&binding, 1}};
    assert_int_equal(script_request(sandbox, &install, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    const char source[] =
        "const [token, denied] = sxi([['subscribe', 'sensor'], ['subscribe', 'other']]);"
        "function sxi_receive(batch) {"
        " if (batch.length !== 1 || batch[0].token !== token || denied >= 0) throw Error('tokens');"
        " sxi([['release', token]]); return batch[0].value; }";
    const sulfur_embed_request load = {.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {.source = source, .size = sizeof(source) - 1}};
    assert_int_equal(script_request(sandbox, &load, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 73};
    assert_int_equal(sulfur_sxi_publish(scope, 0, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    sulfur_status operation;
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_embed_sandbox_take_execution(sandbox, &operation, &result, &diagnostic),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.as.i64, 73);
    sulfur_embed_value_release(&result);
    assert_int_equal(sulfur_embed_sandbox_broker_remove(broker, binding.name), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_scope_destroy(scope), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(runtime);
    sulfur_sandbox_destroy(sandbox);
    sulfur_embed_sandbox_broker_destroy(broker);
}

static void test_python_worker_imports(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
        SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
    sulfur_sandbox *sandbox = start_worker(python_path, &policy);
    const char source[] =
        "assert 'json' not in globals()\n"
        "import json, random, collections, heapq, re, functools, enum, dataclasses\n"
        "import math, time, itertools\n"
        "@dataclasses.dataclass\n"
        "class Item:\n"
        "    value: int\n"
        "class Kind(enum.IntEnum):\n"
        "    FIRST = 1\n"
        "def compute():\n"
        "    values = json.loads('[3, 1, 2, 1]')\n"
        "    random.Random(42).shuffle(values)\n"
        "    counts = collections.Counter(values)\n"
        "    top = heapq.nlargest(2, counts)\n"
        "    total = functools.reduce(int.__add__, top, counts[Kind.FIRST])\n"
        "    text = json.dumps(dataclasses.asdict(Item(total)))\n"
        "    return int(re.search(r'\\d+', text).group())\n";
    sulfur_embed_diagnostic diagnostic;
    const sulfur_status status = script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {.source = source, .size = sizeof(source) - 1}}, NULL, &diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        print_error("Python worker import failed: %s\n", diagnostic.message);
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_embed_value result = {0};
    assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
        .as.call = {.name = "compute"}}, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_I64);
    assert_int_equal(result.as.i64, 7);
    sulfur_embed_value_release(&result);

    const char read_source[] = "open(json.__file__).read()";
    assert_int_not_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {.source = read_source, .size = sizeof(read_source) - 1}}, NULL, &diagnostic),
        SULFUR_STATUS_SUCCESS);
    assert_non_null(strstr(diagnostic.message, "Operation not permitted"));
    const char blocked[] = "import subprocess";
    assert_int_not_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {.source = blocked, .size = sizeof(blocked) - 1}}, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_non_null(strstr(diagnostic.message, "subprocess"));
    assert_non_null(strstr(diagnostic.message, "sandbox"));
    const char missing[] = "import nonexistent_sulfur_module";
    assert_int_not_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {.source = missing, .size = sizeof(missing) - 1}}, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_non_null(strstr(diagnostic.message, "No module named 'nonexistent_sulfur_module'"));
    sulfur_sandbox_destroy(sandbox);
}

static sulfur_status portable_binding(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)diagnostic;
    (void)user;
    if (count != 1 || args[0].kind != SULFUR_EMBED_MAP) return SULFUR_STATUS_INVALID_ARGUMENT;
    return sulfur_embed_value_retain(&args[0], result);
}

static const int32_t structured_samples[] = {-1234, 5678};
static const uint8_t structured_bytes[] = {0, 255, 7};
static const char structured_text[] = "café\0世界";

static void assert_structured(const sulfur_embed_value *value)
{
    assert_int_equal(value->kind, SULFUR_EMBED_MAP);
    assert_int_equal(value->as.map.count, 1);
    const sulfur_embed_pair *pair = value->as.map.items;
    assert_int_equal(pair->key_size, 7);
    assert_memory_equal(pair->key, "payload", 7);
    assert_int_equal(pair->value.kind, SULFUR_EMBED_ARRAY);
    assert_int_equal(pair->value.as.array.count, 5);
    const sulfur_embed_value *items = pair->value.as.array.items;
    assert_int_equal(items[0].kind, SULFUR_EMBED_STRING);
    assert_int_equal(items[0].as.string.size, sizeof(structured_text) - 1);
    assert_memory_equal(items[0].as.string.data, structured_text, sizeof(structured_text) - 1);
    assert_int_equal(items[1].kind, SULFUR_EMBED_BYTES);
    assert_int_equal(items[1].as.bytes.size, sizeof(structured_bytes));
    assert_memory_equal(items[1].as.bytes.data, structured_bytes, sizeof(structured_bytes));
    assert_int_equal(items[2].kind, SULFUR_EMBED_BOOL);
    assert_true(items[2].as.boolean);
    assert_int_equal(items[3].kind, SULFUR_EMBED_BOOL);
    assert_false(items[3].as.boolean);
    assert_int_equal(items[4].kind, SULFUR_EMBED_BUFFER);
    const sulfur_embed_buffer *buffer = &items[4].as.buffer;
    assert_int_equal(buffer->element, SULFUR_EMBED_I32_ELEMENT);
    assert_int_equal(buffer->dimensions, 1);
    assert_int_equal(buffer->shape[0], 2);
    size_t length;
    assert_int_equal(sulfur_embed_buffer_contiguous(buffer, &length), SULFUR_STATUS_SUCCESS);
    assert_int_equal(length, sizeof(structured_samples));
    assert_memory_equal((const uint8_t *)buffer->data + buffer->offset, structured_samples, length);
}

static sulfur_status structured_binding(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    assert_int_equal(count, 1);
    assert_structured(args);
    ++*(unsigned *)user;
    return portable_binding(context, object, args, count, result, diagnostic, user);
}

static sulfur_status structured_request(sulfur_embed_context *context, sulfur_sandbox *sandbox,
    const sulfur_embed_request *request, sulfur_embed_value *value)
{
    sulfur_embed_diagnostic diagnostic;
    const sulfur_status status = sandbox != NULL ? script_request(sandbox, request, value, &diagnostic) :
        sulfur_embed_execute(context, request, value);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (sandbox == NULL) {
            diagnostic = *sulfur_embed_last_diagnostic(context);
        }
        print_error("Embed operation %d (%s): %s (%s)\n", request->operation,
            request->operation == SULFUR_EMBED_CALL && request->as.call.name != NULL ? request->as.call.name : "",
            diagnostic.message, sulfur_status_string(status));
    }
    return status;
}

static void test_structured_interoperability(void **unused)
{
    (void)unused;
    const char *languages[] = {"javascript", "python", "webassembly", "java"};
    const char *paths[] = {javascript_path, python_path, webassembly_path, java_path};
    const char *source[] = {
        "function roundTrip(input) { return globalThis['engine.tools'].portable(input); }\n"
        "function makeStructuredCallback() { return input => roundTrip(input); }\n"
        "globalThis.structuredCallback = makeStructuredCallback();\n"
        "function callWithCallback(callback, input) { return callback(input); }\n"
        "function updateBuffer(input) { input.payload[4][0] = 42; return input.payload[4]; }\n",
        "def roundTrip(input): return globals()['engine.tools'].portable(input)\n"
        "def makeStructuredCallback(): return lambda input: roundTrip(input)\n"
        "structuredCallback = makeStructuredCallback()\n"
        "def callWithCallback(callback, input): return callback(input)\n",
    };
    char wasm_path[4096];
    assert_true(snprintf(wasm_path, sizeof(wasm_path), "%s/%s/examples/embed/structured_workload.wasm",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(wasm_path));
    const char *artifacts[] = {wasm_path, java_class_path};
    static const size_t shape = 2;
    void *samples = malloc(sizeof(structured_samples));
    assert_non_null(samples);
    memcpy(samples, structured_samples, sizeof(structured_samples));
    sulfur_embed_value items[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {structured_text, sizeof(structured_text) - 1}},
        {.kind = SULFUR_EMBED_BYTES, .as.bytes = {structured_bytes, sizeof(structured_bytes)}},
        {.kind = SULFUR_EMBED_BOOL, .as.boolean = true},
        {.kind = SULFUR_EMBED_BOOL, .as.boolean = false},
        {.kind = SULFUR_EMBED_BUFFER, .as.buffer = {.data = samples,
            .size = sizeof(structured_samples), .element = SULFUR_EMBED_I32_ELEMENT,
            .alignment = alignof(int32_t), .dimensions = 1, .shape = &shape}},
    };
    assert_int_equal(sulfur_embed_value_own(&items[4], free, samples), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_pair pair = {"payload", 7,
        {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, sizeof(items) / sizeof(*items)}}};
    const sulfur_embed_value input = {.kind = SULFUR_EMBED_MAP, .as.map = {&pair, 1}};
    const sulfur_embed_value_kind types[] = {SULFUR_EMBED_MAP, SULFUR_EMBED_ARRAY};
    const sulfur_embed_signature signature = {.parameters = types, .count = 2, .optional_count = 1,
        .result = SULFUR_EMBED_MAP};
    sulfur_embed_value stale_callback = {0};
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        sulfur_embed_request load = {.operation = SULFUR_EMBED_EVALUATE};
        uint8_t program[8192];
        if (i < 2) {
            load.as.evaluate.source = source[i];
            load.as.evaluate.size = strlen(source[i]);
        } else {
            FILE *file = fopen(artifacts[i - 2], "rb");
            assert_non_null(file);
            const size_t size = fread(program, 1, sizeof(program), file);
            assert_true(size > 4 && size < sizeof(program));
            assert_int_equal(fclose(file), 0);
            load = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {program, size}};
        }
        for (unsigned isolated = 0; isolated <= 1; ++isolated) {
            if (isolated && i == 3 && sulfur_sandbox_discover().landlock_abi < 8) {
                continue;
            }
            print_message("Structured Embed round trip: %s (%s)\n", languages[i], isolated ? "worker" : "in-process");
            unsigned calls = 0;
            const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION,
                .name = "portable", .space = "engine.tools", .as.function = {structured_binding, &calls}};
            const sulfur_embed_request define = {.operation = SULFUR_EMBED_REGISTER_TYPED_BINDING,
                .as.typed_binding = {&binding, &signature}};
            sulfur_embed_context *context = NULL;
            sulfur_sandbox *sandbox = NULL;
            sulfur_embed_sandbox_broker *broker = NULL;
            if (isolated) {
                sulfur_execution_policy policy;
                assert_int_equal(sulfur_execution_policy_default_with_lifetime(
                    SULFUR_EXECUTION_GAME_MOD, SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
                const sulfur_execution_grant grants[] = {
                    {.access = SULFUR_EXECUTION_MODULE, .name = "engine", .descendants = true},
                    {.access = SULFUR_EXECUTION_BINDING, .name = "engine.tools.portable"},
                };
                policy.grants = grants;
                policy.grant_count = sizeof(grants) / sizeof(*grants);
                policy.limits.resources = 1;
                if (i == 1) {
                    policy.limits.memory_bytes = (size_t)1 << 30;
                }
                if (i == 3) {
                    policy.limits.memory_bytes = (size_t)1536 << 20;
                    policy.session.startup_wall_ns = 4000000000U;
                    policy.session.startup_cpu_ns = 2000000000U;
                    policy.session.cpu_ns.burst = 2000000000U;
                }
                assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
                assert_int_equal(sulfur_embed_sandbox_broker_add_typed(broker, &binding, &signature),
                    SULFUR_STATUS_SUCCESS);
                sandbox = start_worker(paths[i], &policy);
                assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
                    SULFUR_STATUS_SUCCESS);
                if (stale_callback.kind == SULFUR_EMBED_CALLABLE) {
                    const sulfur_embed_request stale = {.operation = SULFUR_EMBED_CALL,
                        .as.call = {.callable = &stale_callback, .arguments = &input, .count = 1}};
                    assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &stale), SULFUR_STATUS_UNSUPPORTED);
                    sulfur_embed_value_release(&stale_callback);
                }
            } else {
                assert_int_equal(sulfur_embed_context_open(languages[i], NULL, &context, NULL), SULFUR_STATUS_SUCCESS);
            }
            assert_int_equal(structured_request(context, sandbox, &define, NULL), SULFUR_STATUS_SUCCESS);
            assert_int_equal(structured_request(context, sandbox, &load, NULL), SULFUR_STATUS_SUCCESS);
            sulfur_embed_value result = {0};
            sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {"roundTrip", NULL, &input, 1}};
            assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
            assert_structured(&result);
            sulfur_embed_value_release(&result);
            call.as.call.name = "structuredCallback";
            assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
            assert_structured(&result);
            sulfur_embed_value_release(&result);
            assert_int_equal(calls, 2);
            sulfur_embed_value callback = {0};
            call.as.call = (typeof(call.as.call)){.name = "makeStructuredCallback"};
            assert_int_equal(structured_request(context, sandbox, &call, &callback), SULFUR_STATUS_SUCCESS);
            assert_int_equal(callback.kind, SULFUR_EMBED_CALLABLE);
            call.as.call = (typeof(call.as.call)){NULL, &callback, &input, 1};
            assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
            assert_structured(&result);
            sulfur_embed_value_release(&result);
            const sulfur_embed_value args[] = {callback, input};
            call.as.call = (typeof(call.as.call)){"callWithCallback", NULL, args, 2};
            assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
            assert_structured(&result);
            sulfur_embed_value_release(&result);
            assert_int_equal(calls, 4);
            if (sandbox != NULL) {
                call.as.call = (typeof(call.as.call)){.name = "makeStructuredCallback"};
                assert_int_equal(script_request(sandbox, &call, NULL, NULL), SULFUR_STATUS_RESOURCE_BUSY);
                sulfur_embed_value_release(&callback);
                assert_int_equal(structured_request(NULL, sandbox, &call, &callback), SULFUR_STATUS_SUCCESS);
            }
            if (i == 2) {
                call.as.call = (typeof(call.as.call)){.name = "invalidResult"};
                const sulfur_status invalid = sandbox != NULL ? script_request(sandbox, &call, NULL, NULL) :
                    sulfur_embed_execute(context, &call, NULL);
                assert_int_equal(invalid, SULFUR_STATUS_INVALID_RANGE);
                const uint8_t large[8192] = {0};
                const sulfur_embed_value oversize = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {large, sizeof(large)}};
                call.as.call = (typeof(call.as.call)){"roundTrip", NULL, &oversize, 1};
                assert_int_equal(sandbox != NULL ? script_request(sandbox, &call, NULL, NULL) :
                    sulfur_embed_execute(context, &call, NULL), SULFUR_STATUS_INVALID_RANGE);
                call.as.call = (typeof(call.as.call)){"roundTrip", NULL, &input, 1};
                assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
                assert_structured(&result);
                sulfur_embed_value_release(&result);
            }
            if (i == 0) {
                call.as.call = (typeof(call.as.call)){"updateBuffer", NULL, &input, 1};
                assert_int_equal(structured_request(context, sandbox, &call, &result), SULFUR_STATUS_SUCCESS);
                assert_int_equal(result.kind, SULFUR_EMBED_BUFFER);
                const sulfur_embed_buffer *buffer = &result.as.buffer;
                const int32_t updated[] = {42, 5678};
                assert_memory_equal((const uint8_t *)buffer->data + buffer->offset, updated, sizeof(updated));
                assert_memory_equal(samples, structured_samples, sizeof(structured_samples));
                sulfur_embed_value_release(&result);
            }
            if (sandbox != NULL) {
                sulfur_sandbox_destroy(sandbox);
                stale_callback = callback;
                sulfur_embed_sandbox_broker_destroy(broker);
            } else {
                sulfur_embed_value_release(&callback);
                assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
            }
        }
    }
    sulfur_embed_value_release(&stale_callback);
    sulfur_embed_value_release(&items[4]);
}

static void compile_artifact(bool python, sulfur_embed_value *artifact)
{
    if (python) {
        sulfur_embed_context *context;
        assert_int_equal(sulfur_embed_context_create(sulfur_embed_python_adapter(), NULL, &context, NULL),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
        const char expression[] = "__import__('marshal').dumps(compile("
            "'def artifactAnswer():\\n return 43\\nblob = \\' ' + 'x' * 140000 + \"'\\n\", '<artifact>', 'exec'))";
        assert_int_equal(sulfur_embed_execute(context, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {.source = expression, .size = sizeof(expression) - 1, .expression = true}}, artifact),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
        return;
    }
    JSRuntime *runtime = JS_NewRuntime();
    assert_non_null(runtime);
    JSContext *context = JS_NewContext(runtime);
    assert_non_null(context);
    const char prefix[] = "function artifactAnswer() { return 43; } const blob = '";
    const size_t large = 140000;
    const size_t source_size = sizeof(prefix) - 1 + large + 2;
    char *source = malloc(source_size + 1);
    assert_non_null(source);
    memcpy(source, prefix, sizeof(prefix) - 1);
    memset(source + sizeof(prefix) - 1, 'x', large);
    memcpy(source + source_size - 2, "';", 3);
    JSValue code = JS_Eval(context, source, source_size, "<artifact>",
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    free(source);
    assert_false(JS_IsException(code));
    size_t size;
    uint8_t *data = JS_WriteObject(context, &size, code, JS_WRITE_OBJ_BYTECODE);
    assert_non_null(data);
    assert_int_equal(sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_BYTES,
        .as.bytes = {data, size}}, artifact), SULFUR_STATUS_SUCCESS);
    js_free(context, data);
    JS_FreeValue(context, code);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
}

typedef struct failing_host {
    sulfur_status status;
    sulfur_embed_diagnostic diagnostic;
} failing_host;

static sulfur_status fail_value(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)args;
    (void)count;
    (void)result;
    const failing_host *host = user;
    *diagnostic = host->diagnostic;
    return host->status;
}

static void test_broker_diagnostic(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
        SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "fail"};
    policy.grants = &grant;
    policy.grant_count = 1;
    sulfur_embed_sandbox_broker *broker = NULL;
    assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
    failing_host host = {.status = SULFUR_STATUS_INVALID_ARGUMENT, .diagnostic = {
        .kind = SULFUR_EMBED_ERROR_CONVERSION, .native_code = -42, .message = "bad input", .detail = "expected number"}};
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "fail",
        .as.function = {.call = fail_value, .user = &host}};
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, NULL, 0, SULFUR_EMBED_NULL),
        SULFUR_STATUS_SUCCESS);
    const sulfur_embed_value fields[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {"fail", 4}}, {.kind = SULFUR_EMBED_ARRAY}};
    const sulfur_embed_value call = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 2}};
    unsigned char request[256], reply[256];
    size_t size, written;
    assert_int_equal(sulfur_embed_sandbox_encode(&call, request, sizeof(request), &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_sandbox_broker_handle(request, size, reply, sizeof(reply), &written, broker),
        host.status);
    sulfur_embed_diagnostic diagnostic;
    embed_sandbox_call_failed("fail", host.status, reply, written, NULL, &diagnostic);
    assert_int_equal(diagnostic.kind, host.diagnostic.kind);
    assert_int_equal(diagnostic.native_code, host.diagnostic.native_code);
    assert_string_equal(diagnostic.message, host.diagnostic.message);
    assert_string_equal(diagnostic.detail, host.diagnostic.detail);

    assert_int_equal(sulfur_embed_sandbox_broker_handle(request, size, reply, written - 1, &written, broker),
        host.status);
    embed_sandbox_call_failed("fail", host.status, reply, written, NULL, &diagnostic);
    assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_RUNTIME);
    assert_int_equal(diagnostic.native_code, 0);
    assert_string_equal(diagnostic.message, host.diagnostic.message);
    assert_string_equal(diagnostic.detail, "");
    assert_int_equal(sulfur_embed_sandbox_broker_handle(request, size, reply, 1, &written, broker), host.status);
    assert_int_equal(written, 0);
    sulfur_embed_sandbox_broker_destroy(broker);
}

/* A broker whose failures carry a reply that is not a message. */
static sulfur_status malformed_broker(const void *request, size_t size, void *reply, size_t capacity,
    size_t *written, void *user)
{
    (void)request;
    (void)size;
    switch (*(const int *)user) {
    case 0:
        memset(reply, 0xff, 64);
        *written = 64;
        break;
    case 1:
        assert_int_equal(sulfur_embed_sandbox_encode(&(sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = 7},
            reply, capacity, written), SULFUR_STATUS_SUCCESS);
        break;
    case 2:
        assert_int_equal(sulfur_embed_sandbox_encode(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {"cut\0off", 7}}, reply, capacity, written), SULFUR_STATUS_SUCCESS);
        break;
    default: {
        char text[sizeof(((sulfur_embed_diagnostic *)0)->message)];
        memset(text, 'x', sizeof(text));
        assert_int_equal(sulfur_embed_sandbox_encode(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {text, sizeof(text)}}, reply, capacity, written), SULFUR_STATUS_SUCCESS);
        break;
    }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static size_t read_program(const char *path, unsigned char *data, size_t capacity)
{
    FILE *file = fopen(path, "rb");
    assert_non_null(file);
    const size_t size = fread(data, 1, capacity, file);
    assert_true(size > 0 && size < capacity);
    assert_int_equal(fclose(file), 0);
    return size;
}

static void expect_call_error(sulfur_sandbox *sandbox, const char *function, const char *expected)
{
    const sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = 1};
    const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {function, NULL, &argument, 1}};
    sulfur_embed_diagnostic diagnostic;
    assert_int_not_equal(script_request(sandbox, &call, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    if (strstr(diagnostic.message, expected) == NULL) {
        print_error("Expected \"%s\" in \"%s\"\n", expected, diagnostic.message);
    }
    assert_non_null(strstr(diagnostic.message, expected));
}

static void test_host_failure_messages(void **unused)
{
    (void)unused;
    const char *paths[] = {javascript_path, python_path, webassembly_path, java_path};
    const char *functions[] = {"invoke", "invoke", "through_host", "throughHost"};
    const char *programs[] = {
        "function invoke(value) { return test.double(value); }\n"
        "function repeat(count) { let text; for (let i = 0; i < count; ++i) {\n"
        "  try { test.double(i); } catch (error) { text = error.message; } }\n"
        "  return text; }\n",
        "def invoke(value):\n    return test.double(value)\n",
    };
    const char *artifacts[] = {workload_path, java_class_path};
    for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); ++i) {
        if (i == 3 && sulfur_sandbox_discover().landlock_abi < 8) {
            print_message("Java workers need Landlock ABI 8; host failure messages not checked for Java\n");
            continue;
        }
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
            SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
        const sulfur_execution_grant grants[] = {
            {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"},
            {.access = SULFUR_EXECUTION_MODULE, .name = "test"},
        };
        policy.grants = grants;
        policy.grant_count = sizeof(grants) / sizeof(*grants);
        if (i == 1) {
            policy.limits.memory_bytes = (size_t)1 << 30;
        }
        if (i == 3) {
            policy.limits.memory_bytes = (size_t)1536 << 20;
            policy.session.startup_wall_ns = 4000000000U;
            policy.session.startup_cpu_ns = 2000000000U;
            policy.session.cpu_ns.burst = 2000000000U;
        }
        sulfur_embed_sandbox_broker *broker = NULL;
        assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
        failing_host host = {.status = SULFUR_STATUS_INVALID_ARGUMENT};
        const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
            .as.function = {.call = fail_value, .user = &host}};
        const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
        assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
            SULFUR_STATUS_SUCCESS);
        sulfur_sandbox *sandbox = start_worker(paths[i], &policy);
        assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
            SULFUR_STATUS_SUCCESS);
        sulfur_embed_diagnostic diagnostic;
        if (i == 2) {
            sulfur_status operation;
            assert_int_equal(sulfur_embed_sandbox_export_wasm_import(sandbox, &binding, "(i)i"), SULFUR_STATUS_SUCCESS);
            assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
            assert_int_equal(sulfur_embed_sandbox_take_execution(sandbox, &operation, NULL, &diagnostic),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
        } else {
            assert_int_equal(script_request(sandbox, &(sulfur_embed_request){
                .operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {&binding, 1}}, NULL, &diagnostic),
                SULFUR_STATUS_SUCCESS);
        }
        unsigned char program[8192];
        sulfur_embed_request load = {.operation = SULFUR_EMBED_EVALUATE};
        if (i < 2) {
            load.as.evaluate.source = programs[i];
            load.as.evaluate.size = strlen(programs[i]);
        } else {
            load = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT,
                .as.artifact = {program, read_program(artifacts[i - 2], program, sizeof(program))}};
        }
        assert_int_equal(script_request(sandbox, &load, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);

        const char unknown[] = "entity_name: unknown domain 999";
        memcpy(host.diagnostic.message, unknown, sizeof(unknown));
        expect_call_error(sandbox, functions[i], unknown);
        /* The status does not change how the message travels, including the one that announces a larger result. */
        host.status = SULFUR_STATUS_INVALID_RANGE;
        host.diagnostic.kind = SULFUR_EMBED_ERROR_CONVERSION;
        expect_call_error(sandbox, functions[i], unknown);
        host.status = SULFUR_STATUS_INVALID_ARGUMENT;
        host.diagnostic.kind = SULFUR_EMBED_ERROR_NONE;
        const char invalid[] = "caf\xc3\xa9 \xff end \xe2\x82";
        memcpy(host.diagnostic.message, invalid, sizeof(invalid));
        expect_call_error(sandbox, functions[i], "caf\xc3\xa9 ? end ??");
        host.diagnostic.message[0] = '\0';
        expect_call_error(sandbox, functions[i], "Broker call failed for test.double (Invalid argument)");
        /* A host can fill the whole message without a terminator. */
        memset(host.diagnostic.message, 'x', sizeof(host.diagnostic.message));
        expect_call_error(sandbox, functions[i], "xxxxxxxxxxxxxxxx");

        if (i == 0) {
            /* Failures with long messages must not exhaust the output allowance of a script that handles them. */
            const sulfur_embed_value count = {.kind = SULFUR_EMBED_I64, .as.i64 = 1000};
            const sulfur_embed_request repeat = {.operation = SULFUR_EMBED_CALL,
                .as.call = {"repeat", NULL, &count, 1}};
            const uint64_t before = sulfur_sandbox_get_usage(sandbox).broker_response_bytes;
            sulfur_embed_value text = {0};
            assert_int_equal(script_request(sandbox, &repeat, &text, &diagnostic), SULFUR_STATUS_SUCCESS);
            assert_int_equal(text.kind, SULFUR_EMBED_STRING);
            assert_string_equal(text.as.string.data, "Broker call failed for test.double (Invalid argument)");
            sulfur_embed_value_release(&text);
            const uint64_t sent = sulfur_sandbox_get_usage(sandbox).broker_response_bytes - before;
            assert_true(sent > 0 && sent <= policy.session.output_bytes_per_request / 2);
        }
        for (int shape = 0; shape < 4; ++shape) {
            assert_int_equal(sulfur_sandbox_set_broker(sandbox, malformed_broker, &shape), SULFUR_STATUS_SUCCESS);
            expect_call_error(sandbox, functions[i], "Broker call failed for test.double (Invalid argument)");
        }
        sulfur_sandbox_destroy(sandbox);
        sulfur_embed_sandbox_broker_destroy(broker);
    }
}

static void test_portable_worker_values(void **unused)
{
    (void)unused;
    const char *paths[] = {javascript_path, python_path};
    const char *programs[] = {
        "function callHost() { return test.echo({amount: 42}).amount; }",
        "def callHost():\n    return test.echo({'amount': 42})['amount']\n",
    };
    for (size_t i = 0; i < 2; ++i) {
        sulfur_embed_value artifact = {0};
        compile_artifact(i == 1, &artifact);
        assert_int_equal(artifact.kind, SULFUR_EMBED_BYTES);
        assert_true(artifact.as.bytes.size > SULFUR_SANDBOX_PACKET_BYTES);
        char approved[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES];
        assert_int_equal(sulfur_embed_sandbox_artifact_policy_name(artifact.as.bytes.data, artifact.as.bytes.size, approved),
            SULFUR_STATUS_SUCCESS);
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default_with_lifetime(
            SULFUR_EXECUTION_GAME_MOD, SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
        if (i == 1) policy.limits.memory_bytes = (size_t)1 << 30;
        const sulfur_execution_grant grants[] = {{.access = SULFUR_EXECUTION_BINDING, .name = "test.echo"},
            {.access = SULFUR_EXECUTION_MODULE, .name = "test"}, {.access = SULFUR_EXECUTION_MODULE, .name = approved}};
        policy.grants = grants;
        policy.grant_count = sizeof(grants) / sizeof(grants[0]);
        sulfur_embed_sandbox_broker *broker;
        assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
        const sulfur_embed_value_kind kinds[] = {SULFUR_EMBED_MAP, SULFUR_EMBED_ARRAY};
        const sulfur_embed_signature signature = {.parameters = kinds, .count = 2,
            .result = SULFUR_EMBED_MAP, .optional_count = 1};
        const sulfur_embed_binding binding = {.space = "test", .name = "echo", .kind = SULFUR_EMBED_BIND_FUNCTION,
            .as.function.call = portable_binding};
        assert_int_equal(sulfur_embed_sandbox_broker_add_typed(broker, &binding, &signature), SULFUR_STATUS_SUCCESS);
        sulfur_sandbox *sandbox = start_worker(paths[i], &policy);
        assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker), SULFUR_STATUS_SUCCESS);
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_REGISTER_TYPED_BINDING,
            .as.typed_binding = {&binding, &signature}}, NULL, NULL), SULFUR_STATUS_SUCCESS);
        const size_t size = 3 * SULFUR_SANDBOX_PACKET_BYTES;
        char *source = malloc(size);
        assert_non_null(source);
        memset(source, ' ', size);
        const size_t used = strlen(programs[i]);
        memcpy(source + size - used, programs[i], used);
        source[size - used - 1] = '\n';
        sulfur_embed_diagnostic diagnostic;
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {.source = source, .size = size}}, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
        free(source);
        sulfur_embed_value result = {0};
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
            .as.call.name = "callHost"}, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.kind, SULFUR_EMBED_I64);
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
        const uint8_t unapproved[] = {1, 2, 3};
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT,
            .as.artifact = {unapproved, sizeof(unapproved)}}, NULL, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
        assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_POLICY);
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT,
            .as.artifact = {artifact.as.bytes.data, artifact.as.bytes.size}}, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
        sulfur_embed_value_release(&artifact);
        assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
            .as.call.name = "artifactAnswer"}, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.kind, SULFUR_EMBED_I64);
        assert_int_equal(result.as.i64, 43);
        sulfur_embed_value_release(&result);
        sulfur_sandbox_destroy(sandbox);
        sulfur_embed_sandbox_broker_destroy(broker);
    }
}

static sulfur_embed_value *nested_value(size_t depth)
{
    sulfur_embed_value *levels = calloc(depth + 1, sizeof(*levels));
    assert_non_null(levels);
    for (size_t i = 0; i < depth; ++i) {
        levels[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {&levels[i + 1], 1}};
    }
    levels[depth] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = 7};
    return levels;
}

static size_t nested_depth(const sulfur_embed_value *value)
{
    size_t depth = 0;
    for (; value->kind == SULFUR_EMBED_ARRAY && value->as.array.count == 1; value = value->as.array.items) {
        ++depth;
    }
    return depth;
}

static sulfur_status call_script(sulfur_sandbox *sandbox, const char *name, const sulfur_embed_value *argument,
    sulfur_embed_value *result)
{
    sulfur_embed_diagnostic diagnostic;
    return script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
        .as.call = {.name = name, .arguments = argument, .count = 1}}, result, &diagnostic);
}

static void test_large_sandbox_values(void **unused)
{
    (void)unused;
    enum {DEPTH = 10000, ITEMS = 20000};
    const char *paths[] = {javascript_path, python_path};
    const char *programs[] = {
        "function text(n) { return 'size'.repeat(n); }\n"
        "function deep(n) { let v = 7; for (let i = 0; i < n; ++i) v = [v]; return v; }\n"
        "function depth(v) { let d = 0; while (Array.isArray(v)) { v = v[0]; ++d; } return v === 7 ? d : -1; }\n"
        "function relay(n) {\n"
        "  const items = test.echo({items: Array.from({length: n}, (_, i) => i)}).items;\n"
        "  return items[n - 1] === n - 1 ? items.length : -1;\n"
        "}\n",
        "def text(n):\n    return 'size' * n\n"
        "def deep(n):\n    v = 7\n    for _ in range(n):\n        v = [v]\n    return v\n"
        "def depth(v):\n    d = 0\n    while isinstance(v, list):\n        v = v[0]\n        d += 1\n"
        "    return d if v == 7 else -1\n"
        "def relay(n):\n    items = test.echo({'items': list(range(n))})['items']\n"
        "    return len(items) if items[n - 1] == n - 1 else -1\n",
    };
    sulfur_embed_value *nested = nested_value(DEPTH);
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        for (size_t round = 0; round < 2; ++round) {
            sulfur_execution_policy policy;
            assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
            if (i == 1) {
                policy.limits.memory_bytes = (size_t)1 << 30;
            }
            if (round == 1) {
                /* The host, not the script, raises the X3D value and output budgets. */
                policy.limits.values = (sulfur_embed_value_limits){.max_depth = 2 * DEPTH};
                policy.session.output_bytes_per_request = 8U << 20;
                policy.session.output_bytes = (sulfur_execution_rate){64U << 20, 32U << 20};
                policy.session.request_cpu_ns = UINT64_C(1000000000);
            }
            const sulfur_execution_grant grants[] = {{.access = SULFUR_EXECUTION_BINDING, .name = "test.echo"},
                {.access = SULFUR_EXECUTION_MODULE, .name = "test"}};
            policy.grants = grants;
            policy.grant_count = sizeof(grants) / sizeof(grants[0]);
            sulfur_embed_sandbox_broker *broker;
            assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
            const sulfur_embed_value_kind kinds[] = {SULFUR_EMBED_MAP};
            const sulfur_embed_signature signature = {.parameters = kinds, .count = 1, .result = SULFUR_EMBED_MAP};
            const sulfur_embed_binding binding = {.space = "test", .name = "echo",
                .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function.call = portable_binding};
            assert_int_equal(sulfur_embed_sandbox_broker_add_typed(broker, &binding, &signature), SULFUR_STATUS_SUCCESS);
            sulfur_sandbox *sandbox = start_worker(paths[i], &policy);
            assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(script_request(sandbox, &(sulfur_embed_request){
                .operation = SULFUR_EMBED_REGISTER_TYPED_BINDING, .as.typed_binding = {&binding, &signature}},
                NULL, NULL), SULFUR_STATUS_SUCCESS);
            sulfur_embed_diagnostic diagnostic;
            assert_int_equal(script_request(sandbox, &(sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
                .as.evaluate = {.source = programs[i], .size = strlen(programs[i])}}, NULL, &diagnostic),
                SULFUR_STATUS_SUCCESS);

            /* A reply larger than a control packet travels through the reply payload buffer. */
            sulfur_embed_value count = {.kind = SULFUR_EMBED_I64, .as.i64 = 20000};
            sulfur_embed_value result = {0};
            assert_int_equal(call_script(sandbox, "text", &count, &result), SULFUR_STATUS_SUCCESS);
            assert_int_equal(result.kind, SULFUR_EMBED_STRING);
            assert_int_equal(result.as.string.size, 80000);
            assert_true(result.as.string.size > SULFUR_SANDBOX_PACKET_BYTES);
            sulfur_embed_value_release(&result);

            if (round == 0) {
                count.as.i64 = SULFUR_EXECUTION_SANDBOX_VALUE_DEPTH + 8;
                assert_int_equal(call_script(sandbox, "deep", &count, &result), SULFUR_STATUS_INVALID_RANGE);
                sulfur_embed_value_release(&result);
                assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &(sulfur_embed_request){
                    .operation = SULFUR_EMBED_CALL, .as.call = {.name = "depth", .arguments = nested, .count = 1}}),
                    SULFUR_STATUS_INVALID_RANGE);
                /* The default per-request output budget still bounds the reply size. */
                count.as.i64 = 80000;
                const sulfur_embed_value arguments = count;
                assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &(sulfur_embed_request){
                    .operation = SULFUR_EMBED_CALL, .as.call = {.name = "text", .arguments = &arguments, .count = 1}}),
                    SULFUR_STATUS_SUCCESS);
                /* expect_limit destroys the stopped worker. */
                expect_limit(sandbox, SULFUR_SANDBOX_PENDING, SULFUR_SANDBOX_OUTPUT_LIMIT, SULFUR_SANDBOX_SCOPE_PACKET);
                sandbox = NULL;
            } else {
                count.as.i64 = DEPTH;
                assert_int_equal(call_script(sandbox, "deep", &count, &result), SULFUR_STATUS_SUCCESS);
                assert_int_equal(nested_depth(&result), DEPTH);
                sulfur_embed_value_release(&result);
                assert_int_equal(call_script(sandbox, "depth", nested, &result), SULFUR_STATUS_SUCCESS);
                assert_int_equal(result.kind, SULFUR_EMBED_I64);
                assert_int_equal(result.as.i64, DEPTH);
                sulfur_embed_value_release(&result);
                /* Broker arguments and results larger than a packet use the payload transport too. */
                count.as.i64 = ITEMS;
                assert_int_equal(call_script(sandbox, "relay", &count, &result), SULFUR_STATUS_SUCCESS);
                assert_int_equal(result.kind, SULFUR_EMBED_I64);
                assert_int_equal(result.as.i64, ITEMS);
                count.as.i64 = 1000000;
                assert_int_equal(call_script(sandbox, "text", &count, &result), SULFUR_STATUS_SUCCESS);
                assert_int_equal(result.kind, SULFUR_EMBED_STRING);
                assert_int_equal(result.as.string.size, 4000000);
                sulfur_embed_value_release(&result);
                assert_true(sulfur_sandbox_get_usage(sandbox).broker_response_bytes > SULFUR_SANDBOX_PACKET_BYTES);
            }
            sulfur_sandbox_destroy(sandbox);
            sulfur_embed_sandbox_broker_destroy(broker);
        }
    }
    free(nested);
}

static sulfur_status wasm_double(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    assert_non_null(context);
    return double_value(NULL, object, args, count, result, diagnostic, user);
}

static void test_webassembly_default_instruction_limit(void **unused)
{
    (void)unused;
    FILE *file = fopen(workload_path, "rb");
    assert_non_null(file);
    unsigned char program[4096];
    const size_t size = fread(program, 1, sizeof(program), file);
    assert_true(size > 8 && size < sizeof(program));
    assert_int_equal(fclose(file), 0);
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(sulfur_embed_webassembly_adapter(), NULL, &context, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    size_t calls = 0;
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
        .as.function = {.call = wasm_double, .user = &calls}};
    assert_int_equal(sulfur_embed_webassembly_register_import(context, &binding, "(i)i"), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {program, size}};
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_SUCCESS);
    // Each iteration takes several instructions, so one call needs more than one million
    // and the repeated calls together need more than the ten million default.
    const sulfur_embed_value iterations = {.kind = SULFUR_EMBED_I64, .as.i64 = 500000};
    sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {.name = "count",
        .arguments = &iterations, .count = 1}};
    for (unsigned i = 0; i < 10; ++i) {
        sulfur_embed_value result = {0};
        assert_int_equal(sulfur_embed_execute(context, &call, &result), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.as.i64, iterations.as.i64);
        sulfur_embed_value_release(&result);
    }
    call.as.call.name = "spin";
    call.as.call.arguments = NULL;
    call.as.call.count = 0;
    assert_int_equal(sulfur_embed_execute(context, &call, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_non_null(strstr(sulfur_embed_last_diagnostic(context)->message, "instruction"));
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_webassembly(void **unused)
{
    (void)unused;
    FILE *file = fopen(workload_path, "rb");
    assert_non_null(file);
    unsigned char program[4096];
    const size_t size = fread(program, 1, sizeof(program), file);
    assert_true(size > 8 && size < sizeof(program));
    assert_int_equal(fclose(file), 0);
    const sulfur_embed_webassembly_configuration wasm_config = {.memory_pages = 2, .instruction_limit = 5000};
    const sulfur_embed_configuration config = {.adapter_config = &wasm_config};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(sulfur_embed_webassembly_adapter(), &config, &context, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    unsigned char artifact[] = {0, 'a', 'o', 't', 0, 0, 0, 0};
    sulfur_embed_request request = {.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {artifact, sizeof(artifact)}};
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    request.as.artifact.data = program;
    request.as.artifact.size = size;
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    size_t calls = 0;
    sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
        .as.function = {.call = wasm_double, .user = &calls}};
    assert_int_equal(sulfur_embed_webassembly_register_import(context, &binding, "(*)i"), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_webassembly_register_import(context, &binding, "(i)i"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_SUCCESS);
    const char data[] = "memory";
    char copy[sizeof(data)];
    assert_int_equal(sulfur_embed_webassembly_write_memory(context, 0, data, sizeof(data)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_webassembly_read_memory(context, 0, copy, sizeof(copy)), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(copy, data, sizeof(data));
    assert_int_equal(sulfur_embed_webassembly_read_memory(context, UINT32_MAX, copy, sizeof(copy)),
        SULFUR_STATUS_INVALID_RANGE);
    sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = 20};
    sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {.name = "through_host",
        .arguments = &argument, .count = 1}};
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_embed_execute(context, &call, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_I64);
    assert_int_equal(result.as.i64, 40);
    sulfur_embed_value_release(&result);
    call.as.call.name = "grow";
    assert_int_equal(sulfur_embed_execute(context, &call, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.as.i64, -1);
    sulfur_embed_value_release(&result);
    call.as.call.name = "spin";
    call.as.call.count = 0;
    assert_int_equal(sulfur_embed_execute(context, &call, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_non_null(strstr(sulfur_embed_last_diagnostic(context)->message, "instruction"));
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);

    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD, SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "test", .descendants = true},
        {.access = SULFUR_EXECUTION_MODULE, .name = "test"},
    };
    policy.grants = grants;
    policy.grant_count = sizeof(grants) / sizeof(*grants);
    sulfur_embed_sandbox_broker *broker = NULL;
    assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
    binding.as.function.call = double_value;
    const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
        SULFUR_STATUS_SUCCESS);
    sulfur_sandbox *sandbox = start_worker(webassembly_path, &policy);
    assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_sandbox_export_wasm_import(sandbox, &binding, "(i)i"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_REPLY);
    sulfur_status operation;
    sulfur_embed_diagnostic diagnostic;
    assert_int_equal(sulfur_embed_sandbox_take_execution(sandbox, &operation, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
    operation = script_request(sandbox, &request, NULL, &diagnostic);
    if (operation != SULFUR_STATUS_SUCCESS) {
        print_error("WebAssembly sandbox module: %s\n", diagnostic.message);
    }
    assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
    call.as.call.name = "through_host";
    call.as.call.count = 1;
    assert_int_equal(script_request(sandbox, &call, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.as.i64, 40);
    assert_int_equal(calls, 2);
    sulfur_embed_value_release(&result);
    call.as.call.name = "grow";
    argument.as.i64 = 1;
    assert_int_equal(script_request(sandbox, &call, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    const int64_t pages = result.as.i64;
    assert_true(pages >= 0);
    sulfur_embed_value_release(&result);
    argument.as.i64 = 0;
    assert_int_equal(script_request(sandbox, &call, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.as.i64, pages + 1);
    sulfur_embed_value_release(&result);
    sulfur_sandbox_destroy(sandbox);
    sulfur_embed_sandbox_broker_destroy(broker);
}

struct scheduled_context {
    sulfur_embed_context *context;
    sulfur_embed_request request;
    sulfur_status status;
    int64_t value;
};

static void execute_scheduled(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct scheduled_context *items = user;
    for (uint64_t i = first; i < end; ++i) {
        struct scheduled_context *entry = &items[i];
        entry->status = sulfur_embed_context_acquire_thread(entry->context);
        if (entry->status == SULFUR_STATUS_SUCCESS) {
            sulfur_embed_value result = {0};
            entry->status = sulfur_embed_execute(entry->context, &entry->request, &result);
            if (entry->status == SULFUR_STATUS_SUCCESS) {
                entry->status = sulfur_embed_value_to_i64(&result, &entry->value);
            }
            sulfur_embed_value_release(&result);
            const sulfur_status released = sulfur_embed_context_release_thread(entry->context);
            if (entry->status == SULFUR_STATUS_SUCCESS) entry->status = released;
        }
    }
}

static sulfur_status typed_binding(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)object;
    (void)diagnostic;
    const unsigned index = *(const unsigned *)user;
    assert_int_equal(count, 6);
    assert_int_equal(args[0].kind, SULFUR_EMBED_BOOL);
    assert_true(args[0].as.boolean);
    assert_int_equal(args[1].kind, SULFUR_EMBED_I64);
    assert_true(args[1].as.i64 == -4294967297LL);
    assert_float_equal(args[2].as.f64, 1.25, 1e-12);
    assert_int_equal(args[3].kind, SULFUR_EMBED_STRING);
    assert_int_equal(args[3].as.string.size, 5);
    assert_memory_equal(args[3].as.string.data, "café", 5);
    assert_int_equal(args[4].kind, SULFUR_EMBED_BYTES);
    assert_int_equal(args[4].as.bytes.size, 3);
    assert_memory_equal(args[4].as.bytes.data, ((const uint8_t[]){0,255,7}), 3);
    assert_int_equal(args[5].kind, SULFUR_EMBED_CALLABLE);
    assert_ptr_equal(args[5].as.runtime_object.context, context);
    static const uint8_t outputs[][3] = {{7,0,255}, {1,2,3}};
    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES, .as.bytes = {outputs[index], 3}};
    return SULFUR_STATUS_SUCCESS;
}

static void test_typed_dynamic_contexts(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_javascript_adapter(), sulfur_embed_python_adapter()};
    const char *valid[] = {
        "convert(true, -4294967297, 1.25, 'café', new Uint8Array([0,255,7]), x => x+3)",
        "convert(True, -4294967297, 1.25, 'café', bytes([0,255,7]), lambda x: x+3)",
    };
    const char *invalid[] = {
        "convert(1, -4294967297, 1.25, 'café', new Uint8Array([0,255,7]), x => x+3)",
        "convert(1, -4294967297, 1.25, 'café', bytes([0,255,7]), lambda x: x+3)",
    };
    const sulfur_embed_value_kind parameters[] = {SULFUR_EMBED_BOOL, SULFUR_EMBED_I64, SULFUR_EMBED_F64,
        SULFUR_EMBED_STRING, SULFUR_EMBED_BYTES, SULFUR_EMBED_CALLABLE};
    const sulfur_embed_signature signature = {.parameters = parameters, .count = 6, .result = SULFUR_EMBED_BYTES};
    unsigned contents = 0;
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "convert",
        .as.function = {.call = typed_binding, .user = &contents}};
    for (size_t i = 0; i < 2; ++i) {
        sulfur_embed_context *context = NULL;
        assert_int_equal(sulfur_embed_context_create(adapters[i], NULL, &context, NULL), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_register_typed_binding(context, &binding, &signature), SULFUR_STATUS_SUCCESS);
        const sulfur_embed_request good = {.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {valid[i], strlen(valid[i]), "typed", true}};
        sulfur_embed_value result = {0};
        assert_int_equal(sulfur_embed_execute(context, &good, &result), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.kind, SULFUR_EMBED_BYTES);
        assert_int_equal(result.as.bytes.size, 3);
        assert_memory_equal(result.as.bytes.data, ((const uint8_t[]){7, 0, 255}), 3);
        sulfur_embed_value_release(&result);
        const sulfur_embed_request bad = {.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {invalid[i], strlen(invalid[i]), "typed", true}};
        assert_int_not_equal(sulfur_embed_execute(context, &bad, NULL), SULFUR_STATUS_SUCCESS);
        assert_non_null(strstr(sulfur_embed_last_diagnostic(context)->message, "argument 1"));
        const char unpaired[] = "'\\ud800'";
        const sulfur_embed_request malformed = {.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {unpaired, sizeof(unpaired) - 1, "typed", true}};
        assert_int_not_equal(sulfur_embed_execute(context, &malformed, &result), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
    const sulfur_execution_policy policy = {.mode = SULFUR_EXECUTION_RESTRICTED, .unrestricted_module_imports = true};
    const sulfur_embed_configuration config = {.execution_policy = &policy};
    const sulfur_embed_adapter *unsupported[] = {sulfur_embed_python_adapter(), sulfur_embed_java_adapter()};
    for (size_t i = 0; i < 2; ++i) {
        sulfur_embed_context *context = NULL;
        sulfur_embed_diagnostic diagnostic;
        assert_int_equal(sulfur_embed_context_create(unsupported[i], &config, &context, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
        assert_null(context);
        assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_POLICY);
    }
}

static void test_typed_wasm_contexts(void **unused)
{
    (void)unused;
    char path[4096];
    assert_true(snprintf(path, sizeof(path), "%s/%s/examples/embed/typed_workload.wasm",
        getenv("TEST_SRCDIR"), getenv("TEST_WORKSPACE")) < (int)sizeof(path));
    FILE *file = fopen(path, "rb");
    assert_non_null(file);
    uint8_t program[8192];
    const size_t size = fread(program, 1, sizeof(program), file);
    assert_true(size > 8 && size < sizeof(program));
    assert_int_equal(fclose(file), 0);
    const sulfur_embed_request load = {.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {program, size}};
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_MODULE, .name = "engine", .descendants = true},
        {.access = SULFUR_EXECUTION_BINDING, .name = "engine.tools", .descendants = true},
    };
    sulfur_execution_policy policy = {.mode = SULFUR_EXECUTION_RESTRICTED, .grants = grants, .grant_count = 2,
        .limits.memory_bytes = 4U << 20};
    const sulfur_embed_configuration options = {.execution_policy = &policy, .require_concurrent_contexts = true};
    const sulfur_embed_value_kind parameters[] = {SULFUR_EMBED_BOOL, SULFUR_EMBED_I64, SULFUR_EMBED_F64,
        SULFUR_EMBED_STRING, SULFUR_EMBED_BYTES, SULFUR_EMBED_CALLABLE};
    const sulfur_embed_signature signature = {.parameters = parameters, .count = 6, .result = SULFUR_EMBED_BYTES};
    sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "convert", .space = "engine.tools",
        .as.function.call = typed_binding};
    const sulfur_embed_value_kind portable_types[] = {SULFUR_EMBED_MAP, SULFUR_EMBED_ARRAY};
    const sulfur_embed_signature portable_signature = {.parameters = portable_types, .count = 2,
        .result = SULFUR_EMBED_MAP, .optional_count = 1};
    const sulfur_embed_binding portable = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "portable", .space = "engine.tools",
        .as.function.call = portable_binding};
    const unsigned contents[] = {0, 1};
    sulfur_embed_value flag = {.kind = SULFUR_EMBED_I64, .as.i64 = 1};
    struct scheduled_context jobs[2] = {0};
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_embed_context_open("webassembly", &options, &jobs[i].context, NULL),
            SULFUR_STATUS_SUCCESS);
        assert_null(sulfur_embed_native(jobs[i].context));
        binding.as.function.user = (void *)&contents[i];
        assert_int_equal(sulfur_embed_register_typed_binding(jobs[i].context, &binding, &signature), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_register_typed_binding(jobs[i].context, &portable, &portable_signature),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_execute(jobs[i].context, &load, NULL), SULFUR_STATUS_SUCCESS);
        jobs[i].request = (sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
            .as.call = {"convert", NULL, &flag, 1}};
        assert_int_equal(sulfur_embed_context_release_thread(jobs[i].context), SULFUR_STATUS_SUCCESS);
    }
    (void)sulfur_scheduler_run_native(2, 1e8, execute_scheduled, jobs);
    assert_int_equal(jobs[0].status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(jobs[1].status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(jobs[0].value, 3);
    assert_int_equal(jobs[1].value, -1);
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_embed_context_acquire_thread(jobs[i].context), SULFUR_STATUS_SUCCESS);
        sulfur_embed_value good = {.kind = SULFUR_EMBED_I64, .as.i64 = 1}, result = {0};
        const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {"portable", NULL, &good, 1}};
        assert_int_equal(sulfur_embed_execute(jobs[i].context, &call, &result), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
        good.as.i64 = 0;
        assert_int_not_equal(sulfur_embed_execute(jobs[i].context, &call, NULL), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_embed_context_destroy(jobs[i].context), SULFUR_STATUS_SUCCESS);
    }
    policy.grants = grants + 1;
    policy.grant_count = 1;
    sulfur_embed_context *denied = NULL;
    assert_int_equal(sulfur_embed_context_create(sulfur_embed_webassembly_adapter(), &options, &denied, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(denied), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_register_typed_binding(denied, &binding, &signature), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_register_typed_binding(denied, &portable, &portable_signature), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_execute(denied, &load, NULL), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_last_diagnostic(denied)->kind, SULFUR_EMBED_ERROR_POLICY);
    assert_int_equal(sulfur_embed_context_destroy(denied), SULFUR_STATUS_SUCCESS);
}

static int start_java_context(void *user)
{
    sulfur_embed_context **context = user;
    const sulfur_embed_configuration config = {.require_concurrent_contexts = true};
    sulfur_status status = sulfur_embed_context_create(sulfur_embed_java_adapter(), &config, context, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_context_initialize(*context);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_context_release_thread(*context);
    if (status != SULFUR_STATUS_SUCCESS) (void)sulfur_embed_context_destroy(*context);
    return status;
}

static void test_java_contexts(void **unused)
{
    (void)unused;
    const sulfur_embed_configuration config = {.require_concurrent_contexts = true};
    struct scheduled_context jobs[2] = {0};
    thrd_t starter;
    int started;
    assert_int_equal(thrd_create(&starter, start_java_context, &jobs[0].context), thrd_success);
    assert_int_equal(thrd_join(starter, &started), thrd_success);
    assert_int_equal(started, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_acquire_thread(jobs[0].context), SULFUR_STATUS_SUCCESS);
    FILE *file = fopen(java_class_path, "rb");
    assert_non_null(file);
    uint8_t program[8192];
    const size_t size = fread(program, 1, sizeof(program), file);
    assert_true(size > 4 && size < sizeof(program));
    assert_int_equal(fclose(file), 0);
    const sulfur_embed_request load = {.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {program, size}};
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &load, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_load(java_class_path, &config, &jobs[1].context, NULL),
        SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 2; ++i) {
        jobs[i].request = (sulfur_embed_request){.operation = SULFUR_EMBED_CALL, .as.call.name = "nextCall"};
        assert_int_equal(sulfur_embed_context_release_thread(jobs[i].context), SULFUR_STATUS_SUCCESS);
    }
    (void)sulfur_scheduler_run_native(2, 1e8, execute_scheduled, jobs);
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(jobs[i].status, SULFUR_STATUS_SUCCESS);
        assert_int_equal(jobs[i].value, 1);
        assert_int_equal(sulfur_embed_context_acquire_thread(jobs[i].context), SULFUR_STATUS_SUCCESS);
    }
    sulfur_embed_value callback = {0};
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &(sulfur_embed_request){
        .operation = SULFUR_EMBED_CALL, .as.call.name = "callback"}, &callback), SULFUR_STATUS_SUCCESS);
    assert_int_equal(callback.kind, SULFUR_EMBED_CALLABLE);
    assert_int_equal(sulfur_embed_context_release_thread(jobs[0].context), SULFUR_STATUS_RESOURCE_BUSY);
    const sulfur_embed_value input = {.kind = SULFUR_EMBED_I64, .as.i64 = 5};
    const sulfur_embed_request invoke = {.operation = SULFUR_EMBED_CALL,
        .as.call = {NULL, &callback, &input, 1}};
    assert_int_equal(sulfur_embed_execute(jobs[1].context, &invoke, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &invoke, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.as.i64, 8);
    sulfur_embed_value_release(&result);
    sulfur_embed_value_release(&callback);
    const sulfur_embed_value_kind parameters[] = {SULFUR_EMBED_BOOL, SULFUR_EMBED_I64, SULFUR_EMBED_F64,
        SULFUR_EMBED_STRING, SULFUR_EMBED_BYTES, SULFUR_EMBED_CALLABLE};
    const sulfur_embed_signature signature = {.parameters = parameters, .count = 6, .result = SULFUR_EMBED_BYTES};
    unsigned contents = 0;
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "convert", .space = "engine.tools",
        .as.function = {.call = typed_binding, .user = &contents}};
    assert_int_equal(sulfur_embed_register_typed_binding(jobs[0].context, &binding, &signature), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &(sulfur_embed_request){
        .operation = SULFUR_EMBED_CALL, .as.call.name = "typedBinding"}, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_BYTES);
    assert_int_equal(result.as.bytes.size, 3);
    assert_memory_equal(result.as.bytes.data, ((const uint8_t[]){7, 0, 255}), 3);
    sulfur_embed_value_release(&result);
    const sulfur_embed_value large = {.kind = SULFUR_EMBED_U64, .as.u64 = UINT64_MAX};
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &(sulfur_embed_request){
        .operation = SULFUR_EMBED_CALL, .as.call = {"echo", NULL, &large, 1}}, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_U64);
    assert_true(result.as.u64 == UINT64_MAX);
    sulfur_embed_value_release(&result);
    const float samples[] = {.25f, .75f};
    const size_t shape[] = {2};
    const sulfur_embed_pair pair = {.key = "samples", .key_size = 7, .value = {.kind = SULFUR_EMBED_BUFFER,
        .as.buffer = {.data = (void *)samples, .size = sizeof(samples), .element = SULFUR_EMBED_F32_ELEMENT,
            .dimensions = 1, .shape = shape}}};
    const sulfur_embed_value map = {.kind = SULFUR_EMBED_MAP, .as.map = {&pair, 1}};
    assert_int_equal(sulfur_embed_execute(jobs[0].context, &(sulfur_embed_request){
        .operation = SULFUR_EMBED_CALL, .as.call = {"echo", NULL, &map, 1}}, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_MAP);
    assert_int_equal(result.as.map.count, 1);
    assert_int_equal(result.as.map.items[0].value.kind, SULFUR_EMBED_BUFFER);
    const sulfur_embed_buffer buffer = result.as.map.items[0].value.as.buffer;
    assert_int_equal(buffer.dimensions, 1);
    assert_int_equal(buffer.shape[0], 2);
    assert_memory_equal(buffer.data, samples, sizeof(samples));
    sulfur_embed_value_release(&result);
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_embed_context_destroy(jobs[i].context), SULFUR_STATUS_SUCCESS);
    }
}

static void test_value_budgets(void **unused)
{
    (void)unused;
    enum {COUNT = 5000};
    sulfur_embed_value *numbers = calloc(COUNT, sizeof(*numbers));
    assert_non_null(numbers);
    for (size_t i = 0; i < COUNT; ++i) {
        numbers[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = (int64_t)i};
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {numbers, COUNT}};
    sulfur_embed_value_limits limits;
    assert_int_equal(sulfur_embed_value_limits_default(&limits), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_configuration config = {.value_limits = &limits};
    for (size_t round = 0; round < 3; ++round) {
        limits.max_nodes = round == 0 ? SULFUR_EMBED_PORTABLE_MAX_NODES : round == 1 ? COUNT + 1 : COUNT;
        sulfur_embed_context *context = NULL;
        assert_int_equal(sulfur_embed_load(java_class_path, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
        sulfur_embed_value result = {0};
        const sulfur_status status = sulfur_embed_execute(context, &(sulfur_embed_request){
            .operation = SULFUR_EMBED_CALL, .as.call = {"echo", NULL, &array, 1}}, &result);
        if (round < 2) {
            assert_int_equal(status, SULFUR_STATUS_SUCCESS);
            assert_int_equal(result.kind, SULFUR_EMBED_ARRAY);
            assert_int_equal(result.as.array.count, COUNT);
            assert_int_equal(result.as.array.items[COUNT - 1].as.i64, COUNT - 1);
        } else {
            assert_int_equal(status, SULFUR_STATUS_INVALID_RANGE);
        }
        sulfur_embed_value_release(&result);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
    /* Java conversions walk deep values iteratively once the host raises the depth budget. */
    enum {DEPTH = 10000};
    sulfur_embed_value *nested = nested_value(DEPTH);
    for (size_t round = 0; round < 2; ++round) {
        assert_int_equal(sulfur_embed_value_limits_default(&limits), SULFUR_STATUS_SUCCESS);
        if (round == 1) {
            limits.max_depth = 2 * DEPTH;
        }
        sulfur_embed_context *context = NULL;
        assert_int_equal(sulfur_embed_load(java_class_path, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
        sulfur_embed_value result = {0};
        const sulfur_status status = sulfur_embed_execute(context, &(sulfur_embed_request){
            .operation = SULFUR_EMBED_CALL, .as.call = {"echo", NULL, nested, 1}}, &result);
        if (round == 0) {
            assert_int_equal(status, SULFUR_STATUS_INVALID_RANGE);
        } else {
            assert_int_equal(status, SULFUR_STATUS_SUCCESS);
            assert_int_equal(nested_depth(&result), DEPTH);
        }
        sulfur_embed_value_release(&result);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
    free(nested);

    const char *paths[] = {javascript_path, python_path};
    const char *programs[] = {"Array.from({length: 5000}, (_, i) => i)", "list(range(5000))"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        for (size_t round = 0; round < 2; ++round) {
            sulfur_execution_policy policy;
            assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
                SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
            assert_int_equal(policy.limits.values.max_nodes, SULFUR_EXECUTION_SANDBOX_VALUE_NODES);
            if (i == 1) {
                policy.limits.memory_bytes = (size_t)1 << 30;
            }
            if (round == 1) {
                policy.limits.values.max_nodes = COUNT + 16;
            }
            sulfur_sandbox *sandbox = start_worker(paths[i], &policy);
            sulfur_embed_request request = {.operation = SULFUR_EMBED_EVALUATE,
                .as.evaluate = {.source = programs[i], .size = strlen(programs[i]), .expression = true}};
            sulfur_embed_value result = {0};
            sulfur_embed_diagnostic diagnostic;
            const sulfur_status status = script_request(sandbox, &request, &result, &diagnostic);
            if (round == 0) {
                assert_int_equal(status, SULFUR_STATUS_INVALID_RANGE);
            } else {
                assert_int_equal(status, SULFUR_STATUS_SUCCESS);
                assert_int_equal(result.kind, SULFUR_EMBED_ARRAY);
                assert_int_equal(result.as.array.count, COUNT);
            }
            sulfur_embed_value_release(&result);
            request = (sulfur_embed_request){.operation = SULFUR_EMBED_WRITE,
                .as.variable = {.name = "budget", .value = &array}};
            assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &request),
                round == 0 ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_SUCCESS);
            sulfur_sandbox_destroy(sandbox);
        }
    }
    free(numbers);
}

static void test_java_host_failure(void **unused)
{
    (void)unused;
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_load(java_class_path, NULL, &context, NULL), SULFUR_STATUS_SUCCESS);
    failing_host host = {.status = SULFUR_STATUS_INVALID_ARGUMENT};
    const char message[] = "entity_name: unknown domain 999 caf\xc3\xa9 \xf0\x9f\x8c\x8b";
    memcpy(host.diagnostic.message, message, sizeof(message));
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
        .as.function = {.call = fail_value, .user = &host}};
    assert_int_equal(sulfur_embed_register_bindings(context, &binding, 1), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = 1};
    const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {"throughHost", NULL, &argument, 1}};
    assert_int_equal(sulfur_embed_execute(context, &call, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_string_equal(sulfur_embed_last_diagnostic(context)->message,
        "java.lang.SecurityException: entity_name: unknown domain 999 caf\xc3\xa9 \xf0\x9f\x8c\x8b");
    host.diagnostic.message[0] = '\0';
    assert_int_equal(sulfur_embed_execute(context, &call, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_string_equal(sulfur_embed_last_diagnostic(context)->message,
        "java.lang.SecurityException: Sulfur binding denied or invalid");
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_java(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD, SULFUR_EXECUTION_PERSISTENT, &policy), SULFUR_STATUS_SUCCESS);
    policy.limits.memory_bytes = (size_t)1536 << 20;
    policy.session.startup_wall_ns = 4000000000U;
    policy.session.startup_cpu_ns = 2000000000U;
    policy.session.cpu_ns.burst = 2000000000U;
    const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"};
    policy.grants = &grant;
    policy.grant_count = 1;
    if (sulfur_sandbox_discover().landlock_abi < 8) {
        sulfur_sandbox *unavailable = NULL;
        assert_int_equal(sulfur_sandbox_create(java_path, &policy, &unavailable, NULL), SULFUR_STATUS_SUCCESS);
        assert_int_equal(await(unavailable, SULFUR_SANDBOX_STARTING), SULFUR_SANDBOX_STOPPED);
        assert_int_equal(sulfur_sandbox_last_diagnostic(unavailable).failure, SULFUR_SANDBOX_LANDLOCK);
        sulfur_sandbox_destroy(unavailable);
        return;
    }
    sulfur_embed_sandbox_broker *broker = NULL;
    assert_int_equal(sulfur_embed_sandbox_broker_create(&policy, &broker), SULFUR_STATUS_SUCCESS);
    size_t calls = 0;
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "double", .space = "test",
        .as.function = {.call = double_value, .user = &calls}};
    const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
    assert_int_equal(sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64),
        SULFUR_STATUS_SUCCESS);
    sulfur_sandbox *sandbox = start_worker(java_path, &policy);
    assert_int_equal(sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker),
        SULFUR_STATUS_SUCCESS);
    sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {&binding, 1}};
    sulfur_embed_diagnostic diagnostic;
    assert_int_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_SUCCESS);
    const char *artifacts[] = {java_class_path, java_jar_path};
    const char *methods[] = {"throughHost", "Workload#throughHost"};
    for (size_t i = 0; i < 2; ++i) {
        unsigned char data[8192];
        FILE *file = fopen(artifacts[i], "rb");
        assert_non_null(file);
        const size_t size = fread(data, 1, sizeof(data), file);
        assert_true(size > 0 && size < sizeof(data));
        assert_int_equal(fclose(file), 0);
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {data, size}};
        sulfur_status operation = script_request(sandbox, &request, NULL, &diagnostic);
        if (operation != SULFUR_STATUS_SUCCESS) {
            print_error("Java load failed: %s\n", diagnostic.message);
        }
        assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
        const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 21};
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_CALL, .as.call = {methods[i], NULL, &value, 1}};
        sulfur_embed_value result = {0};
        operation = script_request(sandbox, &request, &result, &diagnostic);
        if (operation != SULFUR_STATUS_SUCCESS) {
            print_error("Java invocation failed: %s\n", diagnostic.message);
        }
        assert_int_equal(operation, SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.kind, SULFUR_EMBED_I64);
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
    }
    assert_int_equal(calls, 2);
    const sulfur_embed_value number = {.kind = SULFUR_EMBED_I64, .as.i64 = 8};
    const sulfur_embed_value arguments[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {"test", 4}},
        {.kind = SULFUR_EMBED_ARRAY, .as.array = {&number, 1}},
    };
    request = (sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
        .as.call = {"Workload#values", NULL, arguments, 2}};
    sulfur_embed_value result = {0};
    assert_int_equal(script_request(sandbox, &request, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_ARRAY);
    assert_int_equal(result.as.array.count, 3);
    assert_string_equal(result.as.array.items[0].as.string.data, "test");
    assert_int_equal(result.as.array.items[1].as.array.items[0].as.i64, 8);
    assert_true(result.as.array.items[2].as.boolean);
    sulfur_embed_value_release(&result);
    request.as.call.name = "Workload#fileDenied";
    request.as.call.count = 0;
    assert_int_equal(script_request(sandbox, &request, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_BOOL);
    assert_true(result.as.boolean);
    sulfur_embed_value_release(&result);
    request.as.call.name = "Workload#nextCall";
    for (int64_t count = 1; count <= 2; ++count) {
        assert_int_equal(script_request(sandbox, &request, &result, &diagnostic), SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.as.i64, count);
        sulfur_embed_value_release(&result);
    }
    request.as.call.name = "Workload#fail";
    assert_int_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_INVALID_PROGRAM);
    assert_non_null(strstr(diagnostic.message, "workload exception"));
    request.as.call.name = "Workload#spin";
    assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_STOPPED);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).failure, SULFUR_SANDBOX_CPU_TIMEOUT);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).scope, SULFUR_SANDBOX_SCOPE_REQUEST);
    sulfur_sandbox_destroy(sandbox);
    sulfur_embed_sandbox_broker_destroy(broker);
}

int main(void)
{
    const char *root = getenv("TEST_SRCDIR");
    const char *workspace = getenv("TEST_WORKSPACE");
    if (root == NULL || workspace == NULL ||
        snprintf(worker_path, sizeof(worker_path), "%s/%s/tests/integration/embed/sandbox_worker", root, workspace)
            >= (int)sizeof(worker_path) ||
        snprintf(denied_landlock_path,sizeof(denied_landlock_path),"%s/%s/tests/integration/embed/sandbox_worker_without_landlock",
            root,workspace) >= (int)sizeof(denied_landlock_path) ||
        snprintf(thread_worker_path,sizeof(thread_worker_path),"%s/%s/tests/integration/embed/sandbox_thread_worker",
            root,workspace) >= (int)sizeof(thread_worker_path) ||
        snprintf(javascript_path, sizeof(javascript_path), "%s/%s/sulfur_embed_javascript_worker", root, workspace)
            >= (int)sizeof(javascript_path) ||
        snprintf(python_path, sizeof(python_path), "%s/%s/sulfur_embed_python_worker", root, workspace)
            >= (int)sizeof(python_path) ||
        snprintf(webassembly_path, sizeof(webassembly_path), "%s/%s/sulfur_embed_webassembly_worker", root, workspace)
            >= (int)sizeof(webassembly_path) ||
        snprintf(workload_path, sizeof(workload_path), "%s/%s/examples/embed/workload.wasm", root, workspace)
            >= (int)sizeof(workload_path) ||
        snprintf(java_path, sizeof(java_path), "%s/%s/sulfur_embed_java_worker", root, workspace)
            >= (int)sizeof(java_path) ||
        snprintf(java_class_path, sizeof(java_class_path), "%s/%s/examples/embed/Workload.class", root, workspace)
            >= (int)sizeof(java_class_path) ||
        snprintf(java_jar_path, sizeof(java_jar_path), "%s/%s/examples/embed/workload.jar", root, workspace)
            >= (int)sizeof(java_jar_path)) {
        return 1;
    }
    const sulfur_sandbox_capabilities capabilities = sulfur_sandbox_discover();
    if (capabilities.landlock_abi < 3 || !capabilities.seccomp_filter || !capabilities.pidfd || getuid() == 0) {
        fprintf(stderr, "Sandbox tests require unprivileged Linux with Landlock, seccomp and pidfds\n");
        return 77;
    }
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_enforcement),
        cmocka_unit_test(test_final_packet_survives_exit),
        cmocka_unit_test(test_worker_failures), cmocka_unit_test(test_cancel_timeout_and_policy),
        cmocka_unit_test(test_bucket), cmocka_unit_test(test_persistent_requests),
        cmocka_unit_test(test_persistent_rate_and_output), cmocka_unit_test(test_persistent_timeouts),
        cmocka_unit_test(test_typed_broker), cmocka_unit_test(test_script_workers), cmocka_unit_test(test_sxi_worker),
        cmocka_unit_test(test_python_worker_imports), cmocka_unit_test(test_broker_diagnostic),
        cmocka_unit_test(test_host_failure_messages), cmocka_unit_test(test_portable_worker_values),
        cmocka_unit_test(test_webassembly), cmocka_unit_test(test_webassembly_default_instruction_limit),
        cmocka_unit_test(test_typed_wasm_contexts), cmocka_unit_test(test_typed_dynamic_contexts),
        cmocka_unit_test(test_java_contexts), cmocka_unit_test(test_java_host_failure),
        cmocka_unit_test(test_java),
        cmocka_unit_test(test_structured_interoperability), cmocka_unit_test(test_value_budgets),
        cmocka_unit_test(test_large_sandbox_values),
        /* Drains the output allowance shared by every worker in the process, so it runs last. */
        cmocka_unit_test(test_application_output_limit)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
