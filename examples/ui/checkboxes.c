#include <sulfur/ui.h>

#include <stdio.h>

typedef struct example_state {
    sulfur_ui_checkbox *parent;
    sulfur_ui_checkbox *children[3];
    size_t changes;
} example_state;

static sulfur_event_flow changed(const void *payload, void *user)
{
    const sulfur_ui_checkbox_event *event = payload;
    example_state *state = user;
    ++state->changes;
    printf("checkbox %llu: %d -> %d, source %d\n",
        (unsigned long long)event->control_id,
        event->previous, event->value, event->source);
    if (event->control_id == sulfur_ui_control_id(
        sulfur_ui_checkbox_control(state->parent))) {
        if (event->value != SULFUR_UI_CHECKBOX_INDETERMINATE) {
            for (size_t i = 0U; i < 3U; ++i) {
                (void)sulfur_ui_checkbox_set_value(state->children[i],
                    event->value, false);
            }
        }
        return SULFUR_EVENT_CONTINUE;
    }
    size_t checked = 0U;
    for (size_t i = 0U; i < 3U; ++i) {
        sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
        (void)sulfur_ui_checkbox_get_value(state->children[i], &value);
        if (value == SULFUR_UI_CHECKBOX_CHECKED) ++checked;
    }
    sulfur_ui_checkbox_value parent_value = checked == 0U
        ? SULFUR_UI_CHECKBOX_UNCHECKED : checked == 3U
            ? SULFUR_UI_CHECKBOX_CHECKED : SULFUR_UI_CHECKBOX_INDETERMINATE;
    (void)sulfur_ui_checkbox_set_value(state->parent, parent_value, false);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render(sulfur_ui_context *ui,
    sulfur_graphics_target *target, sulfur_graphics_color background)
{
    sulfur_status status = sulfur_graphics_begin(target, 800U, 480U, 1U);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, background);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 800.0f, 0.0f, 480.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
    if (active) {
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    return status;
}

static sulfur_status add_checkbox(sulfur_ui_context *ui,
    sulfur_ui_checkbox **checkbox, const char *text, sulfur_ui_rect bounds)
{
    sulfur_status status = sulfur_ui_checkbox_create(ui, checkbox);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_text(*checkbox, text);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(
            sulfur_ui_checkbox_control(*checkbox), bounds);
    }
    return status;
}

static sulfur_status input(sulfur_ui_context *ui,
    sulfur_input_event_kind kind, uint32_t code, double x, double y)
{
    sulfur_input_event event = {
        .kind = kind, .control_index = code, .x = x, .y = y,
        .monotonic_ns = 100000000U,
    };
    bool handled = false;
    return sulfur_ui_handle_input(ui, &event, &handled);
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_svg *icon = NULL;
    example_state state = {0};
    sulfur_ui_checkbox *trailing = NULL;
    sulfur_ui_checkbox *above = NULL;
    sulfur_ui_checkbox *below = NULL;
    sulfur_ui_checkbox *indicator_only = NULL;
    sulfur_ui_checkbox *disabled = NULL;
    sulfur_ui_checkbox *three_state = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics,
            800U, 480U, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    sulfur_ui_config config = {
        .events = events, .graphics = graphics, .context_id = 80U,
        .width = 800.0, .height = 480.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_checkbox_event_type,
            0, changed, &state, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &state.parent, "Select all",
            (sulfur_ui_rect){24.0, 20.0, 220.0, 32.0});
    }
    const char *labels[] = {"Audio", "Video", "Notifications"};
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = add_checkbox(ui, &state.children[i], labels[i],
            (sulfur_ui_rect){48.0, 60.0 + 38.0 * i, 220.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &trailing, "Trailing indicator",
            (sulfur_ui_rect){300.0, 20.0, 225.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_placement(trailing,
            SULFUR_UI_CHECKBOX_TRAILING);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &above, "Above",
            (sulfur_ui_rect){300.0, 80.0, 150.0, 72.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_placement(above,
            SULFUR_UI_CHECKBOX_ABOVE);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &below, "Below",
            (sulfur_ui_rect){480.0, 80.0, 150.0, 72.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_placement(below,
            SULFUR_UI_CHECKBOX_BELOW);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(ui, &indicator_only);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(
            sulfur_ui_checkbox_control(indicator_only),
            (sulfur_ui_rect){300.0, 190.0, 40.0, 40.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_checkbox_control(indicator_only),
            "Enable telemetry", "Toggles telemetry reporting");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &disabled, "Disabled",
            (sulfur_ui_rect){360.0, 190.0, 180.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_enabled(
            sulfur_ui_checkbox_control(disabled), false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_checkbox(ui, &three_state, "Cycle three states",
            (sulfur_ui_rect){24.0, 230.0, 225.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_three_state(three_state, true);
    }
    const char *icon_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
        "<circle cx='8' cy='8' r='6' fill='#e0a839'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(icon_markup, &icon);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_svg_icon(three_state, icon, 16.0, 16.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_content_layout(three_state,
            SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(state.children[0],
            SULFUR_UI_CHECKBOX_CHECKED, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render(ui, target,
            (sulfur_graphics_color){0.97f, 0.97f, 0.98f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render(ui, target,
            (sulfur_graphics_color){0.10f, 0.11f, 0.13f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = input(ui, SULFUR_INPUT_POINTER_MOVED, 0U, 50.0, 35.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = input(ui, SULFUR_INPUT_BUTTON_PRESSED, 272U, 50.0, 35.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = input(ui, SULFUR_INPUT_BUTTON_RELEASED, 272U, 50.0, 35.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui,
            sulfur_ui_checkbox_control(three_state), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = input(ui, SULFUR_INPUT_KEY_PRESSED, 57U, 0.0, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = input(ui, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render(ui, target,
            (sulfur_graphics_color){0.10f, 0.11f, 0.13f, 1.0f});
    }
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(icon);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Checkbox example failed: %d\n", status);
        return 1;
    }
    printf("Rendered light/dark checkbox states and processed %zu value changes\n",
        state.changes);
    return 0;
}
