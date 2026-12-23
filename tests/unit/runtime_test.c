#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/runtime.h>

typedef struct runtime_test_state {
    uint64_t now;
    unsigned int calls[16];
    size_t count;
    uint32_t fixed_updates;
    uint64_t update_delta;
    double interpolation;
    sulfur_runtime_hook remove;
    bool fail_initialize;
} runtime_test_state;

static uint64_t fake_clock(void *user)
{
    return ((runtime_test_state *)user)->now;
}

static sulfur_status record_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    runtime_test_state *state = user;
    state->calls[state->count++] = (unsigned int)context->phase;
    if (context->phase == SULFUR_RUNTIME_FIXED_UPDATE) {
        ++state->fixed_updates;
        assert_int_equal(context->delta_ns, 10U);
    }
    if (context->phase == SULFUR_RUNTIME_UPDATE) {
        state->update_delta = context->delta_ns;
        state->interpolation = context->interpolation;
    }
    if (state->remove != 0U) {
        assert_int_equal(sulfur_runtime_hook_remove(runtime, state->remove),
                         SULFUR_STATUS_SUCCESS);
        state->remove = 0U;
    }
    if (context->phase == SULFUR_RUNTIME_INITIALIZE && state->fail_initialize) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_manual_phases_and_timing(void **state)
{
    (void)state;
    runtime_test_state observed = {0};
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .fixed_delta_ns = 10U,
        .max_elapsed_ns = 100U,
        .max_fixed_updates = 2U,
        .render_on_demand = true,
        .clock = fake_clock,
        .clock_user = &observed,
    };
    sulfur_runtime *runtime = NULL;
    assert_int_equal(sulfur_runtime_create(&config, &runtime),
                     SULFUR_STATUS_SUCCESS);
    sulfur_runtime_phase custom = 0U;
    assert_int_equal(sulfur_runtime_add_phase(runtime, SULFUR_RUNTIME_PREPARE,
        SULFUR_RUNTIME_UPDATE, &custom), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_runtime_add_phase(runtime, SULFUR_RUNTIME_UPDATE,
        SULFUR_RUNTIME_PREPARE, &custom), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_hook hook = 0U;
    const sulfur_runtime_phase phases[] = {
        SULFUR_RUNTIME_INITIALIZE, SULFUR_RUNTIME_STARTUP,
        SULFUR_RUNTIME_FIXED_UPDATE, SULFUR_RUNTIME_UPDATE, custom,
        SULFUR_RUNTIME_RENDER, SULFUR_RUNTIME_PRESENT,
        SULFUR_RUNTIME_SHUTDOWN, SULFUR_RUNTIME_CLEANUP,
    };
    for (size_t i = 0U; i < sizeof(phases) / sizeof(phases[0]); ++i) {
        assert_int_equal(sulfur_runtime_hook_add(runtime, phases[i], 0,
            record_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_get_state(runtime), SULFUR_RUNTIME_RUNNING);
    assert_int_equal(observed.calls[0], SULFUR_RUNTIME_INITIALIZE);
    assert_int_equal(observed.calls[1], SULFUR_RUNTIME_STARTUP);
    observed.now = 25U;
    assert_int_equal(sulfur_runtime_request_render(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fixed_updates, 2U);
    assert_int_equal(observed.update_delta, 25U);
    assert_true(observed.interpolation > 0.49 && observed.interpolation < 0.51);
    assert_int_equal(observed.calls[4], SULFUR_RUNTIME_UPDATE);
    assert_int_equal(observed.calls[5], custom);
    assert_int_equal(observed.calls[6], SULFUR_RUNTIME_RENDER);
    assert_int_equal(observed.calls[7], SULFUR_RUNTIME_PRESENT);
    observed.now = 30U;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fixed_updates, 3U);
    assert_int_equal(sulfur_runtime_request_stop(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_shutdown(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.calls[observed.count - 2U], SULFUR_RUNTIME_SHUTDOWN);
    assert_int_equal(observed.calls[observed.count - 1U], SULFUR_RUNTIME_CLEANUP);
    assert_int_equal(sulfur_runtime_get_state(runtime), SULFUR_RUNTIME_STOPPED);
    sulfur_runtime_destroy(runtime);
}

static void test_initialization_failure_cleanup(void **state)
{
    (void)state;
    runtime_test_state observed = {.fail_initialize = true};
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .clock = fake_clock,
        .clock_user = &observed,
    };
    sulfur_runtime *runtime = NULL;
    assert_int_equal(sulfur_runtime_create(&config, &runtime),
                     SULFUR_STATUS_SUCCESS);
    sulfur_runtime_hook hook = 0U;
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_INITIALIZE,
        0, record_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_CLEANUP,
        0, record_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime),
                     SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_int_equal(observed.count, 2U);
    assert_int_equal(observed.calls[1], SULFUR_RUNTIME_CLEANUP);
    assert_int_equal(sulfur_runtime_get_state(runtime), SULFUR_RUNTIME_STOPPED);
    sulfur_runtime_destroy(runtime);
}

typedef struct priority_state {
    int order[16];
    size_t count;
    sulfur_runtime_hook remove_target;
} priority_state;

static sulfur_status priority_high_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)context;
    priority_state *state = user;
    state->order[state->count++] = 1;
    if (state->remove_target != 0U) {
        assert_int_equal(sulfur_runtime_hook_remove(runtime, state->remove_target),
                         SULFUR_STATUS_SUCCESS);
        state->remove_target = 0U;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status priority_mid_a_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    priority_state *state = user;
    state->order[state->count++] = 2;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status priority_mid_b_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    priority_state *state = user;
    state->order[state->count++] = 3;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status priority_low_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    priority_state *state = user;
    state->order[state->count++] = 4;
    return SULFUR_STATUS_SUCCESS;
}

static void test_hook_priorities_enable_and_removal(void **state)
{
    (void)state;
    runtime_test_state clock_state = {0};
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .clock = fake_clock,
        .clock_user = &clock_state,
    };
    sulfur_runtime *runtime = NULL;
    assert_int_equal(sulfur_runtime_create(&config, &runtime),
                     SULFUR_STATUS_SUCCESS);
    priority_state observed = {0};
    sulfur_runtime_hook h_low = 0U;
    sulfur_runtime_hook h_mid_a = 0U;
    sulfur_runtime_hook h_mid_b = 0U;
    sulfur_runtime_hook h_high = 0U;
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, -5,
        priority_low_hook, &observed, &h_low), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, 0,
        priority_mid_a_hook, &observed, &h_mid_a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, 0,
        priority_mid_b_hook, &observed, &h_mid_b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, 10,
        priority_high_hook, &observed, &h_high), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_enable(runtime, h_mid_b, false),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.count, 3U);
    assert_int_equal(observed.order[0], 1);
    assert_int_equal(observed.order[1], 2);
    assert_int_equal(observed.order[2], 4);

    observed.remove_target = h_low;
    assert_int_equal(sulfur_runtime_hook_enable(runtime, h_mid_b, true),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.count, 6U);
    assert_int_equal(observed.order[3], 1);
    assert_int_equal(observed.order[4], 2);
    assert_int_equal(observed.order[5], 3);

    assert_int_equal(sulfur_runtime_shutdown(runtime), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(runtime);
}

typedef struct pacing_state {
    uint64_t now;
    uint32_t paced;
    uint32_t renders;
    uint32_t fixed_steps;
    uint32_t ticks;
    uint32_t events_seen;
} pacing_state;

static uint64_t pacing_clock(void *user)
{
    return ((pacing_state *)user)->now;
}

static sulfur_status external_pace_cb(void *user)
{
    ++((pacing_state *)user)->paced;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status pacing_fixed_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    ++((pacing_state *)user)->fixed_steps;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status pacing_render_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    ++((pacing_state *)user)->renders;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_event_type runtime_msg_type = {.size = sizeof(uint32_t)};

static sulfur_event_flow runtime_msg_handler(const void *payload, void *user)
{
    (void)payload;
    ++((pacing_state *)user)->events_seen;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status run_stop_after_three_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)context;
    pacing_state *state = user;
    ++state->ticks;
    state->now += 5U;
    if (state->ticks >= 3U) {
        return sulfur_runtime_request_stop(runtime);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_pacing_catchup_and_run_modes(void **state)
{
    (void)state;
    pacing_state observed = {.now = 100U};
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .fixed_delta_ns = 10U,
        .frame_interval_ns = 20U,
        .max_elapsed_ns = 1000U,
        .max_fixed_updates = 3U,
        .clock = pacing_clock,
        .clock_user = &observed,
        .external_pace = external_pace_cb,
        .pace_user = &observed,
    };
    sulfur_runtime *runtime = NULL;
    assert_int_equal(sulfur_runtime_create(&config, &runtime),
                     SULFUR_STATUS_SUCCESS);
    sulfur_runtime_hook hook = 0U;
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_FIXED_UPDATE,
        0, pacing_fixed_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_RENDER,
        0, pacing_render_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);

    observed.now = 110U;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fixed_steps, 1U);
    assert_int_equal(observed.renders, 0U);
    assert_int_equal(observed.paced, 0U);

    observed.now = 210U;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fixed_steps, 4U);
    assert_int_equal(observed.renders, 1U);
    assert_int_equal(observed.paced, 1U);

    assert_int_equal(sulfur_runtime_shutdown(runtime), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(runtime);

    pacing_state run_state = {.now = 0U};
    sulfur_runtime_configuration cont_config = {
        .mode = SULFUR_RUNTIME_CONTINUOUS,
        .clock = pacing_clock,
        .clock_user = &run_state,
    };
    assert_int_equal(sulfur_runtime_create(&cont_config, &runtime),
                     SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    assert_int_equal(sulfur_runtime_get_events(runtime, &events),
                     SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription sub = 0U;
    assert_int_equal(sulfur_runtime_on(runtime, &runtime_msg_type, 0,
        runtime_msg_handler, &run_state, &sub), SULFUR_STATUS_SUCCESS);
    uint32_t msg = 7U;
    assert_int_equal(sulfur_event_enqueue(events, &runtime_msg_type, &msg),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, 0,
        run_stop_after_three_hook, &run_state, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_run(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(run_state.ticks, 3U);
    assert_int_equal(run_state.events_seen, 1U);
    assert_int_equal(sulfur_runtime_get_state(runtime), SULFUR_RUNTIME_STOPPED);
    sulfur_runtime_destroy(runtime);
}

static void test_live_frame_rate_limit(void **state)
{
    (void)state;
    pacing_state observed = {.now = 100U};
    sulfur_runtime *runtime = NULL;
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .frame_interval_ns = 20U,
        .clock = pacing_clock,
        .clock_user = &observed,
    };
    assert_int_equal(sulfur_runtime_create(&config, &runtime), SULFUR_STATUS_SUCCESS);
    double rate = 0.0;
    assert_int_equal(sulfur_runtime_get_frame_rate_limit(runtime, &rate), SULFUR_STATUS_SUCCESS);
    assert_true(rate == 50000000.0);
    sulfur_runtime_hook hook = 0U;
    assert_int_equal(sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_RENDER, 0,
        pacing_render_hook, &observed, &hook), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_set_frame_rate_limit(runtime, 400000000.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_get_frame_rate_limit(runtime, &rate), SULFUR_STATUS_SUCCESS);
    assert_true(rate == 1000000000.0 / 3.0);
    assert_int_equal(sulfur_runtime_set_frame_rate_limit(runtime, -1.0), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_runtime_set_frame_rate_limit(runtime, 1e-20), SULFUR_STATUS_INVALID_RANGE);
    observed.now = 102U;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 0U);
    observed.now = 103U;
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 1U);
    assert_int_equal(sulfur_runtime_set_frame_rate_limit(runtime, 0.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_get_frame_rate_limit(runtime, &rate), SULFUR_STATUS_SUCCESS);
    assert_true(rate == 0.0);
    assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 2U);
    assert_int_equal(sulfur_runtime_shutdown(runtime), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(runtime);
}

typedef struct render_request_state {
    sulfur_runtime *runtime;
    uint64_t now;
    size_t renders;
} render_request_state;

static const sulfur_event_type render_request_type = {0};

static uint64_t render_request_clock(void *user)
{
    return ((render_request_state *)user)->now;
}

static sulfur_event_flow request_during_dispatch(const void *payload, void *user)
{
    (void)payload;
    render_request_state *state = user;
    assert_int_equal(sulfur_runtime_request_render(state->runtime),
                     SULFUR_STATUS_SUCCESS);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status request_during_render(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)context;
    render_request_state *state = user;
    ++state->renders;
    if (state->renders == 1U) {
        return sulfur_runtime_request_render(runtime);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_render_requests_during_dispatch_and_render(void **state)
{
    (void)state;
    render_request_state observed = {0};
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_MANUAL,
        .render_on_demand = true,
        .clock = render_request_clock,
        .clock_user = &observed,
    };
    assert_int_equal(sulfur_runtime_create(&config, &observed.runtime),
                     SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    assert_int_equal(sulfur_runtime_get_events(observed.runtime, &events),
                     SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_runtime_on(observed.runtime, &render_request_type,
        0, request_during_dispatch, &observed, &subscription),
        SULFUR_STATUS_SUCCESS);
    sulfur_runtime_hook hook = 0U;
    assert_int_equal(sulfur_runtime_hook_add(observed.runtime,
        SULFUR_RUNTIME_RENDER, 0, request_during_render, &observed, &hook),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_runtime_initialize(observed.runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(events, &render_request_type, NULL),
                     SULFUR_STATUS_SUCCESS);
    ++observed.now;
    assert_int_equal(sulfur_runtime_tick(observed.runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 1U);
    ++observed.now;
    assert_int_equal(sulfur_runtime_tick(observed.runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 2U);
    ++observed.now;
    assert_int_equal(sulfur_runtime_tick(observed.runtime), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.renders, 2U);
    assert_int_equal(sulfur_runtime_shutdown(observed.runtime), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(observed.runtime);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_manual_phases_and_timing),
        cmocka_unit_test(test_initialization_failure_cleanup),
        cmocka_unit_test(test_hook_priorities_enable_and_removal),
        cmocka_unit_test(test_pacing_catchup_and_run_modes),
        cmocka_unit_test(test_live_frame_rate_limit),
        cmocka_unit_test(test_render_requests_during_dispatch_and_render),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
