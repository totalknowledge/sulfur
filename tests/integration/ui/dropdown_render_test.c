#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include <linux/input-event-codes.h>
#include <string.h>

enum { width = 280, height = 192 };

static void render(sulfur_ui_context *ui, sulfur_graphics_target *target, uint8_t *pixels)
{
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_orthographic(target, 0, width, 0, height), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_render(ui, target, 1.25f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, width * height * 4U), SULFUR_STATUS_SUCCESS);
}

static const uint8_t *pixel(const uint8_t *pixels, double x, double y)
{
    assert_true(x >= 0 && x < width && y >= 0 && y < height);
    return pixels + ((int)y * width + (int)x) * 4;
}

static void send_key(sulfur_ui_context *ui, uint32_t code)
{
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = code,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
}

static void pixels_and_hit_testing(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        if (graphics != NULL) {
            assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
        }
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *root = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 1U, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 72.0,
    }), SULFUR_STATUS_SUCCESS);
    const char color_art[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='30' height='30'>"
        "<rect width='30' height='30' fill='#ff00ff'/></svg>";
    const char icon_art[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
        "<rect width='16' height='16' fill='#00ff00'/></svg>";
    sulfur_svg *color = NULL;
    sulfur_svg *icon = NULL;
    assert_int_equal(sulfur_svg_load_memory(color_art, sizeof color_art - 1U, &color), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_load_memory(icon_art, sizeof icon_art - 1U, &icon), SULFUR_STATUS_SUCCESS);
    sulfur_ui_dropdown *menu = NULL;
    sulfur_ui_dropdown *search = NULL;
    assert_int_equal(sulfur_ui_dropdown_create(ui, SULFUR_UI_DROPDOWN_MENU, "Actions", &menu), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_create(ui, SULFUR_UI_DROPDOWN_TYPEAHEAD, "Find a city", &search),
        SULFUR_STATUS_SUCCESS);
    const sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_FIXED, 115.0}};
    assert_int_equal(sulfur_pane_insert_control(root, sulfur_ui_dropdown_control(menu), 0U, &item),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(root, sulfur_ui_dropdown_control(search), 1U, &item),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){16, 16, 248, 176}), SULFUR_STATUS_SUCCESS);
    const sulfur_ui_dropdown_item items[] = {
        {.id = 1U, .label = "Export"},
        {.id = 2U, .parent_id = 1U, .label = "File", .icon = icon, .value = 32U},
        {.id = 3U, .label = "Disabled", .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(menu, items, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_popup_svg(menu, color, SULFUR_UI_SKIN_STRETCH,
        (sulfur_ui_insets){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_open(menu), SULFUR_STATUS_SUCCESS);
    send_key(ui, KEY_RIGHT);
    sulfur_ui_rect child;
    sulfur_ui_control *leaf = sulfur_ui_dropdown_item_control(menu, 2U);
    assert_int_equal(sulfur_ui_control_get_bounds(leaf, &child), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect parent;
    assert_int_equal(sulfur_ui_dropdown_get_popup_bounds(menu, &parent), SULFUR_STATUS_SUCCESS);
    assert_true(child.x >= parent.x + parent.width);
    uint8_t pixels[width * height * 4];
    render(ui, target, pixels);
    const uint8_t *panel = pixel(pixels, parent.x + 2, parent.y + 2);
    assert_true(panel[0] > 230 && panel[1] < 30 && panel[2] > 230);
    const uint8_t *child_icon = pixel(pixels, child.x + 29, child.y + 16);
    assert_true(child_icon[0] < 30 && child_icon[1] > 230 && child_icon[2] < 30);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(ui, child.x + 30, child.y + 16, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, leaf);
    send_key(ui, KEY_ENTER);
    assert_false(sulfur_ui_dropdown_is_open(menu));

    const sulfur_ui_dropdown_item cities[] = {
        {.id = 1U, .label = "Bern"}, {.id = 2U, .label = "Zürich", .icon = icon},
        {.id = 3U, .label = "Zug"}, {.id = 4U, .label = "Basel"},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(search, cities, 4U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_popup_height(search, 83), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_query(search, "ZÜ"), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect popup;
    sulfur_ui_rect anchor;
    assert_int_equal(sulfur_ui_dropdown_get_popup_bounds(search, &popup), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(sulfur_ui_dropdown_control(search), &anchor), SULFUR_STATUS_SUCCESS);
    assert_true(popup.y + popup.height <= anchor.y);
    assert_int_equal(sulfur_ui_control_get_bounds(sulfur_ui_dropdown_item_control(search, 2U), &child),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK), SULFUR_STATUS_SUCCESS);
    render(ui, target, pixels);
    const uint8_t *match_icon = pixel(pixels, child.x + 29, child.y + 16);
    assert_true(match_icon[0] < 30 && match_icon[1] > 230 && match_icon[2] < 30);
    sulfur_ui_dropdown_accessibility info;
    assert_int_equal(sulfur_ui_dropdown_get_accessibility(search, 1U, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.control.visible);
    assert_int_equal(sulfur_ui_dropdown_get_accessibility(search, 0U, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.editable && info.expanded && info.control.focused);
    send_key(ui, KEY_ENTER);
    sulfur_ui_dropdown_choice choice;
    assert_int_equal(sulfur_ui_dropdown_get_selection(search, &choice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(choice.item_id, 2U);
    sulfur_ui_dropdown *select = NULL;
    assert_int_equal(sulfur_ui_dropdown_create(ui, SULFUR_UI_DROPDOWN_SELECT, "Profile", &select),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *trigger = sulfur_ui_dropdown_control(select);
    assert_int_equal(sulfur_ui_control_set_bounds(trigger, (sulfur_ui_rect){155, 138, 115, 34}), SULFUR_STATUS_SUCCESS);
    const sulfur_ui_dropdown_item profiles[] = {
        {.id = 1U, .label = "Quiet"}, {.id = 2U, .label = "Balanced", .icon = icon, .value = 71U},
        {.id = 3U, .label = "Fast"},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(select, profiles, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_popup_height(select, 65), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_open(select), SULFUR_STATUS_SUCCESS);
    send_key(ui, KEY_DOWN);
    render(ui, target, pixels);
    sulfur_ui_control *option = sulfur_ui_dropdown_item_control(select, 2U);
    assert_int_equal(sulfur_ui_control_get_bounds(option, &child), SULFUR_STATUS_SUCCESS);
    const uint8_t *option_icon = pixel(pixels, child.x + 29, child.y + 14);
    assert_true(option_icon[0] < 30 && option_icon[1] > 230 && option_icon[2] < 30);
    send_key(ui, KEY_ENTER);
    assert_int_equal(sulfur_ui_dropdown_get_selection(select, &choice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(choice.value, 71U);
    render(ui, target, pixels);
    const uint8_t *trigger_icon = pixel(pixels, 167, 155);
    assert_true(trigger_icon[0] < 30 && trigger_icon[1] > 230 && trigger_icon[2] < 30);
    sulfur_ui_text_field *field = NULL;
    assert_int_equal(sulfur_ui_text_field_create(ui, &field), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *edit = sulfur_ui_text_field_control(field);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .multiline = true, .wrap = SULFUR_UI_TEXT_WRAP_NONE, .line_height = 18,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(edit, (sulfur_ui_rect){8, 26, 150, 85}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "Top\nSecond\nThird\nThis last line is very long and scrolls horizontally"),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, edit, true), SULFUR_STATUS_SUCCESS);
    send_key(ui, KEY_HOME);
    send_key(ui, KEY_PAGEUP);
    render(ui, target, pixels);
    const sulfur_pane *viewport = sulfur_ui_text_field_viewport(field);
    sulfur_pane_scroll scroll;
    assert_int_equal(sulfur_pane_get_scroll((sulfur_pane *)viewport, &scroll), SULFUR_STATUS_SUCCESS);
    assert_true(scroll.max_y > 0 && scroll.max_x > 0);
    uint8_t top_pixel[4];
    memcpy(top_pixel, pixel(pixels, 12, 105), sizeof top_pixel);
    send_key(ui, KEY_PAGEDOWN);
    send_key(ui, KEY_END);
    assert_int_equal(sulfur_pane_get_scroll((sulfur_pane *)viewport, &scroll), SULFUR_STATUS_SUCCESS);
    assert_true(scroll.x > 0 && scroll.y > 0);
    render(ui, target, pixels);
    assert_memory_equal(top_pixel, pixel(pixels, 12, 105), sizeof top_pixel);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .numeric = &(sulfur_ui_numeric_configuration){.minimum = -10, .maximum = 10, .value = 1.25,
            .step = 0.25, .decimal_places = 2},
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(edit, (sulfur_ui_rect){8, 26, 150, 34}), SULFUR_STATUS_SUCCESS);
    for (int pass = 0; pass < 2; ++pass) {
        assert_int_equal(sulfur_ui_set_theme(ui, pass == 0 ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT),
            SULFUR_STATUS_SUCCESS);
        render(ui, target, pixels);
        for (int y = 35; y <= 52; y += 17) {
            int arrow = pixel(pixels, 143, y)[0];
            int surface = pixel(pixels, 133, y)[0];
            assert_true(pass == 0 ? arrow > surface + 80 : surface > arrow + 80);
        }
    }
    bool step_handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 143, .y = 35,
    }, &step_handled), SULFUR_STATUS_SUCCESS);
    assert_true(step_handled);
    render(ui, target, pixels);
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .control_index = BTN_LEFT,
    }, &step_handled), SULFUR_STATUS_SUCCESS);
    assert_true(step_handled);
    render(ui, target, pixels);
    assert_string_equal(sulfur_ui_text_field_text(field), "1.50");
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_BUTTON_RELEASED, .control_index = BTN_LEFT,
    }, &step_handled), SULFUR_STATUS_SUCCESS);
    send_key(ui, KEY_UP);
    assert_string_equal(sulfur_ui_text_field_text(field), "1.75");
    assert_int_equal(sulfur_ui_control_set_skin_svg(edit, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_INCREMENT, .sizing = SULFUR_UI_SKIN_STRETCH}, icon), SULFUR_STATUS_SUCCESS);
    render(ui, target, pixels);
    const uint8_t *increment = pixel(pixels, 143, 35);
    assert_true(increment[0] < 30 && increment[1] > 230 && increment[2] < 30);
    const struct {
        sulfur_ui_text_field_configuration config;
        const char *first, *second, *visible;
    } samples[] = {
        {{.password = true}, "Wié", "a👩‍💻x", "•••"},
        {{.digit_format = "***-**-####"}, "000001234", "999991234", "***-**-1234"},
        {{.digit_format = "(###) ###-####"}, "2025550147", "(202) 555-0147", "(202) 555-0147"},
    };
    uint8_t expected[width * height * 4U];
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){0}),
        SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < sizeof samples / sizeof samples[0]; ++i) {
        assert_int_equal(sulfur_ui_text_field_set_text(field, ""), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_text_field_configure(field, &samples[i].config), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_text_field_set_text(field, samples[i].first), SULFUR_STATUS_SUCCESS);
        render(ui, target, expected);
        assert_int_equal(sulfur_ui_text_field_set_text(field, samples[i].second), SULFUR_STATUS_SUCCESS);
        render(ui, target, pixels);
        assert_int_equal(memcmp(expected, pixels, sizeof expected), 0);
        assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){0}),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_text_field_set_text(field, samples[i].visible), SULFUR_STATUS_SUCCESS);
        render(ui, target, pixels);
        assert_int_equal(memcmp(expected, pixels, sizeof expected), 0);
    }
    sulfur_ui_text_field_destroy(field);
    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(root);
    sulfur_svg_destroy(icon);
    sulfur_svg_destroy(color);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
    sulfur_event_context_destroy(events);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(pixels_and_hit_testing)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
