#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"
#include <sulfur/graphics_svg.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool valid_insets(sulfur_ui_insets insets)
{
    return isfinite(insets.left) && isfinite(insets.top) &&
           isfinite(insets.right) && isfinite(insets.bottom) &&
           insets.left >= 0.0 && insets.top >= 0.0 &&
           insets.right >= 0.0 && insets.bottom >= 0.0;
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
        sulfur_status status = control->button->slider != NULL
            ? sulfur_ui_slider_measure(control->button->slider,
                &preferred_width, &preferred_height)
            : control->button->checkbox == NULL
                ? sulfur_ui_button_measure(control->button,
                    &preferred_width, &preferred_height)
                : sulfur_ui_checkbox_measure(control->button->checkbox,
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
    if (resized) {
        sulfur_image_destroy(control->hit_mask);
        control->hit_mask = NULL;
        control->hit_mask_width = 0U;
        control->hit_mask_height = 0U;
        sulfur_ui_button_release_resources(control->button);
    }
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_get_bounds(const sulfur_ui_control *control,
                                            sulfur_ui_rect *bounds)
{
    if (control == NULL || bounds == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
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
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_visible(sulfur_ui_control *control, bool visible)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (control->visible == visible) return SULFUR_STATUS_SUCCESS;
    control->visible = visible;
    if (!visible) {
        sulfur_status status = sulfur_ui_cancel_button(control->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (control->focused) {
            status = sulfur_ui_focus_control(control->context, NULL, false);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_enabled(sulfur_ui_control *control, bool enabled)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (control->enabled == enabled) return SULFUR_STATUS_SUCCESS;
    control->enabled = enabled;
    if (!enabled) {
        sulfur_status status = sulfur_ui_cancel_button(control->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (control->focused) {
            status = sulfur_ui_focus_control(control->context, NULL, false);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_focusable(sulfur_ui_control *control,
                                               bool focusable)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->focusable = focusable;
    if (!focusable && control->focused) {
        return sulfur_ui_focus_control(control->context, NULL, false);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_stacking(sulfur_ui_control *control,
                                              int32_t stacking)
{
    if (control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->stacking = stacking;
    sulfur_ui_resort(control->context);
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_padding(sulfur_ui_control *control,
                                             sulfur_ui_insets padding)
{
    if (control == NULL || !valid_insets(padding)) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->padding = padding;
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_control_set_margin(sulfur_ui_control *control,
                                            sulfur_ui_insets margin)
{
    if (control == NULL || !valid_insets(margin)) return SULFUR_STATUS_INVALID_ARGUMENT;
    control->margin = margin;
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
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
        .role = control->button->slider != NULL ? SULFUR_UI_ROLE_SLIDER
            : control->button->checkbox == NULL
                ? SULFUR_UI_ROLE_BUTTON : SULFUR_UI_ROLE_CHECKBOX,
        .name = control->accessible_name != NULL ? control->accessible_name
                                                 : control->button->text,
        .description = control->description,
        .bounds = control->bounds,
        .enabled = control->enabled,
        .visible = control->visible,
        .focused = control->focused,
        .selected = control->button->checkbox == NULL
            ? control->button->selected
            : control->button->checkbox->value == SULFUR_UI_CHECKBOX_CHECKED,
        .mixed = control->button->checkbox != NULL &&
            control->button->checkbox->value == SULFUR_UI_CHECKBOX_INDETERMINATE,
        .can_activate = control->enabled && control->visible,
        .has_numeric_value = control->button->slider != NULL,
        .minimum_value = control->button->slider == NULL ? 0.0
            : control->button->slider->minimum,
        .maximum_value = control->button->slider == NULL ? 0.0
            : control->button->slider->maximum,
        .current_value = control->button->slider == NULL ? 0.0
            : control->button->slider->value,
        .step_size = control->button->slider == NULL ? 0.0
            : control->button->slider->step,
        .vertical = control->button->slider != NULL &&
            control->button->slider->orientation == SULFUR_UI_SLIDER_VERTICAL,
    };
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
    sulfur_ui_mark_dirty(control->context);
    sulfur_ui_notify_dirty(control->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_hit_control(sulfur_ui_control *control,
    double local_x, double local_y, bool *inside)
{
    if (control == NULL || inside == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *inside = false;
    double width = control->bounds.width;
    double height = control->bounds.height;
    if (!control->visible || !control->enabled || local_x < 0.0 || local_y < 0.0 ||
        local_x >= width || local_y >= height) {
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
        *inside = control->hit_callback(control, local_x, local_y, control->hit_user);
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
