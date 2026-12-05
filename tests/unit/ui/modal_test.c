#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <stdlib.h>
#include <linux/input-event-codes.h>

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

static uint64_t fake_time(void *user)
{
    return *(const uint64_t *)user;
}

static sulfur_event_flow result_event(const void *payload, void *user)
{
    *(sulfur_ui_modal_result_event *)user = *(const sulfur_ui_modal_result_event *)payload;
    return SULFUR_EVENT_CONTINUE;
}

static void variant_timing_focus_and_ownership(void **state)
{
    (void)state;
    uint64_t now = 10000;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events,
        &(sulfur_event_loop_config){.clock = fake_time, .clock_user = &now}, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_config){
        .events = events, .loop = loop, .context_id = 83, .width = 400, .height = 260,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_button *button = NULL;
    assert_int_equal(sulfur_ui_button_create(ui, &button), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *anchor = sulfur_ui_button_control(button);
    assert_int_equal(sulfur_ui_control_set_bounds(anchor, (sulfur_ui_rect){340, 221, 50, 25}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *tooltip = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &tooltip), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_configure(tooltip, &(sulfur_ui_modal_variant_config){
        .variant = SULFUR_UI_MODAL_TOOLTIP, .text = "Description", .open_delay_ns = 60, .close_delay_ns = 20,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_anchor(tooltip, anchor, SULFUR_UI_MODAL_BELOW,
        SULFUR_UI_MODAL_ALIGN_START, 6, 0, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, anchor, true), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(tooltip));
    now += 59;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(tooltip));
    now += 1;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_modal_is_open(tooltip));
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_modal_get_bounds(tooltip, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.y + bounds.height <= 221);
    assert_true(bounds.x + bounds.width <= 400);
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, anchor);
    assert_int_equal(sulfur_ui_focus_control(ui, NULL, false), SULFUR_STATUS_SUCCESS);
    now += 20;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(tooltip));

    sulfur_ui_modal *dialog = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &dialog), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_configure(dialog, &(sulfur_ui_modal_variant_config){
        .variant = SULFUR_UI_MODAL_DIALOG, .tone = SULFUR_UI_MODAL_CONFIRMATION, .blocking = true,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_fixed_size(dialog, 230, 140), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *accept = NULL;
    assert_int_equal(sulfur_ui_modal_add_action(dialog, 41, "Continue", true, false, true, &accept), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_add_action(dialog, 42, "Cancel", false, true, true, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal_result_event result = {0};
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(events, &sulfur_ui_modal_result_event_type, 0, result_event, &result, &subscription),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, anchor, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(dialog), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, accept);
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_ESC,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.modal_id, sulfur_ui_modal_id(dialog));
    assert_int_equal(result.action_id, 42);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, anchor);

    sulfur_ui_modal *toast = NULL;
    sulfur_pane *host = NULL;
    assert_int_equal(sulfur_pane_create_detached(&host), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(host, (sulfur_layout_rect){10, 10, 112, 34}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_create(ui, &toast), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_configure(toast, &(sulfur_ui_modal_variant_config){
        .variant = SULFUR_UI_MODAL_NOTIFICATION, .text = "Saved", .timeout_ns = 50,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_anchor_pane(toast, host, SULFUR_UI_MODAL_BELOW,
        SULFUR_UI_MODAL_ALIGN_START, 5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(toast), SULFUR_STATUS_SUCCESS);
    now += 50;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_modal_is_open(toast));
    assert_int_equal(sulfur_ui_modal_open(toast), SULFUR_STATUS_SUCCESS);
    sulfur_pane_destroy(host);
    assert_false(sulfur_ui_modal_is_open(toast));
    sulfur_ui_context_destroy(ui);
    now += 1000;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(lifecycle),
        cmocka_unit_test(parent_child),
        cmocka_unit_test(anchored),
        cmocka_unit_test(modal_control_focus),
        cmocka_unit_test(variant_timing_focus_and_ownership),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
