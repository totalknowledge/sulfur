#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include <math.h>
#include <stdlib.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_slider *slider;
    sulfur_ui_slider_event changes[64];
    size_t change_count;
} fixture;

static sulfur_event_flow on_slider(const void *payload, void *user)
{
    fixture *test = user;
    if (test->change_count < 64U) {
        test->changes[test->change_count++] =
            *(const sulfur_ui_slider_event *)payload;
    }
    return SULFUR_EVENT_CONTINUE;
}

static int setup(void **state)
{
    fixture *test = calloc(1U, sizeof(*test));
    if (test == NULL) return -1;
    sulfur_status status = sulfur_event_context_create(NULL, &test->events);
    sulfur_ui_configuration config = {
        .events = test->events, .context_id = 71U,
        .width = 400.0, .height = 300.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &test->ui);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(test->events, &sulfur_ui_slider_event_type,
            0, on_slider, test, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(test->ui, &test->slider);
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

static double value(fixture *test)
{
    double current = NAN;
    assert_int_equal(sulfur_ui_slider_get_value(test->slider, &current),
        SULFUR_STATUS_SUCCESS);
    return current;
}

static void input(fixture *test, sulfur_input_event_kind kind, uint32_t code,
                  double x, double y, uint64_t contact)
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

static void test_values_and_steps(void **state)
{
    fixture *test = *state;
    assert_true(value(test) == 0.0);
    assert_int_equal(sulfur_ui_slider_set_range(test->slider, -10.0, 10.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, 5.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, -2.5, false),
        SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 0.0);
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 9.0, true),
        SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 10.0);
    dispatch(test);
    assert_int_equal(test->change_count, 1U);
    assert_int_equal(test->changes[0].kind, SULFUR_UI_SLIDER_VALUE_CHANGED);
    assert_int_equal(test->changes[0].source, SULFUR_UI_SOURCE_PROGRAMMATIC);
    assert_int_equal(test->changes[0].thumb, SULFUR_UI_SLIDER_SINGLE_THUMB);
    assert_true(test->changes[0].lower == 10 && test->changes[0].upper == 10);
    assert_int_equal(test->changes[0].context_id, 71U);
    assert_int_equal(test->changes[0].control_id,
        sulfur_ui_control_id(sulfur_ui_slider_control(test->slider)));
    assert_int_equal(sulfur_ui_slider_set_range(test->slider, 0.0, 10.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, 3.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 8.0, false),
        SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 9.0);
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 9.6, false),
        SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 10.0);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, 0.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 2.25, false),
        SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 2.25);
}

static void test_invalid_configuration(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_slider_set_handle_outline(NULL, 1, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_handle_outline(test->slider, -1, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_handle_outline(test->slider, NAN, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_handle_outline(test->slider, 1,
        &(sulfur_graphics_color){1, 0, 0, 1.5f}), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_slider_set_range(test->slider, 5.0, 5.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_range(test->slider, -INFINITY, 10.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, -1.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, NAN),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_step(test->slider, 1e-20),
        SULFUR_STATUS_INVALID_ARGUMENT);
    double minimum = NAN;
    double maximum = NAN;
    assert_int_equal(sulfur_ui_slider_get_range(test->slider, &minimum, &maximum),
        SULFUR_STATUS_SUCCESS);
    assert_true(minimum == 0.0 && maximum == 100.0);
    assert_true(value(test) == 0.0);
}

static void test_pointer_drag_and_capture(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 9.0, 16.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 9.0, 16.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 80.0, 16.0, 0U);
    assert_true(fabs(value(test) - 50.0) < 0.001);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 300.0, 16.0, 0U);
    assert_true(value(test) == 100.0);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 300.0, 16.0, 0U);
    dispatch(test);
    assert_true(test->change_count >= 4U);
    assert_int_equal(test->changes[0].kind, SULFUR_UI_SLIDER_DRAG_STARTED);
    assert_int_equal(test->changes[test->change_count - 1U].kind,
        SULFUR_UI_SLIDER_VALUE_COMMITTED);
}

static void test_commit_cancel_and_keyboard(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 20.0, false),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_update_mode(test->slider,
        SULFUR_UI_SLIDER_COMMIT_ON_RELEASE), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 37.4, 16.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 37.4, 16.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 120.0, 16.0, 0U);
    double preview = 0.0;
    assert_int_equal(sulfur_ui_slider_get_preview(test->slider, &preview),
        SULFUR_STATUS_SUCCESS);
    assert_true(preview > 70.0);
    assert_true(value(test) == 20.0);
    input(test, SULFUR_INPUT_KEY_PRESSED, 1U, 0.0, 0.0, 0U);
    assert_true(value(test) == 20.0);
    assert_int_equal(sulfur_ui_slider_get_preview(test->slider, &preview),
        SULFUR_STATUS_SUCCESS);
    assert_true(preview == 20.0);
    assert_int_equal(sulfur_ui_focus_control(test->ui,
        sulfur_ui_slider_control(test->slider), true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 106U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_REPEATED, 106U, 0.0, 0.0, 0U);
    assert_true(value(test) == 22.0);
    input(test, SULFUR_INPUT_KEY_PRESSED, 107U, 0.0, 0.0, 0U);
    assert_true(value(test) == 100.0);
    dispatch(test);
    bool cancelled = false;
    for (size_t i = 0U; i < test->change_count; ++i) {
        if (test->changes[i].kind == SULFUR_UI_SLIDER_DRAG_CANCELLED) {
            cancelled = true;
        }
    }
    assert_true(cancelled);
}

static void test_touch_and_accessibility(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_slider_set_orientation(test->slider,
        SULFUR_UI_SLIDER_VERTICAL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(
        sulfur_ui_slider_control(test->slider),
        (sulfur_ui_rect){0.0, 0.0, 32.0, 160.0}), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 16.0, 151.0, 7U);
    input(test, SULFUR_INPUT_CONTACT_MOVED, 0U, 16.0, 80.0, 7U);
    assert_true(fabs(value(test) - 50.0) < 0.001);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0U, 16.0, 80.0, 7U);
    sulfur_ui_accessibility info = {0};
    assert_int_equal(sulfur_ui_control_get_accessibility(
        sulfur_ui_slider_control(test->slider), &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_SLIDER);
    assert_true(info.has_numeric_value);
    assert_true(info.vertical);
    assert_true(fabs(info.current_value - 50.0) < 0.001);
}

static void test_reversed_and_wheel(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_slider_set_reversed(test->slider, true),
        SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 9.0, 16.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 9.0, 16.0, 0U);
    assert_true(value(test) == 100.0);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 9.0, 16.0, 0U);
    input(test, SULFUR_INPUT_SCROLLED, 0U, 9.0, 16.0, 0U);
    assert_true(value(test) == 100.0);
    assert_int_equal(sulfur_ui_slider_set_wheel_increment(test->slider, 5.0),
        SULFUR_STATUS_SUCCESS);
    sulfur_input_event wheel = {
        .kind = SULFUR_INPUT_SCROLLED, .value = 1.0,
        .monotonic_ns = 100000000U,
    };
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &wheel, &handled),
        SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_true(value(test) == 95.0);
    assert_int_equal(sulfur_ui_focus_control(test->ui,
        sulfur_ui_slider_control(test->slider), true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 106U, 0.0, 0.0, 0U);
    assert_true(value(test) == 94.0);
    wheel.value = -1.0;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_true(value(test) == 99.0);
}

static void test_track_page_drag_offset(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_slider_set_value(test->slider, 50.0, false),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_track_click(test->slider,
        SULFUR_UI_SLIDER_TRACK_PAGE), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_page_increment(test->slider, 10.0),
        SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 120.0, 16.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 120.0, 16.0, 0U);
    assert_true(value(test) == 60.0);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 120.0, 16.0, 0U);
    assert_true(value(test) == 60.0);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 120.0, 16.0, 0U);
}

static void check_selection(fixture *test, double lower, double upper)
{
    double a, b;
    assert_int_equal(sulfur_ui_slider_get_selection(test->slider, &a, &b), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(a - lower) < 0.001);
    assert_true(fabs(b - upper) < 0.001);
}

static void test_range_values(void **state)
{
    fixture *test = *state;
    sulfur_ui_slider *slider = test->slider;
    double a, b;
    assert_int_equal(sulfur_ui_slider_get_selection(slider, &a, &b), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 5, 80, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_value(slider, 15, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, true), SULFUR_STATUS_SUCCESS);
    check_selection(test, 15, 100);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 85, 20, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 5, NAN, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 18, 83, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_step(slider, 10), SULFUR_STATUS_SUCCESS);
    check_selection(test, 20, 80);
    dispatch(test);
    assert_int_equal(test->change_count, 2);
    assert_int_equal(test->changes[0].thumb, SULFUR_UI_SLIDER_LOWER_THUMB);
    assert_int_equal(test->changes[1].thumb, SULFUR_UI_SLIDER_UPPER_THUMB);
    for (size_t i = 0; i < 2; ++i) {
        assert_true(test->changes[i].lower == 18 && test->changes[i].upper == 83);
    }
    assert_int_equal(sulfur_ui_slider_set_selection(slider, -1, 101, false), SULFUR_STATUS_SUCCESS);
    check_selection(test, 0, 100);
    assert_int_equal(sulfur_ui_slider_set_range(slider, 20, 72), SULFUR_STATUS_SUCCESS);
    check_selection(test, 20, 72);
    assert_int_equal(sulfur_ui_slider_set_value(slider, 90, true), SULFUR_STATUS_SUCCESS);
    check_selection(test, 72, 72);
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, false), SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 72);
    assert_int_equal(sulfur_ui_slider_set_value(slider, 10, false), SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 20);
}

static void test_range_focus_and_keys(void **state)
{
    fixture *test = *state;
    sulfur_ui_slider *slider = test->slider;
    sulfur_ui_slider *other = NULL;
    assert_int_equal(sulfur_ui_slider_create(test->ui, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 20, 80, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_step(slider, 10), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15, 0, 0, 0);
    input(test, SULFUR_INPUT_KEY_PRESSED, 106, 0, 0, 0);
    check_selection(test, 30, 80);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15, 0, 0, 0);
    input(test, SULFUR_INPUT_KEY_PRESSED, 105, 0, 0, 0);
    check_selection(test, 30, 70);
    sulfur_ui_accessibility lower, upper;
    assert_int_equal(sulfur_ui_slider_get_thumb_accessibility(slider, SULFUR_UI_SLIDER_SINGLE_THUMB, &lower),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_slider_get_thumb_accessibility(slider, SULFUR_UI_SLIDER_LOWER_THUMB, &lower),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_get_thumb_accessibility(slider, SULFUR_UI_SLIDER_UPPER_THUMB, &upper),
        SULFUR_STATUS_SUCCESS);
    assert_true(upper.focused && !lower.focused && lower.bounds.x < upper.bounds.x);
    assert_true(upper.minimum_value == 30 && lower.maximum_value == 70);
    assert_true(upper.current_value == 70 && lower.current_value == 30);
    assert_string_not_equal(lower.name, upper.name);
    input(test, SULFUR_INPUT_KEY_PRESSED, 102, 0, 0, 0);
    check_selection(test, 30, 30);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15, 0, 0, 0);
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(test->ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, sulfur_ui_slider_control(other));
    assert_int_equal(sulfur_ui_focus_next(test->ui, true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 107, 0, 0, 0);
    check_selection(test, 30, 100);
    assert_int_equal(sulfur_ui_focus_next(test->ui, true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 107, 0, 0, 0);
    check_selection(test, 100, 100);
}

static void test_range_wheel_and_track(void **state)
{
    fixture *test = *state;
    sulfur_ui_slider *slider = test->slider;
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 20, 80, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_wheel_increment(slider, 5), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 123, 16, 0);
    sulfur_input_event wheel = {.kind = SULFUR_INPUT_SCROLLED, .value = 1};
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    check_selection(test, 20, 75);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 50, 50, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_handle_input(test->ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    check_selection(test, 45, 50);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 50, 50, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_track_click(slider, SULFUR_UI_SLIDER_TRACK_PAGE), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272, 123, 16, 0);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272, 123, 16, 0);
    check_selection(test, 50, 60);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 80, 16, 0);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272, 80, 16, 0);
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, false), SULFUR_STATUS_SUCCESS);
    assert_true(value(test) == 50);
}

static void test_range_preview_and_overlap(void **state)
{
    fixture *test = *state;
    sulfur_ui_slider *slider = test->slider;
    assert_int_equal(sulfur_ui_slider_set_range_mode(slider, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 20, 80, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_update_mode(slider, SULFUR_UI_SLIDER_COMMIT_ON_RELEASE),
        SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 122.6, 16, 0);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272, 122.6, 16, 0);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 0, 16, 0);
    check_selection(test, 20, 80);
    double lower, upper;
    assert_int_equal(sulfur_ui_slider_get_selection_preview(slider, &lower, &upper), SULFUR_STATUS_SUCCESS);
    assert_true(lower == 20 && upper == 20);
    assert_int_equal(sulfur_ui_slider_get_preview(slider, &lower), SULFUR_STATUS_SUCCESS);
    assert_true(lower == 20);
    input(test, SULFUR_INPUT_KEY_PRESSED, 1, 0, 0, 0);
    dispatch(test);
    assert_int_equal(test->changes[1].kind, SULFUR_UI_SLIDER_PREVIEW_CHANGED);
    assert_int_equal(test->changes[1].thumb, SULFUR_UI_SLIDER_UPPER_THUMB);
    assert_true(test->changes[1].upper == 20 && test->changes[1].lower == 20);
    assert_int_equal(test->changes[2].kind, SULFUR_UI_SLIDER_DRAG_CANCELLED);
    assert_true(test->changes[2].upper == 80);
    check_selection(test, 20, 80);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0, 37.4, 16, 1);
    input(test, SULFUR_INPUT_CONTACT_MOVED, 0, 155, 16, 1);
    assert_int_equal(sulfur_ui_slider_get_selection_preview(slider, &lower, &upper), SULFUR_STATUS_SUCCESS);
    assert_true(lower == 80 && upper == 80);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0, 155, 16, 1);
    check_selection(test, 80, 80);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0, 122.6, 16, 2);
    input(test, SULFUR_INPUT_CONTACT_MOVED, 0, 151, 16, 2);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0, 151, 16, 2);
    check_selection(test, 80, 100);
    dispatch(test);
    sulfur_ui_slider_event last = test->changes[test->change_count - 1];
    assert_int_equal(last.kind, SULFUR_UI_SLIDER_VALUE_COMMITTED);
    assert_int_equal(last.thumb, SULFUR_UI_SLIDER_UPPER_THUMB);
    assert_true(last.lower == 80 && last.upper == 100);
    assert_int_equal(sulfur_ui_slider_set_orientation(slider, SULFUR_UI_SLIDER_VERTICAL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
        (sulfur_ui_rect){0, 0, 32, 160}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_reversed(slider, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_update_mode(slider, SULFUR_UI_SLIDER_LIVE), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 50, 50, false), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0, 16, 80, 3);
    input(test, SULFUR_INPUT_CONTACT_MOVED, 0, 16, 9, 3);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0, 16, 9, 3);
    check_selection(test, 0, 50);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0, 16, 151, 4);
    check_selection(test, 0, 100);
    assert_int_equal(sulfur_ui_slider_set_selection(slider, 30, 70, false), SULFUR_STATUS_SUCCESS);
    check_selection(test, 30, 70);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_values_and_steps, setup, teardown),
        cmocka_unit_test_setup_teardown(test_invalid_configuration, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pointer_drag_and_capture, setup, teardown),
        cmocka_unit_test_setup_teardown(test_commit_cancel_and_keyboard, setup, teardown),
        cmocka_unit_test_setup_teardown(test_touch_and_accessibility, setup, teardown),
        cmocka_unit_test_setup_teardown(test_reversed_and_wheel, setup, teardown),
        cmocka_unit_test_setup_teardown(test_track_page_drag_offset, setup, teardown),
        cmocka_unit_test_setup_teardown(test_range_values, setup, teardown),
        cmocka_unit_test_setup_teardown(test_range_focus_and_keys, setup, teardown),
        cmocka_unit_test_setup_teardown(test_range_wheel_and_track, setup, teardown),
        cmocka_unit_test_setup_teardown(test_range_preview_and_overlap, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
