#define _GNU_SOURCE
#include "fields_internal.h"

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct field_shape {
    unsigned tuple, bytes;
    bool multi, color, real, wide;
} field_shape;

static const field_shape shapes[] = {
    [SULFUR_X3D_SFINT32] = {1, sizeof(int32_t), false, false, false, false},
    [SULFUR_X3D_SFFLOAT] = {1, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFDOUBLE] = {1, sizeof(double), false, false, true, true},
    [SULFUR_X3D_SFTIME] = {1, sizeof(double), false, false, true, true},
    [SULFUR_X3D_SFVEC2F] = {2, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFVEC3F] = {3, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFVEC3D] = {3, sizeof(double), false, false, true, true},
    [SULFUR_X3D_SFVEC4F] = {4, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFROTATION] = {4, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFCOLOR] = {3, sizeof(double), false, true, true, false},
    [SULFUR_X3D_SFCOLORRGBA] = {4, sizeof(double), false, true, true, false},
    [SULFUR_X3D_MFINT32] = {1, sizeof(int32_t), true, false, false, false},
    [SULFUR_X3D_MFFLOAT] = {1, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFDOUBLE] = {1, sizeof(double), true, false, true, true},
    [SULFUR_X3D_MFTIME] = {1, sizeof(double), true, false, true, true},
    [SULFUR_X3D_MFVEC2F] = {2, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC3F] = {3, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC3D] = {3, sizeof(double), true, false, true, true},
    [SULFUR_X3D_MFCOLOR] = {3, sizeof(double), true, true, true, false},
    [SULFUR_X3D_MFCOLORRGBA] = {4, sizeof(double), true, true, true, false},
    [SULFUR_X3D_MFROTATION] = {4, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC2D] = {2, sizeof(double), true, false, true, true},
    [SULFUR_X3D_SFVEC2D] = {2, sizeof(double), false, false, true, true},
    [SULFUR_X3D_SFVEC4D] = {4, sizeof(double), false, false, true, true},
    [SULFUR_X3D_MFVEC4F] = {4, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC4D] = {4, sizeof(double), true, false, true, true},
    [SULFUR_X3D_SFMATRIX3F] = {9, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFMATRIX3D] = {9, sizeof(double), false, false, true, true},
    [SULFUR_X3D_SFMATRIX4F] = {16, sizeof(double), false, false, true, false},
    [SULFUR_X3D_SFMATRIX4D] = {16, sizeof(double), false, false, true, true},
    [SULFUR_X3D_MFMATRIX3F] = {9, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFMATRIX3D] = {9, sizeof(double), true, false, true, true},
    [SULFUR_X3D_MFMATRIX4F] = {16, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFMATRIX4D] = {16, sizeof(double), true, false, true, true},
};

unsigned x3d_numeric_field_shape(sulfur_x3d_field_type type, bool *multiple, bool *integer, bool *color)
{
    const field_shape shape = (unsigned)type < sizeof(shapes)/sizeof(*shapes) ? shapes[type] : (field_shape){0};
    *multiple = shape.multi;
    *integer = !shape.real;
    *color = shape.color;
    return shape.tuple;
}

static const char *space(const char *text)
{
    return text + strspn(text, " \t\r\n");
}

static bool delimiter(char c)
{
    return c == '\0' || c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static const char *next_value(const char *text)
{
    text = space(text);
    return *text == ',' ? space(text + 1) : text;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool x3d_number(const char *text, const char **end, locale_t locale, double *number)
{
    const char *cursor = text;
    if (*cursor == '-' || *cursor == '+') {
        ++cursor;
    }
    const char *start = cursor;
    while (digit(*cursor)) {
        ++cursor;
    }
    bool digits = cursor != start;
    if (*cursor == '.') {
        ++cursor;
        start = cursor;
        while (digit(*cursor)) {
            ++cursor;
        }
        digits |= cursor != start;
    }
    if (!digits) {
        return false;
    }
    if (*cursor == 'e' || *cursor == 'E') {
        ++cursor;
        if (*cursor == '-' || *cursor == '+') {
            ++cursor;
        }
        start = cursor;
        while (digit(*cursor)) {
            ++cursor;
        }
        if (cursor == start) {
            return false;
        }
    }
    if (!delimiter(*cursor)) {
        return false;
    }
    char *parsed;
    errno = 0;
    const double result = strtod_l(text, &parsed, locale);
    if (parsed != cursor || !isfinite(result) || (errno == ERANGE && result == 0.0)) {
        return false;
    }
    *number = result;
    *end = cursor;
    return true;
}

static int hex_digit(char c)
{
    if (digit(c)) {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

static bool integer(const char *text, const char **end, bool pixel, uint32_t *value)
{
    const bool negative = *text == '-';
    if (*text == '-' || *text == '+') {
        ++text;
    }
    if (negative && pixel) {
        return false;
    }
    unsigned base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
    }
    const uint32_t limit = pixel || (base == 16 && !negative) ? UINT32_MAX
        : negative ? (uint32_t)INT32_MAX + 1U : (uint32_t)INT32_MAX;
    uint32_t result = 0;
    const char *start = text;
    for (int digit_value; (digit_value = hex_digit(*text)) >= 0 && (unsigned)digit_value < base; ++text) {
        if (result > (limit - (unsigned)digit_value) / base) {
            return false;
        }
        result = result * base + (unsigned)digit_value;
    }
    if (text == start || !delimiter(*text)) {
        return false;
    }
    *end = text;
    *value = negative ? 0U - result : result;
    return true;
}

static sulfur_status numeric_values(sulfur_x3d_field *field, size_t max, locale_t locale,
    void *(*allocate)(void *, size_t), void *user)
{
    const field_shape shape = shapes[field->type];
    size_t count = 0;
    void *storage = NULL;
    for (unsigned pass = 0; pass < 2; ++pass) {
        const char *cursor = space(field->raw);
        size_t index = 0;
        while (*cursor != '\0') {
            if (index == max) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (shape.real) {
                double value;
                if (!x3d_number(cursor, &cursor, locale, &value) ||
                    (!shape.wide && (value < -FLT_MAX || value > FLT_MAX ||
                    (value != 0.0 && (float)value == 0.0f))) ||
                    (shape.color && (value < 0.0 || value > 1.0))) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (storage != NULL) {
                    ((double *)storage)[index] = shape.wide ? value : (double)(float)value;
                }
            } else {
                uint32_t value;
                if (!integer(cursor, &cursor, false, &value)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (storage != NULL) {
                    ((int32_t *)storage)[index] = (int32_t)value;
                }
            }
            ++index;
            const bool comma = *space(cursor) == ',';
            cursor = next_value(cursor);
            if (comma && (!shape.multi || index % shape.tuple != 0 || *cursor == '\0')) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (pass == 0) {
            if (index % shape.tuple != 0 || (!shape.multi && index != shape.tuple)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            count = index;
            if (count == 0) {
                break;
            }
            if (count > SIZE_MAX / shape.bytes) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            storage = allocate(user, count * shape.bytes);
            if (storage == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (shape.real) {
                field->value.numbers = storage;
            } else {
                field->value.integers = storage;
            }
        }
    }
    field->tuple_size = shape.tuple;
    field->count = count / shape.tuple;
    return SULFUR_STATUS_SUCCESS;
}

static bool string_character(const char **cursor, char quote, char *value)
{
    const char *text = *cursor;
    if (*text == '\\') {
        ++text;
        if (*text != '\\' && *text != '"' && (*text != '\'' || quote != '\'')) {
            return false;
        }
    } else if (*text == '\0' || (*text == '"' && quote != '\0')) {
        return false;
    }
    *value = *text;
    *cursor = text + 1;
    return true;
}

static sulfur_status string_values(sulfur_x3d_field *field, size_t max,
    void *(*allocate)(void *, size_t), void *user)
{
    const bool multi = field->type == SULFUR_X3D_MFSTRING;
    const char *start = multi ? space(field->raw) : field->raw;
    const bool quoted = multi && (*start == '"' || *start == '\'');
    const char **strings = NULL;
    char *output = NULL;
    for (unsigned pass = 0; pass < 2; ++pass) {
        const char *cursor = quoted || (multi && *start == '\0') ? start : field->raw;
        size_t count = 0, bytes = 0;
        while (*cursor != '\0' || (!multi && count == 0)) {
            if (count == max) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const char quote = quoted ? *cursor++ : '\0';
            if (quoted && quote != '"' && quote != '\'') {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (strings != NULL) {
                strings[count] = output + bytes;
            }
            ++count;
            while (*cursor != quote) {
                char value;
                if (!string_character(&cursor, quote, &value)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (output != NULL) {
                    output[bytes] = value;
                }
                ++bytes;
            }
            if (output != NULL) {
                output[bytes] = '\0';
            }
            ++bytes;
            if (quoted) {
                ++cursor;
                if (*cursor != '\0' && space(cursor) == cursor) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                cursor = space(cursor);
            }
        }
        if (pass == 0) {
            field->tuple_size = 1;
            field->count = count;
            if (count == 0) {
                break;
            }
            if (count > (SIZE_MAX - bytes) / sizeof(*strings)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            strings = allocate(user, count * sizeof(*strings) + bytes);
            if (strings == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            output = (char *)(strings + count);
            field->value.strings = strings;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status image_value(sulfur_x3d_field *field, size_t max,
    void *(*allocate)(void *, size_t), void *user)
{
    const bool multiple = field->type == SULFUR_X3D_MFIMAGE;
    sulfur_x3d_image_field *images = NULL;
    uint32_t *pixels = NULL;
    for (unsigned pass = 0; pass < 2; ++pass) {
        const char *cursor = space(field->raw);
        size_t image_count = 0, pixel_count = 0, remaining = max;
        while (*cursor != '\0') {
            if (remaining < 3) return SULFUR_STATUS_INVALID_RANGE;
            uint32_t dimensions[3];
            for (size_t i = 0; i < 3; ++i) {
                if (!integer(cursor,&cursor,true,&dimensions[i]) || dimensions[i] > INT32_MAX)
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                cursor = space(cursor);
            }
            const uint32_t width = dimensions[0], height = dimensions[1], components = dimensions[2];
            if (components > 4 || ((width == 0 || height == 0 || components == 0) &&
                (width != 0 || height != 0 || components != 0))) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (height != 0 && width > (remaining-3)/height) return SULFUR_STATUS_INVALID_RANGE;
            const size_t count = (size_t)width*height;
            const uint32_t limit = components == 4 ? UINT32_MAX : (1U << (8U*components))-1U;
            for (size_t i = 0; i < count; ++i) {
                uint32_t value;
                if (!integer(cursor,&cursor,*cursor != '-',&value) || value > limit)
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                if (pixels != NULL) pixels[pixel_count+i] = value;
                cursor = space(cursor);
            }
            if (pass != 0) {
                sulfur_x3d_image_field *image = multiple ? &images[image_count] : &field->value.image;
                *image = (sulfur_x3d_image_field){width,height,components,count != 0 ? pixels+pixel_count : NULL};
            }
            ++image_count;
            pixel_count += count;
            remaining -= count+3;
            if (!multiple && *cursor != '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
            if (multiple && *cursor == ',') {
                cursor = space(cursor+1);
                if (*cursor == '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (!multiple && image_count != 1) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (pass == 0) {
            const size_t headers = multiple ? image_count : 0;
            if (headers > SIZE_MAX/sizeof(*images) ||
                pixel_count > (SIZE_MAX-headers*sizeof(*images))/sizeof(*pixels))
                return SULFUR_STATUS_INVALID_RANGE;
            const size_t bytes = headers*sizeof(*images)+pixel_count*sizeof(*pixels);
            if (bytes != 0) {
                images = allocate(user,bytes);
                if (images == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                pixels = (uint32_t *)(images+headers);
            }
            field->count = multiple ? image_count : pixel_count;
            field->tuple_size = 1;
            if (multiple) field->value.images = images;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_field_decode(sulfur_x3d_field *field, size_t max, locale_t locale,
    void *(*allocate)(void *, size_t), void *user)
{
    switch (field->type) {
    case SULFUR_X3D_RAW: return SULFUR_STATUS_SUCCESS;
    case SULFUR_X3D_MFNODE: return field->raw[strspn(field->raw," \t\r\n")] == '\0' ?
        SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_X3D_SFNODE: return strcmp(space(field->raw),"NULL") == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_X3D_SFBOOL: {
        if (max == 0) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const char *start = space(field->raw);
        const size_t length = strcspn(start, " \t\r\n");
        if (*space(start + length) != '\0') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool yes = length == 4 && memcmp(start, "true", 4) == 0;
        const bool no = length == 5 && memcmp(start, "false", 5) == 0;
        if (!yes && !no) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        field->value.boolean = yes;
        field->count = field->tuple_size = 1;
        return SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_X3D_SFSTRING:
    case SULFUR_X3D_MFSTRING: return string_values(field, max, allocate, user);
    case SULFUR_X3D_MFBOOL: {
        size_t count = 0;
        bool *values = NULL;
        for (unsigned pass = 0; pass < 2; ++pass) {
            size_t i = 0;
            const char *at = field->raw;
            for (at += strspn(at," ,\t\r\n"); *at != '\0'; at += strspn(at," ,\t\r\n")) {
                const size_t length = strcspn(at," ,\t\r\n");
                const bool yes = length == 4 && memcmp(at,"true",4) == 0;
                if (!yes && (length != 5 || memcmp(at,"false",5) != 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
                if (i == max) return SULFUR_STATUS_INVALID_RANGE;
                if (values != NULL) values[i] = yes;
                ++i;
                at += length;
            }
            count = i;
            if (pass == 0 && count != 0) {
                values = allocate(user,count*sizeof(*values));
                if (values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        field->value.booleans = values;
        field->count = count;
        field->tuple_size = 1;
        return SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_X3D_SFIMAGE:
    case SULFUR_X3D_MFIMAGE: return image_value(field, max, allocate, user);
    default: return numeric_values(field, max, locale, allocate, user);
    }
}

typedef struct standalone_field {
    sulfur_x3d_field field;
    void *storage;
    char raw[];
} standalone_field;

static void *allocate_field(void *user, size_t bytes)
{
    standalone_field *field = user;
    field->storage = malloc(bytes);
    return field->storage;
}

sulfur_status sulfur_x3d_field_parse(sulfur_x3d_field_type type, const char *raw,
    size_t max_values, sulfur_x3d_field **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (raw == NULL || (unsigned)type > SULFUR_X3D_MFIMAGE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t length = strlen(raw);
    if (length >= SIZE_MAX - sizeof(standalone_field)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    standalone_field *field = malloc(sizeof(*field) + length + 1);
    if (field == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    field->storage = NULL;
    field->field = (sulfur_x3d_field){.raw = field->raw, .type = type};
    memcpy(field->raw, raw, length + 1);
    locale_t locale = newlocale(LC_NUMERIC_MASK, "C", NULL);
    sulfur_status status = locale == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
        : x3d_field_decode(&field->field, max_values, locale, allocate_field, field);
    if (locale != NULL) {
        freelocale(locale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = &field->field;
    } else {
        sulfur_x3d_field_destroy(&field->field);
    }
    return status;
}

void sulfur_x3d_field_destroy(sulfur_x3d_field *field)
{
    if (field == NULL) {
        return;
    }
    standalone_field *owned = (standalone_field *)field;
    free(owned->storage);
    free(owned);
}

typedef struct node_type {
    const char *name, *container;
    const sulfur_x3d_field_definition *attributes;
} node_type;

#define FIELD(name, type) {#name, SULFUR_X3D_##type, SULFUR_X3D_INITIALIZE_ONLY, 0}
#define INPUT(name, type) {#name, SULFUR_X3D_##type, SULFUR_X3D_INPUT_ONLY, 0}
#define OUTPUT(name, type) {#name, SULFUR_X3D_##type, SULFUR_X3D_OUTPUT_ONLY, 0}
#define IO(name, type) {#name, SULFUR_X3D_##type, SULFUR_X3D_INPUT_OUTPUT, 0}
#define IO4(name, type) {#name, SULFUR_X3D_##type, SULFUR_X3D_INPUT_OUTPUT, 4}
#define BINDABLE INPUT(set_bind, SFBOOL), OUTPUT(bindTime, SFTIME), OUTPUT(isBound, SFBOOL)
#define NODE(name, container, ...) {#name, #container, (const sulfur_x3d_field_definition[]){__VA_ARGS__ __VA_OPT__(,) {NULL, SULFUR_X3D_RAW, SULFUR_X3D_INITIALIZE_ONLY, 0}}}
#define BOUNDS FIELD(bboxCenter, SFVEC3F), FIELD(bboxSize, SFVEC3F), FIELD(bboxDisplay, SFBOOL), FIELD(visible, SFBOOL)
#define GEOMETRY FIELD(solid, SFBOOL), FIELD(ccw, SFBOOL)
#define COMPOSED GEOMETRY, FIELD(colorPerVertex, SFBOOL), FIELD(normalPerVertex, SFBOOL)
#define LIGHT IO(ambientIntensity, SFFLOAT), IO(color, SFCOLOR), IO(global, SFBOOL), \
    IO(intensity, SFFLOAT), IO(on, SFBOOL), IO4(shadowIntensity, SFFLOAT), IO4(shadows, SFBOOL)
#define VIEW BINDABLE, IO(centerOfRotation, SFVEC3F), IO(description, SFSTRING), IO(jump, SFBOOL), \
    IO(orientation, SFROTATION), IO(position, SFVEC3F), IO(retainUserOffsets, SFBOOL), \
    IO4(nearDistance, SFFLOAT), IO4(farDistance, SFFLOAT), IO4(viewAll, SFBOOL)
#define MATERIAL IO(emissiveColor, SFCOLOR), IO(transparency, SFFLOAT), IO(emissiveTextureMapping, SFSTRING)
#define NORMAL_MAP IO(normalScale, SFFLOAT), IO(normalTextureMapping, SFSTRING)
#define URL_OBJECT IO(url, MFSTRING), IO(load, SFBOOL), IO4(autoRefresh, SFTIME), \
    IO4(autoRefreshTimeLimit, SFTIME), IO(description, SFSTRING)
#define TEXTURE FIELD(repeatS, SFBOOL), FIELD(repeatT, SFBOOL)
#define NURBS_CURVE FIELD(weight, MFDOUBLE), FIELD(knot, MFDOUBLE), FIELD(order, SFINT32), FIELD(closed, SFBOOL)
#define NURBS_GRID FIELD(weight, MFDOUBLE), FIELD(uDimension, SFINT32), FIELD(vDimension, SFINT32), \
    FIELD(uOrder, SFINT32), FIELD(vOrder, SFINT32), FIELD(uKnot, MFDOUBLE), FIELD(vKnot, MFDOUBLE)
#define NURBS_SURFACE NURBS_GRID, FIELD(uClosed, SFBOOL), FIELD(vClosed, SFBOOL), \
    FIELD(uTessellation, SFINT32), FIELD(vTessellation, SFINT32), FIELD(solid, SFBOOL)

#define INTERPOLATOR(output) INPUT(set_fraction, SFFLOAT), IO(key, MFFLOAT), OUTPUT(value_changed, output)
#define SPLINE(velocity) IO(keyVelocity, velocity), IO(closed, SFBOOL), IO(normalizeVelocity, SFBOOL)
#define NURBS_INTERPOLATOR(output) INPUT(set_fraction, SFFLOAT), OUTPUT(value_changed, output), \
    IO(knot, MFDOUBLE), IO(order, SFINT32), IO(weight, MFDOUBLE)

#define GROUP_CHILDREN INPUT(addChildren, MFNODE), INPUT(removeChildren, MFNODE), IO(children, MFNODE)
#define TRANSFORM_FIELDS IO(center, SFVEC3F), IO(rotation, SFROTATION), IO(scale, SFVEC3F), \
    IO(scaleOrientation, SFROTATION), IO(translation, SFVEC3F)
#define HANIM_FIELDS FIELD(bboxCenter, SFVEC3F), FIELD(bboxSize, SFVEC3F), IO4(bboxDisplay, SFBOOL), \
    IO4(visible, SFBOOL), IO(name, SFSTRING), IO4(description, SFSTRING), IO(metadata, SFNODE)
#define SENSOR IO(enabled, SFBOOL), IO(description, SFSTRING), OUTPUT(isActive, SFBOOL)
#define POINTING_SENSOR SENSOR, OUTPUT(isOver, SFBOOL)
#define DRAG_SENSOR POINTING_SENSOR, IO(autoOffset, SFBOOL), OUTPUT(trackPoint_changed, SFVEC3F)
#define ENVIRONMENT_SENSOR SENSOR, IO(center, SFVEC3F), IO(size, SFVEC3F), OUTPUT(enterTime, SFTIME), OUTPUT(exitTime, SFTIME)
#define SENSOR_POSE OUTPUT(position_changed, SFVEC3F), OUTPUT(orientation_changed, SFROTATION)

static const node_type node_types[] = {
    NODE(ROUTE, children, FIELD(fromNode, SFSTRING), FIELD(fromField, SFSTRING), FIELD(toNode, SFSTRING), FIELD(toField, SFSTRING)),
    NODE(IMPORT, children, FIELD(inlineDEF, SFSTRING), FIELD(importedDEF, SFSTRING), FIELD(exportedDEF, SFSTRING), FIELD(AS, SFSTRING)),
    NODE(EXPORT, children, FIELD(localDEF, SFSTRING), FIELD(AS, SFSTRING)),
    NODE(ProtoDeclare, children, FIELD(name, SFSTRING), FIELD(appinfo, SFSTRING), FIELD(documentation, SFSTRING)),
    NODE(ExternProtoDeclare, children, FIELD(name, SFSTRING), FIELD(url, MFSTRING), FIELD(appinfo, SFSTRING),
        FIELD(documentation, SFSTRING)),
    NODE(ProtoInterface, children),
    NODE(ProtoBody, children),
    NODE(ProtoInstance, children, FIELD(name, SFSTRING)),
    NODE(field, children, FIELD(name, SFSTRING), FIELD(type, SFSTRING), FIELD(accessType, SFSTRING),
        FIELD(value, RAW), FIELD(appinfo, SFSTRING), FIELD(documentation, SFSTRING)),
    NODE(fieldValue, children, FIELD(name, SFSTRING), FIELD(value, RAW)),
    NODE(IS, children),
    NODE(connect, children, FIELD(nodeField, SFSTRING), FIELD(protoField, SFSTRING)),
    NODE(Switch, children, BOUNDS, GROUP_CHILDREN, IO(whichChoice, SFINT32)),
    NODE(TouchSensor, children, POINTING_SENSOR, OUTPUT(touchTime, SFTIME),
        OUTPUT(hitPoint_changed, SFVEC3F), OUTPUT(hitNormal_changed, SFVEC3F), OUTPUT(hitTexCoord_changed, SFVEC2F)),
    NODE(PlaneSensor, children, DRAG_SENSOR, IO(axisRotation, SFROTATION), IO(minPosition, SFVEC2F),
        IO(maxPosition, SFVEC2F), IO(offset, SFVEC3F), OUTPUT(translation_changed, SFVEC3F)),
    NODE(CylinderSensor, children, DRAG_SENSOR, IO(axisRotation, SFROTATION), IO(diskAngle, SFFLOAT),
        IO(minAngle, SFFLOAT), IO(maxAngle, SFFLOAT), IO(offset, SFFLOAT), OUTPUT(rotation_changed, SFROTATION)),
    NODE(SphereSensor, children, DRAG_SENSOR, IO(offset, SFROTATION), OUTPUT(rotation_changed, SFROTATION)),
    NODE(KeySensor, children, SENSOR, OUTPUT(actionKeyPress, SFINT32), OUTPUT(actionKeyRelease, SFINT32),
        OUTPUT(keyPress, SFSTRING), OUTPUT(keyRelease, SFSTRING), OUTPUT(shiftKey, SFBOOL), OUTPUT(controlKey, SFBOOL),
        OUTPUT(altKey, SFBOOL)),
    NODE(StringSensor, children, SENSOR, IO(deletionAllowed, SFBOOL), OUTPUT(enteredText, SFSTRING), OUTPUT(finalText, SFSTRING)),
    NODE(ProximitySensor, children, ENVIRONMENT_SENSOR, SENSOR_POSE, OUTPUT(centerOfRotation_changed, SFVEC3F)),
    NODE(VisibilitySensor, children, ENVIRONMENT_SENSOR),
    NODE(TransformSensor, children, ENVIRONMENT_SENSOR, SENSOR_POSE, IO(targetObject, SFNODE)),
    NODE(BooleanFilter, children, INPUT(set_boolean, SFBOOL), OUTPUT(inputTrue, SFBOOL), OUTPUT(inputFalse, SFBOOL),
        OUTPUT(inputNegate, SFBOOL)),
    NODE(BooleanToggle, children, INPUT(set_boolean, SFBOOL), IO(toggle, SFBOOL)),
    NODE(TimeTrigger, children, INPUT(set_boolean, SFBOOL), OUTPUT(triggerTime, SFTIME)),
    NODE(BooleanTrigger, children, INPUT(set_triggerTime, SFTIME), OUTPUT(triggerTrue, SFBOOL)),
    NODE(IntegerTrigger, children, INPUT(set_boolean, SFBOOL), IO(integerKey, SFINT32), OUTPUT(triggerValue, SFINT32)),
    NODE(IntegerSequencer, children, INPUT(next, SFBOOL), INPUT(previous, SFBOOL), INPUT(set_fraction, SFFLOAT),
        IO(key, MFFLOAT), IO(keyValue, MFINT32), OUTPUT(value_changed, SFINT32)),
    NODE(Group, children, BOUNDS, GROUP_CHILDREN),
    NODE(Anchor, children, BOUNDS, GROUP_CHILDREN, URL_OBJECT, IO(parameter, MFSTRING)),
    NODE(Collision, children, BOUNDS, GROUP_CHILDREN, IO(enabled, SFBOOL), FIELD(proxy, SFNODE), OUTPUT(isActive, SFBOOL), OUTPUT(collideTime, SFTIME)),
    NODE(RigidBodyCollection, children, BOUNDS, IO(bodies, MFNODE), IO(joints, MFNODE), IO(collider, SFNODE),
        IO(enabled, SFBOOL), IO(gravity, SFVEC3F), IO(iterations, SFINT32), IO(autoDisable, SFBOOL),
        IO(constantForceMix, SFFLOAT), IO(contactSurfaceThickness, SFFLOAT), IO(errorCorrection, SFFLOAT),
        IO(maxCorrectionSpeed, SFFLOAT), IO(disableAngularSpeed, SFFLOAT), IO(disableLinearSpeed, SFFLOAT),
        IO(disableTime, SFTIME), IO(preferAccuracy, SFBOOL)),
    NODE(RigidBody, bodies, BOUNDS, IO(geometry, MFNODE), IO(massDensityModel, SFNODE), IO(enabled, SFBOOL),
        IO(fixed, SFBOOL), IO(position, SFVEC3F), IO(orientation, SFROTATION), IO(mass, SFFLOAT),
        IO(linearVelocity, SFVEC3F), IO(angularVelocity, SFVEC3F), IO(inertia, SFMATRIX3F),
        IO(centerOfMass, SFVEC3F), IO(useGlobalGravity, SFBOOL), IO(useFiniteRotation, SFBOOL),
        IO(finiteRotationAxis, SFVEC3F), IO(forces, MFVEC3F), IO(torques, MFVEC3F), IO(autoDamp, SFBOOL),
        IO(linearDampingFactor, SFFLOAT), IO(angularDampingFactor, SFFLOAT), IO(autoDisable, SFBOOL),
        IO(disableAngularSpeed, SFFLOAT), IO(disableLinearSpeed, SFFLOAT), IO(disableTime, SFTIME)),
    NODE(CollidableShape, geometry, BOUNDS, IO(enabled, SFBOOL), IO(translation, SFVEC3F),
        IO(rotation, SFROTATION), FIELD(shape, SFNODE)),
    NODE(Billboard, children, BOUNDS, GROUP_CHILDREN, IO(axisOfRotation, SFVEC3F)),
    NODE(LOD, children, BOUNDS, GROUP_CHILDREN, FIELD(center, SFVEC3F), FIELD(range, MFFLOAT), FIELD(forceTransitions, SFBOOL),
        OUTPUT(level_changed, SFINT32)),
    NODE(LoadSensor, children, SENSOR, IO(timeOut, SFTIME), IO(watchList, MFNODE), OUTPUT(isLoaded, SFBOOL),
        OUTPUT(loadTime, SFTIME), OUTPUT(progress, SFFLOAT)),
    NODE(Transform, children, BOUNDS, GROUP_CHILDREN, TRANSFORM_FIELDS),
    NODE(HAnimHumanoid, children, HANIM_FIELDS, TRANSFORM_FIELDS, IO(info, MFSTRING), IO(joints, MFNODE),
        IO(segments, MFNODE), IO(sites, MFNODE), IO(skeleton, MFNODE), IO(viewpoints, MFNODE), IO(version, SFSTRING),
        IO4(loa, SFINT32), IO4(skeletalConfiguration, SFSTRING), IO4(jointBindingPositions, MFVEC3F),
        IO4(jointBindingRotations, MFROTATION), IO4(jointBindingScales, MFVEC3F), IO(skin, MFNODE),
        IO(skinCoord, SFNODE), IO(skinNormal, SFNODE), IO4(skinBindingCoords, SFNODE), IO4(skinBindingNormals, SFNODE),
        IO4(motions, MFNODE), IO4(motionsEnabled, MFBOOL)),
    NODE(HAnimMotion, motions, INPUT(next, SFBOOL), INPUT(previous, SFBOOL), IO(channels, SFSTRING),
        IO(channelsEnabled, MFBOOL), IO(description, SFSTRING), IO(enabled, SFBOOL), IO(endFrame, SFINT32),
        IO(frameDuration, SFTIME), IO(frameIncrement, SFINT32), IO(frameIndex, SFINT32), IO(joints, SFSTRING),
        IO(loa, SFINT32), IO(loop, SFBOOL), IO(metadata, SFNODE), IO(name, SFSTRING), IO(startFrame, SFINT32),
        IO(values, MFFLOAT), OUTPUT(cycleTime, SFTIME), OUTPUT(elapsedTime, SFTIME), OUTPUT(frameCount, SFINT32)),
    NODE(HAnimJoint, children, HANIM_FIELDS, GROUP_CHILDREN, TRANSFORM_FIELDS, IO(limitOrientation, SFROTATION),
        IO(llimit, MFFLOAT), IO(ulimit, MFFLOAT), IO(stiffness, MFFLOAT), IO(displacers, MFNODE),
        IO(skinCoordIndex, MFINT32), IO(skinCoordWeight, MFFLOAT)),
    NODE(HAnimSegment, children, HANIM_FIELDS, GROUP_CHILDREN, IO(coord, SFNODE), IO(mass, SFFLOAT),
        IO(centerOfMass, SFVEC3F), IO(momentsOfInertia, MFFLOAT), IO(displacers, MFNODE)),
    NODE(HAnimSite, children, HANIM_FIELDS, GROUP_CHILDREN, TRANSFORM_FIELDS),
    NODE(HAnimDisplacer, displacers, IO(coordIndex, MFINT32), IO(displacements, MFVEC3F), IO(weight, SFFLOAT),
        IO(name, SFSTRING), IO4(description, SFSTRING), IO(metadata, SFNODE)),
    NODE(Shape, children, BOUNDS, FIELD(castShadow, SFBOOL), IO(appearance, SFNODE), IO(geometry, SFNODE)),
    NODE(LineProperties, lineProperties, IO(applied, SFBOOL), IO(linetype, SFINT32), IO(linewidthScaleFactor, SFFLOAT)),
    NODE(AcousticProperties, acousticProperties, IO4(absorption, SFFLOAT), IO4(diffuse, SFFLOAT),
        IO4(refraction, SFFLOAT), IO4(specular, SFFLOAT), IO4(enabled, SFBOOL), IO4(description, SFSTRING)),
    NODE(Appearance, appearance, IO4(acousticProperties, SFNODE), FIELD(alphaMode, SFSTRING), FIELD(alphaCutoff, SFFLOAT),
        IO(material, SFNODE), IO(texture, SFNODE), IO(textureTransform, SFNODE)),
    NODE(Material, material, MATERIAL, NORMAL_MAP, IO(ambientIntensity, SFFLOAT), IO(diffuseColor, SFCOLOR),
        IO(shininess, SFFLOAT), IO(specularColor, SFCOLOR), IO(ambientTextureMapping, SFSTRING),
        IO(diffuseTextureMapping, SFSTRING), IO(shininessTextureMapping, SFSTRING),
        IO(specularTextureMapping, SFSTRING), IO(occlusionStrength, SFFLOAT), IO(occlusionTextureMapping, SFSTRING)),
    NODE(PhysicalMaterial, material, MATERIAL, NORMAL_MAP, IO(baseColor, SFCOLOR), IO(metallic, SFFLOAT),
        IO(roughness, SFFLOAT), IO(occlusionStrength, SFFLOAT), IO(baseTextureMapping, SFSTRING),
        IO(metallicRoughnessTextureMapping, SFSTRING), IO(occlusionTextureMapping, SFSTRING)),
    NODE(UnlitMaterial, material, MATERIAL, NORMAL_MAP),
    NODE(TwoSidedMaterial, material, FIELD(ambientIntensity, SFFLOAT), FIELD(diffuseColor, SFCOLOR),
        FIELD(emissiveColor, SFCOLOR), FIELD(specularColor, SFCOLOR), FIELD(shininess, SFFLOAT),
        FIELD(transparency, SFFLOAT), FIELD(backAmbientIntensity, SFFLOAT), FIELD(backDiffuseColor, SFCOLOR),
        FIELD(backEmissiveColor, SFCOLOR), FIELD(backSpecularColor, SFCOLOR), FIELD(backShininess, SFFLOAT),
        FIELD(backTransparency, SFFLOAT), FIELD(separateBackColor, SFBOOL)),
    NODE(Box, geometry, GEOMETRY, FIELD(size, SFVEC3F)),
    NODE(Sphere, geometry, GEOMETRY, FIELD(radius, SFFLOAT)),
    NODE(Cylinder, geometry, GEOMETRY, FIELD(radius, SFFLOAT), FIELD(height, SFFLOAT),
        FIELD(bottom, SFBOOL), FIELD(side, SFBOOL), FIELD(top, SFBOOL)),
    NODE(Cone, geometry, GEOMETRY, FIELD(bottomRadius, SFFLOAT), FIELD(height, SFFLOAT),
        FIELD(bottom, SFBOOL), FIELD(side, SFBOOL)),
    NODE(ElevationGrid, geometry, GEOMETRY, FIELD(colorPerVertex, SFBOOL), FIELD(normalPerVertex, SFBOOL),
        FIELD(creaseAngle, SFFLOAT), INPUT(set_height, MFFLOAT), FIELD(height, MFFLOAT), FIELD(xDimension, SFINT32),
        FIELD(zDimension, SFINT32), FIELD(xSpacing, SFFLOAT), FIELD(zSpacing, SFFLOAT)),
    NODE(Extrusion, geometry, GEOMETRY, FIELD(beginCap, SFBOOL), FIELD(endCap, SFBOOL),
        FIELD(convex, SFBOOL), FIELD(creaseAngle, SFFLOAT), FIELD(crossSection, MFVEC2F),
        FIELD(spine, MFVEC3F), FIELD(scale, MFVEC2F), FIELD(orientation, MFROTATION),
        INPUT(set_crossSection, MFVEC2F), INPUT(set_spine, MFVEC3F), INPUT(set_scale, MFVEC2F), INPUT(set_orientation, MFROTATION)),
    NODE(Arc2D, geometry, FIELD(radius, SFFLOAT), FIELD(startAngle, SFFLOAT), FIELD(endAngle, SFFLOAT)),
    NODE(ArcClose2D, geometry, FIELD(radius, SFFLOAT), FIELD(startAngle, SFFLOAT), FIELD(endAngle, SFFLOAT),
        FIELD(closureType, SFSTRING), FIELD(solid, SFBOOL)),
    NODE(Circle2D, geometry, FIELD(radius, SFFLOAT)),
    NODE(Disk2D, geometry, FIELD(innerRadius, SFFLOAT), FIELD(outerRadius, SFFLOAT), FIELD(solid, SFBOOL)),
    NODE(Polyline2D, geometry, FIELD(lineSegments, MFVEC2F)),
    NODE(Polypoint2D, geometry, FIELD(point, MFVEC2F)),
    NODE(Rectangle2D, geometry, FIELD(size, SFVEC2F), FIELD(solid, SFBOOL)),
    NODE(TriangleSet2D, geometry, FIELD(vertices, MFVEC2F), FIELD(solid, SFBOOL)),
    NODE(NurbsCurve, geometry, NURBS_CURVE, FIELD(tessellation, SFINT32)),
    NODE(NurbsCurve2D, children, NURBS_CURVE, FIELD(controlPoint, MFVEC2D), FIELD(tessellation, SFINT32)),
    NODE(NurbsPatchSurface, geometry, NURBS_SURFACE),
    NODE(NurbsTextureCoordinate, texCoord, NURBS_GRID, FIELD(controlPoint, MFVEC2F)),
    NODE(NurbsTrimmedSurface, geometry, NURBS_SURFACE),
    NODE(Contour2D, trimmingContour),
    NODE(ContourPolyline2D, children, FIELD(controlPoint, MFVEC2D), FIELD(point, MFVEC2D)),
    NODE(NurbsSweptSurface, geometry, GEOMETRY),
    NODE(NurbsSwungSurface, geometry, GEOMETRY),
    NODE(NurbsSet, children, BOUNDS, FIELD(tessellationScale, SFFLOAT)),
    NODE(IndexedFaceSet, geometry, COMPOSED, FIELD(colorIndex, MFINT32), FIELD(coordIndex, MFINT32),
        INPUT(set_coordIndex, MFINT32), FIELD(normalIndex, MFINT32), FIELD(texCoordIndex, MFINT32),
        FIELD(convex, SFBOOL), FIELD(creaseAngle, SFFLOAT)),
    NODE(TriangleSet, geometry, COMPOSED),
    NODE(IndexedTriangleSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(TriangleStripSet, geometry, COMPOSED, FIELD(stripCount, MFINT32)),
    NODE(IndexedTriangleStripSet, geometry, COMPOSED, FIELD(index, MFINT32), INPUT(set_index, MFINT32)),
    NODE(TriangleFanSet, geometry, COMPOSED, FIELD(fanCount, MFINT32)),
    NODE(IndexedTriangleFanSet, geometry, COMPOSED, FIELD(index, MFINT32), INPUT(set_index, MFINT32)),
    NODE(QuadSet, geometry, COMPOSED),
    NODE(IndexedQuadSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(IndexedLineSet, geometry, FIELD(colorIndex, MFINT32), FIELD(coordIndex, MFINT32),
        INPUT(set_coordIndex, MFINT32), FIELD(colorPerVertex, SFBOOL)),
    NODE(LineSet, geometry, FIELD(vertexCount, MFINT32)),
    NODE(PointSet, geometry),
    NODE(Coordinate, coord, IO(point, MFVEC3F)),
    NODE(CoordinateDouble, coord, IO(point, MFVEC3D)),
    NODE(Normal, normal, IO(vector, MFVEC3F)),
    NODE(Color, color, IO(color, MFCOLOR)),
    NODE(ColorRGBA, color, IO(color, MFCOLORRGBA)),
    NODE(TextureCoordinate, texCoord, IO(point, MFVEC2F), IO(mapping, SFSTRING)),
    NODE(MultiTextureCoordinate, texCoord, IO(texCoord, MFNODE)),
    NODE(Text, geometry, IO(string, MFSTRING), IO(fontStyle, SFNODE), FIELD(length, MFFLOAT),
        FIELD(maxExtent, SFFLOAT), FIELD(solid, SFBOOL)),
    NODE(FontStyle, fontStyle, FIELD(family, MFSTRING), FIELD(style, SFSTRING), FIELD(size, SFFLOAT),
        FIELD(spacing, SFFLOAT), FIELD(horizontal, SFBOOL), FIELD(leftToRight, SFBOOL), FIELD(topToBottom, SFBOOL),
        FIELD(justify, MFSTRING), FIELD(language, SFSTRING)),
    NODE(ImageTexture, texture, TEXTURE, URL_OBJECT),
    NODE(PixelTexture, texture, TEXTURE, FIELD(image, SFIMAGE), FIELD(description, SFSTRING)),
    NODE(TextureProperties, textureProperties, FIELD(anisotropicDegree, SFFLOAT), FIELD(borderColor, SFCOLORRGBA),
        FIELD(borderWidth, SFINT32), FIELD(boundaryModeR, SFSTRING), FIELD(boundaryModeS, SFSTRING),
        FIELD(boundaryModeT, SFSTRING), FIELD(magnificationFilter, SFSTRING), FIELD(minificationFilter, SFSTRING),
        FIELD(textureCompression, SFSTRING), FIELD(texturePriority, SFFLOAT), FIELD(generateMipMaps, SFBOOL)),
    NODE(TextureTransform, textureTransform, IO(center, SFVEC2F), IO(rotation, SFFLOAT),
        IO(scale, SFVEC2F), IO(translation, SFVEC2F), IO(mapping, SFSTRING)),
    NODE(DirectionalLight, children, LIGHT, IO(direction, SFVEC3F)),
    NODE(PointLight, children, LIGHT, IO(attenuation, SFVEC3F), IO(location, SFVEC3F), IO(radius, SFFLOAT)),
    NODE(SpotLight, children, LIGHT, IO(attenuation, SFVEC3F), IO(beamWidth, SFFLOAT),
        IO(cutOffAngle, SFFLOAT), IO(direction, SFVEC3F), IO(location, SFVEC3F), IO(radius, SFFLOAT)),
    NODE(Viewpoint, children, VIEW, IO(fieldOfView, SFFLOAT)),
    NODE(OrthoViewpoint, children, VIEW, IO(fieldOfView, MFFLOAT)),
    NODE(ViewpointGroup, children, FIELD(center, SFVEC3F), FIELD(size, SFVEC3F), FIELD(displayed, SFBOOL),
        FIELD(description, SFSTRING), FIELD(retainUserOffsets, SFBOOL)),
    NODE(Background, children, BINDABLE, IO(groundAngle, MFFLOAT), IO(groundColor, MFCOLOR),
        IO(skyAngle, MFFLOAT), IO(skyColor, MFCOLOR), IO(transparency, SFFLOAT),
        IO(backUrl, MFSTRING), IO(bottomUrl, MFSTRING), IO(frontUrl, MFSTRING),
        IO(leftUrl, MFSTRING), IO(rightUrl, MFSTRING), IO(topUrl, MFSTRING)),
    NODE(TextureBackground, children, BINDABLE, IO(groundAngle, MFFLOAT), IO(groundColor, MFCOLOR),
        IO(skyAngle, MFFLOAT), IO(skyColor, MFCOLOR), IO(transparency, SFFLOAT)),
    NODE(Fog, children, BINDABLE, IO(color, SFCOLOR), IO(fogType, SFSTRING), IO(visibilityRange, SFFLOAT)),
    NODE(LocalFog, children, IO(color, SFCOLOR), IO(fogType, SFSTRING), IO(visibilityRange, SFFLOAT),
        IO(enabled, SFBOOL)),
    NODE(FogCoordinate, fogCoord, FIELD(depth, MFFLOAT)),
    NODE(NavigationInfo, children, BINDABLE, OUTPUT(transitionComplete, SFBOOL), IO(avatarSize, MFFLOAT), IO(headlight, SFBOOL),
        IO(speed, SFFLOAT), IO(transitionTime, SFTIME), IO(transitionType, MFSTRING),
        IO(type, MFSTRING), IO(visibilityLimit, SFFLOAT)),
    NODE(Inline, children, BOUNDS, URL_OBJECT, FIELD(global, SFBOOL)),
    NODE(Script, children, IO(url, MFSTRING), FIELD(directOutput, SFBOOL), FIELD(mustEvaluate, SFBOOL),
        IO(metadata, SFNODE), IO4(load, SFBOOL), IO4(description, SFSTRING),
        IO4(autoRefresh, SFTIME), IO4(autoRefreshTimeLimit, SFTIME)),
    NODE(Sound, children, IO(direction, SFVEC3F), IO(intensity, SFFLOAT), IO(location, SFVEC3F), IO(maxBack, SFFLOAT),
        IO(maxFront, SFFLOAT), IO(minBack, SFFLOAT), IO(minFront, SFFLOAT), IO(priority, SFFLOAT), IO(source, SFNODE),
        FIELD(spatialize, SFBOOL), IO4(description, SFSTRING), IO4(enabled, SFBOOL)),
    NODE(AudioClip, source, IO(description, SFSTRING), IO(url, MFSTRING), IO(loop, SFBOOL), IO(pitch, SFFLOAT),
        IO(startTime, SFTIME), IO(stopTime, SFTIME), IO(pauseTime, SFTIME), IO(resumeTime, SFTIME), IO4(load, SFBOOL),
        IO4(autoRefresh, SFTIME), IO4(autoRefreshTimeLimit, SFTIME), IO4(gain, SFFLOAT), IO4(enabled, SFBOOL),
        OUTPUT(duration_changed, SFTIME), OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(MovieTexture, texture, IO(description, SFSTRING), IO(url, MFSTRING), IO(loop, SFBOOL), IO(speed, SFFLOAT),
        IO(startTime, SFTIME), IO(stopTime, SFTIME), IO(pauseTime, SFTIME), IO(resumeTime, SFTIME), IO4(load, SFBOOL),
        IO(repeatS, SFBOOL), IO(repeatT, SFBOOL), OUTPUT(duration_changed, SFTIME), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(Convolver, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL),
        IO4(buffer, MFFLOAT), IO4(normalize, SFBOOL)),
    NODE(DynamicsCompressor, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL),
        IO4(attack, SFTIME), IO4(release, SFTIME), IO4(knee, SFFLOAT),
        IO4(ratio, SFFLOAT), IO4(threshold, SFFLOAT), OUTPUT(reduction, SFFLOAT)),
    NODE(WaveShaper, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL),
        IO4(curve, MFFLOAT), IO4(oversample, SFSTRING)),
    NODE(Analyser, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL),
        IO4(fftSize, SFINT32), IO4(minDecibels, SFFLOAT),
        IO4(maxDecibels, SFFLOAT), IO4(smoothingTimeConstant, SFFLOAT)),
    NODE(ChannelMerger, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        OUTPUT(channelCount, SFINT32)),
    NODE(ChannelSplitter, children, IO4(children, MFNODE), IO4(outputs, MFNODE), IO4(description, SFSTRING),
        IO4(enabled, SFBOOL), IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        OUTPUT(channelCount, SFINT32)),
    NODE(ChannelSelector, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(channelSelection, SFINT32), OUTPUT(channelCount, SFINT32)),
    NODE(Gain, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(Delay, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(delayTime, SFTIME), IO4(maxDelayTime, SFTIME), IO4(startTime, SFTIME), IO4(stopTime, SFTIME),
        IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(BiquadFilter, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(detune, SFFLOAT), IO4(frequency, SFFLOAT), IO4(qualityFactor, SFFLOAT), IO4(type, SFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        IO4(tailTime, SFTIME), OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(StreamAudioSource, children, IO4(description, SFSTRING), IO4(enabled, SFBOOL), IO4(gain, SFFLOAT),
        IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING), IO4(streamIdentifier, MFSTRING),
        IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME),
        OUTPUT(channelCount, SFINT32), OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(StreamAudioDestination, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(channelCountMode, SFSTRING), IO4(channelInterpretation, SFSTRING),
        IO4(mediaDeviceID, SFSTRING), IO4(streamIdentifier, MFSTRING), OUTPUT(channelCount, SFINT32)),
    NODE(AudioDestination, children, IO4(children, MFNODE), IO4(description, SFSTRING), IO4(enabled, SFBOOL),
        IO4(gain, SFFLOAT), IO4(maxChannelCount, SFINT32), IO4(channelCountMode, SFSTRING),
        IO4(channelInterpretation, SFSTRING), IO4(mediaDeviceID, SFSTRING), OUTPUT(isActive, SFBOOL),
        OUTPUT(channelCount, SFINT32)),
    NODE(BufferAudioSource, source, IO4(autoRefresh, SFTIME), IO4(autoRefreshTimeLimit, SFTIME),
        IO4(buffer, MFFLOAT), IO4(bufferDuration, SFTIME), IO4(channelCountMode, SFSTRING),
        IO4(channelInterpretation, SFSTRING), IO4(description, SFSTRING),
        IO4(detune, SFFLOAT), IO4(enabled, SFBOOL), IO4(gain, SFFLOAT), IO4(load, SFBOOL), IO4(url, MFSTRING),
        IO4(loop, SFBOOL), IO4(loopStart, SFTIME), IO4(loopEnd, SFTIME), IO4(numberOfChannels, SFINT32),
        IO4(playbackRate, SFFLOAT), IO4(sampleRate, SFFLOAT), IO4(startTime, SFTIME), IO4(stopTime, SFTIME),
        IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME), OUTPUT(bufferLength, SFINT32), OUTPUT(channelCount, SFINT32),
        OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(SpatialSound, children, IO4(children, MFNODE), IO4(coneInnerAngle, SFFLOAT), IO4(coneOuterAngle, SFFLOAT),
        IO4(coneOuterGain, SFFLOAT), IO4(description, SFSTRING), IO4(direction, SFVEC3F), IO4(distanceModel, SFSTRING),
        IO4(dopplerEnabled, SFBOOL), IO4(enabled, SFBOOL), IO4(enableHRTF, SFBOOL), IO4(gain, SFFLOAT),
        IO4(intensity, SFFLOAT), IO4(location, SFVEC3F), IO4(maxDistance, SFFLOAT), IO4(priority, SFFLOAT),
        IO4(referenceDistance, SFFLOAT), IO4(rolloffFactor, SFFLOAT), FIELD(spatialize, SFBOOL)),
    NODE(ListenerPointSource, source, IO4(description, SFSTRING), IO4(enabled, SFBOOL), IO4(gain, SFINT32),
        IO4(dopplerEnabled, SFBOOL), IO4(interauralDistance, SFFLOAT), IO4(orientation, SFROTATION),
        IO4(position, SFVEC3F), IO4(trackCurrentView, SFBOOL), IO4(startTime, SFTIME), IO4(stopTime, SFTIME),
        IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME), OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL),
        OUTPUT(isPaused, SFBOOL)),
    NODE(OscillatorSource, source, IO4(description, SFSTRING), IO4(enabled, SFBOOL), IO4(gain, SFFLOAT),
        IO4(detune, SFFLOAT), IO4(frequency, SFFLOAT), IO4(periodicWave, SFNODE), IO4(startTime, SFTIME),
        IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME), IO4(resumeTime, SFTIME), OUTPUT(elapsedTime, SFTIME),
        OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(PeriodicWave, periodicWave, IO4(description, SFSTRING), IO4(enabled, SFBOOL), IO4(optionsReal, MFFLOAT),
        IO4(optionsImag, MFFLOAT), IO4(type, SFSTRING)),
    NODE(MicrophoneSource, source, IO4(description, SFSTRING), IO4(enabled, SFBOOL), IO4(gain, SFFLOAT),
        IO4(mediaDeviceID, SFSTRING), IO4(startTime, SFTIME), IO4(stopTime, SFTIME), IO4(pauseTime, SFTIME),
        IO4(resumeTime, SFTIME), OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL)),
    NODE(TimeSensor, children, OUTPUT(fraction_changed, SFFLOAT), OUTPUT(time, SFTIME),
        OUTPUT(cycleTime, SFTIME), OUTPUT(elapsedTime, SFTIME), OUTPUT(isActive, SFBOOL), OUTPUT(isPaused, SFBOOL), IO(cycleInterval, SFTIME), IO(enabled, SFBOOL), IO(loop, SFBOOL),
        IO(startTime, SFTIME), IO(stopTime, SFTIME), IO(pauseTime, SFTIME), IO(resumeTime, SFTIME),
        IO(description, SFSTRING)),
    NODE(ScalarInterpolator, children, INTERPOLATOR(SFFLOAT), IO(keyValue, MFFLOAT)),
    NODE(PositionInterpolator, children, INTERPOLATOR(SFVEC3F), IO(keyValue, MFVEC3F)),
    NODE(PositionInterpolator2D, children, INTERPOLATOR(SFVEC2F), IO(keyValue, MFVEC2F)),
    NODE(OrientationInterpolator, children, INTERPOLATOR(SFROTATION), IO(keyValue, MFROTATION)),
    NODE(ColorInterpolator, children, INTERPOLATOR(SFCOLOR), IO(keyValue, MFCOLOR)),
    NODE(CoordinateInterpolator, children, INTERPOLATOR(MFVEC3F), IO(keyValue, MFVEC3F)),
    NODE(CoordinateInterpolator2D, children, INTERPOLATOR(MFVEC2F), IO(keyValue, MFVEC2F)),
    NODE(NormalInterpolator, children, INTERPOLATOR(MFVEC3F), IO(keyValue, MFVEC3F)),
    NODE(SplineScalarInterpolator, children, INTERPOLATOR(SFFLOAT), IO(keyValue, MFFLOAT), SPLINE(MFFLOAT)),
    NODE(SplinePositionInterpolator, children, INTERPOLATOR(SFVEC3F), IO(keyValue, MFVEC3F), SPLINE(MFVEC3F)),
    NODE(SplinePositionInterpolator2D, children, INTERPOLATOR(SFVEC2F), IO(keyValue, MFVEC2F), SPLINE(MFVEC2F)),
    NODE(SquadOrientationInterpolator, children, INTERPOLATOR(SFROTATION), IO(keyValue, MFROTATION),
        IO(normalizeVelocity, SFBOOL)),
    NODE(EaseInEaseOut, children, INPUT(set_fraction, SFFLOAT), IO(key, MFFLOAT),
        IO(easeInEaseOut, MFVEC2F), OUTPUT(modifiedFraction_changed, SFFLOAT)),
    NODE(NurbsPositionInterpolator, children, NURBS_INTERPOLATOR(SFVEC3F)),
    NODE(NurbsOrientationInterpolator, children, NURBS_INTERPOLATOR(SFROTATION)),
    NODE(NurbsSurfaceInterpolator, children, NURBS_GRID, INPUT(set_fraction, SFVEC2F),
        OUTPUT(position_changed, SFVEC3F), OUTPUT(normal_changed, SFVEC3F)),
    NODE(WorldInfo, children, FIELD(title, SFSTRING), FIELD(info, MFSTRING)),
    NODE(MetadataBoolean, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFBOOL)),
    NODE(MetadataDouble, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFDOUBLE)),
    NODE(MetadataFloat, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFFLOAT)),
    NODE(MetadataInteger, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFINT32)),
    NODE(MetadataSet, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFNODE)),
    NODE(MetadataString, metadata, IO(name, SFSTRING), IO(reference, SFSTRING), IO(value, MFSTRING)),
};

static const node_type *find_type(const char *name)
{
    for (size_t i = 0; i < sizeof(node_types) / sizeof(node_types[0]); ++i) {
        if (strcmp(name, node_types[i].name) == 0) {
            return &node_types[i];
        }
    }
    return NULL;
}

bool x3d_node_types(const char *name, const char **container)
{
    const node_type *node = find_type(name);
    if (node == NULL) {
        return false;
    }
    *container = node->container;
    return true;
}

const sulfur_x3d_field_definition *sulfur_x3d_get_field_definitions(const char *name, size_t *count)
{
    if (count == NULL) return NULL;
    *count = 0;
    const node_type *node = name != NULL ? find_type(name) : NULL;
    if (node == NULL) return NULL;
    while (node->attributes[*count].name != NULL) ++*count;
    return node->attributes;
}

const sulfur_x3d_field_definition *sulfur_x3d_find_field_definition(const char *name, const char *field,
    unsigned major)
{
    const node_type *node = name != NULL && field != NULL ? find_type(name) : NULL;
    for (const sulfur_x3d_field_definition *attribute = node != NULL ? node->attributes : NULL;
         attribute != NULL && attribute->name != NULL; ++attribute) {
        if ((major == 0 || major >= attribute->minimum_major) && strcmp(attribute->name,field) == 0) {
            return attribute;
        }
    }
    return NULL;
}

const sulfur_x3d_field_definition *sulfur_x3d_resolve_event_field(const char *name, const char *field,
    unsigned major, bool output)
{
    const sulfur_x3d_field_definition *exact = sulfur_x3d_find_field_definition(name,field,major);
    if (exact != NULL) {
        return exact->access == SULFUR_X3D_INPUT_OUTPUT ||
            exact->access == (output ? SULFUR_X3D_OUTPUT_ONLY : SULFUR_X3D_INPUT_ONLY) ? exact : NULL;
    }
    const node_type *node = name != NULL && field != NULL ? find_type(name) : NULL;
    if (node == NULL) {
        return NULL;
    }
    const size_t size = strlen(field);
    for (const sulfur_x3d_field_definition *attribute = node->attributes; attribute->name != NULL; ++attribute) {
        if (attribute->access != SULFUR_X3D_INPUT_OUTPUT || (major != 0 && major < attribute->minimum_major)) {
            continue;
        }
        const size_t length = strlen(attribute->name);
        if (output ? size == length+8 && memcmp(field,attribute->name,length) == 0 &&
                strcmp(field+length,"_changed") == 0 :
                size == length+4 && strncmp(field,"set_",4) == 0 && strcmp(field+4,attribute->name) == 0) {
            return attribute;
        }
    }
    return NULL;
}

sulfur_x3d_field_type x3d_attribute_type(const char *name, const char *field)
{
    if (strcmp(field, "DEF") == 0 || strcmp(field, "USE") == 0 ||
        strcmp(field, "containerField") == 0 || strcmp(field, "class") == 0 ||
        strcmp(field, "id") == 0 || strcmp(field, "style") == 0) {
        return SULFUR_X3D_SFSTRING;
    }
    if (strcmp(field, "url") == 0) {
        return SULFUR_X3D_MFSTRING;
    }
    const sulfur_x3d_field_definition *definition = sulfur_x3d_find_field_definition(name,field,0);
    if (definition != NULL) {
        return definition->type;
    }
    if (strcmp(name, "field") == 0 || strcmp(name, "fieldValue") == 0) {
        if (strcmp(field, "name") == 0 || strcmp(field, "type") == 0 ||
            strcmp(field, "accessType") == 0) {
            return SULFUR_X3D_SFSTRING;
        }
    }
    return SULFUR_X3D_RAW;
}
