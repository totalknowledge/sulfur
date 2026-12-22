#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include "ui/ui_internal.h"

#include <stdlib.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_checkbox *checkbox;
    sulfur_ui_checkbox_event changes[32];
    size_t change_count;
    size_t activations;
} fixture;

static sulfur_event_flow on_change(const void *payload, void *user)
{
    fixture *test = user;
    if (test->change_count < 32U) {
        test->changes[test->change_count++] =
            *(const sulfur_ui_checkbox_event *)payload;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_ui(const void *payload, void *user)
{
    fixture *test = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) ++test->activations;
    return SULFUR_EVENT_CONTINUE;
}

static int setup(void **state)
{
    fixture *test = calloc(1U, sizeof(*test));
    if (test == NULL) return -1;
    sulfur_status status = sulfur_event_context_create(NULL, &test->events);
    sulfur_ui_configuration config = {
        .events = test->events, .context_id = 63U,
        .width = 300.0, .height = 160.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &test->ui);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(test->events, &sulfur_ui_checkbox_event_type,
            0, on_change, test, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(test->events, &sulfur_ui_event_type,
            0, on_ui, test, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(test->ui, &test->checkbox);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(
            sulfur_ui_checkbox_control(test->checkbox),
            (sulfur_ui_rect){10.0, 10.0, 120.0, 32.0});
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_context_destroy(test->ui);
        sulfur_event_context_destroy(test->events);
        free(test);
        return -1;
    }
    *state = test;
    return 0;
}

static int teardown(void **state)
{
    fixture *test = *state;
    sulfur_ui_context_destroy(test->ui);
    sulfur_event_context_destroy(test->events);
    free(test);
    return 0;
}

static void input(fixture *test, sulfur_input_event_kind kind,
    size_t code, double x, double y, uint64_t contact)
{
    sulfur_input_event event = {
        .kind = kind, .control_index = code, .x = x, .y = y,
        .contact_id = contact, .monotonic_ns = 100000000U,
    };
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &event, &handled),
        SULFUR_STATUS_SUCCESS);
}

static void dispatch(fixture *test)
{
    assert_int_equal(sulfur_event_dispatch(test->events, 0U, NULL),
        SULFUR_STATUS_SUCCESS);
}

static sulfur_ui_checkbox_value value(fixture *test)
{
    sulfur_ui_checkbox_value current = SULFUR_UI_CHECKBOX_UNCHECKED;
    assert_int_equal(sulfur_ui_checkbox_get_value(test->checkbox, &current),
        SULFUR_STATUS_SUCCESS);
    return current;
}

static void test_values_and_notification(void **state)
{
    fixture *test = *state;
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
    assert_int_equal(sulfur_ui_checkbox_set_value(test->checkbox,
        SULFUR_UI_CHECKBOX_INDETERMINATE, false), SULFUR_STATUS_SUCCESS);
    dispatch(test);
    assert_int_equal(test->change_count, 0U);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_INDETERMINATE);
    assert_int_equal(sulfur_ui_checkbox_toggle(test->checkbox), SULFUR_STATUS_SUCCESS);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].previous, SULFUR_UI_CHECKBOX_INDETERMINATE);
    assert_int_equal(test->changes[0].value, SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->changes[0].source, SULFUR_UI_SOURCE_PROGRAMMATIC);
    assert_int_equal(test->changes[0].context_id, 63U);
    assert_int_equal(test->changes[0].control_id,
        sulfur_ui_control_id(sulfur_ui_checkbox_control(test->checkbox)));
    assert_int_equal(sulfur_ui_checkbox_set_value(test->checkbox,
        SULFUR_UI_CHECKBOX_CHECKED, true), SULFUR_STATUS_SUCCESS);
    dispatch(test);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(sulfur_ui_checkbox_set_three_state(test->checkbox, true),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_checkbox_toggle(test->checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_INDETERMINATE);
    assert_int_equal(sulfur_ui_checkbox_toggle(test->checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
    assert_int_equal(sulfur_ui_checkbox_set_value(test->checkbox,
        (sulfur_ui_checkbox_value)9, true), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_pointer_capture_and_cancel(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_checkbox_set_text(test->checkbox, "Music"),
        SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 100.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 100.0, 25.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 200.0, 80.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 100.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 100.0, 25.0, 0U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].source, SULFUR_UI_SOURCE_POINTER);
    assert_int_equal(test->activations, 1U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 100.0, 25.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 200.0, 80.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 200.0, 80.0, 0U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->change_count, 1U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 200.0, 80.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 100.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 100.0, 25.0, 0U);
    dispatch(test);
    assert_int_equal(test->change_count, 1U);
}

static void test_keyboard_and_enter(void **state)
{
    fixture *test = *state;
    sulfur_ui_button *action = NULL;
    assert_int_equal(sulfur_ui_button_create(test->ui, &action), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_default(action, true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(test->ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, sulfur_ui_checkbox_control(test->checkbox));
    input(test, SULFUR_INPUT_KEY_PRESSED, 28U, 0.0, 0.0, 0U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
    assert_int_equal(test->activations, 1U);
    input(test, SULFUR_INPUT_KEY_PRESSED, 57U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_REPEATED, 57U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0, 0U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].source, SULFUR_UI_SOURCE_KEYBOARD);
    assert_int_equal(test->activations, 2U);
}

static void test_touch_disable_and_focus_loss(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 25.0, 25.0, 7U);
    input(test, SULFUR_INPUT_CONTACT_CANCELLED, 0U, 25.0, 25.0, 7U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 25.0, 25.0, 8U);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0U, 25.0, 25.0, 8U);
    dispatch(test);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_CHECKED);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].source, SULFUR_UI_SOURCE_TOUCH);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 25.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 25.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 25.0, 25.0, 0U);
    dispatch(test);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(sulfur_ui_control_set_enabled(
        sulfur_ui_checkbox_control(test->checkbox), false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_checkbox_toggle(test->checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
    assert_int_equal(sulfur_ui_control_set_enabled(
        sulfur_ui_checkbox_control(test->checkbox), true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 25.0, 25.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 25.0, 25.0, 0U);
    sulfur_input_event lost = {.kind = SULFUR_INPUT_FOCUS_CHANGED, .focused = false};
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &lost, &handled),
        SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 25.0, 25.0, 0U);
    assert_int_equal(value(test), SULFUR_UI_CHECKBOX_UNCHECKED);
}

static void test_measure_accessibility_and_skins(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_checkbox_set_text(test->checkbox, "Audio output"),
        SULFUR_STATUS_SUCCESS);
    double width = 0.0;
    double height = 0.0;
    assert_int_equal(sulfur_ui_checkbox_measure(test->checkbox, &width, &height),
        SULFUR_STATUS_SUCCESS);
    assert_true(width > 60.0);
    assert_true(height >= 28.0);
    assert_int_equal(sulfur_ui_checkbox_set_placement(test->checkbox,
        SULFUR_UI_CHECKBOX_ABOVE), SULFUR_STATUS_SUCCESS);
    double above_width = 0.0;
    double above_height = 0.0;
    assert_int_equal(sulfur_ui_checkbox_measure(test->checkbox,
        &above_width, &above_height), SULFUR_STATUS_SUCCESS);
    assert_true(above_height > height);
    assert_int_equal(sulfur_ui_control_set_bounds(
        sulfur_ui_checkbox_control(test->checkbox),
        (sulfur_ui_rect){10.0, 10.0, 0.0, 0.0}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility info = {0};
    assert_int_equal(sulfur_ui_control_get_accessibility(
        sulfur_ui_checkbox_control(test->checkbox), &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_CHECKBOX);
    assert_string_equal(info.name, "Audio output");
    assert_false(info.selected);
    assert_int_equal(sulfur_ui_checkbox_set_value(test->checkbox,
        SULFUR_UI_CHECKBOX_INDETERMINATE, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_accessibility(
        sulfur_ui_checkbox_control(test->checkbox), &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.mixed);
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<circle cx='9' cy='9' r='8' fill='#458ad2'/></svg>";
    assert_int_equal(sulfur_ui_checkbox_set_skin_memory(test->checkbox,
        SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
        SULFUR_UI_CHECKBOX_NORMAL, markup, sizeof(markup) - 1U, NULL,
        SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test->checkbox->skins.count, 1U);
    assert_int_equal(sulfur_ui_checkbox_set_skin_svg(test->checkbox,
        SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
        SULFUR_UI_CHECKBOX_NORMAL, NULL, NULL,
        SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0}),
        SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_destroy_with_queued_change(void **state)
{
    fixture *test = *state;
    uint64_t id = sulfur_ui_control_id(sulfur_ui_checkbox_control(test->checkbox));
    assert_int_equal(sulfur_ui_checkbox_toggle(test->checkbox), SULFUR_STATUS_SUCCESS);
    sulfur_ui_checkbox_destroy(test->checkbox);
    test->checkbox = NULL;
    dispatch(test);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].control_id, id);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_values_and_notification, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pointer_capture_and_cancel, setup, teardown),
        cmocka_unit_test_setup_teardown(test_keyboard_and_enter, setup, teardown),
        cmocka_unit_test_setup_teardown(test_touch_disable_and_focus_loss, setup, teardown),
        cmocka_unit_test_setup_teardown(test_measure_accessibility_and_skins, setup, teardown),
        cmocka_unit_test_setup_teardown(test_destroy_with_queued_change, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
