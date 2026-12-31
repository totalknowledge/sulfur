#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <string.h>

int sulfur_ui_example_run(int argc, char **argv, const char *title, uint32_t width, uint32_t height,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_graphics_context *, sulfur_event_context *, void *),
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *), void *user);
sulfur_status sulfur_ui_example_image(sulfur_image **image);
sulfur_status sulfur_ui_example_asset(const char *file, char *path, size_t capacity);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);

typedef struct button_gallery {
    sulfur_ui_button *buttons[12];
    sulfur_pane *row;
    sulfur_svg *icon;
    sulfur_svg *game;
    sulfur_image *image;
    size_t activations;
    bool expanded;
    const char *last;
} button_gallery;

static const char *const names[] = {
    "Caf\u00e9", "\u4e2d\u6587", "\u062d\u0630\u0641 123", "Save draft", "Pill toggle", "Favorite",
    "With icon", "Image after text", "Disabled", "Launch", "Longer action", "Fire",
};

static sulfur_event_flow activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    button_gallery *demo = user;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        for (size_t i = 0U; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->buttons[i]))) {
                demo->last = i == 3 && demo->expanded ? "Save my draft" : names[i];
                ++demo->activations;
                break;
            }
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status skin_buttons(button_gallery *demo)
{
    char asset[4096];
    sulfur_status status = sulfur_ui_example_asset("game_button.svg", asset, sizeof(asset));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_file(asset, &demo->game);
    }
    const sulfur_ui_insets slices = {16, 15, 16, 15};
    static const struct {
        sulfur_ui_visual_state state;
        const char *element;
    } skin[] = {
        {SULFUR_UI_VISUAL_NORMAL, "normal"}, {SULFUR_UI_VISUAL_HOVERED, "hovered"},
        {SULFUR_UI_VISUAL_PRESSED, "pressed"}, {SULFUR_UI_VISUAL_FOCUS, "focus"},
    };
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    style.states[SULFUR_UI_VISUAL_NORMAL].fields = SULFUR_UI_STYLE_TEXT;
    style.states[SULFUR_UI_VISUAL_NORMAL].values.text = (sulfur_graphics_color){1, .96f, .82f, 1};
    for (size_t j = 9U; status == SULFUR_STATUS_SUCCESS && j < 11U; ++j) {
        status = sulfur_ui_button_set_style(demo->buttons[j], &style);
        for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(skin) / sizeof(skin[0]); ++i) {
            status = i == 0U && j == 10U
                ? sulfur_ui_button_set_skin_file(demo->buttons[j], skin[i].state, asset,
                    skin[i].element, SULFUR_UI_SKIN_NINE_SLICE, slices)
                : sulfur_ui_button_set_skin_svg(demo->buttons[j], skin[i].state, demo->game,
                    skin[i].element, SULFUR_UI_SKIN_NINE_SLICE, slices);
        }
    }
    const char overlay[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 210 62'>"
        "<path d='M20 7H190' stroke='#fff4a0' stroke-opacity='.65' stroke-width='2'/>"
        "<circle cx='18' cy='31' r='3' fill='white'/><circle cx='192' cy='31' r='3' fill='white'/></svg>";
    const char round[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>"
        "<defs><radialGradient id='g'><stop stop-color='#f7c251'/>"
        "<stop offset='1' stop-color='#a53b1b'/></radialGradient></defs>"
        "<circle cx='32' cy='32' r='28' fill='url(#g)' stroke='#ffe6a5' stroke-width='3'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_overlay_memory(demo->buttons[9], SULFUR_UI_VISUAL_NORMAL,
            overlay, sizeof(overlay) - 1U, NULL, SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_skin_memory(demo->buttons[11], SULFUR_UI_VISUAL_NORMAL,
            round, sizeof(round) - 1U, NULL, SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_hit_shape(sulfur_ui_button_control(demo->buttons[11]),
            SULFUR_UI_HIT_ELLIPSE, 0);
    }
    return status;
}

static sulfur_status setup(sulfur_ui_context *ui, sulfur_graphics_context *graphics,
                           sulfur_event_context *events, void *user)
{
    (void)graphics;
    button_gallery *demo = user;
    static const sulfur_ui_rect bounds[] = {
        {24,113,176,44}, {218,113,176,44}, {412,113,176,44}, {606,113,176,44},
        {24,228,176,44}, {218,224,52,52}, {294,228,176,44}, {488,228,176,44},
        {681,228,101,44}, {24,346,210,62}, {252,346,270,62}, {546,341,72,72},
    };
    static const sulfur_ui_style_variant variants[] = {
        SULFUR_UI_STYLE_STANDARD, SULFUR_UI_STYLE_SUGGESTED,
        SULFUR_UI_STYLE_DESTRUCTIVE, SULFUR_UI_STYLE_FLAT,
        SULFUR_UI_STYLE_PILL, SULFUR_UI_STYLE_CIRCULAR,
    };
    sulfur_status status = sulfur_pane_create_detached(&demo->row);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_set_layout(demo->row, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW, .gap = 18});
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(names) / sizeof(names[0]); ++i) {
        status = sulfur_ui_button_create(ui, &demo->buttons[i]);
        if (status == SULFUR_STATUS_SUCCESS && i != 5U) {
            status = sulfur_ui_button_set_text(demo->buttons[i], names[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS && i < sizeof(variants) / sizeof(variants[0])) {
            sulfur_ui_style style;
            sulfur_ui_style_init(&style, variants[i]);
            status = sulfur_ui_button_set_style(demo->buttons[i], &style);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = i < 4 ? sulfur_pane_insert_control(demo->row, sulfur_ui_button_control(demo->buttons[i]),
                i, &(sulfur_layout_item){.width = {SULFUR_LAYOUT_SIZE_FILL, 1},
                    .height = {SULFUR_LAYOUT_SIZE_FIXED, 44}}) :
                sulfur_ui_button_set_bounds(demo->buttons[i], bounds[i]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_arrange(demo->row, (sulfur_layout_rect){24, 113, 758, 44});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
            "<path d='m12 2 3 7h7l-6 5 2 8-6-5-6 5 2-8-6-5h7z' fill='#f5a52e'/></svg>", &demo->icon);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_image(&demo->image);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_toggle(demo->buttons[4], true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_toggle(demo->buttons[5], true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_svg_icon(demo->buttons[5], demo->icon, 24, 24);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_content_layout(demo->buttons[5], SULFUR_UI_CONTENT_IMAGE_ONLY);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_accessibility(sulfur_ui_button_control(demo->buttons[5]), "Favorite", "Toggle favorite");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_svg_icon(demo->buttons[6], demo->icon, 22, 22);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_content_layout(demo->buttons[6], SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_image_data(demo->buttons[7], demo->image);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_content_layout(demo->buttons[7], SULFUR_UI_CONTENT_IMAGE_AFTER_TEXT);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_enabled(demo->buttons[8], false);
    if (status == SULFUR_STATUS_SUCCESS) status = skin_buttons(demo);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_event_type, 0, activated, demo, &subscription);
    }
    return status;
}

static sulfur_status labels(sulfur_graphics_target *target, bool dark, void *user)
{
    button_gallery *demo = user;
    if (demo->expanded != dark) {
        sulfur_status changed = sulfur_ui_button_set_text(demo->buttons[3], dark ? "Save my draft" : names[3]);
        if (changed != SULFUR_STATUS_SUCCESS) return changed;
        demo->expanded = dark;
    }
    const char *headings[] = {"Switch theme for RTL, reversed fonts and a 30% longer label", "Content and toggle behavior", "SVG game skins and inline artwork"};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 3U; ++i) {
        status = sulfur_ui_example_label(target, headings[i], 24, 97.0f + 115.0f * i, 18, dark);
    }
    char result[160];
    (void)snprintf(result, sizeof(result), "Activations: %zu   Last: %s   |   Tab, Space or Enter",
                   demo->activations, demo->last != NULL ? demo->last : "Ready");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target, result, 24, 469, 16, dark);
    }
    return status;
}

int main(int argc, char **argv)
{
    button_gallery demo = {0};
    int result = sulfur_ui_example_run(argc, argv, "Sulfur Buttons", 810U, 495U, setup, labels, &demo);
    sulfur_pane_destroy(demo.row);
    sulfur_svg_destroy(demo.icon);
    sulfur_svg_destroy(demo.game);
    sulfur_image_destroy(demo.image);
    return result;
}
