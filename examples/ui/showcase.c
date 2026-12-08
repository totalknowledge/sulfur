#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>

#ifndef SULFUR_UI_START_PAGE
#define SULFUR_UI_START_PAGE 0
#endif

enum { width = 880, height = 570, page_count = 5 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_pane *root, *pages[page_count], *panes[32], *card, *custom_row;
    size_t pane_count;
    sulfur_ui_tabs *tabs;
    sulfur_ui_collection *list, *tree;
    sulfur_ui_progress *progress;
    sulfur_ui_slider *slider;
    sulfur_ui_control *theme, *filter, *move, *advance, *dialog_button, *card_button, *toast_button;
    sulfur_ui_modal *tooltip, *dialog, *floating_card, *popover, *hover_card, *nested, *notifications[2];
    sulfur_svg *icon;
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

static void basic_controls(gallery *demo)
{
    sulfur_pane *pane = demo->pages[0];
    button(demo, pane, "Buttons, choices, and ranges", true);
    demo->theme = button(demo, pane, "Toggle light / dark theme", false);
    sulfur_ui_checkbox *box = NULL;
    keep(demo, sulfur_ui_checkbox_create(demo->ui, &box));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_checkbox_control(box), "Checkbox"));
    put(demo, pane, sulfur_ui_checkbox_control(box), (sulfur_layout_size){0}, (sulfur_layout_size){0});
    sulfur_ui_selection_group *group = NULL;
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &group));
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_ui_radio_button *radio = NULL;
        keep(demo, sulfur_ui_radio_button_create(demo->ui, &radio));
        sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
        keep(demo, sulfur_ui_control_set_text(control, i == 0 ? "Radio choice A" : "Radio choice B"));
        put(demo, pane, control, (sulfur_layout_size){0}, (sulfur_layout_size){0});
        keep(demo, sulfur_ui_radio_button_set_group(radio, group));
    }
    sulfur_ui_switch *toggle = NULL;
    keep(demo, sulfur_ui_switch_create(demo->ui, &toggle));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_switch_control(toggle), "Switch"));
    put(demo, pane, sulfur_ui_switch_control(toggle), (sulfur_layout_size){0}, (sulfur_layout_size){0});
    keep(demo, sulfur_ui_slider_create(demo->ui, &demo->slider));
    keep(demo, sulfur_ui_slider_set_value_display(demo->slider, true));
    put(demo, pane, sulfur_ui_slider_control(demo->slider), (sulfur_layout_size){SULFUR_LAYOUT_SIZE_PERCENT, 64},
        (sulfur_layout_size){0});
}

static void edit_controls(gallery *demo)
{
    sulfur_pane *pane = demo->pages[1];
    button(demo, pane, "Text editing and dropdowns", true);
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_ui_text_field *field = NULL;
        keep(demo, sulfur_ui_text_field_create(demo->ui, &field));
        keep(demo, sulfur_ui_text_field_configure(field, &(sulfur_ui_text_field_config){
            .multiline = i != 0, .min_lines = 3, .max_lines = 6, .placeholder = "Single line · Enter submits",
        }));
        if (i != 0) {
            keep(demo, sulfur_ui_control_set_alignment(sulfur_ui_text_field_control(field),
                SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_START));
            keep(demo, sulfur_ui_text_field_set_text(field, "Multiline notes\nRésumé from Zürich\nSelect with Shift+arrows or drag. Ctrl+Z undoes an edit."));
        }
        put(demo, pane, sulfur_ui_text_field_control(field), fill, (sulfur_layout_size){0});
    }
    const char *labels[] = {"Menu with submenu", "Select a city", "Typeahead · try “zu”"};
    for (unsigned i = 0; i < 3; ++i) {
        sulfur_ui_dropdown *dropdown = NULL;
        keep(demo, sulfur_ui_dropdown_create(demo->ui, (sulfur_ui_dropdown_kind)i, labels[i], &dropdown));
        sulfur_ui_dropdown_item items[] = {
            {.id = 1, .label = i == 0 ? "Export" : "Basel", .icon = demo->icon},
            {.id = 2, .label = i == 0 ? "SVG" : "Bern", .parent_id = i == 0 ? 1 : 0},
            {.id = 3, .label = i == 0 ? "PNG" : "Zürich", .parent_id = i == 0 ? 1 : 0},
        };
        keep(demo, sulfur_ui_dropdown_set_items(dropdown, items, sizeof items / sizeof items[0]));
        put(demo, pane, sulfur_ui_dropdown_control(dropdown), (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 245},
            (sulfur_layout_size){0});
    }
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
    if (id == sulfur_ui_control_id(demo->theme)) {
        demo->dark = !demo->dark;
        keep(demo, sulfur_ui_set_theme(demo->ui, demo->dark ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT));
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
    keep(demo, sulfur_ui_set_theme(demo->ui, SULFUR_UI_THEME_DARK));
    keep(demo, sulfur_ui_tabs_create(demo->ui, demo->root, &(sulfur_ui_tabs_config){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 42, .tab_length = 145, .drag_reorder = true,
    }, &demo->tabs));
    const char *names[] = {"Controls", "Editing", "Collections", "Progress", "Modals"};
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
