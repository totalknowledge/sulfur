#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <stdlib.h>

#include <sulfur/ui.h>

static void lifecycle(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_config config = {.events = events, .context_id = 71U, .width = 400.0, .height = 300.0};
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_modal_set_fixed_size(modal, 120.0, 80.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_centered(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_modal_toggle(modal), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_modal_toggle(modal), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_modal_is_open(modal));
    sulfur_ui_rect bounds = {0};
    assert_int_equal(sulfur_ui_modal_get_bounds(modal, &bounds), SULFUR_STATUS_SUCCESS);
    assert_int_equal((int)bounds.width, 120);
    assert_int_equal((int)bounds.height, 80);
    sulfur_ui_modal_destroy(modal);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void parent_child(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_config config = {.events = events, .context_id = 72U, .width = 400.0, .height = 300.0};
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *parent = NULL;
    sulfur_ui_modal *child = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &parent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_create(ui, &child), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_parent(child, parent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(parent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(child), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_close(parent, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(parent));
    assert_false(sulfur_ui_modal_is_open(child));
    sulfur_ui_modal_destroy(child);
    sulfur_ui_modal_destroy(parent);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void anchored(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_config config = {.events = events, .context_id = 73U, .width = 200.0, .height = 120.0};
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_button *button = NULL;
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_button_create(ui, &button), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_create(ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){20.0, 20.0, 60.0, 30.0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_fixed_size(modal, 80.0, 40.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_anchor(modal, sulfur_ui_button_control(button),
        SULFUR_UI_MODAL_BELOW, SULFUR_UI_MODAL_ALIGN_CENTER, 4.0, 0.0, 0.0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds = {0};
    assert_int_equal(sulfur_ui_modal_get_bounds(modal, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x >= 0.0 && bounds.y >= 0.0);
    assert_true(bounds.x + bounds.width <= 200.0);
    assert_true(bounds.y + bounds.height <= 120.0);
    sulfur_ui_modal_destroy(modal);
    sulfur_ui_button_destroy(button);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void modal_control_focus(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_config config = {.events = events, .context_id = 74U, .width = 300, .height = 200};
    assert_int_equal(sulfur_ui_context_create(&config, &ui), SULFUR_STATUS_SUCCESS);

    sulfur_ui_button *outside = NULL;
    sulfur_ui_checkbox *checkbox = NULL;
    sulfur_ui_slider *slider = NULL;
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_button_create(ui, &outside), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_checkbox_create(ui, &checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_create(ui, &slider), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_create(ui, &modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *background = sulfur_ui_button_control(outside);
    sulfur_ui_control *check = sulfur_ui_checkbox_control(checkbox);
    sulfur_ui_control *range = sulfur_ui_slider_control(slider);
    assert_int_equal(sulfur_ui_modal_add_control(modal, check), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_add_control(modal, range), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_initial_focus(modal, check), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_blocking(modal, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, background, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, check);
    assert_int_equal(sulfur_ui_focus_control(ui, background, true), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_input_event tab = {.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = 15};
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &tab, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, range);
    sulfur_ui_checkbox_destroy(checkbox);
    assert_int_equal(sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, background);

    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, range);
    sulfur_ui_button_destroy(outside);
    assert_int_equal(sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_null(focused);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(lifecycle),
        cmocka_unit_test(parent_child),
        cmocka_unit_test(anchored),
        cmocka_unit_test(modal_control_focus),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
