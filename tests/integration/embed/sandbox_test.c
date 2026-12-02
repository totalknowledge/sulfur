#define _GNU_SOURCE

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/sandbox.h>
#include <sulfur/embed/webassembly.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char worker_path[4096];
static char denied_landlock_path[4096];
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

static void test_enforcement(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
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

static void test_worker_failures(void **unused)
{
    (void)unused;
    const struct {char command; sulfur_sandbox_failure failure;} cases[] = {
        {'m', SULFUR_SANDBOX_PROTOCOL}, {'x', SULFUR_SANDBOX_WORKER_EXIT},
        {'i', SULFUR_SANDBOX_CPU_TIMEOUT}, {'e', SULFUR_SANDBOX_OUTPUT_LIMIT},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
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
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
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
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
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
        print_error("Worker operation %d stopped: %d (errno %d, code %d, signal %d)\n", request->operation,
            failure.failure, failure.system_error, failure.exit_code, failure.signal);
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
        "function invoke(values) { return test.double(values[0]); }",
        "def invoke(values):\n    return test.double(values[0])\n",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        sulfur_execution_policy policy;
        assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_GAME_MOD, &policy), SULFUR_STATUS_SUCCESS);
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
        assert_int_equal(calls, 1);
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

static sulfur_status wasm_double(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    assert_non_null(context);
    return double_value(NULL, object, args, count, result, diagnostic, user);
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
    const sulfur_embed_webassembly_config wasm_config = {.memory_pages = 2, .instruction_limit = 5000};
    const sulfur_embed_config config = {.adapter_config = &wasm_config};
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
    const sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = 20};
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
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_GAME_MOD, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grant = {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"};
    policy.grants = &grant;
    policy.grant_count = 1;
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
    sulfur_sandbox_destroy(sandbox);
    sulfur_embed_sandbox_broker_destroy(broker);
}

static void test_java(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_GAME_MOD, &policy), SULFUR_STATUS_SUCCESS);
    policy.limits.memory_bytes = (size_t)1536 << 20;
    policy.limits.wall_time_ns = 4000000000U;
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
    request.as.call.name = "Workload#fail";
    assert_int_equal(script_request(sandbox, &request, NULL, &diagnostic), SULFUR_STATUS_INVALID_PROGRAM);
    assert_non_null(strstr(diagnostic.message, "workload exception"));
    request.as.call.name = "Workload#spin";
    assert_int_equal(sulfur_embed_sandbox_submit_request(sandbox, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(await(sandbox, SULFUR_SANDBOX_PENDING), SULFUR_SANDBOX_STOPPED);
    assert_int_equal(sulfur_sandbox_last_diagnostic(sandbox).signal, 9);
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
        cmocka_unit_test(test_worker_failures), cmocka_unit_test(test_cancel_timeout_and_policy),
        cmocka_unit_test(test_typed_broker), cmocka_unit_test(test_script_workers), cmocka_unit_test(test_webassembly),
        cmocka_unit_test(test_java)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
