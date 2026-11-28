#include "graphics_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t font_u16(const struct sulfur_graphics_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 2U) {
        return 0U;
    }
    return (uint16_t)((uint16_t)font->data[offset] << 8U | font->data[offset + 1U]);
}

static uint32_t font_u32(const struct sulfur_graphics_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 4U) {
        return 0U;
    }
    return (uint32_t)font->data[offset] << 24U |
           (uint32_t)font->data[offset + 1U] << 16U |
           (uint32_t)font->data[offset + 2U] << 8U |
           font->data[offset + 3U];
}

static bool font_parse(struct sulfur_graphics_font *font)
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

static bool font_load(struct sulfur_graphics_font *font)
{
    static const char *const paths[] = {
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/NotoSans-Regular.ttf",
    };
    for (size_t i = 0U; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        FILE *file = fopen(paths[i], "rb");
        if (file == NULL) {
            continue;
        }
        if (fseek(file, 0, SEEK_END) != 0) {
            fclose(file);
            continue;
        }
        long length = ftell(file);
        if (length <= 0L || length > 16L * 1024L * 1024L ||
            fseek(file, 0, SEEK_SET) != 0) {
            fclose(file);
            continue;
        }
        font->data = malloc((size_t)length);
        if (font->data == NULL) {
            fclose(file);
            return false;
        }
        font->size = (size_t)length;
        size_t read_bytes = fread(font->data, 1U, font->size, file);
        fclose(file);
        if (read_bytes == font->size && font_parse(font)) {
            return true;
        }
        free(font->data);
        *font = (struct sulfur_graphics_font){0};
    }
    return false;
}

sulfur_status sulfur_graphics_font_create(sulfur_graphics_context *context,
                                          const uint8_t *ttf_data, size_t byte_count,
                                          sulfur_graphics_font **font)
{
    if (font == NULL || context == NULL || ttf_data == NULL || byte_count == 0U ||
        context->font_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *font = NULL;
    sulfur_graphics_font *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->data = malloc(byte_count);
    if (created->data == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(created->data, ttf_data, byte_count);
    created->size = byte_count;
    if (!font_parse(created)) {
        sulfur_graphics_font_release(created);
        free(created);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    created->context = context;
    created->owned = true;
    ++context->font_count;
    *font = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_font_destroy(sulfur_graphics_font *font)
{
    if (font == NULL || !font->owned || font->context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    --font->context->font_count;
    sulfur_graphics_font_release(font);
    free(font);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_default_font(sulfur_graphics_context *context,
                                               sulfur_graphics_font **borrowed_font)
{
    if (context == NULL || borrowed_font == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *borrowed_font = NULL;
    if (context->font.data == NULL && !font_load(&context->font)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    context->font.context = context;
    *borrowed_font = &context->font;
    return SULFUR_STATUS_SUCCESS;
}

static uint16_t font_glyph(const struct sulfur_graphics_font *font, uint32_t codepoint)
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

static uint16_t font_advance(const struct sulfur_graphics_font *font, uint16_t glyph)
{
    uint16_t metric = glyph < font->metric_count ? glyph : font->metric_count - 1U;
    return font_u16(font, font->hmtx + (size_t)metric * 4U);
}

sulfur_status sulfur_graphics_font_get_metrics(const sulfur_graphics_font *font,
                                               float size,
                                               sulfur_graphics_font_metrics *metrics)
{
    if (font == NULL || metrics == NULL || !isfinite(size) || size <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float scale = size / font->units_per_em;
    *metrics = (sulfur_graphics_font_metrics){
        .ascent = font->ascent * scale,
        .descent = font->descent * scale,
        .line_gap = font->line_gap * scale,
        .line_height = (font->ascent - font->descent + font->line_gap) * scale,
    };
    return isfinite(metrics->line_height) ? SULFUR_STATUS_SUCCESS :
           SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_graphics_font_has_glyph(const sulfur_graphics_font *font,
                                             uint32_t codepoint, bool *supported)
{
    if (font == NULL || supported == NULL || codepoint > 0x10ffffU ||
        (codepoint >= 0xd800U && codepoint <= 0xdfffU)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *supported = font_glyph(font, codepoint) != 0U;
    return SULFUR_STATUS_SUCCESS;
}

struct glyph_point {
    float x;
    float y;
    uint8_t flags;
};

struct glyph_edge {
    float x1;
    float y1;
    float x2;
    float y2;
};

struct glyph_outline {
    struct glyph_edge *edges;
    size_t count;
    size_t capacity;
};

struct sulfur_graphics_cached_glyph {
    struct glyph_edge *edges;
    size_t count;
};

void sulfur_graphics_font_release(sulfur_graphics_font *font)
{
    if (font == NULL) {
        return;
    }
    if (font->glyph_cache != NULL) {
        for (uint32_t i = 0U; i < font->glyph_count; ++i) {
            if (font->glyph_cache[i] != NULL) {
                free(font->glyph_cache[i]->edges);
                free(font->glyph_cache[i]);
            }
        }
    }
    free(font->glyph_cache);
    free(font->data);
    *font = (sulfur_graphics_font){0};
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
    float previous_x = start.x;
    float previous_y = start.y;
    for (uint32_t step = 1U; step <= 12U; ++step) {
        float t = (float)step / 12.0f;
        float opposite = 1.0f - t;
        float x = opposite * opposite * start.x + 2.0f * opposite * t * control.x +
                  t * t * end.x;
        float y = opposite * opposite * start.y + 2.0f * opposite * t * control.y +
                  t * t * end.y;
        if (!add_glyph_edge(outline, transform, previous_x, previous_y, x, y)) {
            return false;
        }
        previous_x = x;
        previous_y = y;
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

static bool flatten_glyph(const struct sulfur_graphics_font *font, uint16_t glyph,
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

static sulfur_status font_cached_outline(sulfur_graphics_font *font,
                                         uint16_t glyph,
                                         const struct sulfur_graphics_cached_glyph **cached)
{
    if (font->glyph_cache == NULL) {
        font->glyph_cache = calloc(font->glyph_count, sizeof(*font->glyph_cache));
        if (font->glyph_cache == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (font->glyph_cache[glyph] == NULL) {
        struct sulfur_graphics_cached_glyph *created = calloc(1U, sizeof(*created));
        if (created == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        struct glyph_outline outline = {0};
        if (!flatten_glyph(font, glyph,
                           (struct glyph_transform){.xx = 1.0f, .yy = 1.0f},
                           &outline, 0U)) {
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

static uint32_t next_codepoint(const char **cursor)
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

sulfur_status sulfur_graphics_font_measure(const sulfur_graphics_font *font,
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
        uint16_t glyph = font_glyph(font, next_codepoint(&cursor));
        if (glyph == 0U) {
            glyph = font_glyph(font, '?');
        }
        measured += font_advance(font, glyph) * pixels_per_unit;
        if (!isfinite(measured)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *width = measured;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_emit_glyph(sulfur_graphics_target *target,
                                          sulfur_graphics_font *font,
                                          uint16_t glyph, float x, float baseline,
                                          float pixels_per_unit,
                                          sulfur_graphics_color color)
{
    const struct sulfur_graphics_cached_glyph *outline = NULL;
    sulfur_status status = font_cached_outline(font, glyph, &outline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (outline->count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t edge_start = target->edge_count;
    float min_x = INFINITY;
    float min_y = INFINITY;
    float max_x = -INFINITY;
    float max_y = -INFINITY;
    float scale = (float)target->scale;
    for (size_t i = 0U; i < outline->count; ++i) {
        struct glyph_edge edge = outline->edges[i];
        sulfur_vec3f first = {x + edge.x1 * pixels_per_unit,
                              baseline - edge.y1 * pixels_per_unit, 0.0f};
        sulfur_vec3f last = {x + edge.x2 * pixels_per_unit,
                             baseline - edge.y2 * pixels_per_unit, 0.0f};
        sulfur_vec3f mapped_first = {0};
        sulfur_vec3f mapped_last = {0};
        status = sulfur_transform_point_f32(target->mapping, first, &mapped_first);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_transform_point_f32(target->mapping, last, &mapped_last);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        struct sulfur_graphics_edge transformed = {
            .x1 = (mapped_first.x + target->pane_origin[0]) * scale,
            .y1 = (mapped_first.y + target->pane_origin[1]) * scale,
            .x2 = (mapped_last.x + target->pane_origin[0]) * scale,
            .y2 = (mapped_last.y + target->pane_origin[1]) * scale,
        };
        if (!isfinite(transformed.x1) || !isfinite(transformed.y1) ||
            !isfinite(transformed.x2) || !isfinite(transformed.y2)) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        min_x = fminf(min_x, fminf(transformed.x1, transformed.x2));
        min_y = fminf(min_y, fminf(transformed.y1, transformed.y2));
        max_x = fmaxf(max_x, fmaxf(transformed.x1, transformed.x2));
        max_y = fmaxf(max_y, fmaxf(transformed.y1, transformed.y2));
        status = sulfur_graphics_add_edge(target, transformed);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        target->edge_count = edge_start;
        return status;
    }
    struct sulfur_graphics_primitive primitive = {
        .bounds = {min_x, min_y, max_x, max_y},
        .color = {color.red, color.green, color.blue, color.alpha},
        .detail = {(float)edge_start, (float)outline->count},
        .extra = {3.0f, 0.0f, 0.0f, (float)target->clip_path_head},
    };
    memcpy(primitive.clip, target->clip, sizeof(primitive.clip));
    status = sulfur_graphics_add_primitive(target, primitive);
    if (status != SULFUR_STATUS_SUCCESS) {
        target->edge_count = edge_start;
    }
    return status;
}

sulfur_status sulfur_graphics_text_measure(sulfur_graphics_context *context,
                                           const char *text, float size, float *width)
{
    sulfur_graphics_font *font = NULL;
    sulfur_status status = sulfur_graphics_get_default_font(context, &font);
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_graphics_font_measure(font, text, size, width) : status;
}

float sulfur_graphics_text_baseline(sulfur_graphics_context *context,
                                    float top, float height, float size)
{
    sulfur_graphics_font *font = NULL;
    if (sulfur_graphics_get_default_font(context, &font) != SULFUR_STATUS_SUCCESS) {
        return top + height * 0.5f;
    }
    float font_scale = size / (float)font->units_per_em;
    return top + height * 0.5f +
           (font->ascent + font->descent) * font_scale * 0.5f;
}

sulfur_status sulfur_graphics_draw_text(sulfur_graphics_target *target, const char *text,
                                        float x, float baseline, float size,
                                        float max_width, sulfur_graphics_color color)
{
    if (target == NULL || !target->frame_active || text == NULL ||
        size <= 0.0f || max_width < 0.0f ||
        !isfinite(x) || !isfinite(baseline) || !isfinite(size) ||
        !isfinite(max_width) || !isfinite(color.red) ||
        !isfinite(color.green) || !isfinite(color.blue) ||
        !isfinite(color.alpha) || color.red < 0.0f || color.red > 1.0f ||
        color.green < 0.0f || color.green > 1.0f ||
        color.blue < 0.0f || color.blue > 1.0f ||
        color.alpha < 0.0f || color.alpha > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_context *context = target->context;
    struct sulfur_graphics_text_cache *cache = &target->text_cache;
    if (target->clip_path_head == 0U && cache->text != NULL && strcmp(cache->text, text) == 0 &&
        cache->x == x && cache->baseline == baseline && cache->size == size &&
        cache->max_width == max_width && cache->scale == target->scale &&
        memcmp(cache->clip, target->clip, sizeof(cache->clip)) == 0 &&
        memcmp(cache->pane_origin, target->pane_origin,
               sizeof(cache->pane_origin)) == 0 &&
        memcmp(&cache->mapping, &target->mapping, sizeof(cache->mapping)) == 0) {
        size_t primitive_start = target->primitive_count;
        size_t edge_start = target->edge_count;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; i < cache->edge_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_graphics_add_edge(target, cache->edges[i]);
        }
        for (size_t i = 0U; i < cache->primitive_count &&
                            status == SULFUR_STATUS_SUCCESS; ++i) {
            struct sulfur_graphics_primitive primitive = cache->primitives[i];
            primitive.detail[0] += (float)edge_start;
            primitive.color[0] = color.red;
            primitive.color[1] = color.green;
            primitive.color[2] = color.blue;
            primitive.color[3] = color.alpha;
            status = sulfur_graphics_add_primitive(target, primitive);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            target->primitive_count = primitive_start;
            target->edge_count = edge_start;
        }
        return status;
    }
    sulfur_graphics_font *font = NULL;
    sulfur_status font_status = sulfur_graphics_get_default_font(context, &font);
    if (font_status != SULFUR_STATUS_SUCCESS) {
        return font_status;
    }
    size_t bytes = strlen(text);
    if (bytes > SIZE_MAX / sizeof(uint16_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint16_t *glyphs = malloc((bytes + 1U) * sizeof(*glyphs));
    if (glyphs == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    float pixels_per_unit = size / (float)font->units_per_em;
    float available = max_width;
    if (!isfinite(pixels_per_unit) || !isfinite(available)) {
        free(glyphs);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const char *cursor = text;
    size_t count = 0U;
    float measured = 0.0f;
    while (*cursor != '\0') {
        uint16_t glyph = font_glyph(font, next_codepoint(&cursor));
        glyphs[count++] = glyph != 0U ? glyph : font_glyph(font, '?');
        measured += font_advance(font, glyphs[count - 1U]) * pixels_per_unit;
    }
    uint16_t ellipsis = font_glyph(font, 0x2026U);
    float ellipsis_width = ellipsis != 0U ?
        font_advance(font, ellipsis) * pixels_per_unit : 0.0f;
    bool truncated = measured > available;
    if (truncated) {
        while (count != 0U && measured + ellipsis_width > available) {
            measured -= font_advance(font, glyphs[--count]) * pixels_per_unit;
        }
    }
    float pen_x = x;
    float pen_y = baseline;
    size_t primitive_start = target->primitive_count;
    size_t edge_start = target->edge_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count; ++i) {
        status = graphics_emit_glyph(target, font, glyphs[i], pen_x, pen_y,
                                     pixels_per_unit, color);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        pen_x += font_advance(font, glyphs[i]) * pixels_per_unit;
    }
    if (status == SULFUR_STATUS_SUCCESS && truncated && ellipsis != 0U &&
        pen_x + ellipsis_width <= x + max_width) {
        status = graphics_emit_glyph(target, font, ellipsis, pen_x, pen_y,
                                     pixels_per_unit, color);
    }
    free(glyphs);
    if (status != SULFUR_STATUS_SUCCESS) {
        target->primitive_count = primitive_start;
        target->edge_count = edge_start;
        return status;
    }
    size_t generated_primitives = target->primitive_count - primitive_start;
    size_t generated_edges = target->edge_count - edge_start;
    bool cache_sizes_valid = generated_primitives <= SIZE_MAX / sizeof(*target->primitives) &&
                             generated_edges <= SIZE_MAX / sizeof(*target->edges);
    char *cache_text = cache_sizes_valid ? malloc(bytes + 1U) : NULL;
    struct sulfur_graphics_primitive *cache_primitives = !cache_sizes_valid ||
        generated_primitives == 0U
        ? NULL : malloc(generated_primitives * sizeof(*cache_primitives));
    struct sulfur_graphics_edge *cache_edges = !cache_sizes_valid || generated_edges == 0U
        ? NULL : malloc(generated_edges * sizeof(*cache_edges));
    if (cache_sizes_valid && cache_text != NULL &&
        (generated_primitives == 0U || cache_primitives != NULL) &&
        (generated_edges == 0U || cache_edges != NULL)) {
        memcpy(cache_text, text, bytes + 1U);
        if (generated_primitives != 0U) {
            memcpy(cache_primitives, target->primitives + primitive_start,
                   generated_primitives * sizeof(*cache_primitives));
            for (size_t i = 0U; i < generated_primitives; ++i) {
                cache_primitives[i].detail[0] -= (float)edge_start;
            }
        }
        if (generated_edges != 0U) {
            memcpy(cache_edges, target->edges + edge_start,
                   generated_edges * sizeof(*cache_edges));
        }
        free(cache->text);
        free(cache->primitives);
        free(cache->edges);
        *cache = (struct sulfur_graphics_text_cache){
            .text = cache_text,
            .x = x,
            .baseline = baseline,
            .size = size,
            .max_width = max_width,
            .scale = target->scale,
            .mapping = target->mapping,
            .primitives = cache_primitives,
            .primitive_count = generated_primitives,
            .edges = cache_edges,
            .edge_count = generated_edges,
        };
        memcpy(cache->clip, target->clip, sizeof(cache->clip));
        memcpy(cache->pane_origin, target->pane_origin,
               sizeof(cache->pane_origin));
    } else {
        free(cache_text);
        free(cache_primitives);
        free(cache_edges);
    }
    return status;
}

sulfur_status sulfur_graphics_draw_font_text(
    sulfur_graphics_target *target, sulfur_graphics_font *font,
    const char *utf8, float x, float baseline, float size, float max_width,
    sulfur_graphics_text_alignment alignment, sulfur_graphics_color color)
{
    if (target == NULL || !target->frame_active || font == NULL ||
        font->context != target->context || utf8 == NULL ||
        !isfinite(x) || !isfinite(baseline) || !isfinite(size) || size <= 0.0f ||
        !isfinite(max_width) || max_width < 0.0f ||
        alignment < SULFUR_GRAPHICS_TEXT_LEFT ||
        alignment > SULFUR_GRAPHICS_TEXT_RIGHT ||
        !isfinite(color.red) || !isfinite(color.green) ||
        !isfinite(color.blue) || !isfinite(color.alpha) ||
        color.red < 0.0f || color.red > 1.0f ||
        color.green < 0.0f || color.green > 1.0f ||
        color.blue < 0.0f || color.blue > 1.0f ||
        color.alpha < 0.0f || color.alpha > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t bytes = strlen(utf8);
    if (bytes >= SIZE_MAX / sizeof(uint16_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint16_t *glyphs = malloc((bytes + 1U) * sizeof(*glyphs));
    if (glyphs == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    float pixels_per_unit = size / font->units_per_em;
    float measured = 0.0f;
    size_t count = 0U;
    const char *cursor = utf8;
    while (*cursor != '\0') {
        uint16_t glyph = font_glyph(font, next_codepoint(&cursor));
        glyphs[count] = glyph != 0U ? glyph : font_glyph(font, '?');
        measured += font_advance(font, glyphs[count]) * pixels_per_unit;
        ++count;
    }
    if (!isfinite(measured) || !isfinite(pixels_per_unit)) {
        free(glyphs);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint16_t ellipsis = font_glyph(font, 0x2026U);
    float ellipsis_width = ellipsis != 0U ?
        font_advance(font, ellipsis) * pixels_per_unit : 0.0f;
    bool truncated = max_width > 0.0f && measured > max_width;
    if (truncated) {
        while (count != 0U && measured + ellipsis_width > max_width) {
            measured -= font_advance(font, glyphs[--count]) * pixels_per_unit;
        }
    }
    bool append_ellipsis = truncated && ellipsis != 0U &&
                           measured + ellipsis_width <= max_width;
    float rendered_width = measured + (append_ellipsis ? ellipsis_width : 0.0f);
    float alignment_fraction = alignment == SULFUR_GRAPHICS_TEXT_LEFT ? 0.0f :
                               alignment == SULFUR_GRAPHICS_TEXT_CENTER ? 0.5f : 1.0f;
    float pen_x = x + (max_width > 0.0f ?
        (max_width - rendered_width) * alignment_fraction :
        -rendered_width * alignment_fraction);
    if (!isfinite(pen_x)) {
        free(glyphs);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t primitive_start = target->primitive_count;
    size_t edge_start = target->edge_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count; ++i) {
        status = graphics_emit_glyph(target, font, glyphs[i], pen_x, baseline,
                                     pixels_per_unit, color);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        pen_x += font_advance(font, glyphs[i]) * pixels_per_unit;
    }
    if (status == SULFUR_STATUS_SUCCESS && append_ellipsis) {
        status = graphics_emit_glyph(target, font, ellipsis, pen_x, baseline,
                                     pixels_per_unit, color);
    }
    free(glyphs);
    if (status != SULFUR_STATUS_SUCCESS) {
        target->primitive_count = primitive_start;
        target->edge_count = edge_start;
    }
    return status;
}

sulfur_status sulfur_graphics_font_text_contours(
    sulfur_graphics_font *font, const char *utf8, float x, float baseline,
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
        uint16_t glyph = font_glyph(font, next_codepoint(&cursor));
        if (glyph == 0U) {
            glyph = font_glyph(font, '?');
        }
        const struct sulfur_graphics_cached_glyph *outline = NULL;
        sulfur_status st = font_cached_outline(font, glyph, &outline);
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
        pen_x += (float)font_advance(font, glyph) * pixels_per_unit;
    }
    if (advance_out != NULL) {
        *advance_out = pen_x - x;
    }
    *contours_out = contours;
    *count_out = c_count;
    return SULFUR_STATUS_SUCCESS;
}

