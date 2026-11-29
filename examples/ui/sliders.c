#include <sulfur/ui.h>

#include <stdio.h>

int sulfur_ui_example_run(int argc, char **argv, const char *title, uint32_t width, uint32_t height,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_graphics_context *, sulfur_event_context *, void *),
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *), void *user);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);

typedef struct slider_gallery {
    sulfur_ui_slider *sliders[6];
    sulfur_svg *skin;
    double committed;
} slider_gallery;

static const struct {
    const char *name;
    sulfur_ui_rect bounds;
    double min, max, initial, step, wheel;
    bool vertical, reversed, commit, disabled;
    uint32_t ticks;
} examples[] = {
    {"Continuous volume", {24,116,326,46}, 0, 1, .65, 0, .05, false, false, false, false, 5},
    {"Stepped gain", {24,217,326,46}, -12, 12, -3, 3, 3, false, false, false, false, 5},
    {"Exposure", {442,132,106,195}, -2.5, 2.5, -.75, 0, .25, true, false, false, false, 5},
    {"Reversed levels", {625,132,106,195}, 0, 8, 6, 2, 2, true, true, false, false, 5},
    {"SVG mix / commit on release", {24,380,326,56}, 0, 1, .25, 0, .05, false, false, true, false, 5},
    {"Disabled", {440,380,290,56}, 0, 10, 4, 2, 0, false, false, false, true, 0},
};

static sulfur_event_flow changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    slider_gallery *demo = user;
    if (event->kind == SULFUR_UI_SLIDER_VALUE_CHANGED && event->control_id ==
        sulfur_ui_control_id(sulfur_ui_slider_control(demo->sliders[4]))) {
        demo->committed = event->value;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status setup(sulfur_ui_context *ui, sulfur_graphics_context *graphics,
                           sulfur_event_context *events, void *user)
{
    (void)graphics;
    slider_gallery *demo = user;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof(examples) / sizeof(examples[0]); ++i) {
        sulfur_ui_slider **slider = &demo->sliders[i];
        status = sulfur_ui_slider_create(ui, slider);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(*slider), examples[i].bounds);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_accessibility(sulfur_ui_slider_control(*slider), examples[i].name, NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_range(*slider, examples[i].min, examples[i].max);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_step(*slider, examples[i].step);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_value(*slider, examples[i].initial, false);
        if (status == SULFUR_STATUS_SUCCESS && examples[i].vertical) status = sulfur_ui_slider_set_orientation(*slider, SULFUR_UI_SLIDER_VERTICAL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_reversed(*slider, examples[i].reversed);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_wheel_increment(*slider, examples[i].wheel);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_ticks(*slider, examples[i].ticks, examples[i].ticks != 0U && i != 4U);
        if (status == SULFUR_STATUS_SUCCESS && examples[i].commit) status = sulfur_ui_slider_set_update_mode(*slider, SULFUR_UI_SLIDER_COMMIT_ON_RELEASE);
        if (status == SULFUR_STATUS_SUCCESS && examples[i].disabled) status = sulfur_ui_control_set_enabled(sulfur_ui_slider_control(*slider), false);
    }
    const char artwork[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
        "<rect id='background' width='20' height='20' rx='2' fill='#182433'/>"
        "<rect id='track' width='20' height='20' rx='2' fill='#455b71'/>"
        "<rect id='fill' width='20' height='20' rx='2' fill='#52dfbe'/>"
        "<circle id='handle' cx='10' cy='10' r='8' fill='#fff2b7'/>"
        "<circle id='pressed' cx='10' cy='10' r='8' fill='#ffb078'/>"
        "<rect id='tick' width='20' height='20' fill='#a2bfcd'/>"
        "<path id='foreground' d='M1 1h18' stroke='#fff' stroke-opacity='.3'/>"
        "<rect id='focus' x='.5' y='.5' width='19' height='19' rx='2' fill='none' stroke='#e0ad4c'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_memory(artwork, sizeof(artwork) - 1U, &demo->skin);
    const char *const elements[SULFUR_UI_SLIDER_LAYER_COUNT] = {
        [SULFUR_UI_SLIDER_BACKGROUND] = "background", [SULFUR_UI_SLIDER_TRACK] = "track",
        [SULFUR_UI_SLIDER_FILLED_TRACK] = "fill", [SULFUR_UI_SLIDER_HANDLE] = "handle",
        [SULFUR_UI_SLIDER_TICK] = "tick", [SULFUR_UI_SLIDER_FOREGROUND] = "foreground",
        [SULFUR_UI_SLIDER_FOCUS_INDICATOR] = "focus",
    };
    for (sulfur_ui_slider_layer layer = SULFUR_UI_SLIDER_BACKGROUND;
         status == SULFUR_STATUS_SUCCESS && layer < SULFUR_UI_SLIDER_LAYER_COUNT; ++layer) {
        status = sulfur_ui_slider_set_skin_svg(demo->sliders[4], layer, SULFUR_UI_VISUAL_NORMAL,
            demo->skin, elements[layer], SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(demo->sliders[4], SULFUR_UI_SLIDER_HANDLE,
            SULFUR_UI_VISUAL_PRESSED, demo->skin, "pressed", SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_value_display(demo->sliders[0], true);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_slider_event_type, 0, changed, demo, &subscription);
    }
    demo->committed = examples[4].initial;
    return status;
}

static sulfur_status labels(sulfur_graphics_target *target, bool dark, void *user)
{
    const slider_gallery *demo = user;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof(examples) / sizeof(examples[0]); ++i) {
        double value = 0;
        status = sulfur_ui_slider_get_preview(demo->sliders[i], &value);
        if (status == SULFUR_STATUS_SUCCESS) {
            char text[100];
            (void)snprintf(text, sizeof(text), "%s: %.3g", examples[i].name, value);
            status = sulfur_ui_example_label(target, text, (float)examples[i].bounds.x,
                (float)examples[i].bounds.y - 8, examples[i].vertical ? 15 : 18, dark);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        char text[100];
        (void)snprintf(text, sizeof(text), "Committed mix: %.3g", demo->committed);
        status = sulfur_ui_example_label(target, text, 24, 463, 16, dark);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target,
        "Drag or click the track. Hover to scroll. Tab to focus, then use the arrow keys.", 24, 505, 16, dark);
    return status;
}

int main(int argc, char **argv)
{
    slider_gallery demo = {0};
    int result = sulfur_ui_example_run(argc, argv, "Sulfur Sliders", 810U, 528U, setup, labels, &demo);
    sulfur_svg_destroy(demo.skin);
    return result;
}
