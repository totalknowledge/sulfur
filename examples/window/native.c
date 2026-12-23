#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

static sulfur_status draw(sulfur_window *window, bool *presented)
{
    sulfur_window_information info;
    sulfur_status status = sulfur_window_get_information(window, &info);
    if (status != SULFUR_STATUS_SUCCESS) return status;

    sulfur_graphics_target *target;
    status = sulfur_window_frame_begin(window, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;

    status = sulfur_graphics_clear(target, (sulfur_graphics_color){0.07f, 0.11f, 0.17f, 1.0f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, (float)info.logical_width,
                                                  0.0f, (float)info.logical_height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 30.0f, 30.0f, 240.0f, 110.0f,
            12.0f, (sulfur_graphics_color){0.10f, 0.48f, 0.51f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Sulfur", 52.0f, 65.0f, 34.0f, 188.0f,
            (sulfur_graphics_color){0.90f, 0.97f, 0.98f, 1.0f});
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_window_frame_present(window, presented) : status;
}

int main(int argc, char **argv)
{
    const bool smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.width = 640U;
    config.height = 400U;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (smoke && status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_information info;
        status = sulfur_window_get_information(window, &info);
        if (status == SULFUR_STATUS_SUCCESS && !info.visible) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    bool presented = false;
    for (unsigned attempt = 0U; status == SULFUR_STATUS_SUCCESS &&
         !sulfur_window_should_close(window) && (!smoke || (!presented && attempt < 30U)); ++attempt) {
        status = sulfur_window_poll_events(context);
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = draw(window, &presented);
            if (status == SULFUR_STATUS_RESOURCE_BUSY && !smoke) {
                status = sulfur_window_wait_events(context);
            }
        }
    }
    if (smoke && status == SULFUR_STATUS_SUCCESS) {
        if (!presented) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        } else {
            status = sulfur_window_request_close(window);
            if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_status cleanup = sulfur_window_context_destroy_checked(context);
    if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur window demo: %s\n", sulfur_status_string(status));
        return 1;
    }
    if (smoke) puts("Sulfur presented a Vulkan frame and closed.");
    return 0;
}
