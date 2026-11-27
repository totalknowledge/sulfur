#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/window.h>
#include "window/window_internal.h"

#include <stdlib.h>
#include <string.h>

static void test_defaults_and_invalid_arguments(void **state)
{
    (void)state;
    sulfur_window_config config = {0};
    sulfur_window_config_default(&config);
    assert_string_equal(config.title, "Sulfur");
    assert_int_equal(config.width, 1280U);
    assert_int_equal(config.height, 720U);
    assert_true(config.resizable);
    assert_true(config.visible);
    assert_true(config.decorated);
    assert_false(config.fullscreen);
    assert_false(config.maximized);
    sulfur_window_config resolved = {0};
    assert_int_equal(sulfur_window_config_resolve(NULL, &resolved), SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolved.width, 1280U);
    config.title = "Custom";
    config.width = 900U;
    config.height = 700U;
    config.resizable = false;
    config.decorated = false;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_string_equal(resolved.title, "Custom");
    assert_int_equal(resolved.width, 900U);
    assert_false(resolved.resizable);
    assert_false(resolved.decorated);
    config.max_width = 800U;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_window_config_resolve(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_context_create(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_create(NULL, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_get_info(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_poll_events(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_wait_events(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_set_size_limits(NULL, 0U, 0U, 0U, 0U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_pane_create(NULL, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_pane_geometry_and_lifecycle(void **state)
{
    (void)state;
    sulfur_window window = {0};
    sulfur_pane default_pane = {
        .window = &window,
        .bounds = {.width = 1280U, .height = 720U},
        .visible = true,
    };
    window.confirmed.logical_width = 1280U;
    window.confirmed.logical_height = 720U;
    window.confirmed.width = 1280U;
    window.confirmed.height = 720U;
    window.confirmed.display_scale = 1.0;
    window.default_pane = &default_pane;
    window.panes = calloc(1U, sizeof(*window.panes));
    assert_non_null(window.panes);
    window.panes[0] = &default_pane;
    window.pane_count = 1U;
    window.pane_capacity = 1U;
    assert_int_equal(sulfur_window_set_size_limits(&window, 800U, 0U, 400U, 0U),
                     SULFUR_STATUS_INVALID_RANGE);

    sulfur_pane *first = NULL;
    sulfur_pane *second = NULL;
    sulfur_pane *third = NULL;
    sulfur_pane_config overlap = {
        .bounds = {.x = 50, .y = 20, .width = 500U, .height = 400U},
        .stacking_order = 1,
        .visible = true,
    };
    assert_int_equal(sulfur_pane_create(&window, &overlap, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create(&window, &overlap, &second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create(&window, NULL, &third), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_pane_get_window(first), &window);
    assert_int_equal(third->stacking_order, 2);
    assert_int_equal(third->bounds.width, 1280U);
    assert_int_equal(window.pane_count, 4U);

    sulfur_window_rect moved = {.x = -40, .y = 100, .width = 900U, .height = 800U};
    assert_int_equal(sulfur_pane_set_bounds(first, &moved), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_stacking_order(first, 7), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_visible(first, false), SULFUR_STATUS_SUCCESS);
    sulfur_pane_info info = {0};
    assert_int_equal(sulfur_pane_get_info(first, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.bounds.x, -40);
    assert_int_equal(info.bounds.width, 900U);
    assert_int_equal(info.stacking_order, 7);
    assert_false(info.visible);
    assert_int_equal(second->bounds.x, 50);
    assert_int_equal(second->bounds.width, 500U);

    sulfur_window_configure(&window, 640U, 480U, false, true);
    assert_int_equal(default_pane.bounds.width, 640U);
    assert_int_equal(default_pane.bounds.height, 480U);
    assert_int_equal(window.confirmed.logical_width, 640U);
    assert_int_equal(first->bounds.width, 900U);
    assert_true(window.confirmed.maximized);
    sulfur_pane_destroy(&default_pane);
    assert_int_equal(window.pane_count, 4U);
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
    sulfur_pane_destroy(third);
    assert_int_equal(window.pane_count, 1U);
    free(window.panes);
}

static void test_panes_keep_window_ownership(void **state)
{
    (void)state;
    sulfur_window first = {0};
    sulfur_window second = {0};
    sulfur_pane *first_pane = NULL;
    sulfur_pane *second_pane = NULL;
    assert_int_equal(sulfur_pane_create(&first, NULL, &first_pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create(&second, NULL, &second_pane), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_pane_get_window(first_pane), &first);
    assert_ptr_equal(sulfur_pane_get_window(second_pane), &second);
    assert_int_equal(first.pane_count, 1U);
    assert_int_equal(second.pane_count, 1U);
    sulfur_pane_destroy(first_pane);
    assert_int_equal(first.pane_count, 0U);
    assert_int_equal(second.pane_count, 1U);
    sulfur_pane_destroy(second_pane);
    free(first.panes);
    free(second.panes);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_defaults_and_invalid_arguments),
        cmocka_unit_test(test_pane_geometry_and_lifecycle),
        cmocka_unit_test(test_panes_keep_window_ownership),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
