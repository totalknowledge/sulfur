#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "ui/ui_internal.h"

#include <linux/input-event-codes.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_ui_context *ui;
    sulfur_ui_pane_event last;
    size_t counts[SULFUR_UI_PANE_COLLAPSED + 1U];
    size_t generic_selection_events;
    uint64_t now;
} fixture;

static uint64_t fixture_clock(void *user)
{
    return ((fixture *)user)->now;
}

static sulfur_event_flow on_pane(const void *payload, void *user)
{
    fixture *test = user;
    test->last = *(const sulfur_ui_pane_event *)payload;
    ++test->counts[test->last.kind];
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_generic_selection(const void *payload, void *user)
{
    (void)payload;
    fixture *test = user;
    ++test->generic_selection_events;
    return SULFUR_EVENT_CONTINUE;
}

static void prepare(fixture *test)
{
    assert_int_equal(sulfur_event_context_create(NULL, &test->events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(test->events,
        &(sulfur_event_loop_configuration){.clock = fixture_clock, .clock_user = test}, &test->loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = test->events, .loop = test->loop, .context_id = 42U, .width = 500, .height = 320,
    }, &test->ui), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_pane_event_type, 0, on_pane, test, &subscription),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_selection_event_type, 0, on_generic_selection, test,
        &subscription), SULFUR_STATUS_SUCCESS);
}

static void cleanup(fixture *test)
{
    sulfur_ui_context_destroy(test->ui);
    sulfur_event_loop_destroy(test->loop);
    sulfur_event_context_destroy(test->events);
}

static sulfur_pane *pane(void)
{
    sulfur_pane *created = NULL;
    assert_int_equal(sulfur_pane_create_detached(&created), SULFUR_STATUS_SUCCESS);
    return created;
}

static void send(fixture *test, sulfur_input_event_kind kind, uint32_t code, double x, double y)
{
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &(sulfur_input_event){
        .kind = kind, .control_index = code, .x = x, .y = y, .contact_id = 4U, .monotonic_ns = 80000000U,
    }, &handled), SULFUR_STATUS_SUCCESS);
}

static void flush(fixture *test)
{
    assert_int_equal(sulfur_event_dispatch(test->events, 0U, NULL), SULFUR_STATUS_SUCCESS);
}

static sulfur_layout_rect bounds(sulfur_pane *pane, bool content)
{
    sulfur_layout_rect rect;
    assert_int_equal(sulfur_pane_get_layout_bounds(pane, content ? NULL : &rect, content ? &rect : NULL),
        SULFUR_STATUS_SUCCESS);
    return rect;
}

static void tabs_select_layout_and_ownership(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane();
    sulfur_pane *panels[3] = {pane(), pane(), pane()};
    sulfur_ui_tabs *tabs = NULL;
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .padding = {4, 3, 4, 3}, .border = {1, 1, 1, 1}, .overflow = SULFUR_LAYOUT_CLIP,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_create(test.ui, root, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 30.0, .tab_length = 90.0,
    }, &tabs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, panels[0], 0U,
        &(sulfur_ui_tab_configuration){.label = "First", .closable = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, panels[1], 1U,
        &(sulfur_ui_tab_configuration){.label = "Disabled", .disabled = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, panels[2], 2U,
        &(sulfur_ui_tab_configuration){.label = "Third"}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){8, 10, 190, 160}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_selected(tabs), sulfur_pane_id(panels[0]));
    assert_true(sulfur_pane_layout_visible(panels[0]));
    assert_false(sulfur_pane_layout_visible(panels[2]));
    assert_float_equal(bounds(root, true).y, 44.0, 0.001);
    assert_float_equal(bounds(panels[0], false).height, 122.0, 0.001);
    sulfur_ui_control *first = sulfur_ui_tabs_control(tabs, sulfur_pane_id(panels[0]));
    assert_int_equal(sulfur_ui_focus_control(test.ui, first, true), SULFUR_STATUS_SUCCESS);
    send(&test, SULFUR_INPUT_KEY_PRESSED, KEY_DELETE, 0, 0);
    flush(&test);
    assert_int_equal(test.counts[SULFUR_UI_TAB_CLOSE_REQUESTED], 1U);
    assert_int_equal(test.last.first_pane_id, sulfur_pane_id(panels[0]));
    assert_int_equal(sulfur_ui_tabs_count(tabs), 3U);
    send(&test, SULFUR_INPUT_KEY_PRESSED, KEY_RIGHT, 0, 0);
    assert_int_equal(sulfur_ui_tabs_selected(tabs), sulfur_pane_id(panels[2]));
    assert_false(sulfur_pane_layout_visible(panels[0]));
    sulfur_ui_rect tab_bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(sulfur_ui_tabs_control(tabs, sulfur_pane_id(panels[2])),
        &tab_bounds), SULFUR_STATUS_SUCCESS);
    assert_true(tab_bounds.x + tab_bounds.width <= 194.0);
    assert_int_equal(sulfur_ui_tabs_move(tabs, sulfur_pane_id(panels[2]), 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_select(tabs, sulfur_pane_id(panels[2])), SULFUR_STATUS_SUCCESS);
    sulfur_ui_tab_information tab_info;
    assert_int_equal(sulfur_ui_tabs_get_tab(tabs, 0U, &tab_info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(tab_info.pane_id, sulfur_pane_id(panels[2]));
    assert_ptr_equal(tab_info.pane, panels[2]);
    assert_ptr_equal(tab_info.control, sulfur_ui_tabs_control(tabs, sulfur_pane_id(panels[2])));
    assert_true(tab_info.selected);
    assert_int_equal(sulfur_ui_tabs_get_tab(tabs, 1U, &tab_info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(tab_info.pane_id, sulfur_pane_id(panels[0]));
    assert_true(tab_info.closable);
    assert_false(tab_info.selected);
    assert_int_equal(sulfur_ui_tabs_get_tab(tabs, 2U, &tab_info), SULFUR_STATUS_SUCCESS);
    assert_true(tab_info.disabled);
    assert_int_equal(sulfur_ui_tabs_get_tab(tabs, 3U, &tab_info), SULFUR_STATUS_INVALID_ARGUMENT);
    flush(&test);
    assert_int_equal(test.counts[SULFUR_UI_TAB_SELECTED], 2U);
    assert_int_equal(test.counts[SULFUR_UI_TAB_REORDERED], 1U);
    assert_int_equal(test.generic_selection_events, 0U);
    sulfur_pane_destroy(panels[2]);
    assert_int_equal(sulfur_ui_tabs_count(tabs), 2U);
    assert_int_equal(sulfur_ui_tabs_selected(tabs), sulfur_pane_id(panels[0]));
    sulfur_ui_tabs_destroy(tabs);
    assert_null(sulfur_pane_get_parent(panels[0]));
    assert_true(sulfur_pane_layout_visible(panels[1]));
    assert_float_equal(bounds(root, true).y, 14.0, 0.001);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(panels[0]);
    sulfur_pane_destroy(panels[1]);
    cleanup(&test);
}

static void splitter_constraints_preview_and_removal(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane(), *first = pane(), *second = pane(), *other = pane();
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(first, &(sulfur_pane_layout){.min_width = 45, .max_width = 140}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(second, &(sulfur_pane_layout){.min_width = 55}),
        SULFUR_STATUS_SUCCESS);
    sulfur_layout_item fill = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1}};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0U, &fill), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1U, &fill), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, other, 2U, &fill), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 306, 90}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_splitter *split = NULL;
    assert_int_equal(sulfur_ui_splitter_create(test.ui, first, second, &(sulfur_ui_splitter_configuration){
        .thickness = 6, .hit_size = 16, .keyboard_step = 10, .preview = true, .collapsible = true, .resettable = true,
    }, &split), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect divider;
    assert_int_equal(sulfur_ui_control_get_bounds(sulfur_ui_splitter_control(split), &divider), SULFUR_STATUS_SUCCESS);
    assert_float_equal(divider.x, 100.0, 0.001);
    double x = divider.x - 2.0;
    send(&test, SULFUR_INPUT_POINTER_MOVED, 0U, x, 40);
    send(&test, SULFUR_INPUT_BUTTON_PRESSED, BTN_LEFT, x, 40);
    send(&test, SULFUR_INPUT_POINTER_MOVED, 0U, x + 25.0, 40);
    assert_float_equal(bounds(first, false).width, 100.0, 0.001);
    send(&test, SULFUR_INPUT_BUTTON_RELEASED, BTN_LEFT, x + 25.0, 40);
    assert_float_equal(bounds(first, false).width, 125.0, 0.001);
    sulfur_ui_splitter_state split_state;
    assert_int_equal(sulfur_ui_splitter_get_state(split, &split_state), SULFUR_STATUS_SUCCESS);
    assert_true(split_state.horizontal);
    assert_float_equal(split_state.position, 125.0, 0.001);
    assert_float_equal(split_state.second_size, 75.0, 0.001);
    assert_false(split_state.collapsed);
    assert_float_equal(split_state.restore_position, 125.0, 0.001);
    assert_float_equal(bounds(other, false).width, 100.0, 0.001);
    flush(&test);
    assert_int_equal(test.counts[SULFUR_UI_SPLITTER_RESIZED], 1U);
    assert_int_equal(test.last.first_pane_id, sulfur_pane_id(first));
    assert_int_equal(test.last.second_pane_id, sulfur_pane_id(second));
    assert_int_equal(sulfur_ui_splitter_resize(split, 260.0), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).width, 140.0, 0.001);
    assert_float_equal(bounds(second, false).width, 60.0, 0.001);
    assert_float_equal(bounds(other, false).width, 100.0, 0.001);
    assert_int_equal(sulfur_ui_splitter_collapse(split, true), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).width, 45.0, 0.001);
    assert_int_equal(sulfur_ui_splitter_get_state(split, &split_state), SULFUR_STATUS_SUCCESS);
    assert_true(split_state.collapsed);
    assert_true(split_state.first_collapsed);
    assert_false(split_state.second_collapsed);
    assert_float_equal(split_state.first_size, 45.0, 0.001);
    assert_float_equal(split_state.restore_position, 140.0, 0.001);
    assert_float_equal(split_state.restore_ratio, 0.7, 0.001);
    assert_int_equal(sulfur_ui_splitter_restore(split), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_splitter_get_state(split, &split_state), SULFUR_STATUS_SUCCESS);
    assert_false(split_state.collapsed);
    assert_float_equal(split_state.position, 140.0, 0.001);
    assert_float_equal(bounds(first, false).width, 140.0, 0.001);
    assert_int_equal(sulfur_ui_splitter_reset(split), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 366, 90}), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).width, 120.0, 0.001);
    assert_float_equal(bounds(second, false).width, 120.0, 0.001);
    sulfur_pane_destroy(second);
    assert_int_equal(sulfur_pane_child_count(root), 2U);
    assert_int_equal(test.ui->control_count, 0U);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(other);
    cleanup(&test);
}

static void tabs_fill_after_resize_and_reorder(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane();
    sulfur_pane *panels[6];
    sulfur_ui_tabs *tabs = NULL;
    assert_int_equal(sulfur_ui_tabs_create(test.ui, root, &(sulfur_ui_tabs_configuration){
        .strip_size = 42, .tab_length = SULFUR_UI_TAB_FILL, .drag_reorder = true,
    }, &tabs), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 6; ++i) {
        panels[i] = pane();
        assert_int_equal(sulfur_ui_tabs_insert(tabs, panels[i], i,
            &(sulfur_ui_tab_configuration){.label = i == 1 ? "Inputs and menus" : "Tab"}), SULFUR_STATUS_SUCCESS);
    }
    const double widths[] = {960, 620, 1403};
    for (size_t n = 0; n < 3; ++n) {
        assert_int_equal(sulfur_ui_tabs_move(tabs, sulfur_pane_id(panels[n]), 5), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, widths[n], 420}), SULFUR_STATUS_SUCCESS);
        double right = 0;
        for (size_t i = 0; i < 6; ++i) {
            sulfur_ui_tab_information tab;
            sulfur_ui_rect rect;
            assert_int_equal(sulfur_ui_tabs_get_tab(tabs, i, &tab), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_ui_control_get_bounds(tab.control, &rect), SULFUR_STATUS_SUCCESS);
            assert_float_equal(rect.x, right + (i == 0 ? 0 : 2), 0.001);
            assert_float_equal(rect.width, (widths[n] - 10) / 6, 0.001);
            right = rect.x + rect.width;
        }
        assert_float_equal(right, widths[n], 0.001);
    }
    cleanup(&test);
    for (size_t i = 0; i < 6; ++i) {
        sulfur_pane_destroy(panels[i]);
    }
    sulfur_pane_destroy(root);
}

static void tabs_inside_modal(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_ui_modal *modal = NULL;
    sulfur_pane *root = NULL, *first = pane(), *second = pane();
    assert_int_equal(sulfur_ui_modal_create(test.ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_pane(modal, &root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_fixed_size(modal, 280, 180), SULFUR_STATUS_SUCCESS);
    sulfur_ui_tabs *tabs = NULL;
    assert_int_equal(sulfur_ui_tabs_create(test.ui, root, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_RIGHT, .strip_size = 45, .tab_length = 56,
    }, &tabs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, first, 0U, &(sulfur_ui_tab_configuration){.label = "First"}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, second, 1U, &(sulfur_ui_tab_configuration){.label = "Second"}),
        SULFUR_STATUS_SUCCESS);
    double measured_width, measured_height;
    assert_int_equal(sulfur_pane_measure(root, &measured_width, &measured_height), SULFUR_STATUS_SUCCESS);
    assert_true(measured_width >= 45);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *tab = sulfur_ui_tabs_control(tabs, sulfur_pane_id(first));
    sulfur_ui_rect tab_bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(tab, &tab_bounds), SULFUR_STATUS_SUCCESS);
    sulfur_layout_rect content = bounds(root, true);
    assert_float_equal(tab_bounds.x, content.x + content.width, 0.001);
    assert_int_equal(sulfur_ui_focus_control(test.ui, tab, true), SULFUR_STATUS_SUCCESS);
    send(&test, SULFUR_INPUT_KEY_PRESSED, KEY_DOWN, 0, 0);
    assert_int_equal(sulfur_ui_tabs_selected(tabs), sulfur_pane_id(second));
    sulfur_ui_dropdown *dropdown = NULL;
    assert_int_equal(sulfur_ui_dropdown_create(test.ui, SULFUR_UI_DROPDOWN_MENU, "Options", &dropdown),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(second, sulfur_ui_dropdown_control(dropdown), 0U,
        &(sulfur_layout_item){.width = {SULFUR_LAYOUT_SIZE_FIXED, 90}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 26}}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_set_items(dropdown, &(sulfur_ui_dropdown_item){.label = "Item", .id = 1}, 1U),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_dropdown_open(dropdown), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_dropdown_is_open(dropdown));
    assert_int_equal(sulfur_ui_tabs_select(tabs, sulfur_pane_id(first)), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_dropdown_is_open(dropdown));
    assert_true(sulfur_ui_modal_is_open(modal));
    sulfur_ui_modal_destroy(modal);
    assert_null(sulfur_pane_get_parent(first));
    assert_null(sulfur_pane_get_parent(second));
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
    cleanup(&test);
}

static void splitter_touch_keyboard_and_reorder(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane(), *first = pane(), *second = pane(), *other = pane();
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN}),
        SULFUR_STATUS_SUCCESS);
    sulfur_layout_item fill = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1}};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0U, &fill), SULFUR_STATUS_SUCCESS);
    fill.height.value = 2;
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1U, &fill), SULFUR_STATUS_SUCCESS);
    sulfur_ui_splitter *splitter = NULL;
    assert_int_equal(sulfur_ui_splitter_create(test.ui, first, second, &(sulfur_ui_splitter_configuration){
        .thickness = 6, .hit_size = 12, .keyboard_step = 10, .fixed = true, .resettable = true,
    }, &splitter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 90, 156}), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).height, 50, 0.001);
    send(&test, SULFUR_INPUT_CONTACT_BEGAN, 0U, 40, 53);
    send(&test, SULFUR_INPUT_CONTACT_MOVED, 0U, 40, 73);
    send(&test, SULFUR_INPUT_CONTACT_CANCELLED, 0U, 40, 73);
    assert_null(test.ui->capture);
    assert_float_equal(bounds(first, false).height, 70, 0.001);
    assert_int_equal(sulfur_ui_focus_control(test.ui, sulfur_ui_splitter_control(splitter), true), SULFUR_STATUS_SUCCESS);
    send(&test, SULFUR_INPUT_KEY_PRESSED, KEY_UP, 0, 0);
    assert_float_equal(bounds(first, false).height, 60, 0.001);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 90, 216}), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).height, 60, 0.001);
    assert_int_equal(sulfur_ui_splitter_reset(splitter), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(first, false).height, 50, 0.001);
    assert_int_equal(sulfur_pane_insert_pane(root, other, 3U, &fill), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, other, 1U, &fill), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_child_count(root), 3U);
    assert_int_equal(test.ui->control_count, 0U);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
    sulfur_pane_destroy(other);
    cleanup(&test);
}

static void scrollbar_geometry_drag_and_events(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane(), *item = pane();
    assert_int_equal(sulfur_pane_insert_pane(root, item, 0U, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 310}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 98},
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_scrollbar *x = NULL, *y = NULL;
    sulfur_ui_scrollbar_configuration config = {.thickness = 12.0, .minimum_thumb = 20.0, .thumb_inset = 1.0,
        .step = 10.0, .buttons = true};
    assert_int_equal(sulfur_ui_scrollbar_create(test.ui, root, false, &config, &x), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_scrollbar_create(test.ui, root, true, &config, &y), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 12, 150, 100}), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(root, true).width, 138.0, 0.001);
    assert_float_equal(bounds(root, true).height, 88.0, 0.001);
    sulfur_ui_rect track, thumb;
    assert_int_equal(sulfur_ui_scrollbar_get_geometry(x, &track, &thumb), SULFUR_STATUS_SUCCESS);
    assert_float_equal(thumb.width, 114.0 * 138.0 / 310.0, 0.001);
    double start = thumb.x + 3.0;
    send(&test, SULFUR_INPUT_CONTACT_BEGAN, 0U, start, thumb.y + 2.0);
    send(&test, SULFUR_INPUT_CONTACT_MOVED, 0U, start + 200.0, thumb.y + 2.0);
    send(&test, SULFUR_INPUT_CONTACT_ENDED, 0U, start + 200.0, thumb.y + 2.0);
    sulfur_pane_scroll scroll;
    assert_int_equal(sulfur_pane_get_scroll(root, &scroll), SULFUR_STATUS_SUCCESS);
    assert_float_equal(scroll.x, 172.0, 0.001);
    flush(&test);
    assert_int_equal(test.counts[SULFUR_UI_PANE_SCROLLED], 1U);
    assert_int_equal(test.last.source, SULFUR_UI_SOURCE_TOUCH);
    assert_int_equal(test.last.pane_id, sulfur_pane_id(root));
    assert_int_equal(sulfur_pane_set_scroll(root, 0.0, 5.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_scroll(root, 0.0, 5.0), SULFUR_STATUS_SUCCESS);
    flush(&test);
    assert_int_equal(test.counts[SULFUR_UI_PANE_SCROLLED], 2U);
    send(&test, SULFUR_INPUT_POINTER_MOVED, 0, 50, 44);
    bool handled;
    sulfur_input_event wheel = {.kind = SULFUR_INPUT_SCROLLED, .control_index = 1, .value = -0.5};
    assert_int_equal(sulfur_ui_handle_input(test.ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_pane_get_scroll(root, &scroll), SULFUR_STATUS_SUCCESS);
    assert_float_equal(scroll.x, 14, 0.001);
    assert_float_equal(scroll.y, 5, 0.001);
    wheel.control_index = 0;
    wheel.value = 1;
    assert_int_equal(sulfur_ui_handle_input(test.ui, &wheel, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_int_equal(sulfur_pane_get_scroll(root, &scroll), SULFUR_STATUS_SUCCESS);
    assert_float_equal(scroll.y, 0, 0.001);
    config.overlay = true;
    assert_int_equal(sulfur_ui_scrollbar_configure(x, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(root, true).height, 100.0, 0.001);
    assert_float_equal(bounds(root, true).width, 150.0, 0.001);
    assert_false(sulfur_ui_scrollbar_control(y)->visible);
    config.visibility = SULFUR_UI_SCROLLBAR_ALWAYS;
    assert_int_equal(sulfur_ui_scrollbar_configure(y, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(root, true).width, 150.0, 0.001);
    assert_true(sulfur_ui_scrollbar_control(y)->visible);
    assert_false(sulfur_ui_scrollbar_control(y)->enabled);
    config.visibility = SULFUR_UI_SCROLLBAR_HIDDEN;
    assert_int_equal(sulfur_ui_scrollbar_configure(y, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(root, true).width, 150.0, 0.001);
    assert_false(sulfur_ui_scrollbar_control(y)->visible);
    sulfur_pane_destroy(root);
    assert_int_equal(test.ui->control_count, 0U);
    sulfur_pane_destroy(item);
    cleanup(&test);
}

struct input_record {
    unsigned presses, releases, commits, focus_losses;
    double x;
};

static sulfur_status record_pane_input(sulfur_pane *pane, const sulfur_input_event *event,
    sulfur_layout_rect viewport, sulfur_pane_input_result *result, void *user)
{
    (void)pane;
    (void)viewport;
    struct input_record *record = user;
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        ++record->presses;
        record->x = event->x;
        result->capture = true;
    } else if (event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
        ++record->releases;
    } else if (event->kind == SULFUR_INPUT_TEXT_COMMITTED) {
        ++record->commits;
    } else if (event->kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) {
        ++record->focus_losses;
    }
    result->consumed = true;
    return SULFUR_STATUS_SUCCESS;
}

static void pane_input_follows_stacking_and_capture(void **state)
{
    (void)state;
    sulfur_pane *root = pane(), *first = pane(), *second = pane();
    const sulfur_layout_item item = {.absolute = true, .width = {SULFUR_LAYOUT_SIZE_FIXED, 30},
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 30}, .x = 10, .y = 10};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 100, 100}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_stacking_order(first, 2), SULFUR_STATUS_SUCCESS);
    struct input_record lower = {0}, upper = {0};
    assert_int_equal(sulfur_pane_set_input_handler(first, record_pane_input, &upper), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_input_handler(second, record_pane_input, &lower), SULFUR_STATUS_SUCCESS);
    sulfur_input_event event = {.kind = SULFUR_INPUT_POINTER_MOVED, .x = 15, .y = 15, .device_id = 1};
    bool consumed;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_BUTTON_PRESSED;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    assert_true(consumed);
    assert_int_equal(upper.presses, 1);
    assert_true(upper.x == 5);
    event.kind = SULFUR_INPUT_POINTER_MOVED;
    event.x = 80;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(upper.releases, 1);
    event.kind = SULFUR_INPUT_TEXT_COMMITTED;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(upper.commits, 1);
    assert_int_equal(sulfur_pane_set_visible(first, false), SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_POINTER_MOVED;
    event.x = 15;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(upper.focus_losses, 1);
    event.kind = SULFUR_INPUT_BUTTON_PRESSED;
    assert_int_equal(sulfur_pane_route_input(root, &event, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(lower.presses, 1);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
}

static void collapsible_layout_state_and_accordion(void **state)
{
    (void)state;
    fixture test = {0};
    prepare(&test);
    sulfur_pane *root = pane();
    sulfur_pane *hosts[2] = {pane(), pane()};
    sulfur_pane *headers[2] = {pane(), pane()};
    sulfur_pane *bodies[2] = {pane(), pane()};
    sulfur_ui_collapsible *areas[2] = {0};
    sulfur_ui_checkbox *checkbox = NULL;
    assert_int_equal(sulfur_ui_checkbox_create(test.ui, &checkbox), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *child = sulfur_ui_checkbox_control(checkbox);
    assert_int_equal(sulfur_ui_checkbox_set_value(checkbox, SULFUR_UI_CHECKBOX_CHECKED, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_control(bodies[0], child, 0U, &(sulfur_layout_item){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){.gap = 5.0}), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0U; i < 2U; ++i) {
        assert_int_equal(sulfur_pane_set_layout(hosts[i], &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN}),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_insert_pane(root, hosts[i], i, &(sulfur_layout_item){0}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_insert_pane(hosts[i], headers[i], 0U, &(sulfur_layout_item){0}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_insert_pane(hosts[i], bodies[i], 1U, &(sulfur_layout_item){
            .height = {SULFUR_LAYOUT_SIZE_FIXED, 80}, .reserve_hidden = true,
        }), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_collapsible_create(test.ui, hosts[i], headers[i], bodies[i],
            &(sulfur_ui_collapsible_configuration){.label = "Section", .expanded = true}, &areas[i]), SULFUR_STATUS_SUCCESS);
    }
    sulfur_ui_accordion *accordion = NULL;
    assert_int_equal(sulfur_ui_accordion_create(test.ui, root, false, SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE, &accordion),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_accordion_add(accordion, areas[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_accordion_add(accordion, areas[1]), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_collapsible_is_expanded(areas[0]));
    assert_false(sulfur_ui_collapsible_is_expanded(areas[1]));
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 500, 320}), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(bodies[0], false).height, 80, 0.01);
    double before = bounds(hosts[1], false).y;
    sulfur_ui_control *disclosure = sulfur_ui_collapsible_control(areas[1]);
    sulfur_ui_rect trigger;
    assert_int_equal(sulfur_ui_control_get_bounds(disclosure, &trigger), SULFUR_STATUS_SUCCESS);
    send(&test, SULFUR_INPUT_POINTER_MOVED, 0U, trigger.x + 7, trigger.y + 7);
    send(&test, SULFUR_INPUT_BUTTON_PRESSED, BTN_LEFT, trigger.x + 7, trigger.y + 7);
    send(&test, SULFUR_INPUT_BUTTON_RELEASED, BTN_LEFT, trigger.x + 7, trigger.y + 7);
    flush(&test);
    assert_false(sulfur_ui_collapsible_is_expanded(areas[0]));
    assert_true(sulfur_ui_collapsible_is_expanded(areas[1]));
    assert_true(bounds(hosts[1], false).y < before);
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(child, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.visible);
    assert_int_equal(sulfur_ui_control_get_accessibility(disclosure, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.visible);
    assert_int_equal(info.role, SULFUR_UI_ROLE_DISCLOSURE);
    assert_true(test.counts[SULFUR_UI_PANE_COLLAPSED] >= 1U);
    assert_true(test.counts[SULFUR_UI_PANE_EXPANDED] >= 1U);
    assert_int_equal(sulfur_ui_collapsible_set_expanded(areas[0], true), SULFUR_STATUS_SUCCESS);
    sulfur_ui_checkbox_value value;
    assert_int_equal(sulfur_ui_checkbox_get_value(checkbox, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value, SULFUR_UI_CHECKBOX_CHECKED);
    cleanup(&test);
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_pane_destroy(bodies[i]);
        sulfur_pane_destroy(headers[i]);
        sulfur_pane_destroy(hosts[i]);
    }
    sulfur_pane_destroy(root);
}

static void collapsible_horizontal_animation_and_reversal(void **state)
{
    (void)state;
    fixture test = {.now = UINT64_C(1000000000)};
    prepare(&test);
    sulfur_pane *root = pane(), *header = pane(), *body = pane();
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, header, 0U, &(sulfur_layout_item){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, body, 1U, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 110.0}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 45.0},
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_collapsible *area = NULL;
    assert_int_equal(sulfur_ui_collapsible_create(test.ui, root, header, body, &(sulfur_ui_collapsible_configuration){
        .label = "Side panel", .horizontal = true, .transition_ns = UINT64_C(64000000),
    }, &area), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 400, 160}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collapsible_set_expanded(area, true), SULFUR_STATUS_SUCCESS);
    test.now += UINT64_C(32000000);
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(test.loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(body, false).width, 55.0, 0.01);
    assert_int_equal(sulfur_ui_collapsible_set_expanded(area, false), SULFUR_STATUS_SUCCESS);
    test.now += UINT64_C(32000000);
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(test.loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(body, false).width, 27.5, 0.01);
    assert_int_equal(sulfur_ui_set_animations_enabled(test.ui, false), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_pane_layout_visible(body));
    assert_int_equal(sulfur_ui_collapsible_set_expanded(area, true), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds(body, false).width, 110.0, 0.01);
    cleanup(&test);
    sulfur_pane_destroy(body);
    sulfur_pane_destroy(header);
    sulfur_pane_destroy(root);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(tabs_select_layout_and_ownership),
        cmocka_unit_test(tabs_fill_after_resize_and_reorder),
        cmocka_unit_test(tabs_inside_modal),
        cmocka_unit_test(splitter_constraints_preview_and_removal),
        cmocka_unit_test(splitter_touch_keyboard_and_reorder),
        cmocka_unit_test(scrollbar_geometry_drag_and_events),
        cmocka_unit_test(pane_input_follows_stacking_and_capture),
        cmocka_unit_test(collapsible_layout_state_and_accordion),
        cmocka_unit_test(collapsible_horizontal_animation_and_reversal),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
