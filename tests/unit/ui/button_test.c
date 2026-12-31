#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include "ui/ui_internal.h"

#include <stdlib.h>
#include <string.h>
#include <threads.h>
#include <time.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_button *first;
    sulfur_ui_button *second;
    sulfur_ui_event received[128];
    size_t received_count;
    size_t invalidations;
} fixture;

static sulfur_event_flow observe(const void *payload, void *user)
{
    fixture *state = user;
    if (state->received_count < 128U) {
        state->received[state->received_count++] = *(const sulfur_ui_event *)payload;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void invalidate(void *user)
{
    ++((fixture *)user)->invalidations;
}

static int setup(void **state)
{
    fixture *test = calloc(1U, sizeof(*test));
    if (test == NULL) return -1;
    if (sulfur_event_context_create(NULL, &test->events) != SULFUR_STATUS_SUCCESS) {
        free(test);
        return -1;
    }
    sulfur_ui_configuration config = {
        .events = test->events, .context_id = 41U,
        .width = 300.0, .height = 200.0,
        .invalidate = invalidate, .invalidate_user = test,
    };
    if (sulfur_ui_context_create(&config, &test->ui) != SULFUR_STATUS_SUCCESS) {
        sulfur_event_context_destroy(test->events);
        free(test);
        return -1;
    }
    sulfur_event_subscription subscription = 0U;
    if (sulfur_event_on(test->events, &sulfur_ui_event_type, 0,
        observe, test, &subscription) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_button_create(test->ui, &test->first) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_button_set_bounds(test->first,
            (sulfur_ui_rect){10.0, 10.0, 100.0, 40.0}) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_button_create(test->ui, &test->second) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_button_set_bounds(test->second,
            (sulfur_ui_rect){120.0, 10.0, 100.0, 40.0}) != SULFUR_STATUS_SUCCESS) {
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

static size_t count_kind(const fixture *test, sulfur_ui_event_kind kind)
{
    size_t count = 0U;
    for (size_t i = 0U; i < test->received_count; ++i) {
        if (test->received[i].kind == kind) ++count;
    }
    return count;
}

static void test_pointer_capture_and_activation(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    sulfur_ui_button_state current = {0};
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.hovered && current.pressed && current.armed && current.focused);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 250.0, 100.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.pressed);
    assert_false(current.armed);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_false(current.pressed);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_RELEASED), 1U);
    assert_true(test->invalidations > 0U);
}

static void test_pointer_cancel_and_outside_origin(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 250.0, 100.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 250.0, 100.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 250.0, 100.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 250.0, 100.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
}

static void test_focus_keyboard_and_toggle(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_button_set_toggle(test->first, true), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    sulfur_ui_button_state current = {0};
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.focused && current.focus_visible);
    input(test, SULFUR_INPUT_KEY_PRESSED, 57U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_REPEATED, 57U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_SELECTED_CHANGED), 1U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.selected);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->second, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.focused);
    input(test, SULFUR_INPUT_KEY_PRESSED, 28U, 0.0, 0.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 2U);
    input(test, SULFUR_INPUT_KEY_PRESSED, 42U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.focused);
}

static void test_disabled_hidden_overlap_and_destroy(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_button_set_bounds(test->second,
        (sulfur_ui_rect){10.0, 10.0, 100.0, 40.0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_stacking(
        sulfur_ui_button_control(test->second), 10), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, sulfur_ui_button_control(test->second));
    assert_int_equal(sulfur_ui_button_set_enabled(test->second, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, sulfur_ui_button_control(test->first));
    assert_int_equal(sulfur_ui_button_set_visible(test->first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);
    assert_int_equal(sulfur_ui_button_set_visible(test->first, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_activate(test->first), SULFUR_STATUS_SUCCESS);
    uint64_t id = sulfur_ui_control_id(sulfur_ui_button_control(test->first));
    sulfur_ui_button_destroy(test->first);
    test->first = NULL;
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    assert_int_equal(test->received[0].control_id, id);
}

static void test_touch_and_svg_hit_mask(void **state)
{
    fixture *test = *state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 40'>"
        "<circle cx='50' cy='20' r='18' fill='white'/></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_hit_svg(
        sulfur_ui_button_control(test->first), svg, NULL, 128U),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 11.0, 11.0, &hit), SULFUR_STATUS_UNSUPPORTED);
    assert_null(hit);
    assert_int_equal(sulfur_ui_control_set_hit_shape(sulfur_ui_button_control(test->first),
        SULFUR_UI_HIT_ELLIPSE, 0.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 11.0, 11.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 60.0, 30.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, sulfur_ui_button_control(test->first));
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 60.0, 30.0, 7U);
    input(test, SULFUR_INPUT_CONTACT_ENDED, 0U, 60.0, 30.0, 7U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 60.0, 30.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 60.0, 30.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 60.0, 30.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    input(test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 60.0, 30.0, 8U);
    input(test, SULFUR_INPUT_CONTACT_CANCELLED, 0U, 60.0, 30.0, 8U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1U);
    sulfur_svg_destroy(svg);
}

static void test_measure_and_accessibility(void **state)
{
    fixture *test = *state;
    assert_int_equal(sulfur_ui_button_set_text(test->first, "Continue"), SULFUR_STATUS_SUCCESS);
    double width = 0.0;
    double height = 0.0;
    assert_int_equal(sulfur_ui_button_measure(test->first, &width, &height),
                     SULFUR_STATUS_SUCCESS);
    assert_true(width > 34.0);
    assert_true(height >= 34.0);
    assert_int_equal(sulfur_ui_button_set_alignment(test->first,
        SULFUR_UI_ALIGN_END, SULFUR_UI_ALIGN_START), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_bounds(test->first,
        (sulfur_ui_rect){10.0, 10.0, 0.0, 0.0}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds = {0};
    assert_int_equal(sulfur_ui_control_get_bounds(sulfur_ui_button_control(test->first),
        &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.width >= width);
    assert_int_equal(sulfur_ui_control_set_accessibility(
        sulfur_ui_button_control(test->first), "Continue task", "Moves onward"),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility info = {0};
    assert_int_equal(sulfur_ui_control_get_accessibility(
        sulfur_ui_button_control(test->first), &info), SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.name, "Continue task");
    assert_string_equal(info.description, "Moves onward");
}

static void test_empty_region_and_disable_during_press(void **state)
{
    fixture *test = *state;
    sulfur_input_event empty = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 250.0, .y = 150.0,
    };
    bool handled = true;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &empty, &handled),
                     SULFUR_STATUS_SUCCESS);
    assert_false(handled);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    assert_int_equal(sulfur_ui_button_set_enabled(test->first, false),
                     SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
}

static void test_focus_loss_cancels_press(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_FOCUS_CHANGED, 0U, 0.0, 0.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
    sulfur_ui_button_state current = {0};
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current),
                     SULFUR_STATUS_SUCCESS);
    assert_false(current.pressed);
    assert_false(current.focused);
}

static void test_pointer_departure_cancels_capture(void **state)
{
    fixture *test = *state;
    sulfur_ui_button_state current = {0};
    input(test, SULFUR_INPUT_POINTER_ENTERED, 0U, 20.0, 20.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.hovered);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_POINTER_LEFT, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_false(current.hovered || current.pressed || current.armed);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1U);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
}

static void test_style_resolution(void **state)
{
    (void)state;
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_SUGGESTED);
    style.states[SULFUR_UI_VISUAL_NORMAL].fields = SULFUR_UI_STYLE_TEXT;
    style.states[SULFUR_UI_VISUAL_NORMAL].values.text =
        (sulfur_graphics_color){0.2f, 0.7f, 0.3f, 1.0f};
    style.states[SULFUR_UI_VISUAL_SELECTED_HOVERED].fields =
        SULFUR_UI_STYLE_BACKGROUND;
    style.states[SULFUR_UI_VISUAL_SELECTED_HOVERED].values.background =
        (sulfur_graphics_color){0.9f, 0.2f, 0.4f, 1.0f};
    sulfur_ui_visual state_values = {
        .selected = true, .hovered = true, .enabled = true,
    };
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, &style, &state_values, &values);
    assert_true(values.text.green == 0.7f);
    assert_true(values.background.red == 0.9f);
    assert_true(values.background.green == 0.2f);
    state_values.enabled = false;
    style.states[SULFUR_UI_VISUAL_DISABLED].fields = SULFUR_UI_STYLE_OPACITY;
    style.states[SULFUR_UI_VISUAL_DISABLED].values.opacity = 0.3;
    sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, &style, &state_values, &values);
    assert_true(values.opacity == 0.3);
}

static void test_explicit_repeat(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop), SULFUR_STATUS_SUCCESS);
    sulfur_ui_configuration config = {
        .events = events, .loop = loop, .context_id = 99U,
        .width = 100.0, .height = 100.0,
    };
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_create(ui, &button), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_bounds(button,
        (sulfur_ui_rect){10.0, 10.0, 60.0, 40.0}), SULFUR_STATUS_SUCCESS);
    fixture observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &sulfur_ui_event_type, 0,
        observe, &observed, &subscription), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_repeat(button, 1000000U, 1000000U),
                     SULFUR_STATUS_SUCCESS);
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 20.0, .y = 20.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .control_index = 272U,
    };
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &moved, &handled), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_handle_input(ui, &pressed, &handled), SULFUR_STATUS_SUCCESS);
    const struct timespec delay = {.tv_nsec = 10000000L};
    (void)thrd_sleep(&delay, NULL);
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(count_kind(&observed, SULFUR_UI_ACTIVATED) >= 1U);
    size_t activations = count_kind(&observed, SULFUR_UI_ACTIVATED);
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_int_equal(sulfur_ui_handle_input(ui, &released, &handled), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count_kind(&observed, SULFUR_UI_ACTIVATED), activations);
    sulfur_ui_context_destroy(ui);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static bool send_input(sulfur_ui_context *context, sulfur_input_event event)
{
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(context, &event, &handled), SULFUR_STATUS_SUCCESS);
    return handled;
}

static void assert_focus(sulfur_ui_context *context, const sulfur_ui_control *expected)
{
    sulfur_ui_control *control = NULL;
    assert_int_equal(sulfur_ui_get_focus(context, &control), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(control, expected);
}

static void test_common_controls_and_navigation(void **state)
{
    fixture *test = *state;
    sulfur_ui_control *first = sulfur_ui_button_control(test->first);
    sulfur_ui_checkbox *checkbox = NULL;
    sulfur_ui_slider *slider = NULL;
    assert_int_equal(sulfur_ui_checkbox_create(test->ui, &checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_create(test->ui, &slider), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *check = sulfur_ui_checkbox_control(checkbox);
    sulfur_ui_control *range = sulfur_ui_slider_control(slider);
    uint64_t first_id = sulfur_ui_control_id(first);
    uint64_t check_id = sulfur_ui_control_id(check);
    uint64_t range_id = sulfur_ui_control_id(range);
    assert_true(first_id < check_id && check_id < range_id);

    const sulfur_ui_rect overlap = {10, 10, 100, 40};
    assert_int_equal(sulfur_ui_control_set_bounds(check, overlap), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(range, overlap), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_stacking(first, 100), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_navigation_order(check, -1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_focusable(sulfur_ui_button_control(test->second), false),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 30, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, first);
    assert_true(send_input(test->ui, (sulfur_input_event){.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = 15}));
    assert_focus(test->ui, check);
    assert_int_equal(sulfur_ui_focus_next(test->ui, false), SULFUR_STATUS_SUCCESS);
    assert_focus(test->ui, first);
    assert_int_equal(sulfur_ui_focus_next(test->ui, true), SULFUR_STATUS_SUCCESS);
    assert_focus(test->ui, check);

    assert_int_equal(sulfur_ui_control_set_enabled(range, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_visible(first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_next(test->ui, false), SULFUR_STATUS_SUCCESS);
    assert_focus(test->ui, check);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 30, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, check);
    assert_int_equal(sulfur_ui_control_set_hit_testable(check, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 30, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);
    assert_focus(test->ui, check);
    assert_int_equal(sulfur_ui_control_set_accepts_input(check, false), SULFUR_STATUS_SUCCESS);
    assert_focus(test->ui, NULL);
    assert_false(send_input(test->ui, (sulfur_input_event){.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = 15}));

    assert_int_equal(sulfur_ui_control_set_size_limits(range, 50, 45, 95, 80), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(range, (sulfur_ui_rect){10, 10, 0, 0}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect actual;
    assert_int_equal(sulfur_ui_control_get_bounds(range, &actual), SULFUR_STATUS_SUCCESS);
    assert_true(actual.width == 95 && actual.height == 45);
    assert_int_equal(sulfur_ui_control_id(first), first_id);
    assert_int_equal(sulfur_ui_control_id(check), check_id);
    sulfur_ui_checkbox_destroy(checkbox);
    assert_int_equal(sulfur_ui_checkbox_create(test->ui, &checkbox), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_control_id(sulfur_ui_checkbox_control(checkbox)) > range_id);
}

static void test_passive_control(void **state)
{
    fixture *test = *state;
    static const sulfur_ui_control_ops passive_ops = {0};
    sulfur_ui_control *passive = calloc(1U, sizeof(*passive));
    assert_non_null(passive);
    assert_int_equal(sulfur_ui_control_register(test->ui, passive, &passive_ops, SULFUR_UI_ROLE_GENERIC,
        (sulfur_ui_rect){10, 10, 100, 40}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_stacking(passive, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_accessibility(passive, "Read only", "Current status"), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility accessible = {0};
    assert_int_equal(sulfur_ui_control_get_accessibility(passive, &accessible), SULFUR_STATUS_SUCCESS);
    assert_int_equal(accessible.role, SULFUR_UI_ROLE_GENERIC);
    assert_string_equal(accessible.name, "Read only");
    assert_false(accessible.can_activate);
    assert_false(accessible.selected);
    double width = 0;
    double height = 0;
    assert_int_equal(sulfur_ui_control_measure(passive, &width, &height), SULFUR_STATUS_SUCCESS);
    assert_true(width == 100 && height == 40);
    assert_int_equal(sulfur_ui_focus_control(test->ui, passive, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_set_hit_testable(passive, true), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 30, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, passive);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 30, 20, 0);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272, 30, 20, 0);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272, 30, 20, 0);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    for (size_t i = 0U; i < test->received_count; ++i) {
        assert_int_not_equal(test->received[i].control_id, sulfur_ui_control_id(passive));
    }
    sulfur_ui_control_destroy(passive);
}

static void test_capture_ownership_and_destruction(void **state)
{
    fixture *test = *state;
    sulfur_input_event pointer = {.kind = SULFUR_INPUT_POINTER_MOVED, .device_id = 2,
        .window_id = 7, .x = 20, .y = 20};
    assert_true(send_input(test->ui, pointer));
    pointer.kind = SULFUR_INPUT_BUTTON_PRESSED;
    pointer.control_index = 272;
    assert_true(send_input(test->ui, pointer));
    sulfur_input_event other = pointer;
    other.kind = SULFUR_INPUT_BUTTON_RELEASED;
    other.device_id = 3;
    assert_false(send_input(test->ui, other));
    other.device_id = 2;
    other.window_id = 8;
    assert_false(send_input(test->ui, other));
    assert_false(send_input(test->ui, (sulfur_input_event){
        .kind = SULFUR_INPUT_DEVICE_DISCONNECTED, .device_id = 3}));
    pointer.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_true(send_input(test->ui, pointer));

    sulfur_input_event touch = {.kind = SULFUR_INPUT_CONTACT_BEGAN, .device_id = 4,
        .window_id = 7, .contact_id = 15, .x = 20, .y = 20};
    assert_true(send_input(test->ui, touch));
    other = touch;
    other.kind = SULFUR_INPUT_CONTACT_ENDED;
    other.device_id = 5;
    assert_false(send_input(test->ui, other));
    other.device_id = 4;
    ++other.contact_id;
    assert_false(send_input(test->ui, other));
    uint64_t id = sulfur_ui_control_id(sulfur_ui_button_control(test->first));
    sulfur_ui_button_destroy(test->first);
    test->first = NULL;
    touch.kind = SULFUR_INPUT_CONTACT_ENDED;
    assert_false(send_input(test->ui, touch));
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1);
    assert_int_equal(test->received[test->received_count - 2U].kind, SULFUR_UI_CANCELLED);
    assert_int_equal(test->received[test->received_count - 2U].control_id, id);
    assert_int_equal(test->received[test->received_count - 1U].kind, SULFUR_UI_FOCUS_LOST);

    assert_int_equal(sulfur_ui_focus_next(test->ui, false), SULFUR_STATUS_SUCCESS);
    sulfur_input_event key = {.kind = SULFUR_INPUT_KEY_PRESSED, .device_id = 8,
        .control_index = 57, .window_id = 7};
    assert_true(send_input(test->ui, key));
    key.kind = SULFUR_INPUT_KEY_RELEASED;
    key.device_id = 9;
    assert_false(send_input(test->ui, key));
    key.device_id = 8;
    assert_true(send_input(test->ui, key));
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 2);
}

static bool destroy_hit(const sulfur_ui_control *control, double x, double y, void *user)
{
    (void)control;
    (void)x;
    (void)y;
    sulfur_ui_button **button = user;
    sulfur_ui_button_destroy(*button);
    *button = NULL;
    return true;
}

static void test_destroy_from_hit_callback(void **state)
{
    fixture *test = *state;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0, 25, 20, 0);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272, 25, 20, 0);
    sulfur_ui_control *control = sulfur_ui_button_control(test->first);
    uint64_t id = sulfur_ui_control_id(control);
    assert_int_equal(sulfur_ui_control_set_hit_callback(control, destroy_hit, &test->first), SULFUR_STATUS_SUCCESS);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272, 25, 20, 0);
    assert_null(test->first);
    assert_focus(test->ui, NULL);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_CANCELLED), 1);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0);
    assert_int_equal(test->received[test->received_count - 2U].control_id, id);
}

static void test_controller_and_text_routing(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_input_context *input_context = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input_context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input_context, SULFUR_INPUT_BACKEND_APPLICATION),
        SULFUR_STATUS_SUCCESS);
    const sulfur_input_control buttons[] = {
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 400},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 401},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 402},
    };
    const sulfur_input_device_information gamepad = {.backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_CONTROLLER, .virtual_device = true};
    sulfur_input_device_id device = 0;
    assert_int_equal(sulfur_input_device_register(input_context, &gamepad, buttons,
        sizeof buttons / sizeof buttons[0], &device), SULFUR_STATUS_SUCCESS);
    const sulfur_ui_configuration config = {.events = events, .input = input_context, .context_id = 51,
        .width = 300, .height = 200, .bindings = {.controller_next = 400,
            .controller_activate = 401, .slider_increase = 402}};
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_checkbox *checkbox = NULL;
    sulfur_ui_slider *slider = NULL;
    assert_int_equal(sulfur_ui_checkbox_create(ui, &checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_create(ui, &slider), SULFUR_STATUS_SUCCESS);
    sulfur_input_event controller = {.kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device};
    assert_true(send_input(ui, controller));
    assert_focus(ui, sulfur_ui_checkbox_control(checkbox));
    controller.control_index = 1;
    assert_true(send_input(ui, controller));
    sulfur_ui_checkbox_value checked = SULFUR_UI_CHECKBOX_UNCHECKED;
    assert_int_equal(sulfur_ui_checkbox_get_value(checkbox, &checked), SULFUR_STATUS_SUCCESS);
    assert_int_equal(checked, SULFUR_UI_CHECKBOX_CHECKED);
    controller.control_index = 0;
    assert_true(send_input(ui, controller));
    assert_focus(ui, sulfur_ui_slider_control(slider));
    controller.control_index = 2;
    assert_true(send_input(ui, controller));
    double value = 0;
    assert_int_equal(sulfur_ui_slider_get_value(slider, &value), SULFUR_STATUS_SUCCESS);
    assert_true(value > 0);
    controller.control_index = 1;
    assert_false(send_input(ui, controller));
    assert_false(send_input(ui, (sulfur_input_event){.kind = SULFUR_INPUT_TEXT_PREEDIT, .text = "a"}));
    assert_false(send_input(ui, (sulfur_input_event){.kind = SULFUR_INPUT_TEXT_COMMITTED, .text = "a"}));
    sulfur_ui_context_destroy(ui);
    sulfur_input_context_destroy(input_context);
    sulfur_event_context_destroy(events);
}

static void test_layout_control_hit_and_modal(void **state)
{
    fixture *test = *state;
    sulfur_pane *root = NULL, *child = NULL;
    assert_int_equal(sulfur_pane_create_detached(&root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&child), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .overflow = SULFUR_LAYOUT_SCROLL,
        .padding = {5, 5, 5, 5}, .gap = 10}), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_PERCENT, 100},
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 40}};
    sulfur_ui_control *first = sulfur_ui_button_control(test->first);
    sulfur_ui_control *second = sulfur_ui_button_control(test->second);
    assert_int_equal(sulfur_pane_insert_control(root, first, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(root, second, 1, &item), SULFUR_STATUS_SUCCESS);
    item.height.value = 20;
    assert_int_equal(sulfur_pane_insert_pane(root, child, 2, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){20, 30, 130, 66}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 35, 40, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, first);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 35, 100, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);
    assert_int_equal(sulfur_pane_set_scroll(root, 0, 45), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 35, 48, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, second);
    assert_int_equal(sulfur_ui_control_set_enabled(second, false), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(second, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x == 25 && bounds.y == 40 && bounds.width == 120 && bounds.height == 40);
    assert_int_equal(sulfur_ui_control_set_enabled(second, true), SULFUR_STATUS_SUCCESS);

    sulfur_ui_modal *modal = NULL;
    sulfur_pane *modal_pane = NULL;
    assert_int_equal(sulfur_ui_modal_create(test->ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_pane(modal, &modal_pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(modal_pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .padding = {5, 7, 5, 7}}), SULFUR_STATUS_SUCCESS);
    item.width = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 100};
    item.height.value = 40;
    assert_int_equal(sulfur_pane_insert_control(modal_pane, second, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_ui_control_get_pane(second), modal_pane);
    assert_int_equal(sulfur_ui_modal_set_content_size(modal, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_centered(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_blocking(modal, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_initial_focus(modal, second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_bounds(modal, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.width == 112 && bounds.height == 56);
    assert_focus(test->ui, second);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 150, 100, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, second);
    sulfur_ui_modal_destroy(modal);
    assert_null(sulfur_ui_control_get_pane(second));
    sulfur_pane_destroy(root);
    assert_null(sulfur_ui_control_get_pane(first));
    sulfur_pane_destroy(child);
}

static void test_localized_row(void **state)
{
    fixture *test = *state;
    sulfur_pane *row = NULL;
    sulfur_ui_control *first = sulfur_ui_button_control(test->first);
    sulfur_ui_control *second = sulfur_ui_button_control(test->second);
    assert_int_equal(sulfur_ui_button_set_text(test->first, "Caf\u00e9 \u4e2d\u6587 \u062d\u0630\u0641 123"),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_text(test->second, "Save draft"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&row), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .padding = {.left = 8, .right = 2}, .gap = 10}), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_FIXED, 90}, .height = {SULFUR_LAYOUT_SIZE_CONTENT, 0}};
    assert_int_equal(sulfur_pane_insert_control(row, first, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(row, second, 1, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(row, (sulfur_layout_rect){0, 0, 200, 150}), SULFUR_STATUS_SUCCESS);
    for (int pass = 0; pass < 3; ++pass) {
        bool rtl = pass == 1;
        assert_int_equal(sulfur_ui_button_set_text(test->second, rtl ? "Save my draft" : "Save draft"),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_set_text_preferences(test->ui, NULL, 0, rtl), SULFUR_STATUS_SUCCESS);
        sulfur_ui_rect a, b;
        assert_int_equal(sulfur_ui_control_get_bounds(first, &a), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_control_get_bounds(second, &b), SULFUR_STATUS_SUCCESS);
        assert_float_equal(a.x, rtl ? 102 : 8, 0.01);
        assert_true(a.height > 34 && a.y + a.height <= 150);
        assert_true(rtl ? b.x + b.width <= a.x : a.x + a.width <= b.x);
        sulfur_ui_control *hit = NULL;
        assert_int_equal(sulfur_ui_hit_test(test->ui, a.x + 10, a.y + 10, &hit), SULFUR_STATUS_SUCCESS);
        assert_ptr_equal(hit, first);
    }
    assert_int_equal(sulfur_ui_button_set_text(test->first,
        "\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587\u4e2d\u6587"), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect wrapped;
    assert_int_equal(sulfur_ui_control_get_bounds(first, &wrapped), SULFUR_STATUS_SUCCESS);
    assert_true(wrapped.height > 34 && wrapped.height <= 150);
    sulfur_pane_destroy(row);
}

static void test_static_label(void **state)
{
    fixture *test = *state;
    sulfur_ui_control *label = NULL;
    assert_int_equal(sulfur_ui_label_create(test->ui, &label), SULFUR_STATUS_SUCCESS);
    char text[] = "Read-only status";
    assert_int_equal(sulfur_ui_control_set_text(label, text), SULFUR_STATUS_SUCCESS);
    text[0] = 'X';
    double width, height;
    assert_int_equal(sulfur_ui_control_measure(label, &width, &height), SULFUR_STATUS_SUCCESS);
    assert_true(width > 0 && height > 0);
    assert_int_equal(sulfur_ui_control_set_bounds(label, (sulfur_ui_rect){10, 10, 100, 40}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_stacking(label, 100), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, sulfur_ui_button_control(test->first));
    assert_int_equal(sulfur_ui_focus_control(test->ui, label, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_activate(label), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(label, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_LABEL);
    assert_false(info.can_activate);
    assert_true(info.enabled && info.visible);
    assert_string_equal(info.name, "Read-only status");
    assert_int_equal(sulfur_ui_control_set_text(label, "Ready"), SULFUR_STATUS_SUCCESS);
    double shorter, next_height;
    assert_int_equal(sulfur_ui_control_measure(label, &shorter, &next_height), SULFUR_STATUS_SUCCESS);
    assert_true(shorter < width && next_height == height);
    assert_int_equal(sulfur_ui_control_get_accessibility(label, &info), SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.name, "Ready");
    assert_int_equal(sulfur_ui_control_set_accessibility(label, "Readiness", NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_accessibility(label, &info), SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.name, "Readiness");
    const char ppm[] = "P6\n2 1\n255\n\xff\x00\x00\x00\xff\x00";
    const char svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 20 10\">"
        "<rect width=\"20\" height=\"10\" fill=\"#00ff00\"/></svg>";
    sulfur_visual *raster = NULL;
    sulfur_visual *vector = NULL;
    assert_int_equal(sulfur_visual_load_memory(ppm, sizeof ppm - 1U, NULL, &raster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_visual_load_memory(svg, sizeof svg - 1U, NULL, &vector), SULFUR_STATUS_SUCCESS);
    sulfur_ui_artwork cover = {.layer = SULFUR_UI_ARTWORK_BACKGROUND, .sizing = SULFUR_UI_SKIN_COVER};
    sulfur_ui_artwork contain = {.layer = SULFUR_UI_ARTWORK_BACKGROUND, .sizing = SULFUR_UI_SKIN_CONTAIN};
    assert_int_equal(sulfur_ui_control_set_skin(label, &cover, raster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(label, &contain, vector), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_memory(label, &cover, ppm, sizeof ppm - 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_svg(label, &contain, sulfur_visual_get_svg(vector)),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_invalidate_skins(label), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(label, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_OVERLAY, .sizing = SULFUR_UI_SKIN_COVER,
    }, raster), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_set_skin(label, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_FOCUS, .sizing = SULFUR_UI_SKIN_CONTAIN,
    }, vector), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_set_skin(label, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_INDICATOR, .sizing = SULFUR_UI_SKIN_COVER,
    }, raster), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_set_indicator_placement(label, SULFUR_UI_INDICATOR_TRAILING),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_get_accessibility(label, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_LABEL);
    assert_false(info.can_activate);
    sulfur_ui_label_destroy(label);
    sulfur_visual_destroy(raster);
    sulfur_visual_destroy(vector);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20, 20, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, sulfur_ui_button_control(test->first));
}

static void expect_presentation(fixture *test, sulfur_ui_scale_mode mode, double width, double height,
    double scale_x, double scale_y, double offset_x, double offset_y)
{
    sulfur_ui_presentation presentation;
    assert_int_equal(sulfur_ui_set_scaling(test->ui, &(sulfur_ui_scaling){300.0, 200.0, mode}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_presentation(test->ui, &presentation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(presentation.logical_width, width, 1e-9);
    assert_float_equal(presentation.logical_height, height, 1e-9);
    assert_float_equal(presentation.scale_x, scale_x, 1e-9);
    assert_float_equal(presentation.scale_y, scale_y, 1e-9);
    assert_float_equal(presentation.offset_x, offset_x, 1e-9);
    assert_float_equal(presentation.offset_y, offset_y, 1e-9);
}

static void test_logical_scaling(void **state)
{
    fixture *test = *state;
    /* A 300x200 interface presented in a 600x300 region at (50, 40). */
    assert_int_equal(sulfur_ui_set_region(test->ui, 0U, 50.0, 40.0, 600.0, 300.0), SULFUR_STATUS_SUCCESS);
    expect_presentation(test, SULFUR_UI_SCALE_FIXED, 300, 200, 1, 1, 150, 50);
    expect_presentation(test, SULFUR_UI_SCALE_STRETCH, 300, 200, 2, 1.5, 0, 0);
    expect_presentation(test, SULFUR_UI_SCALE_FILL, 300, 200, 2, 2, 0, -50);
    expect_presentation(test, SULFUR_UI_SCALE_WIDTH, 300, 150, 2, 2, 0, 0);
    expect_presentation(test, SULFUR_UI_SCALE_HEIGHT, 400, 200, 1.5, 1.5, 0, 0);
    expect_presentation(test, SULFUR_UI_SCALE_FIT, 300, 200, 1.5, 1.5, 75, 0);
    assert_int_equal(sulfur_ui_set_scaling(test->ui, &(sulfur_ui_scaling){0.0, 200.0, SULFUR_UI_SCALE_FIT}),
        SULFUR_STATUS_INVALID_ARGUMENT);

    /* Logical (20, 20) is presented at window (50 + 75 + 30, 40 + 30); the second button's logical
       (130, 20) is at (320, 70). Hit testing, capture and activation all happen in logical space. */
    double x, y;
    assert_int_equal(sulfur_ui_to_logical(test->ui, 155.0, 70.0, &x, &y), SULFUR_STATUS_SUCCESS);
    assert_float_equal(x, 20.0, 1e-9);
    assert_float_equal(y, 20.0, 1e-9);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 155.0, 70.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 155.0, 70.0, 0U);
    sulfur_ui_button_state current = {0};
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.hovered && current.pressed && current.armed);
    /* Unscaled, window x = 155 would be logical 105, inside the first button; scaled, 320 is the second. */
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 320.0, 70.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_false(current.armed);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 155.0, 70.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 155.0, 70.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 1U);
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 320.0, 70.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->second, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current.hovered);
    /* The letterbox lies outside the interface. */
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 100.0, 70.0, 0U);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &current), SULFUR_STATUS_SUCCESS);
    assert_false(current.hovered);

    /* Removing the scaling returns to the presentation size. */
    sulfur_ui_presentation presentation;
    assert_int_equal(sulfur_ui_set_scaling(test->ui, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_presentation(test->ui, &presentation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(presentation.logical_width, 600.0, 0.0);
    assert_float_equal(presentation.scale_x, 1.0, 0.0);
}

static bool always_hit_callback(const sulfur_ui_control *control,
    double local_x, double local_y, void *user)
{
    (void)control;
    (void)local_x;
    (void)local_y;
    (void)user;
    return true;
}

static void test_preview_options_and_visual_state_override(void **state)
{
    fixture *test = *state;
    sulfur_ui_control *first = sulfur_ui_button_control(test->first);
    sulfur_ui_control *second = sulfur_ui_button_control(test->second);

    /* Visual-state override validation and default state. */
    bool override_enabled = true;
    sulfur_ui_visual_state override_state = SULFUR_UI_VISUAL_HOVERED;
    assert_int_equal(sulfur_ui_control_set_visual_state_override(NULL, true, SULFUR_UI_VISUAL_HOVERED),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_get_visual_state_override(NULL, &override_enabled, &override_state),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_set_visual_state_override(first, true, SULFUR_UI_VISUAL_STATE_COUNT),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_get_visual_state_override(first, &override_enabled, &override_state),
        SULFUR_STATUS_SUCCESS);
    assert_false(override_enabled);
    assert_int_equal(override_state, SULFUR_UI_VISUAL_NORMAL);

    /* Overriding visual state updates resolved visual, theme colors, and skin slot
       without mutating semantic button or accessibility state. */
    sulfur_ui_style_values normal_values = {0};
    sulfur_ui_style_values hovered_values = {0};
    sulfur_ui_style_values pressed_values = {0};
    sulfur_ui_style_values disabled_values = {0};
    sulfur_ui_visual normal_visual = sulfur_ui_control_visual(first, false, false);
    sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, first->style, &normal_visual, &normal_values);

    const sulfur_ui_visual_state states[] = {
        SULFUR_UI_VISUAL_NORMAL,
        SULFUR_UI_VISUAL_SELECTED,
        SULFUR_UI_VISUAL_HOVERED,
        SULFUR_UI_VISUAL_PRESSED,
        SULFUR_UI_VISUAL_DISABLED,
        SULFUR_UI_VISUAL_SELECTED_HOVERED,
        SULFUR_UI_VISUAL_SELECTED_PRESSED,
        SULFUR_UI_VISUAL_FOCUS,
    };
    for (size_t i = 0U; i < sizeof(states) / sizeof(states[0]); ++i) {
        assert_int_equal(sulfur_ui_control_set_visual_state_override(first, true, states[i]),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_control_get_visual_state_override(first, &override_enabled, &override_state),
            SULFUR_STATUS_SUCCESS);
        assert_true(override_enabled);
        assert_int_equal(override_state, states[i]);

        sulfur_ui_visual visual = sulfur_ui_control_visual(first, false, false);
        assert_int_equal(visual.enabled, states[i] != SULFUR_UI_VISUAL_DISABLED);
        assert_int_equal(visual.hovered, states[i] == SULFUR_UI_VISUAL_HOVERED ||
            states[i] == SULFUR_UI_VISUAL_SELECTED_HOVERED);
        assert_int_equal(visual.pressed, states[i] == SULFUR_UI_VISUAL_PRESSED ||
            states[i] == SULFUR_UI_VISUAL_SELECTED_PRESSED);
        assert_int_equal(visual.selected, states[i] == SULFUR_UI_VISUAL_SELECTED ||
            states[i] == SULFUR_UI_VISUAL_SELECTED_HOVERED ||
            states[i] == SULFUR_UI_VISUAL_SELECTED_PRESSED);
        assert_int_equal(visual.focus_visible, states[i] == SULFUR_UI_VISUAL_FOCUS);

        if (states[i] == SULFUR_UI_VISUAL_HOVERED) {
            sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, first->style, &visual, &hovered_values);
        } else if (states[i] == SULFUR_UI_VISUAL_PRESSED) {
            sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, first->style, &visual, &pressed_values);
        } else if (states[i] == SULFUR_UI_VISUAL_DISABLED) {
            sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, first->style, &visual, &disabled_values);
        }
    }
    assert_true(hovered_values.background.red > normal_values.background.red);
    assert_true(pressed_values.background.red < normal_values.background.red);
    assert_true(disabled_values.opacity < normal_values.opacity);

    sulfur_ui_button_state btn_state = {0};
    assert_int_equal(sulfur_ui_button_get_state(test->first, &btn_state), SULFUR_STATUS_SUCCESS);
    assert_true(btn_state.enabled);
    assert_false(btn_state.focused);
    assert_false(btn_state.hovered);
    assert_false(btn_state.pressed);

    assert_int_equal(sulfur_ui_control_set_visual_state_override(first, false, SULFUR_UI_VISUAL_NORMAL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_visual_state_override(first, &override_enabled, &override_state),
        SULFUR_STATUS_SUCCESS);
    assert_false(override_enabled);
    assert_int_equal(override_state, SULFUR_UI_VISUAL_NORMAL);

    /* Preview options defaults and validation. */
    sulfur_ui_preview_options opts = {0};
    assert_int_equal(sulfur_ui_set_preview_options(NULL, &opts), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_get_preview_options(NULL, &opts), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_get_preview_options(test->ui, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_set_preview_options(test->ui,
        &(sulfur_ui_preview_options){.hidden_opacity = -0.1f}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_set_preview_options(test->ui,
        &(sulfur_ui_preview_options){.hidden_opacity = 1.1f}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_get_preview_options(test->ui, &opts), SULFUR_STATUS_SUCCESS);
    assert_false(opts.show_hidden);
    assert_false(opts.hit_test_disabled);
    assert_float_equal(opts.hidden_opacity, 0.35, 1e-6);

    /* Disabled button hit-testing opt-in does not affect live input or non-hit-testable controls. */
    assert_int_equal(sulfur_ui_button_set_bounds(test->first, (sulfur_ui_rect){10.0, 10.0, 80.0, 40.0}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_enabled(test->first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_hit_testable(first, true), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);

    assert_int_equal(sulfur_ui_set_preview_options(test->ui,
        &(sulfur_ui_preview_options){.hit_test_disabled = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, first);

    /* Custom hit callback honors allow_disabled in preview mode. */
    assert_int_equal(sulfur_ui_control_set_hit_callback(first, always_hit_callback, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, first);
    assert_int_equal(sulfur_ui_control_set_hit_shape(first, SULFUR_UI_HIT_RECTANGLE, 0.0),
        SULFUR_STATUS_SUCCESS);

    /* Live pointer input still ignores disabled control. */
    test->received_count = 0U;
    input(test, SULFUR_INPUT_POINTER_MOVED, 0U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_PRESSED, 272U, 20.0, 20.0, 0U);
    input(test, SULFUR_INPUT_BUTTON_RELEASED, 272U, 20.0, 20.0, 0U);
    dispatch(test);
    assert_int_equal(count_kind(test, SULFUR_UI_ACTIVATED), 0U);
    assert_int_equal(count_kind(test, SULFUR_UI_POINTER_ENTER), 0U);

    /* Respect hit_testable == false even when hit_test_disabled is enabled. */
    assert_int_equal(sulfur_ui_control_set_hit_testable(first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 20.0, 20.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_null(hit);
    assert_int_equal(sulfur_ui_control_set_hit_testable(first, true), SULFUR_STATUS_SUCCESS);

    /* Hidden control reveal includes control in layout & hit-testing without mutating visibility. */
    sulfur_pane *row = NULL;
    assert_int_equal(sulfur_pane_create_detached(&row), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 10.0,
    }), SULFUR_STATUS_SUCCESS);
    const sulfur_layout_item fixed_item = {
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 60.0},
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 30.0},
    };
    assert_int_equal(sulfur_pane_insert_control(row, first, 0U, &fixed_item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(row, second, 1U, &fixed_item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_visible(test->first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(row, (sulfur_layout_rect){0.0, 0.0, 200.0, 60.0}),
        SULFUR_STATUS_SUCCESS);

    sulfur_ui_rect second_bounds = {0};
    assert_int_equal(sulfur_ui_control_get_bounds(second, &second_bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(second_bounds.x, 0.0, 1e-6);

    assert_int_equal(sulfur_ui_set_preview_options(test->ui, &(sulfur_ui_preview_options){
        .show_hidden = true,
        .hit_test_disabled = true,
        .hidden_opacity = 0.0f,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_preview_options(test->ui, &opts), SULFUR_STATUS_SUCCESS);
    assert_true(opts.show_hidden);
    assert_true(opts.hit_test_disabled);
    assert_float_equal(opts.hidden_opacity, 0.35, 1e-6);

    sulfur_ui_rect first_bounds = {0};
    assert_int_equal(sulfur_ui_control_get_bounds(first, &first_bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(first_bounds.width, 60.0, 1e-6);
    assert_int_equal(sulfur_ui_control_get_bounds(second, &second_bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(second_bounds.x, 70.0, 1e-6);

    /* Semantic state remains hidden and disabled, unfocusable, and non-activatable. */
    sulfur_ui_accessibility acc = {0};
    assert_int_equal(sulfur_ui_control_get_accessibility(first, &acc), SULFUR_STATUS_SUCCESS);
    assert_false(acc.visible);
    assert_false(acc.enabled);
    assert_int_equal(sulfur_ui_button_get_state(test->first, &btn_state), SULFUR_STATUS_SUCCESS);
    assert_false(btn_state.visible);
    assert_false(btn_state.enabled);
    assert_int_equal(sulfur_ui_focus_control(test->ui, first, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_control_activate(first), SULFUR_STATUS_INVALID_ARGUMENT);

    /* Preview hit-testing returns the revealed hidden+disabled control. */
    assert_int_equal(sulfur_ui_hit_test(test->ui, 15.0, 15.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, first);

    /* Clearing preview options collapses hidden control and disables hit-testing disabled controls. */
    assert_int_equal(sulfur_ui_set_preview_options(test->ui, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_preview_options(test->ui, &opts), SULFUR_STATUS_SUCCESS);
    assert_false(opts.show_hidden);
    assert_false(opts.hit_test_disabled);
    assert_int_equal(sulfur_ui_control_get_bounds(second, &second_bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(second_bounds.x, 0.0, 1e-6);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 15.0, 15.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, second);
    sulfur_pane_destroy(row);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_controller_and_text_routing),
        cmocka_unit_test_setup_teardown(test_layout_control_hit_and_modal, setup, teardown),
        cmocka_unit_test_setup_teardown(test_common_controls_and_navigation, setup, teardown),
        cmocka_unit_test_setup_teardown(test_passive_control, setup, teardown),
        cmocka_unit_test_setup_teardown(test_localized_row, setup, teardown),
        cmocka_unit_test_setup_teardown(test_static_label, setup, teardown),
        cmocka_unit_test_setup_teardown(test_capture_ownership_and_destruction, setup, teardown),
        cmocka_unit_test_setup_teardown(test_destroy_from_hit_callback, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pointer_capture_and_activation, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pointer_cancel_and_outside_origin, setup, teardown),
        cmocka_unit_test_setup_teardown(test_focus_keyboard_and_toggle, setup, teardown),
        cmocka_unit_test_setup_teardown(test_disabled_hidden_overlap_and_destroy, setup, teardown),
        cmocka_unit_test_setup_teardown(test_touch_and_svg_hit_mask, setup, teardown),
        cmocka_unit_test_setup_teardown(test_measure_and_accessibility, setup, teardown),
        cmocka_unit_test_setup_teardown(test_empty_region_and_disable_during_press, setup, teardown),
        cmocka_unit_test_setup_teardown(test_focus_loss_cancels_press, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pointer_departure_cancels_capture, setup, teardown),
        cmocka_unit_test_setup_teardown(test_style_resolution, setup, teardown),
        cmocka_unit_test_setup_teardown(test_logical_scaling, setup, teardown),
        cmocka_unit_test_setup_teardown(test_preview_options_and_visual_state_override, setup, teardown),
        cmocka_unit_test(test_explicit_repeat),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
