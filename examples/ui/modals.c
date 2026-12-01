#include <sulfur/ui.h>
#include <stdio.h>

int sulfur_ui_example_run(int argc, char **argv, const char *title, uint32_t width, uint32_t height,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_graphics_context *, sulfur_event_context *, void *),
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *), void *user);

sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);

static sulfur_status setup(sulfur_ui_context *ui, sulfur_graphics_context *graphics,
                          sulfur_event_context *events, void *user)
{
    (void)graphics;
    (void)events;
    (void)user;
    sulfur_ui_button *anchor = NULL;
    sulfur_ui_modal *menu = NULL;
    sulfur_ui_modal *dialog = NULL;
    sulfur_ui_modal *transparent = NULL;
    sulfur_ui_modal *child = NULL;
    sulfur_status status = sulfur_ui_button_create(ui, &anchor);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_button_set_text(anchor, "Open anchored modal");
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_button_set_bounds(anchor, (sulfur_ui_rect){24.0, 96.0, 190.0, 44.0});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_create(ui, &menu);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_fixed_size(menu, 220.0, 120.0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_anchor(menu, sulfur_ui_button_control(anchor),
            SULFUR_UI_MODAL_BELOW, SULFUR_UI_MODAL_ALIGN_START, 8.0, 0.0, 0.0);

    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_create(ui, &dialog);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_modal_appearance appearance = {
            .background = {0.16f, 0.19f, 0.28f, 0.96f},
            .border = {0.40f, 0.50f, 0.75f, 1.0f},
            .border_thickness = 2.0,
            .corner_radius = 12.0,
            .padding = {16.0, 16.0, 16.0, 16.0},
            .shadow = true,
            .dim_background = true,
            .dim_color = {0.02f, 0.03f, 0.08f, 0.55f},
        };
        status = sulfur_ui_modal_set_appearance(dialog, &appearance);
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_fixed_size(dialog, 300.0, 180.0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_centered(dialog);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_blocking(dialog, true);

    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_create(ui, &transparent);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_modal_appearance appearance = {
            .background = {1.0f, 1.0f, 1.0f, 0.0f},
            .border = {1.0f, 1.0f, 1.0f, 0.0f},
        };
        status = sulfur_ui_modal_set_appearance(transparent, &appearance);
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_fixed_size(transparent, 180.0, 64.0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_explicit_position(transparent, 606.0, 350.0);

    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_create(ui, &child);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_parent(child, menu);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_fixed_size(child, 180.0, 90.0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_modal_set_explicit_position(child, 260.0, 250.0);

    sulfur_pane *buttons = NULL;
    sulfur_ui_button *dismiss = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_get_pane(dialog, &buttons);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(buttons, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .horizontal = SULFUR_LAYOUT_CENTER,
            .vertical = SULFUR_LAYOUT_MIDDLE});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(ui, &dismiss);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(dismiss, "Esc to dismiss");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_enabled(sulfur_ui_button_control(dismiss), false);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(buttons, sulfur_ui_button_control(dismiss), 0,
            &(sulfur_layout_item){.reserve_hidden = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_open(menu);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_open(dialog);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_open(transparent);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_modal_open(child);
    return status;
}

static sulfur_status labels(sulfur_graphics_target *target, bool dark, void *user)
{
    (void)user;
    sulfur_status status = sulfur_ui_example_label(target,
        "Sulfur UI Modals", 24.0f, 76.0f, 24.0f, dark);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_example_label(target,
            "Anchored  |  Blocking + dimming  |  Transparent  |  Nested  |  Escape to dismiss",
            24.0f, 454.0f, 15.0f, dark);
    return status;
}

int main(int argc, char **argv)
{
    return sulfur_ui_example_run(argc, argv, "Sulfur UI Modals", 810U, 495U,
                                 setup, labels, NULL);
}
