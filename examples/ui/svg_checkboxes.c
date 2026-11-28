#include <sulfur/ui.h>

#include <stdio.h>
#include <string.h>

static sulfur_status render(sulfur_ui_context *ui,
    sulfur_graphics_target *target, double scale)
{
    sulfur_status status = sulfur_graphics_begin(target, 720U, 360U, 1U);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.04f, 0.07f, 0.12f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 720.0f, 0.0f, 360.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, scale);
    if (active) {
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    return status;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_svg *game_svg = NULL;
    sulfur_svg *circle_svg = NULL;
    sulfur_ui_checkbox *game = NULL;
    sulfur_ui_checkbox *large = NULL;
    sulfur_ui_checkbox *circle = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics,
            720U, 360U, &target);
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
        .events = events, .graphics = graphics, .context_id = 81U,
        .width = 720.0, .height = 360.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_file("examples/ui/game_checkbox.svg", &game_svg);
    }
    const char *circle_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>"
        "<defs><radialGradient id='g'><stop stop-color='#fddc81'/>"
        "<stop offset='1' stop-color='#985114'/></radialGradient></defs>"
        "<circle cx='32' cy='32' r='29' fill='url(#g)' stroke='#fff0c0' "
        "stroke-width='3'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(circle_markup, &circle_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_create(ui, &game);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(game),
            (sulfur_ui_rect){30.0, 40.0, 280.0, 80.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_text(game, "SHIELDS");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_indicator_geometry(game,
            54.0, 54.0, 8.0, 2.0, 12.0, 4.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_file(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_UNCHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, "examples/ui/game_checkbox.svg",
            "unchecked", SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_UNCHECKED,
            SULFUR_UI_CHECKBOX_HOVERED, game_svg, "unchecked_hovered",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, game_svg, "checked",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
            SULFUR_UI_CHECKBOX_PRESSED, game_svg, "checked_pressed",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_INDETERMINATE,
            SULFUR_UI_CHECKBOX_NORMAL, game_svg, "indeterminate",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(game,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
            SULFUR_UI_CHECKBOX_FOCUS, game_svg, "focus",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    const char *panel =
        "<svg xmlns='http://www.w3.org/2000/svg' width='280' height='80'>"
        "<defs><linearGradient id='panel' x2='0' y2='1'>"
        "<stop stop-color='#34476e'/><stop offset='1' stop-color='#111a35'/>"
        "</linearGradient></defs><rect x='2' y='2' width='276' height='76' "
        "rx='12' fill='url(#panel)' stroke='#5b8fc0' stroke-width='3'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_memory(game,
            SULFUR_UI_CHECKBOX_BACKGROUND, SULFUR_UI_CHECKBOX_UNCHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, panel, strlen(panel), NULL,
            SULFUR_UI_SKIN_NINE_SLICE, (sulfur_ui_insets){12.0, 12.0, 12.0, 12.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_create(ui, &large);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(large),
            (sulfur_ui_rect){350.0, 40.0, 330.0, 80.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_text(large, "ARMOR");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_indicator_geometry(large,
            64.0, 64.0, 8.0, 2.0, 12.0, 4.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(large,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, game_svg, "checked",
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(large, SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_create(ui, &circle);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(circle),
            (sulfur_ui_rect){250.0, 185.0, 220.0, 96.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_text(circle, "ENERGY");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_indicator_geometry(circle,
            72.0, 72.0, 36.0, 2.0, 12.0, 4.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_memory(circle,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_UNCHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, circle_markup, strlen(circle_markup), NULL,
            SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_hit_svg(sulfur_ui_checkbox_control(circle),
            circle_svg, NULL, 128U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_checkbox_control(circle), "Enable energy field",
            "Toggles the energy field");
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target, 1.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(game,
            SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui,
            sulfur_ui_checkbox_control(game), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(game,
            SULFUR_UI_CHECKBOX_INDETERMINATE, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target, 2.0);
    sulfur_ui_control *hit = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_hit_test(ui, 251.0, 186.0, &hit);
    }
    if (status == SULFUR_STATUS_SUCCESS && hit != NULL) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(game_svg);
    sulfur_svg_destroy(circle_svg);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG checkbox example failed: %d\n", status);
        return 1;
    }
    puts("Rendered circular and game-style SVG checkboxes at two display scales");
    return 0;
}
