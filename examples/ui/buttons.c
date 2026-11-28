#define _POSIX_C_SOURCE 200809L

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

static sulfur_event_flow report(const void *payload, void *user)
{
    size_t *activations = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        ++*activations;
        printf("button %llu activated by %d\n",
            (unsigned long long)event->control_id, (int)event->source);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render(sulfur_ui_context *ui, sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_begin(target, 640U, 400U, 1U);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.83f, 0.85f, 0.88f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 640.0f, 0.0f, 400.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
    sulfur_status end = sulfur_graphics_end(target);
    if (status == SULFUR_STATUS_SUCCESS) status = end;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    return status;
}

static sulfur_status show_window(sulfur_ui_context *ui)
{
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *base = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        puts("SKIP: no Wayland compositor is available");
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur UI Buttons";
    config.width = 640U;
    config.height = 400U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_graphics(ui, graphics);
    bool first_frame = true;
    uint32_t prior_width = 0U;
    uint32_t prior_height = 0U;
    double prior_scale = 0.0;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
        status = first_frame ? sulfur_window_poll_events(context)
            : sulfur_window_wait_events(context);
        first_frame = false;
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) break;
        sulfur_window_info info = {0};
        status = sulfur_window_get_info(window, &info);
        if (status != SULFUR_STATUS_SUCCESS || info.logical_width == 0U ||
            info.logical_height == 0U) continue;
        if (!sulfur_ui_is_dirty(ui) && prior_width == info.logical_width &&
            prior_height == info.logical_height && prior_scale == info.display_scale) {
            continue;
        }
        sulfur_graphics_target *target = NULL;
        bool frame_active = false;
        bool pane_active = false;
        status = sulfur_window_frame_begin(window, &target);
        frame_active = status == SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
            pane_active = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.10f, 0.11f, 0.14f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0.0f,
                (float)info.logical_width, 0.0f, (float)info.logical_height);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_render(ui, target, info.display_scale);
        }
        if (pane_active) {
            sulfur_status end = sulfur_pane_frame_end(base);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        if (frame_active) {
            sulfur_status end = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        prior_width = info.logical_width;
        prior_height = info.logical_height;
        prior_scale = info.display_scale;
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_ui_set_graphics(ui, NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    return status;
}

int main(int argc, char **argv)
{
    bool window_mode = argc == 2 && strcmp(argv[1], "--window") == 0;
    if (argc > 2 || (argc == 2 && !window_mode)) {
        fputs("Usage: buttons [--window]\n", stderr);
        return 1;
    }
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_svg *icon = NULL;
    sulfur_ui_button *buttons[8] = {0};
    size_t activations = 0U;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 640U, 400U,
                                                          &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_attach_event_loop(input, loop);
    sulfur_input_control controls[] = {
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 272U},
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = 15U},
        {.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = 57U},
    };
    sulfur_input_device_info device = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .virtual_device = true,
    };
    sulfur_input_device_id device_id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &device, controls, 3U, &device_id);
    }
    sulfur_ui_config config = {
        .events = events, .input = input, .graphics = graphics,
        .context_id = 1U, .width = 640.0, .height = 400.0,
        .input_priority = 100,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_event_type, 0,
            report, &activations, &subscription);
    }
    const char *icon_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M12 2 L15 9 L22 9 L17 14 L19 22 L12 18 L5 22 L7 14 "
        "L2 9 L9 9 Z' fill='#f5b844'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_string(icon_markup, &icon);
    const char *labels[] = {
        "Standard", "Continue", "Delete", "Flat", "Toggle", "", "Save with icon", "Disabled",
    };
    const sulfur_ui_style_variant variants[] = {
        SULFUR_UI_STYLE_STANDARD, SULFUR_UI_STYLE_SUGGESTED,
        SULFUR_UI_STYLE_DESTRUCTIVE, SULFUR_UI_STYLE_FLAT,
        SULFUR_UI_STYLE_PILL, SULFUR_UI_STYLE_CIRCULAR,
        SULFUR_UI_STYLE_STANDARD, SULFUR_UI_STYLE_STANDARD,
    };
    for (size_t i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(ui, &buttons[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_text(buttons[i], labels[i]);
        }
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, variants[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_style(buttons[i], &style);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_bounds(buttons[i],
                (sulfur_ui_rect){20.0 + (double)(i % 2U) * 300.0,
                    24.0 + (double)(i / 2U) * 86.0,
                    i == 5U ? 58.0 : 240.0, 54.0});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_toggle(buttons[4], true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_svg_icon(buttons[5], icon, 24.0, 24.0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_content_layout(buttons[5], SULFUR_UI_CONTENT_IMAGE_ONLY);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_accessibility(
        sulfur_ui_button_control(buttons[5]), "Favorite", "Marks an item as favorite");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_hit_shape(
        sulfur_ui_button_control(buttons[5]), SULFUR_UI_HIT_ELLIPSE, 0.0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_svg_icon(buttons[6], icon, 24.0, 24.0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_content_layout(buttons[6], SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_enabled(buttons[7], false);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .device_id = device_id,
        .x = 40.0, .y = 40.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device_id,
        .control_index = 0U,
    };
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &moved);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &pressed);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &released);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    sulfur_input_event tab = {
        .kind = SULFUR_INPUT_KEY_PRESSED, .device_id = device_id,
        .control_index = 1U,
    };
    sulfur_input_event space = {
        .kind = SULFUR_INPUT_KEY_PRESSED, .device_id = device_id,
        .control_index = 2U,
    };
    sulfur_input_event space_release = space;
    space_release.kind = SULFUR_INPUT_KEY_RELEASED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &tab);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &space);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &space_release);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = render(ui, target);
    if (status == SULFUR_STATUS_SUCCESS && window_mode) status = show_window(ui);
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(icon);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS || activations != 2U) {
        fprintf(stderr, "UI buttons example failed: %d (%zu activations)\n",
            status, activations);
        return 1;
    }
    puts("Rendered light, dark, hover, press, focus, and keyboard button states");
    return 0;
}
