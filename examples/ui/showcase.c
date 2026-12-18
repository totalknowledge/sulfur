#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef SULFUR_UI_START_PAGE
#define SULFUR_UI_START_PAGE 0
#endif

enum { width = 880, height = 570, page_count = 5 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_pane *root, *pages[page_count], *panes[64], *card, *custom_row;
    size_t pane_count;
    sulfur_ui_tabs *tabs;
    sulfur_ui_collection *list, *tree;
    sulfur_ui_progress *progress;
    sulfur_ui_slider *slider;
    sulfur_ui_checkbox *slider_options[4];
    sulfur_ui_switch *slider_switches[2];
    sulfur_ui_button *theme_choice[2], *stepper[2];
    sulfur_ui_control *stepper_value, *slider_readout, *input_readout;
    sulfur_ui_dropdown *colors;
    sulfur_ui_text_field *notes;
    sulfur_svg *select_art;
    int stepper_count;
    sulfur_ui_control *filter, *move, *advance, *dialog_button, *card_button, *toast_button;
    sulfur_ui_modal *tooltip, *dialog, *floating_card, *popover, *hover_card, *nested, *notifications[2];
    sulfur_svg *icon, *radio_art;
    sulfur_graphics_texture *image;
    sulfur_status status;
    bool dirty, dark, filtered;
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
}

static void basic_controls(gallery *demo)
{
    sulfur_pane *pane = demo->pages[0];
    const sulfur_layout_size content = {0};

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
    demo->stepper[0] = styled_button(demo, stepper, "−", SULFUR_UI_STYLE_CIRCULAR);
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
    put_pane(demo, pane, ranges_row, fill, fill);
    sulfur_pane *boxes = section(demo, ranges_row, SULFUR_PANE_LAYOUT_COLUMN, "Checkboxes shape the slider", fill, content);
    const char *box_labels[] = {"Show value", "Tick marks and labels", "Snap to steps of 10", "Reverse direction"};
    for (unsigned i = 0; i < 4; ++i) {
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

    sulfur_pane *switches = section(demo, ranges_row, SULFUR_PANE_LAYOUT_COLUMN, "Switches change its behavior", fill, content);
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

    keep(demo, sulfur_ui_checkbox_set_value(demo->slider_options[0], SULFUR_UI_CHECKBOX_CHECKED, true));
    keep(demo, sulfur_ui_checkbox_set_value(demo->slider_options[1], SULFUR_UI_CHECKBOX_CHECKED, true));
    keep(demo, sulfur_ui_switch_set_value(demo->slider_switches[0], true, true));
    update_readouts(demo);
}

static void apply_slider_options(gallery *demo)
{
    bool on[4];
    for (unsigned i = 0; i < 4; ++i) {
        sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
        keep(demo, sulfur_ui_checkbox_get_value(demo->slider_options[i], &value));
        on[i] = value == SULFUR_UI_CHECKBOX_CHECKED;
    }
    keep(demo, sulfur_ui_slider_set_value_display(demo->slider, on[0]));
    keep(demo, sulfur_ui_slider_set_ticks(demo->slider, on[1] ? 6 : 0, on[1]));
    keep(demo, sulfur_ui_slider_set_step(demo->slider, on[2] ? 10 : 0));
    keep(demo, sulfur_ui_slider_set_reversed(demo->slider, on[3]));
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_slider_control(demo->slider),
        sulfur_ui_switch_get_value(demo->slider_switches[0])));
    keep(demo, sulfur_ui_slider_set_update_mode(demo->slider, sulfur_ui_switch_get_value(demo->slider_switches[1])
        ? SULFUR_UI_SLIDER_COMMIT_ON_RELEASE : SULFUR_UI_SLIDER_LIVE));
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

static sulfur_ui_text_field *input(gallery *demo, sulfur_pane *pane, const char *heading,
    sulfur_ui_text_field_config config, const char *text)
{
    caption(demo, pane, heading, 13);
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
    caption_sized(demo, page, "Inputs and menus", 21, fill);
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
    caption(demo, menus, "Icons, shortcuts, separator, disabled", 13);
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "File", actions, 4);
    const sulfur_ui_dropdown_item checks[] = {
        {.id = 1, .label = "Show grid", .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
        {.id = 2, .label = "Show rulers", .flags = SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
        {.id = 3, .label = "Snap to guides", .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
    };
    caption(demo, menus, "Checkable items · stays open", 13);
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "View", checks, 3);
    const sulfur_ui_dropdown_item nested[] = {
        {.id = 1, .label = "Export", .icon = demo->icon},
        {.id = 2, .parent_id = 1, .label = "SVG"}, {.id = 3, .parent_id = 1, .label = "PNG"},
        {.id = 4, .parent_id = 1, .label = "More formats"},
        {.id = 5, .parent_id = 4, .label = "WebP"}, {.id = 6, .parent_id = 4, .label = "PDF"},
        {.id = 7, .label = "Print…", .shortcut = "Ctrl+P"},
    };
    caption(demo, menus, "Nested submenus", 13);
    dropdown(demo, menus, SULFUR_UI_DROPDOWN_MENU, "Share", nested, 7);

    sulfur_pane *selects = section(demo, top, SULFUR_PANE_LAYOUT_COLUMN, "Selects", fill, content);
    keep(demo, sulfur_pane_set_layout(selects, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    const sulfur_ui_dropdown_item cities[] = {
        {.id = 1, .label = "Basel", .icon = demo->icon}, {.id = 2, .label = "Bern"}, {.id = 3, .label = "Geneva"},
        {.id = 4, .label = "Lausanne"}, {.id = 5, .label = "Luzern"}, {.id = 6, .label = "Zürich"},
    };
    caption(demo, selects, "Default look", 13);
    sulfur_ui_dropdown *plain = dropdown(demo, selects, SULFUR_UI_DROPDOWN_SELECT, "Select · default look", cities, 6);
    keep(demo, sulfur_ui_dropdown_set_popup_height(plain, 150));
    caption(demo, selects, "SVG override", 13);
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
    caption(demo, selects, "Typeahead · 20 colors for notes line 2", 13);
    demo->colors = dropdown(demo, selects, SULFUR_UI_DROPDOWN_TYPEAHEAD, "Type a color · try “bl”",
        colors, sizeof colors / sizeof colors[0]);
    keep(demo, sulfur_ui_dropdown_set_popup_height(demo->colors, 160));

    sulfur_pane *fields = section(demo, top, SULFUR_PANE_LAYOUT_COLUMN, "Text fields", fill, content);
    keep(demo, sulfur_pane_set_layout(fields, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    (void)input(demo, fields, "Placeholder · Enter submits",
        (sulfur_ui_text_field_config){.placeholder = "Your name"}, NULL);
    (void)input(demo, fields, "Digits only · at most 6",
        (sulfur_ui_text_field_config){.max_characters = 6, .validate = digits_only, .placeholder = "123456"}, "2026");
    (void)input(demo, fields, "Read-only · select and copy",
        (sulfur_ui_text_field_config){.read_only = true}, "build 0.26.1218");
    sulfur_ui_text_field *off = input(demo, fields, "Disabled",
        (sulfur_ui_text_field_config){.placeholder = "Unavailable"}, NULL);
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_text_field_control(off), false));

    sulfur_pane *split = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(split, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, page, split, fill, fill);
    sulfur_pane *notes = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *below = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    keep(demo, sulfur_pane_set_layout(notes, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 2, .overflow = SULFUR_LAYOUT_CLIP,
    }));
    put_pane(demo, split, notes, fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 95});
    put_pane(demo, split, below, fill, fill);
    caption(demo, notes, "Multiline notes · 10 lines, 3 shown · drag the bar below to resize", 13);
    keep(demo, sulfur_ui_text_field_create(demo->ui, &demo->notes));
    keep(demo, sulfur_ui_text_field_configure(demo->notes, &(sulfur_ui_text_field_config){
        .multiline = true, .min_lines = 3, .wrap = SULFUR_UI_TEXT_WRAP_NONE,
    }));
    keep(demo, sulfur_ui_control_set_alignment(sulfur_ui_text_field_control(demo->notes),
        SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_START));
    keep(demo, sulfur_ui_text_field_set_text(demo->notes, notes_text));
    keep(demo, sulfur_ui_text_field_set_selection(demo->notes, 0, 0));
    put(demo, notes, sulfur_ui_text_field_control(demo->notes), fill, fill);
    sulfur_ui_splitter *resize = NULL;
    keep(demo, sulfur_ui_splitter_create(demo->ui, notes, below, &(sulfur_ui_splitter_config){
        .thickness = 6, .hit_size = 10, .keyboard_step = 18, .resettable = true}, &resize));
    keep(demo, sulfur_ui_control_set_accessibility(sulfur_ui_splitter_control(resize), "Resize notes", NULL));
    demo->input_readout = caption(demo, below, "Choose a menu action, a city or a color", 13);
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

static void collection_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[2];
    button(demo, page, "Collections", true);
    sulfur_pane *toolbar = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, page, toolbar, fill, (sulfur_layout_size){0});
    demo->filter = button(demo, toolbar, "Filter even IDs", false);
    demo->move = button(demo, toolbar, "Move record 8 first", false);
    sulfur_ui_collection *horizontal = NULL;
    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_config){
        .horizontal = true, .separators = true, .item_extent = 128,
    }, &horizontal));
    keep(demo, sulfur_ui_collection_set_model(horizontal, 10, list_item, demo));
    put(demo, page, sulfur_ui_collection_control(horizontal), fill, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 55});
    sulfur_pane *split = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    sulfur_pane *left = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *right = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    put_pane(demo, page, split, fill, fill);
    put_pane(demo, split, left, fill, fill);
    put_pane(demo, split, right, fill, fill);
    sulfur_ui_splitter *divider = NULL;
    keep(demo, sulfur_ui_splitter_create(demo->ui, left, right, NULL, &divider));
    button(demo, left, "100,000 virtualized rows", true);
    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_config){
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
    button(demo, right, "Tree · expand to load children", true);
    keep(demo, sulfur_ui_collection_create(demo->ui, &(sulfur_ui_collection_config){
        .tree = true, .connectors = true, .drag_reorder = true, .branch_icon = demo->icon,
    }, &demo->tree));
    const sulfur_ui_collection_item tree[] = {
        {.id = 1, .text = "Workspace", .flags = SULFUR_UI_ITEM_BRANCH},
        {.id = 2, .parent_id = 1, .text = "Documents", .flags = SULFUR_UI_ITEM_BRANCH},
        {.id = 3, .parent_id = 2, .text = "README", .icon = demo->icon},
        {.id = 4, .parent_id = 1, .text = "Remote assets", .flags = SULFUR_UI_ITEM_LAZY},
    };
    for (size_t i = 0; i < sizeof tree / sizeof tree[0]; ++i) {
        keep(demo, sulfur_ui_collection_insert(demo->tree, &tree[i]));
    }
    keep(demo, sulfur_ui_collection_expand(demo->tree, 1, true));
    keep(demo, sulfur_ui_collection_expand(demo->tree, 2, true));
    put(demo, right, sulfur_ui_collection_control(demo->tree), fill, fill);
}

static sulfur_ui_progress *progress(gallery *demo, sulfur_pane *pane, sulfur_ui_progress_config config,
    const char *text, sulfur_layout_size width_size, sulfur_layout_size height_size)
{
    sulfur_ui_progress *bar = NULL;
    keep(demo, sulfur_ui_progress_create(demo->ui, &bar));
    keep(demo, sulfur_ui_progress_configure(bar, &config));
    if (text != NULL) keep(demo, sulfur_ui_control_set_text(sulfur_ui_progress_control(bar), text));
    put(demo, pane, sulfur_ui_progress_control(bar), width_size, height_size);
    return bar;
}

static void progress_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[3];
    button(demo, page, "Progress and activity", true);
    demo->advance = button(demo, page, "Advance progress", false);
    demo->progress = progress(demo, page, (sulfur_ui_progress_config){
        .maximum = 100, .value = 38, .label = SULFUR_UI_PROGRESS_PERCENT, .thickness = 26,
        .transition_ns = UINT64_C(240000000),
    }, NULL, fill, (sulfur_layout_size){0});
    keep(demo, sulfur_ui_control_set_skin_memory(sulfur_ui_progress_control(demo->progress),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_TRACK_CONTENT, .sizing = SULFUR_UI_SKIN_STRETCH},
        track_svg, sizeof track_svg - 1U));
    (void)progress(demo, page, (sulfur_ui_progress_config){.maximum = 100,
        .mode = SULFUR_UI_PROGRESS_INDETERMINATE, .running = true}, "Working", fill, (sulfur_layout_size){0});
    (void)progress(demo, page, (sulfur_ui_progress_config){.maximum = 100,
        .mode = SULFUR_UI_PROGRESS_SPINNER, .running = true, .thickness = 32}, "Synchronizing", fill, (sulfur_layout_size){0});
    sulfur_pane *row = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, page, row, fill, fill);
    for (size_t i = 0; i < 3; ++i) {
        sulfur_ui_progress_state states[] = {SULFUR_UI_PROGRESS_PAUSED, SULFUR_UI_PROGRESS_COMPLETED, SULFUR_UI_PROGRESS_ERROR};
        (void)progress(demo, row, (sulfur_ui_progress_config){.maximum = 100,
            .value = i == 1 ? 100 : 45, .vertical = true, .state = states[i],
            .thickness = 32, .label = SULFUR_UI_PROGRESS_NUMBER},
            NULL, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 108}, fill);
    }
}

static sulfur_ui_modal *variant(gallery *demo, sulfur_ui_modal_variant_config config)
{
    sulfur_ui_modal *modal = NULL;
    keep(demo, sulfur_ui_modal_create(demo->ui, &modal));
    keep(demo, sulfur_ui_modal_configure(modal, &config));
    return modal;
}

static void modal_controls(gallery *demo)
{
    sulfur_pane *page = demo->pages[4];
    button(demo, page, "Modal variations", true);
    sulfur_pane *toolbar = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, page, toolbar, fill, (sulfur_layout_size){0});
    sulfur_ui_control *tip = button(demo, toolbar, "Hover or focus", false);
    demo->dialog_button = button(demo, toolbar, "Dialog", false);
    demo->card_button = button(demo, toolbar, "Floating card", false);
    sulfur_ui_control *pop = button(demo, toolbar, "Popover", false);
    sulfur_ui_control *hover = button(demo, toolbar, "Hover card", false);
    demo->toast_button = button(demo, toolbar, "Notifications", false);

    demo->tooltip = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_TOOLTIP,
        .text = "Tooltips are passive", .icon = demo->icon, .open_delay_ns = UINT64_C(300000000)});
    keep(demo, sulfur_ui_modal_set_anchor(demo->tooltip, tip, SULFUR_UI_MODAL_ABOVE,
        SULFUR_UI_MODAL_ALIGN_CENTER, 6, 0, 0));
    demo->dialog = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_DIALOG,
        .tone = SULFUR_UI_MODAL_CONFIRMATION, .title = "Apply changes?", .text = "This dialog uses the shared Event Loop.",
        .blocking = true, .dim_background = true, .draggable = true, .resizable = true});
    keep(demo, sulfur_ui_modal_set_size_limits(demo->dialog, 300, 175, 600, 410));
    keep(demo, sulfur_ui_modal_set_fixed_size(demo->dialog, 390, 210));
    keep(demo, sulfur_ui_modal_add_action(demo->dialog, 1, "Apply", true, false, true, NULL));
    keep(demo, sulfur_ui_modal_add_action(demo->dialog, 2, "Cancel", false, true, true, NULL));
    sulfur_pane *dialog_body = NULL;
    keep(demo, sulfur_ui_modal_get_regions(demo->dialog, NULL, &dialog_body, NULL));
    sulfur_ui_control *detail = button(demo, dialog_body, "Details popover", false);
    demo->nested = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_POPOVER,
        .text = "This popover belongs to the dialog.", .activation = SULFUR_UI_MODAL_ON_CLICK,
        .outside_press = true, .anchor_indicator = true});
    keep(demo, sulfur_ui_modal_set_parent(demo->nested, demo->dialog));
    keep(demo, sulfur_ui_modal_set_anchor(demo->nested, detail, SULFUR_UI_MODAL_RIGHT,
        SULFUR_UI_MODAL_ALIGN_START, 8, 0, 0));


    demo->floating_card = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_CARD,
        .title = "Floating card", .text = "The same header, body and footer layout.", .close_button = true,
        .outside_press = true});
    keep(demo, sulfur_ui_modal_set_size_limits(demo->floating_card, 285, 118, 400, 200));

    demo->popover = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_POPOVER,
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
    demo->hover_card = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_POPOVER,
        .title = "Rich preview", .text = "Move the pointer into this card.", .icon = demo->icon,
        .activation = SULFUR_UI_MODAL_ON_HOVER, .anchor_indicator = true,
        .open_delay_ns = UINT64_C(180000000), .close_delay_ns = UINT64_C(125000000)});
    keep(demo, sulfur_ui_modal_set_anchor(demo->hover_card, hover, SULFUR_UI_MODAL_BELOW,
        SULFUR_UI_MODAL_ALIGN_CENTER, 10, 0, 0));

    for (unsigned i = 0; i < 2; ++i) {
        demo->notifications[i] = variant(demo, (sulfur_ui_modal_variant_config){.variant = SULFUR_UI_MODAL_NOTIFICATION,
            .tone = i == 0 ? SULFUR_UI_MODAL_SUCCESS : SULFUR_UI_MODAL_WARNING,
            .text = i == 0 ? "Workspace saved" : "Review the pending changes",
            .icon = demo->icon, .timeout_ns = UINT64_C(5500000000), .close_button = true, .pause_on_hover = true,
            .stack_notifications = true, .animation_ns = UINT64_C(160000000)});
        keep(demo, sulfur_ui_modal_set_size_limits(demo->notifications[i], 245, 70, 365, 130));
    }
    demo->card = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *header = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    sulfur_pane *content = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
    sulfur_pane *footer = make_pane(demo, SULFUR_PANE_LAYOUT_ROW);
    put_pane(demo, page, demo->card, (sulfur_layout_size){SULFUR_LAYOUT_SIZE_PERCENT, 80},
        (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 220});
    keep(demo, sulfur_ui_card_configure(demo->card, header, content, footer, &(sulfur_ui_modal_appearance){
        .background = {0.09f, 0.17f, 0.26f, 1}, .border = {0.26f, 0.52f, 0.76f, 1},
        .border_thickness = 1, .corner_radius = 10, .padding = {8, 8, 8, 8}, .shadow = true}));
    button(demo, header, "Embedded card", true);
    button(demo, content, "The card is part of the ordinary pane layout.", false);
    button(demo, footer, "Footer action", false);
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
    } else if (id == sulfur_ui_control_id(demo->filter)) {
        demo->filtered = !demo->filtered;
        keep(demo, sulfur_ui_collection_set_view(demo->list, filter_items, NULL, demo));
    } else if (id == sulfur_ui_control_id(demo->move)) {
        keep(demo, sulfur_ui_collection_move(demo->list, 8, 0, 1));
    } else if (id == sulfur_ui_control_id(demo->advance)) {
        sulfur_ui_progress_config config;
        keep(demo, sulfur_ui_progress_get_config(demo->progress, &config));
        keep(demo, sulfur_ui_progress_set_value(demo->progress, config.value >= 100 ? 0 : fmin(100, config.value + 17)));
    } else if (id == sulfur_ui_control_id(demo->dialog_button)) {
        keep(demo, sulfur_ui_modal_open(demo->dialog));
    } else if (id == sulfur_ui_control_id(demo->card_button)) {
        keep(demo, sulfur_ui_modal_open(demo->floating_card));
    } else if (id == sulfur_ui_control_id(demo->toast_button)) {
        keep(demo, sulfur_ui_modal_open(demo->notifications[0]));
        keep(demo, sulfur_ui_modal_open(demo->notifications[1]));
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
    apply_slider_options(user);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow slider_changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED || event->kind == SULFUR_UI_SLIDER_VALUE_COMMITTED) {
        update_readouts(user);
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

static sulfur_event_flow load_children(const void *payload, void *user)
{
    const sulfur_ui_collection_event *event = payload;
    gallery *demo = user;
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
    keep(demo, sulfur_ui_set_theme(demo->ui, SULFUR_UI_THEME_DARK));
    keep(demo, sulfur_ui_tabs_create(demo->ui, demo->root, &(sulfur_ui_tabs_config){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 42, .tab_length = 165, .drag_reorder = true,
    }, &demo->tabs));
    const char *names[] = {"Controls", "Inputs and menus", "Collections", "Progress", "Modals"};
    for (size_t i = 0; i < page_count; ++i) {
        demo->pages[i] = make_pane(demo, SULFUR_PANE_LAYOUT_COLUMN);
        keep(demo, sulfur_ui_tabs_insert(demo->tabs, demo->pages[i], i,
            &(sulfur_ui_tab_config){.label = names[i], .icon = demo->icon}));
    }
    basic_controls(demo);
    edit_controls(demo);
    collection_controls(demo);
    progress_controls(demo);
    modal_controls(demo);
    keep(demo, sulfur_ui_tabs_select(demo->tabs, sulfur_pane_id(demo->pages[SULFUR_UI_START_PAGE])));
}

static sulfur_status frame(gallery *demo, sulfur_graphics_target *target, sulfur_window_info info,
    bool *presented)
{
    *presented = false;
    sulfur_status status = demo->window == NULL ? sulfur_graphics_begin(target, width, height, 1)
        : sulfur_window_frame_begin(demo->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_color background = demo->dark ? (sulfur_graphics_color){0.09f, 0.13f, 0.19f, 1}
        : (sulfur_graphics_color){0.88f, 0.91f, 0.95f, 1};
    keep(demo, sulfur_graphics_clear(target, background));
    keep(demo, sulfur_pane_draw_background(demo->card, target));
    keep(demo, sulfur_ui_render(demo->ui, target, info.display_scale));
    if (demo->window == NULL) {
        keep(demo, sulfur_graphics_end(target));
        *presented = demo->status == SULFUR_STATUS_SUCCESS;
    } else {
        keep(demo, sulfur_window_frame_present(demo->window, presented));
    }
    return demo->status;
}

static void headless(gallery *demo, sulfur_graphics_target *target, sulfur_window_info info)
{
    bool presented;
    keep(demo, sulfur_pane_arrange(demo->root, (sulfur_layout_rect){0, 0, width, height}));
    keep(demo, sulfur_ui_set_animations_enabled(demo->ui, false));
    for (size_t i = 0; i < page_count && demo->status == SULFUR_STATUS_SUCCESS; ++i) {
        keep(demo, sulfur_ui_tabs_select(demo->tabs, sulfur_pane_id(demo->pages[i])));
        if (i == 2) keep(demo, sulfur_ui_collection_scroll_to(demo->list, 99000));
        if (i == 4) {
            keep(demo, sulfur_ui_modal_open(demo->dialog));
            keep(demo, sulfur_ui_modal_open(demo->nested));
            keep(demo, frame(demo, target, info, &presented));
            keep(demo, sulfur_ui_modal_close(demo->dialog, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
            keep(demo, sulfur_ui_modal_open(demo->floating_card));
            keep(demo, sulfur_ui_modal_open(demo->notifications[0]));
            keep(demo, sulfur_ui_modal_open(demo->notifications[1]));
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
    sulfur_window_info info = {.logical_width = width, .logical_height = height, .display_scale = 1};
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
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur UI Showcase";
        config.width = width;
        config.height = height;
        config.min_width = 620;
        config.min_height = 420;
        keep(&demo, sulfur_window_create(windows, &config, &demo.window));
        keep(&demo, sulfur_window_get_info(demo.window, &info));
        keep(&demo, sulfur_window_context_get_graphics(windows, &graphics));
    }
    keep(&demo, sulfur_ui_context_create(&(sulfur_ui_config){.events = events, .loop = loop, .graphics = graphics,
        .input = input, .context_id = 1, .window_id = info.id, .width = info.logical_width,
        .height = info.logical_height}, &demo.ui));
    if (demo.status == SULFUR_STATUS_SUCCESS) setup(&demo, graphics);
    sulfur_event_subscription subscription;
    keep(&demo, sulfur_event_on(events, &sulfur_ui_event_type, 0, gallery_input, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_collection_event_type, 0, load_children, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_window_event_type, 0, configured, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_dropdown_event_type, 0, input_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_selection_event_type, 0, theme_selected, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_checkbox_event_type, 0, slider_option_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_switch_event_type, 0, slider_option_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_slider_event_type, 0, slider_changed, &demo, &subscription));
    if (demo.status == SULFUR_STATUS_SUCCESS) apply_slider_options(&demo);
    if (offscreen && demo.status == SULFUR_STATUS_SUCCESS) headless(&demo, target, info);
    uint32_t frames = 0;
    bool retry_frame = false;
    while (!offscreen && demo.status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        keep(&demo, sulfur_window_get_info(demo.window, &info));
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
    printf("Sulfur UI showcase rendered %u %s frames\n", offscreen ? 6U : frames, offscreen ? "offscreen" : "window");
    return 0;
}
