#include <sulfur/window.h>

#include <stdio.h>

int main(void)
{
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Wayland context: %s\n", sulfur_status_string(status));
        return 1;
    }
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur borderless";
    config.decorated = false;
    status = sulfur_window_create(context, &config, &window);
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Borderless window: close it using your compositor's window menu or shortcut.");
    }
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
        status = sulfur_window_wait_events(context);
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Borderless window failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
