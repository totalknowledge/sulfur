#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef SULFUR_UI_START_PAGE
#define SULFUR_UI_START_PAGE 0
#endif

enum { width = 960, height = 660, page_count = 6, selector_count = 3 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_pane *root, *pages[page_count], *panes[128], *card, *custom_row;
    size_t pane_count;
    sulfur_ui_tabs *tabs;
    bool compact_tabs;
    sulfur_ui_modal *selectors[selector_count];
    sulfur_ui_text_field *paths[selector_count];
    sulfur_ui_modal *color_selector;
    sulfur_ui_datetime_selector *dates[3];
    sulfur_pane *date_row;
    sulfur_ui_control *swatch;
    sulfur_ui_text_field *color_hex;
    sulfur_ui_collection *list, *tree;
    sulfur_ui_progress *progress;
    sulfur_ui_slider *slider, *range_slider;
    sulfur_ui_checkbox *slider_options[5];
    sulfur_ui_switch *slider_switches[2];
    sulfur_ui_button *theme_choice[2], *stepper[2];
    sulfur_ui_control *stepper_value, *slider_readout, *range_readout, *input_readout;
    sulfur_ui_dropdown *colors;
    sulfur_ui_text_field *notes;
    sulfur_svg *select_art;
    int stepper_count;
    sulfur_ui_control *move, *jump, *expand_all, *collapse_all, *advance, *card_button, *toast_button;
    sulfur_ui_control *collection_readout, *openers[13];
    sulfur_ui_modal *opened[13];
    size_t opener_count;
    sulfur_ui_checkbox *list_options[2], *progress_reversed;
    sulfur_ui_switch *progress_running;
    sulfur_ui_slider *progress_value;
    sulfur_ui_progress *determinate[4], *activity[3];
    sulfur_ui_table *table;
    sulfur_pane *skinned_card;
    sulfur_svg *card_art;
    sulfur_ui_modal *tooltip, *dialog, *floating_card, *popover, *hover_card, *nested, *notifications[4];
    sulfur_svg *icon, *radio_art;
    sulfur_graphics_texture *image;
    sulfur_status status;
    bool dirty, dark, filtered, sort_descending;
    uint64_t sort_column;
} gallery;

static const char diamond[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'>"
    "<path d='M10 1L19 10 10 19 1 10Z' fill='#63b5ff'/><circle cx='10' cy='10' r='3' fill='#fff'/></svg>";

static const char track_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='256' height='24'>"
    "<rect width='256' height='24' rx='7' fill='#2f9e87'/><path d='M0 5H256' stroke='#97e5cd' stroke-width='2'/></svg>";

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) demo->status = status;
}

static sulfur_pane *make_pane(gallery *demo, sulfur_pane_layout_mode mode)
{
    if (demo->pane_count == sizeof demo->panes / sizeof demo->panes[0]) {
        keep(demo, SULFUR_STATUS_INVALID_RANGE);
        return NULL;
    }
    sulfur_pane *pane = NULL;
    keep(demo, demo->window == NULL ? sulfur_pane_create_detached(&pane)
        : sulfur_pane_create(demo->window, NULL, &pane));
    if (pane != NULL) demo->panes[demo->pane_count++] = pane;
    keep(demo, sulfur_pane_set_layout(pane, &(sulfur_pane_layout){
        .mode = mode, .gap = 8, .padding = {8, 8, 8, 8}, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    return pane;
}

static void put_pane(gallery *demo, sulfur_pane *parent, sulfur_pane *child, sulfur_layout_size x, sulfur_layout_size y)
{
    keep(demo, sulfur_pane_insert_pane(parent, child, sulfur_pane_child_count(parent),
        &(sulfur_layout_item){.width = x, .height = y}));
}

static void put(gallery *demo, sulfur_pane *pane, sulfur_ui_control *control, sulfur_layout_size width_size,
    sulfur_layout_size height_size)
{
    keep(demo, sulfur_pane_insert_control(pane, control, sulfur_pane_child_count(pane),
        &(sulfur_layout_item){.width = width_size, .height = height_size}));
}

static sulfur_ui_control *button(gallery *demo, sulfur_pane *pane, const char *label, bool heading)
{
    sulfur_ui_control *control = NULL;
    if (heading) {
        keep(demo, sulfur_ui_label_create(demo->ui, &control));
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_FONT_SIZE, .values.font_size = 21,
        };
        keep(demo, sulfur_ui_control_set_style(control, &style));
        keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
    } else {
        sulfur_ui_button *button = NULL;
        keep(demo, sulfur_ui_button_create(demo->ui, &button));
        control = sulfur_ui_button_control(button);
    }
    keep(demo, sulfur_ui_control_set_text(control, label));
    put(demo, pane, control, (sulfur_layout_size){0}, (sulfur_layout_size){0});
    return control;
}

static const sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1};

static const char card_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='80' viewBox='0 0 120 80' preserveAspectRatio='none'>"
    "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'><stop stop-color='#5b2a86'/>"
    "<stop offset='1' stop-color='#1f6f8b'/></linearGradient></defs>"
    "<rect x='1' y='1' width='118' height='78' rx='12' fill='url(#g)' stroke='#f2c14e' stroke-width='2'/></svg>";

static const char radio_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
    "<g id='ring'><path d='M12 1L23 12 12 23 1 12Z' fill='#6b4fa0'/><path d='M12 4L20 12 12 20 4 12Z' fill='#e6dcfb'/></g>"
    "<g id='mark'><path d='M12 5L19 12 12 19 5 12Z' fill='#ff8a1f' stroke='#5a2d0c' stroke-width='1'/></g></svg>";

static sulfur_ui_control *caption_sized(gallery *demo, sulfur_pane *pane, const char *text, double size,
    sulfur_layout_size width_size)
{
    sulfur_ui_control *control = NULL;
    keep(demo, sulfur_ui_label_create(demo->ui, &control));
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
    style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING,
        .values = {.font_size = size, .padding_x = 2, .padding_y = 2},
    };
    keep(demo, sulfur_ui_control_set_style(control, &style));
    keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_text(control, text));
    put(demo, pane, control, width_size, (sulfur_layout_size){0});
    return control;
}

static sulfur_ui_control *caption(gallery *demo, sulfur_pane *pane, const char *text, double size)
{
    return caption_sized(demo, pane, text, size, (sulfur_layout_size){0});
}

static sulfur_ui_button *styled_button(gallery *demo, sulfur_pane *pane, const char *label,
    sulfur_ui_style_variant variant)
{
    sulfur_ui_button *button = NULL;
    keep(demo, sulfur_ui_button_create(demo->ui, &button));
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, variant);
    keep(demo, sulfur_ui_button_set_style(button, &style));
    if (label != NULL) keep(demo, sulfur_ui_button_set_text(button, label));
    put(demo, pane, sulfur_ui_button_control(button), (sulfur_layout_size){0}, (sulfur_layout_size){0});
    return button;
}

static sulfur_pane *section(gallery *demo, sulfur_pane *parent, sulfur_pane_layout_mode mode, const char *title,
    sulfur_layout_size x, sulfur_layout_size y)
{
    sulfur_pane *column = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(column, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 4, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, parent, column, x, y);
    if (title != NULL) caption(demo, column, title, 15);
    sulfur_pane *body = make_pane(demo, mode);
    keep(demo, sulfur_pane_set_layout(body, &(sulfur_pane_layout){
        .mode = mode, .gap = mode == SULFUR_PANE_LAYOUT_ROW ? 8 : 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, column, body, fill, (sulfur_layout_size){0});
    return body;
}

static void radio_column(gallery *demo, sulfur_pane *parent, const char *title, bool skinned)
{
    sulfur_pane *column = section(demo, parent, SULFUR_PANE_LAYOUT_COLUMN, title, fill, (sulfur_layout_size){0});
    sulfur_ui_selection_group *group = NULL;
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &group));
    keep(demo, sulfur_ui_selection_group_set_navigation(group, SULFUR_UI_SELECTION_ARROWS_VERTICAL, true));
    const char *labels[] = {"Easy", "Normal", "Hard"};
    for (unsigned i = 0; i < 3; ++i) {
        sulfur_ui_radio_button *radio = NULL;
        keep(demo, sulfur_ui_radio_button_create(demo->ui, &radio));
        sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
        keep(demo, sulfur_ui_control_set_text(control, labels[i]));
        if (skinned) {
            keep(demo, sulfur_ui_radio_button_set_indicator_geometry(radio, 20, 0, 12, 8));
            keep(demo, sulfur_ui_control_set_skin_svg(control, &(sulfur_ui_artwork){
                .layer = SULFUR_UI_ARTWORK_INDICATOR, .element_id = "ring", .sizing = SULFUR_UI_SKIN_CONTAIN,
            }, demo->radio_art));
            keep(demo, sulfur_ui_control_set_skin_svg(control, &(sulfur_ui_artwork){
                .layer = SULFUR_UI_ARTWORK_SELECTION_MARK, .selected = true, .element_id = "mark",
                .sizing = SULFUR_UI_SKIN_CONTAIN,
            }, demo->radio_art));
        }
        if (i == 2) keep(demo, sulfur_ui_control_set_enabled(control, false));
        put(demo, column, control, (sulfur_layout_size){0}, (sulfur_layout_size){0});
        keep(demo, sulfur_ui_radio_button_set_group(radio, group));
        if (i == 1) keep(demo, sulfur_ui_radio_button_set_selected(radio, true, false));
    }
}

static void update_readouts(gallery *demo)
{
    char text[64];
    (void)snprintf(text, sizeof text, "%d", demo->stepper_count);
    keep(demo, sulfur_ui_control_set_text(demo->stepper_value, text));
    double value = 0;
    keep(demo, sulfur_ui_slider_get_value(demo->slider, &value));
    (void)snprintf(text, sizeof text, "Committed value: %.0f", value);
    keep(demo, sulfur_ui_control_set_text(demo->slider_readout, text));
    double lower = 0, upper = 0;
    keep(demo, sulfur_ui_slider_get_selection(demo->range_slider, &lower, &upper));
    (void)snprintf(text, sizeof text, "Committed range: %.0f – %.0f", lower, upper);
    keep(demo, sulfur_ui_control_set_text(demo->range_readout, text));
}

static void basic_controls(gallery *demo)
{
    sulfur_pane *pane = demo->pages[0];
    const sulfur_layout_size content = {0};
    keep(demo, sulfur_pane_set_layout(pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 8, .padding = {8, 8, 8, 8}, .overflow = SULFUR_LAYOUT_SCROLL,
    }));

    sulfur_pane *header = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(header, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 0, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, pane, header, fill, content);
    caption_sized(demo, header, "Buttons, choices, and ranges", 21, fill);
    caption(demo, header, "Theme ", 14);
    sulfur_ui_selection_group *themes = NULL;
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &themes));
    keep(demo, sulfur_ui_selection_group_set_navigation(themes, SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, false));
    keep(demo, sulfur_ui_pane_set_buttons_connected(header, true));
    const char *theme_names[] = {"Light", "Dark"};
    for (unsigned i = 0; i < 2; ++i) {
        demo->theme_choice[i] = styled_button(demo, header, theme_names[i], SULFUR_UI_STYLE_STANDARD);
        keep(demo, sulfur_ui_button_set_group(demo->theme_choice[i], themes));
    }
    keep(demo, sulfur_ui_button_set_selected(demo->theme_choice[1], true));

    sulfur_pane *styles = section(demo, pane, SULFUR_PANE_LAYOUT_ROW, "Default button styles", fill, content);
    styled_button(demo, styles, "Standard", SULFUR_UI_STYLE_STANDARD);
    styled_button(demo, styles, "Suggested", SULFUR_UI_STYLE_SUGGESTED);
    styled_button(demo, styles, "Destructive", SULFUR_UI_STYLE_DESTRUCTIVE);
    styled_button(demo, styles, "Flat action", SULFUR_UI_STYLE_FLAT);
    sulfur_ui_button *pill = styled_button(demo, styles, "Pill toggle", SULFUR_UI_STYLE_PILL);
    keep(demo, sulfur_ui_button_set_toggle(pill, true));
    sulfur_ui_button *circle = styled_button(demo, styles, NULL, SULFUR_UI_STYLE_CIRCULAR);
    keep(demo, sulfur_ui_button_set_svg_icon(circle, demo->icon, 20, 20));
    keep(demo, sulfur_ui_button_set_content_layout(circle, SULFUR_UI_CONTENT_IMAGE_ONLY));
    keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_button_control(circle), "Favorite", "Circular icon button"));
    sulfur_ui_button *with_icon = styled_button(demo, styles, "With icon", SULFUR_UI_STYLE_STANDARD);
    keep(demo, sulfur_ui_button_set_svg_icon(with_icon, demo->icon, 18, 18));
    keep(demo, sulfur_ui_button_set_content_layout(with_icon, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT));
    sulfur_ui_button *disabled = styled_button(demo, styles, "Disabled", SULFUR_UI_STYLE_STANDARD);
    keep(demo, sulfur_ui_button_set_enabled(disabled, false));

    sulfur_pane *middle = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(middle, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 24, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, pane, middle, fill, content);
    radio_column(demo, middle, "Radio · default look", false);
    radio_column(demo, middle, "Radio · SVG override", true);
    sulfur_pane *grouped = section(demo, middle, SULFUR_PANE_LAYOUT_COLUMN, "Segmented and stepper", fill, content);
    sulfur_pane *segments = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(segments, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 0, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    keep(demo, sulfur_ui_pane_set_buttons_connected(segments, true));
    put_pane(demo, grouped, segments, content, content);
    sulfur_ui_selection_group *range = NULL;
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &range));
    keep(demo, sulfur_ui_selection_group_set_navigation(range, SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, true));
    const char *ranges[] = {"Day", "Week", "Month"};
    for (unsigned i = 0; i < 3; ++i) {
        sulfur_ui_button *segment = styled_button(demo, segments, ranges[i], SULFUR_UI_STYLE_STANDARD);
        keep(demo, sulfur_ui_button_set_group(segment, range));
        if (i == 1) keep(demo, sulfur_ui_button_set_selected(segment, true));
    }
    sulfur_pane *stepper = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(stepper, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 6, .padding = {0, 6, 0, 0}, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, grouped, stepper, content, content);
    demo->stepper[0] = styled_button(demo, stepper, "–", SULFUR_UI_STYLE_CIRCULAR);
    demo->stepper_value = caption(demo, stepper, "0", 16);
    keep(demo, sulfur_ui_control_set_alignment(demo->stepper_value, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_size_limits(demo->stepper_value, 36, 0, 36, 1e6));
    demo->stepper[1] = styled_button(demo, stepper, "+", SULFUR_UI_STYLE_CIRCULAR);
    caption(demo, stepper, "hold to repeat", 13);
    for (unsigned i = 0; i < 2; ++i) {
        keep(demo, sulfur_ui_button_set_repeat(demo->stepper[i], UINT64_C(400000000), UINT64_C(80000000)));
        keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_button_control(demo->stepper[i]),
            i == 0 ? "Decrease" : "Increase", "Repeats while held"));
    }

    sulfur_pane *ranges_row = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(ranges_row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 24, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, pane, ranges_row, fill, content);
    sulfur_pane *boxes = section(demo, ranges_row, SULFUR_PANE_LAYOUT_COLUMN, "Slider options", fill, content);
    const char *box_labels[] = {"Show value", "Tick marks and labels", "Snap to steps of 10", "Reverse direction",
        "Thumb outline"};
    for (size_t i = 0; i < sizeof box_labels / sizeof box_labels[0]; ++i) {
        keep(demo, sulfur_ui_checkbox_create(demo->ui, &demo->slider_options[i]));
        sulfur_ui_control *control = sulfur_ui_checkbox_control(demo->slider_options[i]);
        keep(demo, sulfur_ui_control_set_text(control, box_labels[i]));
        put(demo, boxes, control, content, content);
    }
    sulfur_ui_checkbox *mixed = NULL;
    keep(demo, sulfur_ui_checkbox_create(demo->ui, &mixed));
    keep(demo, sulfur_ui_checkbox_set_three_state(mixed, true));
    keep(demo, sulfur_ui_checkbox_set_value(mixed, SULFUR_UI_CHECKBOX_INDETERMINATE, false));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_checkbox_control(mixed), "Three-state"));
    put(demo, boxes, sulfur_ui_checkbox_control(mixed), content, content);

    sulfur_pane *switches = section(demo, ranges_row, SULFUR_PANE_LAYOUT_COLUMN, "Slider behavior", fill, content);
    const char *switch_labels[] = {"Enabled", "Commit on release"};
    for (unsigned i = 0; i < 2; ++i) {
        keep(demo, sulfur_ui_switch_create(demo->ui, &demo->slider_switches[i]));
        sulfur_ui_control *control = sulfur_ui_switch_control(demo->slider_switches[i]);
        keep(demo, sulfur_ui_control_set_text(control, switch_labels[i]));
        put(demo, switches, control, content, content);
    }
    sulfur_ui_switch *labelled = NULL;
    keep(demo, sulfur_ui_switch_create(demo->ui, &labelled));
    keep(demo, sulfur_ui_switch_set_geometry(labelled, &(sulfur_ui_switch_geometry){
        .track_width = 64, .track_height = 24, .track_radius = 12, .track_border_width = 1,
        .thumb_width = 18, .thumb_height = 18, .thumb_radius = 9, .thumb_spacing = 2, .gap = 8,
    }));
    keep(demo, sulfur_ui_switch_set_track_text(labelled, "OFF", "ON"));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_switch_control(labelled), "Track text"));
    put(demo, switches, sulfur_ui_switch_control(labelled), content, content);
    sulfur_ui_switch *locked = NULL;
    keep(demo, sulfur_ui_switch_create(demo->ui, &locked));
    keep(demo, sulfur_ui_switch_set_value(locked, true, false));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_switch_control(locked), "Locked on"));
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_switch_control(locked), false));
    put(demo, switches, sulfur_ui_switch_control(locked), content, content);

    sulfur_pane *slider = section(demo, ranges_row, SULFUR_PANE_LAYOUT_COLUMN, "Slider", fill, content);
    keep(demo, sulfur_pane_set_layout(slider, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .padding = {0, 0, 14, 0}, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    keep(demo, sulfur_ui_slider_create(demo->ui, &demo->slider));
    keep(demo, sulfur_ui_slider_set_range(demo->slider, 0, 100));
    keep(demo, sulfur_ui_slider_set_value(demo->slider, 40, false));
    keep(demo, sulfur_ui_slider_set_wheel_increment(demo->slider, 5));
    keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_slider_control(demo->slider), "Showcase slider", NULL));
    put(demo, slider, sulfur_ui_slider_control(demo->slider), fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 56});
    demo->slider_readout = caption(demo, slider, "", 13);
    caption(demo, slider, "Range slider", 15);
    keep(demo, sulfur_ui_slider_create(demo->ui, &demo->range_slider));
    keep(demo, sulfur_ui_slider_set_range_mode(demo->range_slider, true));
    keep(demo, sulfur_ui_slider_set_selection(demo->range_slider, 20, 80, false));
    keep(demo, sulfur_ui_slider_set_wheel_increment(demo->range_slider, 5));
    sulfur_ui_control *range_control = sulfur_ui_slider_control(demo->range_slider);
    keep(demo, sulfur_ui_control_set_accessibility(range_control, "Showcase range", "Tab between endpoints"));
    put(demo, slider, range_control, fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 56});
    demo->range_readout = caption(demo, slider, "", 13);
    caption(demo, slider, "Tab to switch thumbs.", 13);

    keep(demo, sulfur_ui_checkbox_set_value(demo->slider_options[0], SULFUR_UI_CHECKBOX_CHECKED, true));
    keep(demo, sulfur_ui_checkbox_set_value(demo->slider_options[1], SULFUR_UI_CHECKBOX_CHECKED, true));
    keep(demo, sulfur_ui_checkbox_set_value(demo->slider_options[4], SULFUR_UI_CHECKBOX_CHECKED, true));
    keep(demo, sulfur_ui_switch_set_value(demo->slider_switches[0], true, true));
    update_readouts(demo);
}

static void apply_slider_options(gallery *demo)
{
    bool on[5];
    for (size_t i = 0; i < sizeof on / sizeof on[0]; ++i) {
        sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
        keep(demo, sulfur_ui_checkbox_get_value(demo->slider_options[i], &value));
        on[i] = value == SULFUR_UI_CHECKBOX_CHECKED;
    }
    sulfur_ui_slider *sliders[] = {demo->slider, demo->range_slider};
    for (size_t i = 0; i < 2; ++i) {
        keep(demo, sulfur_ui_slider_set_value_display(sliders[i], on[0]));
        keep(demo, sulfur_ui_slider_set_ticks(sliders[i], on[1] ? 6 : 0, on[1]));
        keep(demo, sulfur_ui_slider_set_step(sliders[i], on[2] ? 10 : 0));
        keep(demo, sulfur_ui_slider_set_reversed(sliders[i], on[3]));
        keep(demo, sulfur_ui_slider_set_handle_outline(sliders[i], on[4] ? 1 : 0, NULL));
        keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_slider_control(sliders[i]),
            sulfur_ui_switch_get_value(demo->slider_switches[0])));
        keep(demo, sulfur_ui_slider_set_update_mode(sliders[i], sulfur_ui_switch_get_value(demo->slider_switches[1])
            ? SULFUR_UI_SLIDER_COMMIT_ON_RELEASE : SULFUR_UI_SLIDER_LIVE));
    }
    update_readouts(demo);
}

static const struct {
    const char *name;
    sulfur_graphics_color color;
} palette[] = {
    {"Crimson", {0.86f, 0.08f, 0.24f, 1}}, {"Tomato", {1.00f, 0.39f, 0.28f, 1}},
    {"Coral", {1.00f, 0.50f, 0.31f, 1}}, {"Orange", {1.00f, 0.60f, 0.00f, 1}},
    {"Gold", {1.00f, 0.84f, 0.00f, 1}}, {"Khaki", {0.94f, 0.90f, 0.55f, 1}},
    {"Lime", {0.55f, 0.85f, 0.20f, 1}}, {"Green", {0.18f, 0.70f, 0.34f, 1}},
    {"Teal", {0.00f, 0.60f, 0.60f, 1}}, {"Turquoise", {0.25f, 0.88f, 0.82f, 1}},
    {"Cyan", {0.00f, 0.80f, 0.95f, 1}}, {"Sky", {0.40f, 0.70f, 1.00f, 1}},
    {"Blue", {0.20f, 0.40f, 0.95f, 1}}, {"Navy", {0.15f, 0.20f, 0.55f, 1}},
    {"Indigo", {0.35f, 0.20f, 0.75f, 1}}, {"Violet", {0.62f, 0.40f, 0.95f, 1}},
    {"Magenta", {0.90f, 0.20f, 0.80f, 1}}, {"Pink", {1.00f, 0.55f, 0.75f, 1}},
    {"Brown", {0.60f, 0.38f, 0.20f, 1}}, {"Slate", {0.45f, 0.52f, 0.60f, 1}},
};

static const char select_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='120' height='40'>"
    "<rect x='1' y='1' width='118' height='38' rx='9' fill='#3a2457' stroke='#b48cf0' stroke-width='2'/>"
    "<path d='M10 8H110' stroke='#e7d6ff' stroke-opacity='.35' stroke-width='2'/></svg>";

static const char notes_text[] =
    "Multiline notes · line one\n"
    "Line two takes the typeahead's color\n"
    "Line three · résumé from Zürich\n"
    "Line four · drag the bar below to resize\n"
    "Line five · Shift+arrows or drag to select\n"
    "Line six · Ctrl+Z undoes an edit\n"
    "Line seven · the scrollbar tracks this field\n"
    "Line eight · wheel or drag the thumb\n"
    "Line nine · Tab leaves the field\n"
    "Line ten · the end";

static sulfur_ui_dropdown *dropdown(gallery *demo, sulfur_pane *pane, sulfur_ui_dropdown_kind kind,
    const char *label, const sulfur_ui_dropdown_item *items, size_t count)
{
    sulfur_ui_dropdown *control = NULL;
    keep(demo, sulfur_ui_dropdown_create(demo->ui, kind, label, &control));
    keep(demo, sulfur_ui_dropdown_set_items(control, items, count));
    put(demo, pane, sulfur_ui_dropdown_control(control), fill, (sulfur_layout_size){0});
    return control;
}

static sulfur_ui_control *input_caption(gallery *demo, sulfur_pane *pane, const char *text)
{
    sulfur_ui_control *label = caption_sized(demo, pane, text, 13, fill);
    keep(demo, sulfur_ui_control_set_size_limits(label, 0, 0, 0, 20));
    return label;
}

static sulfur_ui_text_field *input(gallery *demo, sulfur_pane *pane, const char *heading,
    sulfur_ui_text_field_configuration config, const char *text)
{
    input_caption(demo, pane, heading);
    sulfur_ui_text_field *field = NULL;
    keep(demo, sulfur_ui_text_field_create(demo->ui, &field));
    keep(demo, sulfur_ui_text_field_configure(field, &config));
    if (text != NULL) keep(demo, sulfur_ui_text_field_set_text(field, text));
    put(demo, pane, sulfur_ui_text_field_control(field), fill, (sulfur_layout_size){0});
    return field;
}

static sulfur_status digits_only(const char *text, void *user)
{
    (void)user;
    for (; *text != '\0'; ++text) {
        if (*text < '0' || *text > '9') return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void color_second_line(gallery *demo, size_t index)
{
    const char *text = sulfur_ui_text_field_text(demo->notes);
    const char *start = strchr(text, '\n');
    if (start == NULL) {
        keep(demo, sulfur_ui_text_field_set_ranges(demo->notes, NULL, 0));
        return;
    }
    ++start;
    const char *end = strchr(start, '\n');
    size_t length = end == NULL ? strlen(start) : (size_t)(end - start);
    keep(demo, sulfur_ui_text_field_set_ranges(demo->notes, &(sulfur_ui_text_range){
        .offset = (size_t)(start - text), .length = length, .color = palette[index].color}, 1));
}

static void edit_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[1];
    const sulfur_layout_size content = {0};
    keep(demo, sulfur_pane_set_layout(page, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 8, .padding = {8, 8, 8, 8}, .overflow = SULFUR_LAYOUT_SCROLL,
    }));
    sulfur_ui_control *title = caption_sized(demo, page, "Inputs and Menus", 21, fill);
    keep(demo, sulfur_ui_control_set_size_limits(title, 0, 0, 0, 26));
    sulfur_pane *top = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(top, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 24, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, page, top, fill, content);

    sulfur_pane *menus = section(demo, top, SULFUR_PANE_LAYOUT_COLUMN, "Menus", fill, content);
    keep(demo, sulfur_pane_set_layout(menus, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    const sulfur_ui_dropdown_item actions[] = {
        {.id = 1, .label = "New", .shortcut = "Ctrl+N", .icon = demo->icon},
        {.id = 2, .label = "Open…", .shortcut = "Ctrl+O"},
        {.id = 3, .flags = SULFUR_UI_DROPDOWN_ITEM_SEPARATOR},
        {.id = 4, .label = "Save", .shortcut = "Ctrl+S", .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED},
    };
    input_caption(demo, menus, "Icons, shortcuts, separator, disabled");
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "File", actions, 4);
    const sulfur_ui_dropdown_item checks[] = {
        {.id = 1, .label = "Show grid", .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
        {.id = 2, .label = "Show rulers", .flags = SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
        {.id = 3, .label = "Snap to guides", .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
    };
    input_caption(demo, menus, "Checkable items · stays open");
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "View", checks, 3);
    const sulfur_ui_dropdown_item nested[] = {
        {.id = 1, .label = "Export", .icon = demo->icon},
        {.id = 2, .parent_id = 1, .label = "SVG"}, {.id = 3, .parent_id = 1, .label = "PNG"},
        {.id = 4, .parent_id = 1, .label = "More formats"},
        {.id = 5, .parent_id = 4, .label = "WebP"}, {.id = 6, .parent_id = 4, .label = "PDF"},
        {.id = 7, .label = "Print…", .shortcut = "Ctrl+P"},
    };
    input_caption(demo, menus, "Nested submenus");
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "Share", nested, 7);

    sulfur_pane *selects = section(demo, top, SULFUR_PANE_LAYOUT_COLUMN, "Selects", fill, content);
    keep(demo, sulfur_pane_set_layout(selects, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    const sulfur_ui_dropdown_item cities[] = {
        {.id = 1, .label = "Basel", .icon = demo->icon}, {.id = 2, .label = "Bern"}, {.id = 3, .label = "Geneva"},
        {.id = 4, .label = "Lausanne"}, {.id = 5, .label = "Luzern"}, {.id = 6, .label = "Zürich"},
    };
    input_caption(demo, selects, "Default look");
    sulfur_ui_dropdown *plain = dropdown(demo, selects, SULFUR_UI_DROPDOWN_SELECT, "Select · default look", cities, 6);
    keep(demo, sulfur_ui_dropdown_set_popup_height(plain, 150));
    input_caption(demo, selects, "SVG override");
    sulfur_ui_dropdown *skinned = dropdown(demo, selects, SULFUR_UI_DROPDOWN_SELECT, "Select · SVG override", cities, 6);
    keep(demo, sulfur_ui_dropdown_set_popup_height(skinned, 150));
    keep(demo, sulfur_ui_dropdown_select(skinned, 6, false));
    keep(demo, sulfur_ui_control_set_skin_svg(sulfur_ui_dropdown_control(skinned), &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_BACKGROUND, .sizing = SULFUR_UI_SKIN_NINE_SLICE, .nine_slice = {10, 10, 10, 10},
    }, demo->select_art));
    keep(demo, sulfur_ui_dropdown_set_popup_svg(skinned, demo->select_art, SULFUR_UI_SKIN_NINE_SLICE,
        (sulfur_ui_insets){10, 10, 10, 10}));
    sulfur_ui_style light_text;
    sulfur_ui_style_init(&light_text, SULFUR_UI_STYLE_STANDARD);
    light_text.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_TEXT, .values.text = {0.97f, 0.93f, 1, 1}};
    keep(demo, sulfur_ui_control_set_style(sulfur_ui_dropdown_control(skinned), &light_text));
    keep(demo, sulfur_ui_dropdown_set_item_style(skinned, &light_text));
    sulfur_ui_dropdown_item colors[sizeof palette / sizeof palette[0]];
    for (size_t i = 0; i < sizeof palette / sizeof palette[0]; ++i) {
        colors[i] = (sulfur_ui_dropdown_item){.id = i + 1U, .value = i, .label = palette[i].name};
    }
    input_caption(demo, selects, "Typeahead · 20 colors for notes line 2");
    demo->colors = dropdown(demo, selects, SULFUR_UI_DROPDOWN_TYPEAHEAD, "Type a color · try “bl”",
        colors, sizeof colors / sizeof colors[0]);
    keep(demo, sulfur_ui_dropdown_set_popup_height(demo->colors, 160));

    sulfur_pane *fields = section(demo, top, SULFUR_PANE_LAYOUT_COLUMN, "Text fields", fill, content);
    keep(demo, sulfur_pane_set_layout(fields, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    (void)input(demo, fields, "Placeholder · Enter submits",
        (sulfur_ui_text_field_configuration){.placeholder = "Your name"}, NULL);
    (void)input(demo, fields, "Digits only · at most 6",
        (sulfur_ui_text_field_configuration){.max_characters = 6, .validate = digits_only, .placeholder = "123456"}, "2026");
    (void)input(demo, fields, "Read-only · select and copy",
        (sulfur_ui_text_field_configuration){.read_only = true}, "build 0.26.1230");
    sulfur_ui_text_field *off = input(demo, fields, "Disabled",
        (sulfur_ui_text_field_configuration){.placeholder = "Unavailable"}, NULL);
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_text_field_control(off), false));

    sulfur_ui_control *extended = caption_sized(demo, page, "Extended text input", 15, fill);
    keep(demo, sulfur_ui_control_set_size_limits(extended, 0, 0, 0, 22));
    sulfur_pane *numbers = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, page, numbers, fill, content);
    keep(demo, sulfur_pane_set_layout(numbers, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 24, .vertical = SULFUR_LAYOUT_MIDDLE,
    }));
    const sulfur_ui_numeric_configuration settings[] = {
        {.minimum = 0, .maximum = 100, .step = 1, .value = 5},
        {.minimum = -10, .maximum = 10, .step = 0.25, .value = 1.25, .decimal_places = 2},
    };
    const char *labels[] = {"Integer stepper · 0 to 100", "Decimal stepper · -10 to 10 by 0.25"};
    for (size_t i = 0; i < 2; ++i) {
        sulfur_pane *column = section(demo, numbers, SULFUR_PANE_LAYOUT_COLUMN, NULL, fill, content);
        sulfur_ui_text_field *field = input(demo, column, labels[i],
            (sulfur_ui_text_field_configuration){.numeric = &settings[i]}, NULL);
        keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_text_field_control(field),
            i == 0 ? "Quantity" : "Offset", "Use Up and Down to step. Press Escape to undo an edit."));
    }
    sulfur_pane *tips = section(demo, numbers, SULFUR_PANE_LAYOUT_COLUMN, NULL, fill, content);
    input_caption(demo, tips, "Use Up / Down or hold an arrow.");
    input_caption(demo, tips, "Enter to apply. Esc to reset.");

    sulfur_pane *formats = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(formats, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 24, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, page, formats, fill, content);
    const struct {
        const char *label, *pattern, *example;
    } examples[] = {
        {"Password", NULL, "Example!"},
        {"Phone number", "(###) ###-####", "2025550147"},
        {"SSN · first five digits masked", "***-**-####", "000001234"},
    };
    for (size_t i = 0; i < sizeof examples / sizeof examples[0]; ++i) {
        sulfur_pane *column = section(demo, formats, SULFUR_PANE_LAYOUT_COLUMN, NULL, fill, content);
        sulfur_ui_text_field *field = input(demo, column, examples[i].label, (sulfur_ui_text_field_configuration){
            .password = examples[i].pattern == NULL, .digit_format = examples[i].pattern,
        }, examples[i].example);
        keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_text_field_control(field), examples[i].label, NULL));
    }

    sulfur_pane *split = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(split, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .min_height = 124, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, page, split, fill, fill);
    sulfur_pane *notes = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *below = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(below, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .padding = {0, 4, 0, 0}, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    keep(demo, sulfur_pane_set_layout(notes, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, split, notes, fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 95});
    put_pane(demo, split, below, fill, fill);
    input_caption(demo, notes, "Multiline notes · 10 lines, 3 shown · drag the bar below to resize");
    keep(demo, sulfur_ui_text_field_create(demo->ui, &demo->notes));
    keep(demo, sulfur_ui_text_field_configure(demo->notes, &(sulfur_ui_text_field_configuration){
        .multiline = true, .min_lines = 3, .wrap = SULFUR_UI_TEXT_WRAP_NONE,
    }));
    keep(demo, sulfur_ui_control_set_alignment(sulfur_ui_text_field_control(demo->notes),
        SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_START));
    keep(demo, sulfur_ui_text_field_set_text(demo->notes, notes_text));
    keep(demo, sulfur_ui_text_field_set_selection(demo->notes, 0, 0));
    put(demo, notes, sulfur_ui_text_field_control(demo->notes), fill, fill);
    sulfur_ui_splitter *resize = NULL;
    keep(demo, sulfur_ui_splitter_create(demo->ui, notes, below, &(sulfur_ui_splitter_configuration){
        .thickness = 6, .hit_size = 10, .keyboard_step = 18, .resettable = true}, &resize));
    keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_splitter_control(resize), "Resize notes", NULL));
    demo->input_readout = input_caption(demo, below, "Choose a menu action, a city or a color");
    color_second_line(demo, 12);
}

static sulfur_status list_item(size_t index, sulfur_ui_collection_item *item, void *user)
{
    gallery *demo = user;
    static char label[64];
    (void)snprintf(label, sizeof label, "Record %zu", index + 1U);
    *item = (sulfur_ui_collection_item){.id = index + 1U, .value = index + 1U, .text = label,
        .icon = index % 5 == 0 ? demo->icon : NULL, .flags = index % 7 == 0 ? SULFUR_UI_ITEM_CHECKBOX : 0,
        .image = index % 5 == 1 ? demo->image : NULL, .region = {0, 0, 4, 4}};
    return SULFUR_STATUS_SUCCESS;
}

static bool filter_items(const sulfur_ui_collection_item *item, void *user)
{
    return !((gallery *)user)->filtered || item->value % 2U == 0U;
}

static int newest_first(const sulfur_ui_collection_item *left, const sulfur_ui_collection_item *right, void *user)
{
    (void)user;
    return (left->value < right->value) - (left->value > right->value);
}

static void apply_list_view(gallery *demo)
{
    sulfur_ui_checkbox_value even = SULFUR_UI_CHECKBOX_UNCHECKED, newest = SULFUR_UI_CHECKBOX_UNCHECKED;
    keep(demo, sulfur_ui_checkbox_get_value(demo->list_options[0], &even));
    keep(demo, sulfur_ui_checkbox_get_value(demo->list_options[1], &newest));
    demo->filtered = even == SULFUR_UI_CHECKBOX_CHECKED;
    keep(demo, sulfur_ui_collection_set_view(demo->list, filter_items,
        newest == SULFUR_UI_CHECKBOX_CHECKED ? newest_first : NULL, demo));
}

static const struct {
    const char *name, *kind;
    unsigned size;
} files[] = {
    {"README.md", "Text", 4}, {"showcase.c", "C source", 52}, {"ui.h", "C header", 3},
    {"diamond.svg", "Image", 1}, {"track.svg", "Image", 2}, {"BUILD.bazel", "Build", 5},
    {"notes.txt", "Text", 9}, {"style.c", "C source", 12}, {"theme.h", "C header", 1},
    {"logo.png", "Image", 38}, {"MODULE.bazel", "Build", 31}, {"LICENSE", "Text", 11},
};

static int compare_files(const sulfur_ui_table_track *left, const sulfur_ui_table_track *right,
    uint64_t column, void *user)
{
    (void)user;
    size_t a = (size_t)left->id - 1U, b = (size_t)right->id - 1U;
    if (column == 3U) return (files[a].size > files[b].size) - (files[a].size < files[b].size);
    return strcmp(column == 2U ? files[a].kind : files[a].name, column == 2U ? files[b].kind : files[b].name);
}

static sulfur_ui_checkbox *checkbox(gallery *demo, sulfur_pane *pane, const char *text)
{
    sulfur_ui_checkbox *box = NULL;
    keep(demo, sulfur_ui_checkbox_create(demo->ui, &box));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_checkbox_control(box), text));
    put(demo, pane, sulfur_ui_checkbox_control(box), (sulfur_layout_size){0}, (sulfur_layout_size){0});
    return box;
}

static sulfur_pane *row(gallery *demo, sulfur_pane *parent, double gap, sulfur_layout_size height)
{
    sulfur_pane *pane = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = gap, .vertical = SULFUR_LAYOUT_MIDDLE, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, parent, pane, fill, height);
    return pane;
}

static sulfur_pane *column_pane(gallery *demo, sulfur_pane *parent, const char *title)
{
    sulfur_pane *pane = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 4, .padding = {4, 0, 4, 0}, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, parent, pane, fill, fill);
    if (title != NULL) caption(demo, pane, title, 13);
    return pane;
}

static sulfur_ui_button *action(gallery *demo, sulfur_pane *pane, const char *label)
{
    return styled_button(demo, pane, label, SULFUR_UI_STYLE_STANDARD);
}

static void collection_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[2];
    const sulfur_layout_size content = {0};
    caption_sized(demo, page, "Collections", 21, fill);
    sulfur_pane *toolbar = row(demo, page, 12, content);
    demo->list_options[0] = checkbox(demo, toolbar, "Even IDs only");
    demo->list_options[1] = checkbox(demo, toolbar, "Newest first");
    demo->move = sulfur_ui_button_control(action(demo, toolbar, "Move record 8 first"));
    demo->jump = sulfur_ui_button_control(action(demo, toolbar, "Jump to 50,000"));
    demo->expand_all = sulfur_ui_button_control(action(demo, toolbar, "Expand tree"));
    demo->collapse_all = sulfur_ui_button_control(action(demo, toolbar, "Collapse tree"));

    caption(demo, page, "Horizontal strip · separators, icons, images and a checkbox", 13);
    sulfur_ui_collection *horizontal = NULL;
    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_configuration){
        .horizontal = true, .separators = true, .item_extent = 128,
    }, &horizontal));
    keep(demo, sulfur_ui_collection_set_model(horizontal, 10, list_item, demo));
    put(demo, page, sulfur_ui_collection_control(horizontal), fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 55});

    sulfur_pane *split = row(demo, page, 0, fill);
    sulfur_pane *left = column_pane(demo, split, "List · 100,000 rows · drag to reorder");
    sulfur_pane *middle = column_pane(demo, split, "Tree · lazy children and connectors");
    sulfur_pane *right = column_pane(demo, split, "Table · click a header to sort");
    sulfur_ui_splitter *divider = NULL;
    keep(demo, sulfur_ui_splitter_create(demo->ui, left, middle, NULL, &divider));
    keep(demo, sulfur_ui_splitter_create(demo->ui, middle, right, NULL, &divider));
    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_configuration){
        .multiple = true, .allow_empty = true, .alternating = true, .separators = true,
        .activation = SULFUR_UI_COLLECTION_DOUBLE_CLICK, .drag_reorder = true, .empty_text = "No results",
    }, &demo->list));
    keep(demo, sulfur_ui_collection_set_model(demo->list, 100000, list_item, demo));
    put(demo, left, sulfur_ui_collection_control(demo->list), fill, fill);
    keep(demo, sulfur_pane_create_detached(&demo->custom_row));
    keep(demo, sulfur_pane_set_layout(demo->custom_row, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW}));
    button(demo, demo->custom_row, "Custom row control", false);
    keep(demo, sulfur_ui_collection_update(demo->list, &(sulfur_ui_collection_item){
        .id = 3, .value = 3, .text = "Custom row", .content = demo->custom_row,
    }));

    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_configuration){
        .tree = true, .connectors = true, .drag_reorder = true, .branch_icon = demo->icon,
    }, &demo->tree));
    const sulfur_ui_collection_item tree[] = {
        {.id = 1, .text = "Workspace", .flags = SULFUR_UI_ITEM_BRANCH},
        {.id = 2, .parent_id = 1, .text = "Documents", .flags = SULFUR_UI_ITEM_BRANCH},
        {.id = 3, .parent_id = 2, .text = "README", .icon = demo->icon},
        {.id = 6, .parent_id = 2, .text = "Draft (disabled)", .flags = SULFUR_UI_ITEM_DISABLED},
        {.id = 7, .parent_id = 1, .text = "Tasks", .flags = SULFUR_UI_ITEM_BRANCH},
        {.id = 8, .parent_id = 7, .text = "Write docs", .flags = SULFUR_UI_ITEM_CHECKBOX | SULFUR_UI_ITEM_CHECKED},
        {.id = 9, .parent_id = 7, .text = "Ship release", .flags = SULFUR_UI_ITEM_CHECKBOX},
        {.id = 4, .parent_id = 1, .text = "Remote assets", .flags = SULFUR_UI_ITEM_LAZY},
    };
    for (size_t i = 0; i < sizeof tree / sizeof tree[0]; ++i) {
        keep(demo, sulfur_ui_collection_insert(demo->tree, &tree[i]));
    }
    keep(demo, sulfur_ui_collection_expand(demo->tree, 1, true));
    keep(demo, sulfur_ui_collection_expand(demo->tree, 2, true));
    keep(demo, sulfur_ui_collection_expand(demo->tree, 7, true));
    put(demo, middle, sulfur_ui_collection_control(demo->tree), fill, fill);

    keep(demo, sulfur_ui_table_create(demo->ui, &(sulfur_ui_table_configuration){
        .style = {.fields = SULFUR_UI_TABLE_CELL_LAYOUT,
            .layout = {.padding = {6, 2, 6, 2}, .vertical = SULFUR_LAYOUT_MIDDLE}},
        .selection = SULFUR_UI_TABLE_SELECT_ROW, .multiple = true, .alternating_rows = true, .separators = true,
        .column_header_height = 26,
    }, &demo->table));
    const char *headers[] = {"Name", "Kind", "KB"};
    for (uint64_t i = 1; i <= 3; ++i) {
        keep(demo, sulfur_ui_table_insert_track(demo->table, SULFUR_UI_TABLE_COLUMNS, &(sulfur_ui_table_track){
            .id = i, .definition = {.size = {i == 1 ? SULFUR_LAYOUT_SIZE_FIXED : SULFUR_LAYOUT_SIZE_FILL, i == 1 ? 124 : 1},
                .minimum = 40, .header.text = headers[i - 1],
                .frozen = i == 1 ? SULFUR_UI_TABLE_FROZEN_LEADING : SULFUR_UI_TABLE_SCROLLING,
                .flags = SULFUR_UI_TABLE_TRACK_RESIZABLE | SULFUR_UI_TABLE_TRACK_REORDERABLE}}, 0));
    }
    for (uint64_t i = 1; i <= sizeof files / sizeof files[0]; ++i) {
        keep(demo, sulfur_ui_table_insert_track(demo->table, SULFUR_UI_TABLE_ROWS, &(sulfur_ui_table_track){
            .id = i, .definition = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 24}}}, 0));
        char size[16];
        (void)snprintf(size, sizeof size, "%u", files[i - 1].size);
        keep(demo, sulfur_ui_table_set_text(demo->table, i, 1, files[i - 1].name));
        keep(demo, sulfur_ui_table_set_text(demo->table, i, 2, files[i - 1].kind));
        keep(demo, sulfur_ui_table_set_text(demo->table, i, 3, size));
    }
    put(demo, right, sulfur_ui_table_control(demo->table), fill, fill);
    demo->collection_readout = caption(demo, page, "Select, double-click, check, expand or drag an item", 13);
}

static sulfur_ui_progress *progress(gallery *demo, sulfur_pane *pane, sulfur_ui_progress_configuration config,
    const char *text, sulfur_layout_size width_size, sulfur_layout_size height_size)
{
    sulfur_ui_progress *bar = NULL;
    keep(demo, sulfur_ui_progress_create(demo->ui, &bar));
    keep(demo, sulfur_ui_progress_configure(bar, &config));
    if (text != NULL) keep(demo, sulfur_ui_control_set_text(sulfur_ui_progress_control(bar), text));
    put(demo, pane, sulfur_ui_progress_control(bar), width_size, height_size);
    return bar;
}

static void set_progress_value(gallery *demo, double value)
{
    for (size_t i = 0; i < sizeof demo->determinate / sizeof demo->determinate[0]; ++i) {
        keep(demo, sulfur_ui_progress_set_value(demo->determinate[i], value));
    }
    char text[48];
    (void)snprintf(text, sizeof text, "Uploading %.0f of 100 files", value);
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_progress_control(demo->determinate[3]), text));
}

static void apply_progress_options(gallery *demo)
{
    bool running = sulfur_ui_switch_get_value(demo->progress_running);
    sulfur_ui_checkbox_value reversed = SULFUR_UI_CHECKBOX_UNCHECKED;
    keep(demo, sulfur_ui_checkbox_get_value(demo->progress_reversed, &reversed));
    for (size_t i = 0; i < sizeof demo->activity / sizeof demo->activity[0]; ++i) {
        sulfur_ui_progress_configuration config;
        keep(demo, sulfur_ui_progress_get_configuration(demo->activity[i], &config));
        config.running = running;
        config.state = running ? SULFUR_UI_PROGRESS_NORMAL : SULFUR_UI_PROGRESS_PAUSED;
        keep(demo, sulfur_ui_progress_configure(demo->activity[i], &config));
    }
    for (size_t i = 0; i < sizeof demo->determinate / sizeof demo->determinate[0]; ++i) {
        sulfur_ui_progress_configuration config;
        keep(demo, sulfur_ui_progress_get_configuration(demo->determinate[i], &config));
        config.reversed = reversed == SULFUR_UI_CHECKBOX_CHECKED;
        keep(demo, sulfur_ui_progress_configure(demo->determinate[i], &config));
    }
}

static void progress_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[3];
    const sulfur_layout_size content = {0};
    caption_sized(demo, page, "Progress and activity", 21, fill);
    sulfur_pane *toolbar = row(demo, page, 14, content);
    demo->advance = sulfur_ui_button_control(action(demo, toolbar, "Advance +17"));
    caption(demo, toolbar, "Value", 14);
    keep(demo, sulfur_ui_slider_create(demo->ui, &demo->progress_value));
    keep(demo, sulfur_ui_slider_set_range(demo->progress_value, 0, 100));
    keep(demo, sulfur_ui_slider_set_value(demo->progress_value, 38, false));
    keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_slider_control(demo->progress_value), "Progress value", NULL));
    put(demo, toolbar, sulfur_ui_slider_control(demo->progress_value), (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 220},
        (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 34});
    demo->progress_reversed = checkbox(demo, toolbar, "Reversed");
    keep(demo, sulfur_ui_switch_create(demo->ui, &demo->progress_running));
    keep(demo, sulfur_ui_switch_set_value(demo->progress_running, true, false));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_switch_control(demo->progress_running), "Activity running"));
    put(demo, toolbar, sulfur_ui_switch_control(demo->progress_running), content, content);

    sulfur_pane *looks = row(demo, page, 24, content);
    sulfur_pane *plain = section(demo, looks, SULFUR_PANE_LAYOUT_COLUMN, "Determinate · default look", fill, content);
    sulfur_pane *skinned = section(demo, looks, SULFUR_PANE_LAYOUT_COLUMN, "Determinate · SVG override", fill, content);
    const sulfur_ui_progress_configuration bar = {.maximum = 100, .value = 38, .label = SULFUR_UI_PROGRESS_PERCENT,
        .thickness = 22, .transition_ns = UINT64_C(240000000)};
    demo->determinate[0] = progress(demo, plain, bar, NULL, fill, content);
    demo->determinate[1] = progress(demo, skinned, bar, NULL, fill, content);
    keep(demo, sulfur_ui_control_set_skin_memory(sulfur_ui_progress_control(demo->determinate[1]),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_TRACK_CONTENT, .sizing = SULFUR_UI_SKIN_STRETCH},
        track_svg, sizeof track_svg - 1U));
    demo->progress = demo->determinate[0];

    sulfur_pane *labels = row(demo, page, 24, content);
    sulfur_pane *number = section(demo, labels, SULFUR_PANE_LAYOUT_COLUMN, "Label · number", fill, content);
    sulfur_pane *text = section(demo, labels, SULFUR_PANE_LAYOUT_COLUMN, "Label · custom text", fill, content);
    demo->determinate[2] = progress(demo, number, (sulfur_ui_progress_configuration){.maximum = 100, .value = 38,
        .label = SULFUR_UI_PROGRESS_NUMBER, .thickness = 22, .transition_ns = UINT64_C(240000000)}, NULL, fill, content);
    demo->determinate[3] = progress(demo, text, (sulfur_ui_progress_configuration){.maximum = 100, .value = 38,
        .label = SULFUR_UI_PROGRESS_TEXT, .thickness = 22, .transition_ns = UINT64_C(240000000)}, NULL, fill, content);

    sulfur_pane *activity = row(demo, page, 24, content);
    sulfur_pane *busy = section(demo, activity, SULFUR_PANE_LAYOUT_COLUMN, "Indeterminate", fill, content);
    sulfur_pane *spinners = section(demo, activity, SULFUR_PANE_LAYOUT_ROW, "Spinners · small and large", fill, content);
    demo->activity[0] = progress(demo, busy, (sulfur_ui_progress_configuration){.maximum = 100,
        .mode = SULFUR_UI_PROGRESS_INDETERMINATE, .running = true, .thickness = 22}, "Working", fill, content);
    demo->activity[1] = progress(demo, spinners, (sulfur_ui_progress_configuration){.maximum = 100,
        .mode = SULFUR_UI_PROGRESS_SPINNER, .running = true, .thickness = 20}, "Syncing",
        (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 120}, content);
    demo->activity[2] = progress(demo, spinners, (sulfur_ui_progress_configuration){.maximum = 100,
        .mode = SULFUR_UI_PROGRESS_SPINNER, .running = true, .thickness = 36}, "Rendering",
        (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 150}, content);

    caption(demo, page, "States", 15);
    sulfur_pane *states = row(demo, page, 18, fill);
    const struct {
        sulfur_ui_progress_state state;
        const char *name;
        double value;
    } kinds[] = {
        {SULFUR_UI_PROGRESS_NORMAL, "Normal", 45}, {SULFUR_UI_PROGRESS_ACTIVE, "Active", 60},
        {SULFUR_UI_PROGRESS_PAUSED, "Paused", 45}, {SULFUR_UI_PROGRESS_WARNING, "Warning", 80},
        {SULFUR_UI_PROGRESS_ERROR, "Error", 30}, {SULFUR_UI_PROGRESS_COMPLETED, "Completed", 100},
    };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; ++i) {
        sulfur_pane *state = column_pane(demo, states, kinds[i].name);
        sulfur_ui_progress *bar = progress(demo, state, (sulfur_ui_progress_configuration){.maximum = 100,
            .value = kinds[i].value, .vertical = true, .state = kinds[i].state, .thickness = 44,
            .label = SULFUR_UI_PROGRESS_PERCENT}, NULL, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 96}, fill);
        keep(demo, sulfur_ui_control_set_alignment(sulfur_ui_progress_control(bar), SULFUR_UI_ALIGN_CENTER,
            SULFUR_UI_ALIGN_CENTER));
    }
    set_progress_value(demo, 38);
}

static sulfur_ui_modal *variant(gallery *demo, sulfur_ui_modal_variant_configuration config)
{
    sulfur_ui_modal *modal = NULL;
    keep(demo, sulfur_ui_modal_create(demo->ui, &modal));
    keep(demo, sulfur_ui_modal_configure(modal, &config));
    return modal;
}

static sulfur_ui_control *opener(gallery *demo, sulfur_pane *pane, const char *label, sulfur_ui_modal *modal)
{
    sulfur_ui_control *control = sulfur_ui_button_control(action(demo, pane, label));
    if (demo->opener_count < sizeof demo->openers / sizeof demo->openers[0]) {
        demo->openers[demo->opener_count] = control;
        demo->opened[demo->opener_count++] = modal;
    }
    return control;
}

static void embedded_card(gallery *demo, sulfur_pane *parent, sulfur_pane **card, const char *title, bool skinned)
{
    *card = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *header = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    sulfur_pane *content = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *footer = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, parent, *card, fill, fill);
    keep(demo, sulfur_ui_card_configure(*card, header, content, footer, &(sulfur_ui_modal_appearance){
        .background = {0.26f, 0.52f, 0.76f, 0.14f},
        .border = {0.26f, 0.52f, 0.76f, 1},
        .border_thickness = 1, .corner_radius = 10, .padding = {10, 4, 10, 6}, .shadow = true}));
    if (skinned) keep(demo, sulfur_ui_card_set_skin_svg(demo->ui, *card, demo->card_art));
    sulfur_ui_control *labels[] = {caption(demo, header, title, 14),
        caption(demo, content, skinned ? "The same card with SVG artwork replacing the default look." : "Cards sit in the ordinary pane layout.", 13)};
    for (size_t i = 0; skinned && i < 2; ++i) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_TEXT,
            .values = {.font_size = i == 0 ? 14 : 13, .padding_x = 2, .padding_y = 2, .text = {1, 0.97f, 0.9f, 1}},
        };
        keep(demo, sulfur_ui_control_set_style(labels[i], &style));
    }
    sulfur_ui_button *primary = styled_button(demo, footer, "Open", SULFUR_UI_STYLE_SUGGESTED);
    (void)primary;
    action(demo, footer, "Later");
}

static void modal_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[4];
    const sulfur_layout_size content = {0};
    caption_sized(demo, page, "Modal variations", 21, fill);

    caption(demo, page, "Tooltips · hover or focus each side", 13);
    sulfur_pane *tips = row(demo, page, 8, content);
    const char *sides[] = {"Above", "Below", "Left", "Right"};
    const sulfur_ui_modal_side placements[] = {SULFUR_UI_MODAL_ABOVE, SULFUR_UI_MODAL_BELOW,
        SULFUR_UI_MODAL_LEFT, SULFUR_UI_MODAL_RIGHT};
    for (unsigned i = 0; i < 4; ++i) {
        sulfur_ui_control *tip = sulfur_ui_button_control(action(demo, tips, sides[i]));
        sulfur_ui_modal *tooltip = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_TOOLTIP,
            .text = "Tooltips are passive", .icon = i == 0 ? demo->icon : NULL, .open_delay_ns = UINT64_C(300000000)});
        keep(demo, sulfur_ui_modal_set_anchor(tooltip, tip, placements[i], SULFUR_UI_MODAL_ALIGN_CENTER, 6, 0, 0));
        if (i == 0) demo->tooltip = tooltip;
    }
    sulfur_ui_control *follow = sulfur_ui_button_control(action(demo, tips, "Follows the pointer"));
    sulfur_ui_modal *pointer_tip = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_TOOLTIP,
        .text = "I follow the pointer", .follow_pointer = true, .open_delay_ns = UINT64_C(150000000)});
    keep(demo, sulfur_ui_modal_set_anchor(pointer_tip, follow, SULFUR_UI_MODAL_BELOW, SULFUR_UI_MODAL_ALIGN_START, 12, 0, 0));

    caption(demo, page, "Dialogs · blocking, modeless, and tones", 13);
    sulfur_pane *dialogs = row(demo, page, 8, content);
    demo->dialog = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_DIALOG,
        .tone = SULFUR_UI_MODAL_CONFIRMATION, .title = "Apply changes?", .text = "This dialog blocks the page and dims it.",
        .blocking = true, .dim_background = true, .draggable = true, .resizable = true});
    keep(demo, sulfur_ui_modal_set_size_limits(demo->dialog, 300, 175, 600, 410));
    keep(demo, sulfur_ui_modal_set_fixed_size(demo->dialog, 390, 210));
    keep(demo, sulfur_ui_modal_add_action(demo->dialog, 1, "Apply", true, false, true, NULL));
    keep(demo, sulfur_ui_modal_add_action(demo->dialog, 2, "Cancel", false, true, true, NULL));
    sulfur_pane *dialog_body = NULL;
    keep(demo, sulfur_ui_modal_get_regions(demo->dialog, NULL, &dialog_body, NULL));
    sulfur_ui_control *detail = button(demo, dialog_body, "Details popover", false);
    demo->nested = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_POPOVER,
        .text = "This popover belongs to the dialog.", .activation = SULFUR_UI_MODAL_ON_CLICK,
        .outside_press = true, .anchor_indicator = true});
    keep(demo, sulfur_ui_modal_set_parent(demo->nested, demo->dialog));
    keep(demo, sulfur_ui_modal_set_anchor(demo->nested, detail, SULFUR_UI_MODAL_RIGHT,
        SULFUR_UI_MODAL_ALIGN_START, 8, 0, 0));
    opener(demo, dialogs, "Confirmation", demo->dialog);
    sulfur_ui_modal *modeless = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_DIALOG,
        .tone = SULFUR_UI_MODAL_INFORMATION, .title = "Inspector", .text = "Modeless: drag me, resize me, keep using the page.",
        .draggable = true, .resizable = true, .close_button = true});
    keep(demo, sulfur_ui_modal_set_size_limits(modeless, 260, 140, 520, 360));
    keep(demo, sulfur_ui_modal_set_fixed_size(modeless, 320, 160));
    opener(demo, dialogs, "Modeless", modeless);
    const struct {
        sulfur_ui_modal_tone tone;
        const char *label, *title, *text;
    } tones[] = {
        {SULFUR_UI_MODAL_WARNING, "Warning", "Unsaved changes", "Leave without saving?"},
        {SULFUR_UI_MODAL_ERROR, "Error", "Export failed", "The disk is full."},
    };
    for (size_t i = 0; i < 2; ++i) {
        sulfur_ui_modal_variant_configuration config;
        sulfur_ui_modal_dialog_configuration_default(tones[i].tone, &config);
        config.title = tones[i].title;
        config.text = tones[i].text;
        sulfur_ui_modal *dialog = variant(demo, config);
        keep(demo, sulfur_ui_modal_set_fixed_size(dialog, 330, 160));
        keep(demo, sulfur_ui_modal_add_action(dialog, 1, i == 0 ? "Leave" : "OK", true, false, true, NULL));
        if (i == 0) keep(demo, sulfur_ui_modal_add_action(dialog, 2, "Stay", false, true, true, NULL));
        opener(demo, dialogs, tones[i].label, dialog);
    }

    caption(demo, page, "Popovers and cards", 13);
    sulfur_pane *popovers = row(demo, page, 8, content);
    demo->card_button = sulfur_ui_button_control(action(demo, popovers, "Floating card"));
    sulfur_ui_control *pop = sulfur_ui_button_control(action(demo, popovers, "Popover · click"));
    sulfur_ui_control *hover = sulfur_ui_button_control(action(demo, popovers, "Hover card"));
    demo->floating_card = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_CARD,
        .title = "Floating card", .text = "The same header, body and footer layout.", .close_button = true,
        .outside_press = true});
    keep(demo, sulfur_ui_modal_set_size_limits(demo->floating_card, 285, 118, 400, 200));
    demo->popover = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_POPOVER,
        .title = "Quick edit", .activation = SULFUR_UI_MODAL_ON_CLICK,
        .anchor_indicator = true, .outside_press = true, .acquire_focus = true});
    keep(demo, sulfur_ui_modal_set_anchor(demo->popover, pop, SULFUR_UI_MODAL_BELOW, SULFUR_UI_MODAL_ALIGN_CENTER, 8, 0, 0));
    keep(demo, sulfur_ui_modal_set_size_limits(demo->popover, 240, 106, 380, 220));
    sulfur_pane *body = NULL;
    keep(demo, sulfur_ui_modal_get_regions(demo->popover, NULL, &body, NULL));
    sulfur_ui_text_field *entry = NULL;
    keep(demo, sulfur_ui_text_field_create(demo->ui, &entry));
    keep(demo, sulfur_ui_text_field_set_text(entry, "Editable popover"));
    put(demo, body, sulfur_ui_text_field_control(entry), fill, (sulfur_layout_size){0});
    demo->hover_card = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_POPOVER,
        .title = "Rich preview", .text = "Move the pointer into this card.", .icon = demo->icon,
        .activation = SULFUR_UI_MODAL_ON_HOVER, .anchor_indicator = true,
        .open_delay_ns = UINT64_C(180000000), .close_delay_ns = UINT64_C(125000000)});
    keep(demo, sulfur_ui_modal_set_anchor(demo->hover_card, hover, SULFUR_UI_MODAL_BELOW,
        SULFUR_UI_MODAL_ALIGN_CENTER, 10, 0, 0));

    caption(demo, page, "Notifications · stack, pause on hover, time out", 13);
    sulfur_pane *toasts = row(demo, page, 8, content);
    const struct {
        sulfur_ui_modal_tone tone;
        const char *label, *text;
    } notes[] = {
        {SULFUR_UI_MODAL_SUCCESS, "Success", "Workspace saved"},
        {SULFUR_UI_MODAL_WARNING, "Warning", "Review the pending changes"},
        {SULFUR_UI_MODAL_ERROR, "Error", "Upload failed · retrying"},
        {SULFUR_UI_MODAL_INFORMATION, "Information", "3 people are viewing this"},
    };
    for (size_t i = 0; i < 4; ++i) {
        demo->notifications[i] = variant(demo, (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_NOTIFICATION,
            .tone = notes[i].tone, .text = notes[i].text,
            .icon = demo->icon, .timeout_ns = UINT64_C(5500000000), .close_button = true, .pause_on_hover = true,
            .stack_notifications = true, .animation_ns = UINT64_C(160000000)});
        keep(demo, sulfur_ui_modal_set_size_limits(demo->notifications[i], 245, 70, 365, 130));
        opener(demo, toasts, notes[i].label, demo->notifications[i]);
    }
    demo->toast_button = sulfur_ui_button_control(action(demo, toasts, "All four"));

    caption(demo, page, "Embedded cards · default look and SVG override", 13);
    sulfur_pane *cards = row(demo, page, 16, fill);
    embedded_card(demo, cards, &demo->card, "Embedded card", false);
    embedded_card(demo, cards, &demo->skinned_card, "Skinned card", true);
}

static bool source_file(const char *name, void *user)
{
    (void)user;
    const char *extension = strrchr(name, '.');
    return extension != NULL && (strcmp(extension, ".c") == 0 || strcmp(extension, ".h") == 0);
}

static void update_color(gallery *demo)
{
    sulfur_graphics_color color = {0};
    keep(demo, sulfur_ui_color_selector_get_color(demo->color_selector, &color));
    char hex[10];
    snprintf(hex, sizeof hex, "#%02X%02X%02X%02X", (unsigned)lround(color.red * 255),
        (unsigned)lround(color.green * 255), (unsigned)lround(color.blue * 255), (unsigned)lround(color.alpha * 255));
    keep(demo, sulfur_ui_text_field_set_text(demo->color_hex, hex));
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    for (size_t i = 0; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        style.states[i] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_BACKGROUND, .values.background = color,
        };
    }
    keep(demo, sulfur_ui_control_set_style(demo->swatch, &style));
}

static void selector_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[5];
    keep(demo, sulfur_pane_set_layout(page, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 8, .padding = {24, 16, 24, 16}, .overflow = SULFUR_LAYOUT_SCROLL,
    }));
    caption(demo, page, "File system selector", 22);
    const char *titles[] = {"File", "Directory", "C source or header (.c, .h)"};
    const char *actions[] = {"Choose file", "Choose directory", "Choose source"};
    const char *start = demo->window == NULL ? "." : getenv("BUILD_WORKSPACE_DIRECTORY");
    for (size_t i = 0; i < selector_count; ++i) {
        sulfur_pane *group = section(demo, page, SULFUR_PANE_LAYOUT_ROW, titles[i], fill, (sulfur_layout_size){0});
        keep(demo, sulfur_ui_file_selector_create(demo->ui, &(sulfur_ui_file_selector_configuration){
            .mode = i == 1 ? SULFUR_UI_SELECT_DIRECTORY : SULFUR_UI_SELECT_FILE,
            .initial_directory = start, .title = actions[i], .accept_file = i == 2 ? source_file : NULL,
        }, &demo->selectors[i]));
        keep(demo, sulfur_ui_text_field_create(demo->ui, &demo->paths[i]));
        keep(demo, sulfur_ui_text_field_configure(demo->paths[i], &(sulfur_ui_text_field_configuration){
            .read_only = true, .placeholder = "No selection",
        }));
        put(demo, group, sulfur_ui_text_field_control(demo->paths[i]), fill, (sulfur_layout_size){0});
        sulfur_ui_control *choose = opener(demo, group, actions[i], demo->selectors[i]);
        keep(demo, sulfur_ui_control_set_size_limits(choose, 156, 0, 0, 0));
    }
    caption(demo, page, "Double-click a folder to browse. Press Esc to keep your previous selection.", 13);

    caption(demo, page, "Color selector", 22);
    sulfur_pane *group = section(demo, page, SULFUR_PANE_LAYOUT_ROW, NULL, fill, (sulfur_layout_size){0});
    keep(demo, sulfur_ui_color_selector_create(demo->ui, &(sulfur_ui_color_selector_configuration){
        .initial_color = {0.22f, 0.57f, 0.91f, 1},
    }, &demo->color_selector));
    demo->swatch = opener(demo, group, "", demo->color_selector);
    keep(demo, sulfur_ui_control_set_size_limits(demo->swatch, 58, 34, 58, 34));
    keep(demo, sulfur_ui_control_set_accessibility(demo->swatch, "Choose color", "Open the color selector"));
    keep(demo, sulfur_ui_text_field_create(demo->ui, &demo->color_hex));
    keep(demo, sulfur_ui_text_field_configure(demo->color_hex, &(sulfur_ui_text_field_configuration){.read_only = true}));
    sulfur_ui_control *hex = sulfur_ui_text_field_control(demo->color_hex);
    keep(demo, sulfur_ui_control_set_accessibility(hex, "Selected color", "Hexadecimal RGBA"));
    put(demo, group, hex, fill, (sulfur_layout_size){0});
    sulfur_ui_control *choose = opener(demo, group, "Choose color", demo->color_selector);
    keep(demo, sulfur_ui_control_set_size_limits(choose, 156, 0, 0, 0));
    update_color(demo);

    caption(demo, page, "Date and time", 22);
    demo->date_row = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    keep(demo, sulfur_pane_set_layout(demo->date_row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 20}));
    put_pane(demo, page, demo->date_row, fill, (sulfur_layout_size){0});
    const char *labels[] = {"Date selector", "Time selector", "Date and time selector"};
    const sulfur_ui_datetime_configuration dates[] = {
        {.kind = SULFUR_UI_SELECT_DATE, .initial = {2026, 12, 20, 0, 0}},
        {.kind = SULFUR_UI_SELECT_TIME, .initial = {.hour = 9, .minute = 30}, .time_dropdown = true},
        {.kind = SULFUR_UI_SELECT_DATE_TIME, .initial = {2027, 1, 4, 14, 5}, .time_dropdown = true},
    };
    for (size_t i = 0; i < 3; ++i) {
        sulfur_pane *row = section(demo, demo->date_row, SULFUR_PANE_LAYOUT_ROW, labels[i],
            (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, i == 0 ? 21 : i == 1 ? 28 : 45}, (sulfur_layout_size){0});
        keep(demo, sulfur_ui_datetime_selector_create(demo->ui, row, &dates[i], &demo->dates[i]));
    }
    caption(demo, page, "Type YYYY-MM-DD or open the calendar. Choose a half-hour shortcut or enter any minute.", 13);
}

static sulfur_event_flow selector_closed(const void *payload, void *user)
{
    const sulfur_ui_modal_event *event = payload;
    gallery *demo = user;
    if (event->kind == SULFUR_UI_MODAL_CLOSED) {
        if (event->modal_id == sulfur_ui_modal_id(demo->color_selector)) {
            update_color(demo);
        }
        for (size_t i = 0; i < selector_count; ++i) {
            if (event->modal_id == sulfur_ui_modal_id(demo->selectors[i])) {
                const char *path = sulfur_ui_file_selector_path(demo->selectors[i]);
                if (path != NULL) {
                    keep(demo, sulfur_ui_text_field_set_text(demo->paths[i], path));
                }
            }
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow gallery_input(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_event *event = payload;
    if (event->kind != SULFUR_UI_ACTIVATED) return SULFUR_EVENT_CONTINUE;
    uint64_t id = event->control_id;
    if (id == sulfur_ui_control_id(sulfur_ui_button_control(demo->stepper[0])) ||
        id == sulfur_ui_control_id(sulfur_ui_button_control(demo->stepper[1]))) {
        demo->stepper_count += id == sulfur_ui_control_id(sulfur_ui_button_control(demo->stepper[1])) ? 1 : -1;
        update_readouts(demo);
    } else if (id == sulfur_ui_control_id(demo->move)) {
        keep(demo, sulfur_ui_collection_move(demo->list, 8, 0, 1));
        keep(demo, sulfur_ui_collection_scroll_to(demo->list, 8));
    } else if (id == sulfur_ui_control_id(demo->jump)) {
        keep(demo, sulfur_ui_collection_scroll_to(demo->list, 50000));
        keep(demo, sulfur_ui_collection_select(demo->list, 50000, true));
    } else if (id == sulfur_ui_control_id(demo->expand_all) || id == sulfur_ui_control_id(demo->collapse_all)) {
        keep(demo, sulfur_ui_collection_expand_all(demo->tree, id == sulfur_ui_control_id(demo->expand_all)));
    } else if (id == sulfur_ui_control_id(demo->advance)) {
        sulfur_ui_progress_configuration config;
        keep(demo, sulfur_ui_progress_get_configuration(demo->progress, &config));
        double next = config.value >= 100 ? 0 : fmin(100, config.value + 17);
        keep(demo, sulfur_ui_slider_set_value(demo->progress_value, next, false));
        set_progress_value(demo, next);
    } else if (id == sulfur_ui_control_id(demo->card_button)) {
        keep(demo, sulfur_ui_modal_open(demo->floating_card));
    } else if (id == sulfur_ui_control_id(demo->toast_button)) {
        for (size_t i = 0; i < 4; ++i) keep(demo, sulfur_ui_modal_open(demo->notifications[i]));
    } else {
        for (size_t i = 0; i < demo->opener_count; ++i) {
            if (id == sulfur_ui_control_id(demo->openers[i])) keep(demo, sulfur_ui_modal_open(demo->opened[i]));
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow theme_selected(const void *payload, void *user)
{
    const sulfur_ui_selection_event *event = payload;
    gallery *demo = user;
    for (unsigned i = 0; i < 2; ++i) {
        if (event->selected_member_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->theme_choice[i]))) {
            demo->dark = i == 1;
            keep(demo, sulfur_ui_set_theme(demo->ui, demo->dark ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT));
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow slider_option_changed(const void *payload, void *user)
{
    (void)payload;
    gallery *demo = user;
    apply_slider_options(demo);
    apply_list_view(demo);
    apply_progress_options(demo);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow slider_changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    gallery *demo = user;
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_slider_control(demo->progress_value))) {
        if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED) set_progress_value(demo, event->value);
    } else if ((event->control_id == sulfur_ui_control_id(sulfur_ui_slider_control(demo->slider)) ||
        event->control_id == sulfur_ui_control_id(sulfur_ui_slider_control(demo->range_slider))) &&
        (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED || event->kind == SULFUR_UI_SLIDER_VALUE_COMMITTED)) {
        update_readouts(demo);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow input_changed(const void *payload, void *user)
{
    const sulfur_ui_dropdown_event *event = payload;
    gallery *demo = user;
    if (event->kind == SULFUR_UI_DROPDOWN_REQUEST_ITEMS) return SULFUR_EVENT_CONTINUE;
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_dropdown_control(demo->colors)) &&
        event->choice.item_id != 0U && !event->choice.custom && event->choice.value < sizeof palette / sizeof palette[0]) {
        color_second_line(demo, (size_t)event->choice.value);
    }
    char line[128];
    (void)snprintf(line, sizeof line, "%s: %s", event->kind == SULFUR_UI_DROPDOWN_ACTION ? "Action" : "Selected",
        event->choice.label == NULL ? "None" : event->choice.label);
    keep(demo, sulfur_ui_control_set_text(demo->input_readout, line));
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow table_changed(const void *payload, void *user)
{
    const sulfur_ui_table_event *event = payload;
    gallery *demo = user;
    if (event->control_id != sulfur_ui_control_id(sulfur_ui_table_control(demo->table))) return SULFUR_EVENT_CONTINUE;
    char text[96];
    if (event->kind == SULFUR_UI_TABLE_HEADER_ACTIVATED && event->column_id != 0U) {
        demo->sort_descending = demo->sort_column == event->column_id && !demo->sort_descending;
        demo->sort_column = event->column_id;
        keep(demo, sulfur_ui_table_set_sort(demo->table, SULFUR_UI_TABLE_ROWS, &(sulfur_ui_table_sort_key){
            .column_id = event->column_id, .descending = demo->sort_descending}, 1U, compare_files, NULL));
        (void)snprintf(text, sizeof text, "Table sorted by column %llu, %s", (unsigned long long)event->column_id,
            demo->sort_descending ? "descending" : "ascending");
        keep(demo, sulfur_ui_control_set_text(demo->collection_readout, text));
    } else if (event->kind == SULFUR_UI_TABLE_SELECTION_CHANGED && event->row_id != 0U && event->selected) {
        (void)snprintf(text, sizeof text, "Table row selected: %s", files[event->row_id - 1U].name);
        keep(demo, sulfur_ui_control_set_text(demo->collection_readout, text));
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow load_children(const void *payload, void *user)
{
    const sulfur_ui_collection_event *event = payload;
    gallery *demo = user;
    if (event->control_id != sulfur_ui_control_id(sulfur_ui_collection_control(demo->list)) &&
        event->control_id != sulfur_ui_control_id(sulfur_ui_collection_control(demo->tree))) {
        return SULFUR_EVENT_CONTINUE;
    }
    static const char *const kinds[] = {"Selection changed", "Activated", "Reordered", "Expanded", "Collapsed",
        "Loading children of", "Check changed"};
    if (event->kind <= SULFUR_UI_COLLECTION_CHECK_CHANGED && demo->collection_readout != NULL) {
        char text[96];
        (void)snprintf(text, sizeof text, "%s · item %llu%s", kinds[event->kind], (unsigned long long)event->item_id,
            event->kind == SULFUR_UI_COLLECTION_CHECK_CHANGED ? (event->checked ? " (checked)" : " (unchecked)") : "");
        keep(demo, sulfur_ui_control_set_text(demo->collection_readout, text));
    }
    if (event->kind == SULFUR_UI_COLLECTION_REQUEST_CHILDREN && event->item_id == 4) {
        keep(demo, sulfur_ui_collection_insert(demo->tree, &(sulfur_ui_collection_item){
            .id = 5, .parent_id = 4, .text = "Loaded preview.svg", .icon = demo->icon}));
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow configured(const void *payload, void *user)
{
    if (((const sulfur_window_event *)payload)->kind == SULFUR_WINDOW_CONFIGURED) {
        ((gallery *)user)->dirty = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static void setup(gallery *demo, sulfur_graphics_context *graphics)
{
    if (demo->window == NULL) {
        demo->root = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
        keep(demo, sulfur_pane_set_layout(demo->root, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN}));
    } else {
        keep(demo, sulfur_window_get_default_pane(demo->window, &demo->root));
    }
    static const uint8_t rgba[4 * 4 * 4] = {
        45, 180, 210, 255, 45, 180, 210, 255, 90, 225, 250, 255, 90, 225, 250, 255,
        45, 180, 210, 255, 45, 180, 210, 255, 90, 225, 250, 255, 90, 225, 250, 255,
        90, 225, 250, 255, 90, 225, 250, 255, 45, 180, 210, 255, 45, 180, 210, 255,
        90, 225, 250, 255, 90, 225, 250, 255, 45, 180, 210, 255, 45, 180, 210, 255,
    };
    keep(demo, sulfur_graphics_texture_create(graphics, 4, 4, rgba, &demo->image));
    keep(demo, sulfur_svg_load_memory(diamond, sizeof diamond - 1U, &demo->icon));
    keep(demo, sulfur_svg_load_memory(radio_svg, sizeof radio_svg - 1U, &demo->radio_art));
    keep(demo, sulfur_svg_load_memory(select_svg, sizeof select_svg - 1U, &demo->select_art));
    keep(demo, sulfur_svg_load_memory(card_svg, sizeof card_svg - 1U, &demo->card_art));
    keep(demo, sulfur_ui_set_theme(demo->ui, SULFUR_UI_THEME_DARK));
    keep(demo, sulfur_ui_tabs_create(demo->ui, demo->root, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 42, .tab_length = SULFUR_UI_TAB_FILL, .drag_reorder = true,
    }, &demo->tabs));
    const char *names[] = {"Basics", "Inputs and Menus", "Collections", "Progress", "Modals", "Controls"};
    for (size_t i = 0; i < page_count; ++i) {
        demo->pages[i] = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
        keep(demo, sulfur_ui_tabs_insert(demo->tabs, demo->pages[i], i,
            &(sulfur_ui_tab_configuration){.label = names[i], .icon = demo->icon}));
        sulfur_ui_control *tab = sulfur_ui_tabs_control(demo->tabs, sulfur_pane_id(demo->pages[i]));
        keep(demo, sulfur_ui_control_set_alignment(tab, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
    }
    basic_controls(demo);
    edit_controls(demo);
    collection_controls(demo);
    progress_controls(demo);
    modal_controls(demo);
    selector_controls(demo);
    keep(demo, sulfur_ui_tabs_select(demo->tabs, sulfur_pane_id(demo->pages[SULFUR_UI_START_PAGE])));
}

static sulfur_status frame(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info,
    bool *presented)
{
    bool compact = info.logical_width < 930;
    if (demo->compact_tabs != compact) {
        demo->compact_tabs = compact;
        keep(demo, sulfur_pane_set_layout(demo->date_row, &(sulfur_pane_layout){
            .mode = compact ? SULFUR_PANE_LAYOUT_COLUMN : SULFUR_PANE_LAYOUT_ROW, .gap = compact ? 10 : 20}));
        for (size_t i = 0; i < page_count; ++i) {
            sulfur_ui_control *tab = sulfur_ui_tabs_control(demo->tabs, sulfur_pane_id(demo->pages[i]));
            keep(demo, sulfur_ui_control_set_svg_icon(tab, compact ? NULL : demo->icon, 16, 16));
            if (i == 1) {
                keep(demo, sulfur_ui_control_set_text(tab, compact ? "Inputs" : "Inputs and Menus"));
            }
        }
    }
    *presented = false;
    sulfur_status status = demo->window == NULL ? sulfur_graphics_begin(target, width, height, 1)
        : sulfur_window_frame_begin(demo->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_color background = demo->dark ? (sulfur_graphics_color){0.09f, 0.13f, 0.19f, 1}
        : (sulfur_graphics_color){0.88f, 0.91f, 0.95f, 1};
    if (demo->window != NULL) {
        keep(demo, sulfur_pane_set_appearance(demo->root, &(sulfur_pane_appearance){
            .background = background, .opacity = 1}));
        keep(demo, sulfur_ui_render_pane(demo->ui, demo->root, NULL, NULL, NULL));
        keep(demo, sulfur_window_frame_present(demo->window, presented));
        return demo->status;
    }
    /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
    keep(demo, sulfur_graphics_clear(target, background));
    keep(demo, sulfur_pane_draw_background(demo->card, target));
    keep(demo, sulfur_pane_draw_background(demo->skinned_card, target));
    keep(demo, sulfur_ui_render(demo->ui, target, info.display_scale));
    keep(demo, sulfur_graphics_end(target));
    *presented = demo->status == SULFUR_STATUS_SUCCESS;
    return demo->status;
}

static void headless(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info,
    sulfur_event_context *events)
{
    bool presented;
    keep(demo, sulfur_pane_arrange(demo->root, (sulfur_layout_rect){0, 0, width, height}));
    keep(demo, sulfur_ui_set_animations_enabled(demo->ui, false));
    for (size_t i = 0; i < page_count && demo->status == SULFUR_STATUS_SUCCESS; ++i) {
        keep(demo, sulfur_ui_tabs_select(demo->tabs, sulfur_pane_id(demo->pages[i])));
        if (i == 2) keep(demo, sulfur_ui_collection_scroll_to(demo->list, 99000));
        if (i == 5) {
            keep(demo, sulfur_ui_modal_close(demo->floating_card, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
            for (size_t n = 0; n < 4; ++n) {
                keep(demo, sulfur_ui_modal_close(demo->notifications[n], SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
            }
            keep(demo, sulfur_ui_datetime_selector_open_calendar(demo->dates[0]));
            keep(demo, frame(demo, target, info, &presented));
            bool handled = false;
            keep(demo, sulfur_ui_handle_input(demo->ui, &(sulfur_input_event){
                .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_ESC}, &handled));
            keep(demo, sulfur_ui_modal_open(demo->selectors[0]));
            keep(demo, frame(demo, target, info, &presented));
            keep(demo, sulfur_ui_modal_close(demo->selectors[0], SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
            keep(demo, sulfur_ui_control_activate(demo->swatch));
            keep(demo, sulfur_event_dispatch(events, SIZE_MAX, NULL));
            if (!sulfur_ui_modal_is_open(demo->color_selector)) {
                keep(demo, SULFUR_STATUS_INITIALIZATION_FAILED);
            }
        }
        if (i == 4) {
            keep(demo, sulfur_ui_modal_open(demo->dialog));
            keep(demo, sulfur_ui_modal_open(demo->nested));
            keep(demo, frame(demo, target, info, &presented));
            keep(demo, sulfur_ui_modal_close(demo->dialog, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
            keep(demo, sulfur_ui_modal_open(demo->floating_card));
            for (size_t n = 0; n < 4; ++n) keep(demo, sulfur_ui_modal_open(demo->notifications[n]));
        }
        keep(demo, frame(demo, target, info, &presented));
    }
    size_t size = width * height * 4U;
    uint8_t *pixels = malloc(size);
    keep(demo, pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : sulfur_graphics_target_read_rgba8(target, pixels, size));
    if (demo->status == SULFUR_STATUS_SUCCESS && memcmp(pixels, pixels + (width * 10 + 10) * 4, 3) == 0) {
        keep(demo, SULFUR_STATUS_INITIALIZATION_FAILED);
    }
    free(pixels);
}

int main(int argc, char **argv)
{
    bool offscreen = argc > 1 && strcmp(argv[1], "--headless") == 0;
    if (offscreen) {
        --argc;
        ++argv;
    }
    uint32_t limit = 0;
    if (!sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: showcase [--headless] [--frames N]\n", stderr);
        return 2;
    }
    gallery demo = {.dirty = true, .dark = true};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1};
    keep(&demo, sulfur_event_context_create(NULL, &events));
    keep(&demo, sulfur_event_loop_create(events, NULL, &loop));
    if (offscreen) {
        keep(&demo, sulfur_graphics_context_create(&graphics));
        keep(&demo, sulfur_graphics_offscreen_target_create(graphics, width, height, &target));
    } else {
        keep(&demo, sulfur_input_context_create(&input));
        keep(&demo, sulfur_window_context_create(&windows));
        keep(&demo, sulfur_window_attach_event_loop(windows, loop));
        keep(&demo, sulfur_window_attach_input(windows, input));
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur UI Showcase";
        config.width = width;
        config.height = height;
        config.min_width = 620;
        config.min_height = 420;
        keep(&demo, sulfur_window_create(windows, &config, &demo.window));
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        keep(&demo, sulfur_window_context_get_graphics(windows, &graphics));
    }
    keep(&demo, sulfur_ui_context_create(&(sulfur_ui_configuration){.events = events, .loop = loop, .graphics = graphics,
        .input = input, .context_id = 1, .window_id = info.id, .width = info.logical_width,
        .height = info.logical_height}, &demo.ui));
    if (demo.status == SULFUR_STATUS_SUCCESS) setup(&demo, graphics);
    sulfur_event_subscription subscription;
    keep(&demo, sulfur_event_on(events, &sulfur_ui_event_type, 0, gallery_input, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_modal_event_type, 0, selector_closed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_collection_event_type, 0, load_children, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_window_event_type, 0, configured, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_dropdown_event_type, 0, input_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_table_event_type, 0, table_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_selection_event_type, 0, theme_selected, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_checkbox_event_type, 0, slider_option_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_switch_event_type, 0, slider_option_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_slider_event_type, 0, slider_changed, &demo, &subscription));
    if (demo.status == SULFUR_STATUS_SUCCESS) apply_slider_options(&demo);
    if (offscreen && demo.status == SULFUR_STATUS_SUCCESS) headless(&demo, target, info, events);
    uint32_t frames = 0;
    bool retry_frame = false;
    while (!offscreen && demo.status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        if (!info.minimized && (retry_frame || demo.dirty || sulfur_ui_is_dirty(demo.ui) || limit != 0)) {
            if (demo.dirty) {
                keep(&demo, sulfur_ui_set_region(demo.ui, info.id, 0, 0, info.logical_width, info.logical_height));
                demo.dirty = false;
            }
            bool presented;
            keep(&demo, frame(&demo, NULL, info, &presented));
            retry_frame = !presented;
            if (presented && ++frames == limit) break;
        }
        keep(&demo, info.minimized ? sulfur_event_loop_wait(loop) :
            retry_frame ? sulfur_event_loop_wait_timeout(loop, 16000000U) :
            limit != 0 ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop));
        keep(&demo, sulfur_event_loop_dispatch(loop, 0, NULL));
        keep(&demo, sulfur_ui_last_error(demo.ui));
    }
    sulfur_ui_context_destroy(demo.ui);
    sulfur_pane_destroy(demo.custom_row);
    sulfur_svg_destroy(demo.icon);
    sulfur_svg_destroy(demo.radio_art);
    sulfur_svg_destroy(demo.select_art);
    sulfur_svg_destroy(demo.card_art);
    sulfur_graphics_texture_destroy(demo.image);
    if (offscreen) {
        while (demo.pane_count > 0) sulfur_pane_destroy(demo.panes[--demo.pane_count]);
        sulfur_graphics_target_destroy(target);
        if (graphics != NULL) keep(&demo, sulfur_graphics_context_destroy(graphics));
    } else {
        keep(&demo, sulfur_window_context_destroy_checked(windows));
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (demo.status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Showcase failed: %s\n", sulfur_status_string(demo.status));
        return 1;
    }
    printf("Sulfur UI showcase rendered %u %s frames\n", offscreen ? page_count + 3U : frames, offscreen ? "offscreen" : "window");
    return 0;
}
