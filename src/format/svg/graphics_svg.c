#define _GNU_SOURCE
#include <sulfur/graphics_svg.h>
#include <sulfur/math/transform.h>
#include "format/image/image_internal.h"
#include "graphics/graphics_internal.h"

#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct svg_style {
    sulfur_graphics_color fill;
    sulfur_graphics_color stroke;
    float stroke_width;
    bool fill_enabled;
    bool stroke_enabled;
    bool visible;
    char fill_reference[64];
    sulfur_graphics_fill_rule fill_rule;
} svg_style;

typedef struct svg_draw_state {
    sulfur_graphics_target *target;
    const sulfur_svg *svg;
    locale_t numeric_locale;
    unsigned reference_depth;
} svg_draw_state;

static double number(const char *text, locale_t numeric_locale, double fallback)
{
    if (text == NULL) return fallback;
    char *end = NULL;
    double value = strtod_l(text, &end, numeric_locale);
    return end != text && isfinite(value) ? value : fallback;
}

static double attribute_number(const sulfur_svg_node *node, const char *name,
    locale_t numeric_locale, double fallback)
{
    return number(sulfur_svg_node_attribute(node, name), numeric_locale, fallback);
}

static bool color(const char *text, sulfur_graphics_color *result)
{
    if (text == NULL) return false;
    while (isspace((unsigned char)*text)) text++;
    if (*text == '#') {
        size_t count = strlen(text + 1);
        size_t digits = count <= 4U ? 1U : 2U;
        if (count != 3U && count != 4U && count != 6U && count != 8U)
            return false;
        unsigned values[4] = {0U, 0U, 0U, 255U};
        for (size_t i = 0U; i < count / digits; ++i) {
            unsigned value = 0U;
            for (size_t j = 0U; j < digits; ++j) {
                unsigned char ch = (unsigned char)text[1U + i * digits + j];
                if (!isxdigit(ch)) return false;
                value = value * 16U + (unsigned)(isdigit(ch) ? ch - '0'
                    : tolower(ch) - 'a' + 10);
            }
            values[i] = digits == 1U ? value * 17U : value;
        }
        *result = (sulfur_graphics_color){values[0] / 255.0f,
            values[1] / 255.0f, values[2] / 255.0f, values[3] / 255.0f};
        return true;
    }
    static const struct {
        const char *name;
        sulfur_graphics_color value;
    } named[] = {
        {"black", {0, 0, 0, 1}}, {"white", {1, 1, 1, 1}},
        {"red", {1, 0, 0, 1}}, {"green", {0, 0.5019608f, 0, 1}},
        {"blue", {0, 0, 1, 1}}, {"yellow", {1, 1, 0, 1}},
        {"cyan", {0, 1, 1, 1}}, {"magenta", {1, 0, 1, 1}},
        {"gray", {0.5019608f, 0.5019608f, 0.5019608f, 1}},
        {"orange", {1, 0.6470588f, 0, 1}},
        {"transparent", {0, 0, 0, 0}},
    };
    for (size_t i = 0U; i < sizeof(named) / sizeof(named[0]); ++i) {
        if (strcmp(text, named[i].name) == 0) {
            *result = named[i].value;
            return true;
        }
    }
    return false;
}

static void property(svg_style *style, const char *name, const char *value,
    locale_t numeric_locale)
{
    if (strcmp(name, "fill") == 0) {
        if (strcmp(value, "none") == 0) {
            style->fill_enabled = false;
            style->fill_reference[0] = '\0';
        } else if (color(value, &style->fill)) {
            style->fill_enabled = true;
            style->fill_reference[0] = '\0';
        }
        else if (strncmp(value, "url(#", 5U) == 0) {
            const char *end = strchr(value + 5, ')');
            size_t count = end == NULL ? 0U : (size_t)(end - value - 5);
            if (count != 0U && count < sizeof(style->fill_reference)) {
                memcpy(style->fill_reference, value + 5, count);
                style->fill_reference[count] = '\0';
                style->fill_enabled = true;
            }
        }
    } else if (strcmp(name, "stroke") == 0) {
        if (strcmp(value, "none") == 0) style->stroke_enabled = false;
        else if (color(value, &style->stroke)) style->stroke_enabled = true;
    } else if (strcmp(name, "fill-opacity") == 0) {
        style->fill.alpha *= (float)fmax(0.0, fmin(1.0,
            number(value, numeric_locale, 1.0)));
    } else if (strcmp(name, "stroke-opacity") == 0) {
        style->stroke.alpha *= (float)fmax(0.0, fmin(1.0,
            number(value, numeric_locale, 1.0)));
    } else if (strcmp(name, "opacity") == 0) {
        float amount = (float)fmax(0.0, fmin(1.0,
            number(value, numeric_locale, 1.0)));
        style->fill.alpha *= amount;
        style->stroke.alpha *= amount;
    } else if (strcmp(name, "stroke-width") == 0) {
        style->stroke_width = (float)number(value, numeric_locale, 1.0);
    } else if (strcmp(name, "fill-rule") == 0) {
        style->fill_rule = strcmp(value, "evenodd") == 0
            ? SULFUR_GRAPHICS_FILL_EVEN_ODD : SULFUR_GRAPHICS_FILL_NONZERO;
    } else if (strcmp(name, "display") == 0 ||
               strcmp(name, "visibility") == 0) {
        if (strcmp(value, "none") == 0 || strcmp(value, "hidden") == 0)
            style->visible = false;
    }
}

static sulfur_status draw_gradient_rect(svg_draw_state *state,
    const sulfur_svg_node *gradient, float x, float y, float width,
    float height, svg_style style)
{
    sulfur_graphics_color first = {0, 0, 0, 1};
    sulfur_graphics_color last = {0, 0, 0, 1};
    bool found = false;
    for (const sulfur_svg_node *stop = sulfur_svg_node_children(gradient);
         stop != NULL; stop = sulfur_svg_node_next(stop)) {
        if (strcmp(sulfur_svg_node_name(stop), "stop") != 0) continue;
        sulfur_graphics_color value = {0, 0, 0, 1};
        const char *paint = sulfur_svg_node_attribute(stop, "stop-color");
        if (!color(paint, &value)) return SULFUR_STATUS_UNSUPPORTED;
        value.alpha *= (float)attribute_number(stop, "stop-opacity",
            state->numeric_locale, 1.0);
        if (!found) first = value;
        last = value;
        found = true;
    }
    if (!found) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t segments = (uint32_t)fminf(256.0f, fmaxf(1.0f, ceilf(width)));
    for (uint32_t i = 0U; i < segments; ++i) {
        float start = width * (float)i / (float)segments;
        float end = width * (float)(i + 1U) / (float)segments;
        float amount = ((float)i + 0.5f) / (float)segments;
        sulfur_graphics_color paint = {
            first.red + (last.red - first.red) * amount,
            first.green + (last.green - first.green) * amount,
            first.blue + (last.blue - first.blue) * amount,
            (first.alpha + (last.alpha - first.alpha) * amount) * style.fill.alpha,
        };
        sulfur_status status = sulfur_graphics_fill_rect(state->target,
            x + start, y, end - start, height, paint);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void declarations(svg_style *style, const char *text,
    locale_t numeric_locale)
{
    if (text == NULL) return;
    const char *cursor = text;
    while (*cursor != '\0') {
        if (*cursor == '}') break;
        while (isspace((unsigned char)*cursor) || *cursor == ';') cursor++;
        if (*cursor == '}' || *cursor == '\0') break;
        const char *name = cursor;
        while (*cursor != '\0' && *cursor != ':' && *cursor != ';') cursor++;
        if (*cursor != ':') {
            if (*cursor == ';') cursor++;
            continue;
        }
        const char *name_end = cursor++;
        while (name_end > name && isspace((unsigned char)name_end[-1])) name_end--;
        while (isspace((unsigned char)*cursor)) cursor++;
        const char *value = cursor;
        while (*cursor != '\0' && *cursor != ';' && *cursor != '}') cursor++;
        const char *value_end = cursor;
        while (value_end > value && (isspace((unsigned char)value_end[-1]) ||
               value_end[-1] == '!')) value_end--;
        const char *important = value;
        while (important < value_end && *important != '!') important++;
        if (important < value_end) value_end = important;
        while (value_end > value && isspace((unsigned char)value_end[-1])) value_end--;
        if (name_end - name < 64 && value_end - value < 128) {
            char key[64], content[128];
            memcpy(key, name, (size_t)(name_end - name));
            key[name_end - name] = '\0';
            memcpy(content, value, (size_t)(value_end - value));
            content[value_end - value] = '\0';
            property(style, key, content, numeric_locale);
        }
        if (*cursor == ';') cursor++;
    }
}

static svg_style node_style(svg_draw_state *state, const sulfur_svg_node *node,
    svg_style inherited)
{
    static const char *keys[] = {"fill", "stroke", "fill-opacity",
        "stroke-opacity", "opacity", "stroke-width", "fill-rule",
        "display", "visibility"};
    svg_style style = inherited;
    for (size_t i = 0U; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        const char *value = sulfur_svg_node_attribute(node, keys[i]);
        if (value != NULL) property(&style, keys[i], value, state->numeric_locale);
    }
    declarations(&style, sulfur_svg_node_attribute(node, "style"),
        state->numeric_locale);
    const char *css = sulfur_svg_stylesheet(state->svg);
    const char *class_name = sulfur_svg_node_attribute(node, "class");
    if (css != NULL && class_name != NULL) {
        char selector[128];
        size_t length = strlen(class_name);
        if (length < sizeof(selector) - 2U) {
            selector[0] = '.';
            memcpy(selector + 1, class_name, length);
            selector[length + 1U] = '\0';
            const char *rule = strstr(css, selector);
            if (rule != NULL) {
                const char *body = strchr(rule, '{');
                if (body != NULL) declarations(&style, body + 1,
                    state->numeric_locale);
            }
        }
    }
    return style;
}

static sulfur_mat4f transform(const char *text, locale_t numeric_locale)
{
    sulfur_mat4f result = sulfur_mat4f_identity();
    if (text == NULL) return result;
    const char *cursor = text;
    while (*cursor != '\0') {
        while (isspace((unsigned char)*cursor) || *cursor == ',') cursor++;
        const char *name = cursor;
        while (isalpha((unsigned char)*cursor)) cursor++;
        size_t length = (size_t)(cursor - name);
        while (isspace((unsigned char)*cursor)) cursor++;
        if (*cursor != '(') break;
        cursor++;
        double values[6] = {0};
        size_t count = 0U;
        while (*cursor != '\0' && *cursor != ')' && count < 6U) {
            while (isspace((unsigned char)*cursor) || *cursor == ',') cursor++;
            if (*cursor == ')') break;
            char *end = NULL;
            values[count] = strtod_l(cursor, &end, numeric_locale);
            if (end == cursor || !isfinite(values[count])) return result;
            count++;
            cursor = end;
        }
        if (*cursor != ')') break;
        cursor++;
        sulfur_mat4f item = sulfur_mat4f_identity();
        if (length == 9U && strncmp(name, "translate", length) == 0 && count >= 1U)
            item = sulfur_transform_translation_f32((sulfur_vec3f){
                (float)values[0], count >= 2U ? (float)values[1] : 0.0f, 0});
        else if (length == 5U && strncmp(name, "scale", length) == 0 && count >= 1U)
            item = sulfur_transform_scale_f32((sulfur_vec3f){
                (float)values[0], count >= 2U ? (float)values[1] : (float)values[0], 1});
        else if (length == 6U && strncmp(name, "rotate", length) == 0 && count >= 1U) {
            item = sulfur_transform_rotate_z_f32((float)(values[0] *
                0.017453292519943295));
            if (count >= 3U) {
                sulfur_mat4f move = sulfur_transform_translation_f32(
                    (sulfur_vec3f){(float)values[1], (float)values[2], 0});
                sulfur_mat4f back = sulfur_transform_translation_f32(
                    (sulfur_vec3f){-(float)values[1], -(float)values[2], 0});
                item = sulfur_mat4f_mul(move, sulfur_mat4f_mul(item, back));
            }
        } else if (length == 6U && strncmp(name, "matrix", length) == 0 && count == 6U)
            item = (sulfur_mat4f){{(float)values[0], (float)values[2], 0,
                (float)values[4], (float)values[1], (float)values[3], 0,
                (float)values[5], 0, 0, 1, 0, 0, 0, 0, 1}};
        result = sulfur_mat4f_mul(result, item);
    }
    return result;
}

static sulfur_vec4f screen_point(sulfur_mat4f mapping, double x, double y)
{
    return sulfur_mat4f_mul_vec(mapping,
        (sulfur_vec4f){(float)x, (float)y, 0.0f, 1.0f});
}

static bool screen_rect(sulfur_mat4f mapping, double x, double y,
    double width, double height, float *left, float *top,
    float *mapped_width, float *mapped_height)
{
    if (fabsf(mapping.m[1]) > 0.000001f ||
        fabsf(mapping.m[4]) > 0.000001f) return false;
    sulfur_vec4f first = screen_point(mapping, x, y);
    sulfur_vec4f last = screen_point(mapping, x + width, y + height);
    *left = fminf(first.x, last.x);
    *top = fminf(first.y, last.y);
    *mapped_width = fabsf(last.x - first.x);
    *mapped_height = fabsf(last.y - first.y);
    return isfinite(*left) && isfinite(*top) && isfinite(*mapped_width) &&
        isfinite(*mapped_height);
}

static sulfur_status append_path_point(float **points, size_t *used,
    size_t *capacity, double x, double y)
{
    if (*used >= 100000U || !isfinite(x) || !isfinite(y) ||
        fabs(x) > 1e9 || fabs(y) > 1e9) return SULFUR_STATUS_INVALID_RANGE;
    if (*used == *capacity) {
        size_t next = *capacity == 0U ? 64U : *capacity * 2U;
        float *grown = realloc(*points, next * 2U * sizeof(**points));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *points = grown;
        *capacity = next;
    }
    (*points)[*used * 2U] = (float)x;
    (*points)[*used * 2U + 1U] = (float)y;
    (*used)++;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fill_path(svg_draw_state *state, const char *data,
    svg_style style, sulfur_mat4f mapping)
{
    if (data == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    float *points = NULL;
    size_t used = 0U, capacity = 0U;
    size_t starts[128] = {0};
    bool closed[128] = {0};
    size_t contour_count = 0U;
    double x = 0.0, y = 0.0;
    double start_x = 0.0, start_y = 0.0;
    double control_x = 0.0, control_y = 0.0;
    char previous_curve = 0;
    char command = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const char *cursor = data;
    for (size_t segment = 0U; segment < 100000U; ++segment) {
        while (isspace((unsigned char)*cursor) || *cursor == ',') cursor++;
        if (*cursor == '\0') break;
        if (isalpha((unsigned char)*cursor)) command = *cursor++;
        if (command == 'Z' || command == 'z') {
            if (contour_count != 0U) closed[contour_count - 1U] = true;
            x = start_x;
            y = start_y;
            previous_curve = 0;
            command = 0;
            continue;
        }
        char upper = (char)toupper((unsigned char)command);
        if (upper == 'C' || upper == 'S' || upper == 'Q' || upper == 'T') {
            size_t arity = upper == 'C' ? 6U : upper == 'S' ||
                upper == 'Q' ? 4U : 2U;
            double values[6] = {0};
            for (size_t i = 0U; i < arity; ++i) {
                while (isspace((unsigned char)*cursor) || *cursor == ',') cursor++;
                char *end = NULL;
                values[i] = strtod_l(cursor, &end, state->numeric_locale);
                if (end == cursor || !isfinite(values[i])) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
                cursor = end;
            }
            if (status != SULFUR_STATUS_SUCCESS) break;
            bool relative = command >= 'a' && command <= 'z';
            for (size_t i = 0U; relative && i < arity; i += 2U) {
                values[i] += x;
                values[i + 1U] += y;
            }
            double end_x = values[arity - 2U];
            double end_y = values[arity - 1U];
            double first_x = 0.0, first_y = 0.0;
            double second_x = 0.0, second_y = 0.0;
            if (upper == 'C' || upper == 'S') {
                first_x = upper == 'C' ? values[0]
                    : previous_curve == 'C' || previous_curve == 'S'
                        ? 2.0 * x - control_x : x;
                first_y = upper == 'C' ? values[1]
                    : previous_curve == 'C' || previous_curve == 'S'
                        ? 2.0 * y - control_y : y;
                second_x = upper == 'C' ? values[2] : values[0];
                second_y = upper == 'C' ? values[3] : values[1];
                control_x = second_x;
                control_y = second_y;
            } else {
                first_x = upper == 'Q' ? values[0]
                    : previous_curve == 'Q' || previous_curve == 'T'
                        ? 2.0 * x - control_x : x;
                first_y = upper == 'Q' ? values[1]
                    : previous_curve == 'Q' || previous_curve == 'T'
                        ? 2.0 * y - control_y : y;
                control_x = first_x;
                control_y = first_y;
            }
            for (unsigned i = 1U; i <= 24U; ++i) {
                double t = (double)i / 24.0;
                double one_minus = 1.0 - t;
                double next_x = 0.0, next_y = 0.0;
                if (upper == 'C' || upper == 'S') {
                    next_x = one_minus * one_minus * one_minus * x +
                        3.0 * one_minus * one_minus * t * first_x +
                        3.0 * one_minus * t * t * second_x + t * t * t * end_x;
                    next_y = one_minus * one_minus * one_minus * y +
                        3.0 * one_minus * one_minus * t * first_y +
                        3.0 * one_minus * t * t * second_y + t * t * t * end_y;
                } else {
                    next_x = one_minus * one_minus * x +
                        2.0 * one_minus * t * first_x + t * t * end_x;
                    next_y = one_minus * one_minus * y +
                        2.0 * one_minus * t * first_y + t * t * end_y;
                }
                status = append_path_point(&points, &used, &capacity,
                    next_x, next_y);
                if (status != SULFUR_STATUS_SUCCESS) break;
            }
            if (status != SULFUR_STATUS_SUCCESS) break;
            x = end_x;
            y = end_y;
            previous_curve = upper;
            continue;
        }
        bool move = command == 'M' || command == 'm';
        bool horizontal = command == 'H' || command == 'h';
        bool vertical = command == 'V' || command == 'v';
        if (!move && !horizontal && !vertical && command != 'L' &&
            command != 'l') {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        char *end = NULL;
        double first = strtod_l(cursor, &end, state->numeric_locale);
        if (end == cursor || !isfinite(first)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        cursor = end;
        double second = 0.0;
        if (!horizontal && !vertical) {
            while (isspace((unsigned char)*cursor) || *cursor == ',') cursor++;
            second = strtod_l(cursor, &end, state->numeric_locale);
            if (end == cursor || !isfinite(second)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            cursor = end;
        }
        bool relative = command >= 'a' && command <= 'z';
        double next_x = vertical ? x : first + (relative ? x : 0.0);
        double next_y = horizontal ? y : second + (relative ? y : 0.0);
        if (vertical) next_y = first + (relative ? y : 0.0);
        if (move) {
            if (contour_count == 128U) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            starts[contour_count++] = used;
            start_x = next_x;
            start_y = next_y;
            command = relative ? 'l' : 'L';
        }
        status = append_path_point(&points, &used, &capacity, next_x, next_y);
        if (status != SULFUR_STATUS_SUCCESS) break;
        x = next_x;
        y = next_y;
        previous_curve = 0;
    }
    if (status == SULFUR_STATUS_SUCCESS && contour_count != 0U) {
        sulfur_graphics_path_contour contours[128] = {0};
        size_t count = 0U;
        for (size_t i = 0U; i < contour_count; ++i) {
            size_t end = i + 1U < contour_count ? starts[i + 1U] : used;
            if (end - starts[i] >= 3U) {
                contours[count++] = (sulfur_graphics_path_contour){
                    .points = points + starts[i] * 2U,
                    .point_count = (uint32_t)(end - starts[i]),
                };
            }
        }
        if (count != 0U && style.fill_enabled) {
            status = sulfur_graphics_fill_path(state->target, contours,
                count, style.fill_rule, style.fill);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && style.stroke_enabled &&
        style.stroke_width > 0.0f) {
        for (size_t contour = 0U; contour < contour_count &&
             status == SULFUR_STATUS_SUCCESS; ++contour) {
            size_t first = starts[contour];
            size_t end = contour + 1U < contour_count
                ? starts[contour + 1U] : used;
            for (size_t i = first + 1U; i < end; ++i) {
                sulfur_vec4f a = screen_point(mapping,
                    points[(i - 1U) * 2U], points[(i - 1U) * 2U + 1U]);
                sulfur_vec4f b = screen_point(mapping,
                    points[i * 2U], points[i * 2U + 1U]);
                status = sulfur_graphics_stroke_line(state->target,
                    a.x, a.y, b.x, b.y,
                    style.stroke_width * fabsf(mapping.m[0]), style.stroke);
                if (status != SULFUR_STATUS_SUCCESS) break;
            }
            if (status == SULFUR_STATUS_SUCCESS && closed[contour] &&
                end > first + 1U) {
                sulfur_vec4f a = screen_point(mapping,
                    points[(end - 1U) * 2U], points[(end - 1U) * 2U + 1U]);
                sulfur_vec4f b = screen_point(mapping,
                    points[first * 2U], points[first * 2U + 1U]);
                status = sulfur_graphics_stroke_line(state->target,
                    a.x, a.y, b.x, b.y,
                    style.stroke_width * fabsf(mapping.m[0]), style.stroke);
            }
        }
    }
    free(points);
    return status;
}

static sulfur_status draw_node(svg_draw_state *state, const sulfur_svg_node *node,
    sulfur_mat4f parent, svg_style inherited)
{
    const char *name = sulfur_svg_node_name(node);
    if (name == NULL) return SULFUR_STATUS_SUCCESS;
    if (strcmp(name, "defs") == 0 || strcmp(name, "symbol") == 0 ||
        strcmp(name, "style") == 0 || strcmp(name, "title") == 0 ||
        strcmp(name, "desc") == 0 || strcmp(name, "metadata") == 0 ||
        strcmp(name, "clipPath") == 0 || strcmp(name, "mask") == 0 ||
        strcmp(name, "linearGradient") == 0 || strcmp(name, "radialGradient") == 0)
        return SULFUR_STATUS_SUCCESS;
    svg_style style = node_style(state, node, inherited);
    if (!style.visible) return SULFUR_STATUS_SUCCESS;
    sulfur_mat4f mapping = sulfur_mat4f_mul(parent,
        transform(sulfur_svg_node_attribute(node, "transform"),
            state->numeric_locale));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    double x = attribute_number(node, "x", state->numeric_locale, 0);
    double y = attribute_number(node, "y", state->numeric_locale, 0);
    double width = attribute_number(node, "width", state->numeric_locale, 0);
    double height = attribute_number(node, "height", state->numeric_locale, 0);
    if (strcmp(name, "svg") == 0 || strcmp(name, "g") == 0) {
        const char *clip = sulfur_svg_node_attribute(node, "clip-path");
        bool clipped = clip != NULL && strncmp(clip, "url(#", 5U) == 0;
        float previous_clip[4] = {0};
        if (clipped) {
            const char *end = strchr(clip + 5, ')');
            size_t count = end == NULL ? 0U : (size_t)(end - clip - 5);
            if (count == 0U || count >= 64U) return SULFUR_STATUS_INVALID_ARGUMENT;
            char id[64];
            memcpy(id, clip + 5, count);
            id[count] = '\0';
            sulfur_svg_rect clip_bounds = {0};
            status = sulfur_svg_get_bounds(state->svg, id,
                SULFUR_SVG_ELEMENT_ISOLATED, 1U, 1U, &clip_bounds);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            status = sulfur_graphics_get_clip(state->target, &previous_clip[0],
                &previous_clip[1], &previous_clip[2], &previous_clip[3]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            sulfur_vec4f first = sulfur_mat4f_mul_vec(mapping,
                (sulfur_vec4f){(float)clip_bounds.x, (float)clip_bounds.y, 0, 1});
            sulfur_vec4f last = sulfur_mat4f_mul_vec(mapping,
                (sulfur_vec4f){(float)(clip_bounds.x + clip_bounds.width),
                    (float)(clip_bounds.y + clip_bounds.height), 0, 1});
            float left = fmaxf(previous_clip[0], fminf(first.x, last.x));
            float top = fmaxf(previous_clip[1], fminf(first.y, last.y));
            float right = fminf(previous_clip[0] + previous_clip[2],
                fmaxf(first.x, last.x));
            float bottom = fminf(previous_clip[1] + previous_clip[3],
                fmaxf(first.y, last.y));
            status = sulfur_graphics_set_clip(state->target, left, top,
                fmaxf(0.0f, right - left), fmaxf(0.0f, bottom - top));
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        for (const sulfur_svg_node *child = sulfur_svg_node_children(node);
             child != NULL && status == SULFUR_STATUS_SUCCESS;
             child = sulfur_svg_node_next(child))
            status = draw_node(state, child, mapping, style);
        if (clipped) {
            sulfur_status restored = sulfur_graphics_set_clip(state->target,
                previous_clip[0], previous_clip[1], previous_clip[2],
                previous_clip[3]);
            if (status == SULFUR_STATUS_SUCCESS) status = restored;
        }
        return status;
    }
    if (strcmp(name, "use") == 0) {
        const char *href = sulfur_svg_node_attribute(node, "href");
        if (href == NULL) href = sulfur_svg_node_attribute(node,
            "http://www.w3.org/1999/xlink|href");
        if (href == NULL || href[0] != '#' || state->reference_depth >= 32U)
            return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_svg_node *reference = sulfur_svg_find_element(state->svg,
            href + 1);
        if (reference == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_mat4f move = sulfur_transform_translation_f32((sulfur_vec3f){
            (float)x, (float)y, 0});
        state->reference_depth++;
        status = draw_node(state, reference, sulfur_mat4f_mul(mapping, move), style);
        state->reference_depth--;
        return status;
    }
    status = sulfur_graphics_set_mapping(state->target, mapping);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (strcmp(name, "rect") == 0) {
        if (width < 0 || height < 0) return SULFUR_STATUS_INVALID_ARGUMENT;
        double radius = attribute_number(node, "rx", state->numeric_locale, 0);
        float left = 0.0f, top = 0.0f, mapped_width = 0.0f, mapped_height = 0.0f;
        if (!screen_rect(mapping, x, y, width, height, &left, &top,
            &mapped_width, &mapped_height)) return SULFUR_STATUS_UNSUPPORTED;
        if (style.fill_enabled && width > 0 && height > 0) {
            if (style.fill_reference[0] != '\0') {
                const sulfur_svg_node *gradient = sulfur_svg_find_element(
                    state->svg, style.fill_reference);
                if (gradient == NULL || strcmp(sulfur_svg_node_name(gradient),
                    "linearGradient") != 0) return SULFUR_STATUS_UNSUPPORTED;
                status = draw_gradient_rect(state, gradient, left,
                    top, mapped_width, mapped_height, style);
            } else if (radius > 0)
                status = sulfur_graphics_fill_rounded_rect(state->target,
                    left, top, mapped_width, mapped_height,
                    (float)fmin(radius * fabsf(mapping.m[0]),
                        fmin(mapped_width, mapped_height) * 0.5f), style.fill);
            else
                status = sulfur_graphics_fill_rect(state->target,
                    left, top, mapped_width, mapped_height, style.fill);
        }
        if (status == SULFUR_STATUS_SUCCESS && style.stroke_enabled &&
            style.stroke_width > 0)
            status = sulfur_graphics_stroke_rect(state->target, left,
                top, mapped_width, mapped_height,
                style.stroke_width * fabsf(mapping.m[0]),
                style.stroke);
    } else if (strcmp(name, "circle") == 0 || strcmp(name, "ellipse") == 0) {
        double cx = attribute_number(node, "cx", state->numeric_locale, 0);
        double cy = attribute_number(node, "cy", state->numeric_locale, 0);
        double rx = strcmp(name, "circle") == 0
            ? attribute_number(node, "r", state->numeric_locale, 0)
            : attribute_number(node, "rx", state->numeric_locale, 0);
        double ry = strcmp(name, "circle") == 0 ? rx
            : attribute_number(node, "ry", state->numeric_locale, 0);
        if (rx < 0 || ry < 0) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (style.fill_enabled && rx > 0 && ry > 0) {
            float left = 0.0f, top = 0.0f, mapped_width = 0.0f, mapped_height = 0.0f;
            if (!screen_rect(mapping, cx - rx, cy - ry, rx * 2.0, ry * 2.0,
                &left, &top, &mapped_width, &mapped_height))
                return SULFUR_STATUS_UNSUPPORTED;
            status = sulfur_graphics_fill_ellipse(state->target, left, top,
                mapped_width, mapped_height, style.fill);
        }
    } else if (strcmp(name, "line") == 0) {
        if (style.stroke_enabled && style.stroke_width > 0) {
            sulfur_vec4f first = screen_point(mapping,
                attribute_number(node, "x1", state->numeric_locale, 0),
                attribute_number(node, "y1", state->numeric_locale, 0));
            sulfur_vec4f last = screen_point(mapping,
                attribute_number(node, "x2", state->numeric_locale, 0),
                attribute_number(node, "y2", state->numeric_locale, 0));
            status = sulfur_graphics_stroke_line(state->target,
                first.x, first.y, last.x, last.y,
                style.stroke_width * fabsf(mapping.m[0]), style.stroke);
        }
    } else if (strcmp(name, "path") == 0) {
        const char *data = sulfur_svg_node_attribute(node, "d");
        if (style.fill_enabled && style.fill_reference[0] != '\0')
            return SULFUR_STATUS_UNSUPPORTED;
        status = fill_path(state, data, style, mapping);
    } else if (strcmp(name, "image") == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    } else {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return status;
}

sulfur_status sulfur_graphics_draw_svg(sulfur_graphics_target *target,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    float x, float y, float width, float height)
{
    if (target == NULL || svg == NULL || !isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height) || width <= 0 || height <= 0)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_svg_info info = {0};
    sulfur_status status = sulfur_svg_get_info(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mat4f previous = {0};
    status = sulfur_graphics_get_mapping(target, &previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_svg_node *selected = options != NULL && options->element_id != NULL
        ? sulfur_svg_find_element(svg, options->element_id) : sulfur_svg_root(svg);
    if (selected == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    double sx = info.has_viewbox ? info.viewbox.x : 0;
    double sy = info.has_viewbox ? info.viewbox.y : 0;
    double sw = info.has_viewbox ? info.viewbox.width :
        info.has_intrinsic_pixels ? info.intrinsic_pixel_width : width;
    double sh = info.has_viewbox ? info.viewbox.height :
        info.has_intrinsic_pixels ? info.intrinsic_pixel_height : height;
    if (options != NULL && options->element_id != NULL &&
        options->element_mode == SULFUR_SVG_ELEMENT_ISOLATED) {
        sulfur_svg_rect bounds = {0};
        status = sulfur_svg_get_bounds(svg, options->element_id,
            SULFUR_SVG_ELEMENT_ISOLATED, (uint32_t)width,
            (uint32_t)height, &bounds);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sx = bounds.x;
        sy = bounds.y;
        sw = bounds.width;
        sh = bounds.height;
    }
    if (sw <= 0 || sh <= 0) return SULFUR_STATUS_INVALID_RANGE;
    bool isolated = options != NULL && options->element_id != NULL &&
        options->element_mode == SULFUR_SVG_ELEMENT_ISOLATED;
    float scale_x = (float)(width / sw);
    float scale_y = (float)(height / sh);
    if (!isolated) scale_x = scale_y = fminf(scale_x, scale_y);
    sulfur_mat4f move = sulfur_transform_translation_f32((sulfur_vec3f){
        x + (width - (float)sw * scale_x) * 0.5f,
        y + (height - (float)sh * scale_y) * 0.5f, 0});
    sulfur_mat4f sizing = sulfur_transform_scale_f32((sulfur_vec3f){
        scale_x, scale_y, 1});
    sulfur_mat4f origin = sulfur_transform_translation_f32((sulfur_vec3f){
        -(float)sx, -(float)sy, 0});
    sulfur_mat4f base = sulfur_mat4f_mul(previous,
        sulfur_mat4f_mul(move, sulfur_mat4f_mul(sizing, origin)));
    svg_draw_state state = {.target = target, .svg = svg,
        .numeric_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0)};
    if (state.numeric_locale == (locale_t)0) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (options != NULL && options->background_enabled) {
        sulfur_graphics_color background = {
            options->background_rgba[0] / 255.0f,
            options->background_rgba[1] / 255.0f,
            options->background_rgba[2] / 255.0f,
            options->background_rgba[3] / 255.0f};
        status = sulfur_graphics_fill_rect(target, x, y, width, height, background);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        svg_style style = {.fill = {0, 0, 0, 1}, .stroke = {0, 0, 0, 1},
            .stroke_width = 1, .fill_enabled = true, .visible = true};
        status = draw_node(&state, selected, base, style);
    }
    freelocale(state.numeric_locale);
    sulfur_status restored = sulfur_graphics_set_mapping(target, previous);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

static sulfur_status draw_offscreen(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_target **target)
{
    sulfur_status status = sulfur_svg_validate_output(svg, options->width,
        options->height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_graphics_offscreen_target_create(graphics,
        options->width, options->height, target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_graphics_begin(*target, options->width, options->height, 1U);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_status draw = sulfur_graphics_set_orthographic(*target, 0,
        (float)options->width, 0, (float)options->height);
    if (draw == SULFUR_STATUS_SUCCESS)
        draw = sulfur_graphics_clear(*target,
            (sulfur_graphics_color){0, 0, 0, 0});
    if (draw == SULFUR_STATUS_SUCCESS)
        draw = sulfur_graphics_draw_svg(*target, svg, options, 0, 0,
            (float)options->width, (float)options->height);
    sulfur_status end = sulfur_graphics_end(*target);
    if (draw != SULFUR_STATUS_SUCCESS) return draw;
    if (end != SULFUR_STATUS_SUCCESS) return end;
    return sulfur_graphics_target_wait(*target);
}

sulfur_status sulfur_graphics_svg_rasterize(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_image **image)
{
    if (graphics == NULL || svg == NULL || options == NULL || image == NULL ||
        options->width == 0U || options->height == 0U)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    *image = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(graphics, svg, options, &target);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_image_internal_create(options->width, options->height,
            image);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_target_read_rgba8(target, (*image)->pixels,
            (*image)->info.byte_count);
    sulfur_graphics_target_destroy(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(*image);
        *image = NULL;
    }
    return status;
}

sulfur_status sulfur_graphics_svg_rasterize_natural(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    sulfur_image **image)
{
    if (graphics == NULL || svg == NULL || image == NULL)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_svg_info info = {0};
    sulfur_status status = sulfur_svg_get_info(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (!info.has_intrinsic_pixels ||
        info.intrinsic_pixel_width > UINT32_MAX ||
        info.intrinsic_pixel_height > UINT32_MAX)
        return SULFUR_STATUS_INVALID_RANGE;
    sulfur_svg_raster_options options = {
        .width = (uint32_t)ceil(info.intrinsic_pixel_width),
        .height = (uint32_t)ceil(info.intrinsic_pixel_height),
    };
    return sulfur_graphics_svg_rasterize(graphics, svg, &options, image);
}

sulfur_status sulfur_graphics_texture_create_from_svg(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    uint32_t width, uint32_t height, sulfur_graphics_texture **texture)
{
    if (graphics == NULL || svg == NULL || texture == NULL || width == 0U ||
        height == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_svg_raster_options options = {.width = width, .height = height};
    return sulfur_graphics_texture_create_from_svg_options(graphics, svg,
        &options, texture);
}

sulfur_status sulfur_graphics_texture_create_from_svg_options(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    const sulfur_svg_raster_options *options,
    sulfur_graphics_texture **texture)
{
    if (graphics == NULL || svg == NULL || options == NULL || texture == NULL ||
        options->width == 0U || options->height == 0U)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    *texture = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(graphics, svg, options, &target);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_target_take_texture(target, texture);
    sulfur_graphics_target_destroy(target);
    return status;
}

sulfur_status sulfur_graphics_texture_update_from_svg(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    const sulfur_svg *svg)
{
    if (texture == NULL || svg == NULL || region.width == 0U ||
        region.height == 0U || texture->owner_target != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg_raster_options options = {
        .width = region.width, .height = region.height,
    };
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(texture->context, svg, &options,
        &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_copy_from_target(texture, region,
            target);
    }
    sulfur_graphics_target_destroy(target);
    return status;
}

sulfur_status sulfur_graphics_sprite_geometry_create_from_svg(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    uint32_t width, uint32_t height,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite)
{
    if (graphics == NULL || svg == NULL || sprite == NULL || width == 0U ||
        height == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    *sprite = NULL;
    sulfur_svg_raster_options options = {.width = width, .height = height};
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_graphics_svg_rasterize(graphics, svg,
        &options, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(graphics, width,
            height, image->pixels, settings, required_vertices, sprite);
    }
    sulfur_image_destroy(image);
    return status;
}

sulfur_status sulfur_graphics_sprite_geometry_update_from_svg(
    sulfur_graphics_sprite_geometry *sprite, const sulfur_svg *svg,
    uint32_t width, uint32_t height,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, bool *regenerated)
{
    if (sprite == NULL || svg == NULL || width == 0U || height == 0U)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_svg_raster_options options = {.width = width, .height = height};
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_graphics_svg_rasterize(sprite->context,
        svg, &options, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, width,
            height, image->pixels, settings, required_vertices, regenerated);
    }
    sulfur_image_destroy(image);
    return status;
}
