#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/runtime.h>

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

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_callbacks)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
