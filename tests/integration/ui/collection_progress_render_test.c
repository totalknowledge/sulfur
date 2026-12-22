#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <linux/input-event-codes.h>
#include <sulfur/ui.h>
#include <string.h>

enum { width = 320, height = 235 };

typedef struct visible_rows {
    size_t count;
    uint64_t first;
} visible_rows;

static sulfur_status sample_row(const sulfur_ui_collection_item *item, sulfur_graphics_target *target,
    sulfur_ui_rect rect, double scale, void *user)
{
    (void)scale;
    visible_rows *rows = user;
    if (rows->count++ == 0U) rows->first = item->id;
    return sulfur_graphics_fill_rect(target, (float)(rect.x + rect.width - 14), (float)rect.y,
        12, (float)rect.height, (sulfur_graphics_color){0, 1, 0, 1});
}

static sulfur_status model(size_t index, sulfur_ui_collection_item *item, void *user)
{
    (void)user;
    *item = (sulfur_ui_collection_item){.id = index + 1, .text = "Visible"};
    return SULFUR_STATUS_SUCCESS;
}

static const uint8_t *pixel(const uint8_t *pixels, size_t x, size_t y)
{
    return pixels + (y * width + x) * 4U;
}

static void draw(sulfur_ui_context *ui, sulfur_graphics_target *target, uint8_t *pixels)
{
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_render(ui, target, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, width * height * 4U), SULFUR_STATUS_SUCCESS);
}

static void table_frozen_render_and_embedded_input(sulfur_ui_context *ui, sulfur_graphics_target *target)
{
    sulfur_ui_table *table = NULL;
    assert_int_equal(sulfur_ui_table_create(ui, NULL, &table), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(sulfur_ui_table_control(table), (sulfur_ui_rect){10, 10, 160, 120}),
        SULFUR_STATUS_SUCCESS);
    for (sulfur_ui_table_axis axis = SULFUR_UI_TABLE_ROWS; axis <= SULFUR_UI_TABLE_COLUMNS; ++axis) {
        for (uint64_t id = 1U; id <= 6U; ++id) {
            assert_int_equal(sulfur_ui_table_insert_track(table, axis, &(sulfur_ui_table_track){
                .id = id, .definition = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 35.0},
                    .frozen = id == 1U ? SULFUR_UI_TABLE_FROZEN_LEADING :
                        id == 6U ? SULFUR_UI_TABLE_FROZEN_TRAILING : SULFUR_UI_TABLE_SCROLLING},
            }, 0U), SULFUR_STATUS_SUCCESS);
        }
    }
    sulfur_ui_checkbox *checkbox = NULL;
    assert_int_equal(sulfur_ui_checkbox_create(ui, &checkbox), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *check = sulfur_ui_checkbox_control(checkbox);
    assert_int_equal(sulfur_ui_table_set_cell(table, &(sulfur_ui_table_cell){
        .row_id = 1U, .column_id = 1U, .content.control = check,
    }), SULFUR_STATUS_SUCCESS);
    sulfur_ui_table_style red = {.fields = SULFUR_UI_TABLE_CELL_APPEARANCE,
        .appearance = {.background = {1, 0, 0, 1}, .opacity = 1}};
    sulfur_ui_table_style green = {.fields = SULFUR_UI_TABLE_CELL_APPEARANCE,
        .appearance = {.background = {0, 1, 0, 1}, .opacity = 1}};
    assert_int_equal(sulfur_ui_table_set_cell(table, &(sulfur_ui_table_cell){.row_id = 6U, .column_id = 6U, .style = red}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_set_cell(table, &(sulfur_ui_table_cell){.row_id = 2U, .column_id = 2U, .style = green}), SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility corner, middle;
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 6U, 6U, &corner), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_table_get_accessibility(table, 2U, 2U, &middle), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[width * height * 4U];
    draw(ui, target, pixels);
    size_t x = (size_t)corner.bounds.x + 6U, y = (size_t)corner.bounds.y + 6U;
    size_t mx = (size_t)middle.bounds.x + 6U, my = (size_t)middle.bounds.y + 6U;
    assert_true(pixel(pixels, x, y)[0] > 230U && pixel(pixels, x, y)[1] < 20U);
    assert_true(pixel(pixels, mx, my)[1] > 230U && pixel(pixels, mx, my)[0] < 20U);

    sulfur_ui_rect bounds;
    assert_int_equal(sulfur_ui_control_get_bounds(check, &bounds), SULFUR_STATUS_SUCCESS);
    bool handled;
    sulfur_input_event click = {.kind = SULFUR_INPUT_POINTER_MOVED, .x = bounds.x + 8.0, .y = bounds.y + 8.0};
    assert_int_equal(sulfur_ui_handle_input(ui, &click, &handled), SULFUR_STATUS_SUCCESS);
    click.kind = SULFUR_INPUT_BUTTON_PRESSED;
    click.control_index = BTN_LEFT;
    assert_int_equal(sulfur_ui_handle_input(ui, &click, &handled), SULFUR_STATUS_SUCCESS);
    click.kind = SULFUR_INPUT_BUTTON_RELEASED;
    assert_int_equal(sulfur_ui_handle_input(ui, &click, &handled), SULFUR_STATUS_SUCCESS);
    sulfur_ui_checkbox_value value;
    assert_int_equal(sulfur_ui_checkbox_get_value(checkbox, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(value, SULFUR_UI_CHECKBOX_CHECKED);
    assert_false(sulfur_ui_table_is_selected(table, 1U, 1U));

    assert_int_equal(sulfur_ui_table_set_scroll(table, 60, 70), SULFUR_STATUS_SUCCESS);
    draw(ui, target, pixels);
    assert_true(pixel(pixels, x, y)[0] > 230U && pixel(pixels, x, y)[1] < 20U);
    assert_false(pixel(pixels, mx, my)[1] > 230U && pixel(pixels, mx, my)[0] < 20U);
    sulfur_ui_table_destroy(table);
}

static void virtual_rows_progress_and_popover(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        if (graphics != NULL) assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 1, .width = width, .height = height,
    }, &ui), SULFUR_STATUS_SUCCESS);

    visible_rows rows = {0};
    sulfur_ui_collection *list = NULL;
    assert_int_equal(sulfur_ui_collection_create(ui, &(sulfur_ui_collection_configuration){
        .item_extent = 20, .render_item = sample_row, .render_user = &rows,
    }, &list), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *control = sulfur_ui_collection_control(list);
    assert_int_equal(sulfur_ui_control_set_bounds(control, (sulfur_ui_rect){10, 10, 150, 100}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_collection_set_model(list, 100000, model, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_ui_progress *progress = NULL;
    assert_int_equal(sulfur_ui_progress_create(ui, &progress), SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *bar = sulfur_ui_progress_control(progress);
    assert_int_equal(sulfur_ui_progress_configure(progress, &(sulfur_ui_progress_configuration){
        .maximum = 100, .value = 50, .thickness = 20,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_control_set_bounds(bar, (sulfur_ui_rect){20, 130, 180, 28}), SULFUR_STATUS_SUCCESS);
    const char skin[] = "<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'>"
        "<rect width='10' height='10' fill='#ff0000'/></svg>";
    assert_int_equal(sulfur_ui_control_set_skin_memory(bar,
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_TRACK_CONTENT}, skin, sizeof skin - 1U), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[width * height * 4U];
    draw(ui, target, pixels);
    assert_int_equal(rows.first, 1);
    assert_int_equal(rows.count, 5);
    assert_true(pixel(pixels, 140, 102)[1] > 230);
    assert_int_equal(pixel(pixels, 140, 111)[1], 0);
    assert_true(pixel(pixels, 55, 141)[0] > 230 && pixel(pixels, 55, 141)[1] < 20);
    assert_false(pixel(pixels, 165, 141)[0] > 230 && pixel(pixels, 165, 141)[1] < 20);

    assert_int_equal(sulfur_ui_collection_scroll_to(list, 97000), SULFUR_STATUS_SUCCESS);
    rows = (visible_rows){0};
    sulfur_ui_modal *popover = NULL;
    assert_int_equal(sulfur_ui_modal_create(ui, &popover), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_configure(popover, &(sulfur_ui_modal_variant_configuration){
        .variant = SULFUR_UI_MODAL_POPOVER, .anchor_indicator = true,
    }), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_fixed_size(popover, 90, 39), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_anchor_rect(popover, (sulfur_ui_rect){285, 207, 20, 20},
        SULFUR_UI_MODAL_BELOW, SULFUR_UI_MODAL_ALIGN_CENTER, 6, 0, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_set_svg_memory(popover, skin, sizeof skin - 1U, SULFUR_UI_SKIN_STRETCH,
        (sulfur_ui_insets){0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_modal_open(popover), SULFUR_STATUS_SUCCESS);
    sulfur_ui_rect popup;
    assert_int_equal(sulfur_ui_modal_get_bounds(popover, &popup), SULFUR_STATUS_SUCCESS);
    assert_true(popup.x + popup.width <= width && popup.y + popup.height <= 207);
    draw(ui, target, pixels);
    assert_true(rows.first > 96000 && rows.count == 5);
    const uint8_t *middle = pixel(pixels, (size_t)(popup.x + 20), (size_t)(popup.y + 12));
    assert_true(middle[0] > 230 && middle[1] < 20 && middle[2] < 20);

    sulfur_ui_modal_destroy(popover);
    sulfur_ui_progress_destroy(progress);
    sulfur_ui_collection_destroy(list);
    table_frozen_render_and_embedded_input(ui, target);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(virtual_rows_progress_and_popover)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
