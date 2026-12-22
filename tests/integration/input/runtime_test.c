#include <sulfur/input.h>
#include <sulfur/runtime.h>

#include <stdio.h>

typedef struct runtime_input_state {
    sulfur_runtime *runtime;
    size_t presses;
    size_t renders;
} runtime_input_state;

static sulfur_event_flow input_event(const void *payload, void *user)
{
    runtime_input_state *state = user;
    const sulfur_input_event *event = payload;
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        ++state->presses;
        (void)sulfur_runtime_request_render(state->runtime);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render(sulfur_runtime *runtime,
                            const sulfur_runtime_context *context, void *user)
{
    (void)context;
    runtime_input_state *state = user;
    ++state->renders;
    if (state->renders == 1U) {
        sulfur_status status = sulfur_runtime_set_frame_rate_limit(runtime, 20.0);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_runtime_request_render(runtime) : status;
    }
    return sulfur_runtime_request_stop(runtime);
}

static void stop_after_timeout(void *user)
{
    (void)sulfur_runtime_request_stop(user);
}

int main(void)
{
    runtime_input_state state = {0};
    sulfur_input_context *input = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_EVENT_DRIVEN,
        .render_on_demand = true,
    };
    sulfur_status status = sulfur_runtime_create(&config, &state.runtime);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_get_event_loop(state.runtime, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_context_create(&input);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_attach_event_loop(input, loop);
    }
    sulfur_input_control control = {.kind = SULFUR_INPUT_CONTROL_BUTTON};
    sulfur_input_device_information info = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .virtual_device = true,
    };
    sulfur_input_device_id id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &info, &control, 1U, &id);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_on(state.runtime, &sulfur_input_event_type, 0,
                                   input_event, &state, &subscription);
    }
    sulfur_runtime_hook hook = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_hook_add(state.runtime, SULFUR_RUNTIME_RENDER,
                                         0, render, &state, &hook);
    }
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED,
        .device_id = id,
        .control_index = 0U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_publish(input, &pressed);
    }
    sulfur_event_timer timeout = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_after(loop, 5000000000U, stop_after_timeout, state.runtime, &timeout);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_run(state.runtime);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        double held = 0.0;
        status = sulfur_input_state_get(input, id, 0U, &held);
        if (status == SULFUR_STATUS_SUCCESS &&
            (held != 1.0 || state.presses != 1U || state.renders != 2U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_input_context_destroy(input);
    sulfur_runtime_destroy(state.runtime);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Input Runtime integration failed: %d\n", status);
        return 1;
    }
    return 0;
}
