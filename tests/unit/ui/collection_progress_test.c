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
        &(sulfur_event_loop_config){.clock = clock_now, .clock_user = test}, &test->loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_config){.events = test->events, .loop = test->loop,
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
    assert_int_equal(sulfur_ui_collection_create(test.ui, &(sulfur_ui_collection_config){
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
    sulfur_ui_progress_config config = {.minimum = 10, .maximum = 90, .value = 50, .transition_ns = 50000000};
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

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(tree_and_selection), cmocka_unit_test(progress_lifecycle)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
