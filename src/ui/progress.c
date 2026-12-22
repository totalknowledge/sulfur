#include "ui/ui_internal.h"

#include <sulfur/math/transform.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

struct sulfur_ui_progress {
    sulfur_ui_binary binary;
    sulfur_ui_progress_configuration config;
    sulfur_ui_transition transition;
};

const sulfur_event_type sulfur_ui_progress_event_type = {.size = sizeof(sulfur_ui_progress_event)};

static double fraction(const sulfur_ui_progress_configuration *config)
{
    return (double)(((long double)config->value - config->minimum) /
        ((long double)config->maximum - config->minimum));
}

static bool active(const sulfur_ui_progress_configuration *config)
{
    return config->running && config->mode != SULFUR_UI_PROGRESS_DETERMINATE &&
        config->state != SULFUR_UI_PROGRESS_PAUSED && config->state != SULFUR_UI_PROGRESS_COMPLETED &&
        config->state != SULFUR_UI_PROGRESS_ERROR;
}

static sulfur_status start_activity(sulfur_ui_progress *progress)
{
    sulfur_ui_control *control = &progress->binary.control;
    if (progress->transition.control != NULL || !active(&progress->config)) {
        return SULFUR_STATUS_SUCCESS;
    }
    progress->transition.to = 0;
    sulfur_status status = sulfur_ui_transition_start(control, &progress->transition, 1,
        progress->config.period_ns == 0U ? UINT64_C(1200000000) : progress->config.period_ns);
    if (status == SULFUR_STATUS_SUCCESS) {
        progress->transition.repeating = progress->transition.control != NULL;
        if (!progress->transition.repeating) {
            progress->transition.to = 0;
        }
    }
    return status;
}

static void progress_hidden(sulfur_ui_control *control)
{
    sulfur_ui_progress *progress = (sulfur_ui_progress *)control->binary;
    sulfur_ui_transition_stop(&progress->transition);
}

static void progress_destroy(sulfur_ui_control *control)
{
    progress_hidden(control);
    sulfur_ui_binary_destroy(control);
}

static sulfur_status progress_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_progress *progress = (const sulfur_ui_progress *)control->binary;
    sulfur_status status = sulfur_ui_binary_measure(control, width, height);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double thickness = progress->config.thickness > 0 ? progress->config.thickness : 16;
    if (progress->config.mode == SULFUR_UI_PROGRESS_SPINNER) {
        *width = fmax(*width, thickness + 12);
        *height = fmax(*height, thickness + 12);
    } else {
        *width = fmax(*width, progress->config.vertical ? thickness + 8 : 144);
        *height = fmax(*height, progress->config.vertical ? 100 : thickness + 8);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status activity_spinner(sulfur_ui_progress *progress, const sulfur_ui_visual *visual,
    const sulfur_ui_style_values *style, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, double phase, sulfur_graphics_color color)
{
    float diameter = (float)fmin(bounds.width, bounds.height);
    float x = (float)(bounds.x + bounds.width * 0.5), y = (float)(bounds.y + bounds.height * 0.5);
    if (diameter <= 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (sulfur_ui_layer_skin_find(&progress->binary.skins, SULFUR_UI_ARTWORK_INDICATOR,
        visual->selected, SULFUR_UI_ARTWORK_NORMAL) != NULL) {
        sulfur_mat4f mapping;
        sulfur_status status = sulfur_graphics_get_mapping(target, &mapping);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_mat4f rotate = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0}),
            sulfur_transform_compose_f32(sulfur_transform_rotate_z_f32((float)(phase * 6.283185307179586)),
                sulfur_transform_translation_f32((sulfur_vec3f){-x, -y, 0})));
        status = sulfur_graphics_apply_transform(target, rotate);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_artwork_draw(&progress->binary, SULFUR_UI_ARTWORK_INDICATOR, visual,
                (sulfur_ui_rect){x - diameter / 2, y - diameter / 2, diameter, diameter},
                target, scale, style->opacity, NULL);
        }
        sulfur_status restore = sulfur_graphics_set_mapping(target, mapping);
        return status == SULFUR_STATUS_SUCCESS ? restore : status;
    }
    float radius = diameter * 0.33f, dot = fmaxf(1, diameter * 0.085f);
    for (unsigned i = 0; i < 12; ++i) {
        double angle = (i / 12.0 + phase) * 6.283185307179586;
        sulfur_graphics_color shade = color;
        shade.alpha *= 0.2f + 0.8f * i / 11.0f;
        sulfur_status status = sulfur_graphics_fill_ellipse(target, x + radius * (float)cos(angle) - dot,
            y + radius * (float)sin(angle) - dot, dot * 2, dot * 2, shade);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_progress_bar(sulfur_ui_progress *progress, const sulfur_ui_visual *visual,
    sulfur_ui_rect r, const sulfur_ui_style_values *style, sulfur_graphics_color color,
    double phase, sulfur_graphics_target *target, double scale)
{
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(&progress->binary, SULFUR_UI_ARTWORK_TRACK, visual,
        r, target, scale, style->opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        status = sulfur_ui_indicator_draw_surface(r, style->radius, 1, style, target);
    }
    const sulfur_ui_progress_configuration *config = &progress->config;
    if (status != SULFUR_STATUS_SUCCESS || (config->mode != SULFUR_UI_PROGRESS_DETERMINATE && !active(config))) {
        return status;
    }
    double start = 0, end = fmax(0, fmin(1, phase));
    if (config->mode == SULFUR_UI_PROGRESS_INDETERMINATE) {
        start = fmax(0, phase * 1.36 - 0.36);
        end = fmin(1, phase * 1.36);
        if (progress->transition.control == NULL) {
            start = 0.25;
            end = 0.60;
        }
    }
    if (config->reversed != config->vertical) {
        double last = 1 - start;
        start = 1 - end;
        end = last;
    }
    sulfur_ui_rect fill = r;
    if (config->vertical) {
        fill.y += r.height * start;
        fill.height *= end - start;
    } else {
        fill.x += r.width * start;
        fill.width *= end - start;
    }
    if (fill.width <= 0 || fill.height <= 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    float clip[4];
    status = sulfur_graphics_get_clip_mapped(target, clip, clip + 1, clip + 2, clip + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double x = fmax(clip[0], fill.x), y = fmax(clip[1], fill.y);
    status = sulfur_graphics_set_clip_mapped(target, (float)x, (float)y,
        (float)fmax(0, fmin(clip[0] + clip[2], fill.x + fill.width) - x),
        (float)fmax(0, fmin(clip[1] + clip[3], fill.y + fill.height) - y));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(&progress->binary, SULFUR_UI_ARTWORK_TRACK_CONTENT, visual,
            r, target, scale, style->opacity, &drawn);
        if (status == SULFUR_STATUS_SUCCESS && !drawn) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)r.x, (float)r.y, (float)r.width,
                (float)r.height, (float)fmin(style->radius, fmin(r.width, r.height) * 0.5), color);
        }
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, clip[0], clip[1], clip[2], clip[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

static sulfur_status progress_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_progress *progress = (sulfur_ui_progress *)control->binary;
    sulfur_ui_progress_configuration config = progress->config;
    sulfur_status status = start_activity(progress);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, config.state == SULFUR_UI_PROGRESS_COMPLETED);
    sulfur_ui_style_values style;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &style);
    sulfur_graphics_color color = style.focus;
    if (config.state >= SULFUR_UI_PROGRESS_PAUSED) {
        const sulfur_graphics_color states[] = {
            {0.42f, 0.52f, 0.63f, 1}, {0.21f, 0.70f, 0.42f, 1}, {0.92f, 0.62f, 0.22f, 1}, {0.88f, 0.33f, 0.32f, 1},
        };
        color = states[config.state - SULFUR_UI_PROGRESS_PAUSED];
    }
    color.alpha *= (float)style.opacity;
    sulfur_ui_rect bounds = control->bounds, track = bounds;
    status = sulfur_ui_artwork_draw(&progress->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        bounds, target, scale, style.opacity, NULL);
    double thickness = config.thickness > 0 ? config.thickness : 16;
    double phase = progress->transition.control != NULL ? sulfur_ui_transition_value(&progress->transition)
        : config.mode == SULFUR_UI_PROGRESS_DETERMINATE ? fraction(&config) : 0;
    sulfur_ui_content *label = &progress->binary.content;
    char *saved_text = label->text;
    char number[80];
    if (config.label != SULFUR_UI_PROGRESS_TEXT && config.mode == SULFUR_UI_PROGRESS_DETERMINATE) {
        if (config.label == SULFUR_UI_PROGRESS_PERCENT) {
            (void)snprintf(number, sizeof number, "%.0f%%", fraction(&config) * 100);
        } else {
            (void)snprintf(number, sizeof number, "%.4g / %.4g", config.value, config.maximum);
        }
        label->text = number;
    }
    if (config.mode == SULFUR_UI_PROGRESS_SPINNER) {
        bool named = label->text != NULL && *label->text != '\0';
        track.width = named ? fmin(bounds.width, bounds.height) : bounds.width;
        if (named) {
            bounds.width -= track.width;
            bounds.x += track.width;
        }
        if (status == SULFUR_STATUS_SUCCESS && (active(&config) || config.state == SULFUR_UI_PROGRESS_PAUSED)) {
            status = activity_spinner(progress, &visual, &style, track, target, scale, phase, color);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        double cross = config.vertical ? track.width : track.height;
        thickness = fmin(cross, thickness);
        if (config.vertical) {
            track.x += (cross - thickness) * 0.5;
            track.width = thickness;
        } else {
            track.y += (cross - thickness) * 0.5;
            track.height = thickness;
        }
        status = draw_progress_bar(progress, &visual, track, &style, color, phase, target, scale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_content_draw(control, label, bounds, sulfur_ui_control_padding(control), target, scale, &style);
    }
    label->text = saved_text;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(&progress->binary, SULFUR_UI_ARTWORK_OVERLAY, &visual,
            control->bounds, target, scale, style.opacity, NULL);
    }
    return status;
}

static void progress_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_progress *progress = (const sulfur_ui_progress *)control->binary;
    info->vertical = progress->config.vertical;
    info->has_numeric_value = progress->config.mode == SULFUR_UI_PROGRESS_DETERMINATE;
    info->minimum_value = progress->config.minimum;
    info->maximum_value = progress->config.maximum;
    info->current_value = progress->config.value;
}

static const sulfur_ui_control_ops progress_ops = {
    .destroy = progress_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = progress_measure, .render = progress_render, .hidden = progress_hidden,
    .accessibility = progress_accessibility,
};

sulfur_status sulfur_ui_progress_create(sulfur_ui_context *context, sulfur_ui_progress **progress)
{
    if (context == NULL || progress == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *progress = NULL;
    sulfur_ui_progress *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->config.maximum = 100;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &progress_ops, SULFUR_UI_ROLE_PROGRESS,
        (sulfur_ui_indicator){0}, (1U << SULFUR_UI_ARTWORK_TRACK) | (1U << SULFUR_UI_ARTWORK_TRACK_CONTENT) |
        (1U << SULFUR_UI_ARTWORK_INDICATOR));
    if (status == SULFUR_STATUS_SUCCESS) {
        *progress = created;
    } else {
        free(created);
    }
    return status;
}

void sulfur_ui_progress_destroy(sulfur_ui_progress *progress)
{
    if (progress != NULL) {
        sulfur_ui_control_destroy(&progress->binary.control);
    }
}

sulfur_ui_control *sulfur_ui_progress_control(sulfur_ui_progress *progress)
{
    return progress == NULL ? NULL : &progress->binary.control;
}

sulfur_status sulfur_ui_progress_configure(sulfur_ui_progress *progress, const sulfur_ui_progress_configuration *config)
{
    if (progress == NULL || config == NULL || config->mode < SULFUR_UI_PROGRESS_DETERMINATE ||
        config->mode > SULFUR_UI_PROGRESS_SPINNER || config->state < SULFUR_UI_PROGRESS_NORMAL ||
        config->state > SULFUR_UI_PROGRESS_ERROR || config->label < SULFUR_UI_PROGRESS_TEXT ||
        config->label > SULFUR_UI_PROGRESS_NUMBER || !isfinite(config->minimum) || !isfinite(config->maximum) ||
        !isfinite(config->value) || config->minimum >= config->maximum || config->value < config->minimum ||
        config->value > config->maximum || !isfinite(config->thickness) || config->thickness < 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_control *control = &progress->binary.control;
    sulfur_ui_context *context = control->context;
    const sulfur_ui_progress_configuration old = progress->config;
    bool semantic = old.minimum != config->minimum || old.maximum != config->maximum || old.value != config->value ||
        old.state != config->state || old.running != config->running || old.mode != config->mode;
    bool value_changed = fraction(&old) != fraction(config);
    ++context->operation_depth;
    progress->config = *config;
    if (old.mode != config->mode || (config->mode != SULFUR_UI_PROGRESS_DETERMINATE &&
        (old.period_ns != config->period_ns || !active(config)))) {
        double phase = sulfur_ui_transition_value(&progress->transition);
        sulfur_ui_transition_stop(&progress->transition);
        progress->transition.to = old.mode == SULFUR_UI_PROGRESS_DETERMINATE ? phase : fraction(config);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (config->mode == SULFUR_UI_PROGRESS_DETERMINATE && value_changed && old.mode == config->mode) {
        status = sulfur_ui_transition_start(control, &progress->transition, fraction(config), config->transition_ns);
    } else if (config->mode != SULFUR_UI_PROGRESS_DETERMINATE) {
        status = start_activity(progress);
    }
    if (semantic && status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_progress_event event = {.context_id = context->config.context_id, .control_id = control->id,
            .minimum = config->minimum, .maximum = config->maximum, .value = config->value,
            .mode = config->mode, .state = config->state, .running = config->running};
        status = sulfur_event_enqueue(context->config.events, &sulfur_ui_progress_event_type, &event);
    }
    sulfur_ui_control_invalidate(control);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_progress_set_value(sulfur_ui_progress *progress, double value)
{
    if (progress == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_progress_configuration config = progress->config;
    config.value = value;
    return sulfur_ui_progress_configure(progress, &config);
}

sulfur_status sulfur_ui_progress_get_configuration(const sulfur_ui_progress *progress, sulfur_ui_progress_configuration *config)
{
    if (progress == NULL || config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *config = progress->config;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_progress_is_indeterminate(const sulfur_ui_progress *progress)
{
    return progress != NULL && progress->config.mode != SULFUR_UI_PROGRESS_DETERMINATE;
}
