#include "graphics_internal.h"
#include "text/font_internal.h"

#include <sulfur/math/convolution.h>
#include <sulfur/math/hash.h>

#include <hb.h>
#include <hb-ot.h>
#include <fribidi.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct text_glyph {
    uint16_t id;
    float advance, dx, dy;
    unsigned cluster;
    bool rtl;
    sulfur_graphics_font *font;
};

static sulfur_graphics_font *graphics_symbol_font(sulfur_graphics_context *context)
{
    if (!context->symbol_font_ready) {
        context->symbol_font_ready = true;
#ifdef _WIN32
        if (font_load_symbols(&context->symbol_font.native) == SULFUR_STATUS_SUCCESS) {
            context->symbol_font.context = context;
        }
#else
        static const char *const paths[] = {
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf",
        };
        for (size_t i = 0U; i < sizeof(paths) / sizeof(paths[0]); ++i) {
            if (sulfur_font_load(paths[i], &context->symbol_font.native) == SULFUR_STATUS_SUCCESS) {
                context->symbol_font.context = context;
                break;
            }
        }
#endif
    }
    return context->symbol_font.native != NULL ? &context->symbol_font : NULL;
}

sulfur_status sulfur_graphics_set_text_preferences(sulfur_graphics_context *context,
    sulfur_graphics_font *const *fonts, size_t count, bool rtl)
{
    if (!context || (count && !fonts) || count > SIZE_MAX / sizeof(*fonts))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < count; ++i) {
        if (!fonts[i] || fonts[i]->context != context) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_font **copy = count ? malloc(count * sizeof(*copy)) : NULL;
    if (count && !copy) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (count) memcpy(copy, fonts, count * sizeof(*copy));
    free(context->preferences);
    context->preferences = copy;
    context->preference_count = count;
    context->rtl = rtl;
    ++context->text_revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_graphics_font *resolve_face(sulfur_graphics_font *font, uint32_t cp)
{
    sulfur_graphics_context *context = font->context;
    if (font->owned && sulfur_font_glyph(font->native, cp)) return font;
    for (size_t i = 0; i < context->preference_count; ++i) {
        sulfur_graphics_font *candidate = context->preferences[i];
        if (sulfur_font_glyph(candidate->native, cp)) return candidate;
    }
    if (sulfur_font_glyph(font->native, cp)) return font;
    sulfur_graphics_font *symbols = graphics_symbol_font(context);
    return symbols && sulfur_font_glyph(symbols->native, cp) ? symbols : font;
}

struct text_run {
    sulfur_graphics_font *font;
    hb_script_t script;
    int start, end;
    unsigned byte_offset;
};

/* Building a face reads and checks the font's tables, so each font keeps its own. */
static sulfur_status font_shaper(sulfur_graphics_font *font, hb_font_t **shaper)
{
    if (font->shaper == NULL) {
        const sulfur_font *native = font->native;
        if (native->size > UINT_MAX) return SULFUR_STATUS_INVALID_RANGE;
        hb_blob_t *blob = hb_blob_create((const char *)native->data, (unsigned)native->size,
            HB_MEMORY_MODE_READONLY, NULL, NULL);
        hb_face_t *face = hb_face_create(blob, 0);
        hb_font_t *created = hb_font_create(face);
        const bool allocated = blob != hb_blob_get_empty() && face != hb_face_get_empty() &&
            created != hb_font_get_empty();
        hb_face_destroy(face);
        hb_blob_destroy(blob);
        if (!allocated) {
            hb_font_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        hb_ot_font_set_funcs(created);
        font->shaper = created;
    }
    *shaper = font->shaper;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status shape_run(const struct text_run *run, const FriBidiChar *chars,
    int length, bool rtl, float size, struct text_glyph **output, size_t *count, float *width)
{
    sulfur_font *native = run->font->native;
    hb_font_t *font = NULL;
    sulfur_status status = font_shaper(run->font, &font);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    hb_buffer_t *buffer = hb_buffer_create();
    hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer, run->script);
    hb_buffer_add_utf32(buffer, chars, length, run->start, run->end - run->start);
    hb_shape(font, buffer, NULL, 0);
    unsigned n = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &n);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buffer, NULL);
    status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (hb_buffer_allocation_successful(buffer) && n <= SIZE_MAX / sizeof(**output) - *count) {
        struct text_glyph *grown = n ? realloc(*output, (*count + n) * sizeof(**output)) : *output;
        if (grown || !n) {
            *output = grown;
            float scale = size / native->units_per_em;
            for (unsigned i = 0; i < n; ++i) {
                uint32_t id = info[i].codepoint;
                bool missing = !id || id >= native->glyph_count;
                if (missing) id = sulfur_font_glyph(native, '?');
                float advance = scale * (missing ? sulfur_font_advance(native, id) : pos[i].x_advance);
                grown[(*count)++] = (struct text_glyph){.font = run->font, .id = id,
                    .cluster = info[i].cluster, .rtl = rtl,
                    .advance = advance, .dx = scale * pos[i].x_offset, .dy = -scale * pos[i].y_offset};
                *width += advance;
            }
            status = isfinite(*width) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
        }
    }
    hb_buffer_destroy(buffer);
    return status;
}

static sulfur_status shape_text(sulfur_graphics_font *font, const char *text, float size,
    struct text_glyph **output, size_t *count, float *width)
{
    *output = NULL;
    *count = 0;
    *width = 0;
    size_t bytes = strlen(text);
    if (!bytes) return SULFUR_STATUS_SUCCESS;
    if (bytes > INT_MAX || bytes > SIZE_MAX / sizeof(struct text_run)) return SULFUR_STATUS_INVALID_RANGE;
    FriBidiChar *chars = malloc(bytes * sizeof(*chars));
    FriBidiLevel *levels = malloc(bytes * sizeof(*levels));
    FriBidiStrIndex *map = malloc(bytes * sizeof(*map));
    struct text_run *runs = calloc(bytes, sizeof(*runs));
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (!chars || !levels || !map || !runs) goto done;
    int length = 0;
    const char *cursor = text;
    while (*cursor) {
        runs[length].byte_offset = (unsigned)(cursor - text);
        chars[length++] = sulfur_font_next_codepoint(&cursor);
    }
    FriBidiParType base = font->context->rtl ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
    if (!fribidi_log2vis(chars, length, &base, NULL, NULL, map, levels)) goto done;
    for (int i = 0; i < length;) {
        int start = i;
        sulfur_graphics_font *face = resolve_face(font, chars[i]);
        hb_script_t script = HB_SCRIPT_COMMON;
        do {
            hb_script_t next = hb_unicode_script(hb_unicode_funcs_get_default(), chars[i]);
            if (next != HB_SCRIPT_COMMON && next != HB_SCRIPT_INHERITED) {
                if (script != HB_SCRIPT_COMMON && script != next) break;
                script = next;
            }
            ++i;
        } while (i < length && levels[i] == levels[start] && resolve_face(font, chars[i]) == face);
        for (int j = start; j < i; ++j) {
            runs[j].font = face;
            runs[j].script = script;
            runs[j].start = start;
            runs[j].end = i;
        }
    }
    status = SULFUR_STATUS_SUCCESS;
    for (int i = 0; i < length && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct text_run *run = &runs[map[i]];
        if (run->start != map[i]) continue;
        status = shape_run(run, chars, length, levels[run->start] & 1, size, output, count, width);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t i = 0; i < *count; ++i) {
            struct text_glyph *glyph = *output + i;
            glyph->cluster = runs[glyph->cluster].byte_offset;
        }
    }
done:
    free(chars);
    free(levels);
    free(map);
    free(runs);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(*output);
        *output = NULL;
    }
    return status;
}

static float text_glyph_scale(const struct text_glyph *glyph, float size)
{
    return size / (float)glyph->font->native->units_per_em;
}

static sulfur_status create_font(sulfur_graphics_context *context, const char *location,
    const uint8_t *ttf_data, size_t byte_count, sulfur_graphics_font **font)
{
    if (font == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *font = NULL;
    if (context == NULL || context->font_count == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_font *created = calloc(1, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_status status = location ? sulfur_font_load(location, &created->native) :
        sulfur_font_create(ttf_data, byte_count, &created->native);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->context = context;
    created->revision = ++context->resource_revision;
    created->owned = true;
    ++context->font_count;
    *font = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_font_load(sulfur_graphics_context *context,
    const char *location, sulfur_graphics_font **font)
{
    return create_font(context, location, NULL, 0, font);
}

sulfur_status sulfur_graphics_font_create(sulfur_graphics_context *context,
    const uint8_t *ttf_data, size_t byte_count, sulfur_graphics_font **font)
{
    return create_font(context, NULL, ttf_data, byte_count, font);
}

void sulfur_graphics_font_release(sulfur_graphics_font *font)
{
    hb_font_destroy(font->shaper);
    sulfur_font_destroy(font->native);
    *font = (sulfur_graphics_font){0};
}

sulfur_status sulfur_graphics_font_destroy(sulfur_graphics_font *font)
{
    if (font == NULL || !font->owned || font->context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_context *context = font->context;
    size_t kept = 0;
    for (size_t i = 0; i < context->preference_count; ++i) {
        if (context->preferences[i] != font) context->preferences[kept++] = context->preferences[i];
    }
    if (kept != context->preference_count) ++context->text_revision;
    context->preference_count = kept;
    --font->context->font_count;
    sulfur_graphics_font_release(font);
    free(font);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_default_font(sulfur_graphics_context *context, sulfur_graphics_font **font)
{
    if (context == NULL || font == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *font = NULL;
    if (context->font.native == NULL) {
        const sulfur_status status = sulfur_font_load_default(&context->font.native);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        context->font.context = context;
    }
    *font = &context->font;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_font_get_metrics(const sulfur_graphics_font *font, float size,
    sulfur_graphics_font_metrics *metrics)
{
    if (font == NULL || metrics == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_font_metrics native;
    const sulfur_status status = sulfur_font_get_metrics(font->native, size, &native);
    if (status == SULFUR_STATUS_SUCCESS) {
        *metrics = (sulfur_graphics_font_metrics){native.ascent, native.descent, native.line_gap, native.line_height};
    }
    return status;
}

sulfur_status sulfur_graphics_font_positions(const sulfur_graphics_font *font, const char *utf8,
    float size, sulfur_graphics_text_position *positions, size_t count)
{
    if (!font || !utf8 || !positions || !count || !isfinite(size) || size <= 0 ||
        positions[0].byte_offset != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t bytes = strlen(utf8);
    for (size_t i = 0; i < count; ++i) {
        size_t offset = positions[i].byte_offset;
        if (offset >= bytes || (i && positions[i - 1].byte_offset >= offset) ||
            ((unsigned char)utf8[offset] & 0xc0) == 0x80) return SULFUR_STATUS_INVALID_ARGUMENT;
        positions[i].leading = NAN;
    }
    struct text_glyph *glyphs;
    size_t n;
    float width;
    sulfur_status status = shape_text((sulfur_graphics_font *)font, utf8, size, &glyphs, &n, &width);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float pen = 0;
    for (size_t i = 0; i < n; ++i) {
        size_t lo = 0, hi = count;
        while (lo + 1 < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (positions[mid].byte_offset <= glyphs[i].cluster) lo = mid;
            else hi = mid;
        }
        sulfur_graphics_text_position *pos = positions + lo;
        float end = pen + glyphs[i].advance;
        if (isnan(pos->leading)) {
            pos->leading = glyphs[i].rtl ? end : pen;
            pos->trailing = glyphs[i].rtl ? pen : end;
        } else if (glyphs[i].rtl) {
            pos->leading = end;
        } else {
            pos->trailing = end;
        }
        pen = end;
    }
    free(glyphs);
    if (isnan(positions[0].leading)) positions[0].leading = positions[0].trailing = 0;
    for (size_t i = 0; i < count;) {
        size_t end = i + 1;
        while (end < count && isnan(positions[end].leading)) ++end;
        float start = positions[i].leading;
        float advance = (positions[i].trailing - start) / (float)(end - i);
        for (size_t j = i; j < end; ++j) {
            positions[j].leading = start + (j - i) * advance;
            positions[j].trailing = start + (j - i + 1) * advance;
        }
        i = end;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_font_measure(const sulfur_graphics_font *font, const char *utf8, float size, float *width)
{
    if (!font || !utf8 || !width || !isfinite(size) || size <= 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct text_glyph *glyphs;
    size_t count;
    sulfur_status status = shape_text((sulfur_graphics_font *)font, utf8, size, &glyphs, &count, width);
    free(glyphs);
    return status;
}

sulfur_status sulfur_graphics_font_has_glyph(const sulfur_graphics_font *font, uint32_t codepoint, bool *supported)
{
    return sulfur_font_has_glyph(font != NULL ? font->native : NULL, codepoint, supported);
}

sulfur_status sulfur_graphics_font_text_contours(sulfur_graphics_font *font, const char *utf8, float x, float baseline,
    float size, sulfur_contour_f64 **contours, size_t *count, float *advance)
{
    return sulfur_font_text_contours(font != NULL ? font->native : NULL, utf8, x, baseline, size, contours, count, advance);
}

static sulfur_status graphics_emit_glyph(sulfur_graphics_target *target,
                                          sulfur_graphics_font *font,
                                          uint16_t glyph, float x, float baseline,
                                          float pixels_per_unit,
                                          sulfur_graphics_color color)
{
    const struct sulfur_cached_glyph *outline = NULL;
    sulfur_status status = sulfur_font_cached_outline(font->native, glyph, &outline);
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
    float font_scale = size / (float)font->native->units_per_em;
    return top + height * 0.5f +
           (font->native->ascent + font->native->descent) * font_scale * 0.5f;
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
    if (target->clip_path_head == 0U && cache->revision == context->text_revision && cache->text != NULL && strcmp(cache->text, text) == 0 &&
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
    struct text_glyph *glyphs;
    size_t count;
    float measured;
    sulfur_status shaped = shape_text(font, text, size, &glyphs, &count, &measured);
    if (shaped != SULFUR_STATUS_SUCCESS) return shaped;
    float pixels_per_unit = size / font->native->units_per_em;
    float available = max_width;
    uint16_t ellipsis = sulfur_font_glyph(font->native, 0x2026U);
    float ellipsis_width = ellipsis != 0U ?
        sulfur_font_advance(font->native, ellipsis) * pixels_per_unit : 0.0f;
    bool truncated = measured > available;
    if (truncated) {
        while (count != 0U && measured + ellipsis_width > available) {
            --count;
            measured -= glyphs[count].advance;
        }
    }
    float pen_x = x;
    float pen_y = baseline;
    size_t primitive_start = target->primitive_count;
    size_t edge_start = target->edge_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count; ++i) {
        const float scale = text_glyph_scale(&glyphs[i], size);
        status = graphics_emit_glyph(target, glyphs[i].font, glyphs[i].id, pen_x + glyphs[i].dx,
            pen_y + glyphs[i].dy, scale, color);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        pen_x += glyphs[i].advance;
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
    size_t bytes = strlen(text);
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
            .revision = context->text_revision, .text = cache_text,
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
    struct text_glyph *glyphs;
    size_t count;
    float measured;
    sulfur_status shaped = shape_text(font, utf8, size, &glyphs, &count, &measured);
    if (shaped != SULFUR_STATUS_SUCCESS) return shaped;
    float pixels_per_unit = size / font->native->units_per_em;
    uint16_t ellipsis = sulfur_font_glyph(font->native, 0x2026U);
    float ellipsis_width = ellipsis != 0U ?
        sulfur_font_advance(font->native, ellipsis) * pixels_per_unit : 0.0f;
    bool truncated = max_width > 0.0f && measured > max_width;
    if (truncated) {
        while (count != 0U && measured + ellipsis_width > max_width) {
            --count;
            measured -= glyphs[count].advance;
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
        const float scale = text_glyph_scale(&glyphs[i], size);
        status = graphics_emit_glyph(target, glyphs[i].font, glyphs[i].id, pen_x + glyphs[i].dx,
            baseline + glyphs[i].dy, scale, color);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        pen_x += glyphs[i].advance;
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


static sulfur_status text_shadow_pass(sulfur_graphics_context *context, uint32_t width, uint32_t height,
    const sulfur_graphics_filter_description *filter, sulfur_graphics_texture **texture)
{
    sulfur_graphics_target *pass = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(context, width, height, &pass);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(pass, width, height, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(pass, 0.0f, (float)width, 0.0f, (float)height);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_apply_filter(pass, filter);
            }
            const sulfur_status ended = sulfur_graphics_end(pass);
            status = status == SULFUR_STATUS_SUCCESS ? ended : status;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_take_texture(pass, texture);
    }
    sulfur_graphics_target_destroy(pass);
    return status;
}

struct text_shadow_request {
    sulfur_graphics_context *context;
    sulfur_graphics_font *font;
    const char *utf8;
    float x, baseline, size, max_width;
    sulfur_graphics_text_alignment alignment;
    sulfur_graphics_color color;
    float left, top, box_width, box_height, sigma;
    uint32_t texture_width, texture_height, radius;
};

static sulfur_status create_text_shadow(void *user, void **object, size_t *bytes)
{
    const struct text_shadow_request *request = user;
    sulfur_graphics_context *context = request->context;
    const uint32_t texture_width = request->texture_width, texture_height = request->texture_height;
    sulfur_graphics_target *layer = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(context, texture_width, texture_height, &layer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(layer, texture_width, texture_height, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(layer, (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_set_orthographic(layer, request->left, request->left + request->box_width,
                    request->top, request->top + request->box_height);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = request->font == NULL ? sulfur_graphics_draw_text(layer, request->utf8, request->x,
                    request->baseline, request->size, request->max_width, request->color) :
                    sulfur_graphics_draw_font_text(layer, request->font, request->utf8, request->x, request->baseline,
                    request->size, request->max_width, request->alignment, request->color);
            }
            const sulfur_status ended = sulfur_graphics_end(layer);
            status = status == SULFUR_STATUS_SUCCESS ? ended : status;
        }
    }
    sulfur_graphics_texture *sharp = NULL, *horizontal = NULL, *blurred = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_take_texture(layer, &sharp);
    }
    sulfur_graphics_target_destroy(layer);
    const uint32_t radius = request->radius;
    float weights[513] = {1.0f};
    if (status == SULFUR_STATUS_SUCCESS && radius != 0U) {
        status = sulfur_gaussian_kernel_f32(radius, request->sigma, weights);
    }
    sulfur_graphics_filter_description filter = {
        .op = SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_H, .in1 = sharp, .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
        .subregion = {0.0f, 0.0f, (float)texture_width, (float)texture_height},
        .scalar_params = {(float)radius, 0.0f, 0.0f, 0.0f}, .params = weights, .param_count = 2U * (size_t)radius + 1U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = text_shadow_pass(context, texture_width, texture_height, &filter, &horizontal);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        filter.op = SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_V;
        filter.in1 = horizontal;
        status = text_shadow_pass(context, texture_width, texture_height, &filter, &blurred);
    }
    sulfur_graphics_texture_release(sharp);
    sulfur_graphics_texture_release(horizontal);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_texture_release(blurred);
        return status;
    }
    ++context->cached_texture_count;
    *object = blurred;
    *bytes = blurred->allocated_size <= SIZE_MAX ? (size_t)blurred->allocated_size : SIZE_MAX;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status destroy_text_shadow(void *object)
{
    sulfur_graphics_texture *texture = object;
    if (texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_graphics_context *context = texture->context;
    const sulfur_status status = sulfur_graphics_texture_destroy(texture);
    if (status == SULFUR_STATUS_DEVICE_LOST) {
        sulfur_graphics_texture_release_idle(texture);
    } else if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    --context->cached_texture_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status text_shadow_key(const struct text_shadow_request *request, float pixel_scale,
    char *key)
{
    const uint64_t properties[] = {request->context->text_revision, request->font != NULL ? request->font->revision : UINT64_MAX,
        (uint64_t)request->alignment, request->texture_width, request->texture_height, request->radius};
    const float values[] = {request->size, request->max_width, request->sigma, pixel_scale, request->color.red,
        request->color.green, request->color.blue, request->color.alpha};
    sulfur_sha256_stream hash;
    (void)sulfur_sha256_init(&hash);
    (void)sulfur_sha256_update(&hash, properties, sizeof(properties));
    (void)sulfur_sha256_update(&hash, values, sizeof(values));
    (void)sulfur_sha256_update(&hash, request->utf8, strlen(request->utf8));
    sulfur_sha256_digest digest;
    const sulfur_status status = sulfur_sha256_finish(&hash, &digest);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    memcpy(key, "text-shadow:", sizeof("text-shadow:") - 1U);
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        key[sizeof("text-shadow:") - 1U + 2U * i] = hex[digest.bytes[i] >> 4U];
        key[sizeof("text-shadow:") + 2U * i] = hex[digest.bytes[i] & 15U];
    }
    key[sizeof("text-shadow:") - 1U + 2U * sizeof(digest.bytes)] = '\0';
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_text_shadow(sulfur_graphics_target *target, sulfur_graphics_font *font,
    const char *utf8, float x, float baseline, float size, float max_width,
    sulfur_graphics_text_alignment alignment, const sulfur_graphics_text_shadow *shadow)
{
    if (target == NULL || !target->frame_active || utf8 == NULL || shadow == NULL ||
        !isfinite(shadow->offset_x) || !isfinite(shadow->offset_y) || !isfinite(shadow->blur) || shadow->blur < 0.0f ||
        !isfinite(size) || size <= 0.0f || !isfinite(max_width) || max_width < 0.0f ||
        !(shadow->color.alpha >= 0.0f && shadow->color.alpha <= 1.0f) ||
        (font == NULL && alignment != SULFUR_GRAPHICS_TEXT_LEFT)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (shadow->color.alpha == 0.0f || utf8[0] == '\0') {
        return SULFUR_STATUS_SUCCESS;
    }
    const float shadow_x = x + shadow->offset_x, shadow_baseline = baseline + shadow->offset_y;
    if (shadow->blur == 0.0f) {
        return font == NULL ? sulfur_graphics_draw_text(target, utf8, shadow_x, shadow_baseline, size, max_width,
            shadow->color) : sulfur_graphics_draw_font_text(target, font, utf8, shadow_x, shadow_baseline, size,
            max_width, alignment, shadow->color);
    }
    sulfur_graphics_context *context = target->context;
    sulfur_graphics_font *layout_font = font;
    sulfur_status status = layout_font != NULL ? SULFUR_STATUS_SUCCESS :
        sulfur_graphics_get_default_font(context, &layout_font);
    sulfur_graphics_font_metrics metrics;
    float width = 0.0f;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_get_metrics(layout_font, size, &metrics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_measure(layout_font, utf8, size, &width);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float fraction = alignment == SULFUR_GRAPHICS_TEXT_LEFT ? 0.0f :
        alignment == SULFUR_GRAPHICS_TEXT_CENTER ? 0.5f : 1.0f;
    const float extent = max_width > 0.0f ? fminf(width, max_width) : width;
    const float margin = shadow->blur * 1.5f + 1.0f;
    const float left = (max_width > 0.0f ? shadow_x : shadow_x - width * fraction) - margin;
    const float top = shadow_baseline - fabsf(metrics.ascent) - margin;
    const float box_width = (max_width > 0.0f ? max_width : extent) + 2.0f * margin;
    const float box_height = fabsf(metrics.ascent) + fabsf(metrics.descent) + 2.0f * margin;
    const float pixel_scale = hypotf(target->mapping.m[0], target->mapping.m[4]) *
        (target->scale > 0.0f ? target->scale : 1.0f);
    const float sigma = shadow->blur * 0.5f * pixel_scale;
    const uint32_t radius = (uint32_t)ceilf(sigma * 3.0f);
    const float pixel_width = ceilf(box_width * pixel_scale), pixel_height = ceilf(box_height * pixel_scale);
    if (!isfinite(pixel_width) || !isfinite(pixel_height) || pixel_width < 1.0f || pixel_height < 1.0f ||
        pixel_width > 16384.0f || pixel_height > 16384.0f || radius > 256U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct text_shadow_request request = {
        .context = context, .font = font, .utf8 = utf8, .x = shadow_x, .baseline = shadow_baseline, .size = size,
        .max_width = max_width, .alignment = alignment, .color = shadow->color, .left = left, .top = top,
        .box_width = box_width, .box_height = box_height, .sigma = sigma,
        .texture_width = (uint32_t)pixel_width, .texture_height = (uint32_t)pixel_height, .radius = radius,
    };
    char key[sizeof("text-shadow:") + 2U * sizeof(sulfur_sha256_digest)];
    status = text_shadow_key(&request, pixel_scale, key);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct graphics_resource_request resource_request = {&request, create_text_shadow, destroy_text_shadow};
    sulfur_cache_entry *entry = NULL;
    status = graphics_resource_acquire(context, key, &resource_request, &entry);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_draw_masked(target, left, top, box_width, box_height, graphics_resource_object(entry),
        SULFUR_GRAPHICS_FILTER_LINEAR, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
    sulfur_cache_release(entry);
    return status;
}
