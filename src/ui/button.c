#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

static void button_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_button *button = (sulfur_ui_button *)control;
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin_release_texture(&button->skins[i]);
        sulfur_ui_skin_release_texture(&button->overlays[i]);
    }
    sulfur_ui_content_release_texture(&button->content);
}

static const sulfur_ui_control_ops button_ops;

sulfur_status sulfur_ui_button_create(sulfur_ui_context *context,
                                       sulfur_ui_button **button)
{
    if (context == NULL || button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *button = NULL;
    sulfur_ui_button *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_ui_control_register(context, &created->control,
        &button_ops, SULFUR_UI_ROLE_BUTTON, (sulfur_ui_rect){0.0, 0.0, 34.0, 34.0});
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->content.content_layout = SULFUR_UI_CONTENT_TEXT_ONLY;
    created->content.horizontal_alignment = SULFUR_UI_ALIGN_CENTER;
    created->content.vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    created->control.style = &created->style;
    created->control.content = &created->content;
    sulfur_ui_style_init(&created->style, SULFUR_UI_STYLE_STANDARD);
    *button = created;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_button_destroy(sulfur_ui_button *button)
{
    if (button != NULL) {
        sulfur_ui_control_destroy(&button->control);
    }
}

static void button_destroy(sulfur_ui_control *control)
{
    sulfur_ui_button *button = (sulfur_ui_button *)control;
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin_release(&button->skins[i]);
        sulfur_ui_skin_release(&button->overlays[i]);
    }
    sulfur_ui_content_release_texture(&button->content);
    free(button->content.text);
}

sulfur_ui_control *sulfur_ui_button_control(sulfur_ui_button *button)
{
    return button == NULL ? NULL : &button->control;
}

sulfur_status sulfur_ui_button_set_text(sulfur_ui_button *button, const char *text)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_text(&button->control, &button->content, text);
}

sulfur_status sulfur_ui_button_set_image(sulfur_ui_button *button,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_image(&button->control, &button->content, texture, region, width, height);
}

sulfur_status sulfur_ui_button_set_image_data(sulfur_ui_button *button,
                                               const sulfur_image *image)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_image_data(&button->control, &button->content, image);
}

sulfur_status sulfur_ui_button_set_svg_icon(sulfur_ui_button *button,
    const sulfur_svg *document, double width, double height)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_svg_icon(&button->control, &button->content, document, width, height);
}

sulfur_status sulfur_ui_button_set_content_layout(sulfur_ui_button *button,
                                                    sulfur_ui_content_layout layout)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_content_layout(&button->control, &button->content, layout);
}

sulfur_status sulfur_ui_button_set_alignment(sulfur_ui_button *button,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_content_set_alignment(&button->control, &button->content, horizontal, vertical);
}

sulfur_status sulfur_ui_button_set_style(sulfur_ui_button *button,
                                          const sulfur_ui_style *style)
{
    if (button == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_style_set(&button->control, &button->style, style);
}

sulfur_status sulfur_ui_button_set_enabled(sulfur_ui_button *button, bool enabled)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_enabled(&button->control, enabled);
}

sulfur_status sulfur_ui_button_set_visible(sulfur_ui_button *button, bool visible)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_visible(&button->control, visible);
}

sulfur_status sulfur_ui_button_set_bounds(sulfur_ui_button *button,
                                           sulfur_ui_rect bounds)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_bounds(&button->control, bounds);
}

sulfur_status sulfur_ui_button_set_toggle(sulfur_ui_button *button, bool toggle)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    button->toggle = toggle;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_group(sulfur_ui_button *button, sulfur_ui_selection_group *group)
{
    return sulfur_ui_selection_assign(sulfur_ui_button_control(button), group);
}

sulfur_ui_selection_group *sulfur_ui_button_get_group(const sulfur_ui_button *button)
{
    return button == NULL ? NULL : button->control.selection_group;
}

static void connected_pane_destroyed(void *user)
{
    *(sulfur_pane **)user = NULL;
}

sulfur_status sulfur_ui_pane_set_buttons_connected(sulfur_pane *pane, bool connected)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->buttons_connected != connected) {
        pane->buttons_connected = connected;
        sulfur_pane_layout_dirty(pane);
        sulfur_pane_lifetime lifetime = {
            .next = pane->lifetime, .destroyed = connected_pane_destroyed, .user = &pane};
        pane->lifetime = &lifetime;
        for (size_t i = 0; pane != NULL && i < pane->child_count; ++i) {
            sulfur_ui_control *control = pane->children[i].child.control;
            if (control != NULL && control->role == SULFUR_UI_ROLE_BUTTON) {
                sulfur_ui_mark_dirty(control->context);
                sulfur_ui_notify_dirty(control->context);
            }
        }
        if (pane != NULL) {
            sulfur_pane_lifetime **link = &pane->lifetime;
            while (*link != &lifetime) {
                link = &(*link)->next;
            }
            *link = lifetime.next;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_button_arrange(sulfur_ui_button *button, sulfur_layout_rect bounds,
    sulfur_ui_control *previous)
{
    const sulfur_pane *pane = button->control.layout_parent;
    button->joined_before = false;
    button->joined_after = false;
    if (!pane->buttons_connected ||
        (!button->control.visible && !button->control.context->preview.show_hidden) ||
        bounds.width <= 0.0 || bounds.height <= 0.0 || previous == NULL ||
        previous->role != SULFUR_UI_ROLE_BUTTON ||
        previous->context != button->control.context || previous->bounds.width <= 0.0 ||
        previous->bounds.height <= 0.0) {
        return;
    }
    const sulfur_ui_rect other = previous->bounds;
    const double tolerance = 1e-6;
    const bool row = pane->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    const bool aligned = row
        ? fabs(other.y - bounds.y) < tolerance && fabs(other.height - bounds.height) < tolerance &&
            fabs(bounds.x - other.x - other.width - pane->layout.gap) < tolerance
        : fabs(other.x - bounds.x) < tolerance && fabs(other.width - bounds.width) < tolerance &&
            fabs(bounds.y - other.y - other.height - pane->layout.gap) < tolerance;
    if (aligned) {
        button->joined_before = true;
        ((sulfur_ui_button *)previous)->joined_after = true;
    }
}

static sulfur_status button_activate(sulfur_ui_control *control,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_button *button = (sulfur_ui_button *)control;
    sulfur_ui_context *context = control->context;
    if (!control->enabled || !control->visible) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (control->selection_group != NULL) {
        status = sulfur_ui_selection_activate(control, source, timestamp, true);
    } else if (button->toggle) {
        control->standalone_selected = !control->standalone_selected;
        sulfur_ui_control_redraw(control);
        status = sulfur_ui_queue(context, control,
            SULFUR_UI_SELECTED_CHANGED, source, timestamp);
    }
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_queue(context, control, SULFUR_UI_ACTIVATED, source, timestamp) : status;
}

static void sulfur_ui_stop_repeat(sulfur_ui_button *button);

static void repeat_activation(void *user)
{
    sulfur_ui_button *button = user;
    sulfur_ui_context *context = button->control.context;
    if (button->press.pressed && button->press.armed && button->control.enabled &&
        button->control.visible) {
        sulfur_ui_activation_source source = context->capture == &button->control
            ? context->capture_source : SULFUR_UI_SOURCE_KEYBOARD;
        context->last_error = button_activate(&button->control, source, 0U);
        if (context->last_error == SULFUR_STATUS_SUCCESS) button->repeated = true;
        sulfur_ui_notify_dirty(context);
    }
}

static sulfur_status sulfur_ui_start_repeat(sulfur_ui_button *button)
{
    sulfur_ui_context *context = button->control.context;
    if (button->repeat_interval_ns == 0U || context->config.loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_event_loop_every(context->config.loop,
        button->repeat_interval_ns, repeat_activation, button,
        &button->repeat_timer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_reschedule_timer(context->config.loop,
            button->repeat_timer, button->repeat_delay_ns);
        if (status != SULFUR_STATUS_SUCCESS) sulfur_ui_stop_repeat(button);
    }
    return status;
}

static void sulfur_ui_stop_repeat(sulfur_ui_button *button)
{
    if (button->repeat_timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(button->control.context->config.loop,
            button->repeat_timer);
        button->repeat_timer = 0U;
    }
}

sulfur_status sulfur_ui_button_set_repeat(sulfur_ui_button *button,
    uint64_t delay_ns, uint64_t interval_ns)
{
    if (button == NULL || (interval_ns != 0U &&
        (delay_ns == 0U || button->control.context->config.loop == NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_stop_repeat(button);
    button->repeat_delay_ns = delay_ns;
    button->repeat_interval_ns = interval_ns;
    if (interval_ns != 0U && button->press.pressed) {
        return sulfur_ui_start_repeat(button);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_selected(sulfur_ui_button *button, bool selected)
{
    sulfur_ui_control *control = sulfur_ui_button_control(button);
    if (control == NULL || control->destroying) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_ui_selection_contains(control) == selected) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_selection_group *group = control->selection_group;
    if (group != NULL) {
        return selected ? sulfur_ui_selection_group_select(group, control->id, true)
            : sulfur_ui_selection_group_clear(group, true);
    }
    control->standalone_selected = selected;
    sulfur_ui_control_redraw(control);
    sulfur_status status = sulfur_ui_queue(control->context, control,
        SULFUR_UI_SELECTED_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    sulfur_ui_notify_dirty(control->context);
    return status;
}

sulfur_status sulfur_ui_button_set_default(sulfur_ui_button *button,
                                            bool default_action)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    button->default_action = default_action;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_get_state(const sulfur_ui_button *button,
                                          sulfur_ui_button_state *state)
{
    if (button == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = (sulfur_ui_button_state){
        .hovered = button->control.context->hovered == &button->control,
        .pressed = button->press.pressed,
        .armed = button->press.armed,
        .focused = button->control.focused,
        .focus_visible = button->control.focus_visible,
        .enabled = button->control.enabled,
        .visible = button->control.visible,
        .selected = sulfur_ui_selection_contains(&button->control),
        .default_action = button->default_action,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_measure(const sulfur_ui_button *button,
    double *width, double *height)
{
    return sulfur_ui_control_measure(button == NULL ? NULL : &button->control, width, height);
}

static sulfur_status button_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_button *button = (const sulfur_ui_button *)control;
    sulfur_ui_visual state = sulfur_ui_control_visual(control, button->press.pressed,
        sulfur_ui_selection_contains(control));
    if (control->layout_parent != NULL) {
        state = (sulfur_ui_visual){.enabled = true};
    }
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_status status = sulfur_ui_content_measure(&button->control, &button->content,
        &values, width, height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    *width = fmax(values.min_width,
        *width + 2.0 * values.padding_x +
        padding.left + padding.right);
    *height = fmax(values.min_height,
        *height + 2.0 * values.padding_y +
        padding.top + padding.bottom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_activate(sulfur_ui_button *button)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = button_activate(&button->control,
        SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    sulfur_ui_notify_dirty(button->control.context);
    return status;
}

static sulfur_status replace_skin(sulfur_ui_button *button, sulfur_ui_skin *slots,
    sulfur_ui_visual_state state, const sulfur_svg *document, sulfur_svg *owned,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (button == NULL || state < SULFUR_UI_VISUAL_NORMAL || state >= SULFUR_UI_VISUAL_STATE_COUNT) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_skin_replace(button->control.context, &slots[state], document,
                                   owned, element_id, sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_skin_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    return replace_skin(button, button == NULL ? NULL : button->skins,
                         state, document, NULL, element_id,
                         sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_skin_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->skins,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_skin_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->skins,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_overlay_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    return replace_skin(button, button == NULL ? NULL : button->overlays,
                         state, document, NULL, element_id,
                         sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_overlay_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->overlays,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_overlay_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->overlays,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_invalidate_skin(sulfur_ui_button *button)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin_release_texture(&button->skins[i]);
        sulfur_ui_skin_release_texture(&button->overlays[i]);
    }
    sulfur_ui_control_invalidate(&button->control);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fill_button_shape(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    float radius, sulfur_graphics_color color, bool row, bool before, bool after)
{
    float clip[4];
    if (before || after) {
        sulfur_status status = sulfur_graphics_get_clip_mapped(target, clip, clip + 1, clip + 2, clip + 3);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        float joined_clip[4] = {clip[0], clip[1], clip[2], clip[3]};
        size_t axis = row ? 0 : 1;
        double *position = row ? &bounds.x : &bounds.y;
        double *length = row ? &bounds.width : &bounds.height;
        float start = before ? fmaxf(clip[axis], (float)*position) : clip[axis];
        float end = clip[axis] + clip[axis + 2];
        if (after) {
            end = fminf(end, (float)(*position + *length));
        }
        if (end <= start) {
            return SULFUR_STATUS_SUCCESS;
        }
        joined_clip[axis] = start;
        joined_clip[axis + 2] = end - start;
        status = sulfur_graphics_set_clip_mapped(target, joined_clip[0], joined_clip[1], joined_clip[2], joined_clip[3]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        double extension = radius + 1.0;
        if (before) {
            *position -= extension;
            *length += extension;
        }
        if (after) {
            *length += extension;
        }
    }
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, (float)bounds.x,
        (float)bounds.y, (float)bounds.width, (float)bounds.height, radius, color);
    if (before || after) {
        sulfur_status restored = sulfur_graphics_set_clip_mapped(target, clip[0], clip[1], clip[2], clip[3]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = restored;
        }
    }
    return status;
}

static sulfur_status button_render(sulfur_ui_control *control,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_button *button = (sulfur_ui_button *)control;
    sulfur_ui_visual state = sulfur_ui_control_visual(control, button->press.pressed,
        sulfur_ui_selection_contains(control));
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_ui_rect bounds = button->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return SULFUR_STATUS_SUCCESS;
    const sulfur_pane *pane = control->layout_parent;
    bool connected = pane != NULL && pane->buttons_connected && (button->joined_before || button->joined_after);
    bool before = connected && button->joined_before;
    bool after = connected && button->joined_after;
    bool row = connected && pane->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_ui_skin *skin = sulfur_ui_skin_active(&state, button->skins);
    if (skin == NULL) {
        sulfur_graphics_color border = values.border;
        sulfur_graphics_color background = values.background;
        border.alpha *= (float)values.opacity;
        background.alpha *= (float)values.opacity;
        float radius = (float)fmin(values.radius,
            fmin(bounds.width, bounds.height) * 0.5);
        status = fill_button_shape(target, bounds, radius, border, row, before, after);
        double leading = before && pane->layout.gap == 0.0 ? 0.0 : 1.0;
        double left = row ? leading : 1.0, top = row ? 1.0 : leading;
        sulfur_ui_rect inner = {bounds.x + left, bounds.y + top,
            bounds.width - left - 1.0, bounds.height - top - 1.0};
        if (status == SULFUR_STATUS_SUCCESS && inner.width > 0.0 && inner.height > 0.0) {
            status = fill_button_shape(target, inner, fmaxf(0.0f, radius - 1.0f),
                background, row, before, after);
        }
    } else {
        status = sulfur_ui_skin_draw(button->control.context, skin, bounds, target, scale,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, (float)values.opacity});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_content_draw(&button->control, &button->content, bounds, sulfur_ui_control_padding(control),
            target, scale, &values);
    }
    sulfur_ui_skin *overlay = sulfur_ui_skin_active(&state, button->overlays);
    if (status == SULFUR_STATUS_SUCCESS && overlay != NULL) {
        status = sulfur_ui_skin_draw(button->control.context, overlay, bounds, target, scale,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, (float)values.opacity});
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_skin *focus_overlay = &button->overlays[SULFUR_UI_VISUAL_FOCUS];
        if (focus_overlay->document != NULL) {
            status = sulfur_ui_skin_draw(button->control.context, focus_overlay,
                bounds, target, scale,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_skin *focus = &button->skins[SULFUR_UI_VISUAL_FOCUS];
        if (focus->document != NULL) {
            status = sulfur_ui_skin_draw(button->control.context, focus,
                bounds, target, scale,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        } else {
            /* The ring sits inside the button so neighbours and clipping panes
               never cover it, and follows the button's corners. */
            unsigned rounded = SULFUR_UI_CORNERS_ALL;
            if (before) {
                rounded &= row ? ~(unsigned)(SULFUR_UI_CORNER_TOP_LEFT | SULFUR_UI_CORNER_BOTTOM_LEFT)
                               : ~(unsigned)(SULFUR_UI_CORNER_TOP_LEFT | SULFUR_UI_CORNER_TOP_RIGHT);
            }
            if (after) {
                rounded &= row ? ~(unsigned)(SULFUR_UI_CORNER_TOP_RIGHT | SULFUR_UI_CORNER_BOTTOM_RIGHT)
                               : ~(unsigned)(SULFUR_UI_CORNER_BOTTOM_LEFT | SULFUR_UI_CORNER_BOTTOM_RIGHT);
            }
            double radius = fmin(values.radius, fmin(bounds.width, bounds.height) * 0.5);
            status = sulfur_ui_draw_focus_ring(target, bounds, radius, values.focus_width,
                rounded, values.focus);
        }
    }
    return status;
}


static sulfur_status button_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_button *button = (sulfur_ui_button *)control;
    bool repeated = button->repeated;
    if (interaction->kind != SULFUR_UI_INTERACTION_MOVE) {
        sulfur_ui_stop_repeat(button);
        button->repeated = false;
    }
    sulfur_status status = sulfur_ui_press_interact(control, &button->press,
        interaction, repeated, handled);
    if (status == SULFUR_STATUS_SUCCESS && interaction->kind == SULFUR_UI_INTERACTION_BEGIN) {
        status = sulfur_ui_start_repeat(button);
    }
    return status;
}

static sulfur_status button_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    if (source == SULFUR_UI_SOURCE_KEYBOARD && code == control->context->config.bindings.enter) {
        if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
            *handled = true;
            return button_activate(control, source, event->monotonic_ns);
        }
        *handled = event->kind == SULFUR_INPUT_KEY_REPEATED;
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_ui_press_input(control, event, source, code, handled);
}

static void button_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_button *button = (const sulfur_ui_button *)control;
    if (info->name == NULL) {
        info->name = button->content.text;
    }
    info->selected = sulfur_ui_selection_contains(control);
}

static bool button_is_default(const sulfur_ui_control *control)
{
    return ((const sulfur_ui_button *)control)->default_action;
}

static const sulfur_ui_control_ops button_ops = {
    .destroy = button_destroy,
    .release_graphics = button_release_graphics,
    .measure = button_measure, .height_for_width = sulfur_ui_label_height,
    .render = button_render,
    .accessibility = button_accessibility,
    .interact = button_interact,
    .input = button_input,
    .activate = button_activate,
    .is_default = button_is_default,
};
