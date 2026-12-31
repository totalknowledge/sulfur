#define _XOPEN_SOURCE 700

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "input/input_codes.h"

#include <sulfur/ui.h>

#include "tests/support/posix.h"

static void lifecycle(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_configuration config = {.events = events, .context_id = 71U, .width = 400.0, .height = 300.0};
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
    sulfur_ui_configuration config = {.events = events, .context_id = 72U, .width = 400.0, .height = 300.0};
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
    sulfur_ui_configuration config = {.events = events, .context_id = 73U, .width = 200.0, .height = 120.0};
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
    sulfur_ui_configuration config = {.events = events, .context_id = 74U, .width = 300, .height = 200};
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
        &(sulfur_event_loop_configuration){.clock = fake_time, .clock_user = &now}, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .context_id = 83, .width = 400, .height = 260,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_button *button = NULL;
    assert_int_equal(sulfur_ui_button_create(ui, &button), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *anchor = sulfur_ui_button_control(button);
    assert_int_equal(sulfur_ui_control_set_bounds(anchor, (sulfur_ui_rect){340, 221, 50, 25}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *tooltip = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &tooltip), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_configure(tooltip, &(sulfur_ui_modal_variant_configuration){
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
    assert_int_equal(sulfur_ui_modal_configure(dialog, &(sulfur_ui_modal_variant_configuration){
        .variant = SULFUR_UI_MODAL_DIALOG, .tone = SULFUR_UI_MODAL_CONFIRMATION, .blocking = true,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_fixed_size(dialog, 230, 140), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *accept = NULL, *cancel = NULL;
    assert_int_equal(sulfur_ui_modal_add_action(dialog, 41, "Continue to settings", true, false, true, &accept), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_add_action(dialog, 42, "Cancel changes", false, true, true, &cancel), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal_result_event result = {0};
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(events, &sulfur_ui_modal_result_event_type, 0, result_event, &result, &subscription),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, anchor, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(dialog), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, accept);
    sulfur_ui_rect primary, secondary;
    assert_int_equal(sulfur_ui_modal_get_bounds(dialog, &bounds), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(accept, &primary), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(cancel, &secondary), SULFUR_STATUS_SUCCESS);
    assert_true(primary.height > 0 && secondary.height > 0);
    assert_true(primary.y + primary.height <= secondary.y);
    assert_true(secondary.y + secondary.height <= bounds.y + bounds.height);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(ui, secondary.x + 8, secondary.y + 8, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, cancel);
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
    assert_int_equal(sulfur_ui_modal_configure(toast, &(sulfur_ui_modal_variant_configuration){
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

static sulfur_pane_child selector_child(sulfur_pane *pane, size_t index)
{
    sulfur_pane_child child;
    assert_int_equal(sulfur_pane_get_child(pane, index, &child), SULFUR_STATUS_SUCCESS);
    return child;
}

static void selector_key(sulfur_ui_context *ui, sulfur_event_context *events, uint32_t code)
{
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = code,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_last_error(ui), SULFUR_STATUS_SUCCESS);
}

static void selector_press(sulfur_ui_context *ui, sulfur_event_context *events, sulfur_ui_control *control)
{
    assert_int_equal(sulfur_ui_control_activate(control), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_last_error(ui), SULFUR_STATUS_SUCCESS);
}

static const char *translated_action(const char *label, void *user)
{
    if (strcmp(label, "Open") == 0) return user;
    if (strcmp(label, "Cancel") == 0) return "Annuler";
    return NULL;
}

static bool accept_text(const char *name, void *user)
{
    return strstr(name, user) != NULL;
}

static void selector_navigation_and_confirmation(void **state)
{
    (void)state;
    char root[1024];
    assert_true(temporary_path(root, sizeof root, "selector-XXXXXX"));
    assert_non_null(mkdtemp(root));
    char folder[1088], file[1088], excluded[1088], hidden[1088], multiline[1088];
    snprintf(folder, sizeof folder, "%s/Folder", root);
    snprintf(file, sizeof file, "%s/Folder/blue sky.txt", root);
    snprintf(excluded, sizeof excluded, "%s/Folder/alpha.png", root);
    snprintf(hidden, sizeof hidden, "%s/Folder/.hidden.txt", root);
    assert_int_equal(mkdir(folder, 0700), 0);
    snprintf(multiline, sizeof multiline, "%s/Folder/a\nb.txt", root);
#ifdef _WIN32
    const char *paths[] = {file, excluded, hidden};
#else
    const char *paths[] = {file, excluded, hidden, multiline};
#endif
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i) {
        FILE *stream = fopen(paths[i], "w");
        assert_non_null(stream);
        assert_int_equal(fclose(stream), 0);
    }
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .widget_label = translated_action, .widget_label_user = "Ouvrir",
        .events = events, .context_id = 91, .width = 620, .height = 420,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_file_selector_configuration config = {.initial_directory = root, .mode = SULFUR_UI_SELECT_FILE,
        .accept_file = accept_text, .user = ".txt"};
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_file_selector_create(ui, NULL, &modal), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_file_selector_create(ui, &config, &modal), SULFUR_STATUS_SUCCESS);
    sulfur_pane *body = NULL, *footer = NULL;
    assert_int_equal(sulfur_ui_modal_get_regions(modal, NULL, &body, &footer), SULFUR_STATUS_SUCCESS);
    sulfur_pane *toolbar = selector_child(body, 0).pane;
    sulfur_ui_control *location = selector_child(toolbar, 2).control;
    sulfur_ui_control *list = selector_child(body, 1).control;
    sulfur_ui_control *confirm = selector_child(footer, 1).control;
    sulfur_ui_accessibility action;
    assert_int_equal(sulfur_ui_control_get_accessibility(confirm, &action), SULFUR_STATUS_SUCCESS);
    assert_string_equal(action.name, "Ouvrir");
    assert_int_equal(sulfur_ui_control_get_accessibility(selector_child(footer, 0).control, &action),
        SULFUR_STATUS_SUCCESS);
    assert_string_equal(action.name, "Annuler");
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_activate(confirm), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_rect bounds, field_bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(location, &field_bounds), SULFUR_STATUS_SUCCESS);
    const char *names[] = {"Home", "Up", "Location", "Go", "Show hidden"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        sulfur_ui_control *control = selector_child(toolbar, i).control;
        sulfur_ui_accessibility info;
        assert_int_equal(sulfur_ui_control_get_accessibility(control, &info), SULFUR_STATUS_SUCCESS);
        assert_string_equal(info.name, names[i]);
        assert_int_equal(sulfur_ui_control_get_bounds(control, &bounds), SULFUR_STATUS_SUCCESS);
        assert_float_equal(bounds.height, field_bounds.height, 0.001);
        assert_float_equal(bounds.y, field_bounds.y, 0.001);
        double width, height;
        assert_int_equal(sulfur_ui_control_measure(control, &width, &height), SULFUR_STATUS_SUCCESS);
        assert_float_equal(height, field_bounds.height, 0.001);
        if (i < 2) {
            assert_float_equal(width, height, 0.001);
        }
    }
    assert_int_equal(sulfur_ui_control_get_bounds(list, &bounds), SULFUR_STATUS_SUCCESS);
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = bounds.x + 60, .y = bounds.y + 15,
    }, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    for (unsigned i = 0; i < 4; ++i) {
        assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
            .kind = i % 2 == 0 ? SULFUR_INPUT_BUTTON_PRESSED : SULFUR_INPUT_BUTTON_RELEASED,
            .control_index = BTN_LEFT, .x = bounds.x + 60, .y = bounds.y + 15,
            .monotonic_ns = (i + 1) * 50000000U,
        }, &handled), SULFUR_STATUS_SUCCESS);
        assert_true(handled);
        assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    }
    assert_true(sulfur_ui_modal_is_open(modal));
    selector_key(ui, events, KEY_ENTER);
    assert_false(sulfur_ui_modal_is_open(modal));
    assert_string_equal(sulfur_ui_file_selector_path(modal), file);

    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_ui_file_selector_path(modal));
    selector_press(ui, events, selector_child(toolbar, 4).control);
    selector_key(ui, events, KEY_SPACE);
    selector_press(ui, events, confirm);
    assert_string_equal(sulfur_ui_file_selector_path(modal), hidden);

    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, location, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_text(location, "missing"), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    assert_true(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_control_set_text(location, excluded), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    assert_true(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_control_set_text(location, ".."), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    assert_int_equal(sulfur_ui_focus_control(ui, list, true), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    assert_true(sulfur_ui_modal_is_open(modal));
    selector_key(ui, events, KEY_ESC);
    assert_null(sulfur_ui_file_selector_path(modal));
    assert_false(sulfur_ui_modal_is_open(modal));
    sulfur_ui_modal_destroy(modal);

    config.mode = SULFUR_UI_SELECT_DIRECTORY;
    assert_int_equal(sulfur_ui_file_selector_create(ui, &config, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_regions(modal, NULL, &body, &footer), SULFUR_STATUS_SUCCESS);
    confirm = selector_child(footer, 1).control;
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_SPACE);
    selector_press(ui, events, confirm);
    assert_string_equal(sulfur_ui_file_selector_path(modal), folder);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    selector_press(ui, events, selector_child(selector_child(body, 0).pane, 1).control);
    selector_press(ui, events, confirm);
    assert_string_equal(sulfur_ui_file_selector_path(modal), root);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    selector_press(ui, events, selector_child(footer, 0).control);
    assert_null(sulfur_ui_file_selector_path(modal));
    assert_false(sulfur_ui_modal_is_open(modal));
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i) {
        assert_int_equal(unlink(paths[i]), 0);
    }
    assert_int_equal(rmdir(folder), 0);
    assert_int_equal(rmdir(root), 0);
}

static void selector_batched_loading(void **state)
{
    (void)state;
    char root[1024];
    assert_true(temporary_path(root, sizeof root, "batch-XXXXXX"));
    assert_non_null(mkdtemp(root));
    char path[1088];
    for (size_t i = 0; i < 260; ++i) {
        snprintf(path, sizeof path, "%s/%03zu", root, i);
        FILE *stream = fopen(path, "w");
        assert_non_null(stream);
        assert_int_equal(fclose(stream), 0);
    }
    uint64_t now = 1;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events,
        &(sulfur_event_loop_configuration){.clock = fake_time, .clock_user = &now}, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .context_id = 92, .width = 960, .height = 660,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_file_selector_create(ui, &(sulfur_ui_file_selector_configuration){
        .initial_directory = root,
    }, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ESC);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    now += 2000000;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    sulfur_pane *body = NULL;
    assert_int_equal(sulfur_ui_modal_get_regions(modal, NULL, &body, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(selector_child(body, 1).control, &bounds), SULFUR_STATUS_SUCCESS);
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = bounds.x + 50, .y = bounds.y + 15,
    }, &handled), SULFUR_STATUS_SUCCESS);
    sulfur_input_event wheel = {.kind = SULFUR_INPUT_SCROLLED, .value = -1};
    assert_int_equal(sulfur_ui_handle_input(ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_float_equal(wheel.value, -1, 0.001);
    wheel.value = 1;
    assert_int_equal(sulfur_ui_handle_input(ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_ui_handle_input(ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_false(handled);
    selector_key(ui, events, KEY_END);
    selector_key(ui, events, KEY_ENTER);
    assert_string_equal(sulfur_ui_file_selector_path(modal), path);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_context_destroy(ui);
    now += 2000000;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    for (size_t i = 0; i < 260; ++i) {
        snprintf(path, sizeof path, "%s/%03zu", root, i);
        assert_int_equal(unlink(path), 0);
    }
    assert_int_equal(rmdir(root), 0);
}

static void color_edit(sulfur_event_context *events, sulfur_pane *values, size_t channel, const char *text)
{
    sulfur_ui_control *field = selector_child(selector_child(values, channel + 2).pane, 1).control;
    assert_int_equal(sulfur_ui_control_set_text(field, text), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
}

static void color_result(sulfur_ui_modal *modal, float red, float green, float blue, float alpha)
{
    sulfur_graphics_color c;
    assert_int_equal(sulfur_ui_color_selector_get_color(modal, &c), SULFUR_STATUS_SUCCESS);
    assert_float_equal(c.red, red, 0.00001f);
    assert_float_equal(c.green, green, 0.00001f);
    assert_float_equal(c.blue, blue, 0.00001f);
    assert_float_equal(c.alpha, alpha, 0.00001f);
}

static void color_edits_and_cancellation(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .context_id = 111, .width = 620, .height = 420,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *modal = NULL;
    sulfur_ui_color_selector_configuration config = {.initial_color = {NAN, 0, 0, 1}};
    assert_int_equal(sulfur_ui_color_selector_create(ui, NULL, &modal), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_color_selector_create(ui, &config, &modal), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_color_selector_get_color(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    config.initial_color = (sulfur_graphics_color){0, 1, 0, 0.5f};
    assert_int_equal(sulfur_ui_color_selector_create(ui, &config, &modal), SULFUR_STATUS_SUCCESS);
    color_result(modal, 0, 1, 0, 0.5f);
    sulfur_pane *body = NULL, *footer = NULL;
    assert_int_equal(sulfur_ui_modal_get_regions(modal, NULL, &body, &footer), SULFUR_STATUS_SUCCESS);
    sulfur_pane *values = selector_child(body, 1).pane;
    sulfur_ui_control *hex = selector_child(selector_child(values, 2).pane, 1).control;
    sulfur_ui_control *confirm = selector_child(footer, 1).control;
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, hex, true), SULFUR_STATUS_SUCCESS);
    color_edit(events, values, 0, "#12345Z");
    assert_int_equal(sulfur_ui_control_activate(confirm), SULFUR_STATUS_INVALID_ARGUMENT);
    selector_key(ui, events, KEY_ENTER);
    assert_true(sulfur_ui_modal_is_open(modal));
    color_edit(events, values, 0, "#FF00aa80");
    color_result(modal, 0, 1, 0, 0.5f);
    selector_key(ui, events, KEY_ENTER);
    assert_false(sulfur_ui_modal_is_open(modal));
    color_result(modal, 1, 0, 170.f / 255, 128.f / 255);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    color_edit(events, values, 0, "123456");
    color_edit(events, values, 2, "256");
    assert_int_equal(sulfur_ui_control_activate(confirm), SULFUR_STATUS_INVALID_ARGUMENT);
    color_edit(events, values, 2, "");
    assert_int_equal(sulfur_ui_control_activate(confirm), SULFUR_STATUS_INVALID_ARGUMENT);
    color_edit(events, values, 2, "99");
    selector_press(ui, events, confirm);
    color_result(modal, 18.f / 255, 99.f / 255, 86.f / 255, 128.f / 255);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    color_edit(events, values, 0, "#000000");
    selector_press(ui, events, selector_child(footer, 0).control);
    color_result(modal, 18.f / 255, 99.f / 255, 86.f / 255, 128.f / 255);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    color_edit(events, values, 0, "ffa");
    selector_key(ui, events, KEY_ESC);
    assert_false(sulfur_ui_modal_is_open(modal));
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    color_edit(events, values, 4, "0");
    selector_press(ui, events, confirm);
    color_result(modal, 18.f / 255, 99.f / 255, 86.f / 255, 0);
    sulfur_ui_modal_destroy(modal);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void color_drag_and_keyboard(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .context_id = 112, .width = 620, .height = 420,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_color_selector_create(ui, &(sulfur_ui_color_selector_configuration){
        .initial_color = {0, 0, 1, 1}}, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *plane = NULL;
    sulfur_ui_rect b;
    assert_int_equal(sulfur_ui_get_focus(ui, &plane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(plane, &b), SULFUR_STATUS_SUCCESS);
    assert_true(b.width > 150 && b.height > 100);
    sulfur_input_event drag[] = {
        {.kind = SULFUR_INPUT_POINTER_MOVED, .x = b.x + 5, .y = b.y + 5},
        {.kind = SULFUR_INPUT_BUTTON_PRESSED, .control_index = BTN_LEFT},
        {.kind = SULFUR_INPUT_POINTER_MOVED, .x = b.x + b.width / 2, .y = b.y + 8 + (b.height - 16) / 4},
        {.kind = SULFUR_INPUT_BUTTON_RELEASED, .control_index = BTN_LEFT},
    };
    for (size_t i = 0; i < sizeof drag / sizeof drag[0]; ++i) {
        bool handled = false;
        assert_int_equal(sulfur_ui_handle_input(ui, &drag[i], &handled), SULFUR_STATUS_SUCCESS);
        assert_true(handled);
        assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    }
    selector_key(ui, events, KEY_ENTER);
    color_result(modal, 0.375f, 0.375f, 0.75f, 1);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_RIGHT);
    selector_key(ui, events, KEY_DOWN);
    selector_key(ui, events, KEY_TAB);
    selector_key(ui, events, KEY_HOME);
    selector_key(ui, events, KEY_TAB);
    selector_key(ui, events, KEY_LEFT);
    selector_key(ui, events, KEY_ENTER);
    color_result(modal, 0.74f, 0.74f * 0.49f, 0.74f * 0.49f, 254.f / 255);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
}

static void check_datetime(sulfur_ui_datetime_selector *picker, int year, int month, int day, int hour, int minute)
{
    sulfur_ui_datetime value;
    assert_int_equal(sulfur_ui_datetime_selector_get_value(picker, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value.year, year);
    assert_int_equal(value.month, month);
    assert_int_equal(value.day, day);
    assert_int_equal(value.hour, hour);
    assert_int_equal(value.minute, minute);
}

static sulfur_event_flow count_datetime(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_DATETIME_CHANGED) {
        unsigned *changes = user;
        ++*changes;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void datetime_edit_and_choose(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *row = NULL;
    sulfur_ui_datetime_selector *picker = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .context_id = 115, .width = 640, .height = 480}, &ui), SULFUR_STATUS_SUCCESS);
    unsigned changes = 0;
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(events, &sulfur_ui_event_type, 0, count_datetime, &changes, &subscription),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&row), SULFUR_STATUS_SUCCESS);
    sulfur_ui_datetime_configuration config = {.kind = SULFUR_UI_SELECT_DATE_TIME, .time_dropdown = true,
        .initial = {1900, 2, 29, 9, 30}};
    assert_int_equal(sulfur_ui_datetime_selector_create(ui, row, &config, &picker), SULFUR_STATUS_INVALID_RANGE);
    config.initial.year = 2000;
    assert_int_equal(sulfur_ui_datetime_selector_create(ui, row, &config, &picker), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(row, (sulfur_layout_rect){0, 0, 480, 42}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_child_count(row), 6);
    sulfur_ui_control *date = sulfur_ui_datetime_selector_control(picker);
    assert_ptr_equal(date, selector_child(row, 0).control);
    assert_int_equal(sulfur_ui_focus_control(ui, date, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_text(date, "2023-02-29"), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2000, 2, 29, 9, 30);
    assert_int_equal(changes, 0);
    assert_int_equal(sulfur_ui_control_set_text(date, "20240131"), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2024, 1, 31, 9, 30);
    selector_press(ui, events, selector_child(row, 1).control);
    selector_key(ui, events, KEY_PAGEDOWN);
    selector_key(ui, events, KEY_ESC);
    check_datetime(picker, 2024, 1, 31, 9, 30);
    assert_int_equal(changes, 1);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_PAGEDOWN);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2024, 2, 29, 9, 30);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_RIGHT);
    selector_key(ui, events, KEY_DOWN);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2024, 3, 8, 9, 30);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_UP);
    selector_key(ui, events, KEY_LEFT);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2024, 2, 29, 9, 30);
    assert_int_equal(sulfur_ui_focus_control(ui, selector_child(row, 4).control, true), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_UP);
    check_datetime(picker, 2024, 2, 29, 9, 31);
    selector_press(ui, events, selector_child(row, 5).control);
    selector_key(ui, events, KEY_DOWN);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2024, 2, 29, 10, 0);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(changes, 6);
    assert_int_equal(sulfur_ui_datetime_selector_set_value(picker, (sulfur_ui_datetime){2025, 4, 31, 9, 20}),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_datetime_selector_set_value(picker, (sulfur_ui_datetime){2025, 4, 30, 24, 0}),
        SULFUR_STATUS_INVALID_RANGE);
    check_datetime(picker, 2024, 2, 29, 10, 0);
    assert_int_equal(sulfur_ui_datetime_selector_set_value(picker, (sulfur_ui_datetime){2024, 12, 31, 23, 59}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *focus = NULL;
    assert_int_equal(sulfur_ui_get_focus(ui, &focus), SULFUR_STATUS_SUCCESS);
    sulfur_pane *body = sulfur_pane_get_parent(sulfur_ui_control_get_pane(focus));
    sulfur_pane *arrows = selector_child(body, 0).pane;
    selector_press(ui, events, selector_child(arrows, 4).control);
    selector_key(ui, events, KEY_RIGHT);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 2026, 1, 1, 23, 59);
    sulfur_ui_datetime_selector_destroy(picker);
    assert_int_equal(sulfur_pane_child_count(row), 0);
    config.kind = SULFUR_UI_SELECT_TIME;
    config.time_dropdown = false;
    assert_int_equal(sulfur_ui_datetime_selector_create(ui, row, &config, &picker), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_child_count(row), 3);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_INVALID_ARGUMENT);
    check_datetime(picker, 0, 0, 0, 9, 30);
    sulfur_ui_datetime_selector_destroy(picker);
    config.kind = SULFUR_UI_SELECT_DATE;
    assert_int_equal(sulfur_ui_datetime_selector_create(ui, row, &config, &picker), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_child_count(row), 2);
    check_datetime(picker, 2000, 2, 29, 0, 0);
    date = sulfur_ui_datetime_selector_control(picker);
    assert_int_equal(sulfur_ui_focus_control(ui, date, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_text(date, "0001-01-01"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, NULL, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(events, 0, NULL), SULFUR_STATUS_SUCCESS);
    check_datetime(picker, 1, 1, 1, 0, 0);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_LEFT);
    selector_key(ui, events, KEY_PAGEUP);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 1, 1, 1, 0, 0);
    assert_int_equal(sulfur_ui_datetime_selector_set_value(picker, (sulfur_ui_datetime){9999, 12, 31, 0, 0}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    selector_key(ui, events, KEY_RIGHT);
    selector_key(ui, events, KEY_ENTER);
    check_datetime(picker, 9999, 12, 31, 0, 0);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_get_focus(ui, &focus), SULFUR_STATUS_SUCCESS);
    body = sulfur_pane_get_parent(sulfur_ui_control_get_pane(focus));
    sulfur_pane *root = sulfur_pane_get_parent(body);
    sulfur_pane *footer = selector_child(root, sulfur_pane_child_count(root) - 1).pane;
    selector_press(ui, events, selector_child(footer, 0).control);
    sulfur_ui_datetime today;
    assert_int_equal(sulfur_ui_datetime_selector_get_value(picker, &today), SULFUR_STATUS_SUCCESS);
    assert_true(today.year > 1 && today.year < 9999);
    assert_int_equal(sulfur_ui_datetime_selector_open_calendar(picker), SULFUR_STATUS_SUCCESS);
    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(row);
    sulfur_event_context_destroy(events);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(lifecycle),
        cmocka_unit_test(selector_navigation_and_confirmation),
        cmocka_unit_test(selector_batched_loading),
        cmocka_unit_test(color_edits_and_cancellation),
        cmocka_unit_test(color_drag_and_keyboard),
        cmocka_unit_test(datetime_edit_and_choose),
        cmocka_unit_test(parent_child),
        cmocka_unit_test(anchored),
        cmocka_unit_test(modal_control_focus),
        cmocka_unit_test(variant_timing_focus_and_ownership),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
