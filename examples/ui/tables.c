#include <sulfur/ui.h>

#include <stdio.h>
#include <string.h>

int sulfur_ui_example_run_layout(int argc, char **argv, const char *title,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_event_context *, sulfur_pane *, void *), void *user);

typedef struct gallery {
    sulfur_ui_context *ui;
    sulfur_ui_table *sales;
    sulfur_ui_text_field *plan;
    sulfur_pane *detail, *header, *body, *actions;
    sulfur_svg *skin;
    uint64_t filter_id, save_id;
    bool filtered, descending;
    char model_text[40];
    sulfur_status status;
} gallery;

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) demo->status = status;
}

static const sulfur_layout_item fill = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1.0},
    .height = {SULFUR_LAYOUT_SIZE_FILL, 1.0}};
static const sulfur_ui_table_track_definition standard_row = {
    .size = {SULFUR_LAYOUT_SIZE_FIXED, 33.0}, .minimum = 24.0, .maximum = 160.0,
    .flags = SULFUR_UI_TABLE_TRACK_RESIZABLE | SULFUR_UI_TABLE_TRACK_REORDERABLE,
};

static void track(gallery *demo, sulfur_ui_table *table, sulfur_ui_table_axis axis,
    uint64_t id, uint64_t parent, sulfur_ui_table_track_definition definition)
{
    keep(demo, sulfur_ui_table_insert_track(table, axis,
        &(sulfur_ui_table_track){.id = id, .parent_id = parent, .definition = definition}, 0U));
}

static bool sales_filter(const sulfur_ui_table_track *row, void *user)
{
    (void)user;
    return row->id != 4U;
}

static int sales_sort(const sulfur_ui_table_track *left, const sulfur_ui_table_track *right, uint64_t column, void *user)
{
    (void)user;
    if (column == 1U) {
        const char *a = left->definition.header.text, *b = right->definition.header.text;
        return a != NULL && b != NULL ? strcmp(a, b) : 0;
    }
    return (left->id > right->id) - (left->id < right->id);
}

static sulfur_event_flow table_event(const void *payload, void *user)
{
    const sulfur_ui_table_event *event = payload;
    gallery *demo = user;
    if (event->kind == SULFUR_UI_TABLE_HEADER_ACTIVATED && event->column_id != 0U &&
        event->control_id == sulfur_ui_control_id(sulfur_ui_table_control(demo->sales))) {
        demo->descending = !demo->descending;
        keep(demo, sulfur_ui_table_set_sort(demo->sales, SULFUR_UI_TABLE_ROWS,
            &(sulfur_ui_table_sort_key){.column_id = event->column_id, .descending = demo->descending}, 1U, sales_sort, NULL));
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow filter_event(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *demo = user;
    if (event->kind == SULFUR_UI_ACTIVATED && event->control_id == demo->filter_id) {
        demo->filtered = !demo->filtered;
        keep(demo, sulfur_ui_table_set_filter(demo->sales, SULFUR_UI_TABLE_ROWS, demo->filtered ? sales_filter : NULL, NULL));
    }
    if (event->kind == SULFUR_UI_ACTIVATED && event->control_id == demo->save_id) {
        sulfur_status status = sulfur_ui_table_edit(demo->sales, 4U, 7U, SULFUR_UI_TABLE_EDIT_STARTED);
        if (status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_INVALID_ARGUMENT) {
            status = sulfur_ui_table_edit(demo->sales, 4U, 7U, SULFUR_UI_TABLE_EDIT_COMMITTED);
        }
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            (void)sulfur_ui_focus_control(demo->ui, sulfur_ui_text_field_control(demo->plan), true);
        } else {
            keep(demo, status);
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status validate_plan(uint64_t row, uint64_t column, sulfur_ui_table_event_kind action, void *user)
{
    gallery *demo = user;
    if (row != 4U || column != 7U || action != SULFUR_UI_TABLE_EDIT_COMMITTED) return SULFUR_STATUS_SUCCESS;
    const char *text = sulfur_ui_text_field_text(demo->plan);
    return text == NULL || *text == '\0' ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static sulfur_status row_model(size_t index, sulfur_ui_table_track *row, void *user)
{
    (void)user;
    *row = (sulfur_ui_table_track){.id = index + 1U, .definition = {
        .size = {SULFUR_LAYOUT_SIZE_FIXED, 23.0 + (double)(index % 5U) * 3.0},
        .frozen = index == 0U ? SULFUR_UI_TABLE_FROZEN_LEADING : SULFUR_UI_TABLE_SCROLLING,
    }};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status cell_model(uint64_t row, uint64_t column, sulfur_ui_table_content *content,
    sulfur_ui_table_style *style, void *user)
{
    (void)style;
    gallery *demo = user;
    if (row == 1U) {
        content->text = column == 1U ? "Pinned starting row" : "120,000 records";
    } else {
        snprintf(demo->model_text, sizeof(demo->model_text), "Record %06llu · %llu",
            (unsigned long long)row, (unsigned long long)(row * column));
        content->text = demo->model_text;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void detail_table(gallery *demo)
{
    sulfur_ui_table *nested = NULL;
    keep(demo, sulfur_pane_create_detached(&demo->detail));
    keep(demo, sulfur_pane_create_detached(&demo->header));
    keep(demo, sulfur_pane_create_detached(&demo->body));
    keep(demo, sulfur_pane_set_layout(demo->detail, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
    }));
    keep(demo, sulfur_pane_insert_pane(demo->detail, demo->header, 0U, &(sulfur_layout_item){0}));
    keep(demo, sulfur_pane_insert_pane(demo->detail, demo->body, 1U, &fill));
    sulfur_ui_collapsible *area = NULL;
    keep(demo, sulfur_ui_collapsible_create(demo->ui, demo->detail, demo->header, demo->body,
        &(sulfur_ui_collapsible_configuration){.label = "Shipment detail", .expanded = true}, &area));
    keep(demo, sulfur_ui_table_create(demo->ui, &(sulfur_ui_table_configuration){.separators = true}, &nested));
    for (uint64_t i = 1U; i <= 2U; ++i) {
        track(demo, nested, SULFUR_UI_TABLE_COLUMNS, i, 0U,
            (sulfur_ui_table_track_definition){.size = {SULFUR_LAYOUT_SIZE_FILL, 1.0}});
    }
    track(demo, nested, SULFUR_UI_TABLE_ROWS, 1U, 0U, standard_row);
    keep(demo, sulfur_ui_table_set_text(nested, 1U, 1U, "Warehouse 07"));
    keep(demo, sulfur_ui_table_set_text(nested, 1U, 2U, "Dispatched"));
    keep(demo, sulfur_pane_insert_control(demo->body, sulfur_ui_table_control(nested), 0U, &fill));
    keep(demo, sulfur_ui_table_set_cell(demo->sales, &(sulfur_ui_table_cell){
        .row_id = 6U, .column_id = 1U, .full_width = true, .content.pane = demo->detail,
    }));
}

static sulfur_status setup(sulfur_ui_context *ui, sulfur_event_context *events, sulfur_pane *root, void *user)
{
    gallery *demo = user;
    demo->ui = ui;
    sulfur_ui_button *filter = NULL;
    keep(demo, sulfur_ui_button_create(ui, &filter));
    sulfur_ui_control *button = sulfur_ui_button_control(filter);
    demo->filter_id = sulfur_ui_control_id(button);
    keep(demo, sulfur_ui_control_set_text(button, "Toggle South filter"));
    sulfur_ui_button *save = NULL;
    keep(demo, sulfur_ui_button_create(ui, &save));
    sulfur_ui_control *save_button = sulfur_ui_button_control(save);
    demo->save_id = sulfur_ui_control_id(save_button);
    keep(demo, sulfur_ui_control_set_text(save_button, "Commit South plan"));
    sulfur_pane *actions = NULL;
    keep(demo, sulfur_pane_create_detached(&actions));
    demo->actions = actions;
    keep(demo, sulfur_pane_set_layout(actions, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW, .gap = 8.0}));
    keep(demo, sulfur_pane_insert_control(actions, button, 0U, &(sulfur_layout_item){0}));
    keep(demo, sulfur_pane_insert_control(actions, save_button, 1U, &(sulfur_layout_item){0}));
    keep(demo, sulfur_pane_insert_pane(root, actions, 0U, &(sulfur_layout_item){0}));
    const sulfur_ui_table_style padding = {.fields = SULFUR_UI_TABLE_CELL_LAYOUT,
        .layout = {.padding = {8.0, 3.0, 8.0, 3.0}, .vertical = SULFUR_LAYOUT_MIDDLE}};
    keep(demo, sulfur_ui_table_create(ui, &(sulfur_ui_table_configuration){
        .style = padding, .multiple = true, .alternating_rows = true, .separators = true,
        .row_header_width = 135.0, .column_header_height = 27.0,
        .edit = validate_plan, .edit_user = demo,
    }, &demo->sales));
    sulfur_ui_table_track_definition column = {.size = {SULFUR_LAYOUT_SIZE_FIXED, 126.0}, .minimum = 72.0,
        .flags = SULFUR_UI_TABLE_TRACK_RESIZABLE | SULFUR_UI_TABLE_TRACK_REORDERABLE,
        .frozen = SULFUR_UI_TABLE_FROZEN_LEADING, .header.text = "Product"};
    track(demo, demo->sales, SULFUR_UI_TABLE_COLUMNS, 1U, 0U, column);
    column.frozen = SULFUR_UI_TABLE_SCROLLING;
    column.flags |= SULFUR_UI_TABLE_TRACK_EXPANDED | SULFUR_UI_TABLE_TRACK_SUMMARY_ONLY;
    column.header.text = "Fiscal year";
    track(demo, demo->sales, SULFUR_UI_TABLE_COLUMNS, 2U, 0U, column);
    column.flags = SULFUR_UI_TABLE_TRACK_RESIZABLE | SULFUR_UI_TABLE_TRACK_REORDERABLE;
    const char *quarters[] = {"Q1", "Q2", "Q3", "Q4"};
    for (size_t i = 0U; i < 4U; ++i) {
        column.size = (sulfur_layout_size){i == 2U ? SULFUR_LAYOUT_SIZE_PERCENT : SULFUR_LAYOUT_SIZE_FIXED,
            i == 2U ? 12.0 : 105.0};
        column.header.text = quarters[i];
        track(demo, demo->sales, SULFUR_UI_TABLE_COLUMNS, (uint64_t)i + 3U, 2U, column);
    }
    column.size = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_CONTENT, 0.0};
    column.header.text = "Planned";
    column.frozen = SULFUR_UI_TABLE_FROZEN_TRAILING;
    track(demo, demo->sales, SULFUR_UI_TABLE_COLUMNS, 7U, 0U, column);
    column.header.text = "Internal notes";
    column.flags = SULFUR_UI_TABLE_TRACK_HIDDEN;
    track(demo, demo->sales, SULFUR_UI_TABLE_COLUMNS, 8U, 0U, column);
    static const char *row_labels[] = {"Current", "Regions", "North", "South", "Internal", "Shipment", "Totals"};
    sulfur_ui_table_track_definition row = standard_row;
    for (uint64_t id = 1U; id <= 7U; ++id) {
        row.header.text = row_labels[id - 1U];
        row.frozen = id == 1U ? SULFUR_UI_TABLE_FROZEN_LEADING :
            id == 7U ? SULFUR_UI_TABLE_FROZEN_TRAILING : SULFUR_UI_TABLE_SCROLLING;
        row.flags = standard_row.flags | (id == 5U ? SULFUR_UI_TABLE_TRACK_HIDDEN :
            id == 2U ? SULFUR_UI_TABLE_TRACK_EXPANDED : 0U);
        row.size.value = id == 6U ? 105.0 : 33.0;
        track(demo, demo->sales, SULFUR_UI_TABLE_ROWS, id, id == 3U || id == 4U ? 2U : 0U, row);
        if (id == 6U) continue;
        keep(demo, sulfur_ui_table_set_text(demo->sales, id, 1U, row.header.text));
        for (uint64_t c = 2U; c <= 6U; ++c) {
            char value[24];
            snprintf(value, sizeof(value), "%llu units", (unsigned long long)(id * (c == 2U ? 22U : c)));
            keep(demo, sulfur_ui_table_set_text(demo->sales, id, c, value));
        }
    }
    sulfur_ui_checkbox *planned = NULL;
    keep(demo, sulfur_ui_checkbox_create(ui, &planned));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_checkbox_control(planned), "Approved"));
    keep(demo, sulfur_ui_table_set_cell(demo->sales, &(sulfur_ui_table_cell){
        .row_id = 3U, .column_id = 7U, .content.control = sulfur_ui_checkbox_control(planned),
    }));
    keep(demo, sulfur_ui_text_field_create(ui, &demo->plan));
    keep(demo, sulfur_ui_control_set_text(sulfur_ui_text_field_control(demo->plan), "110 units"));
    keep(demo, sulfur_ui_table_set_cell(demo->sales, &(sulfur_ui_table_cell){
        .row_id = 4U, .column_id = 7U, .content.control = sulfur_ui_text_field_control(demo->plan),
    }));
    detail_table(demo);
    keep(demo, sulfur_pane_insert_control(root, sulfur_ui_table_control(demo->sales), 1U,
        &(sulfur_layout_item){.width = fill.width, .height = {SULFUR_LAYOUT_SIZE_FILL, 2.25}}));
    sulfur_ui_table *large = NULL;
    keep(demo, sulfur_ui_table_create(ui, &(sulfur_ui_table_configuration){
        .style = padding, .alternating_columns = true, .column_header_height = 29.0, .separators = true,
    }, &large));
    static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 28'>"
        "<rect width='100' height='28' rx='5' fill='#195470'/><path d='M0 27H100' stroke='#46a5b5'/></svg>";
    keep(demo, sulfur_svg_load_memory(svg, sizeof(svg) - 1U, &demo->skin));
    column = (sulfur_ui_table_track_definition){.size = {SULFUR_LAYOUT_SIZE_FILL, 1.0},
        .style = {.fields = SULFUR_UI_TABLE_CELL_SKIN, .skin = demo->skin}, .header.text = "Live inventory"};
    track(demo, large, SULFUR_UI_TABLE_COLUMNS, 1U, 0U, column);
    column.header.text = "Quantity";
    column.style = (sulfur_ui_table_style){0};
    track(demo, large, SULFUR_UI_TABLE_COLUMNS, 2U, 0U, column);
    keep(demo, sulfur_ui_table_set_track_model(large, SULFUR_UI_TABLE_ROWS, 120000U, row_model, NULL));
    keep(demo, sulfur_ui_table_set_cell_model(large, cell_model, NULL, demo));
    keep(demo, sulfur_pane_insert_control(root, sulfur_ui_table_control(large), 2U, &fill));
    sulfur_event_subscription subscription;
    keep(demo, sulfur_event_on(events, &sulfur_ui_table_event_type, 0, table_event, demo, &subscription));
    keep(demo, sulfur_event_on(events, &sulfur_ui_event_type, 0, filter_event, demo, &subscription));
    return demo->status;
}

int main(int argc, char **argv)
{
    gallery demo = {0};
    int status = sulfur_ui_example_run_layout(argc, argv, "Sulfur Tables", setup, &demo);
    sulfur_pane_destroy(demo.body);
    sulfur_pane_destroy(demo.header);
    sulfur_pane_destroy(demo.detail);
    sulfur_pane_destroy(demo.actions);
    sulfur_svg_destroy(demo.skin);
    return status;
}
