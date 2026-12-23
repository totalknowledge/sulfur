#include <sulfur/ui.h>

int sulfur_ui_example_run_layout(int argc, char **argv, const char *title,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_event_context *, sulfur_pane *, void *), void *user);

typedef struct gallery {
    sulfur_ui_context *ui;
    sulfur_pane *panes[80];
    sulfur_svg *skin;
    size_t count;
    sulfur_status status;
} gallery;

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) demo->status = status;
}

static sulfur_pane *pane(gallery *demo, sulfur_pane *parent, bool horizontal)
{
    sulfur_pane *created = NULL;
    keep(demo, sulfur_pane_create_detached(&created));
    if (created != NULL) demo->panes[demo->count++] = created;
    keep(demo, sulfur_pane_set_layout(created, &(sulfur_pane_layout){
        .mode = horizontal ? SULFUR_PANE_LAYOUT_ROW : SULFUR_PANE_LAYOUT_COLUMN,
        .horizontal = SULFUR_LAYOUT_STRETCH_X, .gap = 5.0,
    }));
    if (parent != NULL) {
        keep(demo, sulfur_pane_insert_pane(parent, created, sulfur_pane_child_count(parent), &(sulfur_layout_item){0}));
    }
    return created;
}

static void label(gallery *demo, sulfur_pane *parent, const char *text, bool interactive)
{
    sulfur_ui_button *button = NULL;
    keep(demo, sulfur_ui_button_create(demo->ui, &button));
    sulfur_ui_control *control = sulfur_ui_button_control(button);
    keep(demo, sulfur_ui_control_set_text(control, text));
    if (!interactive) {
        keep(demo, sulfur_ui_control_set_accepts_input(control, false));
        keep(demo, sulfur_ui_control_set_hit_testable(control, false));
        keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER));
    }
    keep(demo, sulfur_pane_insert_control(parent, control, sulfur_pane_child_count(parent), &(sulfur_layout_item){0}));
}

static sulfur_ui_collapsible *area(gallery *demo, sulfur_pane *parent, const char *title, const char *text,
    bool horizontal, bool expanded, int card, sulfur_pane **content)
{
    sulfur_pane *host = pane(demo, parent, horizontal);
    sulfur_pane *header = pane(demo, host, true);
    sulfur_pane *body = pane(demo, host, false);
    sulfur_pane *footer = card == 0 ? NULL : pane(demo, host, false);
    sulfur_ui_collapsible *disclosure = NULL;
    const sulfur_ui_collapsible_configuration config = {.label = title, .expanded = expanded,
        .horizontal = horizontal, .transition_ns = UINT64_C(160000000)};
    if (card == 0) {
        keep(demo, sulfur_ui_collapsible_create(demo->ui, host, header, body, &config, &disclosure));
    } else {
        keep(demo, sulfur_ui_card_configure(host, header, body, footer, &(sulfur_ui_modal_appearance){
            .background = {0.13f, 0.18f, 0.23f, 1.0f}, .border = {0.26f, 0.34f, 0.40f, 1.0f},
            .padding = {8.0, 6.0, 8.0, 6.0}, .border_thickness = 1.0, .corner_radius = 8.0,
        }));
        if (card == 1) keep(demo, sulfur_ui_card_set_skin_svg(demo->ui, host, demo->skin));
        keep(demo, sulfur_ui_card_make_collapsible(demo->ui, host, header, body, card == 1 ? footer : NULL,
            &config, &disclosure));
        label(demo, footer, card == 1 ? "Footer follows the body" : "Footer has its own disclosure", false);
        if (card == 2) {
            sulfur_ui_collapsible *footer_disclosure = NULL;
            keep(demo, sulfur_ui_collapsible_create(demo->ui, host, header, footer,
                &(sulfur_ui_collapsible_configuration){.label = "Footer", .expanded = true,
                    .transition_ns = config.transition_ns}, &footer_disclosure));
        }
        sulfur_ui_checkbox *pin = NULL;
        keep(demo, sulfur_ui_checkbox_create(demo->ui, &pin));
        sulfur_ui_control *control = sulfur_ui_checkbox_control(pin);
        keep(demo, sulfur_ui_control_set_text(control, "Pin"));
        keep(demo, sulfur_pane_insert_control(header, control, sulfur_pane_child_count(header), &(sulfur_layout_item){0}));
    }
    if (text != NULL) label(demo, body, text, true);
    if (content != NULL) *content = body;
    return disclosure;
}

static sulfur_ui_accordion *accordion(gallery *demo, sulfur_pane *pane, bool horizontal, sulfur_ui_accordion_policy policy)
{
    sulfur_ui_accordion *group = NULL;
    keep(demo, sulfur_ui_accordion_create(demo->ui, pane, horizontal, policy, &group));
    return group;
}

static sulfur_status setup(sulfur_ui_context *ui, sulfur_event_context *events, sulfur_pane *root, void *user)
{
    (void)events;
    gallery *demo = user;
    demo->ui = ui;
    static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 180 80' preserveAspectRatio='none'>"
        "<rect width='180' height='80' rx='7' fill='#173449'/><path d='M8 75H172' stroke='#3c8e9c'/></svg>";
    keep(demo, sulfur_svg_load_memory(svg, sizeof(svg) - 1U, &demo->skin));
    sulfur_pane *standalone = pane(demo, root, true);
    (void)area(demo, standalone, "Vertical pane", "Retained control", false, true, 0, NULL);
    (void)area(demo, standalone, "Horizontal pane", "Width can collapse", true, true, 0, NULL);
    sulfur_pane *columns = pane(demo, root, true);
    for (sulfur_ui_accordion_policy policy = SULFUR_UI_ACCORDION_INDEPENDENT;
        policy <= SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE; ++policy) {
        static const char *names[] = {"Independent", "Multiple open", "Exclusive", "One always open"};
        bool horizontal = policy == SULFUR_UI_ACCORDION_MULTIPLE;
        sulfur_pane *section = pane(demo, policy <= SULFUR_UI_ACCORDION_MULTIPLE ? root : columns, false);
        label(demo, section, names[policy], false);
        sulfur_pane *members = pane(demo, section, horizontal);
        sulfur_ui_accordion *group = accordion(demo, members, horizontal, policy);
        sulfur_pane *body = NULL;
        sulfur_ui_collapsible *first = area(demo, members, policy == SULFUR_UI_ACCORDION_INDEPENDENT ?
            "Card with shared footer" : "Appearance", horizontal ? "Swatches" : "Saved settings",
            horizontal, true, policy == SULFUR_UI_ACCORDION_INDEPENDENT ? 1 : 0, &body);
        sulfur_ui_collapsible *second = area(demo, members, policy == SULFUR_UI_ACCORDION_INDEPENDENT ?
            "Card with independent footer" : "Shortcuts", "Preset controls", horizontal,
            policy <= SULFUR_UI_ACCORDION_MULTIPLE, policy == SULFUR_UI_ACCORDION_INDEPENDENT ? 2 : 0, NULL);
        keep(demo, sulfur_ui_accordion_add(group, first));
        keep(demo, sulfur_ui_accordion_add(group, second));
        if (policy == SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE) {
            sulfur_pane *nested = pane(demo, body, false);
            sulfur_ui_accordion *inner = accordion(demo, nested, false, SULFUR_UI_ACCORDION_EXCLUSIVE);
            keep(demo, sulfur_ui_accordion_add(inner, area(demo, nested, "Pointer", "Pointer settings", false, true, 0, NULL)));
            keep(demo, sulfur_ui_accordion_add(inner, area(demo, nested, "Keyboard", "Keyboard settings", false, false, 0, NULL)));
        }
    }
    return demo->status;
}

int main(int argc, char **argv)
{
    gallery demo = {0};
    int status = sulfur_ui_example_run_layout(argc, argv, "Sulfur Collapsible Areas", setup, &demo);
    for (size_t i = demo.count; i > 0U; --i) {
        sulfur_pane_destroy(demo.panes[i - 1U]);
    }
    sulfur_svg_destroy(demo.skin);
    return status;
}
