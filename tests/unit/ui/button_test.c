#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include "ui/ui_internal.h"

#include <stdlib.h>
#include <string.h>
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
    sulfur_ui_config config = {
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
    sulfur_ui_button_state button = {
        .selected = true, .hovered = true, .enabled = true,
    };
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, &style, &button, &values);
    assert_true(values.text.green == 0.7f);
    assert_true(values.background.red == 0.9f);
    assert_true(values.background.green == 0.2f);
    button.enabled = false;
    style.states[SULFUR_UI_VISUAL_DISABLED].fields = SULFUR_UI_STYLE_OPACITY;
    style.states[SULFUR_UI_VISUAL_DISABLED].values.opacity = 0.3;
    sulfur_ui_style_resolve(SULFUR_UI_THEME_DARK, &style, &button, &values);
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
    sulfur_ui_config config = {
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
    (void)nanosleep(&delay, NULL);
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

int main(void)
{
    const struct CMUnitTest tests[] = {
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
        cmocka_unit_test(test_explicit_repeat),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
