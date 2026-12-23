#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>

enum { width = 880, height = 540 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_ui_modal *modal;
    sulfur_pane *root, *header, *body, *sidebar, *canvas, *preview, *footer, *modal_body;
    sulfur_ui_button *settings, *reset, *close;
    sulfur_ui_checkbox *wrap;
    sulfur_ui_slider *gap;
    sulfur_pane_layout header_layout;
    sulfur_status status;
    bool redraw;
} gallery;

static const sulfur_graphics_color ink = {.9f, .94f, .99f, 1};
static const sulfur_graphics_color canvas_color = {.09f, .15f, .23f, 1};
static const sulfur_graphics_color edge = {.28f, .48f, .60f, 1};

static sulfur_layout_size fixed(double value)
{
    return (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, value};
}

static sulfur_layout_size fill(double weight)
{
    return (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, weight};
}

static sulfur_layout_size percent(double value)
{
    return (sulfur_layout_size){SULFUR_LAYOUT_SIZE_PERCENT, value};
}

static void remember(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) demo->status = status;
}

static void create_pane(gallery *demo, sulfur_pane **pane, sulfur_pane *parent,
    sulfur_pane_layout layout, sulfur_layout_item item, sulfur_graphics_color background,
    bool buffered)
{
    if (demo->status != SULFUR_STATUS_SUCCESS) return;
    sulfur_status status = parent == NULL && demo->window != NULL
        ? sulfur_window_get_default_pane(demo->window, pane)
        : demo->window != NULL
            ? sulfur_pane_create(demo->window, &(sulfur_pane_configuration){
                .visible = true, .buffered = buffered, .stacking_order = 1}, pane)
            : sulfur_pane_create_detached(pane);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_layout(*pane, &layout);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_appearance(*pane, &(sulfur_pane_appearance){
            .background = background, .border = edge, .radius = 8, .opacity = 1});
    }
    if (status == SULFUR_STATUS_SUCCESS && parent != NULL) {
        status = sulfur_pane_insert_pane(parent, *pane, sulfur_pane_child_count(parent), &item);
    }
    remember(demo, status);
}

static void add_button(gallery *demo, sulfur_pane *parent, const char *label, sulfur_layout_item item,
    sulfur_ui_button **out)
{
    if (demo->status != SULFUR_STATUS_SUCCESS) return;
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_ui_button_create(demo->ui, &button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(button, label);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(parent, sulfur_ui_button_control(button),
            sulfur_pane_child_count(parent), &item);
    }
    if (out != NULL) *out = button;
    remember(demo, status);
}

static void setup(gallery *demo)
{
    const sulfur_graphics_color panel = {.11f, .19f, .28f, 1};
    const sulfur_graphics_color empty = {0};
    create_pane(demo, &demo->root, NULL, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
        .padding = {12, 10, 12, 10}, .gap = 10}, (sulfur_layout_item){0},
        (sulfur_graphics_color){.045f, .08f, .13f, 1}, false);
    demo->header_layout = (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .horizontal = SULFUR_LAYOUT_LEFT,
        .vertical = SULFUR_LAYOUT_MIDDLE, .padding = {10, 7, 16, 7},
        .border.bottom = 2, .gap = 10, .line_gap = 5, .wrap = true,
    };
    create_pane(demo, &demo->header, demo->root, demo->header_layout,
        (sulfur_layout_item){.height = fixed(90)}, panel, false);
    create_pane(demo, &demo->body, demo->root, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_STRETCH_Y, .gap = 12},
        (sulfur_layout_item){.height = fill(1)}, empty, false);
    create_pane(demo, &demo->sidebar, demo->body, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
        .overflow = SULFUR_LAYOUT_SCROLL, .min_width = 130, .max_width = 235,
        .border.right = 2, .padding = {8, 12, 15, 6}, .gap = 8},
        (sulfur_layout_item){.width = percent(28)}, panel, false);
    create_pane(demo, &demo->canvas, demo->body, (sulfur_pane_layout){
        .min_width = 85, .border = {3, 2, 1, 4}, .margin = {5, 0, 3, 0},
        .padding = {13, 17, 13, 17}},
        (sulfur_layout_item){.width = fill(2)}, canvas_color, true);
    create_pane(demo, &demo->preview, demo->body, (sulfur_pane_layout){
        .border = {1, 1, 1, 1}, .padding = {6, 10, 6, 10}},
        (sulfur_layout_item){.width = fill(1), .height = percent(75),
            .align_vertical = true, .vertical = SULFUR_LAYOUT_BOTTOM},
        panel, false);
    create_pane(demo, &demo->footer, demo->root, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .horizontal = SULFUR_LAYOUT_RIGHT,
        .vertical = SULFUR_LAYOUT_MIDDLE, .border.top = 2, .padding = {12, 5, 12, 5}},
        (sulfur_layout_item){.height = fixed(52)}, panel, false);
    add_button(demo, demo->header, "Layout settings", (sulfur_layout_item){.width = fixed(156), .shrink = 1}, &demo->settings);
    add_button(demo, demo->header, "Reset scroll", (sulfur_layout_item){0}, &demo->reset);
    add_button(demo, demo->footer, "Close", (sulfur_layout_item){0}, &demo->close);
    add_button(demo, demo->preview, "Pinned", (sulfur_layout_item){
        .absolute = true, .x = 1, .y = 1, .width = percent(97)}, NULL);
    for (unsigned i = 1; i <= 16; ++i) {
        char label[32];
        (void)snprintf(label, sizeof label, "Section %02u", i);
        add_button(demo, demo->sidebar, label, (sulfur_layout_item){.height = fixed(36)}, NULL);
    }
    if (demo->status != SULFUR_STATUS_SUCCESS) return;
    remember(demo, sulfur_ui_checkbox_create(demo->ui, &demo->wrap));
    remember(demo, sulfur_ui_checkbox_set_text(demo->wrap, "Wrap toolbar"));
    remember(demo, sulfur_ui_checkbox_set_value(demo->wrap, SULFUR_UI_CHECKBOX_CHECKED, false));
    remember(demo, sulfur_pane_insert_control(demo->header, sulfur_ui_checkbox_control(demo->wrap), 2,
        &(sulfur_layout_item){.height = fixed(32), .align_vertical = true, .vertical = SULFUR_LAYOUT_BOTTOM}));
    remember(demo, sulfur_ui_slider_create(demo->ui, &demo->gap));
    remember(demo, sulfur_ui_slider_set_range(demo->gap, 4, 30));
    remember(demo, sulfur_ui_slider_set_value(demo->gap, 10, false));
    remember(demo, sulfur_ui_slider_set_value_display(demo->gap, true));
    remember(demo, sulfur_pane_insert_control(demo->header, sulfur_ui_slider_control(demo->gap), 3,
        &(sulfur_layout_item){.width = fixed(172)}));
    remember(demo, sulfur_ui_modal_create(demo->ui, &demo->modal));
    remember(demo, sulfur_ui_modal_get_pane(demo->modal, &demo->modal_body));
    remember(demo, sulfur_pane_set_layout(demo->modal_body, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_CENTER,
        .padding = {27, 22, 27, 22}, .gap = 10}));
    add_button(demo, demo->modal_body, "Close settings", (sulfur_layout_item){.width = fixed(230)}, NULL);
    add_button(demo, demo->modal_body, "Modal content", (sulfur_layout_item){.width = fixed(200)}, NULL);
    remember(demo, sulfur_ui_modal_set_content_size(demo->modal, true));
    remember(demo, sulfur_ui_modal_set_centered(demo->modal));
    remember(demo, sulfur_ui_modal_set_blocking(demo->modal, true));
}

static sulfur_event_flow activated(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_event *event = payload;
    if (event->kind != SULFUR_UI_ACTIVATED) return SULFUR_EVENT_CONTINUE;
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->settings))) {
        remember(demo, sulfur_ui_modal_toggle(demo->modal));
    } else if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->reset))) {
        remember(demo, sulfur_pane_set_scroll(demo->sidebar, 0, 0));
        demo->redraw = true;
    } else if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->close)) && demo->window != NULL) {
        remember(demo, sulfur_window_request_close(demo->window));
    } else if (sulfur_ui_modal_is_open(demo->modal)) {
        remember(demo, sulfur_ui_modal_close(demo->modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC));
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow wrap_changed(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_checkbox_event *event = payload;
    demo->header_layout.wrap = event->value == SULFUR_UI_CHECKBOX_CHECKED;
    remember(demo, sulfur_pane_set_layout(demo->header, &demo->header_layout));
    demo->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow gap_changed(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_slider_event *event = payload;
    if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED) {
        demo->header_layout.gap = event->value;
        remember(demo, sulfur_pane_set_layout(demo->header, &demo->header_layout));
        demo->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow resized(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_window_event *event = payload;
    if (event->kind == SULFUR_WINDOW_CONFIGURED) demo->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status diagram(sulfur_graphics_target *target, sulfur_layout_rect bounds)
{
    if (bounds.width < 45 || bounds.height < 50) return SULFUR_STATUS_SUCCESS;
    float x = (float)bounds.x, y = (float)bounds.y;
    float w = (float)bounds.width;
    sulfur_status status = sulfur_graphics_draw_text(target, "Box model", x, y + 22, 21, w, ink);
    const sulfur_graphics_color regions[] = {{.85f, .49f, .27f, 1}, {.74f, .62f, .34f, 1},
        {.34f, .61f, .47f, 1}, {.19f, .36f, .55f, 1}};
    const char *labels[] = {"Margin", "Border", "Padding", "Content"};
    for (size_t i = 0; i < 4 && status == SULFUR_STATUS_SUCCESS; ++i) {
        float inset = 7 * (float)i;
        float height = (float)bounds.height - 50 - 22 * (float)i;
        if (height <= 0 || w <= 2 * inset) break;
        status = sulfur_graphics_fill_rect(target, x + inset, y + 37 + 22 * (float)i,
            w - 2 * inset, height, regions[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, labels[i], x + inset + 5, y + 53 + 22 * (float)i,
                13, w - 2 * inset - 5, (sulfur_graphics_color){.06f, .08f, .1f, 1});
        }
    }
    return status;
}

static sulfur_status render(gallery *demo, sulfur_graphics_target *target, const sulfur_window_information *info)
{
    sulfur_status status = sulfur_graphics_set_orthographic(target, 0, (float)info->logical_width,
        0, (float)info->logical_height);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_draw_background(demo->root, target);
    sulfur_pane *panes[] = {demo->header, demo->sidebar, demo->canvas, demo->preview, demo->footer};
    for (size_t i = 0; i < sizeof panes / sizeof panes[0] && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (demo->window != NULL && panes[i] == demo->canvas) continue;
        status = sulfur_pane_draw_background(panes[i], target);
    }
    sulfur_layout_rect content;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_layout_bounds(demo->canvas, NULL, &content);
    if (status == SULFUR_STATUS_SUCCESS && demo->window == NULL) status = diagram(target, content);
    if (status == SULFUR_STATUS_SUCCESS && demo->window != NULL && content.width > 0 && content.height > 0) {
        sulfur_window_information config = *info;
        sulfur_pane_information pane;
        status = sulfur_pane_get_information(demo->canvas, &pane);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_frame_begin(demo->canvas, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            config.logical_width = pane.bounds.width;
            config.logical_height = pane.bounds.height;
            status = sulfur_graphics_set_orthographic(target, 0, (float)config.logical_width,
                0, (float)config.logical_height);
            content.x -= pane.bounds.x;
            content.y -= pane.bounds.y;
            if (status == SULFUR_STATUS_SUCCESS) status = diagram(target, content);
            sulfur_status end = sulfur_pane_frame_end(demo->canvas);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
    }
    return status;
}

static sulfur_status overlay(gallery *demo, sulfur_graphics_target *target, const sulfur_window_information *info)
{
    sulfur_status status = sulfur_graphics_set_orthographic(target, 0, (float)info->logical_width,
        0, (float)info->logical_height);
    sulfur_layout_rect footer;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_layout_bounds(demo->footer, NULL, &footer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Resize the window. Scroll the sidebar. Tab to move focus.",
            (float)footer.x, (float)footer.y + 24, 14, (float)footer.width - 80, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(demo->ui, target, info->display_scale);
    return status;
}

static sulfur_status frame(gallery *demo, sulfur_graphics_target *offscreen, sulfur_window_information info)
{
    sulfur_graphics_target *target = offscreen;
    sulfur_status status = demo->window != NULL ? sulfur_window_frame_begin(demo->window, &target)
        : sulfur_graphics_begin(target, info.logical_width, info.logical_height, 1);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = render(demo, target, &info);
    if (status == SULFUR_STATUS_SUCCESS) status = overlay(demo, target, &info);
    sulfur_status end = demo->window != NULL ? sulfur_window_frame_end(demo->window) : sulfur_graphics_end(target);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0;
    if (!headless && !sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: layout [--headless | --frames N]\n", stderr);
        return 2;
    }
    gallery demo = {.redraw = true};
    sulfur_window_context *windows = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1};
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, width, height, &offscreen);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_create(&windows);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_event_loop(windows, loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_input(windows, input);
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur Pane Layout";
        config.width = width;
        config.height = height;
        config.min_width = 500;
        config.min_height = 360;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_create(windows, &config, &demo.window);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(demo.window, &info);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_context_get_graphics(windows, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&(sulfur_ui_configuration){
        .graphics = graphics, .events = events, .loop = loop, .input = input, .context_id = 1,
        .window_id = info.id, .width = info.logical_width, .height = info.logical_height}, &demo.ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_theme(demo.ui, SULFUR_UI_THEME_DARK);
    demo.status = status;
    setup(&demo);
    status = demo.status;
    sulfur_event_subscription subscription;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_ui_event_type, 0, activated, &demo, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_ui_checkbox_event_type, 0, wrap_changed, &demo, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_ui_slider_event_type, 0, gap_changed, &demo, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events, &sulfur_window_event_type, 0, resized, &demo, &subscription);
    if (headless && status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(demo.root, (sulfur_layout_rect){0, 0, width, height});
        if (status == SULFUR_STATUS_SUCCESS) status = frame(&demo, offscreen, info);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_scroll(demo.sidebar, 0, 68);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_open(demo.modal);
        if (status == SULFUR_STATUS_SUCCESS) status = frame(&demo, offscreen, info);
        uint8_t *pixels = malloc((size_t)width * height * 4);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
                : sulfur_graphics_target_read_rgba8(offscreen, pixels, (size_t)width * height * 4);
        }
        if (status == SULFUR_STATUS_SUCCESS && memcmp(pixels, pixels + ((height / 2) * width + width / 2) * 4, 3) == 0) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        free(pixels);
    }
    uint32_t rendered = 0;
    while (!headless && status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        status = sulfur_window_get_information(demo.window, &info);
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (frames != 0 || demo.redraw || sulfur_ui_is_dirty(demo.ui))) {
            if (demo.redraw) status = sulfur_ui_set_region(demo.ui, info.id, 0, 0, info.logical_width, info.logical_height);
            if (status == SULFUR_STATUS_SUCCESS) status = frame(&demo, NULL, info);
            demo.redraw = false;
            if (status == SULFUR_STATUS_SUCCESS && ++rendered == frames) break;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = frames != 0 && !info.minimized
            ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0, NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0, NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = demo.status;
    }
    sulfur_ui_context_destroy(demo.ui);
    if (headless) {
        sulfur_pane *panes[] = {demo.root, demo.header, demo.body, demo.sidebar, demo.canvas, demo.preview, demo.footer};
        for (size_t i = 0; i < sizeof panes / sizeof panes[0]; ++i) sulfur_pane_destroy(panes[i]);
        sulfur_graphics_target_destroy(offscreen);
        if (graphics != NULL) {
            sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
            if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
        }
    }
    sulfur_status cleanup = sulfur_window_context_destroy_checked(windows);
    if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Pane layout example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Pane layout rendered %u %s frames\n", headless ? 2U : rendered, headless ? "offscreen" : "window");
    return 0;
}
