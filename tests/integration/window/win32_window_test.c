#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <sulfur/window.h>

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

int main(void)
{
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

    sulfur_graphics_presentation_information presentation;
    CHECK(sulfur_window_get_presentation_information(window, &presentation) == SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_set_presentation_preference(window, SULFUR_PRESENTATION_VSYNC) ==
          SULFUR_STATUS_SUCCESS);
    CHECK(sulfur_window_get_presentation_information(window, &presentation) == SULFUR_STATUS_SUCCESS);

    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    return failures == 0 ? 0 : 1;
}
