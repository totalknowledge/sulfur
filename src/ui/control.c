#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"
#include "graphics/graphics_internal.h"
#include <sulfur/graphics_svg.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct ui_label {
    sulfur_ui_control control;
    sulfur_ui_content content;
    sulfur_ui_style style;
    sulfur_ui_layer_skins skins;
} ui_label;

static void label_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_layer_skins_release(control->skins, false);
    sulfur_ui_content_release_texture(control->content);
}

static void label_destroy(sulfur_ui_control *control)
{
    sulfur_ui_layer_skins_release(control->skins, true);
    sulfur_ui_content_release_texture(control->content);
    free(control->content->text);
}

static sulfur_status label_measure(const sulfur_ui_control *control, double *width, double *height)
{
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &(sulfur_ui_visual){.enabled = true}, &values);
    return sulfur_ui_indicator_measure(control, control->content, &(sulfur_ui_indicator){0}, &values, width, height);
}

static sulfur_status label_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    const sulfur_ui_rect bounds = control->bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_visual state = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &state, &values);
    bool drawn = false;
    sulfur_status status = sulfur_ui_layer_skins_draw(control->context, control->skins,
        SULFUR_UI_ARTWORK_BACKGROUND, &state, bounds, target, scale, values.opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        status = sulfur_ui_indicator_draw_surface(bounds, values.radius, 1.0, &values, target);
    }
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_ui_content_draw(control, control->content, bounds, sulfur_ui_control_padding(control), target, scale, &values) :
        status;
}

static void label_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    if (info->name == NULL) {
        info->name = control->content->text;
    }
}

static const sulfur_ui_control_ops label_ops = {
    .destroy = label_destroy,
    .release_graphics = label_release_graphics,
    .measure = label_measure, .height_for_width = sulfur_ui_label_height,
    .render = label_render,
    .accessibility = label_accessibility,
};

sulfur_status sulfur_ui_label_create(sulfur_ui_context *context, sulfur_ui_control **label)
{
    if (label == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *label = NULL;
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ui_label *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_ui_control_register(context, &created->control,
        &label_ops, SULFUR_UI_ROLE_LABEL, (sulfur_ui_rect){0});
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->control.content = &created->content;
    created->control.style = &created->style;
    created->control.skins = &created->skins;
    created->control.artwork_layers = 1U << SULFUR_UI_ARTWORK_BACKGROUND;
    created->content.vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    sulfur_ui_style_init(&created->style, SULFUR_UI_STYLE_FLAT);
    *label = &created->control;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_label_destroy(sulfur_ui_control *label)
{
    if (label != NULL && label->ops == &label_ops) {
        sulfur_ui_control_destroy(label);
    }
}

double sulfur_ui_axis_drag_fraction(double coordinate, double offset, double start, double travel)
{
    return travel > 0.0 ? fmax(0.0, fmin(1.0, (coordinate - offset - start) / travel)) : 0.0;
}

bool sulfur_ui_valid_insets(sulfur_ui_insets insets)
{
    return isfinite(insets.left) && isfinite(insets.top) &&
           isfinite(insets.right) && isfinite(insets.bottom) &&
           insets.left >= 0.0 && insets.top >= 0.0 &&
           insets.right >= 0.0 && insets.bottom >= 0.0;
}

static sulfur_status measure_layout_control(void *object, sulfur_pane_layout_metrics *metrics)
{
    sulfur_ui_control *control = object;
    *metrics = (sulfur_pane_layout_metrics){
        .min_width = control->min_width, .min_height = control->min_height,
        .max_width = control->max_width, .max_height = control->max_height,
        .margin = control->margin, .rtl = control->context->rtl,
        .visible = control->visible || control->context->preview.show_hidden,
    };
    if (control->layout_measure_valid) {
        metrics->width = control->layout_width;
        metrics->height = control->layout_height;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_ui_control_measure(control, &metrics->width, &metrics->height);
    if (status == SULFUR_STATUS_SUCCESS) {
        control->layout_width = metrics->width;
        control->layout_height = metrics->height;
        control->layout_measure_valid = true;
    }
    return status;
}

static sulfur_status height_for_width(void *object, double width, double *height)
{
    sulfur_ui_control *control = object;
    return control->ops->height_for_width == NULL ? SULFUR_STATUS_SUCCESS
        : control->ops->height_for_width(control, width, height);
}

static void place_layout_control(void *object, sulfur_layout_rect bounds, sulfur_ui_control *previous_in_line)
{
    sulfur_ui_control *control = object;
    if (control->role == SULFUR_UI_ROLE_BUTTON) {
        sulfur_ui_button_arrange((sulfur_ui_button *)control, bounds, previous_in_line);
    }
    if (control->bounds.x != bounds.x || control->bounds.y != bounds.y ||
        control->bounds.width != bounds.width || control->bounds.height != bounds.height) {
        control->bounds = (sulfur_ui_rect){bounds.x, bounds.y, bounds.width, bounds.height};
        if (control->ops->bounds_changed != NULL) {
            control->ops->bounds_changed(control);
        }
        sulfur_ui_mark_dirty(control->context);
    }
}

static void attach_layout_control(void *object, sulfur_pane *pane)
{
    sulfur_ui_control *control = object;
    if (control->layout_parent != NULL) {
        --control->context->layout_control_count;
    }
    if (pane != NULL) {
        ++control->context->layout_control_count;
    }
    control->layout_parent = pane;
    if (control->role == SULFUR_UI_ROLE_BUTTON) {
        sulfur_ui_button *button = (sulfur_ui_button *)control;
        button->joined_before = false;
        button->joined_after = false;
    }
    control->layout_measure_valid = false;
    sulfur_ui_mark_dirty(control->context);
}

static bool allows_layout_parent(const void *object, const sulfur_pane *parent)
{
    return sulfur_ui_selection_scope_allows(object, sulfur_ui_pane_modal(parent));
}

static void layout_location_changed(void *object)
{
    sulfur_ui_control_location_changed(object);
}

static void layout_changed(void *object, bool notify)
{
    sulfur_ui_pane_changed(((sulfur_ui_control *)object)->context, notify);
}

sulfur_status sulfur_pane_insert_control(sulfur_pane *pane, sulfur_ui_control *control,
    size_t position, const sulfur_layout_item *item)
{
    if (pane == NULL || control == NULL || control->destroying || item == NULL ||
        (control->decoration_host != NULL && control->layout_parent != pane) ||
        !allows_layout_parent(control, pane)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_window *window = sulfur_pane_get_window(pane);
    if (window != NULL) {
        sulfur_window_information info;
        sulfur_status status = sulfur_window_get_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (control->context->config.window_id != 0U && control->context->config.window_id != info.id) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    static const sulfur_pane_control_ops ops = {
        .measure = measure_layout_control, .height_for_width = height_for_width,
        .arrange = place_layout_control, .attach = attach_layout_control,
        .allows_parent = allows_layout_parent, .location_changed = layout_location_changed,
        .changed = layout_changed,
    };
    ++control->context->operation_depth;
    sulfur_status status = sulfur_pane_insert_control_internal(pane, control->layout_parent,
        control, &ops, position, item);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (control->modal != NULL) {
            (void)sulfur_ui_modal_remove_control(control->modal, control);
        }
        sulfur_ui_control_location_changed(control);
    }
    --control->context->operation_depth;
    sulfur_ui_notify_dirty(control->context);
    return status;
}

sulfur_pane *sulfur_ui_control_get_pane(const sulfur_ui_control *control)
{
    return control != NULL ? control->layout_parent : NULL;
}

sulfur_status sulfur_ui_control_set_layout_border(sulfur_ui_control *control,
    sulfur_ui_insets border, sulfur_graphics_color color)
{
    if (control == NULL || !sulfur_ui_valid_insets(border) ||
        !(color.red >= 0 && color.red <= 1 && color.green >= 0 && color.green <= 1 &&
          color.blue >= 0 && color.blue <= 1 && color.alpha >= 0 && color.alpha <= 1)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->layout_border = border;
    control->layout_border_color = color;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_insets sulfur_ui_control_padding(const sulfur_ui_control *control)
{
    sulfur_ui_insets p = control->padding, b = control->layout_border;
    return (sulfur_ui_insets){p.left + b.left, p.top + b.top, p.right + b.right, p.bottom + b.bottom};
}

sulfur_status sulfur_ui_render_control(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    if (control->decoration_host != NULL && sulfur_pane_decoration_recorded(control->decoration_host, target)) {
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_ui_render_control_offset(control, target, scale, 0.0, 0.0);
}

static sulfur_layout_rect control_clip(const sulfur_ui_control *control)
{
    sulfur_layout_rect clip = control->decoration_outside_content ? sulfur_pane_decoration_clip(control->decoration_host)
        : sulfur_pane_layout_clip(control->layout_parent, true);
    if (control->viewport_owner != NULL) {
        sulfur_layout_rect parent = control_clip(control->viewport_owner);
        double x = fmax(clip.x, parent.x), y = fmax(clip.y, parent.y);
        clip = (sulfur_layout_rect){x, y, fmax(0, fmin(clip.x + clip.width, parent.x + parent.width) - x),
            fmax(0, fmin(clip.y + clip.height, parent.y + parent.height) - y)};
    }
    return clip;
}

static bool control_self_or_owner_hidden(const sulfur_ui_control *control)
{
    for (const sulfur_ui_control *current = control; current != NULL; current = current->viewport_owner) {
        if (!current->visible) {
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_ui_render_control_offset(sulfur_ui_control *control, sulfur_graphics_target *target,
    double scale, double offset_x, double offset_y)
{
    sulfur_ui_modal *modal = sulfur_ui_control_modal(control);
    bool modal_drawing = control->visible && modal != NULL && !modal->open &&
        sulfur_ui_modal_is_drawing(modal) && sulfur_pane_layout_visible(control->layout_parent);
    if ((!sulfur_ui_control_preview_visible(control) && !modal_drawing) ||
        control->ops->render == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_animation_pose pose;
    sulfur_ui_animation_accumulate_control(control, &pose);
    sulfur_ui_animation_draw_state animation_state;
    sulfur_status animated = sulfur_ui_animation_begin_control_draw(target, control, &animation_state);
    if (animated != SULFUR_STATUS_SUCCESS) {
        return animated;
    }
    bool dim_hidden = control->context->preview.show_hidden && target != NULL &&
        control_self_or_owner_hidden(control);
    float hidden_modulate[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (dim_hidden) {
        sulfur_graphics_get_modulation(target, hidden_modulate);
        sulfur_graphics_set_modulation(target,
            hidden_modulate[0], hidden_modulate[1], hidden_modulate[2],
            hidden_modulate[3] * control->context->preview.hidden_opacity);
    }
    if ((control->layout_parent == NULL && control->layout_border_color.alpha <= 0.0f) || pose.rotation != 0.0) {
        sulfur_status drawn = control->ops->render(control, target, scale);
        if (dim_hidden) {
            sulfur_graphics_set_modulation(target,
                hidden_modulate[0], hidden_modulate[1], hidden_modulate[2], hidden_modulate[3]);
        }
        sulfur_status ended = sulfur_ui_animation_end_draw(target, &animation_state);
        return drawn == SULFUR_STATUS_SUCCESS ? ended : drawn;
    }
    float old[4];
    sulfur_status status = sulfur_graphics_get_clip_mapped(target, old, old + 1, old + 2, old + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (dim_hidden) {
            sulfur_graphics_set_modulation(target,
                hidden_modulate[0], hidden_modulate[1], hidden_modulate[2], hidden_modulate[3]);
        }
        (void)sulfur_ui_animation_end_draw(target, &animation_state);
        return status;
    }
    if (control->layout_parent != NULL) {
        sulfur_layout_rect clip = control_clip(control);
        clip.x -= offset_x;
        clip.y -= offset_y;
        double left = fmax(old[0], clip.x), top = fmax(old[1], clip.y);
        double right = fmin(old[0] + old[2], clip.x + clip.width);
        double bottom = fmin(old[1] + old[3], clip.y + clip.height);
        if (right <= left || bottom <= top) {
            if (dim_hidden) {
                sulfur_graphics_set_modulation(target,
                    hidden_modulate[0], hidden_modulate[1], hidden_modulate[2], hidden_modulate[3]);
            }
            (void)sulfur_ui_animation_end_draw(target, &animation_state);
            return SULFUR_STATUS_SUCCESS;
        }
        status = sulfur_graphics_set_clip_mapped(target, (float)left, (float)top, (float)(right - left),
            (float)(bottom - top));
    }
    sulfur_ui_rect bounds = control->bounds;
    control->bounds.x -= offset_x;
    control->bounds.y -= offset_y;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = control->ops->render(control, target, scale);
    }
    sulfur_ui_rect r = control->bounds;
    control->bounds = bounds;
    sulfur_ui_insets b = control->layout_border;
    double left = fmin(r.width, b.left), right = fmin(r.width - left, b.right);
    double top = fmin(r.height, b.top), bottom = fmin(r.height - top, b.bottom);
    const sulfur_ui_rect borders[] = {
        {r.x, r.y, r.width, top}, {r.x, r.y + r.height - bottom, r.width, bottom},
        {r.x, r.y + top, left, r.height - top - bottom},
        {r.x + r.width - right, r.y + top, right, r.height - top - bottom},
    };
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && control->layout_border_color.alpha > 0 &&
        i < sizeof borders / sizeof borders[0]; ++i) {
        sulfur_ui_rect side = borders[i];
        if (side.width > 0.0 && side.height > 0.0) {
            status = sulfur_graphics_fill_rect(target, (float)side.x, (float)side.y,
                (float)side.width, (float)side.height, control->layout_border_color);
        }
    }
    if (dim_hidden) {
        sulfur_graphics_set_modulation(target,
            hidden_modulate[0], hidden_modulate[1], hidden_modulate[2], hidden_modulate[3]);
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, old[0], old[1], old[2], old[3]);
    sulfur_status ended = sulfur_ui_animation_end_draw(target, &animation_state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restored;
    }
    return status == SULFUR_STATUS_SUCCESS ? ended : status;
}

void sulfur_ui_control_redraw(sulfur_ui_control *control)
{
    for (sulfur_pane *pane = control->layout_parent; pane != NULL; pane = pane->parent) {
        (void)sulfur_pane_invalidate(pane);
    }
    sulfur_ui_mark_dirty(control->context);
}

bool sulfur_ui_control_visible(const sulfur_ui_control *control)
{
    const sulfur_ui_modal *modal = sulfur_ui_control_modal(control);
    return control->visible && (modal == NULL || modal->open) &&
        sulfur_pane_layout_visible(control->layout_parent) &&
        (control->viewport_owner == NULL || sulfur_ui_control_visible(control->viewport_owner));
}

bool sulfur_ui_control_preview_visible(const sulfur_ui_control *control)
{
    const sulfur_ui_modal *modal = sulfur_ui_control_modal(control);
    bool self_visible = control->visible || control->context->preview.show_hidden;
    return self_visible && (modal == NULL || modal->open) &&
        sulfur_pane_layout_visible(control->layout_parent) &&
        (control->viewport_owner == NULL || sulfur_ui_control_preview_visible(control->viewport_owner));
}

void sulfur_ui_control_invalidate(sulfur_ui_control *control)
{
    if (control->layout_parent != NULL) {
        control->layout_measure_valid = false;
        sulfur_pane_layout_dirty(control->layout_parent);
    }
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
}

void sulfur_ui_control_release_graphics(sulfur_ui_control *control)
{
    sulfur_image_destroy(control->hit_mask);
    control->hit_mask = NULL;
    if (control->ops->release_graphics != NULL) {
        control->ops->release_graphics(control);
    }
}

sulfur_ui_visual sulfur_ui_control_visual(const sulfur_ui_control *control,
    bool pressed, bool selected)
{
    if (control->visual_state_override_enabled) {
        switch (control->visual_state_override) {
        case SULFUR_UI_VISUAL_NORMAL:
            return (sulfur_ui_visual){.enabled = true};
        case SULFUR_UI_VISUAL_SELECTED:
            return (sulfur_ui_visual){.enabled = true, .selected = true};
        case SULFUR_UI_VISUAL_HOVERED:
            return (sulfur_ui_visual){.enabled = true, .hovered = true};
        case SULFUR_UI_VISUAL_PRESSED:
            return (sulfur_ui_visual){.enabled = true, .pressed = true};
        case SULFUR_UI_VISUAL_DISABLED:
            return (sulfur_ui_visual){.enabled = false};
        case SULFUR_UI_VISUAL_SELECTED_HOVERED:
            return (sulfur_ui_visual){.enabled = true, .selected = true, .hovered = true};
        case SULFUR_UI_VISUAL_SELECTED_PRESSED:
            return (sulfur_ui_visual){.enabled = true, .selected = true, .pressed = true};
        case SULFUR_UI_VISUAL_FOCUS:
            return (sulfur_ui_visual){.enabled = true, .focus_visible = true};
        case SULFUR_UI_VISUAL_STATE_COUNT:
            break;
        }
    }
    return (sulfur_ui_visual){
        .enabled = control->enabled,
        .hovered = control->context->hovered == control,
        .pressed = pressed,
        .selected = selected,
        .focus_visible = control->focus_visible,
    };
}

sulfur_status sulfur_ui_control_set_visual_state_override(sulfur_ui_control *control,
    bool enabled, sulfur_ui_visual_state state)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (enabled && (state < SULFUR_UI_VISUAL_NORMAL || state >= SULFUR_UI_VISUAL_STATE_COUNT)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_visual_state next_state = enabled ? state : SULFUR_UI_VISUAL_NORMAL;
    if (control->visual_state_override_enabled == enabled &&
        control->visual_state_override == next_state) {
        return SULFUR_STATUS_SUCCESS;
    }
    control->visual_state_override_enabled = enabled;
    control->visual_state_override = next_state;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_get_visual_state_override(const sulfur_ui_control *control,
    bool *enabled, sulfur_ui_visual_state *state)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (enabled != NULL) {
        *enabled = control->visual_state_override_enabled;
    }
    if (state != NULL) {
        *state = control->visual_state_override;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_activate(sulfur_ui_control *control)
{
    if (control == NULL || control->ops->activate == NULL || control->destroying || !control->enabled) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    sulfur_status status = control->ops->activate(control, SULFUR_UI_SOURCE_PROGRAMMATIC,
        sulfur_ui_monotonic_ns());
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_control_measure(const sulfur_ui_control *control,
    double *width, double *height)
{
    if (control == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double preferred_width = control->bounds.width;
    double preferred_height = control->bounds.height;
    if (control->ops->measure != NULL) {
        sulfur_status status = control->ops->measure(control, &preferred_width, &preferred_height);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *width = fmax(preferred_width, control->min_width);
    *height = fmax(preferred_height, control->min_height);
    if (control->max_width > 0.0) {
        *width = fmin(*width, control->max_width);
    }
    if (control->max_height > 0.0) {
        *height = fmin(*height, control->max_height);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_press_interact(sulfur_ui_control *control, sulfur_ui_press *press,
    const sulfur_ui_interaction *interaction, bool repeated, bool *handled)
{
    sulfur_ui_context *context = control->context;
    sulfur_ui_activation_source source = interaction->source;
    uint64_t timestamp = interaction->timestamp;
    *handled = true;
    if (interaction->kind == SULFUR_UI_INTERACTION_BEGIN) {
        *press = (sulfur_ui_press){.pressed = true, .armed = true};
        sulfur_ui_control_redraw(control);
        return sulfur_ui_queue(context, control, SULFUR_UI_PRESSED, source, timestamp);
    }
    bool inside = source == SULFUR_UI_SOURCE_KEYBOARD || source == SULFUR_UI_SOURCE_CONTROLLER;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!inside && (interaction->kind == SULFUR_UI_INTERACTION_MOVE ||
                    interaction->kind == SULFUR_UI_INTERACTION_RELEASE)) {
        status = sulfur_ui_hit_control(control, interaction->x - control->bounds.x,
            interaction->y - control->bounds.y, false, false, &inside);
        if (control->destroying || !press->pressed) {
            *handled = false;
            return status;
        }
    }
    if (interaction->kind == SULFUR_UI_INTERACTION_MOVE) {
        if (status == SULFUR_STATUS_SUCCESS && press->armed != inside) {
            press->armed = inside;
            sulfur_ui_control_redraw(control);
        }
        return status;
    }
    bool complete = interaction->kind == SULFUR_UI_INTERACTION_RELEASE && press->armed && inside;
    *press = (sulfur_ui_press){0};
    sulfur_ui_control_redraw(control);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (interaction->kind == SULFUR_UI_INTERACTION_RELEASE ||
        interaction->kind == SULFUR_UI_INTERACTION_CONTACT_CANCEL) {
        status = sulfur_ui_queue(context, control, SULFUR_UI_RELEASED, source, timestamp);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (!complete) {
        return sulfur_ui_queue(context, control, SULFUR_UI_CANCELLED, source, timestamp);
    }
    return repeated ? SULFUR_STATUS_SUCCESS : control->ops->activate(control, source, timestamp);
}

sulfur_status sulfur_ui_press_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_context *context = control->context;
    const sulfur_ui_input_bindings *bindings = &context->config.bindings;
    bool controller = source == SULFUR_UI_SOURCE_CONTROLLER && code != 0U &&
        code == bindings->controller_activate;
    bool keyboard = source == SULFUR_UI_SOURCE_KEYBOARD &&
        (code == bindings->space || (control->binary != NULL && code == bindings->enter));
    if (!controller && !keyboard) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool pressed = event->kind == (controller ? SULFUR_INPUT_BUTTON_PRESSED : SULFUR_INPUT_KEY_PRESSED);
    bool released = event->kind == (controller ? SULFUR_INPUT_BUTTON_RELEASED : SULFUR_INPUT_KEY_RELEASED);
    if (controller && control->binary == NULL) {
        if (pressed) {
            *handled = true;
            return control->ops->activate(control, source, event->monotonic_ns);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_interaction interaction = {.source = source, .timestamp = event->monotonic_ns};
    if (pressed && context->keyboard_active == NULL && context->capture != control) {
        context->keyboard_active = control;
        context->keyboard_device = event->device_id;
        context->keyboard_window = event->window_id;
        context->keyboard_code = code;
        context->keyboard_source = source;
        sulfur_status status = control->ops->interact(control, &interaction, handled);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_ui_control_cancel(control, interaction.timestamp);
        }
        return status;
    }
    if (context->keyboard_active != control || context->keyboard_device != event->device_id ||
        context->keyboard_window != event->window_id || context->keyboard_code != code ||
        context->keyboard_source != source) {
        if (control->binary != NULL && keyboard && pressed) {
            *handled = true;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (released) {
        context->keyboard_active = NULL;
        interaction.kind = SULFUR_UI_INTERACTION_RELEASE;
        return control->ops->interact(control, &interaction, handled);
    }
    *handled = pressed || event->kind == SULFUR_INPUT_KEY_REPEATED;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_ui_control_id(const sulfur_ui_control *control)
{
    return control == NULL ? 0U : control->id;
}

sulfur_status sulfur_ui_control_set_bounds(sulfur_ui_control *control,
                                            sulfur_ui_rect bounds)
{
    if (control == NULL || !isfinite(bounds.x) || !isfinite(bounds.y) ||
        !isfinite(bounds.width) || !isfinite(bounds.height) ||
        bounds.width < 0.0 || bounds.height < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bounds.width == 0.0 || bounds.height == 0.0) {
        double preferred_width = 0.0;
        double preferred_height = 0.0;
        sulfur_status status = sulfur_ui_control_measure(control,
            &preferred_width, &preferred_height);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (bounds.width == 0.0) bounds.width = preferred_width;
        if (bounds.height == 0.0) bounds.height = preferred_height;
    }
    if (bounds.width < control->min_width || bounds.height < control->min_height ||
        (control->max_width > 0.0 && bounds.width > control->max_width) ||
        (control->max_height > 0.0 && bounds.height > control->max_height)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (memcmp(&control->bounds, &bounds, sizeof(bounds)) == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool resized = control->bounds.width != bounds.width ||
                   control->bounds.height != bounds.height;
    control->bounds = bounds;
    if (control->ops->bounds_changed != NULL) {
        control->ops->bounds_changed(control);
    }
    if (resized) {
        sulfur_image_destroy(control->hit_mask);
        control->hit_mask = NULL;
        control->hit_mask_width = 0U;
        control->hit_mask_height = 0U;
    }
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_get_bounds(const sulfur_ui_control *control,
                                            sulfur_ui_rect *bounds)
{
    if (control == NULL || bounds == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (control->layout_parent != NULL) {
        sulfur_status status = sulfur_pane_resolve_layout(control->layout_parent);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *bounds = control->bounds;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_size_limits(sulfur_ui_control *control,
    double min_width, double min_height, double max_width, double max_height)
{
    if (control == NULL || !isfinite(min_width) || !isfinite(min_height) ||
        !isfinite(max_width) || !isfinite(max_height) || min_width < 0.0 ||
        min_height < 0.0 || max_width < 0.0 || max_height < 0.0 ||
        (max_width > 0.0 && max_width < min_width) ||
        (max_height > 0.0 && max_height < min_height)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->min_width = min_width;
    control->min_height = min_height;
    control->max_width = max_width;
    control->max_height = max_height;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status stop_input(sulfur_ui_control *control, bool drop_focus)
{
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_control_cancel(control, 0U);
    if (context->hovered == control) {
        context->hovered = NULL;
        sulfur_status left = sulfur_ui_queue(context, control, SULFUR_UI_POINTER_LEAVE,
            SULFUR_UI_SOURCE_POINTER, 0U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = left;
        }
    }
    if (drop_focus && control->focused) {
        sulfur_status unfocused = sulfur_ui_focus_control(context, NULL, false);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = unfocused;
        }
    }
    --context->operation_depth;
    return status;
}

sulfur_status sulfur_ui_control_set_visible(sulfur_ui_control *control, bool visible)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->visible == visible) {
        return SULFUR_STATUS_SUCCESS;
    }
    control->visible = visible;
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    if (!visible && control->ops->hidden != NULL) {
        control->ops->hidden(control);
    }
    sulfur_status status = visible ? SULFUR_STATUS_SUCCESS : stop_input(control, true);
    --context->operation_depth;
    sulfur_ui_control_invalidate(control);
    return status;
}

sulfur_status sulfur_ui_control_set_enabled(sulfur_ui_control *control, bool enabled)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->enabled == enabled) {
        return SULFUR_STATUS_SUCCESS;
    }
    control->enabled = enabled;
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    if (!enabled && control->ops->disabled != NULL) {
        control->ops->disabled(control);
    }
    sulfur_status status = enabled ? SULFUR_STATUS_SUCCESS : stop_input(control, true);
    --context->operation_depth;
    sulfur_ui_control_invalidate(control);
    return status;
}

sulfur_status sulfur_ui_control_set_focusable(sulfur_ui_control *control, bool focusable)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->focusable = focusable;
    if (!focusable && control->focused) {
        return sulfur_ui_focus_control(control->context, NULL, false);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_stacking(sulfur_ui_control *control, int32_t stacking)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->stacking != stacking) {
        control->stacking = stacking;
        sulfur_ui_resort(control->context);
        sulfur_ui_control_invalidate(control);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_navigation_order(sulfur_ui_control *control, int32_t order)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->navigation_order = order;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_hit_testable(sulfur_ui_control *control, bool hit_testable)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->hit_testable == hit_testable) {
        return SULFUR_STATUS_SUCCESS;
    }
    control->hit_testable = hit_testable;
    sulfur_ui_context *context = control->context;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!hit_testable) {
        if (context->capture == control) {
            ++context->operation_depth;
            status = sulfur_ui_control_cancel(control, 0U);
            --context->operation_depth;
        }
        if (context->hovered == control) {
            context->hovered = NULL;
            sulfur_status left = sulfur_ui_queue(context, control, SULFUR_UI_POINTER_LEAVE,
                SULFUR_UI_SOURCE_POINTER, 0U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = left;
            }
        }
    }
    sulfur_ui_control_invalidate(control);
    return status;
}

sulfur_status sulfur_ui_control_set_accepts_input(sulfur_ui_control *control, bool accepts_input)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->accepts_input == accepts_input) {
        return SULFUR_STATUS_SUCCESS;
    }
    control->accepts_input = accepts_input;
    sulfur_status status = accepts_input ? SULFUR_STATUS_SUCCESS : stop_input(control, true);
    sulfur_ui_control_invalidate(control);
    return status;
}

sulfur_status sulfur_ui_control_set_padding(sulfur_ui_control *control,
                                             sulfur_ui_insets padding)
{
    if (control == NULL || !sulfur_ui_valid_insets(padding)) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->padding = padding;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_margin(sulfur_ui_control *control,
                                            sulfur_ui_insets margin)
{
    if (control == NULL || !sulfur_ui_valid_insets(margin)) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->margin = margin;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_accessibility(sulfur_ui_control *control,
    const char *name, const char *description)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    char *new_name = name == NULL ? NULL : strdup(name);
    char *new_description = description == NULL ? NULL : strdup(description);
    if ((name != NULL && new_name == NULL) ||
        (description != NULL && new_description == NULL)) {
        free(new_name);
        free(new_description);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    free(control->accessible_name);
    free(control->description);
    control->accessible_name = new_name;
    control->description = new_description;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_get_accessibility(const sulfur_ui_control *control,
                                                   sulfur_ui_accessibility *info)
{
    if (control == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *info = (sulfur_ui_accessibility){
        .role = control->role,
        .name = control->accessible_name,
        .description = control->description,
        .bounds = control->bounds,
        .enabled = control->enabled,
        .visible = sulfur_ui_control_visible(control),
        .focused = control->focused,
        .group_id = sulfur_ui_selection_group_id(control->selection_group),
        .group_size = sulfur_ui_selection_group_count(control->selection_group),
        .position_in_group = sulfur_ui_selection_position(control),
        .can_activate = control->ops->activate != NULL && control->accepts_input &&
            control->enabled && control->visible,
    };
    if (control->ops->accessibility != NULL) {
        control->ops->accessibility(control, info);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_user_data(sulfur_ui_control *control,
                                               void *user_data)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->user_data = user_data;
    return SULFUR_STATUS_SUCCESS;
}

void *sulfur_ui_control_user_data(const sulfur_ui_control *control)
{
    return control == NULL ? NULL : control->user_data;
}

sulfur_status sulfur_ui_control_set_hit_shape(sulfur_ui_control *control,
    sulfur_ui_hit_shape shape, double radius)
{
    if (control == NULL || shape < SULFUR_UI_HIT_RECTANGLE ||
        shape > SULFUR_UI_HIT_CALLBACK || !isfinite(radius) || radius < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->hit_shape = shape;
    control->hit_radius = radius;
    if (shape != SULFUR_UI_HIT_SVG_ALPHA) {
        sulfur_image_destroy(control->hit_mask);
        control->hit_mask = NULL;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_hit_callback(sulfur_ui_control *control,
    sulfur_ui_hit_callback callback, void *user)
{
    if (control == NULL || callback == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->hit_shape = SULFUR_UI_HIT_CALLBACK;
    control->hit_callback = callback;
    control->hit_user = user;
    sulfur_image_destroy(control->hit_mask);
    control->hit_mask = NULL;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_hit_svg(sulfur_ui_control *control,
    const sulfur_svg *document, const char *element_id, uint8_t alpha_threshold)
{
    if (control == NULL || document == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    char *copy = element_id == NULL ? NULL : strdup(element_id);
    if (element_id != NULL && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    free(control->hit_element_id);
    control->hit_element_id = copy;
    control->hit_svg = document;
    control->hit_threshold = alpha_threshold;
    control->hit_shape = SULFUR_UI_HIT_SVG_ALPHA;
    sulfur_image_destroy(control->hit_mask);
    control->hit_mask = NULL;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_hit_control(sulfur_ui_control *control,
    double local_x, double local_y, bool allow_hidden, bool allow_disabled, bool *inside)
{
    if (control == NULL || inside == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *inside = false;
    sulfur_layout_rect clip = control_clip(control);
    double x = local_x + control->bounds.x, y = local_y + control->bounds.y;
    sulfur_ui_animation_pose pose;
    sulfur_ui_animation_accumulate_control(control, &pose);
    if ((pose.clip.left != 0.0 || pose.clip.right != 0.0 || pose.clip.top != 0.0 ||
            pose.clip.bottom != 0.0) &&
        (x < control->bounds.x + pose.clip.left - control->hit_slop_x ||
            y < control->bounds.y + pose.clip.top - control->hit_slop_y ||
            x >= control->bounds.x + control->bounds.width - pose.clip.right + control->hit_slop_x ||
            y >= control->bounds.y + control->bounds.height - pose.clip.bottom + control->hit_slop_y)) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool visible = allow_hidden ? sulfur_ui_control_preview_visible(control)
        : sulfur_ui_control_visible(control);
    if (!visible ||
        (!allow_disabled && control->viewport_owner != NULL && !control->viewport_owner->enabled) ||
        x < clip.x || y < clip.y ||
        x >= clip.x + clip.width || y >= clip.y + clip.height) {
        return SULFUR_STATUS_SUCCESS;
    }
    double width = control->bounds.width;
    double height = control->bounds.height;
    if ((!allow_hidden && !control->visible) || (!allow_disabled && !control->enabled) ||
        !control->hit_testable || local_x < -control->hit_slop_x ||
        local_y < -control->hit_slop_y || local_x >= width + control->hit_slop_x ||
        local_y >= height + control->hit_slop_y) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (control->hit_shape == SULFUR_UI_HIT_RECTANGLE) {
        *inside = true;
    } else if (control->hit_shape == SULFUR_UI_HIT_ELLIPSE) {
        double x = (local_x - width * 0.5) / (width * 0.5);
        double y = (local_y - height * 0.5) / (height * 0.5);
        *inside = x * x + y * y <= 1.0;
    } else if (control->hit_shape == SULFUR_UI_HIT_ROUNDED) {
        double radius = fmin(control->hit_radius, fmin(width, height) * 0.5);
        double closest_x = fmax(radius, fmin(local_x, width - radius));
        double closest_y = fmax(radius, fmin(local_y, height - radius));
        double dx = local_x - closest_x;
        double dy = local_y - closest_y;
        *inside = dx * dx + dy * dy <= radius * radius;
    } else if (control->hit_shape == SULFUR_UI_HIT_CALLBACK) {
        bool hit = control->hit_callback(control, local_x, local_y, control->hit_user);
        *inside = hit && !control->destroying &&
            (allow_hidden || control->visible) &&
            (allow_disabled || control->enabled) &&
            control->hit_testable;
    } else if (control->hit_shape == SULFUR_UI_HIT_SVG_ALPHA) {
        if (control->context->config.graphics == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (control->hit_threshold == UINT8_MAX) {
            return SULFUR_STATUS_SUCCESS;
        }
        double scale = control->context->render_scale;
        if (scale == 0.0) {
            scale = 1.0;
        }
        double pixels_wide = ceil(width * scale);
        double pixels_high = ceil(height * scale);
        if (pixels_wide > UINT32_MAX || pixels_high > UINT32_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        uint32_t raster_width = (uint32_t)pixels_wide;
        uint32_t raster_height = (uint32_t)pixels_high;
        uint64_t revision = sulfur_svg_revision(control->hit_svg);
        if (control->hit_mask == NULL || control->hit_mask_revision != revision ||
            control->hit_mask_width != raster_width || control->hit_mask_height != raster_height) {
            const sulfur_svg_raster_options options = {
                .width = raster_width, .height = raster_height,
                .element_id = control->hit_element_id, .element_mode = SULFUR_SVG_ELEMENT_LAYER,
            };
            sulfur_image *mask = NULL;
            sulfur_status status = sulfur_graphics_svg_rasterize(
                control->context->config.graphics, control->hit_svg, &options, &mask);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            sulfur_image_destroy(control->hit_mask);
            control->hit_mask = mask;
            control->hit_mask_width = raster_width;
            control->hit_mask_height = raster_height;
            control->hit_mask_revision = revision;
        }
        uint32_t px = (uint32_t)fmin(raster_width - 1U, local_x / width * raster_width);
        uint32_t py = (uint32_t)fmin(raster_height - 1U, local_y / height * raster_height);
        return sulfur_image_alpha_hit_test(control->hit_mask, px, py, control->hit_threshold, inside);
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_skin_release_texture(sulfur_ui_skin *skin)
{
    sulfur_graphics_texture_release(skin->texture);
    skin->texture = NULL;
}

void sulfur_ui_skin_release(sulfur_ui_skin *skin)
{
    sulfur_ui_skin_release_texture(skin);
    sulfur_svg_destroy(skin->owned_document);
    sulfur_visual_destroy(skin->owned_visual);
    free(skin->element_id);
    *skin = (sulfur_ui_skin){0};
}

sulfur_status sulfur_ui_skin_replace_artwork(sulfur_ui_context *context, sulfur_ui_skin *skin,
    sulfur_ui_skin replacement, const char *element_id)
{
    if (context == NULL || skin == NULL || replacement.sizing < SULFUR_UI_SKIN_STRETCH ||
        replacement.sizing > SULFUR_UI_SKIN_NINE_SLICE || !sulfur_ui_valid_insets(replacement.nine_slice) ||
        (replacement.image != NULL && element_id != NULL)) {
        sulfur_ui_skin_release(&replacement);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    replacement.element_id = element_id == NULL ? NULL : strdup(element_id);
    if (element_id != NULL && replacement.element_id == NULL) {
        sulfur_ui_skin_release(&replacement);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_skin_release(skin);
    *skin = replacement;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_skin_replace(sulfur_ui_context *context, sulfur_ui_skin *skin,
    const sulfur_svg *document, sulfur_svg *owned, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    return sulfur_ui_skin_replace_artwork(context, skin, (sulfur_ui_skin){
        .document = document, .owned_document = owned, .sizing = sizing, .nine_slice = nine_slice,
    }, element_id);
}

static sulfur_status ensure_quad(sulfur_ui_context *context)
{
    if (context->quad != NULL) return SULFUR_STATUS_SUCCESS;
    const float positions[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(context->config.graphics,
        &desc, &context->quad);
}

static sulfur_status draw_texture(sulfur_ui_context *context,
    sulfur_graphics_target *target, sulfur_graphics_texture *texture,
    const sulfur_graphics_image_region *region, sulfur_graphics_filter filter,
    double x, double y, double width, double height, sulfur_graphics_color tint)
{
    if (width <= 0.0 || height <= 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = ensure_quad(context);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mat4f previous;
    status = sulfur_graphics_get_mapping(target, &previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mat4f mapping = sulfur_transform_compose_f32(previous, sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){(float)x, (float)y, 0.0f}),
        sulfur_transform_scale_f32((sulfur_vec3f){(float)width, (float)height, 1.0f})));
    status = sulfur_graphics_set_mapping(target, mapping);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, context->quad, texture,
            region, filter, tint);
    }
    sulfur_status restore = sulfur_graphics_set_mapping(target, previous);
    return status == SULFUR_STATUS_SUCCESS ? restore : status;
}

sulfur_ui_skin *sulfur_ui_skin_active(const sulfur_ui_visual *state,
    sulfur_ui_skin *slots)
{
    sulfur_ui_skin *skin = NULL;
    if (!state->enabled) {
        skin = &slots[SULFUR_UI_VISUAL_DISABLED];
    } else if (state->selected && state->pressed) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED_PRESSED];
    } else if (state->selected && state->hovered) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED_HOVERED];
    }
    if (skin == NULL || skin->document == NULL) {
        if (state->pressed) skin = &slots[SULFUR_UI_VISUAL_PRESSED];
        else if (state->hovered) skin = &slots[SULFUR_UI_VISUAL_HOVERED];
    }
    if ((skin == NULL || skin->document == NULL) && state->selected) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED];
    }
    if (skin == NULL || skin->document == NULL) {
        skin = &slots[SULFUR_UI_VISUAL_NORMAL];
    }
    return skin->document == NULL ? NULL : skin;
}

static sulfur_status ensure_skin_texture(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, double scale,
    double *draw_width, double *draw_height)
{
    const bool raster_artwork = skin->image != NULL;
    double intrinsic_width = 0.0, intrinsic_height = 0.0;
    double aspect = bounds.width / bounds.height;
    sulfur_status status;
    sulfur_image_information raster = {0};
    if (raster_artwork) {
        status = sulfur_image_get_information(skin->image, &raster);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        intrinsic_width = raster.width;
        intrinsic_height = raster.height;
        aspect = intrinsic_width / intrinsic_height;
    } else {
        sulfur_svg_information info = {0};
        status = sulfur_svg_get_information(skin->document, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (info.has_aspect_ratio) {
            aspect = info.aspect_ratio;
        }
        if (info.has_intrinsic_pixels) {
            intrinsic_width = info.intrinsic_pixel_width;
            intrinsic_height = info.intrinsic_pixel_height;
        }
    }
    *draw_width = bounds.width;
    *draw_height = bounds.height;
    if ((skin->sizing == SULFUR_UI_SKIN_CONTAIN ||
         skin->sizing == SULFUR_UI_SKIN_COVER) && aspect > 0.0) {
        double current = bounds.width / bounds.height;
        bool constrain_width = skin->sizing == SULFUR_UI_SKIN_CONTAIN
            ? aspect > current : aspect < current;
        if (constrain_width) *draw_height = bounds.width / aspect;
        else *draw_width = bounds.height * aspect;
    } else if (skin->sizing == SULFUR_UI_SKIN_NATURAL ||
               skin->sizing == SULFUR_UI_SKIN_NINE_SLICE) {
        if (intrinsic_width <= 0.0 || intrinsic_height <= 0.0) return SULFUR_STATUS_INVALID_RANGE;
        *draw_width = intrinsic_width;
        *draw_height = intrinsic_height;
    }
    double width = raster_artwork ? raster.width : ceil(*draw_width * scale);
    double height = raster_artwork ? raster.height : ceil(*draw_height * scale);
    if (width < 1.0 || height < 1.0 || width > UINT32_MAX || height > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t revision = raster_artwork ? 0U : sulfur_svg_revision(skin->document);
    uint32_t raster_width = (uint32_t)width;
    uint32_t raster_height = (uint32_t)height;
    if (skin->texture != NULL && skin->raster_width == raster_width &&
        skin->raster_height == raster_height && (raster_artwork || skin->scale == scale) &&
        skin->revision == revision) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_texture *texture = NULL;
    if (raster_artwork) {
        status = sulfur_graphics_texture_create_from_image(context->config.graphics, skin->image, &texture);
    } else {
        const sulfur_svg_raster_options options = {
            .width = raster_width, .height = raster_height,
            .element_id = skin->element_id,
            .element_mode = SULFUR_SVG_ELEMENT_LAYER,
            .stretch = skin->sizing == SULFUR_UI_SKIN_STRETCH,
        };
        status = sulfur_graphics_texture_create_from_svg_options(
            context->config.graphics, skin->document, &options, &texture);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_texture_release(skin->texture);
    skin->texture = texture;
    skin->raster_width = raster_width;
    skin->raster_height = raster_height;
    skin->scale = scale;
    skin->revision = revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_nine_slice(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    sulfur_graphics_color tint, double scale)
{
    double source_width = skin->raster_width / scale;
    double source_height = skin->raster_height / scale;
    sulfur_ui_insets insets = skin->nine_slice;
    if (insets.left + insets.right > source_width ||
        insets.top + insets.bottom > source_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double left = fmin(insets.left, bounds.width * 0.5);
    double right = fmin(insets.right, bounds.width - left);
    double top = fmin(insets.top, bounds.height * 0.5);
    double bottom = fmin(insets.bottom, bounds.height - top);
    double xs[] = {bounds.x, bounds.x + left,
                   bounds.x + bounds.width - right, bounds.x + bounds.width};
    double ys[] = {bounds.y, bounds.y + top,
                   bounds.y + bounds.height - bottom, bounds.y + bounds.height};
    uint32_t source_left = (uint32_t)lround(insets.left * scale);
    uint32_t source_right = (uint32_t)lround(insets.right * scale);
    uint32_t source_top = (uint32_t)lround(insets.top * scale);
    uint32_t source_bottom = (uint32_t)lround(insets.bottom * scale);
    if ((uint64_t)source_left + source_right > skin->raster_width ||
        (uint64_t)source_top + source_bottom > skin->raster_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t sx[] = {0U, source_left,
        skin->raster_width - source_right, skin->raster_width};
    uint32_t sy[] = {0U, source_top,
        skin->raster_height - source_bottom, skin->raster_height};
    for (size_t row = 0U; row < 3U; ++row) {
        for (size_t column = 0U; column < 3U; ++column) {
            sulfur_graphics_image_region region = {
                .x = sx[column], .y = sy[row],
                .width = sx[column + 1U] - sx[column],
                .height = sy[row + 1U] - sy[row],
            };
            if (region.width == 0U || region.height == 0U) continue;
            sulfur_status status = draw_texture(context, target,
                skin->texture, &region, SULFUR_GRAPHICS_FILTER_LINEAR,
                xs[column], ys[row], xs[column + 1U] - xs[column],
                ys[row + 1U] - ys[row], tint);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_skin_draw(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, sulfur_graphics_color tint)
{
    double width = 0.0;
    double height = 0.0;
    sulfur_status status = ensure_skin_texture(context, skin, bounds, scale,
        &width, &height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (skin->sizing == SULFUR_UI_SKIN_NINE_SLICE) {
        return draw_nine_slice(context, skin, bounds, target, tint, skin->image != NULL ? 1.0 : scale);
    }
    double x = bounds.x + (bounds.width - width) * 0.5;
    double y = bounds.y + (bounds.height - height) * 0.5;
    sulfur_graphics_image_region crop = {0U, 0U,
        skin->raster_width, skin->raster_height};
    const sulfur_graphics_image_region *region = NULL;
    if (skin->sizing == SULFUR_UI_SKIN_COVER) {
        double factor_x = fmin(1.0, bounds.width / width);
        double factor_y = fmin(1.0, bounds.height / height);
        crop.width = (uint32_t)lround(skin->raster_width * factor_x);
        crop.height = (uint32_t)lround(skin->raster_height * factor_y);
        crop.width = crop.width == 0U ? 1U : crop.width;
        crop.height = crop.height == 0U ? 1U : crop.height;
        crop.x = (skin->raster_width - crop.width) / 2U;
        crop.y = (skin->raster_height - crop.height) / 2U;
        x = bounds.x;
        y = bounds.y;
        width = bounds.width;
        height = bounds.height;
        region = &crop;
    }
    return draw_texture(context, target, skin->texture,
        region, SULFUR_GRAPHICS_FILTER_LINEAR, x, y, width, height, tint);
}

void sulfur_ui_content_release_texture(sulfur_ui_content *content)
{
    sulfur_graphics_texture_release(content->cached_icon);
    content->cached_icon = NULL;
}

sulfur_status sulfur_ui_control_set_text(sulfur_ui_control *control, const char *text)
{
    if (control != NULL && control->ops->set_text != NULL) {
        return control->ops->set_text(control, text == NULL ? "" : text);
    }
    return sulfur_ui_content_set_text(control, control == NULL ? NULL : control->content, text);
}

sulfur_status sulfur_ui_control_set_image(sulfur_ui_control *control, sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, double width, double height)
{
    return sulfur_ui_content_set_image(control, control == NULL ? NULL : control->content,
        texture, region, width, height);
}

sulfur_status sulfur_ui_control_set_image_data(sulfur_ui_control *control, const sulfur_image *image)
{
    return sulfur_ui_content_set_image_data(control, control == NULL ? NULL : control->content, image);
}

sulfur_status sulfur_ui_control_set_svg_icon(sulfur_ui_control *control,
    const sulfur_svg *document, double width, double height)
{
    return sulfur_ui_content_set_svg_icon(control, control == NULL ? NULL : control->content,
        document, width, height);
}

sulfur_status sulfur_ui_control_set_content_layout(sulfur_ui_control *control, sulfur_ui_content_layout layout)
{
    return sulfur_ui_content_set_content_layout(control, control == NULL ? NULL : control->content, layout);
}

sulfur_status sulfur_ui_control_set_alignment(sulfur_ui_control *control,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    return sulfur_ui_content_set_alignment(control, control == NULL ? NULL : control->content,
        horizontal, vertical);
}

sulfur_status sulfur_ui_control_set_style(sulfur_ui_control *control, const sulfur_ui_style *style)
{
    if (control == NULL || control->style == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_style_set(control, control->style, style);
}

sulfur_status sulfur_ui_content_set_text(sulfur_ui_control *control, sulfur_ui_content *content, const char *text)
{
    if (content == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (text == content->text || (text != NULL && content->text != NULL && strcmp(text, content->text) == 0)) {
        return SULFUR_STATUS_SUCCESS;
    }
    char *copy = text == NULL ? NULL : strdup(text);
    if (text != NULL && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    free(content->text);
    content->text = copy;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_content_set_image(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height)
{
    if (content == NULL || (texture != NULL && (region.width == 0U ||
        region.height == 0U)) || !isfinite(width) || !isfinite(height) ||
        width < 0.0 || height < 0.0) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_ui_content_release_texture(content);
    content->image_texture = texture;
    content->image_region = region;
    content->image_data = NULL;
    content->icon_svg = NULL;
    content->image_width = texture == NULL ? 0.0 : width;
    content->image_height = texture == NULL ? 0.0 : height;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_content_icon(sulfur_ui_control *control, sulfur_ui_content *content,
    const sulfur_svg *document, const sulfur_image *image, double width, double height)
{
    if (content == NULL || !isfinite(width) || !isfinite(height) ||
        ((document != NULL || image != NULL) && (width <= 0.0 || height <= 0.0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_content_release_texture(content);
    content->image_texture = NULL;
    content->image_data = image;
    content->icon_svg = document;
    content->image_width = document == NULL && image == NULL ? 0.0 : width;
    content->image_height = document == NULL && image == NULL ? 0.0 : height;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_content_set_image_data(sulfur_ui_control *control, sulfur_ui_content *content,
    const sulfur_image *image)
{
    if (content == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_image_information info = {0};
    if (image != NULL) {
        sulfur_status status = sulfur_image_get_information(image, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return set_content_icon(control, content, NULL, image, info.width, info.height);
}

sulfur_status sulfur_ui_content_set_svg_icon(sulfur_ui_control *control, sulfur_ui_content *content,
    const sulfur_svg *document, double width, double height)
{
    return set_content_icon(control, content, document, NULL, width, height);
}

sulfur_status sulfur_ui_control_set_icon(sulfur_ui_control *control,
    const sulfur_visual *visual, double width, double height)
{
    if (control == NULL || control->content == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_svg *document = sulfur_visual_get_svg(visual);
    const sulfur_image *image = sulfur_visual_get_image(visual);
    if (width == 0.0 && height == 0.0) {
        if (document == NULL) {
            return sulfur_ui_content_set_image_data(control, control->content, image);
        }
        sulfur_svg_information info;
        sulfur_status status = sulfur_svg_get_information(document, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!info.has_intrinsic_pixels) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        width = info.intrinsic_pixel_width;
        height = info.intrinsic_pixel_height;
    }
    return set_content_icon(control, control->content, document, image, width, height);
}

sulfur_status sulfur_ui_content_set_content_layout(sulfur_ui_control *control, sulfur_ui_content *content,
                                                    sulfur_ui_content_layout layout)
{
    if (content == NULL || layout < SULFUR_UI_CONTENT_TEXT_ONLY ||
        layout > SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    content->content_layout = layout;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_content_set_alignment(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    if (content == NULL || horizontal < SULFUR_UI_ALIGN_START ||
        horizontal > SULFUR_UI_ALIGN_END || vertical < SULFUR_UI_ALIGN_START ||
        vertical > SULFUR_UI_ALIGN_END) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    content->horizontal_alignment = horizontal;
    content->vertical_alignment = vertical;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

typedef struct sulfur_ui_content_metrics {
    bool has_text;
    bool has_image;
    bool vertical;
    double text_width;
    double text_height;
    double gap;
    double width;
    double height;
} sulfur_ui_content_metrics;

static sulfur_status content_metrics(const sulfur_ui_control *control,
    const sulfur_ui_content *content, const sulfur_ui_style_values *values,
    bool estimate, sulfur_ui_content_metrics *metrics)
{
    sulfur_ui_content_metrics size = {
        .has_text = content->text != NULL && content->text[0] != '\0' &&
            content->content_layout != SULFUR_UI_CONTENT_IMAGE_ONLY,
        .has_image = content->image_width > 0.0 && content->image_height > 0.0 &&
            content->content_layout != SULFUR_UI_CONTENT_TEXT_ONLY,
        .vertical = content->content_layout == SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT ||
            content->content_layout == SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT,
    };
    if (size.has_text) {
        float measured = 0.0f;
        sulfur_graphics_context *graphics = control->context->config.graphics;
        sulfur_status status = values->font != NULL
            ? sulfur_graphics_font_measure(values->font, content->text,
                (float)values->font_size, &measured)
            : graphics != NULL
                ? sulfur_graphics_text_measure(graphics, content->text,
                    (float)values->font_size, &measured)
                : SULFUR_STATUS_UNSUPPORTED;
        size.text_width = measured;
        if (status == SULFUR_STATUS_UNSUPPORTED && estimate) {
            for (const unsigned char *p = (const unsigned char *)content->text; *p != 0U; ++p) {
                if ((*p & 0xC0U) != 0x80U) {
                    size.text_width += values->font_size * 0.55;
                }
            }
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (size.text_width > 0.0 || !estimate) {
            size.text_height = values->font_size * 1.3;
        }
    }
    double image_width = size.has_image ? content->image_width : 0.0;
    double image_height = size.has_image ? content->image_height : 0.0;
    size.gap = size.has_image && size.text_height > 0.0 ? values->gap : 0.0;
    size.width = size.vertical ? fmax(size.text_width, image_width)
        : size.text_width + size.gap + image_width;
    size.height = size.vertical ? size.text_height + size.gap + image_height
        : fmax(size.text_height, image_height);
    *metrics = size;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wrap_label(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_style_values *values, double width, char **lines, size_t *count)
{
    size_t bytes = strlen(content->text);
    if (bytes > (SIZE_MAX - 1) / 2) return SULFUR_STATUS_INVALID_RANGE;
    *lines = malloc(2 * bytes + 1);
    if (!*lines) return SULFUR_STATUS_ALLOCATION_FAILED;
    *count = 1;
    char *out = *lines;
    sulfur_ui_content span = *content;
    for (size_t start = 0; start < bytes;) {
        size_t end = start, space = start;
        while (end < bytes && content->text[end] != '\n') {
            size_t next = next_boundary(content->text, end);
            if (content->text[end] == ' ') space = end;
            if (next < bytes && content->text[next] != ' ' && content->text[next] != '\n') {
                end = next;
                continue;
            }
            span.text = out;
            memcpy(out, content->text + start, next - start);
            out[next - start] = 0;
            sulfur_ui_content_metrics metrics;
            sulfur_status status = content_metrics(control, &span, values, true, &metrics);
            if (status != SULFUR_STATUS_SUCCESS) {
                free(*lines);
                return status;
            }
            if (metrics.width > width) {
                if (space > start) {
                    end = space;
                    break;
                }
                end = start;
                while (end < next) {
                    size_t boundary = next_boundary(content->text, end);
                    char saved = out[boundary - start];
                    out[boundary - start] = 0;
                    status = content_metrics(control, &span, values, true, &metrics);
                    out[boundary - start] = saved;
                    if (status != SULFUR_STATUS_SUCCESS) {
                        free(*lines);
                        return status;
                    }
                    if (end > start && metrics.width > width) break;
                    end = boundary;
                }
                break;
            }
            end = next;
        }
        memcpy(out, content->text + start, end - start);
        out += end - start;
        if (end < bytes) {
            *out++ = '\n';
            ++*count;
            if (content->text[end] == ' ' || content->text[end] == '\n') ++end;
        }
        start = end;
    }
    *out = 0;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_label_height(sulfur_ui_control *control, double width, double *height)
{
    if (!control->content || !control->content->text || !control->style) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &(sulfur_ui_visual){.enabled = true}, &values);
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    width -= padding.left + padding.right + 2 * values.padding_x;
    sulfur_ui_content_metrics size;
    sulfur_status status = content_metrics(control, control->content, &values, true, &size);
    if (status != SULFUR_STATUS_SUCCESS || size.has_image || width <= 0 ||
        (size.width <= width && !strchr(control->content->text, '\n'))) return status;
    char *lines;
    size_t count;
    status = wrap_label(control, control->content, &values, width, &lines, &count);
    if (status == SULFUR_STATUS_SUCCESS) {
        *height = fmax(*height, count * size.text_height + padding.top + padding.bottom + 2 * values.padding_y);
        free(lines);
    }
    return status;
}

sulfur_status sulfur_ui_content_measure(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_style_values *values, double *width, double *height)
{
    sulfur_ui_content_metrics size = {0};
    sulfur_status status = content_metrics(control, content, values, true, &size);
    if (status == SULFUR_STATUS_SUCCESS) {
        *width = size.width;
        *height = size.height;
    }
    return status;
}

static sulfur_status ensure_icon_texture(sulfur_ui_control *control, sulfur_ui_content *content, double scale,
    sulfur_graphics_texture **texture, sulfur_graphics_image_region *region)
{
    *texture = content->image_texture;
    *region = content->image_region;
    if (content->icon_svg == NULL && content->image_data == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t width;
    uint32_t height;
    uint64_t revision = 0U;
    sulfur_status status;
    if (content->icon_svg != NULL) {
        double width_pixels = ceil(content->image_width * scale);
        double height_pixels = ceil(content->image_height * scale);
        if (width_pixels < 1.0 || height_pixels < 1.0 ||
            width_pixels > UINT32_MAX || height_pixels > UINT32_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        width = (uint32_t)width_pixels;
        height = (uint32_t)height_pixels;
        revision = sulfur_svg_revision(content->icon_svg);
    } else {
        sulfur_image_information info = {0};
        status = sulfur_image_get_information(content->image_data, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        width = info.width;
        height = info.height;
    }
    *region = (sulfur_graphics_image_region){0U, 0U, width, height};
    if (content->cached_icon != NULL && content->cached_icon_width == width &&
        content->cached_icon_height == height && content->cached_icon_revision == revision) {
        *texture = content->cached_icon;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_texture *created = NULL;
    if (content->icon_svg != NULL) {
        status = sulfur_graphics_texture_create_from_svg(control->context->config.graphics,
            content->icon_svg, width, height, &created);
    } else {
        status = sulfur_graphics_texture_create_from_image(control->context->config.graphics, content->image_data, &created);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_texture_release(content->cached_icon);
    content->cached_icon = created;
    content->cached_icon_width = width;
    content->cached_icon_height = height;
    content->cached_icon_revision = revision;
    *texture = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_line(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_rect bounds, sulfur_ui_insets padding, sulfur_graphics_target *target, double scale,
    const sulfur_ui_style_values *values)
{
    sulfur_ui_content_metrics size = {0};
    sulfur_status status = content_metrics(control, content, values, false, &size);
    if (status != SULFUR_STATUS_SUCCESS || (!size.has_text && !size.has_image)) {
        return status;
    }
    sulfur_ui_context *context = control->context;
    double inner_x = bounds.x + values->padding_x + (context->rtl ? padding.right : padding.left);
    double inner_y = bounds.y + values->padding_y + padding.top;
    double inner_width = fmax(0.0, bounds.width - 2.0 * values->padding_x -
        padding.left - padding.right);
    double inner_height = fmax(0.0, bounds.height - 2.0 * values->padding_y -
        padding.top - padding.bottom);
    if (!size.has_image) {
        size.width = size.text_width = fmin(size.text_width, inner_width);
    }
    double group_x = inner_x + (inner_width - size.width) *
        (content->horizontal_alignment == SULFUR_UI_ALIGN_START ? 0.0 :
         content->horizontal_alignment == SULFUR_UI_ALIGN_END ? 1.0 : 0.5);
    double group_y = inner_y + (inner_height - size.height) *
        (content->vertical_alignment == SULFUR_UI_ALIGN_START ? 0.0 :
         content->vertical_alignment == SULFUR_UI_ALIGN_END ? 1.0 : 0.5);
    double image_x = group_x;
    double image_y = group_y + (size.height - content->image_height) * 0.5;
    double text_x = group_x;
    double text_y = group_y + (size.height - size.text_height) * 0.5;
    if (size.vertical) {
        image_x = group_x + (size.width - content->image_width) * 0.5;
        text_x = group_x + (size.width - size.text_width) * 0.5;
        if (content->content_layout == SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT) {
            image_y = group_y;
            text_y = group_y + content->image_height + size.gap;
        } else {
            text_y = group_y;
            image_y = group_y + size.text_height + size.gap;
        }
    } else if (size.has_image && size.has_text) {
        if (content->content_layout == SULFUR_UI_CONTENT_IMAGE_AFTER_TEXT) {
            image_x = group_x + size.text_width + size.gap;
        } else {
            text_x = group_x + content->image_width + size.gap;
        }
    }
    if (context->rtl) {
        image_x = 2 * inner_x + inner_width - image_x - content->image_width;
        text_x = 2 * inner_x + inner_width - text_x - size.text_width;
    }
    float previous[4];
    status = sulfur_graphics_get_clip_mapped(target, &previous[0], &previous[1], &previous[2], &previous[3]);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float left = fmaxf((float)bounds.x, previous[0]);
    float top = fmaxf((float)bounds.y, previous[1]);
    float right = fminf((float)(bounds.x + bounds.width), previous[0] + previous[2]);
    float bottom = fminf((float)(bounds.y + bounds.height), previous[1] + previous[3]);
    if (right <= left || bottom <= top) {
        return SULFUR_STATUS_SUCCESS;
    }
    status = sulfur_graphics_set_clip_mapped(target, left, top, right - left, bottom - top);
    if (status == SULFUR_STATUS_SUCCESS && size.has_image) {
        sulfur_graphics_texture *texture = NULL;
        sulfur_graphics_image_region region = {0};
        status = ensure_icon_texture(control, content, scale, &texture, &region);
        if (status == SULFUR_STATUS_SUCCESS && texture != NULL) {
            sulfur_graphics_color tint = values->image_tint;
            tint.alpha *= (float)values->opacity;
            status = draw_texture(context, target, texture, &region,
                SULFUR_GRAPHICS_FILTER_LINEAR, image_x, image_y,
                content->image_width, content->image_height, tint);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && size.has_text) {
        sulfur_graphics_color color = values->text;
        color.alpha *= (float)values->opacity;
        float baseline = sulfur_graphics_text_baseline(context->config.graphics,
            (float)text_y, (float)size.text_height, (float)values->font_size);
        float max_width = (float)fmax(0.0, inner_x + inner_width - text_x);
        sulfur_graphics_text_shadow shadow = values->text_shadow;
        shadow.color.alpha *= (float)values->opacity;
        status = sulfur_graphics_draw_text_shadow(target, values->font, content->text, (float)text_x, baseline,
            (float)values->font_size, max_width, SULFUR_GRAPHICS_TEXT_LEFT, &shadow);
        status = status != SULFUR_STATUS_SUCCESS ? status : values->font == NULL
            ? sulfur_graphics_draw_text(target, content->text, (float)text_x,
                baseline, (float)values->font_size, max_width, color)
            : sulfur_graphics_draw_font_text(target, values->font, content->text,
                (float)text_x, baseline, (float)values->font_size, max_width,
                SULFUR_GRAPHICS_TEXT_LEFT, color);
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target,
        previous[0], previous[1], previous[2], previous[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

sulfur_status sulfur_ui_content_draw(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_rect bounds, sulfur_ui_insets padding, sulfur_graphics_target *target, double scale,
    const sulfur_ui_style_values *values)
{
    double width = bounds.width - padding.left - padding.right - 2 * values->padding_x;
    double height = bounds.height - padding.top - padding.bottom - 2 * values->padding_y;
    double line = values->font_size * 1.3;
    if (width <= 0 || height <= 0) return SULFUR_STATUS_SUCCESS;
    if (!content->text || content->image_width > 0 || height + 0.001 < 2 * line)
        return draw_line(control, content, bounds, padding, target, scale, values);
    char *lines;
    size_t count;
    sulfur_status status = wrap_label(control, content, values, width, &lines, &count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (count == 1) {
        free(lines);
        return draw_line(control, content, bounds, padding, target, scale, values);
    }
    sulfur_ui_style_values row = *values;
    row.padding_y = 0;
    bounds.y += padding.top + values->padding_y + fmax(0, height - count * line) *
        (content->vertical_alignment == SULFUR_UI_ALIGN_START ? 0 :
         content->vertical_alignment == SULFUR_UI_ALIGN_END ? 1 : 0.5);
    padding.top = padding.bottom = 0;
    bounds.height = line;
    sulfur_ui_content span = *content;
    span.text = lines;
    while (span.text && height + 0.001 >= line && status == SULFUR_STATUS_SUCCESS) {
        char *next = strchr(span.text, '\n');
        if (next) *next++ = 0;
        status = draw_line(control, &span, bounds, padding, target, scale, &row);
        bounds.y += line;
        height -= line;
        span.text = next;
    }
    free(lines);
    return status;
}
