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
    [SULFUR_X3D_MFVEC2F] = {2, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC3F] = {3, sizeof(double), true, false, true, false},
    [SULFUR_X3D_MFVEC3D] = {3, sizeof(double), true, false, true, true},
    [SULFUR_X3D_MFCOLOR] = {3, sizeof(double), true, true, true, false},
    [SULFUR_X3D_MFCOLORRGBA] = {4, sizeof(double), true, true, true, false},
};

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
    } else if (*text == '\0' || *text == '"') {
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
    const char *cursor = space(field->raw);
    uint32_t dimensions[3];
    if (max < 3) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (!integer(cursor, &cursor, true, &dimensions[i]) || dimensions[i] > INT32_MAX) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        cursor = space(cursor);
        if (*cursor == ',') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const uint32_t width = dimensions[0], height = dimensions[1], components = dimensions[2];
    if (components > 4 || ((width == 0 || height == 0 || components == 0) &&
        (width != 0 || height != 0 || components != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (height != 0 && width > (max - 3) / height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t count = (size_t)width * height;
    if (count > SIZE_MAX / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *pixels = NULL;
    const uint32_t limit = components == 4 ? UINT32_MAX : (1U << (8U * components)) - 1U;
    const char *first_pixel = cursor;
    for (unsigned pass = 0; pass < 2; ++pass) {
        cursor = first_pixel;
        for (size_t i = 0; i < count; ++i) {
            uint32_t value;
            if (!integer(cursor, &cursor, true, &value) || value > limit ||
                *space(cursor) == ',') {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (pixels != NULL) {
                pixels[i] = value;
            }
            cursor = space(cursor);
        }
        if (*cursor != '\0') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pass == 0 && count != 0) {
            pixels = allocate(user, count * sizeof(*pixels));
            if (pixels == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            field->value.image.pixels = pixels;
        }
    }
    field->value.image = (sulfur_x3d_image_field){width, height, components, pixels};
    field->count = count;
    field->tuple_size = 1;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_field_decode(sulfur_x3d_field *field, size_t max, locale_t locale,
    void *(*allocate)(void *, size_t), void *user)
{
    switch (field->type) {
    case SULFUR_X3D_RAW: return SULFUR_STATUS_SUCCESS;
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
    case SULFUR_X3D_SFIMAGE: return image_value(field, max, allocate, user);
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
    if (raw == NULL || (unsigned)type > SULFUR_X3D_MFCOLORRGBA) {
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

typedef struct attribute_type {
    const char *name;
    sulfur_x3d_field_type type;
} attribute_type;

typedef struct node_type {
    const char *name, *container;
    const attribute_type *attributes;
} node_type;

#define FIELD(name, type) {#name, SULFUR_X3D_##type}
#define NODE(name, container, ...) {#name, #container, (const attribute_type[]){__VA_ARGS__ __VA_OPT__(,) {NULL, SULFUR_X3D_RAW}}}
#define BOUNDS FIELD(bboxCenter, SFVEC3F), FIELD(bboxSize, SFVEC3F), FIELD(bboxDisplay, SFBOOL), FIELD(visible, SFBOOL)
#define GEOMETRY FIELD(solid, SFBOOL), FIELD(ccw, SFBOOL)
#define COMPOSED GEOMETRY, FIELD(colorPerVertex, SFBOOL), FIELD(normalPerVertex, SFBOOL)
#define LIGHT FIELD(ambientIntensity, SFFLOAT), FIELD(color, SFCOLOR), FIELD(global, SFBOOL), \
    FIELD(intensity, SFFLOAT), FIELD(on, SFBOOL), FIELD(shadowIntensity, SFFLOAT), FIELD(shadows, SFBOOL)
#define VIEW FIELD(centerOfRotation, SFVEC3F), FIELD(description, SFSTRING), FIELD(jump, SFBOOL), \
    FIELD(orientation, SFROTATION), FIELD(position, SFVEC3F), FIELD(retainUserOffsets, SFBOOL), \
    FIELD(nearDistance, SFFLOAT), FIELD(farDistance, SFFLOAT), FIELD(viewAll, SFBOOL)
#define MATERIAL FIELD(emissiveColor, SFCOLOR), FIELD(transparency, SFFLOAT), FIELD(emissiveTextureMapping, SFSTRING)
#define NORMAL_MAP FIELD(normalScale, SFFLOAT), FIELD(normalTextureMapping, SFSTRING)
#define URL_OBJECT FIELD(url, MFSTRING), FIELD(load, SFBOOL), FIELD(autoRefresh, SFDOUBLE), \
    FIELD(autoRefreshTimeLimit, SFDOUBLE), FIELD(description, SFSTRING)
#define TEXTURE FIELD(repeatS, SFBOOL), FIELD(repeatT, SFBOOL)

static const node_type node_types[] = {
    NODE(Group, children, BOUNDS),
    NODE(Collision, children, BOUNDS, FIELD(enabled, SFBOOL)),
    NODE(Transform, children, BOUNDS, FIELD(center, SFVEC3F), FIELD(rotation, SFROTATION),
        FIELD(scale, SFVEC3F), FIELD(scaleOrientation, SFROTATION), FIELD(translation, SFVEC3F)),
    NODE(Shape, children, BOUNDS, FIELD(castShadow, SFBOOL)),
    NODE(Appearance, appearance, FIELD(alphaMode, SFSTRING), FIELD(alphaCutoff, SFFLOAT)),
    NODE(Material, material, MATERIAL, NORMAL_MAP, FIELD(ambientIntensity, SFFLOAT), FIELD(diffuseColor, SFCOLOR),
        FIELD(shininess, SFFLOAT), FIELD(specularColor, SFCOLOR), FIELD(ambientTextureMapping, SFSTRING),
        FIELD(diffuseTextureMapping, SFSTRING), FIELD(shininessTextureMapping, SFSTRING),
        FIELD(specularTextureMapping, SFSTRING), FIELD(occlusionStrength, SFFLOAT), FIELD(occlusionTextureMapping, SFSTRING)),
    NODE(PhysicalMaterial, material, MATERIAL, NORMAL_MAP, FIELD(baseColor, SFCOLOR), FIELD(metallic, SFFLOAT),
        FIELD(roughness, SFFLOAT), FIELD(occlusionStrength, SFFLOAT), FIELD(baseTextureMapping, SFSTRING),
        FIELD(metallicRoughnessTextureMapping, SFSTRING), FIELD(occlusionTextureMapping, SFSTRING)),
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
        FIELD(creaseAngle, SFFLOAT), FIELD(height, MFFLOAT), FIELD(xDimension, SFINT32),
        FIELD(zDimension, SFINT32), FIELD(xSpacing, SFFLOAT), FIELD(zSpacing, SFFLOAT)),
    NODE(IndexedFaceSet, geometry, COMPOSED, FIELD(colorIndex, MFINT32), FIELD(coordIndex, MFINT32),
        FIELD(normalIndex, MFINT32), FIELD(texCoordIndex, MFINT32), FIELD(convex, SFBOOL), FIELD(creaseAngle, SFFLOAT)),
    NODE(TriangleSet, geometry, COMPOSED),
    NODE(IndexedTriangleSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(TriangleStripSet, geometry, COMPOSED, FIELD(stripCount, MFINT32)),
    NODE(IndexedTriangleStripSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(TriangleFanSet, geometry, COMPOSED, FIELD(fanCount, MFINT32)),
    NODE(IndexedTriangleFanSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(QuadSet, geometry, COMPOSED),
    NODE(IndexedQuadSet, geometry, COMPOSED, FIELD(index, MFINT32)),
    NODE(IndexedLineSet, geometry, FIELD(colorIndex, MFINT32), FIELD(coordIndex, MFINT32), FIELD(colorPerVertex, SFBOOL)),
    NODE(LineSet, geometry, FIELD(vertexCount, MFINT32)),
    NODE(PointSet, geometry),
    NODE(Coordinate, coord, FIELD(point, MFVEC3F)),
    NODE(CoordinateDouble, coord, FIELD(point, MFVEC3D)),
    NODE(Normal, normal, FIELD(vector, MFVEC3F)),
    NODE(Color, color, FIELD(color, MFCOLOR)),
    NODE(ColorRGBA, color, FIELD(color, MFCOLORRGBA)),
    NODE(TextureCoordinate, texCoord, FIELD(point, MFVEC2F), FIELD(mapping, SFSTRING)),
    NODE(Text, geometry, FIELD(string, MFSTRING), FIELD(length, MFFLOAT), FIELD(maxExtent, SFFLOAT), FIELD(solid, SFBOOL)),
    NODE(FontStyle, fontStyle, FIELD(family, MFSTRING), FIELD(style, SFSTRING), FIELD(size, SFFLOAT),
        FIELD(spacing, SFFLOAT), FIELD(horizontal, SFBOOL), FIELD(leftToRight, SFBOOL), FIELD(topToBottom, SFBOOL),
        FIELD(justify, MFSTRING), FIELD(language, SFSTRING)),
    NODE(ImageTexture, texture, TEXTURE, URL_OBJECT),
    NODE(PixelTexture, texture, TEXTURE, FIELD(image, SFIMAGE), FIELD(description, SFSTRING)),
    NODE(TextureProperties, textureProperties, FIELD(anisotropicDegree, SFFLOAT), FIELD(borderColor, SFCOLORRGBA),
        FIELD(borderWidth, SFINT32), FIELD(boundaryModeR, SFSTRING), FIELD(boundaryModeS, SFSTRING),
        FIELD(boundaryModeT, SFSTRING), FIELD(magnificationFilter, SFSTRING), FIELD(minificationFilter, SFSTRING),
        FIELD(textureCompression, SFSTRING), FIELD(texturePriority, SFFLOAT), FIELD(generateMipMaps, SFBOOL)),
    NODE(TextureTransform, textureTransform, FIELD(center, SFVEC2F), FIELD(rotation, SFFLOAT),
        FIELD(scale, SFVEC2F), FIELD(translation, SFVEC2F), FIELD(mapping, SFSTRING)),
    NODE(DirectionalLight, children, LIGHT, FIELD(direction, SFVEC3F)),
    NODE(PointLight, children, LIGHT, FIELD(attenuation, SFVEC3F), FIELD(location, SFVEC3F), FIELD(radius, SFFLOAT)),
    NODE(SpotLight, children, LIGHT, FIELD(attenuation, SFVEC3F), FIELD(beamWidth, SFFLOAT),
        FIELD(cutOffAngle, SFFLOAT), FIELD(direction, SFVEC3F), FIELD(location, SFVEC3F), FIELD(radius, SFFLOAT)),
    NODE(Viewpoint, children, VIEW, FIELD(fieldOfView, SFFLOAT)),
    NODE(OrthoViewpoint, children, VIEW, FIELD(fieldOfView, MFFLOAT)),
    NODE(Background, children, FIELD(groundAngle, MFFLOAT), FIELD(groundColor, MFCOLOR),
        FIELD(skyAngle, MFFLOAT), FIELD(skyColor, MFCOLOR), FIELD(transparency, SFFLOAT),
        FIELD(backUrl, MFSTRING), FIELD(bottomUrl, MFSTRING), FIELD(frontUrl, MFSTRING),
        FIELD(leftUrl, MFSTRING), FIELD(rightUrl, MFSTRING), FIELD(topUrl, MFSTRING)),
    NODE(NavigationInfo, children, FIELD(avatarSize, MFFLOAT), FIELD(headlight, SFBOOL),
        FIELD(speed, SFFLOAT), FIELD(transitionTime, SFDOUBLE), FIELD(transitionType, MFSTRING),
        FIELD(type, MFSTRING), FIELD(visibilityLimit, SFFLOAT)),
    NODE(Inline, children, BOUNDS, URL_OBJECT, FIELD(importAS, SFSTRING)),
    NODE(WorldInfo, children, FIELD(title, SFSTRING), FIELD(info, MFSTRING)),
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
    const node_type *node = find_type(name);
    if (node != NULL) {
        for (const attribute_type *attribute = node->attributes; attribute->name != NULL; ++attribute) {
            if (strcmp(field, attribute->name) == 0) {
                return attribute->type;
            }
        }
    }
    if (strcmp(name, "field") == 0 || strcmp(name, "fieldValue") == 0) {
        if (strcmp(field, "name") == 0 || strcmp(field, "type") == 0 ||
            strcmp(field, "accessType") == 0) {
            return SULFUR_X3D_SFSTRING;
        }
    }
    return SULFUR_X3D_RAW;
}
