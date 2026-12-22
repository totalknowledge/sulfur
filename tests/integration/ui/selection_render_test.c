#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "ui/ui_internal.h"

enum { width = 240, height = 144 };

static uint64_t test_clock(void *user)
{
    return *(uint64_t *)user;
}

static void render(sulfur_ui_context *ui, sulfur_graphics_target *target, float scale, uint8_t *pixels)
{
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_orthographic(target, 0.0f, width, 0.0f, height), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_render(ui, target, scale), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, width * height * 4U), SULFUR_STATUS_SUCCESS);
}

static const uint8_t *pixel(const uint8_t *pixels, sulfur_ui_control *control, double dx, double dy)
{
    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(control, &bounds), SULFUR_STATUS_SUCCESS);
    int x = (int)(bounds.x + dx);
    int y = (int)(bounds.y + dy);
    assert_true(x >= 0 && x < width && y >= 0 && y < height);
    return pixels + (y * width + x) * 4;
}

static const char raster_artwork[] = "P6\n3 3\n255\n"
    "\xff\x00\x00" "\x00\x00\xff" "\xff\x00\x00"
    "\x00\x00\xff" "\x00\x00\xff" "\x00\x00\xff"
    "\xff\x00\x00" "\x00\x00\xff" "\xff\x00\x00";

static sulfur_status resolve_artwork(const char *source, const char *reference, size_t maximum,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)location;
    assert_string_equal(reference, "ui-test://artwork/panel.ppm");
    assert_true(maximum >= sizeof raster_artwork - 1U);
    ++*(unsigned *)user;
    *resource = (sulfur_asset_resource){.data = raster_artwork, .size = sizeof raster_artwork - 1U};
    return SULFUR_STATUS_SUCCESS;
}

static void selection_pixels(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES || status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        if (graphics != NULL) {
            assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
        }
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *root = NULL;
    sulfur_pane *row = NULL;
    uint64_t now = 100000000U;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &(sulfur_event_loop_configuration){
        .clock = test_clock, .clock_user = &now,
    }, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .graphics = graphics, .context_id = 42U, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&row), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
        .overflow = SULFUR_LAYOUT_SCROLL, .padding = {4, 4, 4, 4}, .gap = 4,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 4,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_insert_pane(root, row, 0U, &(sulfur_layout_item){0}), SULFUR_STATUS_SUCCESS);

    sulfur_ui_selection_group *group = NULL;
    sulfur_ui_radio_button *radios[3] = {0};
    sulfur_ui_control *radio_controls[3] = {0};
    assert_int_equal(sulfur_ui_selection_group_create(ui, &group), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 3; ++i) {
        assert_int_equal(sulfur_ui_radio_button_create(ui, &radios[i]), SULFUR_STATUS_SUCCESS);
        radio_controls[i] = sulfur_ui_radio_button_control(radios[i]);
        assert_int_equal(sulfur_pane_insert_control(row, radio_controls[i], i, &(sulfur_layout_item){
            .width = {SULFUR_LAYOUT_SIZE_PERCENT, 25.0}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 28.0},
        }), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_radio_button_set_group(radios[i], group), SULFUR_STATUS_SUCCESS);
    }
    static const char artwork[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20' viewBox='0 0 20 20'>"
        "<rect id='violet' x='0' y='0' width='20' height='20' fill='#ff00ff'/>"
        "<rect id='green' x='0' y='0' width='20' height='20' fill='#00ff00'/>"
        "<rect id='cyan' x='0' y='0' width='20' height='20' fill='#00ffff'/></svg>";
    sulfur_svg *document = NULL;
    assert_int_equal(sulfur_svg_load_memory(artwork, sizeof artwork - 1U, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_svg(radio_controls[2], &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_INDICATOR, .element_id = "green",
    }, document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_memory(radio_controls[2], &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_SELECTION_MARK, .selected = true, .element_id = "violet",
    }, artwork, sizeof artwork - 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_enabled(radio_controls[2], false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_focus_control(ui, radio_controls[0], true), SULFUR_STATUS_SUCCESS);

    sulfur_ui_switch *toggle = NULL;
    assert_int_equal(sulfur_ui_switch_create(ui, &toggle), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *track = sulfur_ui_switch_control(toggle);
    assert_int_equal(sulfur_pane_insert_control(root, track, 1U, &(sulfur_layout_item){
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 32.0},
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_svg(track, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_THUMB, .element_id = "violet",
    }, document), SULFUR_STATUS_SUCCESS);
    sulfur_visual *vector = NULL;
    assert_int_equal(sulfur_visual_load_memory(artwork, sizeof artwork - 1U, NULL, &vector),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(track, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_TRACK, .selected = true, .element_id = "cyan",
    }, vector), SULFUR_STATUS_SUCCESS);

    sulfur_ui_modal *modal = NULL;
    sulfur_pane *modal_pane = NULL;
    sulfur_ui_switch *inside = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &modal), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_get_pane(modal, &modal_pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_bounds(modal, (sulfur_ui_rect){100, 88, 120, 50}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_blocking(modal, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(modal_pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .padding = {6, 6, 6, 6},
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_create(ui, &inside), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *modal_control = sulfur_ui_switch_control(inside);
    assert_int_equal(sulfur_pane_insert_control(modal_pane, modal_control, 0U, &(sulfur_layout_item){
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 32.0},
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_svg(modal_control, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_THUMB, .selected = true, .element_id = "green",
    }, document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_value(inside, true, false), SULFUR_STATUS_SUCCESS);

    uint8_t pixels[width * height * 4];
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){8, 8, 218, 130}), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.25, pixels);
    assert_true(pixel(pixels, radio_controls[0], 13, 14)[0] < 150);
    assert_true(pixel(pixels, radio_controls[1], 13, 14)[0] > 220);
    const uint8_t *focus = pixel(pixels, radio_controls[0], 2, 14);
    assert_true(focus[2] > focus[0] + 45);
    const uint8_t *disabled = pixel(pixels, radio_controls[2], 13, 14);
    assert_true(disabled[1] > 100 && disabled[1] < 220 && disabled[0] < 20);
    const uint8_t *off = pixel(pixels, track, 16, 16);
    assert_true(off[0] > 230 && off[1] < 20 && off[2] > 230);
    sulfur_ui_layer_skin *thumb = sulfur_ui_layer_skin_find(&track->binary->skins, SULFUR_UI_ARTWORK_THUMB,
        false, SULFUR_UI_ARTWORK_NORMAL);
    assert_non_null(thumb->skin.texture);
    assert_int_equal(thumb->skin.raster_width, 23U);
    sulfur_graphics_texture *cached_thumb = thumb->skin.texture;

    assert_int_equal(sulfur_ui_switch_set_transition_duration(toggle, 80000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_switch_set_value(toggle, true, false), SULFUR_STATUS_SUCCESS);
    now += 40000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.25, pixels);
    const uint8_t *mid = pixel(pixels, track, 25, 16);
    assert_true(mid[0] > 230 && mid[1] < 20 && mid[2] > 230);
    assert_ptr_equal(thumb->skin.texture, cached_thumb);
    now += 40000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.25, pixels);
    const uint8_t *on = pixel(pixels, track, 34, 16);
    assert_true(on[0] > 230 && on[1] < 20 && on[2] > 230);
    assert_true(pixel(pixels, track, 16, 16)[1] > 230);
    assert_ptr_equal(thumb->skin.texture, cached_thumb);

    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){8, 8, 180, 130}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_radio_button_set_selected(radios[2], true, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(modal), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.5, pixels);
    sulfur_ui_rect middle_bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(radio_controls[1], &middle_bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(middle_bounds.width, 41.0, 0.001);
    assert_true(pixel(pixels, radio_controls[1], 13, 14)[0] < 160);
    const uint8_t *mark = pixel(pixels, radio_controls[2], 13, 14);
    assert_true(mark[0] > 100 && mark[2] > 100);
    assert_int_equal(thumb->skin.raster_width, 27U);
    const uint8_t *modal_thumb = pixel(pixels, modal_control, 34, 16);
    assert_true(modal_thumb[1] > 230 && modal_thumb[0] < 20 && modal_thumb[2] < 20);

    assert_int_equal(sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC), SULFUR_STATUS_SUCCESS);
    sulfur_visual *bitmap = NULL;
    assert_int_equal(sulfur_visual_load_memory(raster_artwork, sizeof raster_artwork - 1U, NULL, &bitmap),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *icon = NULL;
    assert_int_equal(sulfur_ui_label_create(ui, &icon), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(icon, (sulfur_ui_rect){12, 90, 32, 32}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_content_layout(icon, SULFUR_UI_CONTENT_IMAGE_ONLY), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_alignment(icon, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_icon(icon, bitmap, 12, 12), SULFUR_STATUS_SUCCESS);

    unsigned resolved = 0;
    assert_int_equal(sulfur_asset_provider_register("ui-test", resolve_artwork, &resolved), SULFUR_STATUS_SUCCESS);
    sulfur_ui_artwork panel = {
        .layer = SULFUR_UI_ARTWORK_BACKGROUND, .sizing = SULFUR_UI_SKIN_NINE_SLICE, .nine_slice = {1, 1, 1, 1},
    };
    assert_int_equal(sulfur_ui_control_set_skin_file(track, &panel, "ui-test://artwork/panel.ppm"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolved, 1U);
    assert_int_equal(sulfur_asset_provider_unregister("ui-test"), SULFUR_STATUS_SUCCESS);
    panel.element_id = "svg-only";
    assert_int_equal(sulfur_ui_control_set_skin(track, &panel, bitmap), SULFUR_STATUS_INVALID_ARGUMENT);

    render(ui, target, 1.5, pixels);
    const uint8_t *bitmap_icon = pixel(pixels, icon, 16, 16);
    assert_true(bitmap_icon[0] < 50 && bitmap_icon[1] < 20 && bitmap_icon[2] > 230);
    const uint8_t *corner = pixel(pixels, track, 0, 0);
    assert_true(corner[0] > 230 && corner[1] < 20 && corner[2] < 20);
    const uint8_t *center = pixel(pixels, track, 100, 16);
    assert_true(center[0] < 20 && center[1] < 20 && center[2] > 230);
    sulfur_ui_layer_skin *panel_entry = sulfur_ui_layer_skin_find(&track->binary->skins, SULFUR_UI_ARTWORK_BACKGROUND,
        false, SULFUR_UI_ARTWORK_NORMAL);
    sulfur_graphics_texture *cached_panel = panel_entry->skin.texture;
    assert_non_null(cached_panel);
    assert_int_equal(panel_entry->skin.raster_width, 3U);

    assert_int_equal(sulfur_ui_control_set_icon(icon, vector, 0, 0), SULFUR_STATUS_SUCCESS);
    render(ui, target, 2.0, pixels);
    const uint8_t *svg_icon = pixel(pixels, icon, 16, 16);
    assert_true(svg_icon[0] < 20 && svg_icon[1] > 230 && svg_icon[2] > 230);
    assert_ptr_equal(panel_entry->skin.texture, cached_panel);
    assert_int_equal(sulfur_ui_control_set_icon(icon, NULL, 0, 0), SULFUR_STATUS_SUCCESS);
    sulfur_ui_label_destroy(icon);
    sulfur_ui_context_destroy(ui);
    sulfur_visual_destroy(bitmap);
    sulfur_visual_destroy(vector);
    sulfur_svg_destroy(document);
    sulfur_pane_destroy(row);
    sulfur_pane_destroy(root);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void connected_button_pixels(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES || status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *pane = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(graphics, width, height, &target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 43U, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_detached(&pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_pane_set_buttons_connected(NULL, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_ui_pane_set_buttons_connected(pane, true), SULFUR_STATUS_SUCCESS);
    sulfur_pane_layout layout = {.mode = SULFUR_PANE_LAYOUT_ROW};
    assert_int_equal(sulfur_pane_set_layout(pane, &layout), SULFUR_STATUS_SUCCESS);

    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_BACKGROUND | SULFUR_UI_STYLE_BORDER | SULFUR_UI_STYLE_RADIUS,
        .values = {.background = {0, 0, 1, 1}, .border = {1, 0, 0, 1}, .radius = 10},
    };
    style.states[SULFUR_UI_VISUAL_SELECTED] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_BACKGROUND | SULFUR_UI_STYLE_BORDER,
        .values = {.background = {0, 1, 0, 1}, .border = {1, 0, 0, 1}},
    };
    const sulfur_layout_item item = {
        .width = {SULFUR_LAYOUT_SIZE_FIXED, 40}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 30},
    };
    sulfur_ui_button *buttons[3] = {0};
    sulfur_ui_control *controls[3] = {0};
    for (size_t i = 0; i < 3; ++i) {
        assert_int_equal(sulfur_ui_button_create(ui, &buttons[i]), SULFUR_STATUS_SUCCESS);
        controls[i] = sulfur_ui_button_control(buttons[i]);
        assert_int_equal(sulfur_ui_button_set_style(buttons[i], &style), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_insert_control(pane, controls[i], i, &item), SULFUR_STATUS_SUCCESS);
    }
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_ui_button_set_toggle(buttons[i], true), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_ui_button_activate(buttons[i]), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_ui_button_activate(buttons[2]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(pane, (sulfur_layout_rect){12, 12, 150, 112}), SULFUR_STATUS_SUCCESS);

    uint8_t pixels[width * height * 4];
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[0], 0, 0)[0] < 10);
    assert_true(pixel(pixels, controls[0], 39, 0)[0] > 240);
    assert_true(pixel(pixels, controls[0], 39, 15)[0] > 240);
    assert_true(pixel(pixels, controls[1], 0, 15)[1] > 240);
    assert_true(pixel(pixels, controls[0], 20, 15)[1] > 240);
    assert_true(pixel(pixels, controls[1], 20, 15)[1] > 240);
    assert_true(pixel(pixels, controls[2], 20, 15)[2] > 240);
    assert_true(pixel(pixels, controls[2], 39, 0)[0] < 10);

    assert_int_equal(sulfur_ui_button_set_visible(buttons[0], false), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[1], 0, 0)[0] < 10);
    assert_true(pixel(pixels, controls[2], 0, 0)[0] > 240);
    assert_int_equal(sulfur_pane_insert_control(pane, controls[2], 0U, &item), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_set_visible(buttons[0], true), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[2], 0, 0)[0] < 10);
    assert_true(pixel(pixels, controls[0], 0, 0)[0] > 240);
    assert_true(pixel(pixels, controls[1], 39, 0)[0] < 10);
    sulfur_ui_button_destroy(buttons[2]);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[0], 0, 0)[0] < 10);

    layout.mode = SULFUR_PANE_LAYOUT_COLUMN;
    layout.gap = 3;
    assert_int_equal(sulfur_pane_set_layout(pane, &layout), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[0], 0, 29)[0] > 240);
    assert_true(pixel(pixels, controls[1], 0, 0)[0] > 240);
    assert_true(pixel(pixels, controls[0], 20, 30)[0] < 10);
    assert_true(pixel(pixels, controls[1], 20, 0)[0] > 240);
    layout.gap = 0;
    assert_int_equal(sulfur_pane_set_layout(pane, &layout), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[0], 20, 29)[0] > 240);
    assert_true(pixel(pixels, controls[1], 20, 0)[1] > 240);

    assert_int_equal(sulfur_ui_pane_set_buttons_connected(pane, false), SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_true(pixel(pixels, controls[1], 0, 0)[0] < 10);
    assert_true(pixel(pixels, controls[1], 20, 0)[0] > 240);

    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(pane);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static void label_background_skin_pixels(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES || status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        if (graphics != NULL) {
            assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
        }
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 44U, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);

    /* 4x2 wide image: red outer columns, green inner columns. */
    static const char wide_ppm[] = "P6\n4 2\n255\n"
        "\xff\x00\x00" "\x00\xff\x00" "\x00\xff\x00" "\xff\x00\x00"
        "\xff\x00\x00" "\x00\xff\x00" "\x00\xff\x00" "\xff\x00\x00";
    static const char wide_svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 40 20\">"
        "<rect x=\"0\" y=\"0\" width=\"10\" height=\"20\" fill=\"#ff0000\"/>"
        "<rect x=\"10\" y=\"0\" width=\"20\" height=\"20\" fill=\"#00ff00\"/>"
        "<rect x=\"30\" y=\"0\" width=\"10\" height=\"20\" fill=\"#ff0000\"/></svg>";
    sulfur_visual *raster = NULL;
    sulfur_visual *vector = NULL;
    assert_int_equal(sulfur_visual_load_memory(wide_ppm, sizeof wide_ppm - 1U, NULL, &raster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_visual_load_memory(wide_svg, sizeof wide_svg - 1U, NULL, &vector), SULFUR_STATUS_SUCCESS);

    const sulfur_ui_artwork cover = {
        .layer = SULFUR_UI_ARTWORK_BACKGROUND,
        .appearance = SULFUR_UI_ARTWORK_NORMAL,
        .sizing = SULFUR_UI_SKIN_COVER,
    };
    const sulfur_ui_artwork contain = {
        .layer = SULFUR_UI_ARTWORK_BACKGROUND,
        .appearance = SULFUR_UI_ARTWORK_NORMAL,
        .sizing = SULFUR_UI_SKIN_CONTAIN,
    };

    sulfur_ui_control *raster_cover = NULL;
    sulfur_ui_control *raster_contain = NULL;
    sulfur_ui_control *svg_cover = NULL;
    sulfur_ui_control *svg_contain = NULL;
    assert_int_equal(sulfur_ui_label_create(ui, &raster_cover), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_label_create(ui, &raster_contain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_label_create(ui, &svg_cover), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_label_create(ui, &svg_contain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(raster_cover, (sulfur_ui_rect){16, 12, 40, 40}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(raster_contain, (sulfur_ui_rect){76, 12, 40, 40}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(svg_cover, (sulfur_ui_rect){16, 76, 40, 40}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(svg_contain, (sulfur_ui_rect){76, 76, 40, 40}),
        SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_control_set_skin(raster_cover, &cover, raster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(raster_contain, &contain, raster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(svg_cover, &cover, vector), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin(svg_contain, &contain, vector), SULFUR_STATUS_SUCCESS);

    uint8_t pixels[width * height * 4U];
    render(ui, target, 1.0, pixels);

    /* Cover on square 40x40 clips red outer quarters; corners and center are green, outside stays black. */
    assert_true(pixel(pixels, raster_cover, 20, 20)[1] > 230 && pixel(pixels, raster_cover, 20, 20)[0] < 20);
    assert_true(pixel(pixels, raster_cover, 2, 2)[1] > 230 && pixel(pixels, raster_cover, 2, 2)[0] < 20);
    assert_true(pixel(pixels, raster_cover, 38, 38)[1] > 230 && pixel(pixels, raster_cover, 38, 38)[0] < 20);
    assert_true(pixel(pixels, raster_cover, -2, 20)[0] < 10 && pixel(pixels, raster_cover, -2, 20)[1] < 10);
    assert_true(pixel(pixels, raster_cover, 42, 20)[0] < 10 && pixel(pixels, raster_cover, 42, 20)[1] < 10);

    assert_true(pixel(pixels, svg_cover, 20, 20)[1] > 230 && pixel(pixels, svg_cover, 20, 20)[0] < 20);
    assert_true(pixel(pixels, svg_cover, 2, 2)[1] > 230 && pixel(pixels, svg_cover, 2, 2)[0] < 20);
    assert_true(pixel(pixels, svg_cover, -2, 20)[0] < 10 && pixel(pixels, svg_cover, -2, 20)[1] < 10);
    assert_true(pixel(pixels, svg_cover, 42, 20)[0] < 10 && pixel(pixels, svg_cover, 42, 20)[1] < 10);

    /* Contain on square 40x40 letterboxes vertically (black top/bottom) and preserves red outer edges. */
    assert_true(pixel(pixels, raster_contain, 20, 2)[0] < 10 && pixel(pixels, raster_contain, 20, 2)[1] < 10);
    assert_true(pixel(pixels, raster_contain, 20, 38)[0] < 10 && pixel(pixels, raster_contain, 20, 38)[1] < 10);
    assert_true(pixel(pixels, raster_contain, 2, 20)[0] > 230 && pixel(pixels, raster_contain, 2, 20)[1] < 20);
    assert_true(pixel(pixels, raster_contain, 20, 20)[1] > 230 && pixel(pixels, raster_contain, 20, 20)[0] < 20);

    assert_true(pixel(pixels, svg_contain, 20, 2)[0] < 10 && pixel(pixels, svg_contain, 20, 2)[1] < 10);
    assert_true(pixel(pixels, svg_contain, 20, 38)[0] < 10 && pixel(pixels, svg_contain, 20, 38)[1] < 10);
    assert_true(pixel(pixels, svg_contain, 2, 20)[0] > 230 && pixel(pixels, svg_contain, 2, 20)[1] < 20);
    assert_true(pixel(pixels, svg_contain, 20, 20)[1] > 230 && pixel(pixels, svg_contain, 20, 20)[0] < 20);

    /* Resizing cover labels updates crop/raster without re-setting skin and preserves raster GPU texture. */
    sulfur_ui_layer_skin *entry = sulfur_ui_layer_skin_find(raster_cover->skins,
        SULFUR_UI_ARTWORK_BACKGROUND, false, SULFUR_UI_ARTWORK_NORMAL);
    assert_non_null(entry);
    sulfur_graphics_texture *cached_texture = entry->skin.texture;
    assert_non_null(cached_texture);
    assert_int_equal(sulfur_ui_control_set_bounds(raster_cover, (sulfur_ui_rect){16, 12, 48, 24}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(svg_cover, (sulfur_ui_rect){16, 76, 48, 24}),
        SULFUR_STATUS_SUCCESS);
    render(ui, target, 1.0, pixels);
    assert_ptr_equal(entry->skin.texture, cached_texture);
    assert_true(pixel(pixels, raster_cover, 2, 12)[0] > 230 && pixel(pixels, raster_cover, 2, 12)[1] < 20);
    assert_true(pixel(pixels, raster_cover, 24, 12)[1] > 230 && pixel(pixels, raster_cover, 24, 12)[0] < 20);
    assert_true(pixel(pixels, svg_cover, 2, 12)[0] > 230 && pixel(pixels, svg_cover, 2, 12)[1] < 20);
    assert_true(pixel(pixels, svg_cover, 24, 12)[1] > 230 && pixel(pixels, svg_cover, 24, 12)[0] < 20);

    sulfur_ui_context_destroy(ui);
    sulfur_visual_destroy(raster);
    sulfur_visual_destroy(vector);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(selection_pixels),
        cmocka_unit_test(connected_button_pixels),
        cmocka_unit_test(label_background_skin_pixels),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
