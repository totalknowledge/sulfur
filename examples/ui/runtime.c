#include <sulfur/ui.h>
#include <sulfur/runtime.h>

#include <stdio.h>

typedef struct demo_state {
    sulfur_runtime *runtime;
    sulfur_ui_context *ui;
    size_t activations;
    size_t renders;
} demo_state;

static void invalidate(void *user)
{
    demo_state *state = user;
    (void)sulfur_runtime_request_render(state->runtime);
}

static sulfur_event_flow activated(const void *payload, void *user)
{
    demo_state *state = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        ++state->activations;
        (void)sulfur_runtime_request_render(state->runtime);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)context;
    demo_state *state = user;
    ++state->renders;
    sulfur_ui_clear_dirty(state->ui);
    printf("UI Runtime render %zu after %zu activations\n",
           state->renders, state->activations);
    return state->activations == 0U ? SULFUR_STATUS_SUCCESS
        : sulfur_runtime_request_stop(runtime);
}

int main(void)
{
    demo_state state = {0};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_runtime_config config = {
        .mode = SULFUR_RUNTIME_EVENT_DRIVEN,
        .render_on_demand = true,
    };
    sulfur_status status = sulfur_runtime_create(&config, &state.runtime);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_get_events(state.runtime, &events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_get_event_loop(state.runtime, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_attach_event_loop(input, loop);
    sulfur_input_control control = {
        .kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 272U,
    };
    sulfur_input_device_info device = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .virtual_device = true,
    };
    sulfur_input_device_id device_id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &device, &control, 1U,
            &device_id);
    }
    sulfur_ui_config ui_config = {
        .events = events, .input = input, .context_id = 3U,
        .width = 300.0, .height = 120.0, .input_priority = 100,
        .invalidate = invalidate, .invalidate_user = &state,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&ui_config, &state.ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(state.ui, &button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(button, "Apply");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(button,
        (sulfur_ui_rect){20.0, 20.0, 120.0, 44.0});
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_on(state.runtime, &sulfur_ui_event_type, 0,
            activated, &state, &subscription);
    }
    sulfur_runtime_hook hook = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_hook_add(state.runtime, SULFUR_RUNTIME_RENDER,
            0, render, &state, &hook);
    }
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .device_id = device_id,
        .x = 40.0, .y = 40.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device_id,
        .control_index = 0U,
    };
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &moved);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &pressed);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &released);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_run(state.runtime);
    sulfur_ui_context_destroy(state.ui);
    sulfur_input_context_destroy(input);
    sulfur_runtime_destroy(state.runtime);
    if (status != SULFUR_STATUS_SUCCESS || state.activations != 1U ||
        state.renders == 0U) {
        fprintf(stderr, "UI Runtime example failed: %d, %zu activations, %zu renders\n",
            status, state.activations, state.renders);
        return 1;
    }
    puts("Event-driven UI remained idle until synthetic Input requested a render");
    return 0;
}
