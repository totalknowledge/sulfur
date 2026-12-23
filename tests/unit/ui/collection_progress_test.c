#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <linux/input-event-codes.h>
#include <sulfur/ui.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_ui_context *ui;
    uint64_t now;
    unsigned requests;
    unsigned selections;
    unsigned progress_events;
    unsigned table_requests, edit_attempts;
} fixture;

static uint64_t clock_now(void *user)
{
    return ((fixture *)user)->now;
}

static sulfur_event_flow collection_event(const void *payload, void *user)
{
    const sulfur_ui_collection_event *event = payload;
    fixture *test = user;
    test->requests += event->kind == SULFUR_UI_COLLECTION_REQUEST_CHILDREN;
    test->selections += event->kind == SULFUR_UI_COLLECTION_SELECTION_CHANGED;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow progress_event(const void *payload, void *user)
{
    const sulfur_ui_progress_event *event = payload;
    assert_true(event->control_id != 0 && event->value >= event->minimum && event->value <= event->maximum);
    ++((fixture *)user)->progress_events;
    return SULFUR_EVENT_CONTINUE;
}

static void setup(fixture *test)
{
    assert_int_equal(sulfur_event_context_create(NULL, &test->events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(test->events,
        &(sulfur_event_loop_configuration){.clock = clock_now, .clock_user = test}, &test->loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){.events = test->events, .loop = test->loop,
        .context_id = 41, .width = 240, .height = 160}, &test->ui), SULFUR_STATUS_SUCCESS);
    sulfur_event_subscription token;
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_collection_event_type, 0, collection_event, test, &token),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(test->events, &sulfur_ui_progress_event_type, 0, progress_event, test, &token),
        SULFUR_STATUS_SUCCESS);
}

static void release(fixture *test)
{
    sulfur_ui_context_destroy(test->ui);
    sulfur_event_loop_destroy(test->loop);
    sulfur_event_context_destroy(test->events);
}

static void key(fixture *test, uint32_t code, uint32_t mods)
{
    bool handled;
    assert_int_equal(sulfur_ui_handle_input(test->ui, &(sulfur_input_event){.kind = SULFUR_INPUT_KEY_PRESSED,
        .control_index = code, .modifiers = mods}, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
}

static bool skip_second(const sulfur_ui_collection_item *item, void *user)
{
    (void)user;
    return item->id != 2;
}

static void tree_and_selection(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test);
    sulfur_ui_collection *tree = NULL;
    sulfur_pane *custom = NULL;
    assert_int_equal(sulfur_pane_create_detached(&custom), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_create(test.ui, &(sulfur_ui_collection_configuration){
        .tree = true, .allow_empty = true, .multiple = true,
    }, &tree), SULFUR_STATUS_SUCCESS);
    sulfur_ui_collection_item data[] = {
        {.id = 1, .text = "Root"}, {.id = 2, .parent_id = 1, .text = "Child"},
        {.id = 3, .parent_id = 1, .text = "Still selected", .content = custom},
        {.id = 4, .text = "Lazy", .flags = SULFUR_UI_ITEM_LAZY},
    };
    for (size_t i = 0; i < sizeof data / sizeof data[0]; ++i) {
        assert_int_equal(sulfur_ui_collection_insert(tree, &data[i]), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_ui_collection_visible_count(tree), 2);
    assert_int_equal(sulfur_ui_collection_expand(tree, 1, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_visible_count(tree), 4);
    sulfur_ui_control *control = sulfur_ui_collection_control(tree);
    assert_int_equal(sulfur_ui_focus_control(test.ui, control, true), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_HOME, 0);
    assert_int_equal(sulfur_ui_collection_select(tree, 1, true), SULFUR_STATUS_SUCCESS);
    key(&test, KEY_DOWN, SULFUR_INPUT_MOD_SHIFT);
    key(&test, KEY_DOWN, SULFUR_INPUT_MOD_SHIFT);
    assert_true(sulfur_ui_collection_is_selected(tree, 1));
    assert_true(sulfur_ui_collection_is_selected(tree, 2));
    assert_true(sulfur_ui_collection_is_selected(tree, 3));
    assert_int_equal(sulfur_ui_collection_set_view(tree, skip_second, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_visible_count(tree), 3);
    assert_true(sulfur_ui_collection_is_selected(tree, 2));
    assert_int_equal(sulfur_ui_collection_move(tree, 1, 3, 0), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_collection_move(tree, 3, 4, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand(tree, 4, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand(tree, 4, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand(tree, 4, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_remove(tree, 3), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_pane_get_parent(custom));
    assert_false(sulfur_ui_collection_is_selected(tree, 3));
    assert_int_equal(sulfur_ui_collection_insert(tree, &(sulfur_ui_collection_item){
        .id = 5, .parent_id = 4, .text = "Nested",
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_collection_accessibility info;
    assert_int_equal(sulfur_ui_collection_get_accessibility(tree, 5, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_TREE_ITEM);
    assert_int_equal(info.level, 1);
    assert_int_equal(info.parent_id, 4);
    assert_int_equal(sulfur_ui_collection_update(tree, &(sulfur_ui_collection_item){
        .id = 2, .parent_id = 1, .text = "Child", .flags = SULFUR_UI_ITEM_CHECKBOX | SULFUR_UI_ITEM_CHECKED,
    }), SULFUR_STATUS_SUCCESS);
    uint64_t ids[8];
    size_t count = 0;
    assert_int_equal(sulfur_ui_collection_get_order(tree, SULFUR_UI_COLLECTION_ORDER_MODEL, NULL, 0, &count),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 4);
    assert_int_equal(sulfur_ui_collection_get_order(tree, SULFUR_UI_COLLECTION_ORDER_MODEL, ids, 2, &count),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_ui_collection_get_order(tree, SULFUR_UI_COLLECTION_ORDER_MODEL, ids, 8, &count),
        SULFUR_STATUS_SUCCESS);
    const uint64_t model_order[] = {1, 2, 4, 5};
    assert_memory_equal(ids, model_order, sizeof model_order);
    assert_int_equal(sulfur_ui_collection_get_order(tree, SULFUR_UI_COLLECTION_ORDER_PRESENTATION, ids, 8, &count),
        SULFUR_STATUS_SUCCESS);
    const uint64_t presented[] = {1, 4, 5};
    assert_int_equal(count, 3);
    assert_memory_equal(ids, presented, sizeof presented);
    assert_int_equal(sulfur_ui_collection_get_children(tree, 0, ids, 8, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 2);
    assert_int_equal(ids[0], 1);
    assert_int_equal(ids[1], 4);
    assert_int_equal(sulfur_ui_collection_get_children(tree, 4, ids, 8, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1);
    assert_int_equal(ids[0], 5);
    assert_int_equal(sulfur_ui_collection_move(tree, 4, 0, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_get_order(tree, SULFUR_UI_COLLECTION_ORDER_MODEL, ids, 8, &count),
        SULFUR_STATUS_SUCCESS);
    const uint64_t moved[] = {4, 5, 1, 2};
    assert_memory_equal(ids, moved, sizeof moved);
    sulfur_ui_collection_item current;
    assert_int_equal(sulfur_ui_collection_get_item(tree, 2, &current), SULFUR_STATUS_SUCCESS);
    assert_true((current.flags & SULFUR_UI_ITEM_CHECKED) != 0U);
    assert_int_equal(current.parent_id, 1);
    assert_int_equal(sulfur_ui_collection_get_item(tree, 99, &current), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_event_dispatch(test.events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.requests, 0);
    assert_int_equal(sulfur_ui_collection_insert(tree, &(sulfur_ui_collection_item){
        .id = 6, .flags = SULFUR_UI_ITEM_LAZY,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand_all(tree, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand_all(tree, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_expand_all(tree, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(test.events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.requests, 1);
    sulfur_pane_destroy(custom);
    sulfur_ui_collection_destroy(tree);
    release(&test);
}

static void progress_lifecycle(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test);
    sulfur_ui_progress *progress = NULL;
    assert_int_equal(sulfur_ui_progress_create(test.ui, &progress), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_progress_control(progress);
    sulfur_ui_progress_configuration config = {.minimum = 10, .maximum = 90, .value = 50, .transition_ns = 50000000};
    assert_int_equal(sulfur_ui_progress_configure(progress, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_progress_set_value(progress, 91), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_control_get_accessibility(control, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.role, SULFUR_UI_ROLE_PROGRESS);
    assert_true(info.has_numeric_value);
    assert_false(info.can_activate);
    assert_float_equal(info.current_value, 50, 0.001);
    config.mode = SULFUR_UI_PROGRESS_SPINNER;
    config.running = true;
    config.period_ns = 100000000;
    assert_int_equal(sulfur_ui_progress_configure(progress, &config), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_progress_is_indeterminate(progress));
    assert_int_equal(sulfur_ui_control_get_accessibility(control, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.has_numeric_value);
    assert_int_equal(sulfur_ui_control_set_visible(control, false), SULFUR_STATUS_SUCCESS);
    test.now += 200000000;
    assert_int_equal(sulfur_event_loop_poll(test.loop), SULFUR_STATUS_SUCCESS);
    config.running = false;
    config.state = SULFUR_UI_PROGRESS_PAUSED;
    assert_int_equal(sulfur_ui_progress_configure(progress, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_progress_configure(progress, &config), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(test.events, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.progress_events, 3);
    sulfur_ui_progress_destroy(progress);
    release(&test);
}

static sulfur_status create_table_track(size_t index, sulfur_ui_table_track *track, void *user)
{
    (void)user;
    *track = (sulfur_ui_table_track){.id = index + 1U, .definition = {
        .size = {SULFUR_LAYOUT_SIZE_FIXED, 21.0 + (double)(index % 7U)},
        .frozen = index == 0U ? SULFUR_UI_TABLE_FROZEN_LEADING : SULFUR_UI_TABLE_SCROLLING,
    }};
    return SULFUR_STATUS_SUCCESS;
}

typedef struct virtualization {
    size_t queried, released;
} virtualization;

static sulfur_status model_cell(uint64_t row, uint64_t column, sulfur_ui_table_content *content,
    sulfur_ui_table_style *style, void *user)
{
    assert_true(row != 0U && column != 0U);
    (void)style;
    virtualization *stats = user;
    ++stats->queried;
    content->text = "Virtual cell";
    return SULFUR_STATUS_SUCCESS;
}

static void release_cell(uint64_t row, uint64_t column, const sulfur_ui_table_content *content, void *user)
{
    assert_true(row != 0U && column != 0U);
    assert_string_equal(content->text, "Virtual cell");
    virtualization *stats = user;
    ++stats->released;
}

static int descending_ids(const sulfur_ui_table_track *a, const sulfur_ui_table_track *b, uint64_t column, void *user)
{
    (void)column;
    (void)user;
    return (a->id < b->id) - (a->id > b->id);
}

static sulfur_event_flow table_changed(const void *payload, void *user)
{
    const sulfur_ui_table_event *event = payload;
    fixture *test = user;
    if (event->kind == SULFUR_UI_TABLE_REQUEST_CHILDREN) {
        assert_int_equal(event->axis, SULFUR_UI_TABLE_COLUMNS);
        assert_int_equal(event->column_id, 1U);
        ++test->table_requests;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status edit_table(uint64_t row, uint64_t column, sulfur_ui_table_event_kind action, void *user)
{
    fixture *test = user;
    assert_int_equal(row, 2U);
    assert_int_equal(column, 1U);
    return action == SULFUR_UI_TABLE_EDIT_COMMITTED && test->edit_attempts++ == 0U
        ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static void table_spans_hierarchy_selection_and_editing(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test);
    sulfur_ui_table *table = NULL;
    assert_int_equal(sulfur_ui_table_create(test.ui, &(sulfur_ui_table_configuration){
        .multiple = true, .row_header_width = 40, .column_header_height = 20,
        .edit = edit_table, .edit_user = &test,
    }, &table), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_table_control(table),
        (sulfur_ui_rect){0, 0, 240, 160}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_table_track_definition def = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 42},
        .minimum = 25, .maximum = 50, .flags = SULFUR_UI_TABLE_TRACK_RESIZABLE | SULFUR_UI_TABLE_TRACK_EXPANDED};
    for (uint64_t id = 1U; id <= 3U; ++id) {
        for (sulfur_ui_table_axis axis = SULFUR_UI_TABLE_ROWS; axis <= SULFUR_UI_TABLE_COLUMNS; ++axis) {
            assert_int_equal(sulfur_ui_table_insert_track(table, axis, &(sulfur_ui_table_track){
                .id = id, .parent_id = id == 2U ? 1U : 0U, .definition = def,
            }, 0U), SULFUR_STATUS_SUCCESS);
        }
    }
    const uint64_t columns[] = {1U, 2U};
    assert_int_equal(sulfur_ui_table_set_cell(table, &(sulfur_ui_table_cell){.row_id = 2U, .column_id = 1U,
        .columns = columns, .column_count = 2U, .content.text = "Shared content"}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_text(table, 2U, 2U, "Overlap"), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_ui_accessibility info;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 2U, 2U, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.visible);
    assert_string_equal(info.name, "Shared content");
    assert_float_equal(info.bounds.width, 84.0, 0.01);
    assert_int_equal(sulfur_ui_table_set_track_expanded(table, SULFUR_UI_TABLE_ROWS, 1U, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 2U, 2U, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.visible);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 1U, 0U, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.visible);
    assert_string_equal(info.description, "Collapsed");
    assert_int_equal(sulfur_ui_table_set_track_expanded(table, SULFUR_UI_TABLE_ROWS, 1U, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_track_visible(table, SULFUR_UI_TABLE_COLUMNS, 1U, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 2U, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.visible);
    assert_int_equal(sulfur_ui_table_set_track_visible(table, SULFUR_UI_TABLE_COLUMNS, 1U, true), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_table_select_range(table, 1U, 1U, 3U, 3U), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_table_is_selected(table, 2U, 2U));
    assert_int_equal(sulfur_ui_table_select(table, 2U, 2U, false), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_ui_table_is_selected(table, 2U, 2U));
    assert_true(sulfur_ui_table_is_selected(table, 2U, 1U));
    assert_int_equal(sulfur_ui_table_set_sort(table, SULFUR_UI_TABLE_ROWS,
        &(sulfur_ui_table_sort_key){.column_id = 1U}, 1U, descending_ids, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_ui_table_is_selected(table, 2U, 1U));
    assert_int_equal(sulfur_ui_table_move_track(table, SULFUR_UI_TABLE_COLUMNS, 2U, 0U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 2U, 2U, &info), SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.name, "Shared content");
    assert_int_equal(sulfur_ui_table_resize_track(table, SULFUR_UI_TABLE_COLUMNS, 3U, 100), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 3U, 3U, &info), SULFUR_STATUS_SUCCESS);
    assert_float_equal(info.bounds.width, 50.0, 0.01);
    assert_int_equal(sulfur_ui_table_reset_track_size(table, SULFUR_UI_TABLE_COLUMNS, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 3U, 3U, &info), SULFUR_STATUS_SUCCESS);
    assert_float_equal(info.bounds.width, 42.0, 0.01);
    assert_int_equal(sulfur_ui_table_edit(table, 2U, 1U, SULFUR_UI_TABLE_EDIT_STARTED), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_edit(table, 2U, 2U, SULFUR_UI_TABLE_EDIT_COMMITTED), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_table_edit(table, 2U, 1U, SULFUR_UI_TABLE_EDIT_COMMITTED), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_table_edit(table, 2U, 1U, SULFUR_UI_TABLE_EDIT_COMMITTED), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.edit_attempts, 2U);
    release(&test);
}

static void table_lazy_summary_heading(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test);
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(test.events, &sulfur_ui_table_event_type, 0, table_changed, &test, &subscription),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_table *table = NULL;
    assert_int_equal(sulfur_ui_table_create(test.ui, &(sulfur_ui_table_configuration){.column_header_height = 22.0}, &table),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_table_control(table), (sulfur_ui_rect){0, 0, 240, 160}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_insert_track(table, SULFUR_UI_TABLE_ROWS, &(sulfur_ui_table_track){
        .id = 1U, .definition.size = {SULFUR_LAYOUT_SIZE_FIXED, 25.0},
    }, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_insert_track(table, SULFUR_UI_TABLE_COLUMNS, &(sulfur_ui_table_track){
        .id = 1U, .definition = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 70.0}, .header.text = "Year",
            .flags = SULFUR_UI_TABLE_TRACK_LAZY | SULFUR_UI_TABLE_TRACK_SUMMARY_ONLY | SULFUR_UI_TABLE_TRACK_EXPANDED},
    }, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility group, child;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 1U, &group), SULFUR_STATUS_SUCCESS);
    assert_true(group.visible);
    assert_int_equal(sulfur_event_dispatch(test.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.table_requests, 1U);
    for (uint64_t id = 2U; id <= 3U; ++id) {
        assert_int_equal(sulfur_ui_table_insert_track(table, SULFUR_UI_TABLE_COLUMNS, &(sulfur_ui_table_track){
            .id = id, .parent_id = 1U, .definition = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 55.0}, .header.text = "Quarter"},
        }, 0U), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 1U, &group), SULFUR_STATUS_SUCCESS);
    assert_float_equal(group.bounds.width, 110.0, 0.01);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 2U, &child), SULFUR_STATUS_SUCCESS);
    assert_int_equal(child.group_id, 1U);
    assert_true(child.visible && child.bounds.y > group.bounds.y);
    assert_int_equal(sulfur_ui_table_set_track_expanded(table, SULFUR_UI_TABLE_COLUMNS, 1U, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 1U, &group), SULFUR_STATUS_SUCCESS);
    assert_float_equal(group.bounds.width, 70.0, 0.01);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 0U, 2U, &child), SULFUR_STATUS_SUCCESS);
    assert_false(child.visible);
    assert_int_equal(sulfur_event_dispatch(test.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.table_requests, 1U);
    release(&test);
}

static void virtual_table_bounded_materialization(void **state)
{
    (void)state;
    fixture test = {0};
    setup(&test);
    virtualization stats = {0};
    sulfur_ui_table *table = NULL;
    assert_int_equal(sulfur_ui_table_create(test.ui, NULL, &table), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_table_control(table), (sulfur_ui_rect){0, 0, 240, 160}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_track_model(table, SULFUR_UI_TABLE_ROWS, 150000U, create_table_track, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_track_model(table, SULFUR_UI_TABLE_COLUMNS, 300U, create_table_track, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_cell_model(table, model_cell, release_cell, &stats), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility top;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 1U, 1U, &top), SULFUR_STATUS_SUCCESS);
    assert_string_equal(top.name, "Virtual cell");
    assert_true(stats.queried > 10U && stats.queried < 150U);
    size_t first_view = stats.queried;
    assert_int_equal(sulfur_ui_table_set_scroll(table, 3000.0, 2000000.0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility after;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 1U, 1U, &after), SULFUR_STATUS_SUCCESS);
    assert_float_equal(top.bounds.x, after.bounds.x, 0.01);
    assert_float_equal(top.bounds.y, after.bounds.y, 0.01);
    assert_true(stats.queried > first_view && stats.queried < first_view + 150U);
    assert_true(stats.released > 10U);
    first_view = stats.queried;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 1U, 1U, &after), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.queried, first_view);
    release(&test);
    assert_int_equal(stats.released, stats.queried);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(tree_and_selection), cmocka_unit_test(progress_lifecycle),
        cmocka_unit_test(table_spans_hierarchy_selection_and_editing),
        cmocka_unit_test(table_lazy_summary_heading),
        cmocka_unit_test(virtual_table_bounded_materialization)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
