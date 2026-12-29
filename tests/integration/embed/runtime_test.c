#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/runtime.h>

#include <string.h>

typedef struct observations {
    size_t events;
    size_t timers;
    size_t hooks;
    size_t jobs;
} observations;

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config,
                             void **state, sulfur_embed_diagnostic *diagnostic)
{
    (void)context;
    (void)diagnostic;
    *state = config->policy_user;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status initialize(void *state, sulfur_embed_diagnostic *diagnostic)
{
    (void)state;
    (void)diagnostic;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy(void *state)
{
    (void)state;
}

static sulfur_status execute(void *state, const sulfur_embed_request *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    (void)result;
    (void)diagnostic;
    observations *observed = state;
    if (request->operation == SULFUR_EMBED_PROCESS_TASKS) {
        assert_int_equal(request->as.tasks.limit, 4U);
        ++observed->jobs;
    } else if (request->as.call.count == 0U) {
        ++observed->timers;
    } else if (request->as.call.arguments[0].kind == SULFUR_EMBED_MAP) {
        assert_int_equal(request->as.call.arguments[0].as.map.items[0].value.as.u64, SULFUR_RUNTIME_UPDATE);
        ++observed->hooks;
    } else {
        const sulfur_embed_value *argument = request->as.call.arguments;
        assert_int_equal(argument->kind, SULFUR_EMBED_BYTES);
        assert_int_equal(argument->as.bytes.size, sizeof(int));
        assert_int_equal(*(const int *)argument->as.bytes.data, 37);
        ++observed->events;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_callbacks(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter adapter = {
        .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter),
        .name = "stub", .version = "1",
        .capabilities = SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL) |
            SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_PROCESS_TASKS),
        .create = create, .initialize = initialize, .destroy = destroy, .execute = execute,
    };
    observations observed = {0};
    sulfur_embed_configuration config = {.policy_user = &observed};
    sulfur_embed_context *context = NULL;
    sulfur_runtime *runtime = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_runtime_configuration runtime_config = {.mode = SULFUR_RUNTIME_MANUAL};
    assert_int_equal(sulfur_runtime_create(&runtime_config, &runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_get_events(runtime, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_get_event_loop(runtime, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    const sulfur_event_type type = {.size = sizeof(int)};
    const int data = 37;
    const sulfur_embed_value payload = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {&data, sizeof(data)}};
    const sulfur_embed_callback callback = {.function = {.kind = SULFUR_EMBED_STRING, .as.string = {"run", 3U}}};
    sulfur_embed_registration event = 0U, timer = 0U, hook = 0U, jobs = 0U;
    assert_int_equal(sulfur_embed_event_on(context, events, &type, 0, &callback, NULL, &event), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_timer_add(context, loop, 0U, false, &callback, &timer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_hook_add(context, runtime, SULFUR_RUNTIME_UPDATE, 0, &callback, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_jobs_add(context, runtime, SULFUR_RUNTIME_END_TICK, 0, 4U, &jobs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_event_send(context, events, &type, &payload, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_event_send(context, events, &type, &payload, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.events, 2U);
    assert_int_equal(observed.timers, 1U);
    assert_int_equal(observed.hooks, 1U);
    assert_int_equal(observed.jobs, 1U);
    assert_int_equal(sulfur_embed_registration_remove(context, hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_timer_add(context, loop, 0U, false, &callback, &timer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_emit(events, &type, &data), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.events, 2U);
    assert_int_equal(observed.timers, 1U);
    assert_int_equal(observed.hooks, 1U);
    assert_int_equal(observed.jobs, 1U);
    sulfur_runtime_destroy(runtime);
}

typedef struct bridge_test {
    sulfur_sxi_scope *scope;
    sulfur_sxi_diagnostics diagnostics;
    uint64_t now, generation;
    size_t deliveries, count, starts, cancellations;
    sulfur_sxi_state state;
    int64_t value;
    bool busy, write_back, fail_start;
} bridge_test;

static uint64_t bridge_clock(void *user)
{
    return ((bridge_test *)user)->now;
}

static bool authorize(const char *origin, const char *name, void *user)
{
    (void)user;
    return strcmp(origin, "scene-a") == 0 && strcmp(name, "private") != 0;
}

static void diagnose(const sulfur_sxi_diagnostics *changes, void *user)
{
    bridge_test *test = user;
    test->diagnostics = *changes;
}

static sulfur_status submit(const sulfur_embed_request *request, void *user)
{
    bridge_test *test = user;
    assert_int_equal(request->operation, SULFUR_EMBED_CALL);
    assert_string_equal(request->as.call.name, "sxi_receive");
    assert_int_equal(request->as.call.count, 1);
    const sulfur_embed_value *batch = request->as.call.arguments;
    assert_int_equal(batch->kind, SULFUR_EMBED_ARRAY);
    if (test->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    ++test->deliveries;
    test->count = batch->as.array.count;
    const sulfur_embed_pair *fields = batch->as.array.items[0].as.map.items;
    test->state = fields[1].value.as.u64;
    test->generation = fields[2].value.as.u64;
    test->value = fields[3].value.as.i64;
    assert_int_equal(sulfur_sxi_scope_destroy(test->scope), SULFUR_STATUS_RESOURCE_BUSY);
    if (test->write_back) {
        test->write_back = false;
        const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 901};
        assert_int_equal(sulfur_sxi_publish(test->scope, 0, &value), SULFUR_STATUS_SUCCESS);
        assert_int_equal(fields[3].value.as.i64, test->value);
        assert_int_equal(sulfur_sxi_release(test->scope, fields[0].value.as.u64), SULFUR_STATUS_SUCCESS);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status start_request(sulfur_sxi_scope *scope, sulfur_sxi_handle token,
    const sulfur_embed_value *argument, void *user)
{
    bridge_test *test = user;
    assert_ptr_equal(scope, test->scope);
    assert_true(token != 0);
    assert_string_equal(argument->as.string.data, "asset");
    ++test->starts;
    return test->fail_start ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_SUCCESS;
}

static void cancel_request(sulfur_sxi_handle token, void *user)
{
    bridge_test *test = user;
    assert_true(token != 0);
    ++test->cancellations;
}

static void test_sxi(void **unused)
{
    (void)unused;
    bridge_test test = {0};
    sulfur_runtime *runtime = NULL;
    const sulfur_runtime_configuration runtime_config = {.mode = SULFUR_RUNTIME_MANUAL,
        .clock = bridge_clock, .clock_user = &test};
    assert_int_equal(sulfur_runtime_create(&runtime_config, &runtime), SULFUR_STATUS_SUCCESS);
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    const sulfur_execution_grant grants[] = {
        {SULFUR_EXECUTION_BINDING, "sxi", 0, false},
        {SULFUR_EXECUTION_BINDING, "Ball.translation", 0, false},
        {SULFUR_EXECUTION_BINDING, "private", 0, false},
        {SULFUR_EXECUTION_BINDING, "load", 0, false},
    };
    const sulfur_sxi_endpoint endpoints[] = {
        {.name = "Ball.translation"}, {.name = "private"}, {.name = "ungranted"},
        {"load", start_request, cancel_request, &test},
    };
    sulfur_sxi_configuration config = {.origin = "scene-a", .endpoints = endpoints, .endpoint_count = 4,
        .authorize = authorize, .diagnose = diagnose, .user = &test, .capacity = 2,
        .timeout_nanoseconds = 10, .sandbox_policy = &policy, .submit = submit};
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &test.scope), SULFUR_STATUS_UNSUPPORTED);
    policy.grants = grants;
    policy.grant_count = 4;
    policy.limits.resources = 1;
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &test.scope), SULFUR_STATUS_INVALID_RANGE);
    policy.limits.resources = 2;
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &test.scope), SULFUR_STATUS_SUCCESS);
    sulfur_sxi_scope *scope = test.scope;
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);
    sulfur_sxi_handle first, second, request;
    assert_int_equal(sulfur_sxi_subscribe(scope, "private", &first), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_sxi_subscribe(scope, "ungranted", &first), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_sxi_subscribe(scope, endpoints[0].name, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_subscribe(scope, endpoints[0].name, &second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_subscribe(scope, endpoints[0].name, &request), SULFUR_STATUS_RESOURCE_BUSY);
    const sulfur_embed_value unsafe = {.kind = SULFUR_EMBED_CALLABLE};
    assert_int_equal(sulfur_sxi_publish(scope, 0, &unsafe), SULFUR_STATUS_INVALID_ARGUMENT);
    for (int i = 1; i <= 900; ++i) {
        const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = i};
        assert_int_equal(sulfur_sxi_publish(scope, 0, &value), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(test.deliveries, 0);
    test.busy = true;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.diagnostics.coalesced, 899);
    assert_int_equal(test.diagnostics.denied, 2);
    assert_int_equal(test.diagnostics.dropped, 2);
    assert_int_equal(test.deliveries, 0);
    test.busy = false;
    test.write_back = true;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.count, 2);
    assert_int_equal(test.state, SULFUR_SXI_CHANGED);
    assert_int_equal(test.generation, 900);
    assert_int_equal(test.value, 900);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.count, 1);
    assert_int_equal(test.generation, 901);
    assert_int_equal(test.value, 901);
    assert_int_equal(sulfur_sxi_release(scope, first), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_sxi_release(scope, second), SULFUR_STATUS_SUCCESS);

    char name[] = "asset";
    sulfur_embed_value argument = {.kind = SULFUR_EMBED_STRING, .as.string = {name, 5}};
    const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 42};
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    name[0] = 'X';
    assert_int_equal(test.starts, 0);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    name[0] = 'a';
    assert_int_equal(test.starts, 1);
    assert_int_equal(test.deliveries, 2);
    sulfur_sxi_state state;
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_sxi_poll(scope, request, &state, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(state, SULFUR_SXI_PENDING);
    assert_int_equal(sulfur_sxi_release(scope, request), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_sxi_complete(scope, request, SULFUR_SXI_FULFILLED, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_complete(scope, request, SULFUR_SXI_REJECTED, &value), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_sxi_poll(scope, request, &state, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(state, SULFUR_SXI_FULFILLED);
    assert_int_equal(result.as.i64, 42);
    sulfur_embed_value_release(&result);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.state, SULFUR_SXI_FULFILLED);
    assert_int_equal(test.value, 42);
    assert_int_equal(sulfur_sxi_release(scope, request), SULFUR_STATUS_SUCCESS);
    const sulfur_sxi_handle stale = request;
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_cancel(scope, stale), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_sxi_cancel(scope, request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.cancellations, 0);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.cancellations, 1);
    assert_int_equal(test.state, SULFUR_SXI_CANCELLED);
    assert_int_equal(sulfur_sxi_release(scope, request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    test.now = 10;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.cancellations, 2);
    assert_int_equal(test.state, SULFUR_SXI_TIMED_OUT);
    assert_int_equal(test.diagnostics.timed_out, 1);
    assert_int_equal(sulfur_sxi_complete(scope, request, SULFUR_SXI_FULFILLED, &value), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_sxi_release(scope, request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_complete(scope, request, SULFUR_SXI_REJECTED, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_release(scope, request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.diagnostics.unhandled_rejections, 1);
    assert_int_equal(sulfur_sxi_subscribe(scope, endpoints[0].name, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_publish(scope, 0, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sxi_scope_destroy(scope), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.cancellations, 3);
    assert_int_equal(test.diagnostics.leaked_subscriptions, 1);
    assert_int_equal(test.diagnostics.abandoned_requests, 1);
    test.now = 20;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.deliveries, 5);

    test.fail_start = true;
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &test.scope), SULFUR_STATUS_SUCCESS);
    scope = test.scope;
    assert_int_equal(sulfur_sxi_request(scope, "load", &argument, &request), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.state, SULFUR_SXI_REJECTED);
    assert_int_equal(test.value, SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(sulfur_sxi_scope_destroy(scope), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.diagnostics.unhandled_rejections, 1);
    assert_int_equal(test.cancellations, 3);
    sulfur_runtime_destroy(runtime);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_callbacks), cmocka_unit_test(test_sxi)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
