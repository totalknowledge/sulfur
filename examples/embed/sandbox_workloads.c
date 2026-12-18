#define _XOPEN_SOURCE 700

#include "sandbox_workloads.h"

#include <sulfur/embed/sandbox.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct workload {
    const char *name, *worker, *source, *artifact, *add, *callback, *spin, *sequence;
} workload;

static const workload workloads[] = {
    {"QuickJS", "sulfur_embed_javascript_worker",
        "function add(a,b){return a+b;} function through_host(x){return test.double([x][0]);}"
        "function spin(){while(true){}} function sequence(n){return Array.from({length:n},(_,i)=>i);}",
        NULL, "add", "through_host", "spin", "sequence"},
    {"CPython", "sulfur_embed_python_worker",
        "def add(a,b): return a+b\ndef through_host(x): return test.double([x][0])\ndef spin():\n    while True: pass\n"
        "def sequence(n): return list(range(n))\n",
        NULL, "add", "through_host", "spin", "sequence"},
    {"WebAssembly", "sulfur_embed_webassembly_worker", NULL, "examples/embed/workload.wasm", "add", "through_host", "spin",
        NULL},
    {"Java", "sulfur_embed_java_worker", NULL, "examples/embed/workload.jar", "Workload#add", "Workload#throughHost",
        "Workload#spin", NULL},
};

static const sulfur_event_type sum_event = {.size = sizeof(int64_t)};

static sulfur_event_flow record(const void *data, void *user)
{
    *(int64_t *)user = *(const int64_t *)data;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status twice(sulfur_embed_context *context, void *object, const sulfur_embed_value *arguments,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)diagnostic;
    if (count != 1 || arguments[0].as.i64 < INT64_MIN / 2 || arguments[0].as.i64 > INT64_MAX / 2) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = arguments[0].as.i64 * 2};
    return user != NULL ? sulfur_event_enqueue(user, &sum_event, &result->as.i64) : SULFUR_STATUS_SUCCESS;
}

static uint64_t now(void)
{
    struct timespec time = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static void observe(sulfur_sandbox *sandbox, sulfur_sandbox_state state, void *user)
{
    (void)sandbox;
    *(sulfur_sandbox_state *)user = state;
}

static bool wait_state(sulfur_event_loop *loop, const sulfur_sandbox_state *state, sulfur_sandbox_state wanted)
{
    const uint64_t started = now();
    while (*state != wanted && *state != SULFUR_SANDBOX_STOPPED && now() - started < UINT64_C(5000000000)) {
        if (sulfur_event_loop_wait_timeout(loop, UINT64_C(250000000)) != SULFUR_STATUS_SUCCESS) {
            return false;
        }
    }
    return *state == wanted;
}

static bool transfer(sulfur_sandbox *sandbox, sulfur_event_loop *loop, sulfur_sandbox_state *state,
    const sulfur_embed_request *request, sulfur_status *operation, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic)
{
    *state = SULFUR_SANDBOX_PENDING;
    return sulfur_embed_sandbox_submit_request(sandbox, request) == SULFUR_STATUS_SUCCESS &&
        wait_state(loop, state, SULFUR_SANDBOX_REPLY) &&
        sulfur_embed_sandbox_take_execution(sandbox, operation, result, diagnostic) == SULFUR_STATUS_SUCCESS;
}

static bool load(const workload *demo, const char *runfiles, sulfur_sandbox *sandbox, sulfur_event_loop *loop,
    sulfur_sandbox_state *state, sulfur_embed_diagnostic *diagnostic)
{
    sulfur_embed_request request;
    unsigned char *artifact = NULL;
    if (demo->artifact == NULL) {
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {demo->source, strlen(demo->source), demo->name, false}};
    } else {
        char path[PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", runfiles, demo->artifact) >= (int)sizeof(path)) {
            return false;
        }
        FILE *file = fopen(path, "rb");
        if (file == NULL) {
            return false;
        }
        /* Artifacts of any size within the policy's encoded-byte budget travel as one request. */
        const long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
        artifact = length > 0 && fseek(file, 0, SEEK_SET) == 0 ? malloc((size_t)length) : NULL;
        const size_t size = artifact != NULL ? fread(artifact, 1, (size_t)length, file) : 0;
        fclose(file);
        if (size == 0 || size != (size_t)length) {
            free(artifact);
            return false;
        }
        request = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {artifact, size}};
    }
    sulfur_status operation;
    const bool loaded = transfer(sandbox, loop, state, &request, &operation, NULL, diagnostic) &&
        operation == SULFUR_STATUS_SUCCESS;
    free(artifact);
    return loaded;
}

static bool run(const workload *demo, const char *runfiles, sulfur_event_context *events,
    sulfur_event_loop *loop, int64_t *reported, bool benchmark)
{
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", runfiles, demo->worker) >= (int)sizeof(path)) {
        return false;
    }
    sulfur_execution_policy policy;
    sulfur_execution_policy_default(SULFUR_EXECUTION_GAME_MOD, &policy);
    policy.limits.memory_bytes = (size_t)1536 << 20;
    policy.limits.cpu_time_ns = benchmark ? UINT64_C(6000000000) : UINT64_C(700000000);
    policy.limits.wall_time_ns = UINT64_C(15000000000);
    policy.limits.output_bytes = 64U << 20;
    policy.limits.events = 4096;
    /* The game mod defaults cap values at 4,096 nodes and 32 levels. This trusted host raises them to Sulfur's
     * common budgets; zero selects each default. The worker receives them at launch, so a mod cannot raise them. */
    policy.limits.values = (sulfur_embed_value_limits){0};
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"},
        {.access = SULFUR_EXECUTION_MODULE, .name = "test"},
    };
    policy.grants = grants;
    policy.grant_count = sizeof(grants) / sizeof(*grants);
    sulfur_sandbox *sandbox = NULL;
    sulfur_sandbox_diagnostic sandbox_error = {0};
    sulfur_embed_diagnostic script_error = {0};
    const uint64_t started = now();
    sulfur_status status = sulfur_sandbox_create(path, &policy, &sandbox, &sandbox_error);
    sulfur_sandbox_state observed = SULFUR_SANDBOX_STARTING;
    bool ok = status == SULFUR_STATUS_SUCCESS &&
        sulfur_sandbox_attach(sandbox, loop, observe, &observed) == SULFUR_STATUS_SUCCESS &&
        wait_state(loop, &observed, SULFUR_SANDBOX_IDLE);
    const uint64_t startup_ns = now() - started;
    const sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .space = "test", .name = "double",
        .as.function = {twice, benchmark ? NULL : events}};
    const sulfur_embed_value_kind types[] = {SULFUR_EMBED_I64};
    sulfur_embed_sandbox_broker *broker = NULL;
    ok = ok && sulfur_embed_sandbox_broker_create(&policy, &broker) == SULFUR_STATUS_SUCCESS &&
        sulfur_embed_sandbox_broker_add(broker, &binding, types, 1, SULFUR_EMBED_I64) == SULFUR_STATUS_SUCCESS &&
        sulfur_sandbox_set_broker(sandbox, sulfur_embed_sandbox_broker_handle, broker) == SULFUR_STATUS_SUCCESS;
    sulfur_status operation;
    if (ok && strcmp(demo->name, "WebAssembly") == 0) {
        observed = SULFUR_SANDBOX_PENDING;
        ok = sulfur_embed_sandbox_export_wasm_import(sandbox, &binding, "(i)i") == SULFUR_STATUS_SUCCESS &&
            wait_state(loop, &observed, SULFUR_SANDBOX_REPLY) &&
            sulfur_embed_sandbox_take_execution(sandbox, &operation, NULL, &script_error) == SULFUR_STATUS_SUCCESS &&
            operation == SULFUR_STATUS_SUCCESS;
    } else if (ok) {
        const sulfur_embed_request register_binding = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
            .as.bind = {&binding, 1}};
        ok = transfer(sandbox, loop, &observed, &register_binding, &operation, NULL, &script_error) &&
            operation == SULFUR_STATUS_SUCCESS;
    }
    ok = ok && load(demo, runfiles, sandbox, loop, &observed, &script_error);
    const sulfur_embed_value numbers[] = {
        {.kind = SULFUR_EMBED_I64, .as.i64 = 21}, {.kind = SULFUR_EMBED_I64, .as.i64 = 21},
    };
    const size_t iterations = benchmark ? 2000 : 1;
    const char *names[] = {demo->add, demo->callback};
    double call_ns[2];
    for (size_t method = 0; method < 2 && ok; ++method) {
        const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {names[method], NULL, numbers, 2 - method}};
        const uint64_t time = now();
        for (size_t i = 0; i < iterations && ok; ++i) {
            sulfur_embed_value result = {0};
            ok = transfer(sandbox, loop, &observed, &call, &operation, &result, &script_error) &&
                operation == SULFUR_STATUS_SUCCESS && result.kind == SULFUR_EMBED_I64 && result.as.i64 == 42;
            sulfur_embed_value_release(&result);
        }
        call_ns[method] = (double)(now() - time) / (double)iterations;
    }
    if (ok && !benchmark && demo->sequence != NULL) {
        /* A reply far larger than one 64 KiB control packet, within the policy's value and output budgets. */
        enum { SEQUENCE = 100000 };
        const sulfur_embed_value count = {.kind = SULFUR_EMBED_I64, .as.i64 = SEQUENCE};
        const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {demo->sequence, NULL, &count, 1}};
        sulfur_embed_value result = {0};
        ok = transfer(sandbox, loop, &observed, &call, &operation, &result, &script_error) &&
            operation == SULFUR_STATUS_SUCCESS && result.kind == SULFUR_EMBED_ARRAY &&
            result.as.array.count == SEQUENCE && result.as.array.items[SEQUENCE - 1].as.i64 == SEQUENCE - 1;
        sulfur_embed_value_release(&result);
        if (ok) {
            printf("%s sandbox returned a %d-element array under host-configured value budgets\n", demo->name,
                SEQUENCE);
        }
    }
    if (ok && benchmark) {
        const uint64_t time = now();
        for (size_t i = 0; i < iterations && ok; ++i) {
            sulfur_sandbox_reply reply;
            observed = SULFUR_SANDBOX_PENDING;
            ok = sulfur_sandbox_submit(sandbox, NULL, 0) == SULFUR_STATUS_SUCCESS &&
                wait_state(loop, &observed, SULFUR_SANDBOX_REPLY) &&
                sulfur_sandbox_take_reply(sandbox, &reply) == SULFUR_STATUS_SUCCESS &&
                reply.status == SULFUR_STATUS_SUCCESS && reply.size == 0;
        }
        if (ok) {
            printf("%s sandbox  startup %.3f ms  empty IPC %.0f ns  call %.0f ns  broker call %.0f ns\n",
                demo->name, (double)startup_ns / 1e6, (double)(now() - time) / (double)iterations, call_ns[0], call_ns[1]);
        }
    } else if (ok) {
        ok = sulfur_event_loop_dispatch(loop, 0, NULL) == SULFUR_STATUS_SUCCESS && *reported == 42;
        const sulfur_embed_request invalid = {.operation = SULFUR_EMBED_CALL, .as.call.name = "missing_workload_method"};
        ok = ok && transfer(sandbox, loop, &observed, &invalid, &operation, NULL, &script_error) &&
            operation != SULFUR_STATUS_SUCCESS;
        if (ok) {
            printf("%s sandbox returned 42, delivered the host event and reported an invalid call\n", demo->name);
        }
        const sulfur_embed_request spin = {.operation = SULFUR_EMBED_CALL, .as.call.name = demo->spin};
        if (ok && strcmp(demo->name, "WebAssembly") == 0) {
            ok = transfer(sandbox, loop, &observed, &spin, &operation, NULL, &script_error) &&
                operation != SULFUR_STATUS_SUCCESS;
            sulfur_sandbox_cancel(sandbox);
            ok = ok && sulfur_sandbox_last_diagnostic(sandbox).failure == SULFUR_SANDBOX_CANCELLED;
            if (ok) {
                puts("WebAssembly instruction meter stopped the loop, then the host cancelled the worker");
            }
        } else if (ok) {
            observed = SULFUR_SANDBOX_PENDING;
            ok = sulfur_embed_sandbox_submit_request(sandbox, &spin) == SULFUR_STATUS_SUCCESS &&
                wait_state(loop, &observed, SULFUR_SANDBOX_STOPPED) &&
                sulfur_sandbox_last_diagnostic(sandbox).failure == SULFUR_SANDBOX_CPU_TIMEOUT;
            if (ok) {
                printf("%s worker stopped at its CPU budget\n", demo->name);
            }
        }
    }
    if (!ok) {
        sandbox_error = sandbox == NULL ? sandbox_error : sulfur_sandbox_last_diagnostic(sandbox);
        fprintf(stderr, "%s sandbox unavailable or failed (%d, %d, signal %d) %s\n",
            demo->name, sandbox_error.failure, sandbox_error.system_error, sandbox_error.signal, script_error.message);
    }
    sulfur_sandbox_destroy(sandbox);
    sulfur_embed_sandbox_broker_destroy(broker);
    return ok || sandbox_error.failure == SULFUR_SANDBOX_LANDLOCK ||
        sandbox_error.failure == SULFUR_SANDBOX_SECCOMP || sandbox_error.failure == SULFUR_SANDBOX_PRIVILEGES;
}

int sulfur_embed_sandbox_workloads(const char *executable, bool benchmark)
{
    char path[PATH_MAX], runfiles[PATH_MAX];
    if (realpath(executable, path) == NULL ||
        snprintf(runfiles, sizeof(runfiles), "%s.runfiles/_main", path) >= (int)sizeof(runfiles)) {
        return 1;
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    int64_t reported = 0;
    sulfur_event_subscription subscription;
    bool ok = sulfur_event_context_create(NULL, &events) == SULFUR_STATUS_SUCCESS &&
        sulfur_event_loop_create(events, NULL, &loop) == SULFUR_STATUS_SUCCESS &&
        sulfur_event_on(events, &sum_event, 0, record, &reported, &subscription) == SULFUR_STATUS_SUCCESS;
    if (ok && !benchmark) {
        sulfur_execution_policy policy;
        sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy);
        sulfur_execution_grant denied = {.access = SULFUR_EXECUTION_FILE_READ, .name = "/etc/passwd"};
        policy.grants = &denied;
        policy.grant_count = 1;
        sulfur_sandbox *sandbox = NULL;
        sulfur_sandbox_diagnostic diagnostic;
        const bool deny_file = sulfur_sandbox_create(path, &policy, &sandbox, &diagnostic) == SULFUR_STATUS_UNSUPPORTED &&
            diagnostic.failure == SULFUR_SANDBOX_POLICY;
        denied = (sulfur_execution_grant){.access = SULFUR_EXECUTION_NETWORK_CONNECT, .name = "localhost:80"};
        const bool deny_net = sulfur_sandbox_create(path, &policy, &sandbox, &diagnostic) == SULFUR_STATUS_UNSUPPORTED &&
            diagnostic.failure == SULFUR_SANDBOX_POLICY;
        ok = deny_file && deny_net;
        if (ok) {
            puts("Direct file and network access require a broker capability");
        }
    }
    for (size_t i = 0; i < sizeof(workloads) / sizeof(workloads[0]) && loop != NULL; ++i) {
        reported = 0;
        ok = run(&workloads[i], runfiles, events, loop, &reported, benchmark) && ok;
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    return ok ? 0 : 1;
}
