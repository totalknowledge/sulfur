#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

sulfur_status sulfur_ui_example_open(const char *title, uint32_t width, uint32_t height,
    sulfur_event_loop *loop, sulfur_window_context **windows, sulfur_window **window,
    sulfur_input_context **input, sulfur_graphics_context **graphics);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);
sulfur_status sulfur_ui_example_dispatch(sulfur_event_loop *loop, sulfur_event_context *events);

typedef struct observations {
    uint64_t context_id;
    size_t activations;
} observations;

static sulfur_event_flow observe(const void *payload, void *user)
{
    observations *observed = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        observed->context_id = event->context_id;
        ++observed->activations;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render_pane(sulfur_pane *pane, sulfur_ui_context *ui,
    sulfur_graphics_color background, sulfur_graphics_color accent)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target, background);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 320.0f, 0.0f, 200.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 12.0f, 12.0f,
            296.0f, 176.0f, 14.0f, accent);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
    if (active) {
        sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

static int run_headless(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *lower = NULL;
    sulfur_pane *upper = NULL;
    sulfur_graphics_target *composite = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_context *lower_ui = NULL;
    sulfur_ui_context *upper_ui = NULL;
    sulfur_ui_button *lower_button = NULL;
    sulfur_ui_button *upper_button = NULL;
    observations observed = {0};
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &lower);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &upper);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 480U, 280U,
                                                          &composite);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_attach_event_loop(input, loop);
    sulfur_input_control control = {
        .kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 272U,
    };
    sulfur_input_device_information device = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .virtual_device = true,
    };
    sulfur_input_device_id device_id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &device, &control, 1U,
            &device_id);
    }
    sulfur_ui_configuration lower_config = {
        .events = events, .input = input, .graphics = graphics,
        .context_id = 4U, .window_id = 1U,
        .width = 320.0, .height = 200.0, .input_priority = 100,
    };
    sulfur_ui_configuration upper_config = lower_config;
    upper_config.context_id = 5U;
    upper_config.origin_x = 160.0;
    upper_config.origin_y = 80.0;
    upper_config.input_priority = 200;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&lower_config, &lower_ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&upper_config, &upper_ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(lower_ui, &lower_button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(lower_button, "Behind");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(lower_button,
        (sulfur_ui_rect){180.0, 100.0, 110.0, 50.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(upper_ui, &upper_button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(upper_button, "Front");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(upper_button,
        (sulfur_ui_rect){20.0, 20.0, 110.0, 50.0});
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events,
        &sulfur_ui_event_type, 0, observe, &observed, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_pane(lower, lower_ui,
            (sulfur_graphics_color){0.12f, 0.18f, 0.27f, 1.0f},
            (sulfur_graphics_color){0.20f, 0.37f, 0.53f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_pane(upper, upper_ui,
            (sulfur_graphics_color){0.18f, 0.10f, 0.25f, 0.85f},
            (sulfur_graphics_color){0.48f, 0.20f, 0.56f, 0.85f});
    }
    const float positions[] = {0.0f, 0.0f, 320.0f, 0.0f, 320.0f, 200.0f, 0.0f, 200.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    sulfur_graphics_texture *lower_texture = NULL;
    sulfur_graphics_texture *upper_texture = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_texture(lower, &lower_texture);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_texture(upper, &upper_texture);
    bool frame_active = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(composite, 480U, 280U, 1U);
        frame_active = status == SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(composite,
            (sulfur_graphics_color){0.05f, 0.06f, 0.08f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(composite,
            0.0f, 480.0f, 0.0f, 280.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(composite, quad, lower_texture,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(composite,
            sulfur_transform_translation_f32((sulfur_vec3f){160.0f, 80.0f, 0.0f}));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(composite, quad, upper_texture,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (frame_active) {
        sulfur_status end = sulfur_graphics_end(composite);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(composite);
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .device_id = device_id,
        .window_id = 1U, .x = 190.0, .y = 110.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device_id,
        .window_id = 1U, .control_index = 0U,
    };
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &moved);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &pressed);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &released);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    sulfur_ui_context_destroy(upper_ui);
    sulfur_ui_context_destroy(lower_ui);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_graphics_target_destroy(composite);
    sulfur_pane_destroy(upper);
    sulfur_pane_destroy(lower);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS || observed.activations != 1U ||
        observed.context_id != 5U) {
        fprintf(stderr, "UI panes example failed: %d, %zu activations in context %llu\n",
            status, observed.activations, (unsigned long long)observed.context_id);
        return 1;
    }
    puts("Rendered overlapping virtual panes; the front UI context received input");
    return 0;
}

typedef struct pane_demo {
    const char *name;
    sulfur_window_rect bounds;
    sulfur_graphics_color color;
    sulfur_ui_rect button_bounds;
    sulfur_pane *pane;
    sulfur_ui_context *ui;
} pane_demo;

typedef struct pane_gallery {
    sulfur_window *window;
    sulfur_pane *background;
    sulfur_pane *texture_view;
    pane_demo panels[3];
    const char *last_activation;
    size_t activations;
    bool redraw;
} pane_gallery;

static sulfur_event_flow pane_window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    pane_gallery *gallery = user;
    if (event->window == gallery->window) gallery->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow pane_interacted(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    pane_gallery *gallery = user;
    if (event->context_id < 1U || event->context_id > 3U) return SULFUR_EVENT_CONTINUE;
    size_t panel = (size_t)event->context_id - 1U;
    if (event->kind == SULFUR_UI_FOCUS_GAINED) {
        for (size_t i = 0U; i < 3U; ++i) {
            if (i != panel) (void)sulfur_ui_focus_control(gallery->panels[i].ui, NULL, false);
        }
    } else if (event->kind == SULFUR_UI_ACTIVATED) {
        gallery->last_activation = gallery->panels[panel].name;
        ++gallery->activations;
        gallery->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status draw_panel(pane_demo *panel, double scale, bool window_pane)
{
    if (window_pane && !sulfur_ui_is_dirty(panel->ui)) {
        sulfur_status status = sulfur_pane_frame_reuse(panel->pane);
        if (status != SULFUR_STATUS_RESOURCE_BUSY) return status;
    }
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(panel->pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float width = (float)panel->bounds.width;
    float height = (float)panel->bounds.height;
    status = sulfur_graphics_clear(target, panel->color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_ellipse(target, width - 70, window_pane ? -54 : height - 58,
            136, 114, (sulfur_graphics_color){.80f, .88f, 1, .16f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target, panel->name, 16, 29, 20, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(panel->ui, target, scale);
    sulfur_status end = sulfur_pane_frame_end(panel->pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status draw_background(const pane_gallery *gallery, const sulfur_window_information *info)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(gallery->background, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){.08f, .11f, .17f, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, (float)info->logical_width,
                                                  0, (float)info->logical_height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target, "Pane composition", 24, 39, 25, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target,
            "Select a pane's button. The circles show clipping at the pane edges.", 24, 68, 15, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_render_stats stats;
        status = sulfur_window_get_render_stats(gallery->window, &stats);
        if (status == SULFUR_STATUS_SUCCESS) {
            char result[180];
            snprintf(result, sizeof result, "Last activation %s   |   Activations %zu   |   Retained pane hits %llu",
                gallery->last_activation, gallery->activations, (unsigned long long)stats.cache_hits);
            status = sulfur_ui_example_label(target, result, 24, 453, 15, true);
        }
    }
    sulfur_status end = sulfur_pane_frame_end(gallery->background);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status draw_panes(pane_gallery *gallery, const sulfur_window_information *info)
{
    pane_demo *virtual_panel = &gallery->panels[2];
    bool refresh_texture = sulfur_ui_is_dirty(virtual_panel->ui);
    sulfur_status status = refresh_texture ? draw_panel(virtual_panel, 1.0, false)
                                           : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS && refresh_texture) {
        status = sulfur_pane_invalidate(gallery->texture_view);
    }
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_frame_begin(gallery->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = draw_background(gallery, info);
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_panel(&gallery->panels[i], info->display_scale, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_reuse(gallery->texture_view);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            sulfur_graphics_texture *texture = NULL;
            status = sulfur_pane_get_texture(virtual_panel->pane, &texture);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_frame_begin(gallery->texture_view, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                float width = (float)virtual_panel->bounds.width;
                float height = (float)virtual_panel->bounds.height;
                status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_masked(target, 0, 0, width, height, texture,
                        SULFUR_GRAPHICS_FILTER_LINEAR, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                        SULFUR_GRAPHICS_MASK_ALPHA, 1);
                }
                sulfur_status end = sulfur_pane_frame_end(gallery->texture_view);
                if (status == SULFUR_STATUS_SUCCESS) status = end;
            }
        }
    }
    sulfur_status end = sulfur_window_frame_end(gallery->window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--headless") == 0) return run_headless();
    uint32_t limit;
    if (!sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: panes [--headless | --window | --once | --frames N]\n", stderr);
        return 1;
    }
    pane_gallery gallery = {
        .panels = {
            {.name = "Direct pane", .bounds = {24, 96, 342, 164},
             .color = {.14f, .27f, .43f, 1}, .button_bounds = {28, 109, 260, 43}},
            {.name = "Buffered pane", .bounds = {224, 167, 348, 167},
             .color = {.23f, .20f, .42f, 1}, .button_bounds = {12, 34, 146, 50}},
            {.name = "Virtual pane texture", .bounds = {480, 267, 256, 149},
             .color = {.13f, .37f, .34f, 1}, .button_bounds = {18, 66, 161, 44}},
        },
        .last_activation = "none", .redraw = true,
    };
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_window_information info = {0};
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_open("Sulfur UI Panes", 760U, 477U, loop, &windows,
                                       &gallery.window, &input, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(gallery.window, &info);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_default_pane(gallery.window, &gallery.background);
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        pane_demo *panel = &gallery.panels[i];
        const sulfur_pane_configuration pane_config = {
            .bounds = panel->bounds, .stacking_order = (int32_t)i + 1,
            .visible = true, .buffered = i == 1U,
        };
        status = sulfur_pane_create(gallery.window, &pane_config,
            i == 2U ? &gallery.texture_view : &panel->pane);
        if (status == SULFUR_STATUS_SUCCESS && i == 2U) {
            status = sulfur_pane_create_virtual(graphics, panel->bounds.width,
                panel->bounds.height, &panel->pane);
        }
        const sulfur_ui_configuration ui_config = {
            .events = events, .loop = loop, .input = input, .graphics = graphics,
            .context_id = i + 1U, .window_id = info.id, .input_priority = (int)i + 1,
            .origin_x = panel->bounds.x, .origin_y = panel->bounds.y,
            .width = panel->bounds.width, .height = panel->bounds.height,
        };
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&ui_config, &panel->ui);
        sulfur_ui_button *button = NULL;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(panel->ui, &button);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(button, "Activate");
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(button, panel->button_bounds);
    }
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_window_event_type,
        0, pane_window_changed, &gallery, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_ui_event_type,
        0, pane_interacted, &gallery, &subscription);
    size_t frames = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(gallery.window)) {
        status = sulfur_window_get_information(gallery.window, &info);
        bool dirty = gallery.redraw;
        for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_ui_last_error(gallery.panels[i].ui);
            dirty |= sulfur_ui_is_dirty(gallery.panels[i].ui);
        }
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized && (limit != 0U || dirty)) {
            status = draw_panes(&gallery, &info);
            if (status == SULFUR_STATUS_SUCCESS) ++frames;
            gallery.redraw = false;
            if (limit != 0U && frames >= limit) break;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = limit != 0U && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_dispatch(loop, events);
    }
    sulfur_window_destroy(gallery.window);
    sulfur_pane_destroy(gallery.panels[2].pane);
    for (size_t i = 0U; i < 3U; ++i) sulfur_ui_context_destroy(gallery.panels[i].ui);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur UI Panes failed: %s. Window mode requires a native display and Vulkan.\n",
            sulfur_status_string(status));
        return 1;
    }
    printf("Sulfur UI Panes: %zu window frames at %.1fx\n", frames, info.display_scale);
    return 0;
}
