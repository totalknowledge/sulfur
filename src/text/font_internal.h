#ifndef SULFUR_FONT_INTERNAL_H
#define SULFUR_FONT_INTERNAL_H

#include <sulfur/text.h>

struct glyph_edge {
    float x1;
    float y1;
    float x2;
    float y2;
};

struct sulfur_cached_glyph {
    struct glyph_edge *edges;
    size_t count;
    sulfur_vec2f *triangles;
    size_t triangle_vertices;
    bool triangulated;
};

struct sulfur_font {
    unsigned char *data;
    size_t size;
    size_t spatial_triangle_vertices;
    uint32_t cmap;
    uint32_t glyf;
    uint32_t loca;
    uint32_t hmtx;
    uint32_t glyf_length;
    uint32_t loca_length;
    uint16_t units_per_em;
    uint16_t glyph_count;
    uint16_t metric_count;
    int16_t ascent;
    int16_t descent;
    int16_t line_gap;
    bool short_loca;
    struct sulfur_cached_glyph **glyph_cache;
};

uint16_t sulfur_font_glyph(const sulfur_font *font, uint32_t codepoint);
uint16_t sulfur_font_advance(const sulfur_font *font, uint16_t glyph);
uint32_t sulfur_font_next_codepoint(const char **cursor);
sulfur_status sulfur_font_cached_outline(sulfur_font *font, uint16_t glyph,
    const struct sulfur_cached_glyph **cached);
sulfur_status sulfur_font_load(const char *location, sulfur_font **out);
sulfur_status sulfur_font_load_default(sulfur_font **font);

#endif
