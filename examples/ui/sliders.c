#define _POSIX_C_SOURCE 200809L

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static sulfur_event_flow on_slider(const void *payload, void *user)
{
    (void)user;
    const sulfur_ui_slider_event *event = payload;
    if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED) {
        printf("slider %llu: %.2f -> %.2f\n",
            (unsigned long long)event->control_id,
            event->previous, event->value);
    }
    return SULFUR_EVENT_CONTINUE;
}

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static sulfur_status render(sulfur_ui_context *ui, sulfur_graphics_target *target,
    uint32_t width, uint32_t height, double scale)
{
    sulfur_status status = sulfur_graphics_set_orthographic(target, 0, (float)width, 0, (float)height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.08f, .12f, .17f, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(ui, target, scale);
    }
    return status;
}

int main(int argc, char **argv)
{
    bool windowed = argc >= 2 && strcmp(argv[1], "--window") == 0;
    uint32_t frame_limit = 0U;
    if (windowed && argc == 4 && strcmp(argv[2], "--frames") == 0) {
        char *end = NULL;
        unsigned long count = strtoul(argv[3], &end, 10);
        if (argv[3][0] >= '0' && argv[3][0] <= '9' && *end == '\0' &&
            count > 0UL && count < UINT32_MAX) {
            frame_limit = (uint32_t)count;
        }
    }
    if (argc != 1 && (!windowed || (argc != 2 && frame_limit == 0U))) {
        fputs("Usage: sliders [--window [--frames N]]\n", stderr);
        return 1;
    }
    sulfur_window_context *window_context = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_slider *volume = NULL;
    sulfur_ui_slider *steps = NULL;
    sulfur_ui_slider *exposure = NULL;
    sulfur_svg *skin = NULL;
    sulfur_status status;
    if (windowed) {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur SVG Sliders";
        config.width = 300U;
        config.height = 220U;
        status = sulfur_window_context_create(&window_context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(window_context, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(window_context, &graphics);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(window, &pane);
        }
    } else {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, 300U, 220U, &target);
        }
    }
    if (unavailable(status) || (windowed && status == SULFUR_STATUS_UNSUPPORTED)) {
        puts("SKIP: Vulkan Graphics or the Wayland session is unavailable");
        sulfur_window_destroy(window);
        sulfur_window_context_destroy(window_context);
        if (!windowed && graphics != NULL) {
            (void)sulfur_graphics_context_destroy(graphics);
        }
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    sulfur_ui_config config = {
        .events = events, .graphics = graphics,
        .context_id = 91U, .width = 300.0, .height = 220.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_slider_event_type,
            0, on_slider, NULL, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &volume);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(volume),
            (sulfur_ui_rect){20.0, 20.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(volume, 0.0, 1.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(volume, 0.75, true);
    }
    const char artwork[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
        "<rect id='background' width='20' height='20' rx='2' fill='#182433'/>"
        "<rect id='track' width='20' height='20' rx='2' fill='#455b71'/>"
        "<rect id='fill' width='20' height='20' rx='2' fill='#52dfbe'/>"
        "<circle id='handle' cx='10' cy='10' r='8' fill='#fff2b7'/>"
        "<circle id='pressed' cx='10' cy='10' r='8' fill='#ffb078'/>"
        "<rect id='tick' width='20' height='20' fill='#a2bfcd'/>"
        "<path id='foreground' d='M1 1h18' stroke='#fff' stroke-opacity='.3'/>"
        "<rect id='focus' x='.5' y='.5' width='19' height='19' rx='2' "
        "fill='none' stroke='#ffff97'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_memory(artwork, sizeof(artwork) - 1U, &skin);
    }
    const char *layer_ids[SULFUR_UI_SLIDER_LAYER_COUNT] = {
        [SULFUR_UI_SLIDER_BACKGROUND] = "background",
        [SULFUR_UI_SLIDER_TRACK] = "track",
        [SULFUR_UI_SLIDER_FILLED_TRACK] = "fill",
        [SULFUR_UI_SLIDER_HANDLE] = "handle",
        [SULFUR_UI_SLIDER_TICK] = "tick",
        [SULFUR_UI_SLIDER_FOREGROUND] = "foreground",
        [SULFUR_UI_SLIDER_FOCUS_INDICATOR] = "focus",
    };
    for (sulfur_ui_slider_layer layer = SULFUR_UI_SLIDER_BACKGROUND;
         status == SULFUR_STATUS_SUCCESS && layer < SULFUR_UI_SLIDER_LAYER_COUNT; ++layer) {
        status = sulfur_ui_slider_set_skin_svg(volume, layer, SULFUR_UI_VISUAL_NORMAL,
            skin, layer_ids[layer], SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(volume, SULFUR_UI_SLIDER_HANDLE,
            SULFUR_UI_VISUAL_PRESSED, skin, "pressed", SULFUR_UI_SKIN_CONTAIN,
            (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_ticks(volume, 5U, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value_display(volume, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &steps);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(steps),
            (sulfur_ui_rect){20.0, 80.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(steps, 0.0, 10.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_step(steps, 3.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(steps, 8.0, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &exposure);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_orientation(exposure,
            SULFUR_UI_SLIDER_VERTICAL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_reversed(exposure, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(exposure, -5.0, 5.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(exposure),
            (sulfur_ui_rect){230.0, 20.0, 32.0, 160.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui, sulfur_ui_slider_control(steps), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_input_event right = {
            .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = 106U,
        };
        bool handled = false;
        status = sulfur_ui_handle_input(ui, &right, &handled);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (windowed && status == SULFUR_STATUS_SUCCESS) {
        uint32_t presented = 0U;
        const struct timespec delay = {.tv_nsec = 16000000L};
        while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_poll_events(window_context);
            sulfur_window_info info = {0};
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_info(window, &info);
            }
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
                break;
            }
            if (info.logical_width == 0U || info.logical_height == 0U) {
                (void)nanosleep(&delay, NULL);
                continue;
            }
            status = sulfur_window_frame_begin(window, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_frame_begin(pane, &target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = render(ui, target, info.logical_width, info.logical_height, info.display_scale);
                    sulfur_status end = sulfur_pane_frame_end(pane);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = end;
                    }
                }
                sulfur_status end = sulfur_window_frame_end(window);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = end;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS && ++presented == frame_limit) {
                break;
            }
            (void)nanosleep(&delay, NULL);
        }
        printf("Presented %u slider frames\n", presented);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(target, 300U, 220U, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = render(ui, target, 300U, 220U, 1.0);
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
    }
    if (windowed) {
        sulfur_window_destroy(window);
    } else {
        sulfur_graphics_target_destroy(target);
    }
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(skin);
    sulfur_event_context_destroy(events);
    sulfur_window_context_destroy(window_context);
    if (!windowed && graphics != NULL) {
        sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "slider example failed: %d\n", (int)status);
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
