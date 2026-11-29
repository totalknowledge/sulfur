#include <sulfur/ui.h>

#include <stdio.h>

int sulfur_ui_example_run(int argc, char **argv, const char *title, uint32_t width, uint32_t height,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_graphics_context *, sulfur_event_context *, void *),
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *), void *user);
sulfur_status sulfur_ui_example_image(sulfur_image **image);
sulfur_status sulfur_ui_example_asset(const char *file, char *path, size_t capacity);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);

typedef struct checkbox_gallery {
    sulfur_ui_checkbox *checks[11];
    sulfur_svg *game;
    sulfur_image *image;
    char result[100];
} checkbox_gallery;

static const char *const names[] = {
    "Select all", "Audio", "Video", "Notifications", "Three-state", "Trailing",
    "Above", "Below", "Indicator only", "Disabled", "Shields",
};

static sulfur_event_flow changed(const void *payload, void *user)
{
    const sulfur_ui_checkbox_event *event = payload;
    checkbox_gallery *demo = user;
    size_t index = 0U;
    for (; index < sizeof(names) / sizeof(names[0]); ++index) {
        if (event->control_id == sulfur_ui_control_id(sulfur_ui_checkbox_control(demo->checks[index]))) {
            break;
        }
    }
    if (index >= sizeof(names) / sizeof(names[0])) {
        return SULFUR_EVENT_CONTINUE;
    }
    static const char *const values[] = {"unchecked", "checked", "indeterminate"};
    (void)snprintf(demo->result, sizeof(demo->result), "%s: %s", names[index], values[event->value]);
    if (index == 0U && event->value != SULFUR_UI_CHECKBOX_INDETERMINATE) {
        for (size_t i = 1U; i <= 3U; ++i) {
            (void)sulfur_ui_checkbox_set_value(demo->checks[i], event->value, false);
        }
    } else if (index > 0U && index <= 3U) {
        size_t count = 0U;
        for (size_t i = 1U; i <= 3U; ++i) {
            sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
            (void)sulfur_ui_checkbox_get_value(demo->checks[i], &value);
            count += value == SULFUR_UI_CHECKBOX_CHECKED;
        }
        (void)sulfur_ui_checkbox_set_value(demo->checks[0], count == 0U ? SULFUR_UI_CHECKBOX_UNCHECKED :
            count == 3U ? SULFUR_UI_CHECKBOX_CHECKED : SULFUR_UI_CHECKBOX_INDETERMINATE, false);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status game_skin(checkbox_gallery *demo)
{
    sulfur_ui_checkbox *game = demo->checks[10];
    char asset[4096];
    sulfur_status status = sulfur_ui_example_asset("game_checkbox.svg", asset, sizeof(asset));
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_file(asset, &demo->game);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_indicator_geometry(game, 52, 52, 8, 2, 12, 0);
    }
    const struct {
        sulfur_ui_checkbox_value value;
        sulfur_ui_checkbox_appearance appearance;
        const char *element;
    } skins[] = {
        {SULFUR_UI_CHECKBOX_UNCHECKED, SULFUR_UI_CHECKBOX_NORMAL, "unchecked"},
        {SULFUR_UI_CHECKBOX_UNCHECKED, SULFUR_UI_CHECKBOX_HOVERED, "unchecked_hovered"},
        {SULFUR_UI_CHECKBOX_CHECKED, SULFUR_UI_CHECKBOX_NORMAL, "checked"},
        {SULFUR_UI_CHECKBOX_CHECKED, SULFUR_UI_CHECKBOX_PRESSED, "checked_pressed"},
        {SULFUR_UI_CHECKBOX_INDETERMINATE, SULFUR_UI_CHECKBOX_NORMAL, "indeterminate"},
    };
    const sulfur_ui_insets no_insets = {0};
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(skins) / sizeof(skins[0]); ++i) {
        status = i == 0U ? sulfur_ui_checkbox_set_skin_file(game, SULFUR_UI_CHECKBOX_INDICATOR,
            skins[i].value, skins[i].appearance, asset, skins[i].element, SULFUR_UI_SKIN_CONTAIN, no_insets)
            : sulfur_ui_checkbox_set_skin_svg(game, SULFUR_UI_CHECKBOX_INDICATOR, skins[i].value,
              skins[i].appearance, demo->game, skins[i].element, SULFUR_UI_SKIN_CONTAIN, no_insets);
    }
    const char panel[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='220' height='66'>"
        "<defs><linearGradient id='g' x2='0' y2='1'><stop stop-color='#34476e'/>"
        "<stop offset='1' stop-color='#111a35'/></linearGradient></defs>"
        "<rect x='2' y='2' width='216' height='62' rx='12' fill='url(#g)' stroke='#5b8fc0' stroke-width='3'/></svg>";
    for (sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
         status == SULFUR_STATUS_SUCCESS && value <= SULFUR_UI_CHECKBOX_INDETERMINATE; ++value) {
        status = sulfur_ui_checkbox_set_skin_svg(game, SULFUR_UI_CHECKBOX_INDICATOR, value,
            SULFUR_UI_CHECKBOX_FOCUS, demo->game, "focus", SULFUR_UI_SKIN_CONTAIN, no_insets);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_checkbox_set_skin_memory(game, SULFUR_UI_CHECKBOX_BACKGROUND, value,
                SULFUR_UI_CHECKBOX_NORMAL, panel, sizeof(panel) - 1U, NULL,
                SULFUR_UI_SKIN_NINE_SLICE, (sulfur_ui_insets){12, 12, 12, 12});
        }
    }
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    style.states[SULFUR_UI_VISUAL_NORMAL].fields = SULFUR_UI_STYLE_TEXT;
    style.states[SULFUR_UI_VISUAL_NORMAL].values.text = (sulfur_graphics_color){.9f, .96f, 1, 1};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_style(game, &style);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_three_state(game, true);
    return status;
}

static sulfur_status setup(sulfur_ui_context *ui, sulfur_graphics_context *graphics,
                           sulfur_event_context *events, void *user)
{
    (void)graphics;
    checkbox_gallery *demo = user;
    const sulfur_ui_rect bounds[] = {
        {24,108,232,34}, {49,147,207,34}, {49,186,207,34}, {49,225,207,34},
        {282,108,206,36}, {282,154,206,36}, {282,205,98,71}, {395,205,93,71},
        {514,113,32,36}, {514,160,206,36}, {24,350,232,66},
    };
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(names) / sizeof(names[0]); ++i) {
        status = sulfur_ui_checkbox_create(ui, &demo->checks[i]);
        if (status == SULFUR_STATUS_SUCCESS && i != 8U) {
            status = sulfur_ui_checkbox_set_text(demo->checks[i], names[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(demo->checks[i]), bounds[i]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_value(demo->checks[0], SULFUR_UI_CHECKBOX_INDETERMINATE, false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_value(demo->checks[1], SULFUR_UI_CHECKBOX_CHECKED, false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_three_state(demo->checks[4], true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_value(demo->checks[4], SULFUR_UI_CHECKBOX_INDETERMINATE, false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_placement(demo->checks[5], SULFUR_UI_CHECKBOX_TRAILING);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_placement(demo->checks[6], SULFUR_UI_CHECKBOX_ABOVE);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_placement(demo->checks[7], SULFUR_UI_CHECKBOX_BELOW);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_accessibility(sulfur_ui_checkbox_control(demo->checks[8]), "Indicator only", "Toggle state");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_enabled(sulfur_ui_checkbox_control(demo->checks[9]), false);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_image(&demo->image);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_image_data(demo->checks[5], demo->image);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_content_layout(demo->checks[5], SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
    const char circle[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 30 30'>"
        "<circle cx='15' cy='15' r='13' fill='#a66128' stroke='#f8c481' stroke-width='2'/></svg>";
    const char mark[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 30 30'>"
        "<path d='m15 6 2.5 6.5L24 15l-6.5 2.5L15 24l-2.5-6.5L6 15l6.5-2.5z' fill='#fff1b0'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_indicator_geometry(demo->checks[8], 24, 24, 12, 0, 0, 0);
    for (sulfur_ui_checkbox_value value = SULFUR_UI_CHECKBOX_UNCHECKED;
         status == SULFUR_STATUS_SUCCESS && value <= SULFUR_UI_CHECKBOX_CHECKED; ++value) {
        status = sulfur_ui_checkbox_set_skin_memory(demo->checks[8], SULFUR_UI_CHECKBOX_INDICATOR,
            value, SULFUR_UI_CHECKBOX_NORMAL, circle, sizeof(circle) - 1U, NULL,
            SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_memory(demo->checks[8], SULFUR_UI_CHECKBOX_MARK,
            SULFUR_UI_CHECKBOX_CHECKED, SULFUR_UI_CHECKBOX_NORMAL,
            mark, sizeof(mark) - 1U, NULL, SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = game_skin(demo);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_checkbox_event_type, 0, changed, demo, &subscription);
    }
    return status;
}

static sulfur_status labels(sulfur_graphics_target *target, bool dark, void *user)
{
    const checkbox_gallery *demo = user;
    sulfur_status status = sulfur_ui_example_label(target, "Linked two-state preferences", 24, 96, 18, dark);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, "Indicator placement", 282, 96, 18, dark);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, "Indicator only and disabled", 514, 96, 18, dark);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, "SVG game skin", 24, 333, 18, dark);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target,
        demo->result[0] != '\0' ? demo->result : "Toggle an indicator or its label. Use Tab and Space to operate by keyboard.",
        24, 460, 16, dark);
    return status;
}

int main(int argc, char **argv)
{
    checkbox_gallery demo = {0};
    int result = sulfur_ui_example_run(argc, argv, "Sulfur Checkboxes", 790U, 490U, setup, labels, &demo);
    sulfur_svg_destroy(demo.game);
    sulfur_image_destroy(demo.image);
    return result;
}
