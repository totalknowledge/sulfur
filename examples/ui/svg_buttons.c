#include <sulfur/ui.h>

#include <stdio.h>
#include <string.h>

static sulfur_status render(sulfur_ui_context *ui, sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_begin(target, 640U, 360U, 1U);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.06f, 0.05f, 0.13f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 640.0f, 0.0f, 360.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
    sulfur_status end = sulfur_graphics_end(target);
    if (status == SULFUR_STATUS_SUCCESS) status = end;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    return status;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *game = NULL;
    sulfur_ui_button *wide = NULL;
    sulfur_ui_button *round = NULL;
    sulfur_svg *skin = NULL;
    sulfur_svg *circle = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 640U, 360U,
                                                          &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_context_create(NULL, &events);
    sulfur_ui_config config = {
        .events = events, .graphics = graphics, .context_id = 2U,
        .width = 640.0, .height = 360.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_file("examples/ui/game_button.svg", &skin);
    const char *circle_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64' viewBox='0 0 64 64'>"
        "<defs><radialGradient id='g'><stop stop-color='#f7c251'/>"
        "<stop offset='1' stop-color='#a53b1b'/></radialGradient></defs>"
        "<circle cx='32' cy='32' r='29' fill='url(#g)' stroke='#ffe6a5' "
        "stroke-width='3'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_string(circle_markup, &circle);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &game);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(game,
        (sulfur_ui_rect){40.0, 60.0, 240.0, 72.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(game, "LAUNCH");
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    style.states[SULFUR_UI_VISUAL_NORMAL].fields = SULFUR_UI_STYLE_TEXT | SULFUR_UI_STYLE_FONT_SIZE;
    style.states[SULFUR_UI_VISUAL_NORMAL].values.text =
        (sulfur_graphics_color){1.0f, 0.96f, 0.82f, 1.0f};
    style.states[SULFUR_UI_VISUAL_NORMAL].values.font_size = 20.0;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_style(game, &style);
    sulfur_ui_insets slices = {16.0, 15.0, 16.0, 15.0};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_svg(game,
        SULFUR_UI_VISUAL_NORMAL, skin, "normal", SULFUR_UI_SKIN_NINE_SLICE, slices);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_svg(game,
        SULFUR_UI_VISUAL_HOVERED, skin, "hovered", SULFUR_UI_SKIN_NINE_SLICE, slices);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_svg(game,
        SULFUR_UI_VISUAL_PRESSED, skin, "pressed", SULFUR_UI_SKIN_NINE_SLICE, slices);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_svg(game,
        SULFUR_UI_VISUAL_FOCUS, skin, "focus", SULFUR_UI_SKIN_NINE_SLICE, slices);
    const char *overlay_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' width='240' height='72'>"
        "<path d='M24 8H216' stroke='#fff4a0' stroke-opacity='.65' stroke-width='2'/>"
        "<circle cx='18' cy='36' r='3' fill='#ffffff'/>"
        "<circle cx='222' cy='36' r='3' fill='#ffffff'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_overlay_memory(game,
        SULFUR_UI_VISUAL_NORMAL, overlay_markup, strlen(overlay_markup), NULL,
        SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_hit_svg(
        sulfur_ui_button_control(game), skin, "hit", 128U);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &wide);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(wide,
        (sulfur_ui_rect){310.0, 60.0, 290.0, 72.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(wide, "LONGER ACTION");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_style(wide, &style);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_file(wide,
        SULFUR_UI_VISUAL_NORMAL, "examples/ui/game_button.svg", "normal",
        SULFUR_UI_SKIN_NINE_SLICE, slices);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &round);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(round,
        (sulfur_ui_rect){274.0, 190.0, 92.0, 92.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_skin_memory(round,
        SULFUR_UI_VISUAL_NORMAL, circle_markup, strlen(circle_markup), NULL,
        SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_hit_svg(
        sulfur_ui_button_control(round), circle, NULL, 128U);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_accessibility(
        sulfur_ui_button_control(round), "Fire", "Fires the ship's weapon");
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_focus_control(ui,
        sulfur_ui_button_control(game), true);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 80.0, .y = 90.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .control_index = 272U,
    };
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    bool handled = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_handle_input(ui, &moved, &handled);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_handle_input(ui, &pressed, &handled);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_handle_input(ui, &released, &handled);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    sulfur_ui_control *hit = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_hit_test(ui, 275.0, 191.0, &hit);
    if (status == SULFUR_STATUS_SUCCESS && hit != NULL) status = SULFUR_STATUS_INITIALIZATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_hit_test(ui, 320.0, 235.0, &hit);
    if (status == SULFUR_STATUS_SUCCESS && hit != sulfur_ui_button_control(round)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(skin);
    sulfur_svg_destroy(circle);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "UI SVG buttons example failed: %d\n", status);
        return 1;
    }
    puts("Rendered SVG skins and foreground artwork with nine-slice sizes");
    return 0;
}
