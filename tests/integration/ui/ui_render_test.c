#include <sulfur/ui.h>

#include "graphics/graphics_internal.h"
#include "ui/ui_internal.h"

#include <stdio.h>
#include <string.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static sulfur_status frame(sulfur_ui_context *ui, sulfur_graphics_target *target,
                            float scale)
{
    sulfur_status status = sulfur_graphics_begin(target, 160U, 100U, scale);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 160.0f, 0.0f, 100.0f);
    }
    sulfur_mat4f mapping = sulfur_transform_translation_f32(
        (sulfur_vec3f){5.0f, 7.0f, 0.0f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(target, mapping);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, scale);
    sulfur_mat4f after = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_mapping(target, &after);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        memcmp(&mapping, &after, sizeof(mapping)) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (active) {
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    return status;
}

static sulfur_status test_layout_pixels(sulfur_graphics_context *graphics)
{
    sulfur_pane *viewport = NULL;
    sulfur_pane *child = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_create_detached(&viewport);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create_detached(&child);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(viewport, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .overflow = SULFUR_LAYOUT_SCROLL,
            .padding = {2, 2, 2, 2}, .border = {2, 2, 2, 2}});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_appearance(viewport, &(sulfur_pane_appearance){
            .background = {0, 0, 1, 1}, .border = {1, 0, 0, 1}, .opacity = 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_appearance(child, &(sulfur_pane_appearance){
            .background = {0, 1, 0, 1}, .opacity = 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(viewport, child, 0, &(sulfur_layout_item){
            .width = {SULFUR_LAYOUT_SIZE_FIXED, 80}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 80}});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(viewport, (sulfur_layout_rect){8, 8, 48, 48});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_scroll(viewport, 12, 12);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics, 64, 64, &target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_begin(target, 64, 64, 1);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1});
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_orthographic(target, 0, 64, 0, 64);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_draw_background(viewport, target);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_draw_background(child, target);
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    uint8_t pixels[64 * 64 * 4];
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels);
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint8_t *border = pixels + (9 * 64 + 20) * 4;
        const uint8_t *padding = pixels + (11 * 64 + 20) * 4;
        const uint8_t *content = pixels + (13 * 64 + 20) * 4;
        const uint8_t *outside = pixels + (57 * 64 + 20) * 4;
        if (border[0] < 230 || border[1] > 20 ||
            padding[2] < 230 || padding[1] > 20 ||
            content[1] < 230 || content[0] > 20 ||
            outside[0] > 20 || outside[1] > 20 || outside[2] > 20) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_graphics_target_destroy(target);
    sulfur_pane_destroy(child);
    sulfur_pane_destroy(viewport);
    return status;
}

static sulfur_status test_color_selector(sulfur_graphics_context *graphics, sulfur_event_context *events)
{
    enum { width = 620, height = 420 };
    sulfur_ui_context *ui = NULL;
    sulfur_ui_modal *modal = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_ui_context_create(&(sulfur_ui_configuration){
        .graphics = graphics, .events = events, .context_id = 56, .width = width, .height = height,
    }, &ui);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_color_selector_create(ui, &(sulfur_ui_color_selector_configuration){
            .initial_color = {1, 0, 0, 0.5f}}, &modal);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_open(modal);
    }
    sulfur_ui_control *plane = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_get_focus(ui, &plane);
    }
    for (int pass = 0; pass < 2 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        status = sulfur_ui_set_theme(ui, pass == 0 ? SULFUR_UI_THEME_LIGHT : SULFUR_UI_THEME_DARK);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_begin(target, width, height, 1);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_render(ui, target, 1);
            }
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        static uint8_t pixels[height][width][4];
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof pixels);
        }
        sulfur_ui_rect b;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_get_bounds(plane, &b);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            if (b.x < 0 || b.y < 0 || b.x + b.width > width || b.y + b.height > height ||
                b.width < 160 || b.height < 120) {
                fprintf(stderr, "Color plane bounds %g %g %g %g\n", b.x, b.y, b.width, b.height);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
            const uint8_t *white = pixels[(size_t)b.y + 20][(size_t)b.x + 20];
            const uint8_t *red = pixels[(size_t)b.y + 20][(size_t)(b.x + b.width) - 20];
            const uint8_t *black = pixels[(size_t)(b.y + b.height) - 20][(size_t)b.x + 20];
            const uint8_t *middle = pixels[(size_t)(b.y + b.height / 2)][(size_t)(b.x + b.width / 2)];
            if (middle[0] < 124 || middle[0] > 131 || middle[1] < 60 || middle[1] > 68 ||
                middle[2] < 60 || middle[2] > 68 || white[0] < 210 || white[1] < 210 || white[2] < 210 ||
                red[0] < 210 || red[1] > 40 || red[2] > 40 ||
                black[0] > 40 || black[1] > 40 || black[2] > 40) {
                fprintf(stderr, "Color plane pass %d: white %u %u %u, red %u %u %u, black %u %u %u, center %u %u %u\n",
                    pass, white[0], white[1], white[2], red[0], red[1], red[2], black[0], black[1], black[2],
                    middle[0], middle[1], middle[2]);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_ui_context_destroy(ui);
    sulfur_graphics_target_destroy(target);
    return status;
}

static sulfur_status render_readback(sulfur_ui_context *ui, sulfur_graphics_target *target,
    uint32_t width, uint32_t height, uint8_t *pixels, size_t size)
{
    sulfur_status status = sulfur_graphics_begin(target, width, height, 1U);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, (float)width, 0.0f, (float)height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(ui, target, 1.0);
    }
    if (active) {
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(target, pixels, size);
    }
    return status;
}

static sulfur_status test_preview_render_pixels(sulfur_graphics_context *graphics,
    sulfur_event_context *events)
{
    enum { width = 160, height = 80 };
    sulfur_ui_context *ui = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_ui_button *normal = NULL;
    sulfur_ui_button *hidden = NULL;
    sulfur_ui_button *visible = NULL;
    sulfur_status status = sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 73U,
        .width = width, .height = height,
    }, &ui);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &normal);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &hidden);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &visible);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(normal, (sulfur_ui_rect){10, 10, 40, 40});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(hidden, (sulfur_ui_rect){60, 10, 40, 40});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(visible, (sulfur_ui_rect){110, 10, 40, 40});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_visible(hidden, false);

    uint8_t base[width * height * 4];
    uint8_t hovered[width * height * 4];
    uint8_t pressed[width * height * 4];
    uint8_t focused[width * height * 4];
    uint8_t revealed[width * height * 4];

    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_readback(ui, target, width, height, base, sizeof base);
    }
    /* Theme-derived hovered/pressed/focus visual-state overrides render distinctly. */
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_visual_state_override(
            sulfur_ui_button_control(normal), true, SULFUR_UI_VISUAL_HOVERED);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_readback(ui, target, width, height, hovered, sizeof hovered);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_visual_state_override(
            sulfur_ui_button_control(normal), true, SULFUR_UI_VISUAL_PRESSED);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_readback(ui, target, width, height, pressed, sizeof pressed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_visual_state_override(
            sulfur_ui_button_control(normal), true, SULFUR_UI_VISUAL_FOCUS);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_readback(ui, target, width, height, focused, sizeof focused);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_visual_state_override(
            sulfur_ui_button_control(normal), false, SULFUR_UI_VISUAL_NORMAL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_preview_options(ui,
            &(sulfur_ui_preview_options){.show_hidden = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_readback(ui, target, width, height, revealed, sizeof revealed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint8_t *base_normal = base + (30 * width + 30) * 4;
        const uint8_t *hover_normal = hovered + (30 * width + 30) * 4;
        const uint8_t *press_normal = pressed + (30 * width + 30) * 4;
        const uint8_t *base_edge = base + (11 * width + 30) * 4;
        const uint8_t *focus_edge = focused + (11 * width + 30) * 4;
        const uint8_t *base_hidden = base + (30 * width + 80) * 4;
        const uint8_t *rev_hidden = revealed + (30 * width + 80) * 4;
        const uint8_t *base_visible = base + (30 * width + 130) * 4;
        const uint8_t *rev_visible = revealed + (30 * width + 130) * 4;
        bool ok = hover_normal[0] > base_normal[0] &&
            press_normal[0] < base_normal[0] &&
            focus_edge[2] > base_edge[2] + 30 &&
            base_hidden[0] < 10 &&
            rev_hidden[0] > 10 && rev_hidden[0] < rev_visible[0] &&
            rev_visible[0] == base_visible[0] &&
            rev_visible[1] == base_visible[1] &&
            rev_visible[2] == base_visible[2];
        if (!ok) {
            fprintf(stderr,
                "preview render mismatch: base=%u hover=%u press=%u edge=%u->%u "
                "hidden=%u->%u visible=%u->%u\n",
                base_normal[0], hover_normal[0], press_normal[0],
                base_edge[2], focus_edge[2],
                base_hidden[0], rev_hidden[0],
                base_visible[0], rev_visible[0]);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_ui_context_destroy(ui);
    sulfur_graphics_target_destroy(target);
    return status;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_ui_checkbox *checkbox = NULL;
    sulfur_svg *hit_svg = NULL;
    sulfur_image *icon = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 160U, 100U,
                                                          &target);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = test_layout_pixels(graphics);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_color_selector(graphics, events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_preview_render_pixels(graphics, events);
    }
    sulfur_ui_configuration config = {
        .events = events, .graphics = graphics,
        .context_id = 55U, .width = 160.0, .height = 100.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    sulfur_ui_control *label = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_label_create(ui, &label);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_text(label, "Ready");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(label, (sulfur_ui_rect){5, 60, 95, 35});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_TEXT, .values.text = {1, 0, 0, 1},
        };
        status = sulfur_ui_control_set_style(label, &style);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 1.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        uint8_t pixels[160 * 100 * 4];
        status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels));
        size_t ink = 0;
        for (size_t y = 60; status == SULFUR_STATUS_SUCCESS && y < 95; ++y) {
            for (size_t x = 5; x < 100; ++x) {
                const uint8_t *pixel = pixels + (y * 160 + x) * 4;
                ink += pixel[0] > 200 && pixel[1] < 40 && pixel[2] < 40 && pixel[3] > 180;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (ink < 15 || ink > 500)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    for (int pass = 0; status == SULFUR_STATUS_SUCCESS && pass < 3; ++pass) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_TEXT | SULFUR_UI_STYLE_TEXT_SHADOW, .values.text = {1, 0, 0, 1},
            .values.text_shadow = {.color = {0, 0, 1, 1}, .offset_x = 3.0f, .offset_y = 3.0f,
                .blur = pass == 0 ? 0.0f : 2.0f},
        };
        status = sulfur_ui_control_set_style(label, &style);
        double scale = pass == 2 ? 2.0 : 1.0;
        const uint32_t cached_textures = graphics->cached_texture_count;
        if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, scale);
        if (status == SULFUR_STATUS_SUCCESS && pass != 0) status = frame(ui, target, scale);
        if (status == SULFUR_STATUS_SUCCESS &&
            graphics->cached_texture_count != cached_textures + (pass == 0 ? 0U : 1U)) {
            fprintf(stderr, "text shadow pass %d: cached textures %u -> %u\n", pass, cached_textures,
                graphics->cached_texture_count);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        static uint8_t pixels[320 * 200 * 4];
        const size_t width = 160U * (size_t)scale, height = 100U * (size_t)scale;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_read_rgba8(target, pixels, width * height * 4U);
        }
        size_t ink = 0, shadow = 0, soft = 0;
        for (size_t y = 0; status == SULFUR_STATUS_SUCCESS && y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const uint8_t *pixel = pixels + (y * width + x) * 4;
                ink += pixel[0] > 200 && pixel[1] < 40 && pixel[2] < 40;
                unsigned blue = (unsigned)pixel[2] * pixel[3] / 255U;
                shadow += blue > 200 && pixel[0] < 40 && pixel[1] < 40;
                soft += blue > 20 && blue < 160 && pixel[0] < 40;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (ink < 15 || (pass == 0 ? shadow < 5 : soft < 20))) {
            fprintf(stderr, "text shadow pass %d: ink %zu shadow %zu soft %zu\n", pass, ink, shadow, soft);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_ui_label_destroy(label);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(button,
        (sulfur_ui_rect){20.0, 20.0, 80.0, 40.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(button, "Go");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_decode_data_uri(
            "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAASCAIAAADOjonJAAAAUUlEQVR4nGPQbjlOIdIsDwIiBqqYQqlBcFNINuj/RW9kNMgNAmKqGUS8WYQNIsYsZG2YiAGZQ7Yp6AbhMougKVgMwjSLGFOwG0QeGjWIjgYBANbxC5w2/f1BAAAAAElFTkSuQmCC", 24U, 432U, &icon);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_image_data(button, icon);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_content_layout(button, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(ui, &checkbox);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(checkbox),
            (sulfur_ui_rect){110.0, 20.0, 40.0, 40.0});
    }
    const char checkbox_skin[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<rect width='18' height='18' rx='4' fill='#2679c2'/>"
        "<path d='m4 9 3 3 7-7' fill='none' stroke='white' stroke-width='2'/>"
        "</svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_memory(checkbox,
            SULFUR_UI_CHECKBOX_INDICATOR, SULFUR_UI_CHECKBOX_CHECKED,
            SULFUR_UI_CHECKBOX_NORMAL, checkbox_skin,
            sizeof(checkbox_skin) - 1U, NULL,
            SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(checkbox,
            SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    const char skin[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='80' height='40'>"
        "<rect width='80' height='40' rx='8' fill='#3998cf'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_skin_memory(button,
            SULFUR_UI_VISUAL_NORMAL, skin, sizeof(skin) - 1U, NULL,
            SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    const char overlay[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='80' height='40'>"
        "<path d='M10 5H70' stroke='#ffffff' stroke-width='2'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_overlay_memory(button,
            SULFUR_UI_VISUAL_NORMAL, overlay, sizeof(overlay) - 1U, NULL,
            SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 1.0);
    sulfur_graphics_texture *cached = NULL;
    sulfur_graphics_texture *cached_overlay = NULL;
    sulfur_graphics_texture *cached_checkbox = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        cached = button->skins[SULFUR_UI_VISUAL_NORMAL].texture;
        cached_overlay = button->overlays[SULFUR_UI_VISUAL_NORMAL].texture;
        cached_checkbox = checkbox->skins.entries[0].skin.texture;
        if (cached == NULL || button->skins[SULFUR_UI_VISUAL_NORMAL].raster_width != 80U ||
            cached_overlay == NULL ||
            button->overlays[SULFUR_UI_VISUAL_NORMAL].raster_width != 80U ||
            cached_checkbox == NULL ||
            sulfur_ui_is_dirty(ui)) status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 1.0);
    if (status == SULFUR_STATUS_SUCCESS &&
        (button->skins[SULFUR_UI_VISUAL_NORMAL].texture != cached ||
         button->overlays[SULFUR_UI_VISUAL_NORMAL].texture != cached_overlay ||
         checkbox->skins.entries[0].skin.texture != cached_checkbox)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS &&
        (button->skins[SULFUR_UI_VISUAL_NORMAL].raster_width != 160U ||
         button->overlays[SULFUR_UI_VISUAL_NORMAL].raster_width != 160U ||
         checkbox->skins.entries[0].skin.raster_width != 36U)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 80 40'>"
            "<defs><mask id='m' mask-type='alpha'><rect width='40' height='40'/></mask></defs>"
            "<rect id='hit' width='80' height='40' mask='url(#m)'/></svg>", &hit_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_hit_svg(sulfur_ui_button_control(button), hit_svg, "hit", 127U);
    }
    sulfur_ui_control *hit = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_hit_test(ui, 40.0, 40.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS && hit != sulfur_ui_button_control(button)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_image *cached_hit = button == NULL ? NULL : button->control.hit_mask;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_hit_test(ui, 80.0, 40.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS &&
            (hit != NULL || cached_hit == NULL || cached_hit != button->control.hit_mask ||
             button->control.hit_mask_width != 160U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    const char css[] = "#hit { mask: none; }";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_set_stylesheet(hit_svg, css, sizeof(css) - 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_hit_test(ui, 80.0, 40.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS && hit != sulfur_ui_button_control(button)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui, sulfur_ui_button_control(button), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_enabled(button, false);
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(checkbox,
            SULFUR_UI_CHECKBOX_INDETERMINATE, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(ui,
            sulfur_ui_checkbox_control(checkbox), true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = frame(ui, target, 2.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(checkbox, SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_begin(target, 160U, 100U, 1.0f);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, 160.0f, 0.0f, 100.0f);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0f);
        sulfur_ui_button_destroy(button);
        sulfur_ui_context_destroy(ui);
        ui = NULL;
        sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_ui_context_destroy(ui);
    sulfur_image_destroy(icon);
    sulfur_svg_destroy(hit_svg);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "UI render integration failed: %d\n", status);
        return 1;
    }
    return 0;
}
