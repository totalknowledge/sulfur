#ifndef SULFUR_FORMAT_SVG_INTERNAL_H
#define SULFUR_FORMAT_SVG_INTERNAL_H

#include <sulfur/format/svg.h>

#include <sulfur/math/geometry.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/transform.h>

struct sulfur_visual {
    sulfur_svg *svg;
    sulfur_image *image;
};

typedef enum sulfur_svg_paint_kind {
    SULFUR_SVG_PAINT_NONE = 0,
    SULFUR_SVG_PAINT_COLOR,
    SULFUR_SVG_PAINT_URL,
} sulfur_svg_paint_kind;

typedef struct sulfur_svg_paint {
    sulfur_svg_paint_kind kind;
    float rgba[4];
    bool has_fallback;
    sulfur_svg_paint_kind fallback_kind;
    char ref_id[128];
} sulfur_svg_paint;

typedef struct sulfur_svg_preserve_aspect {
    bool defer;
    bool none;
    bool slice;
    int align_x;
    int align_y;
} sulfur_svg_preserve_aspect;

typedef struct sulfur_svg_computed_style {
    float color_rgba[4];
    sulfur_svg_paint fill;
    float fill_opacity;
    int fill_rule;
    int clip_rule;
    sulfur_svg_paint stroke;
    float stroke_opacity;
    sulfur_svg_length stroke_width;
    sulfur_line_cap stroke_linecap;
    sulfur_line_join stroke_linejoin;
    double stroke_miterlimit;
    sulfur_svg_length *dash_array;
    size_t dash_count;
    sulfur_svg_length dash_offset;
    bool non_scaling_stroke;
    float opacity;
    bool display_none;
    bool visibility_hidden;
    bool overflow_hidden;
    int mask_type;
    int color_interpolation;
    int color_interpolation_filters;
    float stop_color_rgba[4];
    float stop_opacity;
    float flood_color_rgba[4];
    float flood_opacity;
    float lighting_color_rgba[4];
    double font_size;
    int text_anchor;
    char font_family[64];
    char clip_path_id[128];
    char mask_id[128];
    char filter_id[128];
    char marker_start_id[128];
    char marker_mid_id[128];
    char marker_end_id[128];
    bool has_css_transform;
    sulfur_mat3d css_transform;
} sulfur_svg_computed_style;

typedef enum sulfur_svg_path_cmd_type {
    SULFUR_SVG_CMD_MOVE = 0,
    SULFUR_SVG_CMD_LINE,
    SULFUR_SVG_CMD_QUAD,
    SULFUR_SVG_CMD_CUBIC,
    SULFUR_SVG_CMD_CLOSE,
} sulfur_svg_path_cmd_type;

typedef struct sulfur_svg_path_cmd {
    sulfur_svg_path_cmd_type type;
    double p[6];
} sulfur_svg_path_cmd;

typedef struct sulfur_svg_path {
    sulfur_svg_path_cmd *cmds;
    size_t count;
    size_t capacity;
} sulfur_svg_path;

typedef enum sulfur_svg_gradient_spread {
    SULFUR_SVG_SPREAD_PAD,
    SULFUR_SVG_SPREAD_REPEAT,
    SULFUR_SVG_SPREAD_REFLECT,
} sulfur_svg_gradient_spread;

typedef struct sulfur_svg_gradient_stop {
    float offset;
    float rgba[4];
} sulfur_svg_gradient_stop;

typedef struct sulfur_svg_gradient {
    sulfur_mat3d gradient_to_geometry;
    sulfur_svg_gradient_spread spread;
    bool radial;
    bool linear_interpolation;
    float p0[2];
    float p1[2];
    float r0;
    float r1;
    size_t stop_count;
    sulfur_svg_gradient_stop stops[256];
} sulfur_svg_gradient;

bool sulfur_svg_node_is_svg_ns(const sulfur_svg_node *node);
const sulfur_svg_node *sulfur_svg_node_parent(const sulfur_svg_node *node);
size_t sulfur_svg_node_text_offset_before(const sulfur_svg_node *node);
size_t sulfur_svg_node_text_length(const sulfur_svg_node *node);
const char *sulfur_svg_node_href(const sulfur_svg_node *node);
const sulfur_svg_configuration *sulfur_svg_get_config(const sulfur_svg *svg);
size_t sulfur_svg_retained_xml_bytes(const sulfur_svg *svg);
const char *svg_source_location(const sulfur_svg *svg);
sulfur_status svg_load_memory_from(const void *data, size_t size, const char *source,
    const sulfur_svg_configuration *config, sulfur_svg **svg);
const char *svg_grad_attr(const sulfur_svg_node *const *chain, size_t chain_len,
                          const char *name);
double svg_grad_coord(const sulfur_svg_node *const *chain, size_t chain_len,
                      const char *name, bool obj_bbox, double dpi,
                      double font_size, double ref_ext, double fallback);
sulfur_status svg_build_gradient_desc(
    const sulfur_svg *svg, const sulfur_svg_node *grad_node,
    const sulfur_svg_node *painted_node, const sulfur_svg_computed_style *painted_style,
    double vw, double vh, sulfur_svg_gradient *gradient);

bool sulfur_svg_parse_number(const char *text, double *value, const char **end);
bool sulfur_svg_parse_length(const char *text, bool allow_negative,
                             sulfur_svg_length *out);
double sulfur_svg_resolve_length(sulfur_svg_length len, double dpi,
                                 double font_size, double ref_extent);
double sulfur_svg_attr_length(const sulfur_svg_node *node, const char *name,
                              double dpi, double font_size, double ref_extent,
                              double fallback);
bool sulfur_svg_attr_has(const sulfur_svg_node *node, const char *name);
bool sulfur_svg_parse_color(const char *text, const float current_rgba[4],
                            float rgba_out[4]);
bool sulfur_svg_parse_url_id(const char *text, char id_out[128],
                             const char **rest_out);
sulfur_status sulfur_svg_parse_transform(const char *text, sulfur_mat3d *out);
bool sulfur_svg_parse_viewbox(const char *text, sulfur_svg_rect *out);
sulfur_svg_preserve_aspect sulfur_svg_parse_aspect(const char *text);
sulfur_mat3d sulfur_svg_viewbox_transform(sulfur_svg_rect viewport,
                                          sulfur_svg_rect viewbox,
                                          sulfur_svg_preserve_aspect aspect);
double sulfur_svg_viewport_diag(double vw, double vh);

void sulfur_svg_style_init_root(sulfur_svg_computed_style *style);
void sulfur_svg_style_free(sulfur_svg_computed_style *style);
sulfur_status sulfur_svg_style_clone(const sulfur_svg_computed_style *src,
                                     sulfur_svg_computed_style *dst);
sulfur_status sulfur_svg_resolve_node_style(
    const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_svg_computed_style *out);
sulfur_status sulfur_svg_node_local_transform(
    const sulfur_svg_node *node, const sulfur_svg_computed_style *style,
    sulfur_mat3d *out);

void sulfur_svg_path_free(sulfur_svg_path *path);
sulfur_status sulfur_svg_parse_path_data(const char *data,
                                         sulfur_svg_path *path_out);
sulfur_status sulfur_svg_build_shape_path(const sulfur_svg *svg,
                                          const sulfur_svg_node *node,
                                          double font_size,
                                          double vw, double vh,
                                          sulfur_svg_path *path_out,
                                          bool *drawable_out);
sulfur_status sulfur_svg_path_flatten(const sulfur_svg_path *path,
                                      sulfur_mat3d screen_transform,
                                      double tolerance,
                                      sulfur_contour_f64 **contours_out,
                                      size_t *count_out);
bool sulfur_svg_path_bounds(const sulfur_svg_path *path,
                            sulfur_mat3d transform,
                            sulfur_svg_rect *bounds_out);
sulfur_status sulfur_svg_subtree_local_bbox(const sulfur_svg *svg,
                                            const sulfur_svg_node *node,
                                            const sulfur_svg_computed_style *inherited_style,
                                            double vw, double vh,
                                            sulfur_svg_rect *bbox_out,
                                            bool *has_bbox_out);

#endif
