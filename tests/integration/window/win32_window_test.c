#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <sulfur/window.h>

#include "graphics/graphics_internal.h"

#include <stdio.h>

static int failures;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

static sulfur_status pump_until(sulfur_window_context *context, sulfur_window *window,
                                uint32_t width, uint32_t height, bool fullscreen)
{
    for (uint32_t attempt = 0U; attempt < 100U; ++attempt) {
        sulfur_status status = sulfur_window_poll_events(context);
        sulfur_window_information info;
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = sulfur_window_get_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (info.fullscreen == fullscreen &&
            (fullscreen || (info.logical_width == width && info.logical_height == height))) {
            return SULFUR_STATUS_SUCCESS;
        }
        Sleep(10);
    }
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

/* The size the application lays out for, the size Windows shows and the size Vulkan draws must agree. */
static void check_sizes(sulfur_window *window, HWND hwnd)
{
    sulfur_window_information info;
    RECT client = {0};
    CHECK(sulfur_window_get_information(window, &info) == SULFUR_STATUS_SUCCESS);
    DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CHECK(GetClientRect(hwnd, &client));
    SetThreadDpiAwarenessContext(previous);
    CHECK(info.logical_width == (uint32_t)client.right && info.logical_height == (uint32_t)client.bottom);
    sulfur_graphics_target *target = NULL;
    bool presented = false;
    for (uint32_t attempt = 0U; attempt < 100U && !presented; ++attempt) {
        CHECK(sulfur_window_frame_begin(window, &target) == SULFUR_STATUS_SUCCESS);
        CHECK(sulfur_graphics_clear(target, (sulfur_graphics_color){.alpha = 1.0F}) == SULFUR_STATUS_SUCCESS);
        CHECK(sulfur_window_frame_present(window, &presented) == SULFUR_STATUS_SUCCESS);
    }
    CHECK(presented);
    if (target != NULL) {
        CHECK(target->extent.width == info.framebuffer_width && target->extent.height == info.framebuffer_height);
    }
}

static void drag_size(sulfur_window_context *context, HWND hwnd, int width, int height)
{
    DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CHECK(SetWindowPos(hwnd, NULL, 0, 0, width, height, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
    SetThreadDpiAwarenessContext(previous);
    CHECK(sulfur_window_poll_events(context) == SULFUR_STATUS_SUCCESS);
}

/* Entering and leaving fullscreen or the maximized state must not lose a size the user or the
 * application chose. */
static void test_size_changes(sulfur_window_context *context, sulfur_window *window, HWND hwnd)
{
    sulfur_window_information dragged;
    sulfur_window_information info;
    drag_size(context, hwnd, 700, 500);
    CHECK(sulfur_window_get_information(window, &dragged) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);
    CHECK(sulfur_window_set_fullscreen(window, true) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 0U, 0U, true) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);
    CHECK(sulfur_window_set_fullscreen(window, false) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, dragged.logical_width, dragged.logical_height, false) ==
          SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);

    CHECK(sulfur_window_set_maximized(window, true) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_poll_events(context) == SULFUR_STATUS_SUCCESS);
    sulfur_window_information maximized;
    CHECK(sulfur_window_get_information(window, &maximized) == SULFUR_STATUS_SUCCESS);
    CHECK(maximized.maximized);
    check_sizes(window, hwnd);
    CHECK(sulfur_window_set_fullscreen(window, true) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_fullscreen(window, false) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, maximized.logical_width, maximized.logical_height, false) ==
          SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_request_size(window, 520U, 360U) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_get_information(window, &info) == SULFUR_STATUS_SUCCESS);
    CHECK(info.maximized && info.logical_width == maximized.logical_width);
    CHECK(sulfur_window_set_maximized(window, false) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 520U, 360U, false) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);

    CHECK(sulfur_window_request_minimize(window) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_request_size(window, 540U, 380U) == SULFUR_STATUS_SUCCESS);
    CHECK(IsIconic(hwnd));
    CHECK(sulfur_window_request_restore(window) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 540U, 380U, false) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);

    /* Limits set while fullscreen apply to the size the window returns to. */
    CHECK(sulfur_window_set_fullscreen(window, true) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_size_limits(window, 0U, 0U, 500U, 350U) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_fullscreen(window, false) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 500U, 350U, false) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_size_limits(window, 0U, 0U, 0U, 0U) == SULFUR_STATUS_SUCCESS);
}

/* Runs as a host process that declares the given DPI awareness, or none. */
static int test_window(DPI_AWARENESS_CONTEXT awareness, const char *name)
{
    const int previous_failures = failures;
    CHECK(SetThreadDpiAwarenessContext(awareness) != NULL);
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    CHECK(sulfur_window_context_create(&context) == SULFUR_STATUS_SUCCESS);
    if (context == NULL) {
        return 1;
    }

    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.title = "Win32 window APIs";
    config.width = 320U;
    config.height = 240U;
    config.visible = true;
    CHECK(sulfur_window_create(context, &config, &window) == SULFUR_STATUS_SUCCESS);
    if (window == NULL) {
        sulfur_window_context_destroy(context);
        return 1;
    }
    HWND hwnd = FindWindowW(L"SulfurVulkanWindow", L"Win32 window APIs");
    CHECK(hwnd != NULL);
    CHECK(pump_until(context, window, 320U, 240U, false) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);

    size_t display_count = sulfur_window_display_count(context);
    CHECK(display_count > 0U);
    uint64_t display_id = 0U;
    for (size_t index = 0U; index < display_count; ++index) {
        sulfur_window_display_information display;
        CHECK(sulfur_window_get_display(context, index, &display) == SULFUR_STATUS_SUCCESS);
        CHECK(display.id != 0U);
        CHECK(display.scale != 0U);
        CHECK(display.mode_width != 0U && display.mode_height != 0U);
        CHECK(display.name[0] != '\0');
        display_id = display.id;
    }
    sulfur_window_display_information missing;
    CHECK(sulfur_window_get_display(context, display_count, &missing) == SULFUR_STATUS_INVALID_RANGE);
    CHECK(sulfur_window_set_fullscreen_display(window, UINT64_MAX) == SULFUR_STATUS_INVALID_RANGE);
    CHECK(sulfur_window_request_size(window, 0U, 320U) == SULFUR_STATUS_INVALID_RANGE);

    CHECK(sulfur_window_request_size(window, 480U, 320U) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 480U, 320U, false) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);

    CHECK(sulfur_window_set_fullscreen_display(window, display_id) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_fullscreen(window, true) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 0U, 0U, true) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_request_size(window, 560U, 380U) == SULFUR_STATUS_SUCCESS);
    sulfur_window_information requested;
    sulfur_window_information actual;
    CHECK(sulfur_window_get_requested_information(window, &requested) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_get_information(window, &actual) == SULFUR_STATUS_SUCCESS);
    CHECK(requested.logical_width == 560U && requested.logical_height == 380U && actual.fullscreen);

    CHECK(sulfur_window_set_fullscreen(window, false) == SULFUR_STATUS_SUCCESS);
    CHECK(pump_until(context, window, 560U, 380U, false) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_fullscreen_display(window, 0U) == SULFUR_STATUS_SUCCESS);
    check_sizes(window, hwnd);
    test_size_changes(context, window, hwnd);
    CHECK(AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), awareness));

    sulfur_graphics_presentation_information presentation;
    CHECK(sulfur_window_get_presentation_information(window, &presentation) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_presentation_preference(window, SULFUR_PRESENTATION_VSYNC) ==
          SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_get_presentation_information(window, &presentation) == SULFUR_STATUS_SUCCESS);

    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    fprintf(stderr, "%s host: %d failures\n", name, failures - previous_failures);
    return failures == previous_failures ? 0 : 1;
}

int main(void)
{
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    fprintf(stderr, "primary display scale: %u%%\n", GetDpiForSystem() * 100U / USER_DEFAULT_SCREEN_DPI);
    int result = test_window(DPI_AWARENESS_CONTEXT_UNAWARE, "unaware");
    result |= test_window(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE, "system aware");
    result |= test_window(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, "per-monitor aware");
    return result;
}
