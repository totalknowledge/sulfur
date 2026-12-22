#include <sulfur/ui.h>

#include <stdio.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static sulfur_status draw_frame(sulfur_ui_context *ui,
    sulfur_graphics_target *target, uint32_t scale)
{
    sulfur_status status = sulfur_graphics_begin(target, 200U, 200U, (float)scale);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 200.0f, 0.0f, 200.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(ui, target, (float)scale);
    }
    if (active) {
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_wait(target);
    }
    return status;
}

static sulfur_status check_pixel(sulfur_graphics_target *target,
    uint32_t size, uint32_t x, uint32_t y, uint8_t red, uint8_t green, uint8_t blue)
{
    uint8_t pixels[400U * 400U * 4U];
    sulfur_status status = sulfur_graphics_target_read_rgba8(
        target, pixels, (size_t)size * size * 4U);
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint8_t *pixel = pixels + ((size_t)y * size + x) * 4U;
        if (pixel[0] != red || pixel[1] != green || pixel[2] != blue || pixel[3] != 255U) {
            fprintf(stderr, "slider pixel %u,%u was %u,%u,%u,%u\n",
                x, y, pixel[0], pixel[1], pixel[2], pixel[3]);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    return status;
}

static sulfur_status check_handle_outline(sulfur_ui_context *ui, sulfur_ui_slider *slider,
    sulfur_graphics_target *target)
{
    uint8_t pixels[200][200][4];
    sulfur_status status = sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof pixels);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t edge[] = {pixels[36][91][0], pixels[36][91][1], pixels[36][91][2]};
    status = sulfur_ui_slider_set_handle_outline(slider, 0, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof pixels);
    }
    if (status == SULFUR_STATUS_SUCCESS && pixels[36][91][0] < edge[0] + 30) {
        fputs("Expected the default outline to disappear at zero width\n", stderr);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_color color = {0, 1, 0, 1};
        status = sulfur_ui_slider_set_handle_outline(slider, 3, &color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200, 92, 36, 0, 255, 0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_handle_outline(slider, 1, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200, 91, 36, edge[0], edge[1], edge[2]);
    }
    return status;
}

static sulfur_status check_value_label(sulfur_graphics_target *target)
{
    uint8_t pixels[200U * 200U * 4U];
    sulfur_status status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (size_t y = 20U; y < 32U; ++y) {
        for (size_t x = 160U; x < 180U; ++x) {
            if (pixels[(y * 200U + x) * 4U] < 200U) return SULFUR_STATUS_SUCCESS;
        }
    }
    fputs("Slider value label did not render inside the control's right edge\n", stderr);
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_slider *slider = NULL;
    sulfur_svg *svg = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 200U, 200U,
            &target);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    sulfur_ui_configuration config = {
        .events = events, .graphics = graphics,
        .context_id = 81U, .width = 200.0, .height = 200.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(ui, &slider);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
            (sulfur_ui_rect){20.0, 20.0, 160.0, 32.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(slider, 50.0, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value_display(slider, true);
    }
    const char artwork[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 10' preserveAspectRatio='none'>"
        "<rect id='track' width='10' height='10' fill='blue'/>"
        "<rect id='handle' width='10' height='10' fill='magenta'/>"
        "<rect id='fill' width='10' height='10' fill='red'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(artwork, &svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(slider, SULFUR_UI_SLIDER_TRACK,
            SULFUR_UI_VISUAL_NORMAL, svg, "track", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(slider, SULFUR_UI_SLIDER_FILLED_TRACK,
            SULFUR_UI_VISUAL_NORMAL, svg, "fill", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200U, 45U, 36U, 255U, 0U, 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200U, 145U, 36U, 0U, 0U, 255U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_value_label(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_handle_outline(ui, slider, target);
    }
    const char css[] = "#fill { fill: lime; }";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_set_stylesheet(svg, css, sizeof(css) - 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(slider, 90.0, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200U, 145U, 36U, 0U, 255U, 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_resize(target, 400U, 400U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 2U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 400U, 290U, 72U, 0U, 255U, 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_resize(target, 200U, 200U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_orientation(slider,
            SULFUR_UI_SLIDER_VERTICAL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_reversed(slider, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
            (sulfur_ui_rect){80.0, 20.0, 32.0, 160.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui, sulfur_ui_slider_control(slider),
            true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_ticks(slider, 5U, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range_mode(slider, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_selection(slider, 20, 80, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(slider, SULFUR_UI_SLIDER_HANDLE,
            SULFUR_UI_VISUAL_NORMAL, svg, "handle", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    for (int pass = 0; pass < 2 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        bool vertical = pass == 0;
        if (!vertical) {
            status = sulfur_ui_slider_set_orientation(slider, SULFUR_UI_SLIDER_HORIZONTAL);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(slider),
                    (sulfur_ui_rect){20.0, 20.0, 160.0, 32.0});
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_frame(ui, target, 1U);
        }
        const uint32_t along[] = {40, 57, 100, 143, 160};
        const uint8_t colors[][3] = {{0, 0, 255}, {255, 0, 255}, {0, 255, 0}, {255, 0, 255}, {0, 0, 255}};
        for (size_t i = 0; i < 5 && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = check_pixel(target, 200, vertical ? 96 : along[i], vertical ? along[i] : 36,
                colors[i][0], colors[i][1], colors[i][2]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_selection(slider, 50, 50, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(ui, target, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200, 100, 36, 255, 0, 255);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = check_pixel(target, 200, 140, 36, 0, 0, 255);
    }
    sulfur_ui_context_destroy(ui);
    sulfur_svg_destroy(svg);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Vulkan slider rendering failed: %d\n", (int)status);
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
