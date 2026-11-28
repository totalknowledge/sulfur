#include <sulfur/ui.h>

#include <stdio.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static sulfur_status draw_frame(sulfur_ui_context *ui,
    sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_begin(target, 200U, 200U, 1U);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 200.0f, 0.0f, 200.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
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
    return status;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_slider *slider = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 200U, 200U,
            &target);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    sulfur_ui_config config = {
        .events = events, .graphics = graphics,
        .context_id = 81U, .width = 200.0, .height = 200.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &slider);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
            (sulfur_ui_rect){20.0, 20.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(slider, 50.0, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_orientation(slider,
            SULFUR_UI_SLIDER_VERTICAL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_reversed(slider, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
            (sulfur_ui_rect){80.0, 20.0, 32.0, 160.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui, sulfur_ui_slider_control(slider),
            true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target);
    }
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Vulkan slider rendering failed: %d\n", (int)status);
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
