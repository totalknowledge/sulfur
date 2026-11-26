#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

int main(void)
{
    sulfur_window_context *context = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        puts("SKIP: no Wayland compositor is available");
        return 0;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Wayland context failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    sulfur_window *first = NULL;
    sulfur_window *second = NULL;
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur integration";
    config.width = 640U;
    config.height = 480U;
    status = sulfur_window_create(context, NULL, &first);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &second);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_size_limits(second, 300U, 200U, 1000U, 800U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_title(second, "Sulfur updated");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_info info = {0};
        status = sulfur_window_get_requested_info(second, &info);
        if (status == SULFUR_STATUS_SUCCESS &&
            (strcmp(info.title, "Sulfur updated") != 0 ||
             info.width != 640U || info.height != 480U ||
             info.min_width != 300U || info.max_height != 800U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_close(first);
        if (!sulfur_window_should_close(first) || sulfur_window_should_close(second)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_window_destroy(first);
    sulfur_window_destroy(second);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window integration failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
