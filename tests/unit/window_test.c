#include <sulfur/math/arithmetic.h>
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/window.h>
#include "graphics/graphics_internal.h"
#include "text/font_internal.h"
#include "window/window_internal.h"

#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

static sulfur_event_flow check_close_snapshot(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    unsigned *seen = user;
    assert_int_equal(event->kind, SULFUR_WINDOW_CLOSE_REQUESTED);
    assert_true(event->info.close_requested);
    assert_true(sulfur_window_should_close(event->window));
    sulfur_window_information info;
    assert_int_equal(sulfur_window_get_information(event->window, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.id, 42U);
    ++*seen;
    return SULFUR_EVENT_CONTINUE;
}

static void test_close_keeps_queued_window_alive(void **state)
{
    (void)state;
    sulfur_window_context context = {0};
    sulfur_window *window = calloc(1U, sizeof(*window));
    assert_non_null(window);
    atomic_init(&window->references, 1U);
    window->context = &context;
    window->confirmed.id = 42U;
    sulfur_window *windows[] = {window};
    context.windows = windows;
    context.window_count = 1U;
    assert_int_equal(sulfur_event_context_create(NULL, &context.events), SULFUR_STATUS_SUCCESS);
    unsigned seen = 0U;
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(context.events, &sulfur_window_event_type, 0,
        check_close_snapshot, &seen, &subscription), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_window_request_close(window), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_window_request_close(window), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_window_destroy_checked(window), SULFUR_STATUS_SUCCESS);
    assert_int_equal(context.window_count, 0U);
    assert_int_equal(sulfur_event_dispatch(context.events, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(seen, 1U);
    sulfur_event_context_destroy(context.events);
}

static void test_defaults_and_invalid_arguments(void **state)
{
    (void)state;
    sulfur_window_configuration config = {0};
    sulfur_window_configuration_default(&config);
    assert_string_equal(config.title, "Sulfur");
    assert_int_equal(config.width, 1280U);
    assert_int_equal(config.height, 720U);
    assert_true(config.resizable);
    assert_true(config.visible);
    assert_true(config.decorated);
    assert_int_equal(config.decoration_mode, SULFUR_WINDOW_DECORATION_AUTO);
    assert_string_equal(config.app_id, "sulfur");
    assert_false(config.fullscreen);
    assert_int_equal(config.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_WINDOWED);
    assert_false(config.maximized);
    sulfur_window_configuration resolved = {0};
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
    assert_int_equal(resolved.decoration_mode, SULFUR_WINDOW_DECORATION_NONE);
    config.decoration_mode = SULFUR_WINDOW_DECORATION_SULFUR;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_true(resolved.decorated);
    config.decoration_mode = SULFUR_WINDOW_DECORATION_LIBDECOR;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_true(resolved.decorated);
    config.decoration_mode = SULFUR_WINDOW_DECORATION_NONE;
    config.decorated = true;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_false(resolved.decorated);
    config.decoration_mode = (sulfur_window_decoration_mode)99;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_INVALID_ARGUMENT);
    config.decoration_mode = SULFUR_WINDOW_DECORATION_AUTO;
    config.fullscreen = true;
    config.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_true(resolved.fullscreen);
    assert_int_equal(resolved.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_BORDERLESS);
    config.fullscreen = false;
    config.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_BORDERLESS;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_true(resolved.fullscreen);
    assert_int_equal(resolved.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_BORDERLESS);
    config.fullscreen = false;
    config.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_SUCCESS);
    assert_true(resolved.fullscreen);
    assert_int_equal(resolved.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE);
    config.fullscreen_mode = (sulfur_window_fullscreen_mode)99;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_INVALID_ARGUMENT);
    config.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    config.max_width = 800U;
    assert_int_equal(sulfur_window_config_resolve(&config, &resolved), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_window_config_resolve(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_context_create(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_create(NULL, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_get_information(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_get_fullscreen_capabilities(NULL, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_set_fullscreen_mode(NULL, SULFUR_WINDOW_FULLSCREEN_BORDERLESS),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_set_fullscreen_mode((sulfur_window *)1, (sulfur_window_fullscreen_mode)99),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_poll_events(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_wait_events(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_window_set_size_limits(NULL, 0U, 0U, 0U, 0U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_pane_create(NULL, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_geometry_get_native(NULL, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_target_wait(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_draw_native(NULL, NULL, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void record_native_for_test(const sulfur_graphics_recording *recording,
                                   void *user)
{
    (void)recording;
    (void)user;
}

static void test_native_draw_order(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_target target = {.context = &context};
    sulfur_graphics_geometry geometry = {.context = &context};
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    int user = 7;
    assert_int_equal(sulfur_graphics_begin(&target, 120U, 100U, 1U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_native(&target, NULL, &user),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_target_wait(&target),
                     SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_draw(&target, &geometry, white),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_fill_rect(&target, 10.0f, 10.0f,
                     20.0f, 20.0f, white), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_native(&target, record_native_for_test, &user),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw(&target, &geometry, white),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draw_count, 3U);
    assert_ptr_equal(target.draws[0].geometry, &geometry);
    assert_int_equal(target.draws[0].primitive_end, 0U);
    assert_null(target.draws[1].geometry);
    assert_ptr_equal(target.draws[1].native_record, record_native_for_test);
    assert_ptr_equal(target.draws[1].native_user, &user);
    assert_int_equal(target.draws[1].primitive_end, 1U);
    assert_ptr_equal(target.draws[2].geometry, &geometry);
    assert_int_equal(target.draws[2].primitive_end, 1U);
    assert_int_equal(geometry.frame_references, 2U);
    free(target.draws);
    free(target.primitives);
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
    sulfur_pane_configuration overlap = {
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
    sulfur_pane_information info = {0};
    assert_int_equal(sulfur_pane_get_information(first, &info), SULFUR_STATUS_SUCCESS);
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
    assert_int_equal(window.confirmed.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_WINDOWED);
    assert_false(window.confirmed.exclusive_fullscreen_fallback);
    window.requested.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_BORDERLESS;
    sulfur_window_configure(&window, 640U, 480U, true, false);
    assert_true(window.confirmed.fullscreen);
    assert_int_equal(window.confirmed.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_BORDERLESS);
    assert_false(window.confirmed.exclusive_fullscreen_fallback);
    window.requested.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
    sulfur_window_configure(&window, 640U, 480U, true, false);
    assert_true(window.confirmed.fullscreen);
    assert_int_equal(window.confirmed.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_BORDERLESS);
    assert_true(window.confirmed.exclusive_fullscreen_fallback);
    sulfur_window_configure(&window, 640U, 480U, false, false);
    assert_false(window.confirmed.fullscreen);
    assert_int_equal(window.confirmed.fullscreen_mode, SULFUR_WINDOW_FULLSCREEN_WINDOWED);
    assert_false(window.confirmed.exclusive_fullscreen_fallback);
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

static void test_pane_render_bounds(void **state)
{
    (void)state;
    sulfur_graphics_target target = {0};
    sulfur_pane back = {0};
    sulfur_pane front = {0};
    assert_int_equal(sulfur_graphics_begin(&target, 120U, 100U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &front, -40, 20,
                                               180U, 100U, 2, 2U, true),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.pane_segments[0].scissor.offset.x, 0);
    assert_int_equal(target.pane_segments[0].scissor.offset.y, 40);
    assert_int_equal(target.pane_segments[0].scissor.extent.width, 240U);
    assert_int_equal(target.pane_segments[0].scissor.extent.height, 160U);
    assert_int_equal(sulfur_graphics_clear(&target,
                     (sulfur_graphics_color){.red = 1.0f, .alpha = 0.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitive_count, 1U);
    assert_float_equal(target.primitives[0].color[3], 0.0f, 0.001f);
    assert_int_equal(sulfur_graphics_pane_end(&target, &front),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &back, 0, 0,
                                               120U, 100U, 1, 1U, false),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_fill_rect(&target, -20.0f, -20.0f,
                                              160.0f, 140.0f,
                     (sulfur_graphics_color){.blue = 1.0f, .alpha = 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitives[1].clip[0], 0.0f);
    assert_int_equal(target.primitives[1].clip[2], 240.0f);
    assert_false(target.pane_segments[1].visible);
    assert_int_equal(target.pane_segments[1].stacking_order, 1);
    assert_int_equal(sulfur_graphics_pane_end(&target, &back),
                     SULFUR_STATUS_SUCCESS);
    free(target.pane_segments);
    free(target.primitives);
}

static void test_coordinate_mapping(void **state)
{
    (void)state;
    sulfur_graphics_target target = {0};
    sulfur_pane pane = {0};
    sulfur_vec3f converted = {0};
    const sulfur_vec3f point = {12.0f, -7.0f, 0.0f};
    assert_int_equal(sulfur_graphics_begin(&target, 120U, 100U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &pane, 10, 20,
                                               80U, 60U, 1, 1U, true),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_GEOMETRY_SPACE,
                     SULFUR_GRAPHICS_PANE_SPACE, point, &converted),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(converted.x, point.x, 0.001f);
    assert_float_equal(converted.y, point.y, 0.001f);
    assert_int_equal(sulfur_graphics_set_orthographic(&target,
                     -40.0f, 40.0f, 30.0f, -30.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_GEOMETRY_SPACE,
                     SULFUR_GRAPHICS_FRAMEBUFFER_SPACE,
                     (sulfur_vec3f){0.0f, 0.0f, 0.0f}, &converted),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(converted.x, 100.0f, 0.001f);
    assert_float_equal(converted.y, 100.0f, 0.001f);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_FRAMEBUFFER_SPACE,
                     SULFUR_GRAPHICS_GEOMETRY_SPACE, converted, &converted),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(converted.x, 0.0f, 0.001f);
    assert_float_equal(converted.y, 0.0f, 0.001f);
    sulfur_mat4f transform = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){40.0f, 30.0f, 0.0f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_z_f32(0.4f),
            sulfur_transform_scale_f32((sulfur_vec3f){2.0f, 0.5f, 1.0f})));
    assert_int_equal(sulfur_graphics_set_mapping(&target, transform),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_GEOMETRY_SPACE,
                     SULFUR_GRAPHICS_WINDOW_SPACE, point, &converted),
                     SULFUR_STATUS_SUCCESS);
    sulfur_vec3f window_point = converted;
    sulfur_graphics_geometry geometry = {0};
    assert_int_equal(sulfur_graphics_draw(&target, &geometry,
                     (sulfur_graphics_color){.alpha = 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    sulfur_vec3f clip_point = {0};
    assert_int_equal(sulfur_transform_point_f32(target.draws[0].transform,
                     point, &clip_point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(clip_point.x, 2.0f * window_point.x / 120.0f - 1.0f,
                       0.001f);
    assert_float_equal(clip_point.y, 2.0f * window_point.y / 100.0f - 1.0f,
                       0.001f);
    sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_depth_state depth = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    assert_int_equal(sulfur_graphics_draw_spatial(&target, &geometry,
        (sulfur_graphics_color){.alpha = 1.0f}, identity, identity, identity,
        depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draws[1].pipeline_state, 27U);
    assert_int_equal(sulfur_transform_point_f32(target.draws[1].transform,
        (sulfur_vec3f){0.0f, 0.0f, 0.5f}, &clip_point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(clip_point.x, -1.0f / 6.0f, 0.001f);
    assert_float_equal(clip_point.y, 0.0f, 0.001f);
    assert_float_equal(clip_point.z, 0.5f, 0.001f);
    depth.write = false;
    assert_int_equal(sulfur_graphics_draw_spatial(&target, &geometry,
        (sulfur_graphics_color){.alpha = 1.0f}, identity, identity, identity,
        depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draws[2].pipeline_state, 25U);
    depth.test = false;
    depth.write = true;
    assert_int_equal(sulfur_graphics_draw_spatial(&target, &geometry,
        (sulfur_graphics_color){.alpha = 1.0f}, identity, identity, identity,
        depth), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_fill_rect(&target, 3.0f, 4.0f,
        18.0f, 12.0f, (sulfur_graphics_color){.alpha = 1.0f}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw(&target, &geometry,
        (sulfur_graphics_color){.alpha = 1.0f}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draws[3].pipeline_state, 0U);
    assert_int_equal(target.draws[3].primitive_end, target.primitive_count);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_WINDOW_SPACE,
                     SULFUR_GRAPHICS_GEOMETRY_SPACE, converted, &converted),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(converted.x, point.x, 0.001f);
    assert_float_equal(converted.y, point.y, 0.001f);
    assert_int_equal(sulfur_graphics_set_orthographic(&target,
                     0.0f, 0.0f, 0.0f, 1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_set_mapping(&target,
                     sulfur_transform_scale_f32((sulfur_vec3f){0.0f, 1.0f, 1.0f})),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f32(target.draws[0].transform,
                     point, &clip_point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(clip_point.x, 2.0f * window_point.x / 120.0f - 1.0f,
                       0.001f);
    assert_int_equal(sulfur_graphics_convert(&target, SULFUR_GRAPHICS_PANE_SPACE,
                     SULFUR_GRAPHICS_GEOMETRY_SPACE, point, &converted),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_graphics_pane_end(&target, &pane),
                     SULFUR_STATUS_SUCCESS);
    free(target.pane_segments);
    free(target.draws);
    free(target.primitives);
}

static void test_textured_draw_resources(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_target target = {.context = &context};
    sulfur_graphics_geometry quad = {.context = &context, .has_texcoords = true};
    sulfur_graphics_geometry triangle = {.context = &context, .has_texcoords = true};
    sulfur_graphics_texture texture = {
        .context = &context, .width = 128U, .height = 128U, .initialized = true, .view_type = VK_IMAGE_VIEW_TYPE_2D,
    };
    sulfur_graphics_image_region region = {64U, 0U, 64U, 64U};
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const uint8_t pixels[4] = {0U};
    assert_int_equal(sulfur_graphics_texture_create(NULL, 4U, 4U, pixels, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_graphics_texture *created_texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create(&context, 0U, 4U, pixels,
                     &created_texture), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_create(&context, 4U, 4U, NULL,
                     &created_texture), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_destroy(NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    context.texture_count = 1U;
    assert_int_equal(sulfur_graphics_context_destroy(&context),
                     SULFUR_STATUS_RESOURCE_BUSY);
    context.texture_count = 0U;
    assert_int_equal(sulfur_graphics_begin(&target, 320U, 240U, 2U),
                     SULFUR_STATUS_SUCCESS);
    quad.has_texcoords = false;
    assert_int_equal(sulfur_graphics_draw_textured(&target, &quad, &texture,
                     &region, SULFUR_GRAPHICS_FILTER_NEAREST, white),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    quad.has_texcoords = true;
    region.width = 65U;
    assert_int_equal(sulfur_graphics_draw_textured(&target, &quad, &texture,
                     &region, SULFUR_GRAPHICS_FILTER_NEAREST, white),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    region.width = 64U;
    assert_int_equal(sulfur_graphics_draw_textured(&target, &quad, &texture,
                     &region, (sulfur_graphics_filter)4, white),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_draw_textured(&target, &quad, &texture,
                     &region, SULFUR_GRAPHICS_FILTER_NEAREST, white),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_textured(&target, &triangle, &texture,
                     NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_textured(&target, &quad,
        &texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white,
        sulfur_mat4f_identity(), sulfur_mat4f_identity(),
        sulfur_mat4f_identity(),
        (sulfur_graphics_depth_state){.test = true, .write = false}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draw_count, 3U);
    assert_ptr_equal(target.draws[0].texture, &texture);
    assert_int_equal(target.draws[0].region.x, 64U);
    assert_int_equal(target.draws[1].region.width, 128U);
    assert_int_equal(target.draws[2].pipeline_state, 1U);
    assert_int_equal(texture.frame_references, 3U);
    assert_int_equal(sulfur_graphics_texture_update(&texture,
                     (sulfur_graphics_image_region){0U, 0U, 1U, 1U}, pixels),
                     SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_texture_destroy(&texture),
                     SULFUR_STATUS_RESOURCE_BUSY);
    target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&target, 320U, 240U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(texture.frame_references, 0U);
    assert_int_equal(quad.frame_references, 0U);
    assert_int_equal(triangle.frame_references, 0U);
    free(target.draws);
}

static void test_direct_pane_command_reuse(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_target target = {.context = &context};
    sulfur_graphics_geometry geometry = {.context = &context};
    sulfur_pane pane = {0};
    struct sulfur_graphics_pane_cache *cache = NULL;
    assert_int_equal(sulfur_graphics_begin(&target, 200U, 150U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &pane, 10, 20,
                     100U, 90U, 1, 1U, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_fill_rect(&target, 5.0f, 7.0f,
                     10.0f, 11.0f,
                     (sulfur_graphics_color){.red = 1.0f, .alpha = 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw(&target, &geometry,
                     (sulfur_graphics_color){.alpha = 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_end(&target, &pane),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_cache_capture(&target, &cache),
                     SULFUR_STATUS_SUCCESS);
    assert_non_null(cache);
    assert_int_equal(geometry.frame_references, 2U);
    target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&target, 200U, 150U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &pane, 35, 30,
                     100U, 90U, 1, 1U, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_cache_replay(&target, cache),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(target.primitives[0].bounds[0], 80.0f, 0.001f);
    assert_float_equal(target.primitives[0].bounds[1], 74.0f, 0.001f);
    assert_int_equal(target.draw_count, 1U);
    assert_int_equal(geometry.frame_references, 2U);
    assert_int_equal(sulfur_graphics_pane_end(&target, &pane),
                     SULFUR_STATUS_SUCCESS);
    sulfur_graphics_pane_cache_destroy(cache);
    target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&target, 200U, 150U, 2U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(geometry.frame_references, 0U);
    free(target.pane_segments);
    free(target.primitives);
    free(target.draws);
}

static void invalidate_test_pane(void *owner)
{
    (void)sulfur_pane_invalidate(owner);
}

static void test_material_defaults_and_validation(void **state)
{
    (void)state;
    sulfur_graphics_material unlit, lit;
    assert_int_equal(sulfur_graphics_material_init(NULL, SULFUR_GRAPHICS_SHADING_UNLIT),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_material_init(&unlit, SULFUR_GRAPHICS_SHADING_UNLIT),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_material_init(&lit, SULFUR_GRAPHICS_SHADING_TRADITIONAL),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_material_validate(&unlit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_material_validate(&lit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_material_init(&lit, (sulfur_graphics_shading_model)88),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(unlit.coverage, SULFUR_GRAPHICS_COVERAGE_OPAQUE);
    assert_false(unlit.double_sided);
    assert_true(unlit.opacity == 1.f && unlit.alpha_cutoff == .5f);
    assert_true(unlit.diffuse.x == 1.f && unlit.diffuse.y == 1.f && unlit.diffuse.z == 1.f);
    assert_true(unlit.emissive.x == 0.f && unlit.emissive.y == 0.f && unlit.emissive.z == 0.f);
    assert_null(unlit.diffuse_map.texture);
    assert_null(unlit.emissive_map.texture);
    assert_true(lit.properties.traditional.ambient_intensity == .2f);
    assert_true(lit.properties.traditional.shininess == .2f);
    sulfur_vec3f specular = lit.properties.traditional.specular;
    assert_true(specular.x == 0.f && specular.y == 0.f && specular.z == 0.f);
    assert_null(lit.properties.traditional.specular_map.texture);
    assert_null(lit.properties.traditional.shininess_map.texture);

    sulfur_graphics_material invalid[] = {unlit, unlit, unlit, unlit, unlit, lit, lit, lit};
    invalid[0].coverage = (sulfur_graphics_coverage)-1;
    invalid[1].opacity = NAN;
    invalid[2].alpha_cutoff = -0.01f;
    invalid[3].diffuse.x = -.01f;
    invalid[4].emissive.z = INFINITY;
    invalid[5].properties.traditional.ambient_intensity = -1.f;
    invalid[6].properties.traditional.shininess = INFINITY;
    invalid[7].properties.traditional.specular.y = NAN;
    for (size_t j = 0U; j < sizeof(invalid) / sizeof(invalid[0]); ++j) {
        assert_int_equal(sulfur_graphics_material_validate(&invalid[j]), SULFUR_STATUS_INVALID_ARGUMENT);
    }
}

static void test_pbr_validation(void **state)
{
    (void)state;
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_lit_material_validate(&material), SULFUR_STATUS_SUCCESS);
    assert_true(material.metallic == 0.f && material.roughness == 1.f);
    assert_true(material.specular_reflectance == .04f && material.occlusion == 1.f);
    assert_true(material.normal_strength == 1.f && material.emissive_intensity == 1.f);
    assert_int_equal(material.surface.coverage, SULFUR_GRAPHICS_COVERAGE_OPAQUE);
    assert_int_equal(material.metallic_channel, SULFUR_GRAPHICS_OPACITY_RED);
    sulfur_graphics_lit_material invalid[] = {
        material, material, material, material, material, material, material, material, material,
    };
    invalid[0].metallic = NAN;
    invalid[1].roughness = -.1f;
    invalid[2].specular_reflectance = 1.1f;
    invalid[3].emissive_intensity = INFINITY;
    invalid[4].normal_strength = INFINITY;
    invalid[5].occlusion = NAN;
    invalid[6].roughness_channel = (sulfur_graphics_opacity_channel)7;
    invalid[7].normal_sampling = (sulfur_graphics_map_sampling){.transform = true, .offset = {NAN, 0.f}};
    invalid[8].surface.alpha_cutoff = INFINITY;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert_int_equal(sulfur_graphics_lit_material_validate(&invalid[i]), SULFUR_STATUS_INVALID_ARGUMENT);
    }
}

static void test_native_material_sampling(void **state)
{
    (void)state;
    enum { SIDE = 24 };
    const float positions[] = {-.95f, -.95f, .2f, .95f, -.95f, .2f, 0, .95f, .2f};
    const float uv0[] = {.01f, .01f, .01f, .01f, .01f, .01f};
    const sulfur_vec2f uv[] = {{.25f, .5f}, {.25f, .5f}, {.25f, .5f}};
    const sulfur_mesh_attribute_set attribute = {.kind = SULFUR_MESH_TEXCOORD, .set = 6, .data = uv, .count = 3};
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_geometry *geometry;
    sulfur_graphics_texture *texture;
    sulfur_image *image;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIDE, SIDE, &target), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 3, .vertex_count = 3,
        .texcoords = uv0, .attribute_sets = &attribute, .attribute_set_count = 1};
    assert_int_equal(sulfur_graphics_geometry_create(context, &desc, &geometry), SULFUR_STATUS_SUCCESS);
    const sulfur_image_information info = {.width = 3, .height = 1, .stride = 12, .byte_count = 12};
    const uint8_t source[] = {255,0,0,255, 0,255,0,255, 0,0,255,255};
    const uint8_t replacement[] = {255,0,0,255, 255,255,0,255, 0,0,255,255};
    assert_int_equal(sulfur_image_create(&info, source, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_material(context, image, true, true, &texture), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    sulfur_graphics_material material;
    assert_int_equal(sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT), SULFUR_STATUS_SUCCESS);
    material.diffuse_map.texture = texture;
    material.diffuse_sampling = (sulfur_graphics_map_sampling){.texcoord_set = 6, .transform = true,
        .uv_transform = {.scale = {-1, 1}, .center = {.375f, .5f}},
        .sampler = {.mipmapped = true, .wrap_u = SULFUR_TEXTURE_WRAP_CLAMP,
            .magnification = SULFUR_TEXTURE_FILTER_NEAREST, .minification = SULFUR_TEXTURE_FILTER_LINEAR}};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const size_t center = 4 * (SIDE * (SIDE / 2) + SIDE / 2);
    uint8_t pixels[SIDE * SIDE * 4];
    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass != 0) {
            assert_int_equal(sulfur_image_create(&info, replacement, NULL, &image), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_texture_update_from_image(texture,
                (sulfur_graphics_image_region){0, 0, 3, 1}, image), SULFUR_STATUS_SUCCESS);
            sulfur_image_destroy(image);
        }
        assert_int_equal(sulfur_graphics_begin(target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_spatial_material(target, geometry, &material, NULL,
            identity, identity, identity, (sulfur_graphics_depth_state){0}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
        assert_int_equal(pixels[center], pass == 0 ? 0 : 255);
        assert_int_equal(pixels[center + 1], 255);
        assert_int_equal(pixels[center + 2], 0);
    }
    assert_int_equal(context->material_sampler_count, 3);
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(geometry), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_spotlight_validation(void **state)
{
    (void)state;
    const sulfur_graphics_light spot = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {0, .5f, 1},
        .position = {-1, 0, 2}, .direction = {0, 0, -7}, .intensity = 2.f,
        .range = 9.f, .minimum_distance = .25f, .inner_cone = .2f, .outer_cone = .6f,
    };
    assert_int_equal(sulfur_graphics_light_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_light_validate(&spot), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light boundary = spot;
    boundary.inner_cone = boundary.outer_cone = SULFUR_MATH_PI_F32 * .5f;
    boundary.range = boundary.minimum_distance = boundary.intensity = 0.f;
    boundary.enabled = false;
    assert_int_equal(sulfur_graphics_light_validate(&boundary), SULFUR_STATUS_SUCCESS);
    boundary.inner_cone = boundary.outer_cone = 0.f;
    assert_int_equal(sulfur_graphics_light_validate(&boundary), SULFUR_STATUS_SUCCESS);

    sulfur_graphics_light invalid[] = {
        spot, spot, spot, spot, spot, spot, spot, spot, spot,
        spot, spot, spot, spot, spot, spot, spot, spot,
    };
    invalid[0].position.x = NAN;
    invalid[1].position.y = INFINITY;
    invalid[2].direction = (sulfur_vec3f){0};
    invalid[3].direction.z = NAN;
    invalid[4].direction.x = INFINITY;
    invalid[5].color.y = 1.1f;
    invalid[6].color.x = NAN;
    invalid[7].intensity = INFINITY;
    invalid[8].intensity = -.1f;
    invalid[9].range = NAN;
    invalid[10].range = -.1f;
    invalid[11].minimum_distance = INFINITY;
    invalid[12].minimum_distance = -.1f;
    invalid[13].inner_cone = -.1f;
    invalid[14].inner_cone = .7f;
    invalid[15].outer_cone = 1.6f;
    invalid[16].outer_cone = NAN;
    for (size_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert_int_equal(sulfur_graphics_light_validate(&invalid[i]), SULFUR_STATUS_INVALID_ARGUMENT);
    }
    const sulfur_graphics_light ambient = {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT};
    assert_int_equal(sulfur_graphics_light_validate(&ambient), SULFUR_STATUS_SUCCESS);
    boundary = spot;
    boundary.type = SULFUR_GRAPHICS_LIGHT_POINT;
    boundary.direction = (sulfur_vec3f){0};
    assert_int_equal(sulfur_graphics_light_validate(&boundary), SULFUR_STATUS_SUCCESS);
    boundary.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL;
    assert_int_equal(sulfur_graphics_light_validate(&boundary), SULFUR_STATUS_INVALID_ARGUMENT);
    boundary.type = SULFUR_GRAPHICS_LIGHT_AREA;
    assert_int_equal(sulfur_graphics_light_validate(&boundary), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_retained_material_snapshot(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_target target = {.context = &context};
    sulfur_graphics_geometry geometry = {.context = &context, .has_texcoords = true};
    sulfur_graphics_texture texture = {.context = &context, .initialized = true, .view_type = VK_IMAGE_VIEW_TYPE_2D};
    sulfur_pane pane = {.cache_valid = true};
    sulfur_graphics_material material;
    assert_int_equal(sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT),
                     SULFUR_STATUS_SUCCESS);
    sulfur_graphics_material background = material;
    material.diffuse = (sulfur_vec3f){.25f, .5f, 1.f};
    material.diffuse_map.texture = &texture;
    material.emissive_map.texture = &texture;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {0};
    assert_int_equal(sulfur_graphics_begin(&target, 100U, 100U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_material(&target, &geometry, &background,
        NULL, identity, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &pane, 10, 10, 40U, 40U, 1, 1U, true),
                     SULFUR_STATUS_SUCCESS);
    size_t original_base = target.aux_count;
    assert_int_equal(sulfur_graphics_draw_spatial_material(&target, &geometry, &material,
        NULL, identity, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(texture.frame_references, 2U);
    assert_int_equal(target.draws[1].aux_offset, original_base);
    assert_int_equal(sulfur_graphics_pane_end(&target, &pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_cache_capture(&target, &pane.direct_cache),
                     SULFUR_STATUS_SUCCESS);
    assert_non_null(pane.direct_cache);
    assert_int_equal(sulfur_graphics_watch_draw_textures(&target, 1U,
        &pane.watchers, &pane, invalidate_test_pane), SULFUR_STATUS_SUCCESS);
    assert_non_null(texture.watchers);
    assert_null(texture.watchers->owner_next);

    material.diffuse.x = 1.f;
    material.diffuse_map.texture = NULL;
    target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&target, 100U, 100U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(texture.frame_references, 0U);
    assert_int_equal(sulfur_graphics_pane_begin(&target, &pane, 15, 10, 40U, 40U, 1, 1U, true),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_cache_replay(&target, pane.direct_cache),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.draws[0].aux_offset, 0U);
    assert_true(target.aux[target.draws[0].aux_offset].v[0] == .25f);
    assert_ptr_equal(target.draws[0].material_maps[0].texture, &texture);
    assert_int_equal(texture.frame_references, 2U);
    assert_int_equal(sulfur_graphics_pane_end(&target, &pane), SULFUR_STATUS_SUCCESS);
    texture.watchers->invalidate(texture.watchers->owner);
    assert_null(pane.direct_cache);
    assert_null(texture.watchers);
    assert_false(pane.cache_valid);
    target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&target, 100U, 100U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(texture.frame_references, 0U);
    assert_int_equal(geometry.frame_references, 0U);
    free(target.pane_segments);
    free(target.draws);
    free(target.aux);
    free(target.aux_tags);
}

static void test_pane_texture_invalidation(void **state)
{
    (void)state;
    sulfur_graphics_texture texture = {0};
    struct sulfur_graphics_draw draw = {.texture = &texture};
    sulfur_graphics_target target = {.draws = &draw, .draw_count = 1U};
    sulfur_pane pane = {.cache_valid = true};
    assert_int_equal(sulfur_graphics_watch_draw_textures(&target, 0U,
                     &pane.watchers, &pane, invalidate_test_pane),
                     SULFUR_STATUS_SUCCESS);
    assert_non_null(texture.watchers);
    texture.watchers->invalidate(texture.watchers->owner);
    assert_null(texture.watchers);
    assert_null(pane.watchers);
    assert_false(pane.cache_valid);
}

static void test_virtual_pane_contracts_and_feedback_loops(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_target vp1_target = {.context = &context, .offscreen = true};
    sulfur_graphics_target vp2_target = {.context = &context, .offscreen = true};
    sulfur_graphics_texture vp1_tex = {
        .context = &context, .owner_target = &vp1_target,
        .width = 128U, .height = 128U, .initialized = true, .view_type = VK_IMAGE_VIEW_TYPE_2D,
    };
    sulfur_graphics_texture vp2_tex = {
        .context = &context, .owner_target = &vp2_target,
        .width = 128U, .height = 128U, .initialized = true, .view_type = VK_IMAGE_VIEW_TYPE_2D,
    };
    vp1_target.offscreen_texture = &vp1_tex;
    vp2_target.offscreen_texture = &vp2_tex;
    sulfur_pane vp1 = {
        .virtual_target = &vp1_target,
        .bounds = {0, 0, 128U, 128U},
        .visible = true,
    };
    sulfur_pane ordinary = {.bounds = {0, 0, 100U, 100U}, .visible = true};
    sulfur_graphics_geometry quad = {.context = &context, .has_texcoords = true};
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const uint8_t pixel[4] = {255U, 255U, 255U, 255U};

    sulfur_pane *created = NULL;
    assert_int_equal(sulfur_pane_create_virtual(NULL, 64U, 64U, &created),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_pane_create_virtual(&context, 0U, 64U, &created),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(sulfur_pane_get_window(&vp1));
    sulfur_graphics_texture *borrowed = NULL;
    assert_int_equal(sulfur_pane_get_texture(&ordinary, &borrowed),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_pane_get_texture(&vp1, &borrowed),
                     SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(borrowed, &vp1_tex);
    const sulfur_window_rect rect = {10, 20, 64U, 64U};
    assert_int_equal(sulfur_pane_set_bounds(&vp1, &rect),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_pane_set_stacking_order(&vp1, 5),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_pane_set_visible(&vp1, false),
                     SULFUR_STATUS_UNSUPPORTED);

    assert_int_equal(sulfur_graphics_texture_destroy(&vp1_tex),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_update(&vp1_tex,
                     (sulfur_graphics_image_region){0U, 0U, 1U, 1U}, pixel),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_graphics_begin(&vp1_target, 128U, 128U, 1U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_textured(&vp1_target, &quad, &vp1_tex,
                     NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_graphics_begin(&vp2_target, 128U, 128U, 1U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_textured(&vp2_target, &quad, &vp1_tex,
                     NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white),
                     SULFUR_STATUS_RESOURCE_BUSY);

    vp1_target.frame_active = false;
    assert_int_equal(sulfur_graphics_draw_textured(&vp2_target, &quad, &vp1_tex,
                     NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(vp1_tex.frame_references, 1U);

    assert_int_equal(sulfur_graphics_begin(&vp1_target, 128U, 128U, 1U),
                     SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_target_resize(&vp1_target, 64U, 64U),
                     SULFUR_STATUS_RESOURCE_BUSY);

    vp2_target.frame_active = false;
    assert_int_equal(sulfur_graphics_begin(&vp2_target, 128U, 128U, 1U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(vp1_tex.frame_references, 0U);
    assert_int_equal(quad.frame_references, 0U);
    free(vp1_target.draws);
    free(vp2_target.draws);
}

static void test_hybrid_retention_policy(void **state)
{
    (void)state;
    sulfur_graphics_context graphics = {0};
    float preference = -1.0f;
    assert_int_equal(sulfur_graphics_get_retention_preference(&graphics, &preference),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(preference, 0.0f, 0.001f);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, 0.5f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, NAN),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, -0.1f),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, 1.1f),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_get_retention_preference(&graphics, &preference),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(preference, 0.5f, 0.001f);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, 0.0f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_get_retention_preference(&graphics, &preference),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(preference, 0.0f, 0.001f);
    assert_int_equal(sulfur_graphics_set_retention_preference(&graphics, 1.0f),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_get_retention_preference(&graphics, &preference),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(preference, 1.0f, 0.001f);

    sulfur_pane static_pane = {
        .visible = true, .last_content_cost = 200U, .reuse_tendency = 0.75f,
    };
    sulfur_pane animated_pane = {.visible = true, .last_content_cost = 20U};
    assert_false(sulfur_window_pane_prefers_buffer(&static_pane, 0.0f,
                 1024U, 1024U * 1024U, 0U));
    assert_true(sulfur_window_pane_prefers_buffer(&static_pane, 1.0f,
                1024U, 1024U * 1024U, 0U));
    assert_true(sulfur_window_pane_prefers_buffer(&static_pane, 0.5f,
                1024U, 1024U * 1024U, 0U));
    assert_false(sulfur_window_pane_prefers_buffer(&animated_pane, 0.5f,
                 1024U, 1024U * 1024U, 0U));
    animated_pane.policy_buffered = true;
    animated_pane.last_content_cost = 200U;
    assert_false(sulfur_window_pane_prefers_buffer(&animated_pane, 0.5f,
                 1024U, 1024U * 1024U, 0U));
    animated_pane.policy_buffered = false;
    assert_false(sulfur_window_pane_prefers_buffer(&static_pane, 1.0f,
                 1024U * 1024U, 1024U, 0U));
    static_pane.visible = false;
    assert_false(sulfur_window_pane_prefers_buffer(&static_pane, 1.0f,
                 1024U, 1024U * 1024U, 0U));
    assert_int_equal(sulfur_pane_set_retention_override(&static_pane, 0.8f),
                     SULFUR_STATUS_SUCCESS);
    assert_true(static_pane.retention_override_set);
    assert_float_equal(static_pane.retention_override, 0.8f, 0.001f);
    assert_int_equal(sulfur_pane_set_retention_override(&static_pane, -0.1f),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_graphics_target virtual_target = {0};
    sulfur_pane virtual_pane = {.virtual_target = &virtual_target};
    assert_int_equal(sulfur_pane_set_retention_override(&virtual_pane, 1.0f),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_pane_clear_retention_override(&static_pane),
                     SULFUR_STATUS_SUCCESS);
    assert_false(static_pane.retention_override_set);

    static_pane.visible = true;
    static_pane.policy_buffered = true;
    static_pane.render_count = 2U;
    static_pane.reuse_count = 5U;
    static_pane.retained_bytes = 8192U;
    animated_pane.render_count = 7U;
    sulfur_pane *panes[] = {&static_pane, &animated_pane};
    sulfur_window window = {.panes = panes, .pane_count = 2U};
    sulfur_window_render_stats stats = {0};
    assert_int_equal(sulfur_window_get_render_stats(&window, &stats),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.direct_panes, 1U);
    assert_int_equal(stats.buffered_panes, 1U);
    assert_int_equal(stats.cache_hits, 5U);
    assert_int_equal(stats.pane_redraws, 9U);
    assert_int_equal(stats.retained_gpu_bytes, 8192U);
}

static double triangulated_area(const float *positions, const uint32_t *indices,
                                uint32_t count)
{
    double area = 0.0;
    for (uint32_t i = 0U; i < count; i += 3U) {
        uint32_t a = indices[i];
        uint32_t b = indices[i + 1U];
        uint32_t c = indices[i + 2U];
        double ab_x = positions[(size_t)b * 2U] - positions[(size_t)a * 2U];
        double ab_y = positions[(size_t)b * 2U + 1U] - positions[(size_t)a * 2U + 1U];
        double ac_x = positions[(size_t)c * 2U] - positions[(size_t)a * 2U];
        double ac_y = positions[(size_t)c * 2U + 1U] - positions[(size_t)a * 2U + 1U];
        double triangle_area = (ab_x * ac_y - ab_y * ac_x) * 0.5;
        assert_true(triangle_area > 0.0);
        area += triangle_area;
    }
    return area;
}

static void test_polygon_triangulation(void **state)
{
    (void)state;
    uint32_t *indices = NULL;
    uint32_t index_count = 0U;
    const uint32_t one_contour[] = {4U};
    const float rectangle[] = {0.0f, 0.0f, 10.0f, 0.0f,
                               10.0f, 10.0f, 0.0f, 10.0f};
    sulfur_graphics_polygon_description desc = {
        .positions = rectangle, .contour_vertex_counts = one_contour,
        .contour_count = 1U, .generate_texcoords = true,
    };
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 6U);
    assert_float_equal(triangulated_area(rectangle, indices, index_count), 100.0, 0.001);
    free(indices);
    const float concave[] = {0.0f, 0.0f, 8.0f, 0.0f, 8.0f, 8.0f,
                             4.0f, 3.0f, 0.0f, 8.0f};
    const uint32_t concave_count[] = {5U};
    desc.positions = concave;
    desc.contour_vertex_counts = concave_count;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 9U);
    assert_float_equal(triangulated_area(concave, indices, index_count), 44.0, 0.001);
    free(indices);
    const float star[] = {690.0f, 65.0f, 728.0f, 142.0f, 815.0f, 153.0f,
                          752.0f, 215.0f, 767.0f, 300.0f, 690.0f, 260.0f,
                          613.0f, 300.0f, 628.0f, 215.0f, 565.0f, 153.0f,
                          652.0f, 142.0f};
    const uint32_t star_count[] = {10U};
    desc.positions = star;
    desc.contour_vertex_counts = star_count;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 24U);
    assert_true(triangulated_area(star, indices, index_count) > 0.0);
    free(indices);
    const float irregular[] = {95.0f, 365.0f, 400.0f, 350.0f,
                               350.0f, 420.0f, 280.0f, 405.0f,
                               370.0f, 545.0f, 175.0f, 575.0f,
                               210.0f, 460.0f, 95.0f, 510.0f};
    const uint32_t irregular_count[] = {8U};
    desc.positions = irregular;
    desc.contour_vertex_counts = irregular_count;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 18U);
    assert_true(triangulated_area(irregular, indices, index_count) > 0.0);
    free(indices);
    const float holed[] = {0.0f, 0.0f, 10.0f, 0.0f, 10.0f, 10.0f,
                           0.0f, 10.0f, 3.0f, 3.0f, 3.0f, 7.0f,
                           7.0f, 7.0f, 7.0f, 3.0f};
    const uint32_t holed_counts[] = {4U, 4U};
    desc.positions = holed;
    desc.contour_vertex_counts = holed_counts;
    desc.contour_count = 2U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 24U);
    assert_float_equal(triangulated_area(holed, indices, index_count), 84.0, 0.001);
    for (uint32_t i = 0U; i < index_count; i += 3U) {
        for (uint32_t y = 0U; y < 4U; ++y) {
            for (uint32_t x = 0U; x < 4U; ++x) {
                double px = 3.5 + x;
                double py = 3.5 + y;
                bool inside = true;
                for (uint32_t edge = 0U; edge < 3U; ++edge) {
                    uint32_t a = indices[i + edge];
                    uint32_t b = indices[i + (edge + 1U) % 3U];
                    double ax = holed[(size_t)a * 2U];
                    double ay = holed[(size_t)a * 2U + 1U];
                    double bx = holed[(size_t)b * 2U];
                    double by = holed[(size_t)b * 2U + 1U];
                    if ((bx - ax) * (py - ay) - (by - ay) * (px - ax) < 0.0) {
                        inside = false;
                        break;
                    }
                }
                assert_false(inside);
            }
        }
    }
    free(indices);
    const float two_holes[] = {
        0.0f, 0.0f, 20.0f, 0.0f, 20.0f, 10.0f, 0.0f, 10.0f,
        3.0f, 3.0f, 3.0f, 6.0f, 6.0f, 6.0f, 6.0f, 3.0f,
        13.0f, 3.0f, 13.0f, 6.0f, 16.0f, 6.0f, 16.0f, 3.0f,
    };
    const uint32_t two_hole_counts[] = {4U, 4U, 4U};
    desc.positions = two_holes;
    desc.contour_vertex_counts = two_hole_counts;
    desc.contour_count = 3U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 42U);
    assert_float_equal(triangulated_area(two_holes, indices, index_count), 182.0, 0.001);
    free(indices);
    const float reversed[] = {
        0.0f, 10.0f, 10.0f, 10.0f, 10.0f, 0.0f, 0.0f, 0.0f,
        7.0f, 3.0f, 7.0f, 7.0f, 3.0f, 7.0f, 3.0f, 3.0f,
    };
    desc.positions = reversed;
    desc.contour_vertex_counts = holed_counts;
    desc.contour_count = 2U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(triangulated_area(reversed, indices, index_count), 84.0, 0.001);
    free(indices);
    const float concave_hole[] = {
        0.0f, 0.0f, 12.0f, 0.0f, 12.0f, 12.0f,
        8.0f, 12.0f, 8.0f, 5.0f, 4.0f, 5.0f,
        4.0f, 12.0f, 0.0f, 12.0f,
        1.0f, 7.0f, 1.0f, 9.0f, 3.0f, 9.0f, 3.0f, 7.0f,
    };
    const uint32_t concave_hole_counts[] = {8U, 4U};
    desc.positions = concave_hole;
    desc.contour_vertex_counts = concave_hole_counts;
    desc.contour_count = 2U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(triangulated_area(concave_hole, indices, index_count),
                       112.0, 0.001);
    free(indices);
    const float bow_tie[] = {0.0f, 0.0f, 5.0f, 5.0f,
                             0.0f, 5.0f, 5.0f, 0.0f};
    desc.positions = bow_tie;
    desc.contour_vertex_counts = one_contour;
    desc.contour_count = 1U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(indices);
    assert_int_equal(index_count, 0U);
    const float outside_hole[] = {
        0.0f, 0.0f, 10.0f, 0.0f, 10.0f, 10.0f, 0.0f, 10.0f,
        12.0f, 2.0f, 12.0f, 4.0f, 14.0f, 4.0f, 14.0f, 2.0f,
    };
    desc.positions = outside_hole;
    desc.contour_vertex_counts = holed_counts;
    desc.contour_count = 2U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    const float degenerate[] = {0.0f, 0.0f, 4.0f, 0.0f,
                                8.0f, 0.0f, 0.0f, 5.0f};
    desc.positions = degenerate;
    desc.contour_vertex_counts = one_contour;
    desc.contour_count = 1U;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(index_count, 6U);
    assert_float_equal(triangulated_area(degenerate, indices, index_count), 20.0, 0.001);
    free(indices);
    desc.positions = rectangle;
    desc.texcoords = rectangle;
    assert_int_equal(sulfur_graphics_polygon_triangulate(&desc, &indices, &index_count),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_sprite_mesh_generation(void **state)
{
    (void)state;
    uint8_t pixels[16U * 16U * 4U] = {0};
    for (uint32_t y = 2U; y < 14U; ++y) {
        for (uint32_t x = 2U; x < 14U; ++x) {
            pixels[((size_t)y * 16U + x) * 4U + 3U] = 255U;
        }
    }
    for (uint32_t y = 6U; y < 10U; ++y) {
        for (uint32_t x = 6U; x < 10U; ++x) {
            pixels[((size_t)y * 16U + x) * 4U + 3U] = 0U;
        }
    }
    sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 127U, .max_error = 0.0f,
        .max_vertices = 1000U, .edge_padding = 0.0f,
    };
    struct sulfur_graphics_sprite_mesh mesh = {0};
    uint32_t required = 0U;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(required, 8U);
    assert_int_equal(mesh.vertex_count, 8U);
    assert_int_equal(mesh.index_count, 24U);
    assert_float_equal(triangulated_area(mesh.positions, mesh.indices,
                       mesh.index_count), 128.0, 0.001);
    for (uint32_t i = 0U; i < mesh.vertex_count; ++i) {
        assert_float_equal(mesh.texcoords[(size_t)i * 2U],
                           mesh.positions[(size_t)i * 2U] / 16.0f, 0.0001f);
    }
    sulfur_graphics_sprite_mesh_free(&mesh);
    pixels[((size_t)0U * 16U + 0U) * 4U + 3U] = 255U;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 12U);
    assert_int_equal(mesh.index_count, 30U);
    assert_float_equal(triangulated_area(mesh.positions, mesh.indices,
                       mesh.index_count), 129.0, 0.001);
    sulfur_graphics_sprite_mesh_free(&mesh);
    pixels[((size_t)0U * 16U + 0U) * 4U + 3U] = 0U;
    settings.max_vertices = 7U;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(required, 8U);
    assert_null(mesh.positions);
    settings.max_vertices = 1000U;
    for (uint32_t y = 2U; y < 14U; ++y) {
        for (uint32_t x = 2U; x < 14U; ++x) {
            pixels[((size_t)y * 16U + x) * 4U + 3U] = 0U;
        }
    }
    pixels[((size_t)3U * 16U + 3U) * 4U + 3U] = 255U;
    pixels[((size_t)12U * 16U + 12U) * 4U + 3U] = 255U;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 8U);
    assert_int_equal(mesh.index_count, 12U);
    sulfur_graphics_sprite_mesh_free(&mesh);
    settings.edge_padding = 1.0f;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_true(triangulated_area(mesh.positions, mesh.indices,
                mesh.index_count) > 2.0);
    sulfur_graphics_sprite_mesh_free(&mesh);
    settings.edge_padding = 0.0f;
    memset(pixels, 0, sizeof(pixels));
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 0U);
    settings.max_error = -1.0f;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(16U, 16U, pixels,
                     &settings, &required, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    uint8_t rounded[64U * 64U * 4U] = {0};
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            int32_t dx = (int32_t)x - 31;
            int32_t dy = (int32_t)y - 31;
            rounded[((size_t)y * 64U + x) * 4U + 3U] =
                dx * dx + dy * dy < 23 * 23 ? 255U : 0U;
        }
    }
    settings.max_error = 5.0f;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(64U, 64U, rounded,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    uint32_t low_vertices = mesh.vertex_count;
    sulfur_graphics_sprite_mesh_free(&mesh);
    settings.max_error = 1.5f;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(64U, 64U, rounded,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    uint32_t medium_vertices = mesh.vertex_count;
    sulfur_graphics_sprite_mesh_free(&mesh);
    settings.max_error = 0.0f;
    assert_int_equal(sulfur_graphics_sprite_mesh_build(64U, 64U, rounded,
                     &settings, &required, &mesh), SULFUR_STATUS_SUCCESS);
    assert_true(low_vertices < medium_vertices);
    assert_true(medium_vertices < mesh.vertex_count);
    sulfur_graphics_sprite_mesh_free(&mesh);
    uint8_t patterns[8U * 8U * 4U] = {0};
    for (uint32_t pattern = 0U; pattern < 20U; ++pattern) {
        uint32_t visible = 0U;
        for (uint32_t y = 0U; y < 8U; ++y) {
            for (uint32_t x = 0U; x < 8U; ++x) {
                bool filled = ((x * 11U + y * 17U + pattern * 13U +
                                x * y * 3U) % 9U) < 4U;
                patterns[((size_t)y * 8U + x) * 4U + 3U] = filled ? 255U : 0U;
                visible += filled;
            }
        }
        sulfur_status generated = sulfur_graphics_sprite_mesh_build(8U, 8U,
            patterns, &settings, &required, &mesh);
        if (generated != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Pattern %u failed with status %u\n", pattern, generated);
        }
        assert_int_equal(generated, SULFUR_STATUS_SUCCESS);
        assert_float_equal(triangulated_area(mesh.positions, mesh.indices,
                           mesh.index_count), (double)visible, 0.001);
        sulfur_graphics_sprite_mesh_free(&mesh);
    }
}

static void test_general_text_and_fonts(void **state)
{
    (void)state;
    sulfur_graphics_context context = {0};
    sulfur_graphics_context other_context = {0};
    sulfur_graphics_font *font = NULL;
    const uint8_t invalid_ttf[] = {0U, 1U, 2U, 3U, 4U, 5U};

    assert_int_equal(sulfur_graphics_font_create(NULL, invalid_ttf,
        sizeof(invalid_ttf), &font), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_font_create(&context, NULL,
        sizeof(invalid_ttf), &font), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_font_create(&context, invalid_ttf, 0U, &font),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_font_create(&context, invalid_ttf,
        sizeof(invalid_ttf), &font), SULFUR_STATUS_UNSUPPORTED);
    assert_null(font);
    assert_int_equal(sulfur_graphics_font_destroy(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_get_default_font(NULL, &font),
        SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_graphics_font *default_font = NULL;
    sulfur_status default_status = sulfur_graphics_get_default_font(&context,
                                                                    &default_font);
    if (default_status == SULFUR_STATUS_UNSUPPORTED) {
        return;
    }
    assert_int_equal(default_status, SULFUR_STATUS_SUCCESS);
    assert_non_null(default_font);
    assert_int_equal(sulfur_graphics_font_destroy(default_font),
        SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_graphics_font_create(&context, default_font->native->data,
        default_font->native->size, &font), SULFUR_STATUS_SUCCESS);
    assert_non_null(font);
    assert_int_equal(context.font_count, 1U);

    sulfur_graphics_font_metrics metrics_small = {0};
    sulfur_graphics_font_metrics metrics_large = {0};
    assert_int_equal(sulfur_graphics_font_get_metrics(font, 0.0f, &metrics_small),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_font_get_metrics(font, 16.0f, &metrics_small),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_font_get_metrics(font, 32.0f, &metrics_large),
        SULFUR_STATUS_SUCCESS);
    assert_true(metrics_small.ascent > 0.0f);
    assert_true(metrics_small.line_height > 0.0f);
    assert_float_equal(metrics_large.line_height, metrics_small.line_height * 2.0f,
        0.01);

    bool supported = false;
    assert_int_equal(sulfur_graphics_font_has_glyph(font, 'A', &supported),
        SULFUR_STATUS_SUCCESS);
    assert_true(supported);
    assert_int_equal(sulfur_graphics_font_has_glyph(font, 0x1F600U, &supported),
        SULFUR_STATUS_SUCCESS);
    assert_false(supported);
    assert_int_equal(sulfur_graphics_font_has_glyph(font, 0xD800U, &supported),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_font_has_glyph(font, 0x110000U, &supported),
        SULFUR_STATUS_INVALID_ARGUMENT);

    float width_empty = -1.0f;
    float width_16 = 0.0f;
    float width_32 = 0.0f;
    float width_utf8 = 0.0f;
    float width_q = 0.0f;
    float width_invalid_utf8 = 0.0f;
    assert_int_equal(sulfur_graphics_font_measure(font, "", 16.0f, &width_empty),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(width_empty, 0.0f, 0.0001);
    assert_int_equal(sulfur_graphics_font_measure(font, "Sulfur", 16.0f, &width_16),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_font_measure(font, "Sulfur", 32.0f, &width_32),
        SULFUR_STATUS_SUCCESS);
    assert_true(width_16 > 0.0f);
    assert_float_equal(width_32, width_16 * 2.0f, 0.01);
    assert_int_equal(sulfur_graphics_font_measure(font, "Caf\xC3\xA9", 20.0f,
        &width_utf8), SULFUR_STATUS_SUCCESS);
    assert_true(width_utf8 > 0.0f);
    assert_int_equal(sulfur_graphics_font_measure(font, "?", 20.0f, &width_q),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_font_measure(font, "\xFF", 20.0f,
        &width_invalid_utf8), SULFUR_STATUS_SUCCESS);
    assert_float_equal(width_invalid_utf8, width_q, 0.001);

    sulfur_graphics_target target = {
        .context = &context,
        .width = 400U,
        .height = 300U,
        .scale = 1U,
        .pane_size = {400.0f, 300.0f},
        .clip = {0.0f, 0.0f, 400.0f, 300.0f},
        .pane_clip = {0.0f, 0.0f, 400.0f, 300.0f},
        .mapping = sulfur_mat4f_identity(),
        .frame_active = true,
    };
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    assert_int_equal(sulfur_graphics_draw_font_text(&target, font, "A", 100.0f,
        120.0f, 24.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT, white),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitive_count, 1U);
    float left_min_x = target.primitives[0].bounds[0];

    float width_a = 0.0f;
    assert_int_equal(sulfur_graphics_font_measure(font, "A", 24.0f, &width_a),
        SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_graphics_draw_font_text(&target, font, "A", 100.0f,
        120.0f, 24.0f, 0.0f, SULFUR_GRAPHICS_TEXT_CENTER, white),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitive_count, 2U);
    assert_float_equal(target.primitives[1].bounds[0],
        left_min_x - width_a * 0.5f, 0.05);

    assert_int_equal(sulfur_graphics_draw_font_text(&target, font, "A", 100.0f,
        120.0f, 24.0f, 0.0f, SULFUR_GRAPHICS_TEXT_RIGHT, white),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitive_count, 3U);
    assert_float_equal(target.primitives[2].bounds[0],
        left_min_x - width_a, 0.05);

    assert_non_null(font->native->glyph_cache);
    size_t cached_entries = 0U;
    for (uint32_t i = 0U; i < font->native->glyph_count; ++i) {
        if (font->native->glyph_cache[i] != NULL) {
            ++cached_entries;
        }
    }
    assert_int_equal(cached_entries, 1U);

    assert_int_equal(sulfur_graphics_set_mapping(&target,
        sulfur_transform_rotate_z_f32(1.5707963f)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_font_text(&target, font, "AA", 100.0f,
        120.0f, 24.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT,
        (sulfur_graphics_color){0.4f, 0.6f, 0.8f, 0.5f}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(target.primitive_count, 5U);
    assert_float_equal(target.primitives[3].color[3], 0.5f, 0.001);

    bool heart = false;
    assert_int_equal(sulfur_graphics_font_has_glyph(font, 0x2764U, &heart), SULFUR_STATUS_SUCCESS);
    const size_t primitives_before_symbols = target.primitive_count;
    assert_int_equal(sulfur_graphics_draw_font_text(&target, font, "\xE2\x9D\xA4\xE2\x99\xBB",
        10.0f, 40.0f, 24.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT, white), SULFUR_STATUS_SUCCESS);
    assert_true(target.primitive_count > primitives_before_symbols);
    if (!heart) {
        assert_non_null(context.symbol_font.native);
        bool symbol_heart = false;
        bool symbol_recycle = false;
        assert_int_equal(sulfur_graphics_font_has_glyph(&context.symbol_font, 0x2764U, &symbol_heart),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_font_has_glyph(&context.symbol_font, 0x267BU, &symbol_recycle),
            SULFUR_STATUS_SUCCESS);
        assert_true(symbol_heart);
        assert_true(symbol_recycle);
        size_t primary_cached = 0U;
        for (uint32_t i = 0U; i < font->native->glyph_count; ++i) {
            if (font->native->glyph_cache[i] != NULL) {
                ++primary_cached;
            }
        }
        assert_int_equal(primary_cached, 1U);
    }

    sulfur_graphics_font *other_font = NULL;
    assert_int_equal(sulfur_graphics_font_create(&other_context, default_font->native->data,
        default_font->native->size, &other_font), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_font_text(&target, other_font, "X",
        10.0f, 20.0f, 16.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT, white),
        SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_graphics_set_text_preferences(&context, &other_font, 1, true),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_set_text_preferences(&context, &font, 1, true), SULFUR_STATUS_SUCCESS);
    const char *mixed = "Caf\u00e9 \u4e2d\u6587 \u0633\u0644\u0627\u0645 123";
    float mixed_width;
    assert_int_equal(sulfur_graphics_font_measure(default_font, mixed, 20, &mixed_width), SULFUR_STATUS_SUCCESS);
    assert_true(mixed_width > 0);
    target.primitive_count = target.edge_count = 0;
    assert_int_equal(sulfur_graphics_draw_font_text(&target, default_font, mixed, 0, 30, 20,
        mixed_width, SULFUR_GRAPHICS_TEXT_LEFT, white), SULFUR_STATUS_SUCCESS);
    assert_true(target.primitive_count >= 10);
    assert_int_equal(sulfur_graphics_set_text_preferences(&context, NULL, 0, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_font_destroy(other_font), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_font_destroy(font), SULFUR_STATUS_SUCCESS);
    assert_int_equal(context.font_count, 0U);
    free(target.primitives);
    free(target.edges);
    sulfur_graphics_font_release(&context.symbol_font);
    sulfur_graphics_font_release(&context.font);
}

static void test_shadow_projection_and_regions(void **state)
{
    (void)state;
    sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_POINT, .position = {1, 2, 3},
        .range = 10, .shadow_near = .2f, .shadow_view_count = 5, .shadow_resolution = 32};
    sulfur_graphics_shadow_view views[6] = {0};
    assert_int_equal(sulfur_graphics_light_validate(&light), SULFUR_STATUS_INVALID_ARGUMENT);
    light.shadow_view_count = 6;
    light.shadow_filter_radius = 9;
    assert_int_equal(sulfur_graphics_light_validate(&light), SULFUR_STATUS_INVALID_ARGUMENT);
    light.shadow_filter_radius = 2;
    assert_int_equal(sulfur_graphics_shadow_views(&light, NULL, NULL, views, 6), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f axes[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (size_t i = 0; i < 6U; ++i) {
        const sulfur_mat4f matrix = sulfur_transform_compose_f32(views[i].projection, views[i].view);
        sulfur_vec3f projected;
        const sulfur_vec3f position = sulfur_vec3f_add(light.position, sulfur_vec3f_scale(axes[i], 2.f));
        assert_int_equal(sulfur_transform_point_f32(matrix, position, &projected), SULFUR_STATUS_SUCCESS);
        assert_float_equal(projected.x, 0.f, .00001f);
        assert_float_equal(projected.y, 0.f, .00001f);
        assert_true(projected.z > 0.f && projected.z < 1.f);
    }
    assert_int_equal(sulfur_graphics_shadow_pack(96, 32, views, 6), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(views[4].region.x, 0);
    assert_int_equal(sulfur_graphics_shadow_pack(96, 64, views, 6), SULFUR_STATUS_SUCCESS);
    assert_int_equal(views[4].region.x, 32);
    assert_int_equal(views[4].region.y, 32);

    sulfur_graphics_shadow_camera camera = {.view = sulfur_mat4f_identity(), .near_plane = .5f,
        .far_plane = 16.f, .split_balance = .5f, .transition_fraction = .2f};
    assert_int_equal(sulfur_transform_perspective_f32(.9f, 1.5f, .5f, 16.f, &camera.projection), SULFUR_STATUS_SUCCESS);
    light = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .direction = {0, 0, -1},
        .shadow_view_count = 2, .shadow_resolution = 128, .shadow_distance = 12.f};
    assert_int_equal(sulfur_graphics_shadow_views(&light, &camera, NULL, views, 2), SULFUR_STATUS_SUCCESS);
    assert_float_equal(views[0].split_near, .5f, .00001f);
    assert_float_equal(views[0].split_far, views[1].split_near, .00001f);
    assert_float_equal(views[1].split_far, 12.f, .00001f);
    assert_true(views[0].transition > 0.f);
    const float original_x = views[0].view.m[3];
    camera.view = sulfur_transform_translation_f32((sulfur_vec3f){.0001f, 0, 0});
    assert_int_equal(sulfur_graphics_shadow_views(&light, &camera, NULL, views, 2), SULFUR_STATUS_SUCCESS);
    assert_float_equal(views[0].view.m[3], original_x, .00001f);
    const float splits[] = {4.f, 10.f};
    camera.cascade_splits = splits;
    views[0].region.width = 64U;
    assert_int_equal(sulfur_graphics_shadow_views(&light, &camera, NULL, views, 2), SULFUR_STATUS_SUCCESS);
    assert_float_equal(views[0].split_far, 4.f, .00001f);
    assert_float_equal(views[1].split_far, 10.f, .00001f);
    assert_int_equal(views[0].region.width, 64U);
}

static sulfur_layout_size fixed(double value)
{
    return (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, value};
}

static void assert_layout(sulfur_pane *pane, double x, double y, double w, double h)
{
    sulfur_layout_rect bounds;
    assert_int_equal(sulfur_pane_get_layout_bounds(pane, &bounds, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(bounds.x - x) < 1e-8);
    assert_true(fabs(bounds.y - y) < 1e-8);
    assert_true(fabs(bounds.width - w) < 1e-8);
    assert_true(fabs(bounds.height - h) < 1e-8);
}

static void test_pane_layout_allocation(void **state)
{
    (void)state;
    sulfur_pane *root = NULL, *first = NULL, *second = NULL;
    assert_int_equal(sulfur_pane_create_detached(&root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&second), SULFUR_STATUS_SUCCESS);
    sulfur_pane_layout row = {.mode = SULFUR_PANE_LAYOUT_ROW, .gap = 20,
        .vertical = SULFUR_LAYOUT_MIDDLE, .padding = {19, 5, 19, 5}, .border = {1, 5, 1, 5}};
    assert_int_equal(sulfur_pane_set_layout(root, &row), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item half = {.width = {SULFUR_LAYOUT_SIZE_PERCENT, 50}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 30}};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &half), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1, &half), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(first, root, 0, &half), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 1000, 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 20, 35, 470, 30);
    assert_layout(second, 510, 35, 470, 30);

    sulfur_pane_layout constrained = {.max_width = 200, .margin = {5, 0, 5, 0}, .min_width = 70};
    assert_int_equal(sulfur_pane_set_layout(first, &constrained), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item fill = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 0}};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &fill), SULFUR_STATUS_SUCCESS);
    fill.width.value = 2;
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1, &fill), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 25, 50, 200, 0);
    assert_layout(second, 250, 50, 730, 0);

    sulfur_layout_item shrink = {.width = {SULFUR_LAYOUT_SIZE_FIXED, 190}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 30}, .shrink = 1};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &shrink), SULFUR_STATUS_SUCCESS);
    shrink.width.value = 200;
    shrink.shrink = 0;
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1, &shrink), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 300, 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 25, 35, 70, 30);
    assert_layout(second, 120, 35, 200, 30);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 600, 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 25, 35, 190, 30);

    row.wrap = true;
    row.line_gap = 6;
    assert_int_equal(sulfur_pane_set_layout(root, &row), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 300, 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 25, 10, 190, 30);
    assert_layout(second, 20, 46, 200, 30);
    assert_int_equal(sulfur_pane_set_visible(first, false), SULFUR_STATUS_SUCCESS);
    assert_layout(second, 20, 10, 200, 30);
    assert_int_equal(sulfur_pane_set_visible(first, true), SULFUR_STATUS_SUCCESS);
    half.width.value = 80;
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &half), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, second, 1, &half), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(second, &(sulfur_pane_layout){.max_width = 30}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 280, 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(first, 25, 10, 168, 30);
    assert_layout(second, 218, 10, 30, 30);
    assert_int_equal(sulfur_pane_set_layout(second, &(sulfur_pane_layout){.min_width = 200}),
        SULFUR_STATUS_SUCCESS);
    assert_layout(second, 20, 46, 200, 30);
    const sulfur_layout_item invalid = {.width = {SULFUR_LAYOUT_SIZE_PERCENT, INFINITY}};
    assert_int_equal(sulfur_pane_insert_pane(root, first, 0, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_ptr_equal(sulfur_pane_get_parent(first), root);
    sulfur_pane_destroy(root);
    assert_null(sulfur_pane_get_parent(first));
    assert_null(sulfur_pane_get_parent(second));
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
}

static void test_pane_layout_nested_scroll(void **state)
{
    (void)state;
    sulfur_pane *root = NULL, *header = NULL, *body = NULL, *footer = NULL, *child = NULL;
    sulfur_pane **panes[] = {&root, &header, &body, &footer, &child};
    for (size_t i = 0; i < sizeof panes / sizeof panes[0]; ++i) {
        assert_int_equal(sulfur_pane_create_detached(panes[i]), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X, .gap = 2}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(body, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .overflow = SULFUR_LAYOUT_SCROLL,
        .padding = {2, 3, 4, 5}, .border = {1, 1, 1, 1}}), SULFUR_STATUS_SUCCESS);
    sulfur_layout_item item = {.height = fixed(12)};
    assert_int_equal(sulfur_pane_insert_pane(root, header, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, footer, 1, &item), SULFUR_STATUS_SUCCESS);
    item.height = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1};
    assert_int_equal(sulfur_pane_insert_pane(root, body, 1, &item), SULFUR_STATUS_SUCCESS);
    item.height = fixed(180);
    item.width = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_PERCENT, 50};
    assert_int_equal(sulfur_pane_insert_pane(body, child, 0, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){.width = 123, .height = 100}), SULFUR_STATUS_SUCCESS);
    assert_layout(header, 0, 0, 123, 12);
    assert_layout(body, 0, 14, 123, 72);
    assert_layout(footer, 0, 88, 123, 12);
    assert_layout(child, 3, 18, 57.5, 180);
    assert_int_equal(sulfur_pane_set_scroll(body, 0, 25), SULFUR_STATUS_SUCCESS);
    assert_layout(child, 3, -7, 57.5, 180);
    assert_layout(footer, 0, 88, 123, 12);
    sulfur_pane_scroll scroll;
    assert_int_equal(sulfur_pane_get_scroll(body, &scroll), SULFUR_STATUS_SUCCESS);
    assert_true(scroll.max_y == 118);
    assert_false(sulfur_pane_layout_contains(child, 5, 17));
    assert_true(sulfur_pane_layout_contains(child, 5, 18));
    bool handled = true;
    assert_int_equal(sulfur_pane_scroll_at(root, 5, 17, 0, 20, &handled), SULFUR_STATUS_SUCCESS);
    assert_false(handled);
    assert_int_equal(sulfur_pane_scroll_at(root, 5, 18, 0, 20, &handled), SULFUR_STATUS_SUCCESS);
    assert_true(handled);
    assert_layout(child, 3, -27, 57.5, 180);
    assert_int_equal(sulfur_pane_insert_pane(root, child, 3, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_child_count(body), 0U);
    for (size_t i = 0; i < sizeof panes / sizeof panes[0]; ++i) {
        sulfur_pane_destroy(*panes[i]);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_defaults_and_invalid_arguments),
        cmocka_unit_test(test_pane_layout_allocation),
        cmocka_unit_test(test_pane_layout_nested_scroll),
        cmocka_unit_test(test_close_keeps_queued_window_alive),
        cmocka_unit_test(test_native_draw_order),
        cmocka_unit_test(test_pane_geometry_and_lifecycle),
        cmocka_unit_test(test_panes_keep_window_ownership),
        cmocka_unit_test(test_pane_render_bounds),
        cmocka_unit_test(test_coordinate_mapping),
        cmocka_unit_test(test_textured_draw_resources),
        cmocka_unit_test(test_direct_pane_command_reuse),
        cmocka_unit_test(test_material_defaults_and_validation),
        cmocka_unit_test(test_pbr_validation),
        cmocka_unit_test(test_native_material_sampling),
        cmocka_unit_test(test_shadow_projection_and_regions),
        cmocka_unit_test(test_spotlight_validation),
        cmocka_unit_test(test_retained_material_snapshot),
        cmocka_unit_test(test_pane_texture_invalidation),
        cmocka_unit_test(test_virtual_pane_contracts_and_feedback_loops),
        cmocka_unit_test(test_hybrid_retention_policy),
        cmocka_unit_test(test_polygon_triangulation),
        cmocka_unit_test(test_sprite_mesh_generation),
        cmocka_unit_test(test_general_text_and_fonts),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
