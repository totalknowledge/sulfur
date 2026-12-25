#define _POSIX_C_SOURCE 200809L

#ifdef _WIN32
#include <windows.h>
#else
#include <sulfur/format/asset.h>
#endif
#include "font_internal.h"

#ifndef _WIN32
#include <dirent.h>
#endif
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static uint16_t font_u16(const struct sulfur_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 2U) {
        return 0U;
    }
    return (uint16_t)((uint16_t)font->data[offset] << 8U | font->data[offset + 1U]);
}

static uint32_t font_u32(const struct sulfur_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 4U) {
        return 0U;
    }
    return (uint32_t)font->data[offset] << 24U |
           (uint32_t)font->data[offset + 1U] << 16U |
           (uint32_t)font->data[offset + 2U] << 8U |
           font->data[offset + 3U];
}

static bool font_parse(struct sulfur_font *font)
{
    if (font->size < 12U || font_u32(font, 0U) != 0x00010000U) {
        return false;
    }
    uint16_t table_count = font_u16(font, 4U);
    if (table_count > (font->size - 12U) / 16U) {
        return false;
    }
    uint32_t head = 0U;
    uint32_t hhea = 0U;
    uint32_t maxp = 0U;
    uint32_t cmap = 0U;
    uint32_t cmap_length = 0U;
    uint32_t hmtx_length = 0U;
    for (uint16_t i = 0U; i < table_count; ++i) {
        size_t record = 12U + (size_t)i * 16U;
        uint32_t tag = font_u32(font, record);
        uint32_t offset = font_u32(font, record + 8U);
        uint32_t length = font_u32(font, record + 12U);
        if (offset > font->size || length > font->size - offset) {
            return false;
        }
        if (tag == 0x68656164U) {
            head = offset;
        } else if (tag == 0x68686561U) {
            hhea = offset;
        } else if (tag == 0x6d617870U) {
            maxp = offset;
        } else if (tag == 0x636d6170U) {
            cmap = offset;
            cmap_length = length;
        } else if (tag == 0x676c7966U) {
            font->glyf = offset;
            font->glyf_length = length;
        } else if (tag == 0x6c6f6361U) {
            font->loca = offset;
            font->loca_length = length;
        } else if (tag == 0x686d7478U) {
            font->hmtx = offset;
            hmtx_length = length;
        }
    }
    if (head == 0U || hhea == 0U || maxp == 0U || cmap == 0U ||
        font->glyf == 0U || font->loca == 0U || font->hmtx == 0U ||
        head + 54U > font->size || hhea + 36U > font->size ||
        maxp + 6U > font->size || cmap_length < 4U) {
        return false;
    }
    font->units_per_em = font_u16(font, head + 18U);
    font->short_loca = font_u16(font, head + 50U) == 0U;
    font->ascent = (int16_t)font_u16(font, hhea + 4U);
    font->descent = (int16_t)font_u16(font, hhea + 6U);
    font->line_gap = (int16_t)font_u16(font, hhea + 8U);
    font->metric_count = font_u16(font, hhea + 34U);
    font->glyph_count = font_u16(font, maxp + 4U);
    size_t loca_entry = font->short_loca ? 2U : 4U;
    if (font->units_per_em == 0U || font->glyph_count == 0U ||
        font->metric_count == 0U || font->metric_count > font->glyph_count ||
        font->loca_length < ((size_t)font->glyph_count + 1U) * loca_entry ||
        hmtx_length < (size_t)font->metric_count * 4U) {
        return false;
    }
    uint16_t encoding_count = font_u16(font, cmap + 2U);
    if (encoding_count > (cmap_length - 4U) / 8U) {
        return false;
    }
    for (uint16_t i = 0U; i < encoding_count; ++i) {
        size_t record = (size_t)cmap + 4U + (size_t)i * 8U;
        uint16_t platform = font_u16(font, record);
        uint16_t encoding = font_u16(font, record + 2U);
        uint32_t offset = font_u32(font, record + 4U);
        if ((platform == 3U && encoding == 1U) || platform == 0U) {
            size_t subtable = (size_t)cmap + offset;
            if (offset < cmap_length && subtable + 16U <= font->size &&
                font_u16(font, subtable) == 4U &&
                font_u16(font, subtable + 2U) <= cmap_length - offset) {
                font->cmap = (uint32_t)subtable;
                return true;
            }
        }
    }
    return false;
}

sulfur_status sulfur_font_create(const void *data, size_t size, sulfur_font **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (data == NULL || size == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (size > 16U * 1024U * 1024U) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_font *font = calloc(1, sizeof(*font));
    if (font == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    font->data = malloc(size);
    if (font->data == NULL) {
        free(font);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(font->data, data, size);
    font->size = size;
    if (!font_parse(font)) {
        sulfur_font_destroy(font);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *out = font;
    return SULFUR_STATUS_SUCCESS;
}

#ifdef _WIN32
static FILE *open_font_file(const char *path)
{
    if (path == NULL) {
        return NULL;
    }
    wchar_t wide[4096];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                            sizeof(wide) / sizeof(*wide)) == 0) {
        return NULL;
    }
    return _wfopen(wide, L"rb");
}

static bool system_fonts_directory(char *out, size_t capacity)
{
    wchar_t directory[MAX_PATH];
    UINT length = GetWindowsDirectoryW(directory, MAX_PATH);
    if (length == 0U || length >= MAX_PATH) {
        return false;
    }
    char windows[MAX_PATH * 4];
    if (WideCharToMultiByte(CP_UTF8, 0, directory, -1, windows, sizeof(windows),
                            NULL, NULL) == 0) {
        return false;
    }
    int written = snprintf(out, capacity, "%s/Fonts", windows);
    return written > 0 && (size_t)written < capacity;
}
#endif

sulfur_status sulfur_font_load(const char *location, sulfur_font **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
#ifdef _WIN32
    if (location == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    FILE *file = open_font_file(location);
    if (file == NULL) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    const long limit = 16L << 20;
    long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1L;
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    if (length > limit) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else if (length > 0 && fseek(file, 0, SEEK_SET) == 0) {
        void *bytes = malloc((size_t)length);
        if (bytes == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else if (fread(bytes, 1U, (size_t)length, file) == (size_t)length) {
            status = sulfur_font_create(bytes, (size_t)length, out);
        }
        free(bytes);
    }
    fclose(file);
#else
    sulfur_asset_resource resource;
    sulfur_status status = sulfur_asset_load(location, 16U << 20, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_font_create(resource.data, resource.size, out);
    }
    sulfur_asset_resource_release(&resource);
#endif
    return status;
}

static sulfur_status font_open(const char *path, sulfur_font **out)
{
    const sulfur_status status = sulfur_font_load(path, out);
    return status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_SUCCESS ?
        status : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_font_load_default(sulfur_font **font)
{
#ifdef _WIN32
    if (font == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *font = NULL;
    char directory[4096], path[4096];
    if (!system_fonts_directory(directory, sizeof(directory))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *const names[] = {"segoeui.ttf", "arial.ttf"};
    for (size_t i = 0U; i < sizeof(names) / sizeof(*names); ++i) {
        int written = snprintf(path, sizeof(path), "%s/%s", directory, names[i]);
        if (written > 0 && (size_t)written < sizeof(path)) {
            sulfur_status status = font_open(path, font);
            if (status != SULFUR_STATUS_UNSUPPORTED) return status;
        }
    }
#else
    static const char *const paths[] = {
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/NotoSans-Regular.ttf",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); ++i) {
        const sulfur_status status = font_open(paths[i], font);
        if (status != SULFUR_STATUS_UNSUPPORTED) return status;
    }
#endif
    return SULFUR_STATUS_UNSUPPORTED;
}

uint16_t sulfur_font_glyph(const struct sulfur_font *font, uint32_t codepoint)
{
    if (codepoint > UINT16_MAX) {
        return 0U;
    }
    size_t cmap = font->cmap;
    uint16_t segment_count = font_u16(font, cmap + 6U) / 2U;
    size_t end_codes = cmap + 14U;
    size_t start_codes = end_codes + (size_t)segment_count * 2U + 2U;
    size_t deltas = start_codes + (size_t)segment_count * 2U;
    size_t ranges = deltas + (size_t)segment_count * 2U;
    size_t cmap_end = cmap + font_u16(font, cmap + 2U);
    if (segment_count == 0U || ranges + (size_t)segment_count * 2U > cmap_end) {
        return 0U;
    }
    for (uint16_t i = 0U; i < segment_count; ++i) {
        uint16_t end = font_u16(font, end_codes + (size_t)i * 2U);
        if (codepoint > end) {
            continue;
        }
        uint16_t start = font_u16(font, start_codes + (size_t)i * 2U);
        if (codepoint < start) {
            return 0U;
        }
        uint16_t delta = font_u16(font, deltas + (size_t)i * 2U);
        size_t range_address = ranges + (size_t)i * 2U;
        uint16_t range = font_u16(font, range_address);
        uint16_t glyph = range == 0U ? (uint16_t)codepoint :
            font_u16(font, range_address + range + (codepoint - start) * 2U);
        if (glyph == 0U) {
            return 0U;
        }
        glyph = (uint16_t)(glyph + delta);
        return glyph < font->glyph_count ? glyph : 0U;
    }
    return 0U;
}

uint16_t sulfur_font_advance(const struct sulfur_font *font, uint16_t glyph)
{
    uint16_t metric = glyph < font->metric_count ? glyph : font->metric_count - 1U;
    return font_u16(font, font->hmtx + (size_t)metric * 4U);
}

sulfur_status sulfur_font_get_metrics(const sulfur_font *font,
                                               float size,
                                               sulfur_font_metrics *metrics)
{
    if (font == NULL || metrics == NULL || !isfinite(size) || size <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float scale = size / font->units_per_em;
    *metrics = (sulfur_font_metrics){
        .ascent = font->ascent * scale,
        .descent = font->descent * scale,
        .line_gap = font->line_gap * scale,
        .line_height = (font->ascent - font->descent + font->line_gap) * scale,
    };
    return isfinite(metrics->line_height) ? SULFUR_STATUS_SUCCESS :
           SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_font_has_glyph(const sulfur_font *font,
                                             uint32_t codepoint, bool *supported)
{
    if (font == NULL || supported == NULL || codepoint > 0x10ffffU ||
        (codepoint >= 0xd800U && codepoint <= 0xdfffU)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *supported = sulfur_font_glyph(font, codepoint) != 0U;
    return SULFUR_STATUS_SUCCESS;
}

struct glyph_point {
    float x;
    float y;
    uint8_t flags;
};

struct glyph_outline {
    struct glyph_edge *edges;
    size_t count;
    size_t capacity;
    sulfur_vec2d *curve;
    size_t curve_capacity;
    double curve_tolerance;
};

void sulfur_font_destroy(sulfur_font *font)
{
    if (font == NULL) {
        return;
    }
    if (font->glyph_cache != NULL) {
        for (uint32_t i = 0U; i < font->glyph_count; ++i) {
            if (font->glyph_cache[i] != NULL) {
                free(font->glyph_cache[i]->edges);
                free(font->glyph_cache[i]->triangles);
                free(font->glyph_cache[i]);
            }
        }
    }
    free(font->glyph_cache);
    free(font->data);
    free(font);
}

struct glyph_transform {
    float xx;
    float xy;
    float yx;
    float yy;
    float dx;
    float dy;
};

static bool add_glyph_edge(struct glyph_outline *outline,
                           struct glyph_transform transform,
                           float x1, float y1, float x2, float y2)
{
    if (outline->count == outline->capacity) {
        size_t capacity = outline->capacity == 0U ? 128U : outline->capacity * 2U;
        if (capacity > 32768U) {
            return false;
        }
        struct glyph_edge *edges = realloc(outline->edges, capacity * sizeof(*edges));
        if (edges == NULL) {
            return false;
        }
        outline->edges = edges;
        outline->capacity = capacity;
    }
    outline->edges[outline->count++] = (struct glyph_edge){
        .x1 = transform.xx * x1 + transform.xy * y1 + transform.dx,
        .y1 = transform.yx * x1 + transform.yy * y1 + transform.dy,
        .x2 = transform.xx * x2 + transform.xy * y2 + transform.dx,
        .y2 = transform.yx * x2 + transform.yy * y2 + transform.dy,
    };
    return true;
}

static bool add_glyph_curve(struct glyph_outline *outline,
                            struct glyph_transform transform,
                            struct glyph_point start, struct glyph_point control,
                            struct glyph_point end)
{
    const double curve_transform[] = {transform.xx, transform.yx, transform.xy, transform.yy, 0, 0};
    size_t point_count = 0;
    const sulfur_status status = sulfur_bezier_quadratic_flatten_f64(
        (sulfur_vec2d){start.x, start.y}, (sulfur_vec2d){control.x, control.y}, (sulfur_vec2d){end.x, end.y},
        curve_transform, outline->curve_tolerance, &outline->curve, &point_count, &outline->curve_capacity, 1024);
    if (status != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    sulfur_vec2d previous = {start.x, start.y};
    for (size_t i = 0; i < point_count; ++i) {
        const sulfur_vec2d point = outline->curve[i];
        if (!add_glyph_edge(outline, transform, (float)previous.x, (float)previous.y, (float)point.x, (float)point.y)) {
            return false;
        }
        previous = point;
    }
    return true;
}

static struct glyph_point midpoint(struct glyph_point first, struct glyph_point second)
{
    return (struct glyph_point){
        .x = (first.x + second.x) * 0.5f,
        .y = (first.y + second.y) * 0.5f,
        .flags = 1U,
    };
}

static bool flatten_contour(struct glyph_outline *outline,
                            struct glyph_transform transform,
                            const struct glyph_point *points,
                            uint16_t first, uint16_t count)
{
    struct glyph_point start = points[first];
    struct glyph_point last = points[first + count - 1U];
    struct glyph_point current = (start.flags & 1U) != 0U ? start :
        (last.flags & 1U) != 0U ? last : midpoint(start, last);
    uint16_t index = (start.flags & 1U) != 0U ? 1U : 0U;
    uint16_t processed = 0U;
    while (processed < count) {
        struct glyph_point point = points[first + index % count];
        if ((point.flags & 1U) != 0U) {
            if (!add_glyph_edge(outline, transform, current.x, current.y,
                                point.x, point.y)) {
                return false;
            }
            current = point;
            ++index;
            ++processed;
        } else {
            struct glyph_point next = points[first + (index + 1U) % count];
            bool next_on_curve = (next.flags & 1U) != 0U;
            struct glyph_point end = next_on_curve ? next : midpoint(point, next);
            if (!add_glyph_curve(outline, transform, current, point, end)) {
                return false;
            }
            current = end;
            index += next_on_curve ? 2U : 1U;
            processed += next_on_curve ? 2U : 1U;
        }
    }
    return true;
}

static bool flatten_glyph(const struct sulfur_font *font, uint16_t glyph,
                           struct glyph_transform transform,
                           struct glyph_outline *outline, uint32_t depth)
{
    if (glyph >= font->glyph_count || depth > 4U) {
        return false;
    }
    size_t loca = font->loca + (size_t)glyph * (font->short_loca ? 2U : 4U);
    uint32_t start_offset = font->short_loca ? (uint32_t)font_u16(font, loca) * 2U
        : font_u32(font, loca);
    size_t next_loca = loca + (font->short_loca ? 2U : 4U);
    uint32_t end_offset = font->short_loca ? (uint32_t)font_u16(font, next_loca) * 2U
        : font_u32(font, next_loca);
    if (start_offset == end_offset) {
        return true;
    }
    if (start_offset > end_offset || end_offset > font->glyf_length ||
        end_offset - start_offset < 10U) {
        return false;
    }
    size_t offset = font->glyf + start_offset;
    size_t limit = font->glyf + end_offset;
    int16_t contour_count = (int16_t)font_u16(font, offset);
    size_t cursor = offset + 10U;
    if (contour_count < 0) {
        uint16_t flags = 0U;
        do {
            if (cursor + 4U > limit) {
                return false;
            }
            flags = font_u16(font, cursor);
            uint16_t component = font_u16(font, cursor + 2U);
            cursor += 4U;
            bool wide = (flags & 1U) != 0U;
            if ((flags & 2U) == 0U || cursor + (wide ? 4U : 2U) > limit) {
                return false;
            }
            int16_t dx = wide ? (int16_t)font_u16(font, cursor)
                : (int8_t)font->data[cursor];
            int16_t dy = wide ? (int16_t)font_u16(font, cursor + 2U)
                : (int8_t)font->data[cursor + 1U];
            cursor += wide ? 4U : 2U;
            struct glyph_transform local = {.xx = 1.0f, .yy = 1.0f,
                                            .dx = (float)dx, .dy = (float)dy};
            if ((flags & 0x0008U) != 0U) {
                if (cursor + 2U > limit) {
                    return false;
                }
                local.xx = local.yy = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                cursor += 2U;
            } else if ((flags & 0x0040U) != 0U) {
                if (cursor + 4U > limit) {
                    return false;
                }
                local.xx = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                local.yy = (float)(int16_t)font_u16(font, cursor + 2U) / 16384.0f;
                cursor += 4U;
            } else if ((flags & 0x0080U) != 0U) {
                if (cursor + 8U > limit) {
                    return false;
                }
                local.xx = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                local.xy = (float)(int16_t)font_u16(font, cursor + 2U) / 16384.0f;
                local.yx = (float)(int16_t)font_u16(font, cursor + 4U) / 16384.0f;
                local.yy = (float)(int16_t)font_u16(font, cursor + 6U) / 16384.0f;
                cursor += 8U;
            }
            struct glyph_transform combined = {
                .xx = transform.xx * local.xx + transform.xy * local.yx,
                .xy = transform.xx * local.xy + transform.xy * local.yy,
                .yx = transform.yx * local.xx + transform.yy * local.yx,
                .yy = transform.yx * local.xy + transform.yy * local.yy,
                .dx = transform.xx * local.dx + transform.xy * local.dy + transform.dx,
                .dy = transform.yx * local.dx + transform.yy * local.dy + transform.dy,
            };
            if (!flatten_glyph(font, component, combined, outline, depth + 1U)) {
                return false;
            }
        } while ((flags & 0x0020U) != 0U);
        return true;
    }
    if (contour_count == 0) {
        return true;
    }
    if (contour_count > 1024 || cursor + (size_t)contour_count * 2U + 2U > limit) {
        return false;
    }
    uint16_t point_count = font_u16(font, cursor + ((size_t)contour_count - 1U) * 2U) + 1U;
    if (point_count == 0U || point_count > 8192U) {
        return false;
    }
    size_t endpoints = cursor;
    cursor += (size_t)contour_count * 2U;
    uint16_t instructions = font_u16(font, cursor);
    cursor += 2U + instructions;
    if (cursor >= limit) {
        return false;
    }
    struct glyph_point *points = calloc(point_count, sizeof(*points));
    if (points == NULL) {
        return false;
    }
    bool valid = true;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        if (cursor >= limit) {
            valid = false;
            break;
        }
        uint8_t flags = font->data[cursor++];
        points[i].flags = flags;
        if ((flags & 8U) != 0U) {
            if (cursor >= limit || i + font->data[cursor] >= point_count) {
                valid = false;
                break;
            }
            uint8_t repeat = font->data[cursor++];
            for (uint8_t j = 0U; j < repeat; ++j) {
                points[++i].flags = flags;
            }
        }
    }
    int32_t position = 0;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        uint8_t flags = points[i].flags;
        if ((flags & 2U) != 0U) {
            if (cursor >= limit) {
                valid = false;
                break;
            }
            int32_t delta = font->data[cursor++];
            position += (flags & 16U) != 0U ? delta : -delta;
        } else if ((flags & 16U) == 0U) {
            if (cursor + 2U > limit) {
                valid = false;
                break;
            }
            position += (int16_t)font_u16(font, cursor);
            cursor += 2U;
        }
        points[i].x = (float)position;
    }
    position = 0;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        uint8_t flags = points[i].flags;
        if ((flags & 4U) != 0U) {
            if (cursor >= limit) {
                valid = false;
                break;
            }
            int32_t delta = font->data[cursor++];
            position += (flags & 32U) != 0U ? delta : -delta;
        } else if ((flags & 32U) == 0U) {
            if (cursor + 2U > limit) {
                valid = false;
                break;
            }
            position += (int16_t)font_u16(font, cursor);
            cursor += 2U;
        }
        points[i].y = (float)position;
    }
    uint16_t first = 0U;
    for (int32_t i = 0; i < contour_count && valid; ++i) {
        uint16_t end = font_u16(font, endpoints + (size_t)i * 2U);
        if (end < first || end >= point_count) {
            valid = false;
            break;
        }
        valid = flatten_contour(outline, transform, points, first, end - first + 1U);
        first = end + 1U;
    }
    free(points);
    return valid && first == point_count;
}

sulfur_status sulfur_font_cached_outline(sulfur_font *font,
                                         uint16_t glyph,
                                         const struct sulfur_cached_glyph **cached)
{
    if (font->glyph_cache == NULL) {
        font->glyph_cache = calloc(font->glyph_count, sizeof(*font->glyph_cache));
        if (font->glyph_cache == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (font->glyph_cache[glyph] == NULL) {
        struct sulfur_cached_glyph *created = calloc(1U, sizeof(*created));
        if (created == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        struct glyph_outline outline = {.curve_tolerance = (double)font->units_per_em / 2048.0};
        const bool flattened = flatten_glyph(font, glyph,
            (struct glyph_transform){.xx = 1.0f, .yy = 1.0f}, &outline, 0U);
        free(outline.curve);
        if (!flattened) {
            free(outline.edges);
            free(created);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        created->edges = outline.edges;
        created->count = outline.count;
        font->glyph_cache[glyph] = created;
    }
    *cached = font->glyph_cache[glyph];
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_font_next_codepoint(const char **cursor)
{
    const unsigned char *bytes = (const unsigned char *)*cursor;
    uint32_t first = *bytes;
    if (first < 0x80U) {
        *cursor = (const char *)(bytes + 1U);
        return first;
    }
    uint32_t remaining = first >= 0xf0U && first <= 0xf4U ? 3U :
        first >= 0xe0U && first <= 0xefU ? 2U :
        first >= 0xc2U && first <= 0xdfU ? 1U : 0U;
    if (remaining == 0U) {
        *cursor = (const char *)(bytes + 1U);
        return '?';
    }
    uint32_t codepoint = first & ((1U << (6U - remaining)) - 1U);
    for (uint32_t i = 0U; i < remaining; ++i) {
        unsigned char continuation = bytes[i + 1U];
        if (continuation == 0U || (continuation & 0xc0U) != 0x80U) {
            *cursor = (const char *)(bytes + 1U);
            return '?';
        }
        codepoint = codepoint << 6U | (continuation & 0x3fU);
    }
    uint32_t minimum = remaining == 1U ? 0x80U :
                       remaining == 2U ? 0x800U : 0x10000U;
    if (codepoint < minimum || codepoint > 0x10ffffU ||
        (codepoint >= 0xd800U && codepoint <= 0xdfffU)) {
        *cursor = (const char *)(bytes + 1U);
        return '?';
    }
    *cursor = (const char *)(bytes + remaining + 1U);
    return codepoint;
}

sulfur_status sulfur_font_measure(const sulfur_font *font,
                                           const char *utf8, float size,
                                           float *width)
{
    if (font == NULL || utf8 == NULL || width == NULL ||
        size <= 0.0f || !isfinite(size)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float measured = 0.0f;
    float pixels_per_unit = size / font->units_per_em;
    const char *cursor = utf8;
    while (*cursor != '\0') {
        uint16_t glyph = sulfur_font_glyph(font, sulfur_font_next_codepoint(&cursor));
        if (glyph == 0U) {
            glyph = sulfur_font_glyph(font, '?');
        }
        measured += sulfur_font_advance(font, glyph) * pixels_per_unit;
        if (!isfinite(measured)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *width = measured;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_font_text_contours(
    sulfur_font *font, const char *utf8, float x, float baseline,
    float size, sulfur_contour_f64 **contours_out, size_t *count_out,
    float *advance_out)
{
    if (font == NULL || utf8 == NULL || contours_out == NULL || count_out == NULL ||
        !isfinite(x) || !isfinite(baseline) || !isfinite(size) || size <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *contours_out = NULL;
    *count_out = 0U;
    if (advance_out != NULL) {
        *advance_out = 0.0f;
    }
    float pixels_per_unit = size / (float)font->units_per_em;
    if (!isfinite(pixels_per_unit)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_contour_f64 *contours = NULL;
    size_t c_count = 0U;
    size_t c_cap = 0U;
    float pen_x = x;
    const char *cursor = utf8;

    while (*cursor != '\0') {
        uint16_t glyph = sulfur_font_glyph(font, sulfur_font_next_codepoint(&cursor));
        if (glyph == 0U) {
            glyph = sulfur_font_glyph(font, '?');
        }
        const struct sulfur_cached_glyph *outline = NULL;
        sulfur_status st = sulfur_font_cached_outline(font, glyph, &outline);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_contours_free_f64(contours, c_count);
            return st;
        }
        size_t i = 0U;
        while (i < outline->count) {
            size_t loop_start = i;
            float sx = outline->edges[i].x1;
            float sy = outline->edges[i].y1;
            while (i < outline->count) {
                float ex = outline->edges[i].x2;
                float ey = outline->edges[i].y2;
                ++i;
                if (fabsf(ex - sx) <= 1e-3f && fabsf(ey - sy) <= 1e-3f) {
                    break;
                }
                if (i < outline->count &&
                    (fabsf(outline->edges[i].x1 - ex) > 1e-3f ||
                     fabsf(outline->edges[i].y1 - ey) > 1e-3f)) {
                    break;
                }
            }
            size_t segs = i - loop_start;
            if (segs >= 3U) {
                if (c_count == c_cap) {
                    size_t ncap = c_cap == 0U ? 16U : c_cap * 2U;
                    sulfur_contour_f64 *grown = realloc(contours, ncap * sizeof(*grown));
                    if (grown == NULL) {
                        sulfur_contours_free_f64(contours, c_count);
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    contours = grown;
                    c_cap = ncap;
                }
                sulfur_vec2d *pts = malloc(segs * sizeof(*pts));
                if (pts == NULL) {
                    sulfur_contours_free_f64(contours, c_count);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                for (size_t k = 0U; k < segs; ++k) {
                    struct glyph_edge e = outline->edges[loop_start + k];
                    pts[k] = (sulfur_vec2d){
                        (double)pen_x + (double)e.x1 * (double)pixels_per_unit,
                        (double)baseline - (double)e.y1 * (double)pixels_per_unit,
                    };
                }
                contours[c_count++] = (sulfur_contour_f64){
                    .points = pts,
                    .count = segs,
                    .closed = true,
                };
            }
        }
        pen_x += (float)sulfur_font_advance(font, glyph) * pixels_per_unit;
    }
    if (advance_out != NULL) {
        *advance_out = pen_x - x;
    }
    *contours_out = contours;
    *count_out = c_count;
    return SULFUR_STATUS_SUCCESS;
}


struct font_cache_entry {
    char *path;
    sulfur_font *font;
};

struct font_family_entry {
    char name[128];
    sulfur_font_style style;
    sulfur_font *font;
};

struct sulfur_font_cache {
    struct font_cache_entry entries[64];
    struct font_family_entry families[128];
    size_t count, family_count, bytes;
};

sulfur_status sulfur_font_cache_create(sulfur_font_cache **cache)
{
    if (cache == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *cache = calloc(1, sizeof(**cache));
    return *cache == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

void sulfur_font_cache_destroy(sulfur_font_cache *cache)
{
    if (cache == NULL) return;
    for (size_t i = 0; i < cache->count; ++i) {
        free(cache->entries[i].path);
        sulfur_font_destroy(cache->entries[i].font);
    }
    free(cache);
}

static sulfur_status cached_font_open(sulfur_font_cache *cache, const char *path, sulfur_font **font)
{
    for (size_t i = 0; i < cache->count; ++i) {
        if (strcmp(cache->entries[i].path, path) == 0) {
            *font = cache->entries[i].font;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (cache->count == sizeof(cache->entries) / sizeof(*cache->entries)) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_status status = font_open(path, font);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if ((*font)->size > (64U << 20) - cache->bytes) {
        sulfur_font_destroy(*font);
        *font = NULL;
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t bytes = strlen(path) + 1;
    char *owned = malloc(bytes);
    if (owned == NULL) {
        sulfur_font_destroy(*font);
        *font = NULL;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(owned, path, bytes);
    cache->entries[cache->count++] = (struct font_cache_entry){owned, *font};
    cache->bytes += (*font)->size;
    return SULFUR_STATUS_SUCCESS;
}

static size_t font_key(const char *name, size_t length, char key[128])
{
    size_t count = 0;
    for (size_t i = 0; i < length && count < 127; ++i) {
        const unsigned char ch = (unsigned char)name[i];
        if (ch >= 'A' && ch <= 'Z') key[count++] = (char)(ch - 'A' + 'a');
        else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch >= 0x80U) key[count++] = (char)ch;
        else if (ch >= 0x21U && ch != '-' && ch != '_') key[count++] = (char)ch;
        else if (ch != ' ' && ch != '-' && ch != '_') return 0;
    }
    key[count] = '\0';
    return count;
}

static int font_seek(FILE *file, uint64_t offset)
{
#ifdef _WIN32
    return _fseeki64(file, (int64_t)offset, SEEK_SET);
#else
    return fseeko(file, (off_t)offset, SEEK_SET);
#endif
}

static bool font_name_matches(FILE *file, uint32_t offset, uint32_t size, const char *family)
{
    if (size < 6 || size > 65536 || font_seek(file, offset) != 0) return false;
    unsigned char *bytes = malloc(size);
    if (bytes == NULL) return false;
    const sulfur_font table = {.data = bytes, .size = size};
    bool match = false;
    if (fread(bytes, 1, size, file) == size) {
        const size_t count = font_u16(&table, 2);
        const size_t storage = font_u16(&table, 4);
        for (size_t i = 0; i < count && 6 + (i + 1) * 12 <= size; ++i) {
            const size_t record = 6 + i * 12;
            const uint16_t platform = font_u16(&table, record);
            const uint16_t name_id = font_u16(&table, record + 6);
            const size_t length = font_u16(&table, record + 8);
            const size_t start = storage + font_u16(&table, record + 10);
            if ((platform != 0 && platform != 3) || (name_id != 1 && name_id != 16) ||
                start > size || length > size - start || length % 2 != 0 || length > 254) continue;
            char utf8[381], key[128];
            size_t used = 0;
            for (size_t j = 0; j < length; j += 2) {
                const uint16_t cp = font_u16(&table, start + j);
                if (cp < 0x80) utf8[used++] = (char)cp;
                else if (cp < 0x800) {
                    utf8[used++] = (char)(0xc0 | (cp >> 6));
                    utf8[used++] = (char)(0x80 | (cp & 0x3f));
                } else {
                    utf8[used++] = (char)(0xe0 | (cp >> 12));
                    utf8[used++] = (char)(0x80 | ((cp >> 6) & 0x3f));
                    utf8[used++] = (char)(0x80 | (cp & 0x3f));
                }
            }
            if (font_key(utf8, used, key) != 0 && strcmp(key, family) == 0) {
                match = true;
                break;
            }
        }
    }
    free(bytes);
    return match;
}

static int font_named_face(const char *path, const char *family)
{
#ifdef _WIN32
    FILE *file = open_font_file(path);
#else
    FILE *file = fopen(path, "rb");
#endif
    if (file == NULL) return -1;
    unsigned char bytes[16];
    const sulfur_font view = {.data = bytes, .size = sizeof(bytes)};
    int style = -1;
    if (fread(bytes, 1, 12, file) == 12 && font_u32(&view, 0) == 0x00010000U) {
        const uint16_t count = font_u16(&view, 4);
        uint32_t head = 0, name = 0, name_size = 0;
        for (uint16_t i = 0; i < count && i < 128 && fread(bytes, 1, 16, file) == 16; ++i) {
            const uint32_t tag = font_u32(&view, 0);
            if (tag == 0x68656164U && font_u32(&view, 12) >= 46) head = font_u32(&view, 8);
            if (tag == 0x6e616d65U) {
                name = font_u32(&view, 8);
                name_size = font_u32(&view, 12);
            }
        }
        if (name != 0 && head != 0 && font_name_matches(file, name, name_size, family) &&
            font_seek(file, (uint64_t)head + 44) == 0 && fread(bytes, 1, 2, file) == 2) {
            style = font_u16(&view, 0) & 3;
        }
    }
    fclose(file);
    return style;
}

struct font_search {
    const char *family;
    char paths[4][4096];
    unsigned remaining;
    bool match_names;
};

static void font_search_file(struct font_search *search, const char *path,
                             size_t written, const char *filename)
{
    size_t length = strlen(filename);
    if (length < 5U || strcmp(filename + length - 4U, ".ttf") != 0) {
        return;
    }
    char name[128];
    const size_t prefix = strlen(search->family);
    const char *tail = font_key(filename, length - 4, name) != 0 &&
        strncmp(name, search->family, prefix) == 0 ? name + prefix : NULL;
    int style = -1;
    if (tail != NULL) {
        if (*tail == '\0' || strcmp(tail, "regular") == 0 || strcmp(tail, "plain") == 0) style = SULFUR_FONT_PLAIN;
        else if (strcmp(tail, "bold") == 0) style = SULFUR_FONT_BOLD;
        else if (strcmp(tail, "italic") == 0 || strcmp(tail, "oblique") == 0) style = SULFUR_FONT_ITALIC;
        else if (strcmp(tail, "bolditalic") == 0 || strcmp(tail, "boldoblique") == 0) style = SULFUR_FONT_BOLD_ITALIC;
    }
    if (style < 0 && search->match_names) style = font_named_face(path, search->family);
    if (style < 0) return;
    if (search->paths[style][0] == '\0' || strcmp(path, search->paths[style]) < 0) {
        memcpy(search->paths[style], path, (size_t)written + 1);
    }
}

#ifdef _WIN32
static void font_search_directory(struct font_search *search, const char *directory)
{
    char pattern[4096];
    int size = snprintf(pattern, sizeof(pattern), "%s/*", directory);
    wchar_t wide_pattern[4096];
    if (size < 0 || (size_t)size >= sizeof(pattern) ||
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pattern, -1, wide_pattern,
                            sizeof(wide_pattern) / sizeof(*wide_pattern)) == 0) {
        return;
    }
    WIN32_FIND_DATAW entry;
    HANDLE found = FindFirstFileW(wide_pattern, &entry);
    if (found == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (entry.cFileName[0] == L'.') {
            continue;
        }
        --search->remaining;
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        char filename[MAX_PATH * 4];
        if (WideCharToMultiByte(CP_UTF8, 0, entry.cFileName, -1, filename,
                                sizeof(filename), NULL, NULL) == 0) {
            continue;
        }
        char path[4096];
        int written = snprintf(path, sizeof(path), "%s/%s", directory, filename);
        if (written >= 0 && (size_t)written < sizeof(path)) {
            font_search_file(search, path, (size_t)written, filename);
        }
    } while (search->remaining != 0 && FindNextFileW(found, &entry));
    FindClose(found);
}
#else
static void font_search_directory(struct font_search *search, const char *directory, unsigned depth)
{
    DIR *dir = opendir(directory);
    if (dir == NULL) return;
    struct dirent *entry;
    while (search->remaining != 0 && (entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        --search->remaining;
        char path[4096];
        const int written = snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(path)) continue;
        struct stat info;
        if (lstat(path, &info) != 0) continue;
        if (S_ISDIR(info.st_mode) && depth != 0) {
            font_search_directory(search, path, depth - 1);
            continue;
        }
        if (S_ISLNK(info.st_mode) && stat(path, &info) != 0) continue;
        if (S_ISREG(info.st_mode)) {
            font_search_file(search, path, (size_t)written, entry->d_name);
        }
    }
    closedir(dir);
}
#endif

static void font_search_installed(struct font_search *search)
{
    search->remaining = 8192;
#ifdef _WIN32
    char directory[4096];
    if (system_fonts_directory(directory, sizeof(directory))) {
        font_search_directory(search, directory);
    }
#else
    font_search_directory(search, "/usr/share/fonts", 5);
    font_search_directory(search, "/usr/local/share/fonts", 5);
    const char *home = getenv("HOME");
    if (home != NULL && home[0] == '/') {
        char path[4096];
        const int written = snprintf(path, sizeof(path), "%s/.local/share/fonts", home);
        if (written > 0 && (size_t)written < sizeof(path)) font_search_directory(search, path, 5);
    }
#endif
}

static sulfur_status resolve_font_family(sulfur_font_cache *cache, const char *family, sulfur_font_style style,
    sulfur_font **font)
{
    char key[128];
    if (font_key(family, strlen(family), key) == 0) return SULFUR_STATUS_UNSUPPORTED;
    for (size_t i = 0; i < cache->family_count; ++i) {
        const struct font_family_entry *entry = &cache->families[i];
        if (entry->style == style && strcmp(entry->name, key) == 0) {
            *font = entry->font;
            return *font != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
        }
    }
    const unsigned preferences[] = {(unsigned)style, (unsigned)style ^ 2U, (unsigned)style ^ 1U, (unsigned)style ^ 3U};
    struct font_search search = {.family = key};
    font_search_installed(&search);
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    if (search.paths[style][0] != '\0') {
        status = cached_font_open(cache, search.paths[style], font);
    }
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        search.match_names = true;
        search.paths[style][0] = '\0';
        font_search_installed(&search);
        for (size_t i = 0; i < sizeof(preferences) / sizeof(*preferences); ++i) {
            const char *path = search.paths[preferences[i]];
            if (*path == '\0') continue;
            status = cached_font_open(cache, path, font);
            if (status != SULFUR_STATUS_UNSUPPORTED) break;
        }
    }
    if ((status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_UNSUPPORTED) &&
        cache->family_count < sizeof(cache->families) / sizeof(*cache->families)) {
        struct font_family_entry *entry = &cache->families[cache->family_count++];
        memcpy(entry->name, key, strlen(key) + 1);
        entry->font = status == SULFUR_STATUS_SUCCESS ? *font : NULL;
        entry->style = style;
    }
    return status;
}

sulfur_status sulfur_font_cache_resolve(sulfur_font_cache *cache, const char *const *families,
    size_t family_count, sulfur_font_style style, sulfur_font **font)
{
#ifdef _WIN32
    static const char *const choices[3][8] = {
        {"Times New Roman", "Georgia", "Cambria", "Palatino Linotype",
            "DejaVu Serif", "Liberation Serif", "Noto Serif", "FreeSerif"},
        {"Segoe UI", "Arial", "Calibri", "Tahoma",
            "DejaVu Sans", "Liberation Sans", "Noto Sans", "FreeSans"},
        {"Consolas", "Courier New", "Lucida Console", "Cascadia Mono",
            "DejaVu Sans Mono", "Liberation Mono", "Noto Sans Mono", "FreeMono"},
    };
    const size_t choice_count = 8;
#else
    static const char *const choices[3][4] = {
        {"DejaVu Serif", "Liberation Serif", "Noto Serif", "FreeSerif"},
        {"DejaVu Sans", "Liberation Sans", "Noto Sans", "FreeSans"},
        {"DejaVu Sans Mono", "Liberation Mono", "Noto Sans Mono", "FreeMono"},
    };
    const size_t choice_count = 4;
#endif
    if (font == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *font = NULL;
    if (cache == NULL || (unsigned)style > SULFUR_FONT_BOLD_ITALIC ||
        (family_count != 0 && families == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (family_count > 32) return SULFUR_STATUS_INVALID_RANGE;
    for (size_t i = 0; i <= family_count; ++i) {
        const char *family = i < family_count ? families[i] : "SERIF";
        if (family == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool serif = strcmp(family, "SERIF") == 0;
        const bool sans = strcmp(family, "SANS") == 0;
        const bool mono = strcmp(family, "TYPEWRITER") == 0;
        const size_t count = serif || sans || mono ? choice_count : 1;
        for (size_t j = 0; j < count; ++j) {
            const char *name = count == 1 ? family : choices[sans ? 1 : mono ? 2 : 0][j];
            const sulfur_status status = resolve_font_family(cache, name, style, font);
            if (status != SULFUR_STATUS_UNSUPPORTED) return status;
        }
    }
#ifdef _WIN32
    char directory[4096], path[4096];
    if (system_fonts_directory(directory, sizeof(directory))) {
        static const char *const names[] = {"segoeui.ttf", "arial.ttf", "times.ttf"};
        for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
            const int written = snprintf(path, sizeof(path), "%s/%s", directory, names[i]);
            if (written > 0 && (size_t)written < sizeof(path)) {
                const sulfur_status status = cached_font_open(cache, path, font);
                if (status != SULFUR_STATUS_UNSUPPORTED) return status;
            }
        }
    }
#endif
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_spatial_text_options sulfur_spatial_text_options_default(void)
{
    return (sulfur_spatial_text_options){.size = 1, .spacing = 1, .major = SULFUR_TEXT_BEGIN, .minor = SULFUR_TEXT_FIRST,
        .horizontal = true, .left_to_right = true, .top_to_bottom = true};
}

void sulfur_spatial_text_destroy(sulfur_spatial_text *text)
{
    if (text == NULL) return;
    sulfur_mesh_destroy(text->mesh);
    free(text->lines);
    *text = (sulfur_spatial_text){0};
}

static sulfur_status font_glyph_triangles(sulfur_font *font, const char *start, size_t bytes, uint16_t glyph,
    const struct sulfur_cached_glyph **result)
{
    sulfur_status status = sulfur_font_cached_outline(font, glyph, result);
    if (status != SULFUR_STATUS_SUCCESS || (*result)->triangulated) return status;
    struct sulfur_cached_glyph *entry = font->glyph_cache[glyph];
    char text[5] = {0};
    memcpy(text, start, bytes);
    sulfur_contour_f64 *contours = NULL;
    size_t count = 0;
    status = sulfur_font_text_contours(font, text, 0, 0, (float)font->units_per_em, &contours, &count, NULL);
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < contours[i].count; ++j) contours[i].points[j].y *= -1;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const size_t remaining = (1U << 20) - font->spatial_triangle_vertices;
        const size_t limit = remaining < 16384 ? remaining : 16384;
        if (count != 0 && limit < 3) status = SULFUR_STATUS_INVALID_RANGE;
        else if (count != 0) {
            status = sulfur_contours_triangulate_f64(contours, count, limit, &entry->triangles, &entry->triangle_vertices);
            if (status == SULFUR_STATUS_SUCCESS) font->spatial_triangle_vertices += entry->triangle_vertices;
        }
    }
    sulfur_contours_free_f64(contours, count);
    entry->triangulated = status == SULFUR_STATUS_SUCCESS;
    return status;
}

struct text_line_layout {
    double natural, length;
    size_t first_vertex, last_vertex;
};

static void grow_text_bounds(sulfur_text_bounds *bounds, sulfur_vec2f point)
{
    bounds->min.x = fminf(bounds->min.x, point.x);
    bounds->min.y = fminf(bounds->min.y, point.y);
    bounds->max.x = fmaxf(bounds->max.x, point.x);
    bounds->max.y = fmaxf(bounds->max.y, point.y);
}

sulfur_status sulfur_spatial_text_build(sulfur_font *font, const char *const *lines, size_t line_count,
    const double *lengths, size_t length_count, const sulfur_spatial_text_options *options,
    const sulfur_mesh_limits *limits, sulfur_spatial_text *text)
{
    enum { MAX_LINES = 1024, MAX_GLYPHS = 8192, MAX_VERTICES = 262144 };
    if (text == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *text = (sulfur_spatial_text){0};
    const sulfur_spatial_text_options o = options != NULL ? *options : sulfur_spatial_text_options_default();
    if (font == NULL || (line_count != 0 && lines == NULL) || (length_count != 0 && lengths == NULL) ||
        !(o.size > 0) || !isfinite(o.size) || !(o.spacing >= 0) || !isfinite(o.spacing) ||
        !(o.max_extent >= 0) || !isfinite(o.max_extent) ||
        (unsigned)o.major > SULFUR_TEXT_END || (unsigned)o.minor > SULFUR_TEXT_END) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (line_count > MAX_LINES || length_count > MAX_LINES) return SULFUR_STATUS_INVALID_RANGE;
    for (size_t i = 0; i < length_count; ++i) {
        if (!(lengths[i] >= 0) || !isfinite(lengths[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (line_count == 0) return SULFUR_STATUS_SUCCESS;
    struct text_line_layout *layout = calloc(line_count, sizeof(*layout));
    text->lines = calloc(line_count, sizeof(*text->lines));
    if (layout == NULL || text->lines == NULL) {
        free(layout);
        sulfur_spatial_text_destroy(text);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    text->line_count = line_count;
    const double units = (double)font->ascent - font->descent;
    const double glyph_scale = o.size / (units > 0 ? units : font->units_per_em);
    const double major_sign = (o.horizontal ? o.left_to_right : !o.top_to_bottom) ? 1 : -1;
    const double minor_sign = (o.horizontal ? !o.top_to_bottom : o.left_to_right) ? 1 : -1;
    const double step = (double)o.size * o.spacing;
    size_t vertex_limit = MAX_VERTICES;
    if (limits != NULL && limits->max_indices != 0 && limits->max_indices < vertex_limit) vertex_limit = limits->max_indices;
    size_t vertices = 0, capacity = 0, glyph_count = 0;
    double longest = 0;
    sulfur_vec3f *positions = NULL;
    sulfur_vec2f *uv = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t line = 0; line < line_count && status == SULFUR_STATUS_SUCCESS; ++line) {
        if (lines[line] == NULL) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        struct text_line_layout *row = &layout[line];
        row->first_vertex = vertices;
        const char *cursor = lines[line];
        while (*cursor != '\0' && status == SULFUR_STATUS_SUCCESS) {
            if (++glyph_count > MAX_GLYPHS) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            const char *start = cursor;
            const uint32_t codepoint = sulfur_font_next_codepoint(&cursor);
            uint16_t glyph = sulfur_font_glyph(font, codepoint);
            if (glyph == 0) {
                ++text->missing_glyphs;
                glyph = sulfur_font_glyph(font, '?');
            }
            const struct sulfur_cached_glyph *outline = NULL;
            status = font_glyph_triangles(font, start, (size_t)(cursor - start), glyph, &outline);
            if (status != SULFUR_STATUS_SUCCESS) break;
            const double width = sulfur_font_advance(font, glyph) * glyph_scale;
            const double advance = o.horizontal ? width : o.size;
            const double pen = major_sign * row->natural - (major_sign < 0 ? advance : 0);
            if (outline->triangle_vertices > vertex_limit - vertices) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            const size_t required = vertices + outline->triangle_vertices;
            if (required > capacity) {
                size_t next = capacity != 0 ? 2 * capacity : 256;
                if (next < required) next = required;
                if (next > vertex_limit) next = vertex_limit;
                sulfur_vec3f *more = realloc(positions, next * sizeof(*positions));
                if (more == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                positions = more;
                capacity = next;
            }
            const double column = (double)line * step * minor_sign;
            const double x = o.horizontal ? pen : column - width * .5;
            const double y = o.horizontal ? column : pen - font->descent * glyph_scale;
            if (fabs(x) > FLT_MAX || fabs(y) > FLT_MAX) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            for (size_t i = 0; i < outline->triangle_vertices; ++i) {
                positions[vertices++] = (sulfur_vec3f){(float)(x + outline->triangles[i].x * glyph_scale),
                    (float)(y + outline->triangles[i].y * glyph_scale), 0};
            }
            row->natural += advance;
        }
        row->last_vertex = vertices;
        row->length = line < length_count && lengths[line] > 0 && row->natural > 0 ? lengths[line] : row->natural;
        longest = fmax(longest, row->length);
    }

    double minor_min = INFINITY, minor_max = -INFINITY;
    const double block_scale = o.max_extent > 0 && longest > o.max_extent ? o.max_extent / longest : 1;
    for (size_t line = 0; line < line_count && status == SULFUR_STATUS_SUCCESS; ++line) {
        const struct text_line_layout row = layout[line];
        const double extent = row.length * block_scale;
        const double scale = row.natural > 0 ? extent / row.natural : 1;
        const double offset = o.major == SULFUR_TEXT_MIDDLE ? -major_sign * extent * .5 :
            o.major == SULFUR_TEXT_END ? -major_sign * extent : 0;
        const double base = (double)line * step * minor_sign;
        if (!isfinite(extent) || extent > FLT_MAX || fabs(base) > FLT_MAX) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        const float low = (float)fmin(offset, offset + major_sign * extent);
        const float high = (float)fmax(offset, offset + major_sign * extent);
        sulfur_text_bounds bounds = {.min = {INFINITY,INFINITY}, .max = {-INFINITY,-INFINITY}};
        for (size_t i = row.first_vertex; i < row.last_vertex; ++i) {
            sulfur_vec3f *point = &positions[i];
            float *major = o.horizontal ? &point->x : &point->y;
            *major = (float)((double)*major * scale + offset);
            grow_text_bounds(&bounds, (sulfur_vec2f){point->x, point->y});
        }
        if (row.first_vertex == row.last_vertex) {
            const float baseline = (float)base;
            bounds = (sulfur_text_bounds){{baseline,baseline},{baseline,baseline}};
        }
        if (o.horizontal) { bounds.min.x = low; bounds.max.x = high; }
        else { bounds.min.y = low; bounds.max.y = high; }
        text->lines[line] = bounds;
        minor_min = fmin(minor_min, o.horizontal ? bounds.min.y : bounds.min.x);
        minor_max = fmax(minor_max, o.horizontal ? bounds.max.y : bounds.max.x);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        double move = 0;
        if (o.minor == SULFUR_TEXT_MIDDLE) move = -(minor_min + minor_max) * .5;
        else if (o.minor == SULFUR_TEXT_END) {
            const sulfur_text_bounds last = text->lines[line_count - 1];
            move = o.horizontal ? -(minor_sign > 0 ? last.max.y : last.min.y) :
                -(minor_sign > 0 ? last.max.x : last.min.x);
        }
        else if (o.minor == SULFUR_TEXT_BEGIN || (!o.horizontal && o.minor == SULFUR_TEXT_FIRST)) {
            const sulfur_text_bounds first = text->lines[0];
            move = o.horizontal ? -(minor_sign < 0 ? first.max.y : first.min.y) :
                -(minor_sign > 0 ? first.min.x : first.max.x);
        }
        text->bounds = (sulfur_text_bounds){{INFINITY,INFINITY},{-INFINITY,-INFINITY}};
        for (size_t i = 0; i < line_count; ++i) {
            sulfur_text_bounds *bounds = &text->lines[i];
            float *low = o.horizontal ? &bounds->min.y : &bounds->min.x;
            float *high = o.horizontal ? &bounds->max.y : &bounds->max.x;
            if (fabs(*low + move) > FLT_MAX || fabs(*high + move) > FLT_MAX) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            *low = (float)(*low + move);
            *high = (float)(*high + move);
            grow_text_bounds(&text->bounds, bounds->min);
            grow_text_bounds(&text->bounds, bounds->max);
        }
        text->origin = (sulfur_vec2f){text->bounds.min.x,text->bounds.max.y};
        const sulfur_vec2f uv_origin = o.horizontal ? (sulfur_vec2f){0,(float)move} : (sulfur_vec2f){(float)move,0};
        if (vertices != 0 && status == SULFUR_STATUS_SUCCESS) {
            uv = malloc(vertices * sizeof(*uv));
            if (uv == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            size_t written = 0;
            for (size_t i = 0; i < vertices && status == SULFUR_STATUS_SUCCESS; i += 3) {
                for (size_t j = i; j < i + 3; ++j) {
                    sulfur_vec3f *point = &positions[j];
                    if (o.horizontal) point->y = (float)(point->y + move);
                    else point->x = (float)(point->x + move);
                    if (!isfinite(point->x) || !isfinite(point->y)) status = SULFUR_STATUS_INVALID_RANGE;
                }
                const sulfur_vec3f a = positions[i], b = positions[i+1], c = positions[i+2];
                const double area = ((double)b.x - a.x) * ((double)c.y - a.y) -
                    ((double)b.y - a.y) * ((double)c.x - a.x);
                if (area == 0) continue;
                const sulfur_vec3f triangle[] = {a, b, c};
                for (size_t j = 0; j < 3; ++j) {
                    positions[written] = triangle[j];
                    uv[written++] = (sulfur_vec2f){(triangle[j].x - uv_origin.x) / o.size,
                        (triangle[j].y - uv_origin.y) / o.size};
                }
            }
            vertices = written;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && vertices != 0) {
        const sulfur_vec3f normal = {0,0,1};
        const sulfur_mesh_batch batch = {
            .positions = {.data = positions, .byte_count = vertices * sizeof(*positions), .count = (uint32_t)vertices},
            .normals = {.data = &normal, .byte_count = sizeof(normal), .count = 1, .rate = SULFUR_MESH_ATTRIBUTE_CONSTANT},
            .texcoords = {.data = uv, .byte_count = vertices * sizeof(*uv), .count = (uint32_t)vertices},
            .corner_count = (uint32_t)vertices, .topology = SULFUR_MESH_INPUT_TRIANGLES, .material = UINT32_MAX};
        const sulfur_mesh_build_options build = {.limits = limits != NULL ? *limits : (sulfur_mesh_limits){0}};
        status = sulfur_mesh_build(&batch, &build, NULL, 0, NULL, 0, &text->mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_mesh_edit edit;
            status = sulfur_mesh_get_edit(text->mesh, &edit);
            if (status == SULFUR_STATUS_SUCCESS) {
                edit.sections[0].single_sided = o.solid;
                edit.sections[0].double_sided = !o.solid;
            }
        }
    }
    free(layout);
    free(positions);
    free(uv);
    if (status != SULFUR_STATUS_SUCCESS) sulfur_spatial_text_destroy(text);
    return status;
}
