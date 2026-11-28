#include <sulfur/ui.h>

#include <stdio.h>

static sulfur_event_flow on_slider(const void *payload, void *user)
{
    (void)user;
    const sulfur_ui_slider_event *event = payload;
    if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED) {
        printf("slider %llu: %.2f -> %.2f\n",
            (unsigned long long)event->control_id,
            event->previous, event->value);
    }
    return SULFUR_EVENT_CONTINUE;
}

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_slider *volume = NULL;
    sulfur_ui_slider *steps = NULL;
    sulfur_ui_slider *exposure = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 300U, 220U,
            &target);
    }
    if (unavailable(status)) {
        puts("No Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    sulfur_ui_config config = {
        .events = events, .graphics = graphics,
        .context_id = 91U, .width = 300.0, .height = 220.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_slider_event_type,
            0, on_slider, NULL, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &volume);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(volume),
            (sulfur_ui_rect){20.0, 20.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(volume, 0.0, 1.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(volume, 0.75, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &steps);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(steps),
            (sulfur_ui_rect){20.0, 80.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(steps, 0.0, 10.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_step(steps, 3.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(steps, 8.0, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &exposure);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_orientation(exposure,
            SULFUR_UI_SLIDER_VERTICAL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_reversed(exposure, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(exposure, -5.0, 5.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(exposure),
            (sulfur_ui_rect){230.0, 20.0, 32.0, 160.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui, sulfur_ui_slider_control(steps), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_input_event right = {
            .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = 106U,
        };
        bool handled = false;
        status = sulfur_ui_handle_input(ui, &right, &handled);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(target, 300U, 220U, 1U);
        bool active = status == SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                0.0f, 300.0f, 0.0f, 220.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_render(ui, target, 1.0);
        }
        if (active) {
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
    }
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "slider example failed: %d\n", (int)status);
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
