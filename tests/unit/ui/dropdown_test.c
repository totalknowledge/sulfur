#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "ui/ui_internal.h"
#include "graphics/graphics_internal.h"

#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    sulfur_ui_context *ui;
    sulfur_ui_dropdown *dropdown;
    sulfur_ui_dropdown_event last;
    char query[64];
    char label[64];
    size_t actions;
    size_t changes;
    size_t requests;
} fixture;

static sulfur_event_flow observe(const void *payload, void *user)
{
    fixture *test = user;
    test->last = *(const sulfur_ui_dropdown_event *)payload;
    (void)snprintf(test->query, sizeof test->query, "%s", test->last.query == NULL ? "" : test->last.query);
    (void)snprintf(test->label, sizeof test->label, "%s", test->last.choice.label == NULL ? "" : test->last.choice.label);
    switch (test->last.kind) {
    case SULFUR_UI_DROPDOWN_ACTION:
        ++test->actions;
        break;
    case SULFUR_UI_DROPDOWN_SELECTION_CHANGED:
        ++test->changes;
        break;
    case SULFUR_UI_DROPDOWN_REQUEST_ITEMS:
        ++test->requests;
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void setup(fixture *test, sulfur_ui_dropdown_kind kind)
{
    assert_int_equal(sulfur_event_context_create(NULL, &test->events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .context_id = 1U, .width = 360.0, .height = 200.0, .events = test->events,
    }, &test->ui), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_dropdown_event_type, 0,
        observe, test, &subscription), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_create(test->ui, kind, "Choose an item", &test->dropdown),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_dropdown_control(test->dropdown),
        (sulfur_ui_rect){12, 144, 168, 36}), SULFUR_STATUS_SUCCESS);
}

static void release(fixture *test)
{
    sulfur_ui_context_destroy(test->ui);
    sulfur_input_context_destroy(test->input);
    sulfur_event_loop_destroy(test->loop);
    sulfur_event_context_destroy(test->events);
}

static void key(fixture *test, uint32_t code, uint32_t modifiers)
{
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = code, .modifiers = modifiers,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
}

static void pointer(fixture *test, sulfur_input_event_kind kind, double x, double y)
{
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &(sulfur_input_event){
        .kind = kind, .x = x, .y = y, .contact_id = 2U, .monotonic_ns = 100U,
        .control_index = BTN_LEFT,
    }, &handled), SULFUR_STATUS_SUCCESS);
}

static void flush(fixture *test)
{
    assert_int_equal(sulfur_event_dispatch(test->events, 0U, NULL), SULFUR_STATUS_SUCCESS);
}

static sulfur_ui_dropdown_choice selection(fixture *test)
{
    sulfur_ui_dropdown_choice choice;
    assert_int_equal(sulfur_ui_dropdown_get_selection(test->dropdown, &choice), SULFUR_STATUS_SUCCESS);
    return choice;
}

static void multilingual_positions(void **state)
{
    (void)state;
    sulfur_graphics_context graphics = {0};
    sulfur_graphics_font *font = NULL;
    if (sulfur_graphics_get_default_font(&graphics, &font) != SULFUR_STATUS_SUCCESS) {
        skip();
        return;
    }
    fixture test = {0};
    setup(&test, SULFUR_UI_DROPDOWN_SELECT);
    assert_int_equal(sulfur_ui_set_graphics(test.ui, &graphics), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_font *fonts[2] = {0};
    size_t count = 0;
#ifdef _WIN32
    const char *paths[] = {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/malgun.ttf"};
#else
    const char *paths[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttf"};
#endif
    for (size_t i = 0; i < 2; ++i) {
        if (sulfur_graphics_font_load(&graphics, paths[i], &fonts[count]) == SULFUR_STATUS_SUCCESS)
            ++count;
    }
    sulfur_ui_text_field *field = NULL;
    assert_int_equal(sulfur_ui_text_field_create(test.ui, &field), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_text_field_control(field),
        (sulfur_ui_rect){10, 10, 300, 44}), SULFUR_STATUS_SUCCESS);
    const char *mixed = "\u0633\u0644\u0627\u0645 123";
    assert_int_equal(sulfur_ui_text_field_set_text(field, mixed), SULFUR_STATUS_SUCCESS);
    for (int pass = 0; pass < 2; ++pass) {
        assert_int_equal(sulfur_ui_set_text_preferences(test.ui, fonts, pass ? count : 0, pass != 0),
            SULFUR_STATUS_SUCCESS);
        sulfur_graphics_text_position positions[] = {
            {.byte_offset=0}, {.byte_offset=2}, {.byte_offset=4}, {.byte_offset=6},
            {.byte_offset=8}, {.byte_offset=9}, {.byte_offset=10}, {.byte_offset=11},
        };
        assert_int_equal(sulfur_graphics_font_positions(font, mixed, 20, positions, 8), SULFUR_STATUS_SUCCESS);
        assert_true(positions[0].leading > positions[1].leading);
        assert_true(positions[5].leading < positions[6].leading && positions[6].leading < positions[7].leading);
        float width;
        assert_int_equal(sulfur_graphics_font_measure(font, mixed, 20, &width), SULFUR_STATUS_SUCCESS);
        assert_float_equal(positions[0].leading, width, 0.01);
        double x = pass ? 305 : 15;
        pointer(&test, SULFUR_INPUT_POINTER_MOVED, x, 30);
        pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, x, 30);
        pointer(&test, SULFUR_INPUT_BUTTON_RELEASED, x, 30);
        size_t anchor, caret;
        assert_int_equal(sulfur_ui_text_field_get_selection(field, &anchor, &caret), SULFUR_STATUS_SUCCESS);
        assert_int_equal(caret, pass ? 0 : 9);
        key(&test, pass ? KEY_LEFT : KEY_RIGHT, 0U);
        assert_int_equal(sulfur_ui_text_field_get_selection(field, &anchor, &caret), SULFUR_STATUS_SUCCESS);
        assert_int_equal(caret, pass ? 2 : 10);
    }
    if (count) {
        bool arabic;
        assert_int_equal(sulfur_graphics_font_has_glyph(fonts[0], 0x0644, &arabic), SULFUR_STATUS_SUCCESS);
        if (arabic) {
            float joined, lam, alef;
            assert_int_equal(sulfur_graphics_font_measure(font, "\u0644\u0627", 20, &joined), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_font_measure(font, "\u0644", 20, &lam), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_font_measure(font, "\u0627", 20, &alef), SULFUR_STATUS_SUCCESS);
            assert_true(joined < lam + alef);
        }
    }
    if (count == 2) {
        bool covered;
        assert_int_equal(sulfur_graphics_font_has_glyph(fonts[1], 0x4e2d, &covered), SULFUR_STATUS_SUCCESS);
        assert_true(covered);
        float actual, expected;
        assert_int_equal(sulfur_graphics_font_measure(font, "\u4e2d\u6587", 20, &actual), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_font_measure(fonts[1], "\u4e2d\u6587", 20, &expected), SULFUR_STATUS_SUCCESS);
        assert_float_equal(actual, expected, 0.01);
    }
    assert_int_equal(sulfur_ui_set_text_preferences(test.ui, NULL, 0, false), SULFUR_STATUS_SUCCESS);
    release(&test);
    while (count) assert_int_equal(sulfur_graphics_font_destroy(fonts[--count]), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_font_release(&graphics.symbol_font);
    sulfur_graphics_font_release(font);
}

static void menu_nested_and_placement(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test, SULFUR_UI_DROPDOWN_MENU);
    const sulfur_ui_dropdown_item items[] = {
        {.id = 1, .label = "Export", .shortcut = "Ctrl+E"},
        {.id = 2, .parent_id = 1, .label = "PNG", .value = 91},
        {.id = 3, .parent_id = 1, .label = "Disabled", .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED},
        {.id = 4, .parent_id = 1, .label = "SVG", .value = 97},
        {.id = 5, .flags = SULFUR_UI_DROPDOWN_ITEM_SEPARATOR},
        {.id = 6, .label = "Checked", .value = 8,
            .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(test.dropdown, items, sizeof items / sizeof items[0]),
        SULFUR_STATUS_SUCCESS);
    const sulfur_ui_dropdown_item duplicate[] = {{.id = 10, .label = "X"}, {.id = 10, .label = "Y"}};
    assert_int_equal(sulfur_ui_dropdown_set_items(test.dropdown, duplicate, 2U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_dropdown_set_popup_height(test.dropdown, 98), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 50, 160);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 50, 160);
    pointer(&test, SULFUR_INPUT_BUTTON_RELEASED, 50, 160);
    sulfur_ui_rect root;
    assert_true(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(sulfur_ui_dropdown_get_popup_bounds(test.dropdown, &root), SULFUR_STATUS_SUCCESS);
    assert_true(root.y + root.height <= 144.0 && root.height <= 98.0);
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(test.ui, &focused), SULFUR_STATUS_SUCCESS);
    sulfur_ui_dropdown_accessibility info;
    assert_int_equal(sulfur_ui_dropdown_get_accessibility(test.dropdown, 1U, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.control.role, SULFUR_UI_ROLE_MENU_ITEM);
    assert_true(info.control.focused);
    assert_true(info.has_popup);
    assert_string_equal(info.shortcut, "Ctrl+E");
    key(&test, KEY_RIGHT, 0U);
    assert_true(sulfur_ui_modal_is_open(test.ui->modals[test.ui->modal_count - 1U]));
    sulfur_ui_rect sub;
    assert_int_equal(sulfur_ui_modal_get_bounds(test.ui->modals[test.ui->modal_count - 1U], &sub),
        SULFUR_STATUS_SUCCESS);
    assert_true(sub.x > root.x);
    key(&test, KEY_LEFT, 0U);
    assert_int_equal(sulfur_ui_set_text_preferences(test.ui, NULL, 0, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_dropdown_control(test.dropdown),
        (sulfur_ui_rect){180, 144, 168, 36}), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_LEFT, 0U);
    assert_int_equal(sulfur_ui_dropdown_get_popup_bounds(test.dropdown, &root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_bounds(test.ui->modals[test.ui->modal_count - 1U], &sub),
        SULFUR_STATUS_SUCCESS);
    assert_true(sub.x >= 0 && sub.x < root.x && sub.y + sub.height <= 200);
    key(&test, KEY_DOWN, 0U);
    key(&test, KEY_ENTER, 0U);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    flush(&test);
    assert_int_equal(test.actions, 1U);
    assert_int_equal(test.last.choice.item_id, 4U);
    assert_int_equal(test.last.choice.value, 97U);
    assert_string_equal(test.label, "SVG");
    assert_int_equal(sulfur_ui_get_focus(test.ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, sulfur_ui_dropdown_control(test.dropdown));

    assert_int_equal(sulfur_ui_dropdown_open(test.dropdown), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_END, 0U);
    key(&test, KEY_ENTER, 0U);
    assert_true(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(sulfur_ui_dropdown_get_accessibility(test.dropdown, 6U, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.checkable);
    assert_true(info.checked);
    assert_int_equal(sulfur_ui_dropdown_set_item_checked(test.dropdown, 6U, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_get_accessibility(test.dropdown, 6U, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.checked);
    flush(&test);
    assert_int_equal(test.actions, 2U);
    assert_int_equal(test.last.choice.item_id, 6U);
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 340, 10);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 340, 10);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_string_equal(sulfur_ui_dropdown_control(test.dropdown)->content->text, "Choose an item");
    release(&test);
}

static void select_navigation_scroll_and_events(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test, SULFUR_UI_DROPDOWN_SELECT);
    const sulfur_ui_dropdown_item items[] = {
        {.id = 10, .label = "One", .value = 200},
        {.id = 11, .label = "Two", .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED},
        {.id = 12, .label = "Three", .value = 400},
        {.id = 13, .label = "Four", .value = 500},
        {.id = 14, .label = "Five", .value = 600},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(test.dropdown, items, 5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(selection(&test).item_id, 10U);
    assert_int_equal(sulfur_ui_dropdown_select(test.dropdown, 0U, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_dropdown_set_popup_height(test.dropdown, 70.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_open(test.dropdown), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *modal = test.ui->modals[test.ui->modal_count - 1U];
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_dropdown_get_popup_bounds(test.dropdown, &bounds), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_CONTACT_BEGAN, bounds.x + 50, bounds.y + 27);
    pointer(&test, SULFUR_INPUT_CONTACT_MOVED, bounds.x + 50, bounds.y + 8);
    pointer(&test, SULFUR_INPUT_CONTACT_ENDED, bounds.x + 50, bounds.y + 8);
    sulfur_pane_scroll scroll;
    assert_int_equal(sulfur_pane_get_scroll(modal->layout_pane, &scroll), SULFUR_STATUS_SUCCESS);
    assert_true(scroll.y > 0.0);
    assert_int_equal(selection(&test).item_id, 10U);
    key(&test, KEY_DOWN, 0U);
    key(&test, KEY_END, 0U);
    assert_int_equal(sulfur_pane_get_scroll(modal->layout_pane, &scroll), SULFUR_STATUS_SUCCESS);
    assert_true(scroll.y > 50.0);
    key(&test, KEY_ENTER, 0U);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(selection(&test).value, 600U);
    flush(&test);
    assert_int_equal(test.changes, 1U);
    assert_int_equal(test.last.previous.item_id, 10U);
    assert_string_equal(test.label, "Five");
    assert_int_equal(sulfur_ui_dropdown_select(test.dropdown, 14U, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_allow_empty(test.dropdown, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_select(test.dropdown, 0U, true), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_int_equal(test.changes, 2U);
    assert_null(selection(&test).label);
    release(&test);
}

static bool by_value(const sulfur_ui_dropdown_item *item, const char *query, void *user)
{
    (void)user;
    return query[0] == '\0' || item->value == 10U;
}

static void typeahead_filter_cancel_and_custom(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test, SULFUR_UI_DROPDOWN_TYPEAHEAD);
    const sulfur_ui_dropdown_item items[] = {
        {.id = 1, .label = "Zürich", .value = 8},
        {.id = 2, .label = "Basel", .value = 10},
        {.id = 3, .label = "Bern", .value = 14},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(test.dropdown, items, 3), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "ZÜR"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(selection(&test).item_id, 0U);
    key(&test, KEY_ENTER, 0U);
    assert_int_equal(selection(&test).item_id, 1U);
    assert_string_equal(selection(&test).label, "Zürich");
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "Be"), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_ESC, 0U);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_string_equal(sulfur_ui_dropdown_get_query(test.dropdown), "");
    assert_string_equal(sulfur_ui_dropdown_control(test.dropdown)->content->text, "Zürich");
    assert_int_equal(sulfur_ui_dropdown_set_filter(test.dropdown, by_value, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "xy"), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_ENTER, 0U);
    assert_int_equal(selection(&test).item_id, 2U);

    assert_int_equal(sulfur_ui_dropdown_set_filter(test.dropdown, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "New place"), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_ENTER, 0U);
    assert_true(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(selection(&test).item_id, 2U);
    assert_int_equal(sulfur_ui_dropdown_set_allow_custom(test.dropdown, true), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_ENTER, 0U);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_true(selection(&test).custom);
    assert_string_equal(selection(&test).label, "New place");
    flush(&test);
    assert_int_equal(test.changes, 3U);
    assert_true(test.last.choice.custom);
    release(&test);
}

static void async_results_and_teardown(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test, SULFUR_UI_DROPDOWN_TYPEAHEAD);
    assert_int_equal(sulfur_ui_dropdown_set_async(test.dropdown, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "old"), SULFUR_STATUS_SUCCESS);
    flush(&test);
    uint64_t stale = test.last.request_id;
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "new"), SULFUR_STATUS_SUCCESS);
    flush(&test);
    uint64_t active = test.last.request_id;
    assert_true(active > stale);
    assert_string_equal(test.query, "new");
    sulfur_ui_dropdown_item result = {.id = 2, .label = "Provider match", .value = 7};
    assert_int_equal(sulfur_ui_dropdown_supply(test.dropdown, stale, &result, 1), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_dropdown_supply(test.dropdown, active, &result, 1), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_ENTER, 0U);
    assert_int_equal(selection(&test).value, 7U);
    assert_int_equal(sulfur_ui_dropdown_set_query(test.dropdown, "fresh"), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_int_equal(sulfur_ui_dropdown_supply(test.dropdown, test.last.request_id, NULL, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(selection(&test).item_id, 2U);
    assert_true(sulfur_ui_dropdown_is_open(test.dropdown));
    release(&test);
}

static void input_session_clipboard_and_controller(void **state)
{
    (void)state;
    fixture test = {0};
    assert_int_equal(sulfur_event_context_create(NULL, &test.events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(test.events, NULL, &test.loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&test.input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(test.input, SULFUR_INPUT_BACKEND_APPLICATION),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(test.input, test.loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .context_id = 19U, .window_id = 3U, .width = 360.0, .height = 200.0,
        .events = test.events, .input = test.input, .loop = test.loop,
    }, &test.ui), SULFUR_STATUS_SUCCESS);
    const sulfur_input_control keyboard_controls[] = {
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = KEY_V},
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = KEY_A},
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = KEY_C},
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = KEY_X},
    };
    sulfur_input_device_id keyboard;
    assert_int_equal(sulfur_input_device_register(test.input, &(sulfur_input_device_information){
        .backend = SULFUR_INPUT_BACKEND_APPLICATION, .classification = SULFUR_INPUT_CLASS_KEYBOARD,
        .name = "Test keyboard", .virtual_device = true,
    }, keyboard_controls, 4U, &keyboard), SULFUR_STATUS_SUCCESS);
    const sulfur_input_control controller_controls[] = {
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = BTN_DPAD_DOWN},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = BTN_SOUTH},
    };
    sulfur_input_device_id controller;
    assert_int_equal(sulfur_input_device_register(test.input, &(sulfur_input_device_information){
        .backend = SULFUR_INPUT_BACKEND_APPLICATION, .classification = SULFUR_INPUT_CLASS_CONTROLLER,
        .name = "Test controller", .virtual_device = true,
    }, controller_controls, 2U, &controller), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_create(test.ui, SULFUR_UI_DROPDOWN_TYPEAHEAD, "Search", &test.dropdown),
        SULFUR_STATUS_SUCCESS);
    const sulfur_ui_dropdown_item items[] = {
        {.id = 10U, .label = "Bern"}, {.id = 20U, .label = "Berlin"},
    };
    assert_int_equal(sulfur_ui_dropdown_set_items(test.dropdown, items, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(test.ui, sulfur_ui_dropdown_control(test.dropdown), true),
        SULFUR_STATUS_SUCCESS);
    sulfur_input_text_session_id session = 0;
    assert_int_equal(sulfur_input_text_session_get_active(test.input, 3U, &session), SULFUR_STATUS_SUCCESS);
    assert_true(session != 0U);
    assert_int_equal(sulfur_input_text_inject(test.input, 3U, session, keyboard, SULFUR_INPUT_TEXT_PREEDIT,
        "B", 1U, 0U, 1U, 0U, 0U, true), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_string_equal(sulfur_ui_dropdown_get_query(test.dropdown), "");
    assert_int_equal(sulfur_input_text_inject(test.input, 3U, session, keyboard, SULFUR_INPUT_TEXT_COMMITTED,
        "B", 0U, 0U, 0U, 0U, 0U, true), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_string_equal(sulfur_ui_dropdown_get_query(test.dropdown), "B");
    assert_true(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(sulfur_input_clipboard_offer(test.input, 3U, NULL, 0U, "text/plain", "er", 2U),
        SULFUR_STATUS_SUCCESS);
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test.ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .device_id = keyboard, .window_id = 3U,
        .control_index = 0U, .modifiers = SULFUR_INPUT_MOD_CONTROL,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    flush(&test);
    assert_string_equal(sulfur_ui_dropdown_get_query(test.dropdown), "Ber");
    sulfur_input_event event = {.kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = controller, .window_id = 3U};
    assert_int_equal(sulfur_ui_handle_input(test.ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    event.control_index = 1U;
    assert_int_equal(sulfur_ui_handle_input(test.ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(selection(&test).item_id, 20U);
    assert_false(sulfur_ui_dropdown_is_open(test.dropdown));
    assert_int_equal(sulfur_ui_focus_control(test.ui, NULL, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_text_session_get_active(test.input, 3U, &session), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(session, 0U);

    sulfur_ui_text_field *multiline = NULL;
    assert_int_equal(sulfur_ui_text_field_create(test.ui, &multiline), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_configure(multiline, &(sulfur_ui_text_field_configuration){.multiline = true}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_text(multiline, "Start\n"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(test.ui, sulfur_ui_text_field_control(multiline), true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_text_session_get_active(test.input, 3U, &session), SULFUR_STATUS_SUCCESS);
    sulfur_input_text_configuration config;
    assert_int_equal(sulfur_input_text_session_get_configuration(test.input, session, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(config.purpose, SULFUR_INPUT_TEXT_PURPOSE_MULTILINE);
    assert_int_equal(sulfur_input_text_inject(test.input, 3U, session, keyboard, SULFUR_INPUT_TEXT_PREEDIT,
        "é", 2U, 0U, 2U, 0U, 0U, true), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_string_equal(sulfur_ui_text_field_text(multiline), "Start\n");
    assert_int_equal(sulfur_input_text_inject(test.input, 3U, session, keyboard, SULFUR_INPUT_TEXT_COMMITTED,
        "é", 0U, 0U, 0U, 0U, 0U, true), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_string_equal(sulfur_ui_text_field_text(multiline), "Start\né");
    assert_int_equal(sulfur_input_clipboard_offer(test.input, 3U, NULL, 0U, "text/plain", "\r\nEnd", 5U),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_handle_input(test.ui, &(sulfur_input_event){.kind = SULFUR_INPUT_KEY_PRESSED,
        .device_id = keyboard, .window_id = 3U, .control_index = 0U, .modifiers = SULFUR_INPUT_MOD_CONTROL}, &handled),
        SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_string_equal(sulfur_ui_text_field_text(multiline), "Start\né\nEnd");
    for (unsigned places = 0; places <= 2; places += 2) {
        assert_int_equal(sulfur_ui_text_field_configure(multiline, &(sulfur_ui_text_field_configuration){
            .numeric = &(sulfur_ui_numeric_configuration){.minimum = 0, .maximum = 10, .step = 1,
                .value = 3, .decimal_places = places},
        }), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_input_text_session_get_active(test.input, 3U, &session), SULFUR_STATUS_SUCCESS);
        sulfur_input_text_configuration text_config;
        assert_int_equal(sulfur_input_text_session_get_configuration(test.input, session, &text_config),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(text_config.purpose, places ? SULFUR_INPUT_TEXT_PURPOSE_DECIMAL :
            SULFUR_INPUT_TEXT_PURPOSE_NUMBER);
        assert_string_equal(text_config.surrounding_text, places ? "3.00" : "3");
    }
    for (int pass = 0; pass < 2; ++pass) {
        assert_int_equal(sulfur_ui_text_field_set_text(multiline, pass ? "000001234" : "3"), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_text_field_configure(multiline, &(sulfur_ui_text_field_configuration){
            .password = !pass, .digit_format = pass ? "***-**-####" : NULL}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_input_text_session_get_active(test.input, 3U, &session), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_input_text_session_get_configuration(test.input, session, &config), SULFUR_STATUS_SUCCESS);
        assert_int_equal(config.purpose, pass ? SULFUR_INPUT_TEXT_PURPOSE_PIN : SULFUR_INPUT_TEXT_PURPOSE_PASSWORD);
        assert_false(config.allow_surrounding_text);
        assert_null(config.surrounding_text);
        assert_int_equal(sulfur_input_clipboard_offer(test.input, 3U, NULL, 0U, "text/plain", "42", 2U),
            SULFUR_STATUS_SUCCESS);
        const uint32_t shortcuts[] = {1, 2, 3, 0};
        for (size_t i = 0; i < sizeof shortcuts / sizeof shortcuts[0]; ++i) {
            assert_int_equal(sulfur_ui_handle_input(test.ui, &(sulfur_input_event){
                .kind = SULFUR_INPUT_KEY_PRESSED, .window_id = 3U, .device_id = keyboard, .control_index = shortcuts[i],
                .modifiers = SULFUR_INPUT_MOD_CONTROL}, &handled), SULFUR_STATUS_SUCCESS);
            assert_true(handled);
            if (i == 2) {
                assert_string_equal(sulfur_ui_text_field_text(multiline), pass ? "000001234" : "3.00");
            }
        }
        flush(&test);
        assert_string_equal(sulfur_ui_text_field_text(multiline), "42");
        assert_int_equal(sulfur_input_text_session_get_configuration(test.input, session, &config), SULFUR_STATUS_SUCCESS);
        assert_null(config.surrounding_text);
    }
    release(&test);
}

static void destroy_from_invalidation(void *user)
{
    sulfur_ui_dropdown **pending = user;
    if (*pending != NULL) {
        sulfur_ui_dropdown *dropdown = *pending;
        *pending = NULL;
        sulfur_ui_dropdown_destroy(dropdown);
    }
}

static void hide_with_reentrant_invalidation(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_dropdown *dropdown = NULL;
    sulfur_ui_dropdown *pending = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .context_id = 27U, .width = 320.0, .height = 240.0, .events = events,
        .invalidate = destroy_from_invalidation, .invalidate_user = &pending,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_create(ui, SULFUR_UI_DROPDOWN_SELECT, "Choose", &dropdown),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_items(dropdown, &(sulfur_ui_dropdown_item){
        .id = 1U, .label = "Item",
    }, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_open(dropdown), SULFUR_STATUS_SUCCESS);
    pending = dropdown;
    assert_int_equal(sulfur_ui_control_set_visible(sulfur_ui_dropdown_control(dropdown), false),
        SULFUR_STATUS_SUCCESS);
    assert_null(pending);
    assert_int_equal(ui->control_count, 0U);
    assert_int_equal(ui->modal_count, 0U);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void multiline_editing_and_layout(void **state)
{
    (void)state;
    fixture test = {0};
    assert_int_equal(sulfur_event_context_create(NULL, &test.events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = test.events, .context_id = 2, .width = 360, .height = 220,
    }, &test.ui), SULFUR_STATUS_SUCCESS);
    sulfur_pane *root = NULL;
    sulfur_ui_text_field *field = NULL;
    assert_int_equal(sulfur_pane_create_detached(&root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_create(test.ui, &field), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_text_field_control(field);
    sulfur_ui_text_field_configuration config = {.multiline = true, .line_height = 20, .max_lines = 4};
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(root, control, 0, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_PERCENT, 100}, .height = {SULFUR_LAYOUT_SIZE_CONTENT, 0},
    }), SULFUR_STATUS_SUCCESS);
    const char text[] = "abcdefghij klmnopqrst uvwxyz\nxy\nabcdefghij";
    assert_int_equal(sulfur_ui_text_field_set_text(field, text), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 10, 300, 200}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect before, after;
    assert_int_equal(sulfur_ui_control_get_bounds(control, &before), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 10, 100, 200}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(control, &after), SULFUR_STATUS_SUCCESS);
    assert_float_equal(after.height - before.height, 20, 0.001);
    assert_true(field->viewport->scroll.max_y > 0);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 10, 300, 200}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(test.ui, control, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_selection(field, 7, 7), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_DOWN, 0);
    assert_int_equal(field->caret, 31);
    key(&test, KEY_DOWN, 0);
    assert_int_equal(field->caret, 39);
    key(&test, KEY_HOME, SULFUR_INPUT_MOD_CONTROL | SULFUR_INPUT_MOD_SHIFT);
    assert_int_equal(field->anchor, 39);
    assert_int_equal(field->caret, 0);
    key(&test, KEY_ENTER, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "\nhij");
    key(&test, KEY_Z, SULFUR_INPUT_MOD_CONTROL);
    assert_string_equal(sulfur_ui_text_field_text(field), text);
    key(&test, KEY_Z, SULFUR_INPUT_MOD_CONTROL | SULFUR_INPUT_MOD_SHIFT);
    assert_string_equal(sulfur_ui_text_field_text(field), "\nhij");

    config.insert_tab = true;
    config.max_characters = 5;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_TAB, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "\n\thij");
    key(&test, KEY_ENTER, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "\n\thij");
    config.multiline = false;
    config.read_only = true;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(field->line_count, 1);
    key(&test, KEY_DELETE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "\n\thij");
    config.multiline = true;
    config.read_only = false;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "e\xcc\x81" "🇨🇦👩‍💻"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_selection(field, 1, 1), SULFUR_STATUS_INVALID_ARGUMENT);
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "e\xcc\x81" "🇨🇦");
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "e\xcc\x81");
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "");
    sulfur_pane_destroy(root);
    release(&test);
}

static sulfur_ui_text_range range_at(const sulfur_ui_text_field *field, size_t index)
{
    sulfur_ui_text_range range;
    assert_int_equal(sulfur_ui_text_field_get_range(field, index, &range), SULFUR_STATUS_SUCCESS);
    return range;
}

static void colored_text_ranges(void **state)
{
    (void)state;
    fixture test = {0};
    assert_int_equal(sulfur_event_context_create(NULL, &test.events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = test.events, .context_id = 4, .width = 360, .height = 220,
    }, &test.ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_text_field *field = NULL;
    assert_int_equal(sulfur_ui_text_field_create(test.ui, &field), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_text_field_control(field);
    assert_int_equal(sulfur_ui_control_set_bounds(control, (sulfur_ui_rect){10, 10, 300, 34}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "let x = 10;"), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_color keyword = {0.8f, 0.3f, 0.9f, 1}, number = {0.9f, 0.6f, 0.2f, 1};
    const sulfur_ui_text_range ranges[] = {{0, 3, keyword}, {8, 2, number}};
    assert_int_equal(sulfur_ui_text_field_set_ranges(NULL, ranges, 2), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_set_ranges(field, NULL, 1), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_set_ranges(field, &(sulfur_ui_text_range){0, 1, {2, 0, 0, 1}}, 1),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_set_ranges(field, &(sulfur_ui_text_range){SIZE_MAX, 2, keyword}, 1),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_set_ranges(field, ranges, 2), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_range_count(field), 2);
    assert_int_equal(sulfur_ui_text_field_get_range(field, 2, &(sulfur_ui_text_range){0}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_float_equal(range_at(field, 1).color.red, 0.9f, 0.0001);

    assert_int_equal(sulfur_ui_focus_control(test.ui, control, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_selection(field, 5, 5), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "let  = 10;");
    assert_int_equal(range_at(field, 0).offset, 0);
    assert_int_equal(range_at(field, 0).length, 3);
    assert_int_equal(range_at(field, 1).offset, 7);
    assert_int_equal(range_at(field, 1).length, 2);

    assert_int_equal(sulfur_ui_text_field_set_selection(field, 8, 8), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_DELETE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "let  = 1;");
    assert_int_equal(range_at(field, 1).offset, 7);
    assert_int_equal(range_at(field, 1).length, 1);

    assert_int_equal(sulfur_ui_text_field_set_selection(field, 0, 3), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "  = 1;");
    assert_int_equal(sulfur_ui_text_field_range_count(field), 1);
    assert_int_equal(range_at(field, 0).offset, 4);

    assert_int_equal(sulfur_ui_text_field_set_ranges(field, NULL, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_range_count(field), 0);
    release(&test);
}

static uint64_t numeric_time(void *user)
{
    return *(const uint64_t *)user;
}

static sulfur_event_flow numeric_event(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    fixture *test = user;
    if (event->kind == SULFUR_UI_NUMERIC_VALUE_CHANGED) {
        ++test->changes;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_ui_text_field *text_field_setup(fixture *test, uint64_t *now)
{
    assert_int_equal(sulfur_event_context_create(NULL, &test->events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(test->events,
        &(sulfur_event_loop_configuration){.clock = numeric_time, .clock_user = now}, &test->loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = test->events, .loop = test->loop, .context_id = 3, .width = 360, .height = 220,
    }, &test->ui), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_event_type, 0, numeric_event, test,
        &subscription), SULFUR_STATUS_SUCCESS);
    sulfur_ui_text_field *field = NULL;
    assert_int_equal(sulfur_ui_text_field_create(test->ui, &field), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_text_field_control(field),
        (sulfur_ui_rect){10, 10, 180, 34}), SULFUR_STATUS_SUCCESS);
    return field;
}

static void replace_selection(fixture *test, const char *text)
{
    key(test, KEY_A, SULFUR_INPUT_MOD_CONTROL);
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_TEXT_COMMITTED, .text = text,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
}

static void formats_and_masks(void **state)
{
    (void)state;
    fixture test = {0};
    uint64_t now = 1;
    sulfur_ui_text_field *field = text_field_setup(&test, &now);
    assert_null(sulfur_ui_text_field_display_text(NULL));
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .password = true, .digit_format = "##"}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .digit_format = "##A"}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .digit_format = "----"}), SULFUR_STATUS_INVALID_ARGUMENT);
    char pattern[] = "(###) ###-####";
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .digit_format = pattern}), SULFUR_STATUS_SUCCESS);
    pattern[0] = '*';
    assert_int_equal(sulfur_ui_text_field_set_text(field, "(202) 555-0147"), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "2025550147");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "(202) 555-0147");
    assert_int_equal(sulfur_ui_text_field_set_text(field, "20255501478"), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "abc"), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .digit_format = "***-**-####"}), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_focus_control(test.ui, sulfur_ui_text_field_control(field), true),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_selection(field, 3, 6), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_display_text(field), "(202) 014-7");
    key(&test, KEY_Z, SULFUR_INPUT_MOD_CONTROL);
    assert_string_equal(sulfur_ui_text_field_display_text(field), "(202) 555-0147");
    replace_selection(&test, "202");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "(202");
    replace_selection(&test, "2025550147");
    replace_selection(&test, "12345678901");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "(202) 555-0147");
    replace_selection(&test, "000001234");
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .digit_format = "***-**-####"}), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_display_text(field), "***-**-1234");
    replace_selection(&test, "000-00");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "***-**");
    replace_selection(&test, "000-00-1234");
    assert_string_equal(sulfur_ui_text_field_text(field), "000001234");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "***-**-1234");
    key(&test, KEY_Z, SULFUR_INPUT_MOD_CONTROL);
    assert_string_equal(sulfur_ui_text_field_text(field), "000001234");
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){
        .password = true}), SULFUR_STATUS_SUCCESS);
    replace_selection(&test, "e\xcc\x81" "👩‍💻a");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "•••");
    key(&test, KEY_LEFT, 0);
    key(&test, KEY_BACKSPACE, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "e\xcc\x81" "a");
    assert_string_equal(sulfur_ui_text_field_display_text(field), "••");
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){0}), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_display_text(field), "e\xcc\x81" "a");
    release(&test);
}

static void numeric_editing(void **state)
{
    (void)state;
    uint64_t now = 1;
    fixture test = {0};
    sulfur_ui_text_field *field = text_field_setup(&test, &now);
    sulfur_ui_control *control = sulfur_ui_text_field_control(field);
    double value;
    assert_int_equal(sulfur_ui_text_field_get_value(field, &value), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_text_field_set_value(field, 0), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_numeric_configuration number = {.minimum = -5, .maximum = 5, .step = 0.1, .value = -0.25,
        .decimal_places = 2};
    sulfur_ui_text_field_configuration config = {.numeric = &number};
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    number.step = 0;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_INVALID_RANGE);
    number.step = 0.001;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_INVALID_RANGE);
    number.step = 0.1;
    config.max_characters = 4;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_INVALID_RANGE);
    config.max_characters = 5;
    config.multiline = true;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.multiline = false;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_text_field_set_value(field, NAN), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "5.01"), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_text_field_set_text(field, "3e2"), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(sulfur_ui_text_field_text(field), "-0.25");
    assert_int_equal(sulfur_ui_focus_control(test.ui, control, true), SULFUR_STATUS_SUCCESS);
    size_t anchor, caret;
    assert_int_equal(sulfur_ui_text_field_get_selection(field, &anchor, &caret), SULFUR_STATUS_SUCCESS);
    assert_int_equal(anchor, 0);
    assert_int_equal(caret, 5);
    replace_selection(&test, "-");
    assert_string_equal(sulfur_ui_text_field_text(field), "-");
    assert_int_equal(sulfur_ui_text_field_get_value(field, &value), SULFUR_STATUS_SUCCESS);
    assert_double_equal(value, -0.25, 1e-9);
    key(&test, KEY_ESC, 0);
    replace_selection(&test, ".");
    key(&test, KEY_ENTER, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "-0.25");
    replace_selection(&test, "3..1");
    assert_string_equal(sulfur_ui_text_field_text(field), "-0.25");
    replace_selection(&test, "-.125");
    key(&test, KEY_ENTER, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "-0.13");
    flush(&test);
    assert_int_equal(test.changes, 1);
    replace_selection(&test, "99");
    assert_int_equal(sulfur_ui_focus_control(test.ui, NULL, false), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "5.00");
    assert_int_equal(sulfur_ui_focus_control(test.ui, control, true), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_UP, 0);
    flush(&test);
    assert_int_equal(test.changes, 2);
    key(&test, KEY_PAGEDOWN, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "4.00");
    assert_int_equal(sulfur_ui_text_field_set_value(field, 0), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 10; ++i) {
        key(&test, KEY_UP, 0);
    }
    assert_string_equal(sulfur_ui_text_field_text(field), "1.00");
    key(&test, KEY_Z, SULFUR_INPUT_MOD_CONTROL);
    assert_string_equal(sulfur_ui_text_field_text(field), "0.90");
    key(&test, KEY_Y, SULFUR_INPUT_MOD_CONTROL);
    key(&test, KEY_DOWN, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "0.90");
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(control, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_SPIN_BUTTON);
    assert_true(info.has_numeric_value);
    assert_double_equal(info.current_value, 0.9, 1e-9);
    assert_double_equal(info.step_size, 0.1, 1e-9);
    assert_int_equal(sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_configuration){0}), SULFUR_STATUS_SUCCESS);
    replace_selection(&test, "ok");
    assert_string_equal(sulfur_ui_text_field_text(field), "ok");
    release(&test);
}

static void numeric_pointer_repeat(void **state)
{
    (void)state;
    uint64_t now = 1;
    fixture test = {0};
    sulfur_ui_text_field *field = text_field_setup(&test, &now);
    sulfur_ui_control *control = sulfur_ui_text_field_control(field);
    sulfur_ui_text_field_configuration config = {.numeric = &(sulfur_ui_numeric_configuration){
        .minimum = 0, .maximum = 9, .step = 2, .value = 4}};
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 175, 18);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 175, 18);
    assert_string_equal(sulfur_ui_text_field_text(field), "6");
    now += 400000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "8");
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 75, 20);
    now += 80000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "8");
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 175, 18);
    now += 80000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "9");
    pointer(&test, SULFUR_INPUT_BUTTON_RELEASED, 175, 18);
    pointer(&test, SULFUR_INPUT_POINTER_MOVED, 175, 36);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 175, 36);
    pointer(&test, SULFUR_INPUT_BUTTON_RELEASED, 175, 36);
    assert_string_equal(sulfur_ui_text_field_text(field), "7");
    replace_selection(&test, "1.5");
    assert_string_equal(sulfur_ui_text_field_text(field), "7");
    replace_selection(&test, "-9999999999999999999999999999999999");
    key(&test, KEY_ENTER, 0);
    assert_string_equal(sulfur_ui_text_field_text(field), "0");
    config.read_only = true;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 175, 36);
    pointer(&test, SULFUR_INPUT_BUTTON_RELEASED, 175, 36);
    assert_string_equal(sulfur_ui_text_field_text(field), "4");
    config.read_only = false;
    assert_int_equal(sulfur_ui_text_field_configure(field, &config), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 175, 36);
    assert_int_equal(sulfur_ui_control_set_enabled(control, false), SULFUR_STATUS_SUCCESS);
    now += 500000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_ui_text_field_text(field), "2");
    assert_int_equal(sulfur_ui_control_set_enabled(control, true), SULFUR_STATUS_SUCCESS);
    pointer(&test, SULFUR_INPUT_BUTTON_PRESSED, 175, 36);
    sulfur_ui_text_field_destroy(field);
    now += 500000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    release(&test);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(multilingual_positions),
        cmocka_unit_test(menu_nested_and_placement),
        cmocka_unit_test(select_navigation_scroll_and_events),
        cmocka_unit_test(typeahead_filter_cancel_and_custom),
        cmocka_unit_test(async_results_and_teardown),
        cmocka_unit_test(input_session_clipboard_and_controller),
        cmocka_unit_test(hide_with_reentrant_invalidation),
        cmocka_unit_test(multiline_editing_and_layout),
        cmocka_unit_test(colored_text_ranges),
        cmocka_unit_test(formats_and_masks),
        cmocka_unit_test(numeric_editing),
        cmocka_unit_test(numeric_pointer_repeat),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
