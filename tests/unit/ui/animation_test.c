#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>
#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

typedef struct fixture {
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_control *label;
    sulfur_pane *pane;
    sulfur_pane *child;
    sulfur_ui_control *child_label;
} fixture;

static int setup(void **state)
{
    fixture *test = calloc(1U, sizeof(*test));
    if (test == NULL) {
        return -1;
    }
    if (sulfur_event_context_create(NULL, &test->events) != SULFUR_STATUS_SUCCESS) {
        free(test);
        return -1;
    }
    sulfur_ui_configuration config = {
        .events = test->events, .context_id = 7U, .width = 400.0, .height = 300.0,
    };
    if (sulfur_ui_context_create(&config, &test->ui) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_label_create(test->ui, &test->label) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_control_set_bounds(test->label, (sulfur_ui_rect){20.0, 20.0, 80.0, 30.0}) !=
            SULFUR_STATUS_SUCCESS ||
        sulfur_ui_control_set_hit_testable(test->label, true) != SULFUR_STATUS_SUCCESS ||
        sulfur_pane_create_detached(&test->pane) != SULFUR_STATUS_SUCCESS ||
        sulfur_pane_create_detached(&test->child) != SULFUR_STATUS_SUCCESS ||
        sulfur_ui_label_create(test->ui, &test->child_label) != SULFUR_STATUS_SUCCESS) {
        return -1;
    }
    sulfur_pane_insert_pane(test->pane, test->child, 0, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 120.0}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 80.0}});
    sulfur_pane_insert_control(test->child, test->child_label, 0, &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FILL, 1.0}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1.0}});
    sulfur_ui_control_set_hit_testable(test->child_label, false);
    sulfur_pane_arrange(test->pane, (sulfur_layout_rect){0.0, 0.0, 200.0, 120.0});
    sulfur_pane_resolve_layout(test->pane);
    *state = test;
    return 0;
}

static int teardown(void **state)
{
    fixture *test = *state;
    sulfur_ui_context_destroy(test->ui);
    if (test->child != NULL) {
        sulfur_pane_destroy(test->child);
    }
    sulfur_pane_destroy(test->pane);
    sulfur_event_context_destroy(test->events);
    free(test);
    return 0;
}

static sulfur_ui_animation_description offset_desc(double from, double to, uint64_t duration_ns)
{
    return (sulfur_ui_animation_description){
        .property = SULFUR_UI_ANIMATION_OFFSET_X,
        .blend = SULFUR_UI_ANIMATION_BLEND_REPLACE,
        .playback = SULFUR_UI_ANIMATION_ONCE,
        .ease = SULFUR_UI_ANIMATION_LINEAR,
        .from = from, .to = to, .duration_ns = duration_ns, .speed = 1.0,
    };
}

static void test_once_and_reset(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_track *track = NULL;
    sulfur_ui_animation_description desc = offset_desc(0.0, 40.0, 100000000U);
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(track), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 50000000U), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_pose pose;
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 20.0) < 1e-6);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 50000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 40.0) < 1e-6);

    desc.playback = SULFUR_UI_ANIMATION_ONCE_RESET;
    sulfur_ui_animation_track *reset = NULL;
    assert_int_equal(sulfur_ui_animation_track_reset(track), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &reset),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(reset), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 100000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x) < 1e-6);
}

static void test_loop_ping_pong_delay_repeat(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_track *track = NULL;
    sulfur_ui_animation_description desc = offset_desc(0.0, 10.0, 100000000U);
    desc.playback = SULFUR_UI_ANIMATION_LOOP;
    desc.repeat_count = 2U;
    desc.delay_ns = 20000000U;
    desc.loop_delay_ns = 10000000U;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(track), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 20000000U), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_pose pose;
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x) < 1e-6);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 210000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 10.0) < 1e-6);

    desc.playback = SULFUR_UI_ANIMATION_PING_PONG;
    desc.delay_ns = 0U;
    desc.loop_delay_ns = 0U;
    desc.repeat_count = 2U;
    sulfur_ui_animation_track *pong = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &pong),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_reset(track), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(pong), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 150000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 5.0) < 1e-5);
}

static void test_zero_duration_seek_pause(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_track *track = NULL;
    sulfur_ui_animation_description desc = offset_desc(0.0, 25.0, 0U);
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(track), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_pose pose;
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 25.0) < 1e-6);

    desc.duration_ns = 100000000U;
    sulfur_ui_animation_track *seek = NULL;
    assert_int_equal(sulfur_ui_animation_track_reset(track), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &seek),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(seek), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_pause(seek), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(seek, 0.4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 10.0) < 1e-6);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 50000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 10.0) < 1e-6);
    assert_int_equal(sulfur_ui_animation_track_stop(seek), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(seek, 0.8), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 20.0) < 1e-6);
}

static void test_keyframes_bezier_spring(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_keyframe keys[] = {
        {.time = 0.0, .value = 0.0, .ease = SULFUR_UI_ANIMATION_LINEAR},
        {.time = 0.5, .value = 10.0, .ease = SULFUR_UI_ANIMATION_QUAD_IN},
        {.time = 1.0, .value = 30.0, .ease = SULFUR_UI_ANIMATION_LINEAR},
    };
    sulfur_ui_animation_description desc = offset_desc(0.0, 30.0, 100000000U);
    desc.keyframes = keys;
    desc.keyframe_count = 3U;
    sulfur_ui_animation_track *track = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(track, 0.5), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_pose pose;
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 10.0) < 1e-6);
    assert_int_equal(sulfur_ui_animation_track_seek(track, 0.75), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 15.0) < 1e-5);

    double bezier = sulfur_ui_animation_ease_value(SULFUR_UI_ANIMATION_CUBIC_BEZIER, 0.25,
        0.42, 0.0, 0.58, 1.0, 0.0, 0.0, 0.0, 1.0);
    assert_true(fabs(bezier - 0.1291619) < 0.02);
    double linear = sulfur_ui_animation_ease_value(SULFUR_UI_ANIMATION_CUBIC_BEZIER, 0.5,
        0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0);
    assert_true(fabs(linear - 0.5) < 1e-4);

    assert_int_equal(sulfur_ui_animation_track_reset(track), SULFUR_STATUS_SUCCESS);
    desc.keyframes = NULL;
    desc.keyframe_count = 0U;
    desc.ease = SULFUR_UI_ANIMATION_SPRING;
    desc.spring_stiffness = 180.0;
    desc.spring_damping = 12.0;
    desc.spring_mass = 1.0;
    desc.duration_ns = 400000000U;
    sulfur_ui_animation_track *spring = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &spring),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(spring), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 250000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(isfinite(pose.offset_x));
    double mid = pose.offset_x;
    assert_int_equal(sulfur_ui_animation_track_reset(spring), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(spring), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 250000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - mid) < 1e-9);
    assert_int_equal(sulfur_ui_animation_track_reset(spring), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(spring), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 5000000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(isfinite(pose.offset_x));
    assert_true(fabs(pose.offset_x - 30.0) < 1e-4);
}

static void test_blend_group_destroy_layout(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_description add = offset_desc(0.0, 8.0, 100000000U);
    add.blend = SULFUR_UI_ANIMATION_BLEND_ADD;
    sulfur_ui_animation_description mul = offset_desc(1.0, 1.0, 100000000U);
    mul.blend = SULFUR_UI_ANIMATION_BLEND_MULTIPLY;
    sulfur_ui_animation_track *a = NULL, *b = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &add, &a),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &mul, &b),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(a, 1.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(b, 1.0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_pose pose;
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 8.0) < 1e-6);

    sulfur_ui_animation_group *group = NULL;
    assert_int_equal(sulfur_ui_animation_group_create(test->ui, &group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_group_add(group, a, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_group_seek(group, 0.5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - 4.0) < 1e-6);
    assert_int_equal(sulfur_ui_animation_group_pause(group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_group_play(group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_advance(test->ui, 50000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_get_animation_pose(test->label, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(pose.offset_x > 0.0);

    sulfur_ui_animation_description pane_move = offset_desc(0.0, 16.0, 1000000000U);
    sulfur_ui_animation_track *pane_track = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_pane(test->ui, test->pane, &pane_move, &pane_track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(pane_track), SULFUR_STATUS_SUCCESS);
    test->pane->layout_dirty = false;
    test->child->layout_dirty = false;
    for (int i = 0; i < 200; ++i) {
        assert_int_equal(sulfur_ui_animation_advance(test->ui, 4000000U), SULFUR_STATUS_SUCCESS);
        assert_false(test->pane->layout_dirty);
        assert_false(test->child->layout_dirty);
    }

    assert_int_equal(sulfur_ui_control_get_accumulated_animation_pose(test->child_label, &pose),
        SULFUR_STATUS_SUCCESS);
    assert_true(pose.offset_x > 0.0);
    sulfur_ui_animation_pose pane_pose;
    assert_int_equal(sulfur_ui_pane_get_animation_pose(test->pane, &pane_pose), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.offset_x - pane_pose.offset_x) < 1e-6);

    sulfur_ui_animation_track *doomed = NULL;
    sulfur_ui_animation_description doomed_desc = offset_desc(0.0, 5.0, 100000000U);
    doomed_desc.auto_remove = true;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->child_label, &doomed_desc,
        &doomed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(doomed), SULFUR_STATUS_SUCCESS);
    sulfur_ui_label_destroy(test->child_label);
    test->child_label = NULL;
    assert_false(sulfur_ui_animation_track_is_live(doomed));
    assert_int_equal(sulfur_ui_animation_track_play(doomed), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_ui_animation_track *pane_doomed = NULL;
    sulfur_pane *tmp = NULL;
    assert_int_equal(sulfur_pane_create_detached(&tmp), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_create_pane(test->ui, tmp, &pane_move, &pane_doomed),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_play(pane_doomed), SULFUR_STATUS_SUCCESS);
    sulfur_pane_destroy(tmp);
    assert_false(sulfur_ui_animation_track_is_live(pane_doomed));
    assert_true(sulfur_ui_animation_track_is_live(pane_track));
}

static void test_hit_inverse(void **state)
{
    fixture *test = *state;
    sulfur_ui_animation_description desc = offset_desc(0.0, 50.0, 100000000U);
    sulfur_ui_animation_track *track = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &desc, &track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(track, 1.0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *hit = NULL;
    assert_int_equal(sulfur_ui_hit_test(test->ui, 30.0, 30.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, NULL);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 80.0, 30.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, test->label);

    sulfur_ui_animation_description rotate = {
        .property = SULFUR_UI_ANIMATION_ROTATION, .blend = SULFUR_UI_ANIMATION_BLEND_REPLACE,
        .playback = SULFUR_UI_ANIMATION_ONCE, .ease = SULFUR_UI_ANIMATION_LINEAR,
        .from = 0.0, .to = 1.5707963267948966, .duration_ns = 100000000U, .speed = 1.0,
    };
    assert_int_equal(sulfur_ui_animation_track_reset(track), SULFUR_STATUS_SUCCESS);
    sulfur_ui_animation_track *spin = NULL;
    assert_int_equal(sulfur_ui_animation_track_create_control(test->ui, test->label, &rotate, &spin),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(spin, 1.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 60.0, 35.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, test->label);
    assert_int_equal(sulfur_ui_hit_test(test->ui, 25.0, 35.0, &hit), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, NULL);

    sulfur_ui_animation_description pane_move = offset_desc(0.0, 40.0, 100000000U);
    sulfur_ui_animation_track *pane_track = NULL;
    assert_int_equal(sulfur_ui_animation_track_reset(spin), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_hit_testable(test->child_label, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_hit_testable(test->label, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_create_pane(test->ui, test->child, &pane_move, &pane_track),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_animation_track_seek(pane_track, 1.0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect bounds = {0};
    assert_int_equal(sulfur_ui_control_get_bounds(test->child_label, &bounds), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_hit_test(test->ui, bounds.x + 4.0, bounds.y + 4.0, &hit),
        SULFUR_STATUS_SUCCESS);
    assert_ptr_not_equal(hit, test->child_label);
    assert_int_equal(sulfur_ui_hit_test(test->ui, bounds.x + 44.0, bounds.y + 4.0, &hit),
        SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(hit, test->child_label);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_once_and_reset, setup, teardown),
        cmocka_unit_test_setup_teardown(test_loop_ping_pong_delay_repeat, setup, teardown),
        cmocka_unit_test_setup_teardown(test_zero_duration_seek_pause, setup, teardown),
        cmocka_unit_test_setup_teardown(test_keyframes_bezier_spring, setup, teardown),
        cmocka_unit_test_setup_teardown(test_blend_group_destroy_layout, setup, teardown),
        cmocka_unit_test_setup_teardown(test_hit_inverse, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
