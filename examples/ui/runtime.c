#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>
#include <sulfur/runtime.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

sulfur_status sulfur_ui_example_open(const char *title, uint32_t width, uint32_t height,
    sulfur_event_loop *loop, sulfur_window_context **windows, sulfur_window **window,
    sulfur_input_context **input, sulfur_graphics_context **graphics);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);

typedef struct demo_state {
    sulfur_runtime *runtime;
    sulfur_ui_context *ui;
    sulfur_window *window;
    sulfur_pane *pane;
    sulfur_ui_checkbox *counter;
    sulfur_window_information info;
    uint32_t region_width;
    uint32_t region_height;
    size_t activations;
    size_t renders;
    uint32_t frame_limit;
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
        sulfur_ui_checkbox_value enabled = SULFUR_UI_CHECKBOX_CHECKED;
        if (state->counter != NULL) {
            if (event->control_id == sulfur_ui_control_id(sulfur_ui_checkbox_control(state->counter))) {
                return SULFUR_EVENT_CONTINUE;
            }
            (void)sulfur_ui_checkbox_get_value(state->counter, &enabled);
        }
        if (enabled == SULFUR_UI_CHECKBOX_CHECKED) {
            ++state->activations;
            (void)sulfur_runtime_request_render(state->runtime);
        }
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

static int run_headless(void)
{
    demo_state state = {0};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_runtime_configuration config = {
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
    sulfur_input_device_information device = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .virtual_device = true,
    };
    sulfur_input_device_id device_id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &device, &control, 1U,
            &device_id);
    }
    sulfur_ui_configuration ui_config = {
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

static sulfur_event_flow runtime_window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    demo_state *state = user;
    if (event->window == state->window) {
        if (event->kind == SULFUR_WINDOW_CLOSE_REQUESTED) {
            (void)sulfur_runtime_request_stop(state->runtime);
        } else {
            (void)sulfur_runtime_request_render(state->runtime);
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render_window(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)context;
    demo_state *state = user;
    sulfur_status status = sulfur_ui_last_error(state->ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(state->window, &state->info);
    if (status != SULFUR_STATUS_SUCCESS || state->info.minimized) return status;
    if (state->info.close_requested) return sulfur_runtime_request_stop(runtime);
    if (state->info.logical_width != state->region_width ||
        state->info.logical_height != state->region_height) {
        state->region_width = state->info.logical_width;
        state->region_height = state->info.logical_height;
        status = sulfur_ui_set_region(state->ui, state->info.id, 0, 0,
                                      state->region_width, state->region_height);
    }
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_frame_begin(state->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_pane_frame_begin(state->pane, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.94f, .96f, .98f, 1});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0, (float)state->region_width,
                                                      0, (float)state->region_height);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_example_label(target, "Event-driven Runtime", 24, 45, 25, false);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_example_label(target, "Interact with a control to request a frame.",
                24, 76, 16, false);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            char result[120];
            snprintf(result, sizeof result, "Activations %zu   |   Rendered frames %zu",
                state->activations, state->renders + 1U);
            status = sulfur_ui_example_label(target, result, 24, 185, 16, false);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(state->ui, target, state->info.display_scale);
        sulfur_status end = sulfur_pane_frame_end(state->pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    bool presented = false;
    sulfur_status end = sulfur_window_frame_present(state->window, &presented);
    if (status == SULFUR_STATUS_SUCCESS) status = end;
    if (status == SULFUR_STATUS_SUCCESS && !presented) {
        return sulfur_runtime_request_render(runtime);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        ++state->renders;
        if (state->frame_limit != 0U) {
            status = state->renders >= state->frame_limit ? sulfur_runtime_request_stop(runtime) :
                sulfur_runtime_request_render(runtime);
        }
    }
    return status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--headless") == 0) return run_headless();
    demo_state state = {0};
    if (!sulfur_example_frame_options(argc, argv, &state.frame_limit)) {
        fputs("Usage: runtime [--headless | --window | --once | --frames N]\n", stderr);
        return 1;
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    const sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_EVENT_DRIVEN, .render_on_demand = true,
    };
    sulfur_status status = sulfur_runtime_create(&config, &state.runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_get_events(state.runtime, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_get_event_loop(state.runtime, &loop);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_open("Sulfur UI Runtime", 510U, 222U, loop, &windows,
                                       &state.window, &input, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(state.window, &state.info);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_default_pane(state.window, &state.pane);
    state.region_width = state.info.logical_width;
    state.region_height = state.info.logical_height;
    const sulfur_ui_configuration ui_config = {
        .events = events, .loop = loop, .input = input, .graphics = graphics,
        .context_id = 1U, .window_id = state.info.id,
        .width = state.region_width, .height = state.region_height,
        .invalidate = invalidate, .invalidate_user = &state,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&ui_config, &state.ui);
    sulfur_ui_button *button = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(state.ui, &button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(button, "Activate");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){24, 105, 142, 44});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_create(state.ui, &state.counter);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_text(state.counter, "Count activations");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_bounds(
        sulfur_ui_checkbox_control(state.counter), (sulfur_ui_rect){187, 105, 174, 44});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_value(
        state.counter, SULFUR_UI_CHECKBOX_CHECKED, false);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_on(state.runtime,
        &sulfur_ui_event_type, 0, activated, &state, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_on(state.runtime,
        &sulfur_window_event_type, 0, runtime_window_changed, &state, &subscription);
    sulfur_runtime_hook hook = 0U;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_hook_add(state.runtime,
        SULFUR_RUNTIME_RENDER, 0, render_window, &state, &hook);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_request_render(state.runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_runtime_run(state.runtime);
    sulfur_window_destroy(state.window);
    sulfur_ui_context_destroy(state.ui);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_runtime_destroy(state.runtime);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur UI Runtime failed: %s. Window mode requires a native display and Vulkan.\n",
            sulfur_status_string(status));
        return 1;
    }
    printf("Sulfur UI Runtime: %zu window frames at %.1fx\n", state.renders, state.info.display_scale);
    return 0;
}
