#ifndef SULFUR_FORMAT_SVG_H
#define SULFUR_FORMAT_SVG_H

#include <sulfur/format/image.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_svg sulfur_svg;
typedef struct sulfur_svg_node sulfur_svg_node;

typedef enum sulfur_svg_unit {
    SULFUR_SVG_UNIT_PERCENT,
    SULFUR_SVG_UNIT_PX,
    SULFUR_SVG_UNIT_EM,
    SULFUR_SVG_UNIT_EX,
    SULFUR_SVG_UNIT_IN,
    SULFUR_SVG_UNIT_CM,
    SULFUR_SVG_UNIT_MM,
    SULFUR_SVG_UNIT_PT,
    SULFUR_SVG_UNIT_PC,
    SULFUR_SVG_UNIT_CH,
    SULFUR_SVG_UNIT_UNKNOWN,
} sulfur_svg_unit;

typedef struct sulfur_svg_length {
    double value;
    sulfur_svg_unit unit;
} sulfur_svg_length;

typedef struct sulfur_svg_rect {
    double x;
    double y;
    double width;
    double height;
} sulfur_svg_rect;

typedef struct sulfur_svg_info {
    bool has_width;
    sulfur_svg_length width;
    bool has_height;
    sulfur_svg_length height;
    bool has_viewbox;
    sulfur_svg_rect viewbox;
    bool has_intrinsic_pixels;
    double intrinsic_pixel_width;
    double intrinsic_pixel_height;
    bool has_aspect_ratio;
    double aspect_ratio;
    bool requires_viewport;
} sulfur_svg_info;

typedef struct sulfur_svg_config {
    size_t max_source_bytes;
    size_t max_retained_bytes;
    size_t max_elements;
    size_t max_identifiers;
    size_t max_xml_depth;
    size_t max_attributes_per_element;
    uint32_t max_output_dimension;
    uint64_t max_output_pixels;
    size_t max_output_bytes;
    double dpi;
} sulfur_svg_config;

typedef enum sulfur_svg_element_mode {
    SULFUR_SVG_ELEMENT_ISOLATED,
    SULFUR_SVG_ELEMENT_LAYER,
} sulfur_svg_element_mode;

typedef struct sulfur_svg_raster_options {
    uint32_t width;
    uint32_t height;
    const char *element_id;
    sulfur_svg_element_mode element_mode;
    bool background_enabled;
    uint8_t background_rgba[4];
    /* Stretch the root viewport across the requested dimensions. */
    bool stretch;
} sulfur_svg_raster_options;

void sulfur_svg_config_default(sulfur_svg_config *config);
sulfur_status sulfur_svg_load_memory(const void *data, size_t byte_count,
                                      sulfur_svg **svg);
sulfur_status sulfur_svg_load_memory_config(const void *data, size_t byte_count,
                                             const sulfur_svg_config *config,
                                             sulfur_svg **svg);
sulfur_status sulfur_svg_load_string(const char *markup, sulfur_svg **svg);
sulfur_status sulfur_svg_load(const char *location, const sulfur_svg_config *config, sulfur_svg **svg);
sulfur_status sulfur_svg_load_file(const char *path, sulfur_svg **svg);
sulfur_status sulfur_svg_load_file_config(const char *path,
                                           const sulfur_svg_config *config,
                                           sulfur_svg **svg);
void sulfur_svg_destroy(sulfur_svg *svg);
sulfur_status sulfur_svg_get_info(const sulfur_svg *svg, sulfur_svg_info *info);
sulfur_status sulfur_svg_has_element(const sulfur_svg *svg, const char *id,
                                      bool *exists);
/* Geometric path and stroke extents before clipping, masking, and filter effects. */
sulfur_status sulfur_svg_get_bounds(const sulfur_svg *svg, const char *id,
    sulfur_svg_element_mode mode, uint32_t viewport_width,
    uint32_t viewport_height, sulfur_svg_rect *bounds);
sulfur_status sulfur_svg_set_stylesheet(sulfur_svg *svg, const void *css,
                                         size_t byte_count);
sulfur_status sulfur_svg_validate_output(const sulfur_svg *svg,
                                          uint32_t width, uint32_t height);
/* A geometric point test. Use Graphics for rendered coverage and pixel alpha. */
sulfur_status sulfur_svg_hit_test(const sulfur_svg *svg,
    const char *element_id, double viewport_width, double viewport_height,
    double x, double y, uint8_t alpha_threshold, bool *inside);
const sulfur_svg_node *sulfur_svg_root(const sulfur_svg *svg);
const sulfur_svg_node *sulfur_svg_node_children(const sulfur_svg_node *node);
const sulfur_svg_node *sulfur_svg_node_next(const sulfur_svg_node *node);
const sulfur_svg_node *sulfur_svg_find_element(const sulfur_svg *svg,
                                               const char *id);
const char *sulfur_svg_node_name(const sulfur_svg_node *node);
const char *sulfur_svg_node_attribute(const sulfur_svg_node *node,
                                      const char *name);
const char *sulfur_svg_node_text(const sulfur_svg_node *node);
const char *sulfur_svg_stylesheet(const sulfur_svg *svg);
uint64_t sulfur_svg_revision(const sulfur_svg *svg);
const char *sulfur_svg_last_diagnostic(const sulfur_svg *svg);

#ifdef __cplusplus
}
#endif

#endif
