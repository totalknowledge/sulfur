#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include "ui/ui_internal.h"

typedef struct selection_fixture {
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_selection_group *group;
    sulfur_ui_selection_event changes[16];
    size_t change_count;
    bool check_committed;
} selection_fixture;

static sulfur_event_flow selection_changed(const void *payload, void *user)
{
    selection_fixture *fixture = user;
    const sulfur_ui_selection_event *change = payload;
    assert_true(fixture->change_count < sizeof fixture->changes / sizeof fixture->changes[0]);
    fixture->changes[fixture->change_count++] = *change;
    if (fixture->check_committed) {
        assert_int_equal(sulfur_ui_selection_group_selected(fixture->group), change->selected_member_id);
    }
    return SULFUR_EVENT_CONTINUE;
}

static void setup_fixture(selection_fixture *fixture)
{
    assert_int_equal(sulfur_event_context_create(NULL, &fixture->events), SULFUR_STATUS_SUCCESS);
    sulfur_ui_configuration config = {
        .events = fixture->events, .context_id = 42U, .width = 320, .height = 240,
    };
    assert_int_equal(sulfur_ui_context_create(&config, &fixture->ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_create(fixture->ui, &fixture->group), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(fixture->events, &sulfur_ui_selection_event_type,
        0, selection_changed, fixture, &subscription), SULFUR_STATUS_SUCCESS);
}

static void release_fixture(selection_fixture *fixture)
{
    sulfur_ui_context_destroy(fixture->ui);
    sulfur_event_context_destroy(fixture->events);
}

static sulfur_ui_button *make_button(sulfur_ui_context *ui)
{
    sulfur_ui_button *button = NULL;
    assert_int_equal(sulfur_ui_button_create(ui, &button), SULFUR_STATUS_SUCCESS);
    return button;
}

static void group_policies_and_lifecycle(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    setup_fixture(&fixture);
    sulfur_ui_selection_group *group = fixture.group;
    assert_int_equal(sulfur_ui_selection_group_selected(group), 0U);
    assert_int_equal(sulfur_ui_selection_group_clear(group, true), SULFUR_STATUS_SUCCESS);

    sulfur_ui_button *first = make_button(fixture.ui);
    sulfur_ui_button *hidden = make_button(fixture.ui);
    sulfur_ui_button *disabled = make_button(fixture.ui);
    sulfur_ui_button *last = make_button(fixture.ui);
    sulfur_ui_control *controls[] = {
        sulfur_ui_button_control(first), sulfur_ui_button_control(hidden),
        sulfur_ui_button_control(disabled), sulfur_ui_button_control(last),
    };
    uint64_t ids[4] = {0};
    for (size_t i = 0; i < 4; ++i) {
        assert_int_equal(sulfur_ui_selection_group_add(group, controls[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_selection_group_member(group, i, &ids[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(ids[i], sulfur_ui_control_id(controls[i]));
    }
    fixture.check_committed = true;
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.change_count, 1U);
    assert_int_equal(fixture.changes[0].group_id, sulfur_ui_selection_group_id(group));
    assert_int_equal(fixture.changes[0].previous_member_id, 0U);
    assert_int_equal(fixture.changes[0].selected_member_id, ids[0]);
    assert_true(fixture.changes[0].monotonic_ns > 0U);
    assert_int_equal(sulfur_ui_selection_group_clear(group, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_selection_group_select(group, UINT64_MAX, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_selection_group_select(group, ids[0], true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_visible(controls[1], false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_enabled(controls[2], false), SULFUR_STATUS_SUCCESS);
    sulfur_ui_button_destroy(first);
    assert_int_equal(sulfur_ui_selection_group_selected(group), ids[3]);
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.change_count, 2U);
    assert_int_equal(fixture.changes[1].previous_member_id, ids[0]);
    assert_int_equal(fixture.changes[1].selected_member_id, ids[3]);

    assert_int_equal(sulfur_ui_selection_group_set_policy(group, SULFUR_UI_SELECTION_OPTIONAL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_select(group, ids[2], false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_remove(group, ids[2]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_selected(group), 0U);
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.change_count, 3U);
    assert_int_equal(sulfur_ui_selection_group_select(group, ids[3], false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_clear(group, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_set_policy(group, SULFUR_UI_SELECTION_REQUIRED),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_selected(group), ids[3]);
    sulfur_ui_button_destroy(last);
    assert_int_equal(sulfur_ui_selection_group_selected(group), ids[1]);
    fixture.check_committed = false;
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    const uint64_t previous_group = sulfur_ui_selection_group_id(group);
    sulfur_ui_selection_group_destroy(group);
    assert_int_equal(sulfur_ui_control_id(controls[1]), ids[1]);
    assert_int_equal(sulfur_ui_selection_group_create(fixture.ui, &fixture.group), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_selection_group_id(fixture.group) > previous_group);
    release_fixture(&fixture);
}

static void group_context_and_modal_scope(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    selection_fixture other = {0};
    setup_fixture(&fixture);
    setup_fixture(&other);
    sulfur_ui_control *outside = sulfur_ui_button_control(make_button(fixture.ui));
    sulfur_ui_control *inside = sulfur_ui_button_control(make_button(fixture.ui));
    sulfur_ui_control *foreign = sulfur_ui_button_control(make_button(other.ui));
    sulfur_ui_modal *modal = NULL;
    assert_int_equal(sulfur_ui_modal_create(fixture.ui, &modal), SULFUR_STATUS_SUCCESS);
    sulfur_pane *pane = NULL;
    assert_int_equal(sulfur_ui_modal_get_pane(modal, &pane), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item item = {0};
    assert_int_equal(sulfur_pane_insert_control(pane, inside, 0U, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(pane, foreign, 1U, &item), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_selection_group_add(fixture.group, outside), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_add(fixture.group, foreign), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_selection_group_add(fixture.group, inside), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_selection_group *independent = NULL;
    assert_int_equal(sulfur_ui_selection_group_create(fixture.ui, &independent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_add(independent, inside), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_add(independent, outside), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_selection_group_selected(fixture.group), sulfur_ui_control_id(outside));
    assert_int_equal(sulfur_ui_selection_group_selected(independent), sulfur_ui_control_id(inside));
    sulfur_ui_modal_destroy(modal);
    assert_null(sulfur_ui_control_get_pane(inside));
    assert_int_equal(sulfur_ui_selection_group_remove(independent, sulfur_ui_control_id(inside)),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_selected(independent), 0U);
    release_fixture(&other);
    release_fixture(&fixture);
}

static sulfur_ui_radio_button *make_radio(sulfur_ui_context *ui, sulfur_ui_selection_group *group,
    const char *text, double x)
{
    sulfur_ui_radio_button *radio = NULL;
    assert_int_equal(sulfur_ui_radio_button_create(ui, &radio), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
    assert_int_equal(sulfur_ui_control_set_text(control, text), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(control,
        (sulfur_ui_rect){x, 20.0, 70.0, 34.0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_radio_button_set_group(radio, group), SULFUR_STATUS_SUCCESS);
    return radio;
}

static void send_input(sulfur_ui_context *ui, sulfur_input_event_kind kind, size_t code,
    double x, double y, uint32_t modifiers)
{
    bool handled = false;
    assert_int_equal(sulfur_ui_handle_input(ui, &(sulfur_input_event){
        .kind = kind, .control_index = code, .monotonic_ns = 500000000U,
        .x = x, .y = y, .contact_id = 4U, .modifiers = modifiers,
    }, &handled), SULFUR_STATUS_SUCCESS);
}

static void expect_focus(sulfur_ui_context *ui, sulfur_ui_control *expected)
{
    sulfur_ui_control *focused = NULL;
    assert_int_equal(sulfur_ui_get_focus(ui, &focused), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(focused, expected);
}

static bool button_is_selected(const sulfur_ui_button *button)
{
    sulfur_ui_button_state state;
    assert_int_equal(sulfur_ui_button_get_state(button, &state), SULFUR_STATUS_SUCCESS);
    return state.selected;
}

static void button_group_selection_and_navigation(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    setup_fixture(&fixture);
    sulfur_ui_button *first = make_button(fixture.ui);
    sulfur_ui_button *middle = make_button(fixture.ui);
    sulfur_ui_button *last = make_button(fixture.ui);
    sulfur_ui_control *first_control = sulfur_ui_button_control(first);
    sulfur_ui_control *last_control = sulfur_ui_button_control(last);
    uint64_t first_id = sulfur_ui_control_id(first_control);
    uint64_t last_id = sulfur_ui_control_id(last_control);
    assert_int_equal(sulfur_ui_button_set_toggle(first, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_group(first, fixture.group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_group(middle, fixture.group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_add(fixture.group, last_control), SULFUR_STATUS_SUCCESS);
    assert_true(button_is_selected(first));
    assert_false(button_is_selected(last));
    assert_ptr_equal(sulfur_ui_button_get_group(last), fixture.group);
    assert_int_equal(sulfur_ui_button_activate(first), SULFUR_STATUS_SUCCESS);
    assert_true(button_is_selected(first));
    assert_int_equal(sulfur_ui_button_set_selected(first, false), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_button_set_selected(last, true), SULFUR_STATUS_SUCCESS);
    assert_false(button_is_selected(first));
    assert_true(button_is_selected(last));
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(last_control, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.selected);
    assert_int_equal(info.group_id, sulfur_ui_selection_group_id(fixture.group));
    assert_int_equal(info.group_size, 3U);
    assert_int_equal(info.position_in_group, 3U);
    assert_int_equal(sulfur_ui_button_set_visible(middle, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_next(fixture.ui, false), SULFUR_STATUS_SUCCESS);
    expect_focus(fixture.ui, last_control);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 105U, 0, 0, 0U);
    expect_focus(fixture.ui, first_control);
    assert_true(button_is_selected(first));
    assert_false(button_is_selected(last));
    assert_int_equal(sulfur_ui_selection_group_set_policy(fixture.group, SULFUR_UI_SELECTION_OPTIONAL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_selected(first, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_selected(fixture.group), 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 57U, 0, 0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_RELEASED, 57U, 0, 0, 0U);
    assert_true(button_is_selected(first));
    assert_int_equal(sulfur_ui_button_set_group(first, NULL), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_ui_button_get_group(first));
    assert_false(button_is_selected(first));
    assert_int_equal(sulfur_ui_button_activate(first), SULFUR_STATUS_SUCCESS);
    assert_true(button_is_selected(first));
    assert_int_equal(sulfur_ui_selection_group_selected(fixture.group), 0U);

    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.change_count, 6U);
    assert_int_equal(fixture.changes[1].source, SULFUR_UI_SOURCE_PROGRAMMATIC);
    assert_int_equal(fixture.changes[1].previous_member_id, first_id);
    assert_int_equal(fixture.changes[1].selected_member_id, last_id);
    assert_int_equal(fixture.changes[2].source, SULFUR_UI_SOURCE_KEYBOARD);
    assert_int_equal(fixture.changes[2].previous_member_id, last_id);
    assert_int_equal(fixture.changes[2].selected_member_id, first_id);
    assert_int_equal(fixture.changes[3].selected_member_id, 0U);
    assert_int_equal(fixture.changes[4].source, SULFUR_UI_SOURCE_KEYBOARD);
    assert_int_equal(fixture.changes[4].selected_member_id, first_id);
    assert_int_equal(fixture.changes[5].selected_member_id, 0U);
    release_fixture(&fixture);
}

static void radio_navigation_and_activation(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    setup_fixture(&fixture);
    sulfur_ui_control *before = sulfur_ui_button_control(make_button(fixture.ui));
    sulfur_ui_radio_button *first = make_radio(fixture.ui, fixture.group, "First", 10.0);
    sulfur_ui_radio_button *middle = make_radio(fixture.ui, fixture.group, "Middle", 90.0);
    sulfur_ui_radio_button *last = make_radio(fixture.ui, fixture.group, "Last", 170.0);
    sulfur_ui_control *after = sulfur_ui_button_control(make_button(fixture.ui));
    assert_int_equal(sulfur_ui_radio_button_set_selected(last, true, false), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_radio_button_is_selected(first));
    sulfur_ui_control *first_control = sulfur_ui_radio_button_control(first);
    sulfur_ui_control *last_control = sulfur_ui_radio_button_control(last);
    assert_int_equal(sulfur_ui_control_set_stacking(first_control, 20), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_enabled(sulfur_ui_radio_button_control(middle), false),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(fixture.ui, before, true), SULFUR_STATUS_SUCCESS);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, last_control);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, after);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 15U, 0.0, 0.0, SULFUR_INPUT_MOD_SHIFT);
    expect_focus(fixture.ui, last_control);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 106U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, first_control);
    assert_true(sulfur_ui_radio_button_is_selected(first));
    assert_false(sulfur_ui_radio_button_is_selected(last));
    assert_int_equal(sulfur_ui_selection_group_set_navigation(fixture.group,
        SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, false), SULFUR_STATUS_SUCCESS);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 105U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, first_control);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 108U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, first_control);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 106U, 0.0, 0.0, 0U);
    expect_focus(fixture.ui, last_control);
    assert_true(sulfur_ui_radio_button_is_selected(last));
    assert_int_equal(sulfur_ui_focus_control(fixture.ui, first_control, true), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_radio_button_is_selected(last));
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 57U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_REPEATED, 57U, 0.0, 0.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(last));
    send_input(fixture.ui, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(first));
    send_input(fixture.ui, SULFUR_INPUT_POINTER_MOVED, 0U, 205.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_PRESSED, 272U, 205.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_POINTER_MOVED, 0U, 280.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_RELEASED, 272U, 280.0, 36.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(first));
    send_input(fixture.ui, SULFUR_INPUT_POINTER_MOVED, 0U, 206.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_PRESSED, 272U, 206.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_RELEASED, 272U, 206.0, 36.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(last));
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_BEGAN, 0U, 38.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_CANCELLED, 0U, 38.0, 36.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(last));
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_BEGAN, 0U, 38.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_ENDED, 0U, 38.0, 36.0, 0U);
    assert_true(sulfur_ui_radio_button_is_selected(first));

    assert_int_equal(sulfur_ui_selection_group_set_policy(fixture.group, SULFUR_UI_SELECTION_OPTIONAL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_activate(first_control), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_radio_button_is_selected(first));
    assert_int_equal(sulfur_ui_control_set_visible(first_control, false), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_radio_button_is_selected(first));
    assert_int_equal(sulfur_ui_focus_control(fixture.ui, before, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_next(fixture.ui, false), SULFUR_STATUS_SUCCESS);
    expect_focus(fixture.ui, last_control);

    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(last_control, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_RADIO_BUTTON);
    assert_string_equal(info.name, "Last");
    assert_false(info.selected);
    assert_true(info.focused);
    assert_int_equal(info.group_id, sulfur_ui_selection_group_id(fixture.group));
    assert_int_equal(info.group_size, 3U);
    assert_int_equal(info.position_in_group, 3U);
    release_fixture(&fixture);
}

static void radio_layout_and_standalone(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    setup_fixture(&fixture);
    sulfur_ui_radio_button *radio = make_radio(fixture.ui, NULL, "Preview", 10.0);
    sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
    assert_null(sulfur_ui_radio_button_get_group(radio));
    assert_int_equal(sulfur_ui_control_activate(control), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_radio_button_is_selected(radio));
    assert_int_equal(sulfur_ui_radio_button_set_selected(radio, false, true), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_radio_button_is_selected(radio));
    assert_int_equal(sulfur_ui_radio_button_set_indicator_geometry(radio, 28.0, 2.0, 26.0, 6.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_radio_button_set_indicator_geometry(radio, 28.0, 2.0, 14.0, 6.0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_indicator_placement(control, SULFUR_UI_INDICATOR_ABOVE),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_END, SULFUR_UI_ALIGN_CENTER),
        SULFUR_STATUS_SUCCESS);
    double width;
    double height;
    assert_int_equal(sulfur_ui_control_measure(control, &width, &height), SULFUR_STATUS_SUCCESS);
    assert_true(width >= 36.0 && height > 42.0);
    sulfur_pane *pane = NULL;
    assert_int_equal(sulfur_pane_create_detached(&pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(pane, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(pane, control, 0U, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_PERCENT, 50.0},
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(pane, (sulfur_layout_rect){10.0, 15.0, 240.0, 120.0}),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(control, &bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.width, 120.0, 0.001);
    assert_float_equal(bounds.height, height, 0.001);
    assert_int_equal(sulfur_ui_set_theme(fixture.ui, SULFUR_UI_THEME_DARK), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(pane, (sulfur_layout_rect){10.0, 15.0, 180.0, 120.0}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_bounds(control, &bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.width, 90.0, 0.001);
    sulfur_pane_destroy(pane);
    assert_null(sulfur_ui_control_get_pane(control));
    release_fixture(&fixture);
}

typedef struct switch_observer {
    sulfur_ui_switch *control;
    sulfur_ui_switch_event last;
    size_t count;
    size_t activations;
} switch_observer;

static sulfur_event_flow switch_changed(const void *payload, void *user)
{
    switch_observer *observer = user;
    observer->last = *(const sulfur_ui_switch_event *)payload;
    assert_true(sulfur_ui_switch_get_value(observer->control) == observer->last.value);
    ++observer->count;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow switch_activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    switch_observer *observer = user;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        assert_true(observer->count > observer->activations);
        assert_int_equal(observer->last.source, event->source);
        assert_int_equal(observer->last.monotonic_ns, event->monotonic_ns);
        ++observer->activations;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void switch_activation_and_measurement(void **state)
{
    (void)state;
    selection_fixture fixture = {0};
    setup_fixture(&fixture);
    sulfur_ui_switch *toggle = NULL;
    assert_int_equal(sulfur_ui_switch_create(fixture.ui, &toggle), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_switch_control(toggle);
    assert_false(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_ui_control_set_text(control, "Tracking"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_accessibility(control, NULL, "Turns tracking on or off."),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(control, (sulfur_ui_rect){10.0, 20.0, 180.0, 46.0}),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_switch_geometry geometry = {70.0, 32.0, 16.0, 1.0, 22.0, 22.0, 11.0, 3.0, 10.0};
    assert_int_equal(sulfur_ui_switch_set_geometry(toggle, &geometry), SULFUR_STATUS_SUCCESS);
    geometry.thumb_spacing = 12.0;
    assert_int_equal(sulfur_ui_switch_set_geometry(toggle, &geometry), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_switch_set_track_text(toggle, "OFF", "ON"), SULFUR_STATUS_SUCCESS);
    double w1;
    double h1;
    assert_int_equal(sulfur_ui_control_measure(control, &w1, &h1), SULFUR_STATUS_SUCCESS);
    assert_true(w1 > 88.0);
    assert_float_equal(h1, 40.0, 0.001);

    switch_observer observer = {.control = toggle};
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(fixture.events, &sulfur_ui_switch_event_type, 0,
        switch_changed, &observer, &subscription), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(fixture.events, &sulfur_ui_event_type, 0,
        switch_activated, &observer, &subscription), SULFUR_STATUS_SUCCESS);

    send_input(fixture.ui, SULFUR_INPUT_POINTER_MOVED, 0U, 145.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_PRESSED, 272U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_PRESSED, 272U, 0.0, 0.0, 0U);
    assert_false(sulfur_ui_switch_get_value(toggle));
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_RELEASED, 272U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_BUTTON_RELEASED, 272U, 0.0, 0.0, 0U);
    assert_true(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observer.count, 1U);
    assert_int_equal(observer.activations, 1U);
    assert_int_equal(observer.last.source, SULFUR_UI_SOURCE_POINTER);

    send_input(fixture.ui, SULFUR_INPUT_CONTACT_BEGAN, 0U, 145.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_CANCELLED, 0U, 145.0, 36.0, 0U);
    assert_true(sulfur_ui_switch_get_value(toggle));
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_BEGAN, 0U, 145.0, 36.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_CONTACT_ENDED, 0U, 145.0, 36.0, 0U);
    assert_false(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observer.count, 2U);
    assert_int_equal(observer.last.source, SULFUR_UI_SOURCE_TOUCH);

    assert_int_equal(sulfur_ui_focus_control(fixture.ui, control, true), SULFUR_STATUS_SUCCESS);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 57U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_REPEATED, 57U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 1U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0, 0U);
    assert_false(sulfur_ui_switch_get_value(toggle));
    send_input(fixture.ui, SULFUR_INPUT_KEY_PRESSED, 28U, 0.0, 0.0, 0U);
    send_input(fixture.ui, SULFUR_INPUT_KEY_RELEASED, 57U, 0.0, 0.0, 0U);
    assert_false(sulfur_ui_switch_get_value(toggle));
    send_input(fixture.ui, SULFUR_INPUT_KEY_RELEASED, 28U, 0.0, 0.0, 0U);
    assert_true(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observer.count, 3U);
    assert_int_equal(observer.last.source, SULFUR_UI_SOURCE_KEYBOARD);
    double w2;
    double h2;
    assert_int_equal(sulfur_ui_control_measure(control, &w2, &h2), SULFUR_STATUS_SUCCESS);
    assert_float_equal(w1, w2, 0.001);
    assert_float_equal(h1, h2, 0.001);
    assert_int_equal(sulfur_ui_control_set_enabled(control, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_activate(control), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, true, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_toggle(toggle), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_event_dispatch(fixture.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observer.count, 4U);
    assert_int_equal(observer.last.source, SULFUR_UI_SOURCE_PROGRAMMATIC);
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(control, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_SWITCH);
    assert_false(info.selected);
    assert_false(info.enabled);
    assert_string_equal(info.name, "Tracking");
    assert_string_equal(info.description, "Turns tracking on or off.");
    release_fixture(&fixture);
}

static uint64_t test_clock(void *user)
{
    return *(uint64_t *)user;
}

static void switch_animation_and_visibility(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_switch *toggle = NULL;
    sulfur_pane *pane = NULL;
    uint64_t now = 100000000U;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &(sulfur_event_loop_configuration){
        .clock = test_clock, .clock_user = &now,
    }, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .context_id = 1U, .width = 160.0, .height = 100.0,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_create(ui, &toggle), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&pane), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_switch_control(toggle);
    assert_int_equal(sulfur_pane_insert_control(pane, control, 0U, &(sulfur_layout_item){0}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_transition_duration(toggle, 80000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, true, false), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_switch_get_value(toggle));
    assert_non_null(ui->transitions);
    sulfur_ui_transition *transition = ui->transitions;
    assert_float_equal(sulfur_ui_transition_value(transition), 0.0, 0.0001);
    sulfur_ui_clear_dirty(ui);
    now += 40000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_is_dirty(ui));
    assert_float_equal(sulfur_ui_transition_value(transition), 0.5, 0.0001);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, false, false), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_switch_get_value(toggle));
    assert_float_equal(sulfur_ui_transition_value(transition), 0.5, 0.0001);
    now += 40000000U;
    assert_float_equal(sulfur_ui_transition_value(transition), 0.25, 0.0001);
    now += 40000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_null(ui->transitions);
    assert_int_equal(ui->transition_timer, 0U);
    assert_float_equal(sulfur_ui_transition_value(transition), 0.0, 0.0001);
    sulfur_ui_clear_dirty(ui);
    now += 100000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_is_dirty(ui));

    assert_int_equal(sulfur_ui_switch_set_value(toggle, true, false), SULFUR_STATUS_SUCCESS);
    assert_non_null(ui->transitions);
    assert_int_equal(sulfur_pane_set_visible(pane, false), SULFUR_STATUS_SUCCESS);
    assert_null(ui->transitions);
    assert_int_equal(ui->transition_timer, 0U);
    assert_int_equal(sulfur_pane_set_visible(pane, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, false, false), SULFUR_STATUS_SUCCESS);
    assert_non_null(ui->transitions);
    assert_int_equal(sulfur_ui_set_animations_enabled(ui, false), SULFUR_STATUS_SUCCESS);
    assert_null(ui->transitions);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, true, false), SULFUR_STATUS_SUCCESS);
    assert_null(ui->transitions);
    assert_int_equal(sulfur_ui_set_animations_enabled(ui, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, false, false), SULFUR_STATUS_SUCCESS);
    assert_non_null(ui->transitions);
    sulfur_ui_switch_destroy(toggle);
    assert_null(ui->transitions);
    assert_int_equal(ui->transition_timer, 0U);
    sulfur_pane_destroy(pane);
    sulfur_ui_context_destroy(ui);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void controller_and_modal_focus(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION),
        SULFUR_STATUS_SUCCESS);
    const sulfur_input_control buttons[] = {
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 304U},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 547U},
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 310U},
    };
    sulfur_input_device_id device;
    assert_int_equal(sulfur_input_device_register(input, &(sulfur_input_device_information){
        .backend = SULFUR_INPUT_BACKEND_APPLICATION, .name = "Controller fixture",
        .classification = SULFUR_INPUT_CLASS_CONTROLLER, .virtual_device = true,
    }, buttons, sizeof buttons / sizeof buttons[0], &device), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .input = input, .context_id = 1U, .width = 320.0, .height = 240.0,
        .bindings = {.controller_activate = 304U, .controller_next = 310U},
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_ui_modal *modal = NULL;
    sulfur_ui_selection_group *group = NULL;
    sulfur_ui_switch *toggle = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_blocking(modal, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_create(ui, &group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_create(ui, &toggle), SULFUR_STATUS_SUCCESS);
    sulfur_ui_radio_button *left = make_radio(ui, NULL, "Left", 10.0);
    sulfur_ui_radio_button *right = make_radio(ui, NULL, "Right", 90.0);
    sulfur_ui_control *left_control = sulfur_ui_radio_button_control(left);
    sulfur_ui_control *right_control = sulfur_ui_radio_button_control(right);
    sulfur_ui_control *switch_control = sulfur_ui_switch_control(toggle);
    assert_int_equal(sulfur_ui_modal_add_control(modal, left_control), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_add_control(modal, right_control), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_add_control(modal, switch_control), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_navigation_order(switch_control, 10), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_radio_button_set_group(left, group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_radio_button_set_group(right, group), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *outside = sulfur_ui_button_control(make_button(ui));
    assert_int_equal(sulfur_ui_focus_control(ui, left_control, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, outside, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_focus_control(ui, left_control, true), SULFUR_STATUS_SUCCESS);
    bool handled = false;
    sulfur_input_event event = {.kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device, .control_index = 1U};
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    expect_focus(ui, right_control);
    assert_true(sulfur_ui_radio_button_is_selected(right));
    assert_int_equal(sulfur_ui_selection_group_set_policy(group, SULFUR_UI_SELECTION_OPTIONAL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_selection_group_clear(group, false), SULFUR_STATUS_SUCCESS);
    event.control_index = 0U;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_radio_button_is_selected(right));
    event.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_radio_button_is_selected(right));

    event.kind = SULFUR_INPUT_BUTTON_PRESSED;
    event.control_index = 2U;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    expect_focus(ui, switch_control);
    event.control_index = 0U;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_switch_get_value(toggle));
    event.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_switch_get_value(toggle));
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_switch_get_value(toggle));

    sulfur_ui_button *button = make_button(ui);
    sulfur_ui_control *button_control = sulfur_ui_button_control(button);
    assert_int_equal(sulfur_ui_modal_add_control(modal, button_control), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_group(button, group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, right_control, true), SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_BUTTON_PRESSED;
    event.control_index = 1U;
    assert_int_equal(sulfur_ui_handle_input(ui, &event, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    expect_focus(ui, button_control);
    assert_true(button_is_selected(button));
    assert_false(sulfur_ui_radio_button_is_selected(right));

    sulfur_ui_context_destroy(ui);
    sulfur_input_context_destroy(input);
    sulfur_event_context_destroy(events);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(group_policies_and_lifecycle),
        cmocka_unit_test(group_context_and_modal_scope),
        cmocka_unit_test(button_group_selection_and_navigation),
        cmocka_unit_test(radio_navigation_and_activation),
        cmocka_unit_test(radio_layout_and_standalone),
        cmocka_unit_test(switch_activation_and_measurement),
        cmocka_unit_test(switch_animation_and_visibility),
        cmocka_unit_test(controller_and_modal_focus),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
