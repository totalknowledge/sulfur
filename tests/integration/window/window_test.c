#define _POSIX_C_SOURCE 200809L

#include <sulfur/math/arithmetic.h>
#include <sulfur/format/image.h>
#include <sulfur/graphics.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <threads.h>
#include <time.h>

static sulfur_status wait_for_maximized(sulfur_window_context *context,
                                        sulfur_window *window, bool expected,
                                        bool *reached)
{
    *reached = false;
    const struct timespec delay = {.tv_nsec = 10000000L};
    for (uint32_t attempt = 0U; attempt < 200U; ++attempt) {
        sulfur_status status = sulfur_window_poll_events(context);
        sulfur_window_information actual = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_information(window, &actual);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (actual.maximized == expected) {
            *reached = true;
            return SULFUR_STATUS_SUCCESS;
        }
        (void)thrd_sleep(&delay, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wait_for_decoration_state(sulfur_event_loop *loop, sulfur_window *window,
    bool maximized, bool fullscreen)
{
    for (uint32_t attempt = 0; attempt < 100; ++attempt) {
        sulfur_window_information info;
        sulfur_status status = sulfur_window_get_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS ||
            (info.maximized == maximized && info.fullscreen == fullscreen)) {
            return status;
        }
        status = sulfur_event_loop_wait_timeout(loop, 20000000U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_dispatch(loop, 0U, NULL);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

static sulfur_status test_application_icon(sulfur_event_loop *loop, sulfur_window *window)
{
    const uint8_t pixels[] = {255, 90, 30, 128, 0, 120, 255, 255};
    const sulfur_image_information info = {
        .width = 2, .height = 1, .stride = sizeof(pixels), .byte_count = sizeof(pixels),
        .pixel_format = SULFUR_IMAGE_RGBA8, .color_encoding = SULFUR_IMAGE_COLOR_SRGB,
    };
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_image_create(&info, pixels, NULL, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_application_icon(window, image);
    }
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        sulfur_image_destroy(image);
        status = sulfur_window_set_application_icon(window, NULL);
        return status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_STATUS_SUCCESS : status;
    }
    for (unsigned frame = 0; status == SULFUR_STATUS_SUCCESS && frame < 3; ++frame) {
        if (frame == 1) {
            status = sulfur_window_set_application_icon(window, image);
            sulfur_image_destroy(image);
            image = NULL;
        } else if (frame == 2) {
            status = sulfur_window_set_application_icon(window, NULL);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_frame_begin(window, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target, (sulfur_graphics_color){.blue = .25f, .alpha = 1.f});
            const sulfur_status end = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_poll(loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    }
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Wayland application icon set, replaced, and cleared");
    }
    return status;
}

static sulfur_status paint_resized_window(sulfur_event_loop *loop, sulfur_window *window,
    sulfur_graphics_target **content)
{
    sulfur_pane *pane = NULL;
    sulfur_window_information info;
    sulfur_layout_rect bounds;
    sulfur_status status = sulfur_window_get_information(window, &info);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_default_pane(window, &pane);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_layout_bounds(pane, &bounds, NULL);
    if (status == SULFUR_STATUS_SUCCESS &&
        (bounds.width != info.logical_width || bounds.height != info.logical_height)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    bool presented = false;
    for (uint32_t attempt = 0U; status == SULFUR_STATUS_SUCCESS && !presented && attempt < 20U; ++attempt) {
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window, &target);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (*content != NULL && *content != target) return SULFUR_STATUS_INITIALIZATION_FAILED;
        *content = target;
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.blue = .25f, .alpha = 1.f});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)bounds.width - 96.f,
                (float)bounds.height - 56.f, 80.f, 40.f, 8.f, (sulfur_graphics_color){1.f, 0.f, 0.f, 1.f});
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_frame_present(window, &presented);
        if (status == SULFUR_STATUS_SUCCESS && !presented) {
            status = sulfur_event_loop_wait_timeout(loop, 16000000U);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !presented) return SULFUR_STATUS_INITIALIZATION_FAILED;
    return status;
}

static sulfur_status test_runtime_size(sulfur_window_context *context, sulfur_event_loop *loop,
    sulfur_window *window)
{
    sulfur_window_display_information display;
    size_t display_count = sulfur_window_display_count(context);
    uint64_t display_id = 0U;
    for (size_t index = 0U; index < display_count; ++index) {
        sulfur_status status = sulfur_window_get_display(context, index, &display);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (display.id == 0U || display.scale == 0U) return SULFUR_STATUS_INITIALIZATION_FAILED;
        display_id = display.id;
    }
    if (sulfur_window_get_display(context, display_count, &display) != SULFUR_STATUS_INVALID_RANGE ||
        sulfur_window_set_fullscreen_display(window, UINT64_MAX) != SULFUR_STATUS_INVALID_RANGE ||
        sulfur_window_request_size(window, 0U, 320U) != SULFUR_STATUS_INVALID_RANGE ||
        sulfur_window_request_size(window, 100U, 320U) != SULFUR_STATUS_INVALID_RANGE) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_pane *pane = NULL;
    sulfur_status status = sulfur_window_get_default_pane(window, &pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(pane, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_resizable(window, false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_request_size(window, 480U, 320U);
    sulfur_graphics_target *content = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = paint_resized_window(loop, window, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_wait_timeout(loop, 16000000U);
    sulfur_window_information actual;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window, &actual);
    if (status == SULFUR_STATUS_SUCCESS && (actual.logical_width != 480U || actual.logical_height != 320U)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_resizable(window, true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_fullscreen_display(window, display_id);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_fullscreen(window, true);
    if (status == SULFUR_STATUS_SUCCESS) status = wait_for_decoration_state(loop, window, false, true);
    if (status == SULFUR_STATUS_SUCCESS) status = paint_resized_window(loop, window, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_request_size(window, 560U, 380U);
    sulfur_window_information requested;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_requested_information(window, &requested);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window, &actual);
    if (status == SULFUR_STATUS_SUCCESS &&
        (requested.logical_width != 560U || requested.logical_height != 380U || !actual.fullscreen)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_size_limits(window, 360U, 260U, 540U, 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_fullscreen(window, false);
    if (status == SULFUR_STATUS_SUCCESS) status = wait_for_decoration_state(loop, window, false, false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window, &actual);
    if (status == SULFUR_STATUS_SUCCESS && (actual.logical_width != 540U || actual.logical_height != 380U)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = paint_resized_window(loop, window, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_set_fullscreen_display(window, 0U);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Runtime sizing, fullscreen resize and restore, and display selection (%zu outputs) exercised\n",
            display_count);
    }
    return status;
}

static sulfur_status test_presentation_preferences(sulfur_event_loop *loop, sulfur_window *window)
{
    sulfur_graphics_presentation_information info;
    sulfur_status status = sulfur_window_get_presentation_information(window, &info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (info.requested != SULFUR_PRESENTATION_VSYNC ||
        info.effective != SULFUR_PRESENTATION_QUEUED || info.change_pending) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const sulfur_graphics_presentation_preference preferences[] = {
        SULFUR_PRESENTATION_LOW_LATENCY, SULFUR_PRESENTATION_ALLOW_TEARING, SULFUR_PRESENTATION_VSYNC,
    };
    sulfur_graphics_target *content = NULL;
    for (size_t i = 0U; i < sizeof preferences / sizeof preferences[0]; ++i) {
        sulfur_graphics_presentation_preference requested = preferences[i];
        sulfur_graphics_presentation_mode previous = info.effective;
        status = sulfur_window_set_presentation_preference(window, requested);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_presentation_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (info.requested != requested || !info.change_pending || info.effective != previous) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        status = paint_resized_window(loop, window, &content);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_presentation_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (info.requested != requested || info.change_pending ||
            info.effective == SULFUR_PRESENTATION_UNCONFIGURED ||
            (requested == SULFUR_PRESENTATION_VSYNC && info.effective != SULFUR_PRESENTATION_QUEUED) ||
            (requested == SULFUR_PRESENTATION_LOW_LATENCY && info.effective == SULFUR_PRESENTATION_IMMEDIATE)) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sulfur_graphics_presentation_information target_info;
        status = sulfur_graphics_target_get_presentation_information(content, &target_info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (target_info.requested != requested || target_info.effective != info.effective ||
            target_info.change_pending) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        printf("Presentation preference %d selected mode %d\n", (int)requested, (int)info.effective);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status present_paced_frames(sulfur_event_loop *loop, sulfur_window *window,
    uint32_t frames, uint64_t *elapsed)
{
    struct timespec start;
    struct timespec end = {0};
    sulfur_status status = timespec_get(&start, TIME_UTC) == TIME_UTC
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
    uint32_t presented_frames = 0U;
    for (uint32_t attempt = 0U; status == SULFUR_STATUS_SUCCESS && presented_frames < frames &&
         attempt < frames * 4U; ++attempt) {
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float shade = (float)(attempt % 8U) / 8.f;
            status = sulfur_graphics_clear(target, (sulfur_graphics_color){shade, .2f, .4f, 1.f});
            bool presented = false;
            const sulfur_status end_status = sulfur_window_frame_present(window, &presented);
            if (status == SULFUR_STATUS_SUCCESS) status = end_status;
            presented_frames += presented ? 1U : 0U;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_poll(loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && presented_frames != frames) return SULFUR_STATUS_INITIALIZATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS && timespec_get(&end, TIME_UTC) != TIME_UTC) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    *elapsed = (uint64_t)(end.tv_sec - start.tv_sec) * 1000000000U + (uint64_t)end.tv_nsec - (uint64_t)start.tv_nsec;
    return status;
}

static sulfur_status test_fullscreen_presentation_pacing(sulfur_window_context *context,
    sulfur_event_loop *loop, sulfur_window *window)
{
    uint32_t refresh_millihz = 0U;
    for (size_t index = 0U; index < sulfur_window_display_count(context); ++index) {
        sulfur_window_display_information display;
        sulfur_status status = sulfur_window_get_display(context, index, &display);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (display.refresh_millihz > refresh_millihz) refresh_millihz = display.refresh_millihz;
    }
    const struct {
        bool fullscreen;
        bool maximized;
        const char *name;
    } phases[] = {
        {false, false, "windowed"}, {true, false, "fullscreen"}, {false, false, "restored"},
        {false, true, "maximized"}, {false, false, "unmaximized"}, {true, false, "fullscreen again"},
        {false, false, "restored again"},
    };
    const uint32_t frames = 30U;
    sulfur_graphics_target *content = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof phases / sizeof phases[0]; ++i) {
        sulfur_window_information info;
        status = sulfur_window_get_information(window, &info);
        if (status == SULFUR_STATUS_SUCCESS && info.fullscreen != phases[i].fullscreen) {
            status = sulfur_window_set_fullscreen(window, phases[i].fullscreen);
        }
        if (status == SULFUR_STATUS_SUCCESS && info.maximized != phases[i].maximized) {
            status = sulfur_window_set_maximized(window, phases[i].maximized);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = wait_for_decoration_state(loop, window, phases[i].maximized, phases[i].fullscreen);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = paint_resized_window(loop, window, &content);
        uint64_t elapsed = 0U;
        if (status == SULFUR_STATUS_SUCCESS) status = present_paced_frames(loop, window, frames, &elapsed);
        sulfur_graphics_presentation_information presentation;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_presentation_information(window, &presentation);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (presentation.requested != SULFUR_PRESENTATION_VSYNC ||
            presentation.effective != SULFUR_PRESENTATION_QUEUED || presentation.change_pending ||
            info.framebuffer_width != info.logical_width * info.display_scale ||
            info.framebuffer_height != info.logical_height * info.display_scale) {
            fprintf(stderr, "%s presentation is inconsistent\n", phases[i].name);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        const uint64_t minimum = refresh_millihz == 0U ? 0U
            : (uint64_t)(frames - 2U) * 750000000000U / refresh_millihz;
        if (elapsed < minimum) {
            fprintf(stderr, "%s presented %u VSync frames in %.1f ms, expected at least %.1f ms\n",
                phases[i].name, frames, (double)elapsed / 1e6, (double)minimum / 1e6);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        printf("%s presented %u VSync frames in %.1f ms\n", phases[i].name, frames, (double)elapsed / 1e6);
    }
    return status;
}

static sulfur_status test_decoration_modes(sulfur_window_context *context)
{
#ifdef _WIN32
    const sulfur_window_decoration_mode modes[] = {SULFUR_WINDOW_DECORATION_NONE,
        SULFUR_WINDOW_DECORATION_AUTO, SULFUR_WINDOW_DECORATION_AUTO};
#else
    const sulfur_window_decoration_mode modes[] = {SULFUR_WINDOW_DECORATION_NONE,
        SULFUR_WINDOW_DECORATION_SULFUR, SULFUR_WINDOW_DECORATION_LIBDECOR};
#endif
    sulfur_window *windows[sizeof modes / sizeof modes[0]] = {0};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(context, loop);
    }
    const bool attached = status == SULFUR_STATUS_SUCCESS;
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.width = 640U;
    config.height = 440U;
    config.min_width = 360U;
    config.min_height = 260U;
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof modes / sizeof modes[0]; ++i) {
        config.decoration_mode = modes[i];
        config.maximized = i == 2;
        status = sulfur_window_create(context, &config, &windows[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = test_application_icon(loop, windows[i]);
        }
        sulfur_window_information actual, requested;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_requested_information(windows[i], &requested);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_information(windows[i], &actual);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (requested.decoration_mode != modes[i] ||
             actual.framebuffer_width != actual.logical_width * actual.display_scale ||
             actual.framebuffer_height != actual.logical_height * actual.display_scale)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
#ifdef _WIN32
        if (status == SULFUR_STATUS_SUCCESS &&
            actual.decoration_provider != (i == 0 ? SULFUR_WINDOW_DECORATION_PROVIDER_NONE :
                                                    SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
#else
        if (status == SULFUR_STATUS_SUCCESS && modes[i] == SULFUR_WINDOW_DECORATION_LIBDECOR) {
            if (!actual.decorated ||
                (actual.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_LIBDECOR &&
                 actual.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR &&
                 actual.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_SULFUR) ||
                (getenv("SULFUR_TEST_REQUIRE_LIBDECOR") != NULL &&
                 actual.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_LIBDECOR)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            } else {
                printf("Native request selected decoration provider %d\n", (int)actual.decoration_provider);
            }
        }
#endif
        /* The maximized window would cover this one, and compositors hold back frames of covered windows. */
        if (i == 1) {
            if (status == SULFUR_STATUS_SUCCESS) {
                status = test_runtime_size(context, loop, windows[i]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = test_presentation_preferences(loop, windows[i]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = test_fullscreen_presentation_pacing(context, loop, windows[i]);
            }
        }
    }

#ifdef _WIN32
    config.maximized = false;
    const sulfur_window_decoration_mode unsupported[] = {SULFUR_WINDOW_DECORATION_SULFUR, SULFUR_WINDOW_DECORATION_LIBDECOR};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof unsupported / sizeof unsupported[0]; ++i) {
        config.decoration_mode = unsupported[i];
        sulfur_window *rejected = NULL;
        if (sulfur_window_create(context, &config, &rejected) != SULFUR_STATUS_UNSUPPORTED || rejected != NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
#endif
    sulfur_window *native = windows[2];
    bool native_tested = native != NULL;
    if (status == SULFUR_STATUS_SUCCESS && native != NULL) {
        status = wait_for_decoration_state(loop, native, true, false);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_maximized(native, false);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = wait_for_decoration_state(loop, native, false, false);
        }
        const bool fullscreen_states[] = {true, false};
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof fullscreen_states / sizeof fullscreen_states[0]; ++i) {
            status = sulfur_window_set_fullscreen(native, fullscreen_states[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = wait_for_decoration_state(loop, native, false, fullscreen_states[i]);
            }
            bool presented = false;
            for (uint32_t attempt = 0; status == SULFUR_STATUS_SUCCESS && !presented && attempt < 20U; ++attempt) {
                if (attempt != 0U) {
                    status = sulfur_event_loop_wait_timeout(loop, 16000000U);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_event_loop_dispatch(loop, 0U, NULL);
                    }
                }
                sulfur_graphics_target *target = NULL;
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_window_frame_begin(native, &target);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_fill_rect(target, 0, 0, 100, 100, (sulfur_graphics_color){1, 0, 0, 1});
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_window_frame_present(native, &presented);
                }
            }
            if (status == SULFUR_STATUS_SUCCESS && !presented) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_window_fullscreen_capabilities capabilities = {0};
            status = sulfur_window_get_fullscreen_capabilities(context, &capabilities);
            if (status == SULFUR_STATUS_SUCCESS &&
                (!capabilities.borderless_supported || capabilities.exclusive_supported)) {
                fprintf(stderr, "Unexpected fullscreen capabilities: borderless=%d exclusive=%d\n",
                        capabilities.borderless_supported, capabilities.exclusive_supported);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        const sulfur_window_fullscreen_mode fullscreen_modes[] = {
            SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE,
            SULFUR_WINDOW_FULLSCREEN_BORDERLESS,
            SULFUR_WINDOW_FULLSCREEN_WINDOWED,
        };
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof fullscreen_modes / sizeof fullscreen_modes[0]; ++i) {
            const sulfur_window_fullscreen_mode mode = fullscreen_modes[i];
            const bool expect_fullscreen = mode != SULFUR_WINDOW_FULLSCREEN_WINDOWED;
            const bool expect_fallback = mode == SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
            status = sulfur_window_set_fullscreen_mode(native, mode);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = wait_for_decoration_state(loop, native, false, expect_fullscreen);
                if (status != SULFUR_STATUS_SUCCESS) {
                    fprintf(stderr, "Timed out waiting for fullscreen mode %d: %s\n",
                            (int)mode, sulfur_status_string(status));
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_window_information requested = {0};
                sulfur_window_information actual = {0};
                status = sulfur_window_get_requested_information(native, &requested);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_window_get_information(native, &actual);
                }
                const sulfur_window_fullscreen_mode expect_actual = expect_fullscreen
                    ? SULFUR_WINDOW_FULLSCREEN_BORDERLESS
                    : SULFUR_WINDOW_FULLSCREEN_WINDOWED;
                if (status == SULFUR_STATUS_SUCCESS &&
                    (requested.fullscreen_mode != mode ||
                     actual.fullscreen_mode != expect_actual ||
                     actual.exclusive_fullscreen_supported ||
                     actual.exclusive_fullscreen_fallback != expect_fallback)) {
                    fprintf(stderr,
                            "Unexpected fullscreen state for mode %d: req=%d actual=%d supported=%d fallback=%d\n",
                            (int)mode, (int)requested.fullscreen_mode, (int)actual.fullscreen_mode,
                            actual.exclusive_fullscreen_supported, actual.exclusive_fullscreen_fallback);
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS && mode != SULFUR_WINDOW_FULLSCREEN_BORDERLESS) {
                bool presented = false;
                for (uint32_t attempt = 0; status == SULFUR_STATUS_SUCCESS && !presented && attempt < 20U; ++attempt) {
                    if (attempt != 0U) {
                        status = sulfur_event_loop_wait_timeout(loop, 16000000U);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            status = sulfur_event_loop_dispatch(loop, 0U, NULL);
                        }
                    }
                    sulfur_graphics_target *target = NULL;
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_window_frame_begin(native, &target);
                    }
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_graphics_fill_rect(target, 0, 0, 100, 100, (sulfur_graphics_color){0, 1, 0, 1});
                    }
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_window_frame_present(native, &presented);
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS && !presented) {
                    fprintf(stderr, "Failed to present frame for fullscreen mode %d\n", (int)mode);
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_size_limits(native, 370, 270, 1000, 800);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_resizable(native, false);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_resizable(native, true);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_title(native, "Updated libdecor window");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_pane *pane = NULL;
            sulfur_pane_information bounds;
            sulfur_window_information info;
            status = sulfur_window_get_default_pane(native, &pane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_get_information(pane, &bounds);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_information(native, &info);
            }
            if (status == SULFUR_STATUS_SUCCESS &&
                (info.logical_width != bounds.bounds.width || info.logical_height != bounds.bounds.height ||
                 info.min_width != 370U || info.max_height != 800U || !info.resizable)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_request_minimize(native);
        }
#ifdef _WIN32
        const sulfur_status restored = SULFUR_STATUS_SUCCESS;
#else
        const sulfur_status restored = SULFUR_STATUS_UNSUPPORTED;
#endif
        if (status == SULFUR_STATUS_SUCCESS && sulfur_window_request_restore(native) != restored) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && native != NULL) {
        for (uint32_t attempt = 0; attempt < 50U; ++attempt) {
            sulfur_window_information info;
            status = sulfur_window_get_information(native, &info);
            if (status != SULFUR_STATUS_SUCCESS || info.minimized) {
                if (status == SULFUR_STATUS_SUCCESS) {
                    puts("Compositor confirmed window suspension after minimize");
                }
                break;
            }
            status = sulfur_event_loop_wait_timeout(loop, 20000000U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_event_loop_dispatch(loop, 0U, NULL);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
    }
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
        if (windows[i] == NULL) {
            continue;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_target *target = NULL;
            status = sulfur_window_frame_begin(windows[i], &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_request_close(windows[i]);
        }
        sulfur_status cleanup = sulfur_window_destroy_checked(windows[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    if (attached) {
        sulfur_status cleanup = sulfur_window_detach_event_loop(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status == SULFUR_STATUS_SUCCESS && native_tested) {
        puts("Mixed decoration policies, native-request maximize/fullscreen restore, and active-frame cleanup exercised");
    }
    return status;
}

static sulfur_status test_headless_virtual_pane(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *vp1 = NULL;
    sulfur_pane *vp2 = NULL;
    sulfur_pane *child = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp2);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(vp1, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_detached(&child);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(vp1, child, 0, &(sulfur_layout_item){
            .width = {SULFUR_LAYOUT_SIZE_PERCENT, 50}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1}});
    }
    const float quad_pos[] = {0.0f, 0.0f, 128.0f, 0.0f, 128.0f, 128.0f, 0.0f, 128.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    sulfur_graphics_texture *vp1_tex = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(vp1, &vp1_tex);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp1, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_presentation_information presentation;
        if (sulfur_graphics_target_get_presentation_information(target, &presentation) != SULFUR_STATUS_UNSUPPORTED ||
            sulfur_graphics_target_set_presentation_preference(target, SULFUR_PRESENTATION_VSYNC) !=
                SULFUR_STATUS_UNSUPPORTED) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (sulfur_graphics_draw_textured(target, quad, vp1_tex, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, white) != SULFUR_STATUS_INVALID_ARGUMENT) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.15f, 0.25f, 0.45f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 16.0f, 16.0f, 96.0f, 96.0f,
            (sulfur_graphics_color){0.9f, 0.4f, 0.2f, 0.8f});
    }
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(1.0f, 1.0f, 1.0f, 10.0f,
                                                  &projection);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.6f, -0.6f, -3.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial(target, quad, white, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.5f, -0.5f, -2.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial(target, quad,
            (sulfur_graphics_color){0.4f, 0.9f, 0.7f, 1.0f}, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = false,
                .cull = SULFUR_GRAPHICS_CULL_BACK, .clockwise_front = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp2, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.05f, 0.08f, 0.12f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, vp1_tex, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.6f, -0.6f, -3.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial_textured(target, quad, vp1_tex,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = true});
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_pane_set_size(vp1, 64U, 64U) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp2);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_size(vp1, 64U, 64U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_layout_rect bounds;
        status = sulfur_pane_get_layout_bounds(child, &bounds, NULL);
        if (status == SULFUR_STATUS_SUCCESS && (bounds.width != 32 || bounds.height != 64)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp1, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.2f, 0.5f, 0.3f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp1);
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(child);
    sulfur_pane_destroy(vp2);
    sulfur_pane_destroy(vp1);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_headless_polygon_geometry(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *polygon = NULL;
    sulfur_graphics_sprite_geometry *sprite = NULL;
    sulfur_graphics_texture *texture = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    const float positions[] = {
        8.0f, 8.0f, 120.0f, 8.0f, 120.0f, 120.0f, 8.0f, 120.0f,
        40.0f, 40.0f, 40.0f, 88.0f, 88.0f, 88.0f, 88.0f, 40.0f,
    };
    const uint32_t contours[] = {4U, 4U};
    const sulfur_graphics_polygon_description desc = {
        .positions = positions, .contour_vertex_counts = contours,
        .contour_count = 2U, .generate_texcoords = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 128U, 128U, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_polygon_create(graphics, &desc, &polygon);
    }
    uint8_t sprite_pixels[16U * 16U * 4U] = {0};
    for (uint32_t y = 2U; y < 14U; ++y) {
        for (uint32_t x = 2U; x < 14U; ++x) {
            sprite_pixels[((size_t)y * 16U + x) * 4U + 3U] =
                x >= 6U && x < 10U && y >= 6U && y < 10U ? 0U : 255U;
        }
    }
    sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 127U, .max_error = 0.0f,
        .max_vertices = 64U, .edge_padding = 0.0f,
    };
    uint32_t required = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(graphics, 16U, 16U,
            sprite_pixels, &settings, &required, &sprite);
    }
    sulfur_graphics_geometry *borrowed = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    bool regenerated = true;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    settings.max_vertices = 7U;
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U, sprite_pixels,
            &settings, &required, &regenerated) != SULFUR_STATUS_INVALID_RANGE) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_geometry *still_borrowed = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &still_borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (required != 8U || still_borrowed != borrowed)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    settings.max_vertices = 64U;
    sprite_pixels[((size_t)2U * 16U + 2U) * 4U + 3U] = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && !regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS && borrowed == still_borrowed) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    still_borrowed = borrowed;
    settings.edge_padding = 1.0f;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && !regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS && borrowed == still_borrowed) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const uint8_t pixel[] = {255U, 100U, 70U, 255U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 1U, 1U, pixel, &texture);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(target, 128U, 128U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.1f, 0.1f, 0.1f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, polygon, texture, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, borrowed, texture, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(target);
    }
    sulfur_graphics_target_destroy(target);
    if (sprite != NULL) {
        sulfur_status destroyed = sulfur_graphics_sprite_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (polygon != NULL) {
        sulfur_status destroyed = sulfur_graphics_geometry_destroy(polygon);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (graphics != NULL) {
        sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    return status;
}

/* An interface in a window pane is drawn only when it changes, even while it draws nothing. */
static sulfur_status test_interface_pane(sulfur_window *window, sulfur_graphics_context *graphics, bool buffered)
{
    sulfur_pane *pane = NULL;
    sulfur_pane *child = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_pane_create(window, &(sulfur_pane_configuration){
        .bounds = {60, 50, 160U, 90U}, .stacking_order = 3, .visible = true, .buffered = buffered}, &pane);
    if (status == SULFUR_STATUS_SUCCESS && !buffered) {
        status = sulfur_pane_set_retention_override(pane, 0.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &(sulfur_pane_configuration){.bounds = {0, 0, 40U, 40U}}, &child);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&(sulfur_ui_configuration){.events = events, .graphics = graphics,
            .context_id = 1U, .origin_x = 60, .origin_y = 50, .width = 160, .height = 90}, &ui);
    }
    enum { empty, control, hide_pane, show_pane, insert, show_child, move, change_count };
    for (int change = empty; change < change_count && status == SULFUR_STATUS_SUCCESS; ++change) {
        if (change == control) {
            status = sulfur_ui_button_create(ui, &button);
        } else if (change == hide_pane || change == show_pane) {
            status = sulfur_pane_set_visible(pane, change == show_pane);
        } else if (change == insert) {
            status = sulfur_pane_insert_pane(pane, child, 0U, &(sulfur_layout_item){
                .width = {SULFUR_LAYOUT_SIZE_FIXED, 40}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 40}});
        } else if (change == show_child) {
            status = sulfur_pane_set_visible(child, true);
        } else if (change == move) {
            status = sulfur_pane_set_bounds(pane, &(sulfur_window_rect){70, 60, 160U, 90U});
        }
        bool dirty = sulfur_ui_is_dirty(ui);
        unsigned drawn = 0U;
        for (unsigned frame = 0U; frame < 4U && status == SULFUR_STATUS_SUCCESS; ++frame) {
            sulfur_graphics_target *target = NULL;
            bool redrawn = false;
            status = sulfur_window_frame_begin(window, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_render_pane(ui, pane, NULL, NULL, &redrawn);
                drawn += redrawn ? 1U : 0U;
                sulfur_status end = sulfur_window_frame_end(window);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = end;
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (!dirty || drawn != (change == hide_pane ? 0U : 1U))) {
            fprintf(stderr, "Interface change %d (buffered %d): dirty %d, drawn %u times\n",
                change, buffered, dirty, drawn);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_pane_destroy(child);
    sulfur_pane_destroy(pane);
    return status;
}

static sulfur_status test_buffered_pane(sulfur_window *window,
                                        sulfur_graphics_context *graphics, bool layout, bool buffered)
{
    sulfur_pane *pane = NULL;
    sulfur_pane *parent = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *texture = NULL;
    const sulfur_pane_configuration config = {
        .bounds = {80, 75, 120U, 120U},
        .stacking_order = 2, .visible = true, .buffered = buffered,
    };
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    if (status == SULFUR_STATUS_SUCCESS && !buffered) {
        status = sulfur_pane_set_retention_override(pane, 0.0f);
    }
    sulfur_layout_item item = {
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 120}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 120},
    };
    if (status == SULFUR_STATUS_SUCCESS && layout) {
        status = sulfur_pane_create(window, &(sulfur_pane_configuration){
            .bounds = {80, 75, 100, 140}, .visible = true}, &parent);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_pane(parent, pane, 0, &item);
        }
    }
    const float positions[] = {0.0f, 0.0f, 120.0f, 0.0f,
                               120.0f, 120.0f, 0.0f, 120.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f,
                               1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const uint8_t pixels[16] = {
        255U, 0U, 0U, 255U, 0U, 255U, 0U, 128U,
        0U, 0U, 255U, 128U, 255U, 255U, 255U, 0U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 2U, 2U, pixels, &texture);
    }
    sulfur_graphics_target *target = NULL;
    for (uint32_t frame = 0U; frame < 4U && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame == 1U) {
            if (layout) {
                if (buffered) {
                    item.x = 40;
                }
                status = sulfur_pane_set_bounds(parent, &(sulfur_window_rect){80, 75, 220, 140});
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_pane_insert_pane(parent, pane, 0, &item);
                }
            } else {
                sulfur_window_rect bounds = config.bounds;
                bounds.x += 40;
                status = sulfur_pane_set_bounds(pane, &bounds);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_stacking_order(pane, 4);
            }
        }
        if (frame == 2U) {
            status = sulfur_graphics_texture_update(texture,
                (sulfur_graphics_image_region){0U, 0U, 2U, 2U}, pixels);
        }
        if (frame == 3U) {
            if (layout) {
                item.width.value = 140;
                status = sulfur_pane_insert_pane(parent, pane, 0, &item);
            } else {
                sulfur_window_rect bounds = config.bounds;
                bounds.width = 140U;
                status = sulfur_pane_set_bounds(pane, &bounds);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_status reuse = sulfur_pane_frame_reuse(pane);
            if (frame == 1U && buffered) {
                status = reuse;
            } else if (reuse != SULFUR_STATUS_RESOURCE_BUSY) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (frame != 1U || !buffered)) {
            status = sulfur_pane_frame_begin(pane, &target);
            if (status == SULFUR_STATUS_SUCCESS && layout && frame == 0U) {
                float x, y, width, height;
                status = sulfur_graphics_get_clip(target, &x, &y, &width, &height);
                if (status == SULFUR_STATUS_SUCCESS &&
                    (x != 0 || y != 0 || width != (buffered ? 120 : 100) || height != 120)) {
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_clear(target,
                    (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_textured(target, quad, texture,
                    NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                    (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_frame_end(pane);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
    }
    sulfur_pane_render_stats stats = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_render_stats(pane, &stats);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (stats.render_count != (buffered ? 3U : 4U) || stats.reuse_count != (buffered ? 1U : 0U))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_pane_destroy(pane);
    sulfur_pane_destroy(parent);
    if (texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_hybrid_pane(sulfur_window *window,
                                      sulfur_graphics_context *graphics,
                                      sulfur_graphics_geometry *triangle)
{
    sulfur_pane *pane = NULL;
    const sulfur_pane_configuration config = {
        .bounds = {125, 95, 180U, 150U},
        .stacking_order = 5, .visible = true,
    };
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    for (uint32_t mode = 0U; mode < 3U && status == SULFUR_STATUS_SUCCESS; ++mode) {
        status = sulfur_graphics_set_retention_preference(graphics,
            mode == 0U ? 1.0f : 0.0f);
        if (status == SULFUR_STATUS_SUCCESS && mode == 2U) {
            status = sulfur_pane_set_retention_override(pane, 1.0f);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && mode != 0U &&
            sulfur_pane_frame_reuse(pane) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(pane, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
        sulfur_pane_information info = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_information(pane, &info);
        }
        if (status == SULFUR_STATUS_SUCCESS && info.buffered != (mode != 1U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_pane_destroy(pane);
    sulfur_status reset = sulfur_graphics_set_retention_preference(graphics, 0.0f);
    return status == SULFUR_STATUS_SUCCESS ? reset : status;
}

static sulfur_status test_textured_frames(sulfur_window *window,
                                          sulfur_graphics_context *graphics)
{
    uint8_t atlas[64U * 64U * 4U];
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            uint8_t *p = &atlas[((size_t)y * 64U + x) * 4U];
            if (x < 32U && y < 32U) {
                bool light = ((x / 4U) + (y / 4U)) % 2U == 0U;
                p[0] = light ? 255U : 40U;
                p[1] = light ? 200U : 80U;
                p[2] = light ? 90U : 160U;
                p[3] = 255U;
            } else {
                p[0] = (uint8_t)(x * 4U);
                p[1] = (uint8_t)(y * 4U);
                p[2] = 220U;
                p[3] = (x >= 32U && y < 32U) ? 128U : 0U;
            }
        }
    }
    sulfur_graphics_texture *invalid_tex = NULL;
    if (sulfur_graphics_texture_create(graphics, 0U, 64U, atlas, &invalid_tex) !=
            SULFUR_STATUS_INVALID_ARGUMENT || invalid_tex != NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_texture *texture = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_status status = sulfur_graphics_texture_create(graphics, 64U, 64U,
                                                          atlas, &texture);
    const float quad_pos[] = {0.0f, 0.0f, 120.0f, 0.0f, 120.0f, 120.0f, 0.0f, 120.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float tri_pos[] = {160.0f, 120.0f, 220.0f, 0.0f, 280.0f, 120.0f};
    const float tri_uv[] = {0.0f, 1.0f, 0.5f, 0.0f, 1.0f, 1.0f};
    const sulfur_graphics_geometry_description tri_desc = {
        .positions = tri_pos, .position_components = 2U, .vertex_count = 3U,
        .texcoords = tri_uv, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &tri_desc, &triangle);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_color tinted = {0.8f, 0.9f, 1.0f, 0.75f};
    const sulfur_graphics_image_region checker = {0U, 0U, 32U, 32U};
    const sulfur_graphics_image_region sprite = {32U, 0U, 32U, 32U};
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.1f, 0.12f, 0.18f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, &checker,
                                               SULFUR_GRAPHICS_FILTER_NEAREST, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, triangle, texture, &sprite,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, tinted);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (sulfur_graphics_texture_update(texture, sprite, atlas) !=
             SULFUR_STATUS_RESOURCE_BUSY ||
         sulfur_graphics_texture_destroy(texture) !=
             SULFUR_STATUS_RESOURCE_BUSY)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    uint8_t patch[32U * 32U * 4U];
    memset(patch, 200, sizeof(patch));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_update(texture, sprite, patch);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, triangle, texture, &sprite,
                                               SULFUR_GRAPHICS_FILTER_NEAREST, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    if (triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (texture != NULL) {
        sulfur_status destroy_status = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    return status;
}

static sulfur_status test_window_virtual_pane(sulfur_window *window,
                                              sulfur_graphics_context *graphics)
{
    sulfur_pane *vp = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *vp_tex = NULL;
    sulfur_status status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp);
    const float quad_pos[] = {
        -0.8f, -0.8f, 0.8f, -0.8f, 0.8f, 0.8f, -0.8f, 0.8f,
    };
    const float quad_uv[] = {
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
    };
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(vp, &vp_tex);
    }
    sulfur_graphics_target *target = NULL;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.15f, 0.25f, 0.4f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 16.0f, 16.0f, 96.0f, 96.0f,
            (sulfur_graphics_color){0.95f, 0.55f, 0.2f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.09f, 0.12f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, vp_tex, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_image_region sub = {16U, 16U, 96U, 96U};
        status = sulfur_graphics_draw_textured(target, quad, vp_tex, &sub,
                                               SULFUR_GRAPHICS_FILTER_NEAREST,
                                               (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    if (quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_pane_destroy(vp);
    return status;
}

static sulfur_status test_pane_frames(sulfur_window *window,
                                      sulfur_graphics_geometry *triangle,
                                      sulfur_graphics_geometry *indexed)
{
    sulfur_pane *base = NULL;
    sulfur_pane *back = NULL;
    sulfur_pane *front = NULL;
    sulfur_pane *hidden = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_window_get_default_pane(window, &base);
    sulfur_pane_configuration config = {
        .bounds = {.x = 30, .y = 40, .width = 240U, .height = 190U},
        .stacking_order = 1,
        .visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &back);
    }
    config.stacking_order = 2;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &front);
    }
    config.stacking_order = 3;
    config.visible = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &hidden);
    }
    for (uint32_t frame = 0U; frame < 2U && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame != 0U) {
            sulfur_window_rect moved = {.x = 80, .y = 70,
                                         .width = 240U, .height = 190U};
            status = sulfur_pane_set_bounds(front, &moved);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_stacking_order(front, -1);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_visible(hidden, true);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(front, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_target *nested = target;
            if (sulfur_pane_frame_begin(back, &nested) != SULFUR_STATUS_RESOURCE_BUSY ||
                nested != NULL || sulfur_window_frame_end(window) !=
                    SULFUR_STATUS_RESOURCE_BUSY) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 0.9f, .alpha = 0.25f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, 12.0f, 15.0f, 180.0f, 140.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                         .blue = 1.0f, .alpha = 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(front);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(back, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.blue = 0.7f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, indexed,
                (sulfur_graphics_color){.red = 0.8f, .green = 0.4f,
                                         .blue = 0.7f, .alpha = 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(back);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(hidden, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 1.0f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(hidden);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 0.1f, .green = 0.1f,
                                         .blue = 0.1f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(base);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
    }
    sulfur_pane_destroy(hidden);
    sulfur_pane_destroy(front);
    sulfur_pane_destroy(back);
    if (status != SULFUR_STATUS_SUCCESS && target != NULL) {
        (void)sulfur_graphics_end(target);
    }
    return status;
}

static sulfur_status test_headless_text_rendering(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *vp = NULL;
    sulfur_graphics_font *font = NULL;
    sulfur_graphics_texture *tex = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_default_font(graphics, &font);
    }
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        (void)sulfur_graphics_context_destroy(graphics);
        return SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &vp);
    }
    uint8_t rgba[8U * 8U * 4U];
    memset(rgba, 180, sizeof(rgba));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 8U, 8U, rgba, &tex);
    }
    const float quad_pos[] = {10.0f, 10.0f, 310.0f, 10.0f, 310.0f, 190.0f, 10.0f, 190.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    sulfur_graphics_font_metrics metrics = {0};
    float measured = 0.0f;
    bool has_a = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_get_metrics(font, 20.0f, &metrics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_measure(font, "Sulfur Text", 20.0f, &measured);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_has_glyph(font, 'A', &has_a);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (metrics.line_height <= 0.0f || measured <= 0.0f || !has_a)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.10f, 0.14f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, tex, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){0.2f, 0.3f, 0.5f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Sulfur Text",
            20.0f, 50.0f, 20.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Caf\xC3\xA9",
            20.0f, 90.0f, 16.0f, 280.0f, SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){0.9f, 0.8f, 0.4f, 0.7f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(target,
            sulfur_transform_rotate_z_f32(0.15f));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Rotated",
            160.0f, 140.0f, 18.0f, 0.0f, SULFUR_GRAPHICS_TEXT_RIGHT,
            (sulfur_graphics_color){0.4f, 0.9f, 0.6f, 0.9f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp);
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (tex != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(tex);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(vp);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_headless_normals(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *geometries[3] = {0};
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 64U, 64U, &pane);
    }
    const float positions[] = {-.5f, -.5f, .5f, .5f, -.5f, .5f, -.5f, .5f, .5f};
    const float normals[] = {2, 0, 0, 0, 3, 0, 0, 0, 4};
    const float constant[] = {2, 2, 0, 2, 2, 0, 2, 2, 0};
    const uint32_t indices[] = {0U, 1U, 2U};
    sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 3U, .vertex_count = 3U,
        .indices = indices, .index_count = 3U, .topology = SULFUR_GRAPHICS_TRIANGLES,
        .normals = normals,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &geometries[0]);
        desc.normals = constant;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &geometries[1]);
        desc.normals = NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &geometries[2]);
    }
    sulfur_graphics_native_geometry native;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_get_native(geometries[0], &native);
        if (status == SULFUR_STATUS_SUCCESS && (!native.has_normals ||
            native.vertex_stride != SULFUR_GRAPHICS_VERTEX_STRIDE ||
            native.indices == VK_NULL_HANDLE || native.vertices == VK_NULL_HANDLE)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        static const float invalid[][9] = {{0}, {NAN, 0, 1, 0, 0, 1, 0, 0, 1}};
        for (size_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
            sulfur_graphics_geometry *rejected = NULL;
            desc.normals = invalid[i];
            if (sulfur_graphics_geometry_create(graphics, &desc, &rejected) != SULFUR_STATUS_INVALID_ARGUMENT ||
                rejected != NULL) {
                (void)sulfur_graphics_geometry_destroy(rejected);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
        }
    }
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_mat4f singular = sulfur_transform_scale_f32((sulfur_vec3f){1, 0, 1});
    const sulfur_mat4f reflected = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){-.2f, .15f, 0}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_z_f32(SULFUR_MATH_PI_F32 / 2.0f),
            sulfur_transform_scale_f32((sulfur_vec3f){-2, 4, 1})));
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_graphics_target *target = NULL;
        status = sulfur_pane_frame_begin(pane, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
        if (status == SULFUR_STATUS_SUCCESS && i == 0U) {
            if (sulfur_graphics_draw_spatial_normals(target, geometries[2], identity, identity, identity, depth) !=
                SULFUR_STATUS_INVALID_ARGUMENT ||
                sulfur_graphics_draw_spatial_normals(target, geometries[0], singular, identity, identity, depth) !=
                SULFUR_STATUS_INVALID_RANGE) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            } else {
                status = sulfur_graphics_draw_spatial(target, geometries[2], (sulfur_graphics_color){1, 1, 1, 1},
                                                       singular, identity, identity, depth);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_spatial_normals(target, geometries[i],
                i == 0U ? identity : reflected, identity, identity, depth);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            sulfur_graphics_geometry_destroy(geometries[i]) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            uint8_t pixels[64U * 64U * 4U];
            status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels);
            uint32_t x = i == 0U ? 24U : 39U;
            uint32_t y = i == 0U ? 24U : 43U;
            const uint8_t *pixel = pixels + (64U * y + x) * 4U;
            const int expected[2][3] = {{227, 184, 184}, {70, 13, 128}};
            if (status == SULFUR_STATUS_SUCCESS &&
                (abs(pixel[0] - expected[i][0]) > 2 || abs(pixel[1] - expected[i][1]) > 2 ||
                 abs(pixel[2] - expected[i][2]) > 2 || pixel[3] != 255U)) {
                fprintf(stderr, "Normal pixel %zu at (%u, %u): %u %u %u %u\n",
                        i, x, y, pixel[0], pixel[1], pixel[2], pixel[3]);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_pane_destroy(pane);
    for (size_t i = 0U; i < 3U; ++i) {
        if (geometries[i] != NULL) {
            sulfur_status end = sulfur_graphics_geometry_destroy(geometries[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

enum { MATERIAL_TEST_WIDTH = 80U, MATERIAL_TEST_HEIGHT = 60U };

static bool material_pixel(const uint8_t *pixels, uint32_t x, uint32_t y,
    uint8_t red, uint8_t green, uint8_t blue)
{
    const uint8_t *pixel = pixels + ((size_t)y * MATERIAL_TEST_WIDTH + x) * 4U;
    if (abs(pixel[0] - red) <= 2 && abs(pixel[1] - green) <= 2 &&
        abs(pixel[2] - blue) <= 2 && pixel[3] == 255U) {
        return true;
    }
    fprintf(stderr, "Material pixel (%u, %u): got %u %u %u %u, expected %u %u %u 255\n",
        x, y, pixel[0], pixel[1], pixel[2], pixel[3], red, green, blue);
    return false;
}

static sulfur_status render_material_samples(sulfur_pane *pane, sulfur_graphics_geometry **geometry,
    sulfur_graphics_texture **textures)
{
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_directional_light white = {
        .direction = {0, 0, -1}, .color = {1, 1, 1}, .diffuse_intensity = 1.f, .enabled = true,
    };
    sulfur_graphics_material unlit, lit;
    (void)sulfur_graphics_material_init(&unlit, SULFUR_GRAPHICS_SHADING_UNLIT);
    (void)sulfur_graphics_material_init(&lit, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    unlit.diffuse = (sulfur_vec3f){.5f, .5f, 1.f};
    unlit.emissive = (sulfur_vec3f){.25f, .25f, .25f};
    unlit.diffuse_map.texture = textures[0];
    unlit.emissive_map.texture = textures[1];
    sulfur_graphics_material specular = lit;
    specular.diffuse = (sulfur_vec3f){0, 0, 0};
    specular.properties.traditional.specular = (sulfur_vec3f){1, 1, 1};
    specular.properties.traditional.shininess = .8f;
    sulfur_graphics_material mapped = specular;
    mapped.properties.traditional.specular_map.texture = textures[2];
    sulfur_graphics_material shine = specular;
    shine.properties.traditional.shininess_map.texture = textures[3];
    sulfur_graphics_material blended = unlit;
    blended.coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    blended.opacity = .5f;
    sulfur_graphics_material ambient = lit;
    ambient.properties.traditional.ambient_intensity = .5f;
    sulfur_graphics_material emissive = specular;
    emissive.emissive = (sulfur_vec3f){0, .6f, 0};
    sulfur_graphics_material two_sided = lit;
    two_sided.double_sided = true;
    sulfur_graphics_directional_light low_diffuse = white;
    low_diffuse.diffuse_intensity = .25f;
    sulfur_graphics_directional_light ambient_only = white;
    ambient_only.diffuse_intensity = 0.f;
    ambient_only.ambient_intensity = .5f;
    sulfur_graphics_directional_light back = white;
    back.direction.z = 1.f;
    sulfur_graphics_directional_light disabled = white;
    disabled.enabled = false;

    const struct {
        sulfur_graphics_material *material;
        const sulfur_graphics_directional_light *light;
        size_t geometry;
        sulfur_mat4f model;
        sulfur_graphics_depth_state depth;
        uint8_t rgb[3];
    } cases[] = {
        {&unlit, &white, 0U, identity, {0}, {25, 88, 255}},
        {&unlit, NULL, 1U, identity, {0}, {61, 88, 255}},
        {&ambient, &ambient_only, 1U, identity, {0}, {137, 137, 137}},
        {&lit, &low_diffuse, 1U, identity, {0}, {137, 137, 137}},
        {&mapped, &low_diffuse, 1U, identity, {0}, {137, 0, 0}},
        {&emissive, &disabled, 1U, identity, {0}, {0, 153, 0}},
        {&specular, &back, 1U, identity, {0}, {0, 0, 0}},
        {&two_sided, &back, 1U, identity, {0}, {255, 255, 255}},
        {&specular, &white, 2U, identity, {0}, {0, 0, 0}},
        {&shine, &white, 2U, identity, {0}, {92, 92, 92}},
        {&lit, &white, 2U, sulfur_transform_scale_f32((sulfur_vec3f){2, 1, .5f}), {0}, {252, 252, 252}},
        {&blended, NULL, 0U, identity, {0}, {4, 29, 255}},
    };
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 1, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_material invalid = unlit;
        invalid.diffuse_map.filter = (sulfur_graphics_filter)42;
        sulfur_graphics_directional_light invalid_light = white;
        invalid_light.direction = (sulfur_vec3f){0};
        if (sulfur_graphics_draw_spatial_material(target, geometry[0], &lit, &white,
                identity, identity, identity, (sulfur_graphics_depth_state){0}) != SULFUR_STATUS_INVALID_ARGUMENT ||
            sulfur_graphics_material_validate(&invalid) != SULFUR_STATUS_INVALID_ARGUMENT ||
            sulfur_graphics_draw_spatial_material(target, geometry[1], &lit, &invalid_light,
                identity, identity, identity, (sulfur_graphics_depth_state){0}) != SULFUR_STATUS_INVALID_ARGUMENT) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(cases) / sizeof(cases[0]); ++i) {
        status = sulfur_graphics_set_clip(target, (float)(i % 4U) * 20.f, (float)(i / 4U) * 20.f, 20.f, 20.f);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_spatial_material(target, geometry[cases[i].geometry],
                cases[i].material, cases[i].light, cases[i].model, identity, identity, cases[i].depth);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && sulfur_graphics_texture_destroy(textures[0]) != SULFUR_STATUS_RESOURCE_BUSY) {
        textures[0] = NULL;
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    unlit.diffuse = (sulfur_vec3f){0, 0, 0};
    unlit.emissive_map.texture = NULL;
    low_diffuse.diffuse_intensity = 0.f;
    sulfur_status end = sulfur_pane_frame_end(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = end;
    }
    uint8_t pixels[MATERIAL_TEST_WIDTH * MATERIAL_TEST_HEIGHT * 4U];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels));
    }
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const uint8_t *rgb = cases[i].rgb;
        if (!material_pixel(pixels, (uint32_t)(i % 4U) * 20U + 10U, (uint32_t)(i / 4U) * 20U + 10U,
                            rgb[0], rgb[1], rgb[2])) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    return status;
}

static sulfur_status render_material_depth(sulfur_pane *pane, sulfur_graphics_geometry *geometry,
    sulfur_graphics_texture *mask)
{
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_material layers[5];
    for (size_t i = 0U; i < 5U; ++i) {
        (void)sulfur_graphics_material_init(&layers[i], SULFUR_GRAPHICS_SHADING_UNLIT);
    }
    layers[0].diffuse = (sulfur_vec3f){0, 0, 1};
    layers[1].diffuse = (sulfur_vec3f){0, 1, 0};
    layers[1].coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    layers[1].diffuse_map.texture = mask;
    layers[2].diffuse = (sulfur_vec3f){1, 0, 0};
    layers[3] = layers[0];
    layers[3].coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    layers[3].opacity = .5f;
    layers[4].coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    layers[4].opacity = .5f;
    const float distances[] = {.8f, .2f, .5f, .4f, .45f};
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 5U; ++i) {
        if (i == 4U) {
            status = sulfur_graphics_set_clip(target, 0.f, 30.f, 80.f, 30.f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_mat4f model = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, distances[i]});
            status = sulfur_graphics_draw_spatial_material(target, geometry, &layers[i], NULL,
                model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = i < 3U});
        }
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = end;
    }
    uint8_t pixels[MATERIAL_TEST_WIDTH * MATERIAL_TEST_HEIGHT * 4U];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels));
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (!material_pixel(pixels, 20U, 15U, 188, 0, 188) ||
         !material_pixel(pixels, 60U, 15U, 0, 255, 0) ||
         !material_pixel(pixels, 20U, 45U, 225, 188, 225) ||
         !material_pixel(pixels, 60U, 45U, 0, 255, 0))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return status;
}

static sulfur_status render_spotlight_samples(sulfur_pane *pane, sulfur_graphics_geometry *quad,
    const sulfur_graphics_material *material, const sulfur_graphics_light *lights, size_t count,
    sulfur_mat4f view, sulfur_mat4f projection, uint8_t *pixels)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial_material_lights(target, quad, material, lights, count,
            sulfur_mat4f_identity(), view, projection, (sulfur_graphics_depth_state){0});
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(target, pixels, MATERIAL_TEST_WIDTH * MATERIAL_TEST_HEIGHT * 4U);
    }
    return status;
}

static sulfur_status test_spotlight_samples(sulfur_pane *pane, sulfur_graphics_geometry *quad,
    sulfur_graphics_texture *green)
{
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_light base = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {1, 1, 1},
        .position = {0, 0, 1}, .direction = {0, 0, -1}, .intensity = .64f,
        .range = 4.f, .inner_cone = .2f, .outer_cone = .6f,
    };
    sulfur_graphics_material material;
    (void)sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    uint8_t pixels[MATERIAL_TEST_WIDTH * MATERIAL_TEST_HEIGHT * 4U];
    uint8_t normalized[sizeof(pixels)];
    const uint32_t y = 30;
    sulfur_status status = render_spotlight_samples(pane, quad, &material, &base, 1, identity, identity, normalized);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t *row = normalized + (size_t)y * MATERIAL_TEST_WIDTH * 4U;
    if (!material_pixel(normalized, 40, y, 209, 209, 209) ||
        row[55 * 4] <= row[60 * 4] + 20 || row[55 * 4] >= row[40 * 4] - 20 ||
        row[60 * 4] < 60 || !material_pixel(normalized, 71, y, 0, 0, 0)) {
        fprintf(stderr, "Soft spotlight samples: center %u, falloff %u and %u\n",
            row[40 * 4], row[55 * 4], row[60 * 4]);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_light spot = base;
    spot.direction.z = -37.f;
    status = render_spotlight_samples(pane, quad, &material, &spot, 1, identity, identity, pixels);
    if (status != SULFUR_STATUS_SUCCESS || memcmp(normalized, pixels, sizeof(pixels)) != 0) {
        fprintf(stderr, "Spotlight direction scale changed the render\n");
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
    }
    struct spotlight_sample {
        const char *name;
        sulfur_vec3f position;
        sulfur_vec3f direction;
        float intensity, range, minimum_distance, inner, outer;
        uint32_t x;
        uint8_t expected;
    };
    const struct spotlight_sample cases[] = {
        {"hard cone inside", {0, 0, 1}, {0, 0, -1}, .64f, 4, 0, .5f, .5f, 59, 179},
        {"hard cone outside", {0, 0, 1}, {0, 0, -1}, .64f, 4, 0, .5f, .5f, 65, 0},
        {"inverse-square attenuation", {0, 0, 2}, {0, 0, -1}, .64f, 4, 0, .2f, .6f, 40, 111},
        {"minimum distance", {0, 0, 1}, {0, 0, -1}, .64f, 4, 2, .2f, .6f, 40, 111},
        {"range cutoff", {0, 0, 1}, {0, 0, -1}, .64f, .9f, 0, .2f, .6f, 40, 0},
        {"unlimited range", {0, 0, 1}, {0, 0, -1}, .64f, 0, 0, .2f, .6f, 40, 209},
        {"moved", {.7f, 0, 1}, {0, 0, -1}, .64f, 4, 0, .2f, .6f, 68, 209},
        {"rotated and dimmed", {.7f, 0, 1}, {-.7f, 0, -1}, .32f, 4, 0, .2f, .6f, 40, 117},
        {"source on surface", {.0125f, .016667f, 0}, {0, 0, -1}, .64f, 4, 0, .2f, .6f, 40, 0},
        {"distance overflow", {FLT_MAX, FLT_MAX, FLT_MAX}, {-1, -1, -1}, .64f, 4, 0, .2f, .6f, 40, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const struct spotlight_sample *sample = cases + i;
        spot.position = sample->position;
        spot.direction = sample->direction;
        spot.intensity = sample->intensity;
        spot.range = sample->range;
        spot.minimum_distance = sample->minimum_distance;
        spot.inner_cone = sample->inner;
        spot.outer_cone = sample->outer;
        status = render_spotlight_samples(pane, quad, &material, &spot, 1, identity, identity, pixels);
        uint8_t expected = sample->expected;
        if (status != SULFUR_STATUS_SUCCESS || !material_pixel(pixels, sample->x, y, expected, expected, expected)) {
            fprintf(stderr, "Failed spotlight case %s\n", sample->name);
            return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
        }
    }
    sulfur_graphics_light lights[] = {
        base, base,
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {0, 1, 0}, .intensity = .5f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {0, 1, 0},
         .direction = {0, 0, -1}, .intensity = .1f},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = true, .color = {0, 1, 0},
         .position = {0, 0, 1}, .intensity = .06f},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .intensity = NAN},
    };
    lights[0].intensity = lights[1].intensity = .4f;
    lights[0].color = (sulfur_vec3f){1, 0, 0};
    lights[1].color = (sulfur_vec3f){0, 0, 1};
    status = render_spotlight_samples(pane, quad, &material, lights, sizeof(lights) / sizeof(lights[0]),
        identity, identity, pixels);
    if (status != SULFUR_STATUS_SUCCESS || !material_pixel(pixels, 40, y, 170, 139, 170)) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
    }
    material.diffuse_map.texture = green;
    sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -3});
    sulfur_mat4f projection;
    status = sulfur_transform_perspective_f32(.67f, 4.f / 3.f, .1f, 10.f, &projection);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_spotlight_samples(pane, quad, &material, &base, 1, view, projection, pixels);
    }
    if (status != SULFUR_STATUS_SUCCESS || !material_pixel(pixels, 40, y, 0, 209, 0)) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
    }
    material.diffuse_map.texture = NULL;
    const sulfur_mat4f isometric_view = sulfur_transform_compose_f32(view,
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.61548f),
                                      sulfur_transform_rotate_y_f32(SULFUR_MATH_PI_F32 * .25f)));
    status = sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10.f, &projection);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_spotlight_samples(pane, quad, &material, &base, 1, isometric_view, projection, pixels);
    }
    if (status != SULFUR_STATUS_SUCCESS || !material_pixel(pixels, 40, y, 209, 209, 209)) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
    }
    material.diffuse = (sulfur_vec3f){0};
    material.properties.traditional.specular = (sulfur_vec3f){1, 1, 1};
    status = render_spotlight_samples(pane, quad, &material, &base, 1, identity, identity, pixels);
    if (status == SULFUR_STATUS_SUCCESS && !material_pixel(pixels, 40, y, 209, 209, 209)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return status;
}

static sulfur_status test_headless_materials(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *geometry[3] = {0};
    sulfur_graphics_texture *textures[5] = {0};
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, MATERIAL_TEST_WIDTH, MATERIAL_TEST_HEIGHT, &pane);
    }
    const float positions[] = {-1, -1, 1, -1, 1, 1, -1, 1};
    const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const float colors[] = {.5f, 1, 1, .5f, .5f, 1, 1, .5f, .5f, 1, 1, .5f, .5f, 1, 1, .5f};
    const float forward[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float tilted[] = {1, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0, 1};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U, .vertex_count = 4U, .texcoords = uv,
        .indices = indices, .index_count = 6U, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float *normals[] = {NULL, forward, tilted};
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        desc.colors = i == 0U ? colors : NULL;
        desc.normals = normals[i];
        status = sulfur_graphics_geometry_create(graphics, &desc, &geometry[i]);
    }
    const uint8_t pixels[5][8] = {
        {128, 128, 255, 128}, {0, 255, 0, 255}, {255, 0, 0, 255}, {16, 16, 16, 255},
        {255, 255, 255, 0, 255, 255, 255, 255},
    };
    for (size_t i = 0U; i < 5U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_texture_create(graphics, i == 4U ? 2U : 1U, 1U, pixels[i], &textures[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_material_samples(pane, geometry, textures);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_material_depth(pane, geometry[1], textures[4]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_spotlight_samples(pane, geometry[1], textures[1]);
    }
    sulfur_pane_destroy(pane);
    for (size_t i = 0U; i < 5U; ++i) {
        if (textures[i] != NULL) {
            sulfur_status end = sulfur_graphics_texture_destroy(textures[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    for (size_t i = 0U; i < 3U; ++i) {
        if (geometry[i] != NULL) {
            sulfur_status end = sulfur_graphics_geometry_destroy(geometry[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_retained_lighting(sulfur_window *window,
    sulfur_graphics_context *graphics, bool buffered)
{
    const sulfur_pane_configuration config = {
        .bounds = {32,32,81U,61U}, .stacking_order = 5, .visible = true, .buffered = buffered,
    };
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_environment *environment = NULL;
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_retention_override(pane, 0.f);
    const float positions[] = {-1,-1,1,-1,1,1,-1,1};
    const float normals[] = {0,0,1,0,0,1,0,0,1,0,0,1};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 2U,
        .vertex_count = 4U, .indices = indices, .index_count = 6U, .normals = normals};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    sulfur_graphics_environment_source source = {.color = {.3f,0,0}};
    const sulfur_graphics_environment_quality quality = {.face_size = 8U, .diffuse_size = 4U,
        .diffuse_samples = 16U, .specular_samples = 16U};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_environment_create(graphics,&source,&quality,&environment);
    sulfur_graphics_light area = {.type = SULFUR_GRAPHICS_LIGHT_AREA, .enabled = true, .color = {0,1,0},
        .intensity = .4f, .position = {0,0,1.5f}, .direction = {0,0,-1}, .up = {0,1,0}, .width = 1.f, .height = 1.f};
    const sulfur_graphics_lighting lighting = {.lights = &area, .light_count = 1U, .environment_map = environment};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_lit_material material;
    (void)sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_LAMBERT);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    sulfur_graphics_target *buffer_target = NULL;
    for (unsigned frame = 0U; frame < 5U && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame == 1U) area.enabled = false;
        if (frame == 2U) status = sulfur_pane_invalidate(pane);
        if (frame == 3U) {
            source.color = (sulfur_vec3f){0,0,.3f};
            status = sulfur_graphics_environment_replace(environment,&source,&quality);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window,&target);
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = sulfur_graphics_clear(target,(sulfur_graphics_color){0,0,0,1});
        if (status == SULFUR_STATUS_SUCCESS) {
            const bool expect_reuse = frame == 1U || frame == 4U;
            const sulfur_status reuse = sulfur_pane_frame_reuse(pane);
            if (reuse != (expect_reuse ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            } else if (!expect_reuse) {
                status = sulfur_pane_frame_begin(pane,&target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    buffer_target = buffered ? target : NULL;
                    status = sulfur_graphics_draw_spatial_lit(target,quad,&material,&lighting,identity,identity,identity,
                        (sulfur_graphics_depth_state){0});
                    const sulfur_status end = sulfur_pane_frame_end(pane);
                    if (status == SULFUR_STATUS_SUCCESS) status = end;
                }
            }
        }
        const sulfur_status end = sulfur_window_frame_end(window);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        if (status == SULFUR_STATUS_SUCCESS && buffered) {
            sulfur_window_information info = {0};
            status = sulfur_window_get_information(window,&info);
            const size_t w = config.bounds.width * (size_t)info.display_scale;
            const size_t h = config.bounds.height * (size_t)info.display_scale;
            uint8_t *pixels = status == SULFUR_STATUS_SUCCESS ? malloc(4U*w*h) : NULL;
            if (status == SULFUR_STATUS_SUCCESS && pixels == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_read_rgba8(buffer_target,pixels,4U*w*h);
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint8_t *p = pixels + 4U * ((h/2U)*w + w/2U);
                if ((p[0] > 100U) != (frame < 3U) || (p[1] > 60U) != (frame < 2U) ||
                    (p[2] > 100U) != (frame >= 3U) || p[3] != 255U) {
                    fprintf(stderr,"Retained lighting frame %u yielded %u %u %u %u\n",frame,p[0],p[1],p[2],p[3]);
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
            }
            free(pixels);
        }
    }
    sulfur_pane_destroy(pane);
    if (environment != NULL) {
        const sulfur_status end = sulfur_graphics_environment_destroy(environment);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (quad != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

static sulfur_status test_retained_material(sulfur_window *window,
    sulfur_graphics_context *graphics, bool buffered, sulfur_graphics_shading_model shading)
{
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *map = NULL;
    const sulfur_pane_configuration config = {
        .bounds = {35, 35, 80U, 60U}, .stacking_order = 5, .visible = true, .buffered = buffered,
    };
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_retention_override(pane, 0.f);
    }
    const float positions[] = {-1, -1, 1, -1, 1, 1, -1, 1};
    const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U, .vertex_count = 4U, .texcoords = uv,
        .indices = indices, .index_count = 6U, .topology = SULFUR_GRAPHICS_TRIANGLES, .normals = normals,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    }
    const char white[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAAC0lEQVR4nGP4DwQACfsD/fteaysAAAAASUVORK5CYII=";
    const char green[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNg+M/wHwAEAQH/cetH5QAAAABJRU5ErkJggg==";
    const char green_jpeg[] = "data:image/jpeg;base64,"
        "/9j/7gAOQWRvYmUAZAAAAAAA/9sAQwABAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQ"
        "EBAQEBAQEBAQEBAQEBAQEBAQEBAQEB/8AAEQgAAQABA1IRAEcRAEIRAP/EABUAAQEAAAAAAAAAAAAAAAAAAAsK"
        "/8QAFBABAAAAAAAAAAAAAAAAAAAAAP/aAAwDUgBHAEIAAD8AP/X8D/3/2Q==";
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_image *image = NULL;
        status = sulfur_image_decode_data_uri(white, 1U, 1U, &image);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_texture_create_from_image(graphics, image, &map);
        }
        sulfur_image_destroy(image);
    }
    sulfur_graphics_material material;
    (void)sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT);
    sulfur_graphics_material background = material;
    background.diffuse = (sulfur_vec3f){0, 0, 0};
    sulfur_graphics_lit_material pbr;
    (void)sulfur_graphics_lit_material_init(&pbr, SULFUR_GRAPHICS_SHADING_PBR);
    pbr.specular_reflectance = 0.f;
    const bool spotlight = shading == SULFUR_GRAPHICS_SHADING_TRADITIONAL;
    const bool physically_based = shading == SULFUR_GRAPHICS_SHADING_PBR;
    sulfur_graphics_light light = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {1, 0, 0},
        .position = {0, 0, 50}, .direction = {0, 0, -4}, .intensity = 5000.f,
        .range = 100.f, .inner_cone = .4f, .outer_cone = .6f,
    };
    if (spotlight || physically_based) {
        (void)sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    } else {
        material.diffuse = (sulfur_vec3f){1, 0, 0};
    }
    material.diffuse_map.texture = map;
    if (physically_based) {
        material.shading = SULFUR_GRAPHICS_SHADING_PBR;
        pbr.roughness_map.texture = map;
        light.intensity = 15000.f;
    }
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_target *atlas = NULL;
    sulfur_graphics_shadow_view shadow = {0};
    sulfur_graphics_lighting pbr_lighting = {.lights = &light, .light_count = 1U};
    const sulfur_graphics_shadow_caster caster = {.geometry = quad, .model = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0, 0, 2}), sulfur_transform_scale_uniform_f32(8.f))};
    if (status == SULFUR_STATUS_SUCCESS && physically_based) {
        light.shadow_view_count = 1U;
        light.shadow_resolution = 128U;
        light.shadow_near = 4.f;
        light.shadow_intensity = 1.f;
        light.shadow_depth_bias = .00005f;
        light.shadow_update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED;
        status = sulfur_graphics_shadow_views(&light, NULL, NULL, &shadow, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_atlas_create(graphics, 128U, 128U, 0U, &atlas);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_render(atlas, &shadow, 1U, NULL, 0U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_get_texture(atlas, &pbr_lighting.shadow_atlas);
            pbr_lighting.shadow_views = &shadow;
            pbr_lighting.shadow_view_count = 1U;
        }
    }
    sulfur_graphics_target *buffer_target = NULL;
    const uint32_t frame_count = physically_based ? 8U : 6U;
    for (uint32_t frame = 0U; frame < frame_count && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame == 1U) {
            if (spotlight || physically_based) {
                light.color = (sulfur_vec3f){1, 1, 1};
                pbr.roughness = .8f;
            } else {
                material.diffuse = (sulfur_vec3f){1, 1, 1};
            }
        } else if (frame == 2U) {
            status = sulfur_pane_invalidate(pane);
        } else if (frame == 3U) {
            sulfur_image *image = NULL;
            status = sulfur_image_decode_data_uri(physically_based ? green_jpeg : green, 1U, 1U, &image);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_texture_update_from_image(map, (sulfur_graphics_image_region){0, 0, 1, 1}, image);
            }
            sulfur_image_destroy(image);
        } else if (frame == 4U) {
            status = sulfur_graphics_texture_destroy(map);
            if (status == SULFUR_STATUS_SUCCESS) {
                map = NULL;
                material.diffuse_map.texture = NULL;
                pbr.roughness_map.texture = NULL;
            }
        } else if (frame >= 6U) {
            status = sulfur_graphics_shadow_render(atlas, &shadow, 1U, &caster, 1U);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
        if (status == SULFUR_STATUS_SUCCESS && frame == 1U) {
            status = sulfur_graphics_draw_spatial_material(target, quad, &background, NULL,
                identity, identity, identity, (sulfur_graphics_depth_state){0});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_status reuse = sulfur_pane_frame_reuse(pane);
            bool expect_reuse = frame == 1U || frame == 5U || frame == 7U;
            if (reuse != (expect_reuse ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY)) {
                fprintf(stderr, "Material pane reuse in frame %u (%s): %s\n",
                    frame, buffered ? "buffered" : "direct", sulfur_status_string(reuse));
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            } else if (!expect_reuse) {
                status = sulfur_pane_frame_begin(pane, &target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    buffer_target = buffered ? target : NULL;
                    if (physically_based) {
                        pbr.surface = material;
                        status = sulfur_graphics_draw_spatial_lit(target, quad, &pbr, &pbr_lighting,
                            identity, identity, identity, (sulfur_graphics_depth_state){0});
                    } else {
                        status = sulfur_graphics_draw_spatial_material_lights(target, quad, &material,
                            &light, spotlight ? 1U : 0U,
                            identity, identity, identity, (sulfur_graphics_depth_state){0});
                    }
                    sulfur_status end = sulfur_pane_frame_end(pane);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = end;
                    }
                }
            }
        }
        sulfur_status end = sulfur_window_frame_end(window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS && buffered) {
            sulfur_window_information info = {0};
            status = sulfur_window_get_information(window, &info);
            size_t scale = (size_t)info.display_scale;
            size_t length = (size_t)config.bounds.width * config.bounds.height * scale * scale * 4U;
            uint8_t *pixels = status == SULFUR_STATUS_SUCCESS ? malloc(length) : NULL;
            if (pixels == NULL && status == SULFUR_STATUS_SUCCESS) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_target_read_rgba8(buffer_target, pixels, length);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint8_t expected[][4] = {
                    {255, 0, 0, 255}, {255, 0, 0, 255}, {255, 255, 255, 255},
                    {0, 255, 0, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
                    {0, 0, 0, 255}, {0, 0, 0, 255},
                };
                if (memcmp(pixels, expected[frame], 4U) != 0) {
                    fprintf(stderr, "Buffered material pixel in frame %u: %u %u %u %u\n",
                        frame, pixels[0], pixels[1], pixels[2], pixels[3]);
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
            }
            free(pixels);
        }
    }
    sulfur_pane_render_stats stats = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_render_stats(pane, &stats);
        if (status == SULFUR_STATUS_SUCCESS &&
            (stats.render_count != (buffered ? (physically_based ? 5U : 4U) : frame_count) ||
             stats.reuse_count != (physically_based ? 3U : 2U))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_pane_destroy(pane);
    sulfur_graphics_target_destroy(atlas);
    if (map != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(map);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_window_shutdown(sulfur_window_context *context)
{
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(context, loop);
    }
    bool attached = status == SULFUR_STATUS_SUCCESS;
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.title = "Sulfur shutdown integration";
    config.width = 440U;
    config.height = 320U;
    const float positions[] = {-1.f, -1.f, .5f, 1.f, -1.f, .5f, 0.f, 1.f, .5f};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 3U, .vertex_count = 3U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    for (unsigned iteration = 0; iteration < 3 && status == SULFUR_STATUS_SUCCESS; ++iteration) {
        status = sulfur_window_create(context, &config, &window);
        if (status == SULFUR_STATUS_SUCCESS && triangle == NULL) {
            status = sulfur_window_context_get_graphics(context, &graphics);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_geometry_create(graphics, &desc, &triangle);
            }
        }
        sulfur_pane *panes[3] = {0};
        for (size_t i = 0; i < 3 && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_pane_configuration pane = {
                .bounds = {15 + (int32_t)i * 90, 15, 110, 110},
                .stacking_order = (int32_t)i, .visible = true, .buffered = i == 2,
            };
            status = sulfur_pane_create(window, &pane, &panes[i]);
        }
        for (unsigned frame = 0; frame <= iteration && status == SULFUR_STATUS_SUCCESS; ++frame) {
            sulfur_graphics_target *target = NULL;
            status = sulfur_window_frame_begin(window, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
            }
            for (size_t i = 0; i < 3 && status == SULFUR_STATUS_SUCCESS; ++i) {
                status = sulfur_pane_frame_begin(panes[i], &target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_spatial(target, triangle,
                        (sulfur_graphics_color){1, 1, 1, 1}, identity, identity, identity,
                        (sulfur_graphics_depth_state){.test = true, .write = true});
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_pane_frame_end(panes[i]);
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_frame_end(window);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && iteration == 2U) {
            sulfur_graphics_target *target = NULL;
            status = sulfur_window_frame_begin(window, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_frame_reuse(panes[0]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_frame_begin(panes[2], &target);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_request_close(window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_request_close(window);
        }
        sulfur_graphics_target *closed_target = NULL;
        if (status == SULFUR_STATUS_SUCCESS &&
            sulfur_window_frame_begin(window, &closed_target) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_destroy_checked(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                window = NULL;
                status = sulfur_event_loop_dispatch(loop, 0, NULL);
            }
        }
    }
    if (window != NULL) {
        sulfur_window_destroy(window);
    }
    if (triangle != NULL) {
        sulfur_status cleanup = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    if (attached) {
        sulfur_status cleanup = sulfur_window_detach_event_loop(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    return status;
}

int main(int argc, char **argv)
{
    sulfur_status headless_status = test_headless_virtual_pane();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless virtual pane test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_polygon_geometry();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless polygon test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_text_rendering();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless text rendering test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_normals();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless normal rendering test failed: %s\n", sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_materials();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless material rendering test failed: %s\n", sulfur_status_string(headless_status));
        return 1;
    }
    sulfur_window_context *context = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Wayland context failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    status = test_decoration_modes(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window decoration modes failed: %s\n", sulfur_status_string(status));
        sulfur_window_context_destroy(context);
        return 1;
    }
    status = test_window_shutdown(context);
    if (status != SULFUR_STATUS_SUCCESS || (argc == 2 && strcmp(argv[1], "--shutdown-only") == 0)) {
        sulfur_status cleanup = sulfur_window_context_destroy_checked(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Wayland shutdown integration failed: %s\n", sulfur_status_string(status));
        } else {
            puts("Wayland shutdown integration passed");
        }
        return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
    }
    sulfur_graphics_context *graphics = NULL;
    status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_native native = {0};
        float text_width = 0.0f;
        status = sulfur_graphics_get_native(graphics, &native);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_text_measure(graphics, "Sulfur", 13.5f,
                                                  &text_width);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (native.instance == VK_NULL_HANDLE || text_width <= 0.0f ||
             !isfinite(sulfur_graphics_text_baseline(graphics, 0.0f, 40.0f,
                                                      13.5f)))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sulfur_status destroy_status = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_window *first = NULL;
    sulfur_window *second = NULL;
    sulfur_window *borderless = NULL;
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.title = "Sulfur integration";
    config.width = 640U;
    config.height = 480U;
    status = sulfur_window_create(context, NULL, &first);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &second);
    }
    config.title = "Sulfur borderless integration";
    config.decorated = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &borderless);
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    bool event_loop_attached = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(context, loop);
        event_loop_attached = status == SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_window_poll_events(context) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 1000000U);
    }
    if (event_loop_attached) {
        sulfur_status detach_status = sulfur_window_detach_event_loop(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = detach_status;
        }
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_graphics_context *shared_graphics = NULL;
    sulfur_graphics_native shared_native = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_native(shared_graphics, &shared_native);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (shared_native.device == VK_NULL_HANDLE ||
         shared_native.queue == VK_NULL_HANDLE)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_target *frame_target = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_graphics_geometry *indexed = NULL;
    const float triangle_positions[] = {
        -0.8f, -0.7f, -0.2f, -0.7f, -0.5f, 0.5f,
    };
    const float triangle_colors[] = {
        1.0f, 0.0f, 0.0f, 1.0f,
        0.0f, 1.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 1.0f, 0.6f,
    };
    const sulfur_graphics_geometry_description triangle_desc = {
        .positions = triangle_positions, .position_components = 2U,
        .vertex_count = 3U, .colors = triangle_colors,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float indexed_positions[] = {
        0.1f, -0.5f, 0.0f, 0.7f, -0.5f, 0.0f,
        0.7f, 0.5f, 0.0f, 0.1f, 0.5f, 0.0f,
    };
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_description indexed_desc = {
        .positions = indexed_positions, .position_components = 3U,
        .vertex_count = 4U, .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t bad_indices[] = {0U, 1U, 2U, 0U, 2U, 4U};
        indexed_desc.indices = bad_indices;
        sulfur_graphics_geometry *invalid = NULL;
        if (sulfur_graphics_geometry_create(shared_graphics, &indexed_desc, &invalid) !=
                SULFUR_STATUS_INVALID_ARGUMENT || invalid != NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        indexed_desc.indices = indices;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(shared_graphics, &triangle_desc,
                                                 &triangle);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(shared_graphics, &indexed_desc,
                                                 &indexed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(first, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target *duplicate_target = frame_target;
        if (sulfur_window_frame_begin(first, &duplicate_target) !=
                SULFUR_STATUS_RESOURCE_BUSY || duplicate_target != NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.alpha = 2.0f}) !=
                SULFUR_STATUS_INVALID_ARGUMENT) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.2f, .green = 0.3f,
                                     .blue = 0.5f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(frame_target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, triangle,
            (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                     .blue = 1.0f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_geometry_destroy(triangle) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(frame_target, 10.0f, 10.0f,
            30.0f, 30.0f, (sulfur_graphics_color){.red = 0.8f, .alpha = 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, indexed,
            (sulfur_graphics_color){.green = 0.7f, .blue = 0.8f, .alpha = 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, triangle,
            (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                     .blue = 1.0f, .alpha = 0.2f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(first);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(first, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(frame_target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, indexed,
            (sulfur_graphics_color){.red = 0.9f, .blue = 0.4f, .alpha = 0.7f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(first);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_pane_frames(first, triangle, indexed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_textured_frames(first, shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_window_virtual_pane(first, shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_buffered_pane(first, shared_graphics, false, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_buffered_pane(first, shared_graphics, true, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_buffered_pane(first, shared_graphics, true, false);
    }
    for (unsigned buffered = 0U; buffered < 2U && status == SULFUR_STATUS_SUCCESS; ++buffered) {
        status = test_interface_pane(first, shared_graphics, buffered != 0U);
    }
    const sulfur_graphics_shading_model shading[] = {
        SULFUR_GRAPHICS_SHADING_UNLIT, SULFUR_GRAPHICS_SHADING_TRADITIONAL, SULFUR_GRAPHICS_SHADING_PBR,
    };
    const char *const material_names[] = {"unlit", "spotlight", "PBR"};
    for (unsigned i = 0; i < 6 && status == SULFUR_STATUS_SUCCESS; ++i) {
        bool buffered = (i & 1U) != 0U;
        status = test_retained_material(first, shared_graphics, buffered, shading[i / 2U]);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s %s pane test failed: %s\n", buffered ? "Buffered" : "Direct",
                material_names[i / 2U], sulfur_status_string(status));
        }
    }
    for (unsigned buffered = 0U; buffered < 2U && status == SULFUR_STATUS_SUCCESS; ++buffered) {
        status = test_retained_lighting(first, shared_graphics, buffered != 0U);
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "Retained lighting pane (%u): %s\n",
            buffered, sulfur_status_string(status));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_hybrid_pane(first, shared_graphics, triangle);
    }
    if (status != SULFUR_STATUS_SUCCESS && frame_target != NULL) {
        (void)sulfur_graphics_end(frame_target);
    }
    if (indexed != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(indexed);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.alpha = 1.0f}) != SULFUR_STATUS_INVALID_ARGUMENT) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(frame_target, 0U, 0U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(second, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.5f, .green = 0.2f,
                                     .blue = 0.3f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(second);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_native after_frames = {0};
        status = sulfur_graphics_get_native(shared_graphics, &after_frames);
        if (status == SULFUR_STATUS_SUCCESS &&
            (after_frames.device != shared_native.device ||
             after_frames.queue != shared_native.queue)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_size_limits(second, 300U, 200U, 1000U, 800U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_title(second,
            "A long Sulfur window title that should end in an ellipsis before it "
            "reaches the minimize, maximize, restore, and close buttons");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_title(second, "Sulfur updated");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_information info = {0};
        sulfur_window_information actual = {0};
        status = sulfur_window_get_requested_information(second, &info);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_information(second, &actual);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (strcmp(info.title, "Sulfur updated") != 0 ||
             strcmp(actual.title, "Sulfur updated") != 0 ||
             info.width != 640U || info.height != 480U ||
             info.min_width != 300U || info.max_height != 800U ||
             !info.decorated)) {
            fprintf(stderr, "Updated window request: title '%s', actual title '%s', size %ux%u, limits %u/%u, decorated %d\n",
                info.title, actual.title, info.width, info.height, info.min_width, info.max_height, info.decorated);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_information actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_information pane_info = {0};
        status = sulfur_window_get_information(first, &actual);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(first, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_information(pane, &pane_info);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (!actual.decorated || strcmp(actual.title, "Sulfur") != 0 ||
             pane_info.bounds.x != 0 || pane_info.bounds.y != 0 ||
             pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height ||
             (actual.outer_width == 0U && actual.outer_height != 0U) ||
             (actual.outer_width != 0U &&
              (actual.outer_width <= actual.logical_width ||
               actual.outer_height <= actual.logical_height)))) {
            fprintf(stderr, "Default pane geometry: title '%s', decorated %d, logical %ux%u, outer %ux%u, pane %ux%u\n",
                actual.title, actual.decorated, actual.logical_width, actual.logical_height, actual.outer_width,
                actual.outer_height, pane_info.bounds.width, pane_info.bounds.height);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_information requested = {0};
        sulfur_window_information actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_information pane_info = {0};
        status = sulfur_window_get_requested_information(borderless, &requested);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_information(borderless, &actual);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(borderless, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_information(pane, &pane_info);
        }
#ifdef _WIN32
        /* A resizable window keeps its system resize border without decorations. */
        const bool outer_matches = actual.outer_width >= actual.logical_width && actual.outer_height >= actual.logical_height;
#else
        const bool outer_matches = actual.outer_width == actual.logical_width && actual.outer_height == actual.logical_height;
#endif
        if (status == SULFUR_STATUS_SUCCESS &&
            (requested.decorated || strcmp(requested.title, config.title) != 0 ||
             pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height ||
             (!actual.decorated && !outer_matches))) {
            fprintf(stderr, "Borderless pane geometry: title '%s', decorated %d, logical %ux%u, outer %ux%u, pane %ux%u\n",
                requested.title, requested.decorated, actual.logical_width, actual.logical_height, actual.outer_width,
                actual.outer_height, pane_info.bounds.width, pane_info.bounds.height);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_maximized(first, true);
    }
    bool maximized = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = wait_for_maximized(context, first, true, &maximized);
    }
    if (status == SULFUR_STATUS_SUCCESS && maximized) {
        sulfur_window_information actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_information pane_info = {0};
        status = sulfur_window_get_information(first, &actual);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(first, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_information(pane, &pane_info);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (!actual.maximized || pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(first, &frame_target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.red = 0.3f, .green = 0.4f,
                                         .blue = 0.6f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(first);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_maximized(first, false);
        }
        bool restored = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = wait_for_maximized(context, first, false, &restored);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_window_frame_begin(first, &frame_target);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.red = 0.2f, .green = 0.3f,
                                         .blue = 0.5f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_window_frame_end(first);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            puts("Wayland maximize/restore and swapchain resize exercised");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_close(first);
        if (!sulfur_window_should_close(first) || sulfur_window_should_close(second)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_minimize(borderless);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
#ifdef _WIN32
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_window_frame_begin(borderless, &frame_target) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_restore(borderless);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
#endif
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(borderless, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.1f, .green = 0.1f,
                                     .blue = 0.1f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(borderless);
    }
    sulfur_window_destroy(first);
    sulfur_window_destroy(second);
    sulfur_window_destroy(borderless);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window integration failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
