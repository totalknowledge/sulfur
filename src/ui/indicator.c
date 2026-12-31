#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

void sulfur_ui_layer_skins_release(sulfur_ui_layer_skins *skins, bool destroy)
{
    for (size_t i = 0U; i < skins->count; ++i) {
        if (destroy) {
            sulfur_ui_skin_release(&skins->entries[i].skin);
        } else {
            sulfur_ui_skin_release_texture(&skins->entries[i].skin);
        }
    }
    if (destroy) {
        free(skins->entries);
        *skins = (sulfur_ui_layer_skins){0};
    }
}

sulfur_ui_layer_skin *sulfur_ui_layer_skin_find(sulfur_ui_layer_skins *skins,
    unsigned layer, unsigned value, unsigned appearance)
{
    for (size_t i = 0U; i < skins->count; ++i) {
        sulfur_ui_layer_skin *entry = &skins->entries[i];
        if (entry->layer == layer && entry->value == value && entry->appearance == appearance) {
            return entry;
        }
    }
    return NULL;
}

static sulfur_status set_layer_skin(sulfur_ui_control *control, sulfur_ui_layer_skins *skins,
    unsigned layer, unsigned value, unsigned appearance, sulfur_ui_skin replacement, const char *element_id)
{
    sulfur_ui_layer_skin *entry = sulfur_ui_layer_skin_find(skins, layer, value, appearance);
    bool added = entry == NULL;
    if (added) {
        if (skins->count == skins->capacity) {
            size_t capacity = skins->capacity == 0U ? 4U : skins->capacity * 2U;
            if (capacity < skins->capacity || capacity > SIZE_MAX / sizeof(*skins->entries)) {
                sulfur_ui_skin_release(&replacement);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_ui_layer_skin *entries = realloc(skins->entries, capacity * sizeof(*entries));
            if (entries == NULL) {
                sulfur_ui_skin_release(&replacement);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            skins->entries = entries;
            skins->capacity = capacity;
        }
        entry = &skins->entries[skins->count++];
        *entry = (sulfur_ui_layer_skin){.layer = layer, .value = value, .appearance = appearance};
    }
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_skin_replace_artwork(context, &entry->skin, replacement, element_id);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_control_redraw(control);
    } else if (added) {
        --skins->count;
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_layer_skin_set(sulfur_ui_control *control, sulfur_ui_layer_skins *skins,
    unsigned layer, unsigned value, unsigned appearance, const sulfur_svg *document,
    sulfur_svg *owned, const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    return set_layer_skin(control, skins, layer, value, appearance, (sulfur_ui_skin){
        .document = document, .owned_document = owned, .sizing = sizing, .nine_slice = nine_slice,
    }, element_id);
}

static sulfur_status set_artwork(sulfur_ui_control *control, const sulfur_ui_artwork *artwork,
    sulfur_ui_skin replacement)
{
    if (control == NULL || control->skins == NULL || artwork == NULL ||
        (replacement.document == NULL && replacement.image == NULL) ||
        artwork->layer < SULFUR_UI_ARTWORK_BACKGROUND || artwork->layer > SULFUR_UI_ARTWORK_INCREMENT ||
        (control->artwork_layers & (1U << artwork->layer)) == 0U ||
        artwork->appearance < SULFUR_UI_ARTWORK_NORMAL || artwork->appearance > SULFUR_UI_ARTWORK_DISABLED) {
        sulfur_ui_skin_release(&replacement);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    replacement.sizing = artwork->sizing;
    replacement.nine_slice = artwork->nine_slice;
    return set_layer_skin(control, control->skins, artwork->layer,
        artwork->selected, artwork->appearance, replacement, artwork->element_id);
}

sulfur_status sulfur_ui_control_set_skin_svg(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const sulfur_svg *document)
{
    return set_artwork(control, artwork, (sulfur_ui_skin){.document = document});
}

static sulfur_status set_visual_skin(sulfur_ui_control *control, const sulfur_ui_artwork *artwork,
    const sulfur_visual *visual, sulfur_visual *owned)
{
    return set_artwork(control, artwork, (sulfur_ui_skin){
        .document = sulfur_visual_get_svg(visual), .image = sulfur_visual_get_image(visual), .owned_visual = owned,
    });
}

sulfur_status sulfur_ui_control_set_skin(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const sulfur_visual *visual)
{
    return set_visual_skin(control, artwork, visual, NULL);
}

sulfur_status sulfur_ui_control_set_skin_memory(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const void *data, size_t byte_count)
{
    sulfur_visual *visual = NULL;
    sulfur_status status = sulfur_visual_load_memory(data, byte_count, NULL, &visual);
    return status == SULFUR_STATUS_SUCCESS ? set_visual_skin(control, artwork, visual, visual) : status;
}

sulfur_status sulfur_ui_control_set_skin_file(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const char *path)
{
    sulfur_visual *visual = NULL;
    sulfur_status status = sulfur_visual_load(path, &visual);
    if (status == SULFUR_STATUS_TRANSFER_FAILED) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return status == SULFUR_STATUS_SUCCESS ? set_visual_skin(control, artwork, visual, visual) : status;
}

sulfur_status sulfur_ui_control_invalidate_skins(sulfur_ui_control *control)
{
    if (control == NULL || control->skins == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_layer_skins_release(control->skins, false);
    sulfur_ui_control_redraw(control);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_layer_skins_draw(sulfur_ui_context *context, sulfur_ui_layer_skins *skins,
    sulfur_ui_artwork_layer layer, const sulfur_ui_visual *visual, sulfur_ui_rect bounds,
    sulfur_graphics_target *target, double scale, double opacity, bool *drawn)
{
    if (drawn != NULL) {
        *drawn = false;
    }
    if (skins == NULL || bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_artwork_appearance appearance = !visual->enabled ? SULFUR_UI_ARTWORK_DISABLED
        : visual->pressed ? SULFUR_UI_ARTWORK_PRESSED
        : visual->hovered ? SULFUR_UI_ARTWORK_HOVERED : SULFUR_UI_ARTWORK_NORMAL;
    sulfur_ui_layer_skin *entry = sulfur_ui_layer_skin_find(skins, layer, visual->selected, appearance);
    if (entry == NULL && appearance != SULFUR_UI_ARTWORK_NORMAL) {
        entry = sulfur_ui_layer_skin_find(skins, layer, visual->selected, SULFUR_UI_ARTWORK_NORMAL);
    }
    if (entry == NULL && visual->selected && layer != SULFUR_UI_ARTWORK_SELECTION_MARK &&
        layer != SULFUR_UI_ARTWORK_TRACK_CONTENT) {
        entry = sulfur_ui_layer_skin_find(skins, layer, false, appearance);
        if (entry == NULL && appearance != SULFUR_UI_ARTWORK_NORMAL) {
            entry = sulfur_ui_layer_skin_find(skins, layer, false, SULFUR_UI_ARTWORK_NORMAL);
        }
    }
    if (entry == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (drawn != NULL) {
        *drawn = true;
    }
    return sulfur_ui_skin_draw(context, &entry->skin, bounds, target, scale,
        (sulfur_graphics_color){1, 1, 1, (float)opacity});
}

sulfur_status sulfur_ui_artwork_draw(sulfur_ui_binary *binary, sulfur_ui_artwork_layer layer,
    const sulfur_ui_visual *visual, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, double opacity, bool *drawn)
{
    return sulfur_ui_layer_skins_draw(binary->control.context, &binary->skins, layer,
        visual, bounds, target, scale, opacity, drawn);
}

sulfur_status sulfur_ui_indicator_measure(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_indicator *indicator, const sulfur_ui_style_values *values, double *width, double *height)
{
    double content_width = 0.0;
    double content_height = 0.0;
    sulfur_status status = sulfur_ui_content_measure(control, content, values, &content_width, &content_height);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double gap = content_width > 0.0 && content_height > 0.0 && indicator->width > 0.0
        ? indicator->gap : 0.0;
    if (indicator->placement <= SULFUR_UI_INDICATOR_TRAILING) {
        *width = indicator->width + gap + content_width;
        *height = fmax(indicator->height, content_height);
    } else {
        *width = fmax(indicator->width, content_width);
        *height = indicator->height + gap + content_height;
    }
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    *width = fmax(values->min_width, *width + 2.0 * values->padding_x + padding.left + padding.right);
    *height = fmax(28.0, fmax(values->min_height,
        *height + 2.0 * values->padding_y + padding.top + padding.bottom));
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_indicator_layout(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_indicator *geometry, const sulfur_ui_style_values *values,
    sulfur_ui_rect *indicator, sulfur_ui_rect *label)
{
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    sulfur_ui_rect bounds = control->bounds;
    double left = values->padding_x + padding.left;
    double top = values->padding_y + padding.top;
    sulfur_ui_rect inner = {bounds.x + left, bounds.y + top,
        fmax(0.0, bounds.width - left - values->padding_x - padding.right),
        fmax(0.0, bounds.height - top - values->padding_y - padding.bottom)};
    bool has_text = content->content_layout != SULFUR_UI_CONTENT_IMAGE_ONLY &&
        content->text != NULL && content->text[0] != '\0';
    bool has_image = content->content_layout != SULFUR_UI_CONTENT_TEXT_ONLY &&
        content->image_width > 0.0 && content->image_height > 0.0;
    double gap = (has_text || has_image) && geometry->width > 0.0 ? geometry->gap : 0.0;
    *indicator = (sulfur_ui_rect){inner.x, inner.y, geometry->width, geometry->height};
    *label = inner;
    switch (geometry->placement) {
    case SULFUR_UI_INDICATOR_LEADING:
        indicator->y += (inner.height - indicator->height) * 0.5;
        label->x += indicator->width + gap;
        label->width = fmax(0.0, label->width - indicator->width - gap);
        break;
    case SULFUR_UI_INDICATOR_TRAILING:
        indicator->x += inner.width - indicator->width;
        indicator->y += (inner.height - indicator->height) * 0.5;
        label->width = fmax(0.0, label->width - indicator->width - gap);
        break;
    case SULFUR_UI_INDICATOR_ABOVE:
        indicator->x += (inner.width - indicator->width) * 0.5;
        label->y += indicator->height + gap;
        label->height = fmax(0.0, label->height - indicator->height - gap);
        break;
    case SULFUR_UI_INDICATOR_BELOW:
        indicator->x += (inner.width - indicator->width) * 0.5;
        indicator->y += inner.height - indicator->height;
        label->height = fmax(0.0, label->height - indicator->height - gap);
        break;
    }
    if (control->context->rtl) {
        indicator->x = 2 * bounds.x + bounds.width - indicator->x - indicator->width;
        label->x = 2 * bounds.x + bounds.width - label->x - label->width;
    }
}

sulfur_status sulfur_ui_indicator_draw_label(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_rect label, const sulfur_ui_style_values *values, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_style_values label_values = *values;
    label_values.padding_x = 0.0;
    label_values.padding_y = 0.0;
    return sulfur_ui_content_draw(control, content, label, (sulfur_ui_insets){0}, target, scale, &label_values);
}

sulfur_status sulfur_ui_indicator_draw_surface(sulfur_ui_rect bounds, double radius, double border_width,
    const sulfur_ui_style_values *values, sulfur_graphics_target *target)
{
    sulfur_graphics_color border = values->border;
    sulfur_graphics_color background = values->background;
    border.alpha *= (float)values->opacity;
    background.alpha *= (float)values->opacity;
    radius = fmin(radius, fmin(bounds.width, bounds.height) * 0.5);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (border_width > 0.0 && border.alpha > 0.0f) {
        status = sulfur_graphics_fill_rounded_rect(target, (float)bounds.x, (float)bounds.y,
            (float)bounds.width, (float)bounds.height, (float)radius, border);
    }
    if (status == SULFUR_STATUS_SUCCESS && bounds.width > 2.0 * border_width &&
        bounds.height > 2.0 * border_width && background.alpha > 0.0f) {
        status = sulfur_graphics_fill_rounded_rect(target,
            (float)(bounds.x + border_width), (float)(bounds.y + border_width),
            (float)(bounds.width - 2.0 * border_width), (float)(bounds.height - 2.0 * border_width),
            (float)fmax(0.0, radius - border_width), background);
    }
    return status;
}

enum { FOCUS_ARC_POINTS = 10 };

static uint32_t focus_contour(float *points, sulfur_ui_rect r, double radius, unsigned rounded)
{
    const double corner_x[4] = {r.x, r.x + r.width, r.x + r.width, r.x};
    const double corner_y[4] = {r.y, r.y, r.y + r.height, r.y + r.height};
    const double sign_x[4] = {1.0, -1.0, -1.0, 1.0};
    const double sign_y[4] = {1.0, 1.0, -1.0, -1.0};
    uint32_t count = 0U;
    for (unsigned corner = 0U; corner < 4U; ++corner) {
        if ((rounded & (1U << corner)) == 0U || radius <= 0.0) {
            points[count * 2U] = (float)corner_x[corner];
            points[count * 2U + 1U] = (float)corner_y[corner];
            ++count;
            continue;
        }
        double center_x = corner_x[corner] + sign_x[corner] * radius;
        double center_y = corner_y[corner] + sign_y[corner] * radius;
        double start = 3.141592653589793 + corner * 1.5707963267948966;
        for (unsigned i = 0U; i < FOCUS_ARC_POINTS; ++i) {
            double angle = start + 1.5707963267948966 * i / (FOCUS_ARC_POINTS - 1U);
            points[count * 2U] = (float)(center_x + radius * cos(angle));
            points[count * 2U + 1U] = (float)(center_y + radius * sin(angle));
            ++count;
        }
    }
    return count;
}

sulfur_status sulfur_ui_draw_focus_ring(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    double radius, double width, unsigned rounded, sulfur_graphics_color color)
{
    if (!(width > 0.0) || color.alpha <= 0.0f || !(bounds.width > 0.0) || !(bounds.height > 0.0)) {
        return SULFUR_STATUS_SUCCESS;
    }
    width = fmin(width, fmin(bounds.width, bounds.height) * 0.5);
    radius = fmax(0.0, fmin(radius, fmin(bounds.width, bounds.height) * 0.5));
    float points[2][4U * FOCUS_ARC_POINTS * 2U];
    sulfur_ui_rect inner = {bounds.x + width, bounds.y + width,
        bounds.width - 2.0 * width, bounds.height - 2.0 * width};
    sulfur_graphics_path_contour contours[2] = {
        {points[0], focus_contour(points[0], bounds, radius, rounded)},
        {points[1], 0U},
    };
    size_t count = 1U;
    if (inner.width > 0.0 && inner.height > 0.0) {
        contours[1].point_count = focus_contour(points[1], inner, fmax(0.0, radius - width), rounded);
        count = 2U;
    }
    return sulfur_graphics_fill_path(target, contours, count, SULFUR_GRAPHICS_FILL_EVEN_ODD, color);
}

sulfur_status sulfur_ui_binary_init(sulfur_ui_context *context, sulfur_ui_binary *binary,
    const sulfur_ui_control_ops *ops, sulfur_ui_role role, sulfur_ui_indicator indicator,
    unsigned artwork_layers)
{
    sulfur_status status = sulfur_ui_control_register(context, &binary->control, ops, role,
        (sulfur_ui_rect){0.0, 0.0, indicator.width + 8.0, fmax(28.0, indicator.height + 8.0)});
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    binary->control.binary = binary;
    binary->control.content = &binary->content;
    binary->control.style = &binary->style;
    binary->control.skins = &binary->skins;
    binary->control.artwork_layers = artwork_layers | (1U << SULFUR_UI_ARTWORK_BACKGROUND) |
        (1U << SULFUR_UI_ARTWORK_OVERLAY) | (1U << SULFUR_UI_ARTWORK_FOCUS);
    binary->content.vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    binary->indicator = indicator;
    sulfur_ui_style_init(&binary->style, SULFUR_UI_STYLE_STANDARD);
    binary->style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_MIN_SIZE | SULFUR_UI_STYLE_BORDER,
        .values = {.padding_x = 4.0, .padding_y = 4.0, .border = {0.48f, 0.49f, 0.51f, 1.0f}},
    };
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_binary_destroy(sulfur_ui_control *control)
{
    sulfur_ui_binary *binary = control->binary;
    sulfur_ui_layer_skins_release(&binary->skins, true);
    sulfur_ui_content_release_texture(&binary->content);
    free(binary->content.text);
}

void sulfur_ui_binary_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_layer_skins_release(&control->binary->skins, false);
    sulfur_ui_content_release_texture(&control->binary->content);
}

sulfur_status sulfur_ui_control_set_indicator_placement(sulfur_ui_control *control,
    sulfur_ui_indicator_placement placement)
{
    if (control == NULL || control->binary == NULL ||
        placement < SULFUR_UI_INDICATOR_LEADING || placement > SULFUR_UI_INDICATOR_BELOW) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->binary->indicator.placement = placement;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_binary_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_binary *binary = control->binary;
    const sulfur_ui_visual state = {.enabled = true};
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, &binary->style, &state, &values);
    return sulfur_ui_indicator_measure(control, &binary->content, &binary->indicator, &values, width, height);
}

sulfur_status sulfur_ui_binary_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    return sulfur_ui_press_interact(control, &control->binary->press, interaction, false, handled);
}

sulfur_status sulfur_ui_binary_render(sulfur_ui_control *control, sulfur_graphics_target *target,
    double scale, bool selected, sulfur_ui_indicator_draw_fn draw_indicator)
{
    if (control->bounds.width <= 0.0 || control->bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_binary *binary = control->binary;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, binary->press.pressed && binary->press.armed,
        selected);
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, &binary->style, &visual, &values);
    sulfur_ui_rect indicator;
    sulfur_ui_rect label;
    sulfur_ui_indicator_layout(control, &binary->content, &binary->indicator, &values, &indicator, &label);
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_BACKGROUND,
        &visual, control->bounds, target, scale, values.opacity, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_indicator(binary, indicator, &visual, &values, target, scale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_indicator_draw_label(control, &binary->content, label, &values, target, scale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_OVERLAY,
            &visual, control->bounds, target, scale, values.opacity, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && visual.focus_visible) {
        bool drawn;
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_FOCUS,
            &visual, control->bounds, target, scale, values.opacity, &drawn);
        double width = values.focus_width;
        if (status == SULFUR_STATUS_SUCCESS && !drawn && width > 0.0 && values.focus.alpha > 0.0f) {
            sulfur_ui_rect ring = {indicator.x - width, indicator.y - width,
                indicator.width + 2.0 * width, indicator.height + 2.0 * width};
            status = sulfur_ui_draw_focus_ring(target, ring, fmin(ring.width, ring.height) * 0.5,
                width, SULFUR_UI_CORNERS_ALL, values.focus);
        }
    }
    return status;
}

sulfur_status sulfur_ui_draw_disclosure(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    double expanded, sulfur_graphics_color color)
{
    float x = (float)(bounds.x + bounds.width * 0.5), y = (float)(bounds.y + bounds.height * 0.5);
    float radius = (float)(fmin(bounds.width, bounds.height) / 3.0);
    double angle = expanded * 1.5707963267948966;
    float cosine = (float)cos(angle), sine = (float)sin(angle);
    float points[] = {
        x + radius * (sine - cosine), y - radius * (sine + cosine),
        x + radius * cosine, y + radius * sine,
        x - radius * (cosine + sine), y + radius * (cosine - sine),
    };
    sulfur_graphics_path_contour contour = {points, 3U};
    return sulfur_graphics_fill_path(target, &contour, 1U, SULFUR_GRAPHICS_FILL_NONZERO, color);
}

double sulfur_ui_transition_value(const sulfur_ui_transition *transition)
{
    if (transition->control == NULL) {
        return transition->to;
    }
    uint64_t now = sulfur_event_loop_now_nanoseconds(transition->control->context->config.loop);
    uint64_t elapsed = now > transition->start_ns ? now - transition->start_ns : 0U;
    if (transition->repeating) {
        return (double)(elapsed % transition->duration_ns) / (double)transition->duration_ns;
    }
    double t = fmin(1.0, (double)elapsed / (double)transition->duration_ns);
    double eased = t * t * (3.0 - 2.0 * t);
    return transition->from + (transition->to - transition->from) * eased;
}

static void stop_transition_timer(sulfur_ui_context *context)
{
    if (context->transition_timer != 0U && context->transitions == NULL) {
        sulfur_status status = sulfur_event_loop_cancel_timer(context->config.loop, context->transition_timer);
        context->transition_timer = 0U;
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
    }
}

void sulfur_ui_transition_stop(sulfur_ui_transition *transition)
{
    if (transition->control == NULL) {
        return;
    }
    sulfur_ui_context *context = transition->control->context;
    sulfur_ui_transition **link = &context->transitions;
    while (*link != transition) {
        link = &(*link)->next;
    }
    *link = transition->next;
    transition->control = NULL;
    transition->next = NULL;
    stop_transition_timer(context);
}

static void animate_controls(void *user)
{
    sulfur_ui_context *context = user;
    ++context->operation_depth;
    uint64_t now = sulfur_event_loop_now_nanoseconds(context->config.loop);
    sulfur_ui_transition **link = &context->transitions;
    while (*link != NULL) {
        sulfur_ui_transition *transition = *link;
        sulfur_ui_control *control = transition->control;
        bool visible = sulfur_ui_control_visible(control);
        bool complete = !transition->repeating && now >= transition->start_ns &&
            now - transition->start_ns >= transition->duration_ns;
        if (transition->update != NULL) {
            transition->update(control, complete || !visible ? transition->to : sulfur_ui_transition_value(transition));
        }
        if (visible) {
            sulfur_ui_control_redraw(control);
        }
        if (complete || !visible) {
            *link = transition->next;
            transition->next = NULL;
            transition->control = NULL;
        } else {
            link = &transition->next;
        }
    }
    stop_transition_timer(context);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

sulfur_status sulfur_ui_transition_start(sulfur_ui_control *control, sulfur_ui_transition *transition,
    double to, uint64_t duration_ns)
{
    sulfur_ui_context *context = control->context;
    double from = sulfur_ui_transition_value(transition);
    transition->repeating = false;
    transition->to = to;
    if (from == to || !context->animations_enabled || context->config.loop == NULL ||
        duration_ns == 0U || !sulfur_ui_control_visible(control)) {
        sulfur_ui_transition_stop(transition);
        return SULFUR_STATUS_SUCCESS;
    }
    if (context->transition_timer == 0U) {
        sulfur_status status = sulfur_event_loop_every(context->config.loop, 16000000U,
            animate_controls, context, &context->transition_timer);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (transition->control == NULL) {
        transition->control = control;
        transition->next = context->transitions;
        context->transitions = transition;
    }
    transition->start_ns = sulfur_event_loop_now_nanoseconds(context->config.loop);
    transition->duration_ns = duration_ns;
    transition->from = from;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_set_animations_enabled(sulfur_ui_context *context, bool enabled)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->animations_enabled = enabled;
    if (!enabled) {
        while (context->transitions != NULL) {
            if (context->transitions->update != NULL) {
                context->transitions->update(context->transitions->control, context->transitions->to);
            }
            sulfur_ui_control_redraw(context->transitions->control);
            sulfur_ui_transition_stop(context->transitions);
        }
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_STATUS_SUCCESS;
}
