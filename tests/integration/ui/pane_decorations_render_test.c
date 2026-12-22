#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "graphics/graphics_internal.h"
#include "ui/ui_internal.h"

enum { width = 220, height = 146 };

static const char pink_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='12' height='12'>"
    "<rect width='12' height='12' fill='#ff00ff'/></svg>";
static const char amber_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='12' height='12'>"
    "<rect width='12' height='12' fill='#ffff00'/></svg>";

static const uint8_t *pixel(const uint8_t *pixels, size_t stride, double x, double y)
{
    return pixels + ((size_t)y * stride + (size_t)x) * 4U;
}

static sulfur_pane *detached(void)
{
    sulfur_pane *pane = NULL;
    assert_int_equal(sulfur_pane_create_detached(&pane), SULFUR_STATUS_SUCCESS);
    return pane;
}

static void check_rgba(const uint8_t *color, bool red, bool green, bool blue)
{
    assert_true(red ? color[0] > 230U : color[0] < 25U);
    assert_true(green ? color[1] > 230U : color[1] < 25U);
    assert_true(blue ? color[2] > 230U : color[2] < 25U);
}

static void record_retained(sulfur_graphics_target *target, sulfur_pane *root,
    struct sulfur_graphics_pane_cache **cache, bool replay)
{
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(target, root, 12, 10, 194, 121, 0, 0, true), SULFUR_STATUS_SUCCESS);
    if (replay) {
        assert_int_equal(sulfur_graphics_pane_cache_replay(target, *cache), SULFUR_STATUS_SUCCESS);
    } else {
        assert_int_equal(sulfur_pane_render_layout(root, target, true, true), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_fill_rect(target, 0, 0, 194, 121,
            (sulfur_graphics_color){0, 1, 0, 1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_pane_render_decoration(root, target, 1.25), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_pane_end(target, root), SULFUR_STATUS_SUCCESS);
    if (!replay) {
        assert_int_equal(sulfur_graphics_pane_cache_capture(target, cache), SULFUR_STATUS_SUCCESS);
        assert_non_null(*cache);
    }
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
}

static void pixels_and_retention(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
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
        .events = events, .graphics = graphics, .context_id = 9, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_pane *root = detached(), *first = detached(), *second = detached();
    assert_int_equal(sulfur_pane_set_layout(root, &(sulfur_pane_layout){
        .padding = {2, 2, 2, 2}, .border = {1, 1, 1, 1}, .preferred_width = 310,
        .preferred_height = 150, .overflow = SULFUR_LAYOUT_SCROLL,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_appearance(root, &(sulfur_pane_appearance){
        .border = {0, 0, 1, 1}, .background = {0, 0, 0, 1}, .opacity = 1,
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_tabs *tabs = NULL;
    assert_int_equal(sulfur_ui_tabs_create(ui, root, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 28, .tab_length = 83,
    }, &tabs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, first, 0, &(sulfur_ui_tab_configuration){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(tabs, second, 1, &(sulfur_ui_tab_configuration){0}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *tab = sulfur_ui_tabs_control(tabs, sulfur_pane_id(first));
    sulfur_ui_artwork skin = {.layer = SULFUR_UI_ARTWORK_BACKGROUND, .selected = true};
    assert_int_equal(sulfur_ui_control_set_skin_memory(tab, &skin, pink_svg, sizeof pink_svg - 1U),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_scrollbar *bar = NULL;
    assert_int_equal(sulfur_ui_scrollbar_create(ui, root, false, NULL, &bar), SULFUR_STATUS_SUCCESS);
    skin = (sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_THUMB};
    assert_int_equal(sulfur_ui_control_set_skin_memory(sulfur_ui_scrollbar_control(bar), &skin,
        amber_svg, sizeof amber_svg - 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(root, (sulfur_layout_rect){12, 10, 194, 121}), SULFUR_STATUS_SUCCESS);
    sulfur_layout_rect first_before;
    assert_int_equal(sulfur_pane_get_layout_bounds(first, &first_before, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect thumb;
    assert_int_equal(sulfur_ui_scrollbar_get_geometry(bar, NULL, &thumb), SULFUR_STATUS_SUCCESS);
    struct sulfur_graphics_pane_cache *cache = NULL;
    uint8_t pixels[width * height * 4], replay[width * height * 4];
    record_retained(target, root, &cache, false);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels), SULFUR_STATUS_SUCCESS);
    check_rgba(pixel(pixels, width, 20, 20), true, false, true);
    check_rgba(pixel(pixels, width, 20, 50), false, true, false);
    check_rgba(pixel(pixels, width, 20, 10), false, false, true);
    check_rgba(pixel(pixels, width, thumb.x + 10, thumb.y + 4), true, true, false);
    record_retained(target, root, &cache, true);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, replay, sizeof replay), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, replay, sizeof pixels);
    sulfur_graphics_pane_cache_destroy(cache);
    cache = NULL;

    assert_int_equal(sulfur_pane_set_scroll(root, 90, 30), SULFUR_STATUS_SUCCESS);
    sulfur_layout_rect after;
    assert_int_equal(sulfur_pane_get_layout_bounds(first, &after, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(after.x, first_before.x - 90, 0.001);
    record_retained(target, root, &cache, false);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, replay, sizeof replay), SULFUR_STATUS_SUCCESS);
    check_rgba(pixel(replay, width, 20, 20), true, false, true);
    check_rgba(pixel(replay, width, 20, 10), false, false, true);
    assert_int_equal(sulfur_ui_scrollbar_get_geometry(bar, NULL, &thumb), SULFUR_STATUS_SUCCESS);
    check_rgba(pixel(replay, width, thumb.x + 10, thumb.y + 4), true, true, false);
    sulfur_graphics_pane_cache_destroy(cache);

    sulfur_pane *virtual_pane = NULL;
    assert_int_equal(sulfur_pane_create_virtual(graphics, 100, 60, &virtual_pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_set_layout(virtual_pane, &(sulfur_pane_layout){
        .preferred_width = 160, .preferred_height = 90, .overflow = SULFUR_LAYOUT_SCROLL,
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_scrollbar *virtual_bar = NULL;
    assert_int_equal(sulfur_ui_scrollbar_create(ui, virtual_pane, true, NULL, &virtual_bar), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_skin_memory(sulfur_ui_scrollbar_control(virtual_bar), &skin,
        amber_svg, sizeof amber_svg - 1U), SULFUR_STATUS_SUCCESS);
    sulfur_pane *nested_host = detached(), *nested_page = detached();
    assert_int_equal(sulfur_pane_insert_pane(virtual_pane, nested_host, 0U, &(sulfur_layout_item){
        .absolute = true, .x = 70, .y = 18, .width = {SULFUR_LAYOUT_SIZE_FIXED, 45},
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 32},
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_tabs *nested_tabs = NULL;
    assert_int_equal(sulfur_ui_tabs_create(ui, nested_host, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 14, .tab_length = 42,
    }, &nested_tabs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_tabs_insert(nested_tabs, nested_page, 0U, &(sulfur_ui_tab_configuration){0}),
        SULFUR_STATUS_SUCCESS);
    sulfur_ui_artwork nested_skin = {.layer = SULFUR_UI_ARTWORK_BACKGROUND, .selected = true};
    assert_int_equal(sulfur_ui_control_set_skin_memory(sulfur_ui_tabs_control(nested_tabs, sulfur_pane_id(nested_page)),
        &nested_skin, pink_svg, sizeof pink_svg - 1U), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *virtual_target = NULL;
    assert_int_equal(sulfur_pane_frame_begin(virtual_pane, &virtual_target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(virtual_target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_fill_rect(virtual_target, 0, 0, 100, 60,
        (sulfur_graphics_color){0, 1, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_frame_end(virtual_pane), SULFUR_STATUS_SUCCESS);
    uint8_t virtual_pixels[100 * 60 * 4];
    assert_int_equal(sulfur_graphics_target_read_rgba8(virtual_target, virtual_pixels, sizeof virtual_pixels),
        SULFUR_STATUS_SUCCESS);
    check_rgba(pixel(virtual_pixels, 100, 13, 12), false, true, false);
    check_rgba(pixel(virtual_pixels, 100, 75, 22), true, false, true);
    assert_int_equal(sulfur_ui_scrollbar_get_geometry(virtual_bar, NULL, &thumb), SULFUR_STATUS_SUCCESS);
    check_rgba(pixel(virtual_pixels, 100, thumb.x + 3, thumb.y + 6), true, true, false);

    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_pane_destroy(virtual_pane);
    sulfur_pane_destroy(nested_host);
    sulfur_pane_destroy(nested_page);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(first);
    sulfur_pane_destroy(second);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static const char card_skin_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' preserveAspectRatio='none'>"
    "<rect width='16' height='16' fill='#ff00ff'/></svg>";

static void draw_card_background(sulfur_graphics_target *target, sulfur_pane *card, uint8_t *pixels)
{
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_orthographic(target, 0, width, 0, height), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_arrange(card, (sulfur_layout_rect){20, 20, 160, 100}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_draw_background(card, target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, width * height * 4U), SULFUR_STATUS_SUCCESS);
}

static void card_skin_replaces_default_appearance(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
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
        .events = events, .graphics = graphics, .context_id = 11, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);
    sulfur_pane *card = detached(), *header = detached(), *body = detached();
    assert_int_equal(sulfur_ui_card_configure(card, header, body, NULL, &(sulfur_ui_modal_appearance){
        .background = {1, 0, 0, 1}, .border = {0, 1, 0, 1}, .border_thickness = 8,
        .corner_radius = 0, .padding = {4, 4, 4, 4},
    }), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[width * height * 4];
    draw_card_background(target, card, pixels);
    check_rgba(pixel(pixels, width, 24, 24), false, true, false);
    check_rgba(pixel(pixels, width, 100, 70), true, false, false);

    sulfur_svg *skin = NULL;
    assert_int_equal(sulfur_svg_load_memory(card_skin_svg, sizeof card_skin_svg - 1U, &skin), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_card_set_skin_svg(ui, card, skin), SULFUR_STATUS_SUCCESS);
    draw_card_background(target, card, pixels);
    check_rgba(pixel(pixels, width, 24, 24), true, false, true);
    check_rgba(pixel(pixels, width, 100, 70), true, false, true);

    assert_int_equal(sulfur_ui_card_set_skin_svg(ui, card, NULL), SULFUR_STATUS_SUCCESS);
    draw_card_background(target, card, pixels);
    check_rgba(pixel(pixels, width, 24, 24), false, true, false);
    check_rgba(pixel(pixels, width, 100, 70), true, false, false);

    sulfur_svg_destroy(skin);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_pane_destroy(card);
    sulfur_pane_destroy(header);
    sulfur_pane_destroy(body);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(pixels_and_retention),
        cmocka_unit_test(card_skin_replaces_default_appearance),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
