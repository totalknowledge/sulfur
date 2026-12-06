#ifndef SULFUR_TEXT_H
#define SULFUR_TEXT_H

#include <sulfur/mesh.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_font sulfur_font;
typedef struct sulfur_font_cache sulfur_font_cache;

typedef enum sulfur_font_style {
    SULFUR_FONT_PLAIN, SULFUR_FONT_BOLD, SULFUR_FONT_ITALIC, SULFUR_FONT_BOLD_ITALIC,
} sulfur_font_style;

typedef struct sulfur_font_metrics {
    float ascent, descent, line_gap, line_height;
} sulfur_font_metrics;

typedef enum sulfur_text_alignment {
    SULFUR_TEXT_BEGIN, SULFUR_TEXT_FIRST, SULFUR_TEXT_MIDDLE, SULFUR_TEXT_END,
} sulfur_text_alignment;

typedef struct sulfur_spatial_text_options {
    float size, spacing, max_extent;
    sulfur_text_alignment major, minor;
    bool horizontal, left_to_right, top_to_bottom, solid;
} sulfur_spatial_text_options;

typedef struct sulfur_text_bounds {
    sulfur_vec2f min, max;
} sulfur_text_bounds;

typedef struct sulfur_spatial_text {
    sulfur_mesh *mesh;
    sulfur_text_bounds bounds;
    sulfur_vec2f origin;
    sulfur_text_bounds *lines;
    size_t line_count, missing_glyphs;
} sulfur_spatial_text;

sulfur_status sulfur_font_load(const char *location, sulfur_font **font);
sulfur_status sulfur_font_create(const void *data, size_t size, sulfur_font **font);
void sulfur_font_destroy(sulfur_font *font);
sulfur_status sulfur_font_get_metrics(const sulfur_font *font, float size, sulfur_font_metrics *metrics);
sulfur_status sulfur_font_measure(const sulfur_font *font, const char *utf8, float size, float *width);
sulfur_status sulfur_font_has_glyph(const sulfur_font *font, uint32_t codepoint, bool *supported);
sulfur_status sulfur_font_text_contours(sulfur_font *font, const char *utf8, float x, float baseline,
    float size, sulfur_contour_f64 **contours, size_t *count, float *advance);
sulfur_status sulfur_font_cache_create(sulfur_font_cache **cache);
void sulfur_font_cache_destroy(sulfur_font_cache *cache);
sulfur_status sulfur_font_cache_resolve(sulfur_font_cache *cache, const char *const *families,
    size_t family_count, sulfur_font_style style, sulfur_font **font);
sulfur_spatial_text_options sulfur_spatial_text_options_default(void);
sulfur_status sulfur_spatial_text_build(sulfur_font *font, const char *const *lines, size_t line_count,
    const double *lengths, size_t length_count, const sulfur_spatial_text_options *options,
    const sulfur_mesh_limits *limits, sulfur_spatial_text *text);
void sulfur_spatial_text_destroy(sulfur_spatial_text *text);

#ifdef __cplusplus
}
#endif
#endif
