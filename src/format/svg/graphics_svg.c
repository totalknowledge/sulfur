#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include <sulfur/math/arithmetic.h>
#include <sulfur/graphics_svg.h>
#include <sulfur/math/convolution.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/transform.h>
#include "format/asset_io_internal.h"
#include "format/image/image_internal.h"
#include "svg_internal.h"
#include "graphics/graphics_internal.h"

#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct svg_pattern_cache_entry {
    const sulfur_svg_node *node;
    uint32_t width;
    uint32_t height;
    sulfur_graphics_texture *texture;
    sulfur_mat3d content_transform;
    double viewport_width;
    double viewport_height;
} svg_pattern_cache_entry;

typedef struct svg_gpu_ctx {
    const sulfur_svg *svg;
    sulfur_graphics_context *graphics;
    sulfur_graphics_font *explicit_font;
    const sulfur_svg_node *ref_stack[64];
    size_t ref_depth;
    size_t ref_expansions;
    unsigned nested_svg_image_depth;
    struct sulfur_memory_budget *gpu_budget;
    sulfur_graphics_target *owner_target;
    size_t remaining_image_bytes;
    size_t retained_image_bytes;
    size_t max_retained_image_bytes;
    size_t remaining_node_visits;
    svg_pattern_cache_entry pattern_cache[32];
    size_t pattern_cache_count;
} svg_gpu_ctx;

static sulfur_status svg_gpu_ref_enter(svg_gpu_ctx *ctx, const sulfur_svg_node *node)
{
    for (size_t i = 0U; i < ctx->ref_depth; ++i) {
        if (ctx->ref_stack[i] == node) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (ctx->ref_depth >= 64U || ctx->ref_expansions >= 4096U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ctx->ref_stack[ctx->ref_depth++] = node;
    ctx->ref_expansions++;
    return SULFUR_STATUS_SUCCESS;
}

static void svg_gpu_ref_leave(svg_gpu_ctx *ctx)
{
    if (ctx->ref_depth > 0U) {
        ctx->ref_depth--;
    }
}

static bool svg_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static sulfur_status svg_get_font(svg_gpu_ctx *ctx, sulfur_graphics_font **font_out)
{
    if (ctx->explicit_font != NULL) {
        *font_out = ctx->explicit_font;
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_graphics_get_default_font(ctx->graphics, font_out);
}

static double svg_ctm_max_scale(sulfur_mat3d m)
{
    double sx = hypot(m.m[0], m.m[3]);
    double sy = hypot(m.m[1], m.m[4]);
    double s = fmax(sx, sy);
    return (isfinite(s) && s > 1e-6) ? s : 1.0;
}

static sulfur_status svg_contours_f64_to_f32(
    const sulfur_contour_f64 *src, size_t src_count,
    sulfur_graphics_path_contour **dst_out, float ***bufs_out, size_t *dst_count_out)
{
    *dst_out = NULL;
    *bufs_out = NULL;
    *dst_count_out = 0U;
    if (src_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_path_contour *dst = calloc(src_count, sizeof(*dst));
    float **bufs = calloc(src_count, sizeof(*bufs));
    if (dst == NULL || bufs == NULL) {
        free(dst);
        free(bufs);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t valid = 0U;
    for (size_t i = 0U; i < src_count; ++i) {
        if (src[i].count < 3U) {
            continue;
        }
        float *pts = malloc(src[i].count * 2U * sizeof(*pts));
        if (pts == NULL) {
            for (size_t k = 0U; k < valid; ++k) {
                free(bufs[k]);
            }
            free(bufs);
            free(dst);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (size_t p = 0U; p < src[i].count; ++p) {
            pts[p * 2U] = (float)src[i].points[p].x;
            pts[p * 2U + 1U] = (float)src[i].points[p].y;
        }
        bufs[valid] = pts;
        dst[valid] = (sulfur_graphics_path_contour){
            .points = pts,
            .point_count = (uint32_t)src[i].count,
        };
        ++valid;
    }
    *dst_out = dst;
    *bufs_out = bufs;
    *dst_count_out = valid;
    return SULFUR_STATUS_SUCCESS;
}

static void svg_free_f32_contours(sulfur_graphics_path_contour *dst,
                                  float **bufs, size_t count)
{
    if (bufs != NULL) {
        for (size_t i = 0U; i < count; ++i) {
            free(bufs[i]);
        }
        free(bufs);
    }
    free(dst);
}

static sulfur_status svg_create_temp_offscreen(
    svg_gpu_ctx *ctx, uint32_t w, uint32_t h, sulfur_graphics_target **out)
{
    sulfur_status st = sulfur_svg_validate_output(ctx->svg, w, h);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    return sulfur_graphics_offscreen_target_create_budgeted(
        ctx->graphics, w, h, ctx->gpu_budget, out);
}

static sulfur_status svg_draw_document(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_raster_options *options,
    float x, float y, float width, float height);

static sulfur_status svg_draw_node(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_mat3d ctm, double vw, double vh, bool is_direct_target);

static sulfur_status svg_render_pattern_tile(
    svg_gpu_ctx *ctx, const sulfur_svg_node *pat_node,
    const sulfur_svg_node *painted_node,
    const sulfur_svg_computed_style *painted_style,
    sulfur_mat3d painted_ctm, double vw, double vh,
    sulfur_graphics_texture **tile_tex_out,
    sulfur_mat3d *tile_to_geom_out,
    float *tile_w_out, float *tile_h_out, bool *valid_out)
{
    *valid_out = false;
    const sulfur_svg_node *chain[16];
    size_t chain_len = 0U;
    const sulfur_svg_node *cur = pat_node;
    while (cur != NULL && chain_len < 16U) {
        for (size_t i = 0U; i < chain_len; ++i) {
            if (chain[i] == cur) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        chain[chain_len++] = cur;
        const char *href = sulfur_svg_node_href(cur);
        cur = (href != NULL && href[0] == '#')
                  ? sulfur_svg_find_element(ctx->svg, href + 1)
                  : NULL;
    }

    const sulfur_svg_node *content_src = NULL;
    for (size_t i = 0U; i < chain_len; ++i) {
        if (sulfur_svg_node_children(chain[i]) != NULL) {
            content_src = chain[i];
            break;
        }
    }
    if (content_src == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_status rst = svg_gpu_ref_enter(ctx, pat_node);
    if (rst != SULFUR_STATUS_SUCCESS) {
        return rst;
    }

    sulfur_svg_rect bbox = {0.0, 0.0, vw, vh};
    bool has_bbox = true;
    const char *punits = svg_grad_attr(chain, chain_len, "patternUnits");
    const char *cunits = svg_grad_attr(chain, chain_len, "patternContentUnits");
    bool pat_obb = (punits == NULL || strcmp(punits, "userSpaceOnUse") != 0);
    bool cnt_obb = (cunits != NULL && strcmp(cunits, "objectBoundingBox") == 0);
    if (pat_obb || cnt_obb) {
        sulfur_status bst = sulfur_svg_subtree_local_bbox(
            ctx->svg, painted_node, painted_style, vw, vh, &bbox, &has_bbox);
        if (bst != SULFUR_STATUS_SUCCESS || !has_bbox ||
            bbox.width <= 0.0 || bbox.height <= 0.0) {
            svg_gpu_ref_leave(ctx);
            return bst;
        }
    }

    double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
    double px = svg_grad_coord(chain, chain_len, "x", pat_obb, dpi, 16.0, vw, 0.0);
    double py = svg_grad_coord(chain, chain_len, "y", pat_obb, dpi, 16.0, vh, 0.0);
    double pw = svg_grad_coord(chain, chain_len, "width", pat_obb, dpi, 16.0, vw, 0.0);
    double ph = svg_grad_coord(chain, chain_len, "height", pat_obb, dpi, 16.0, vh, 0.0);
    if (pat_obb) {
        pw *= bbox.width;
        ph *= bbox.height;
    }
    if (pw <= 0.0 || ph <= 0.0) {
        svg_gpu_ref_leave(ctx);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_mat3d ptrans = sulfur_mat3d_identity();
    const char *pt_s = svg_grad_attr(chain, chain_len, "patternTransform");
    if (pt_s != NULL) {
        sulfur_status tst = sulfur_svg_parse_transform(pt_s, &ptrans);
        if (tst != SULFUR_STATUS_SUCCESS) {
            svg_gpu_ref_leave(ctx);
            return tst;
        }
    }

    sulfur_mat3d tile_to_geom = sulfur_mat3d_multiply(
        ptrans, sulfur_transform_2d_translation_f64(px, py));
    if (pat_obb) {
        sulfur_mat3d units_to_geometry = sulfur_transform_2d_matrix_f64(
            bbox.width, 0.0, 0.0, bbox.height, bbox.x, bbox.y);
        tile_to_geom = sulfur_mat3d_multiply(units_to_geometry, sulfur_mat3d_multiply(tile_to_geom,
            sulfur_transform_2d_scale_f64(1.0 / bbox.width, 1.0 / bbox.height)));
    }
    sulfur_mat3d tile_to_screen = sulfur_mat3d_multiply(painted_ctm, tile_to_geom);
    double scale = svg_ctm_max_scale(tile_to_screen);
    uint32_t tex_w = (uint32_t)sulfur_math_clamp_f64(ceil(pw * scale), 1.0, 1024.0);
    uint32_t tex_h = (uint32_t)sulfur_math_clamp_f64(ceil(ph * scale), 1.0, 1024.0);

    sulfur_mat3d content_ctm = sulfur_transform_2d_scale_f64(
        (double)tex_w / pw, (double)tex_h / ph);
    double cvw = vw, cvh = vh;
    const char *vb_s = svg_grad_attr(chain, chain_len, "viewBox");
    sulfur_svg_rect vb;
    if (vb_s != NULL && sulfur_svg_parse_viewbox(vb_s, &vb)) {
        sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
            svg_grad_attr(chain, chain_len, "preserveAspectRatio"));
        content_ctm = sulfur_svg_viewbox_transform(
            (sulfur_svg_rect){0.0, 0.0, (double)tex_w, (double)tex_h}, vb, asp);
        cvw = vb.width;
        cvh = vb.height;
    } else if (cnt_obb) {
        content_ctm = sulfur_mat3d_multiply(
            content_ctm,
            sulfur_transform_2d_scale_f64(bbox.width, bbox.height));
        cvw = 1.0;
        cvh = 1.0;
    }

    for (size_t i = 0U; i < ctx->pattern_cache_count; ++i) {
        if (ctx->pattern_cache[i].node == pat_node &&
            ctx->pattern_cache[i].width == tex_w &&
            ctx->pattern_cache[i].height == tex_h &&
            ctx->pattern_cache[i].viewport_width == cvw &&
            ctx->pattern_cache[i].viewport_height == cvh &&
            memcmp(ctx->pattern_cache[i].content_transform.m, content_ctm.m,
                   sizeof(content_ctm.m)) == 0) {
            *tile_tex_out = ctx->pattern_cache[i].texture;
            *tile_to_geom_out = tile_to_geom;
            *tile_w_out = (float)pw;
            *tile_h_out = (float)ph;
            *valid_out = true;
            svg_gpu_ref_leave(ctx);
            return SULFUR_STATUS_SUCCESS;
        }
    }

    sulfur_graphics_target *tile_target = NULL;
    sulfur_status st = svg_create_temp_offscreen(ctx, tex_w, tex_h, &tile_target);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }
    st = sulfur_graphics_begin(tile_target, tex_w, tex_h, 1U);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_set_orthographic(tile_target, 0.0f, (float)tex_w,
                                              0.0f, (float)tex_h);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_clear(tile_target,
                                   (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
    }

    sulfur_svg_computed_style pat_style = {0};
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_svg_resolve_node_style(ctx->svg, pat_node, NULL, NULL, &pat_style);
    }
    for (const sulfur_svg_node *ch = sulfur_svg_node_children(content_src);
         ch != NULL && st == SULFUR_STATUS_SUCCESS;
         ch = sulfur_svg_node_next(ch)) {
        st = svg_draw_node(ctx, tile_target, ch, &pat_style, NULL,
                           content_ctm, cvw, cvh, false);
    }
    sulfur_svg_style_free(&pat_style);

    sulfur_status end_st = sulfur_graphics_target_recording(tile_target).active
                               ? sulfur_graphics_end(tile_target)
                               : SULFUR_STATUS_SUCCESS;
    if (st == SULFUR_STATUS_SUCCESS) {
        st = end_st;
    }
    sulfur_graphics_texture *tile_tex = NULL;
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_target_take_texture(tile_target, &tile_tex);
    }
    sulfur_graphics_target_destroy(tile_target);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }

    sulfur_graphics_target_defer_texture_destroy(ctx->owner_target, tile_tex);
    if (ctx->pattern_cache_count < 32U) {
        ctx->pattern_cache[ctx->pattern_cache_count++] = (svg_pattern_cache_entry){
            .node = pat_node,
            .width = tex_w,
            .height = tex_h,
            .texture = tile_tex,
            .content_transform = content_ctm,
            .viewport_width = cvw,
            .viewport_height = cvh,
        };
    }
    *tile_tex_out = tile_tex;
    *tile_to_geom_out = tile_to_geom;
    *tile_w_out = (float)pw;
    *tile_h_out = (float)ph;
    *valid_out = true;
    svg_gpu_ref_leave(ctx);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_push_node_clip_path(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const char *clip_id, const sulfur_svg_node *clipped_node,
    const sulfur_svg_computed_style *clipped_style,
    sulfur_mat3d clipped_ctm, double vw, double vh,
    uint32_t *pushed_count_out)
{
    const sulfur_svg_node *cp = sulfur_svg_find_element(ctx->svg, clip_id);
    if (cp == NULL || !sulfur_svg_node_is_svg_ns(cp) ||
        strcmp(sulfur_svg_node_name(cp), "clipPath") != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (ctx->ref_depth >= 32U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status st = svg_gpu_ref_enter(ctx, cp);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_svg_computed_style cp_style = {0};
    st = sulfur_svg_resolve_node_style(ctx->svg, cp, NULL, NULL, &cp_style);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }

    if (cp_style.clip_path_id[0] != '\0') {
        st = svg_push_node_clip_path(ctx, target, cp_style.clip_path_id,
                                     clipped_node, clipped_style,
                                     clipped_ctm, vw, vh, pushed_count_out);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&cp_style);
            svg_gpu_ref_leave(ctx);
            return st;
        }
    }

    sulfur_mat3d cp_m = clipped_ctm;
    const char *units = sulfur_svg_node_attribute(cp, "clipPathUnits");
    if (units != NULL && strcmp(units, "objectBoundingBox") == 0) {
        sulfur_svg_rect bbox = {0};
        bool has_bbox = false;
        st = sulfur_svg_subtree_local_bbox(
            ctx->svg, clipped_node, clipped_style, vw, vh, &bbox, &has_bbox);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&cp_style);
            svg_gpu_ref_leave(ctx);
            return st;
        }
        if (!has_bbox || bbox.width <= 0.0 || bbox.height <= 0.0) {
            st = sulfur_graphics_push_clip_union(target, NULL, NULL, NULL, 0U);
            if (st == SULFUR_STATUS_SUCCESS) {
                (*pushed_count_out)++;
            }
            sulfur_svg_style_free(&cp_style);
            svg_gpu_ref_leave(ctx);
            return st;
        }
        cp_m = sulfur_mat3d_multiply(
            cp_m, sulfur_transform_2d_matrix_f64(
                      bbox.width, 0.0, 0.0, bbox.height, bbox.x, bbox.y));
    }

    sulfur_mat3d cp_loc = sulfur_mat3d_identity();
    st = sulfur_svg_node_local_transform(cp, &cp_style, &cp_loc);
    cp_m = sulfur_mat3d_multiply(cp_m, cp_loc);

    size_t shape_capacity = 0U;
    for (const sulfur_svg_node *ch = sulfur_svg_node_children(cp); ch != NULL;
         ch = sulfur_svg_node_next(ch)) {
        if (++shape_capacity > 4096U) {
            sulfur_svg_style_free(&cp_style);
            svg_gpu_ref_leave(ctx);
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    const sulfur_graphics_path_contour **shape_ptrs = calloc(shape_capacity + 1U, sizeof(*shape_ptrs));
    sulfur_graphics_path_contour **owned_shapes = calloc(shape_capacity + 1U, sizeof(*owned_shapes));
    uint32_t *shape_clips = calloc(shape_capacity + 1U, sizeof(*shape_clips));
    float ***owned_bufs = calloc(shape_capacity + 1U, sizeof(*owned_bufs));
    size_t *shape_counts = calloc(shape_capacity + 1U, sizeof(*shape_counts));
    sulfur_graphics_fill_rule *shape_rules = calloc(shape_capacity + 1U, sizeof(*shape_rules));
    size_t shape_n = 0U;
    if (shape_ptrs == NULL || owned_shapes == NULL || shape_clips == NULL ||
        owned_bufs == NULL || shape_counts == NULL || shape_rules == NULL) {
        st = SULFUR_STATUS_ALLOCATION_FAILED;
    }

    for (const sulfur_svg_node *ch = sulfur_svg_node_children(cp);
         ch != NULL && st == SULFUR_STATUS_SUCCESS;
         ch = sulfur_svg_node_next(ch)) {
        if (!sulfur_svg_node_is_svg_ns(ch)) {
            continue;
        }
        const sulfur_svg_node *geom = ch;
        sulfur_mat3d base_m = cp_m;
        if (strcmp(sulfur_svg_node_name(ch), "use") == 0) {
            const char *href = sulfur_svg_node_href(ch);
            if (href == NULL || href[0] != '#') {
                continue;
            }
            geom = sulfur_svg_find_element(ctx->svg, href + 1);
            if (geom == NULL) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
            double ux = sulfur_svg_attr_length(ch, "x", dpi, cp_style.font_size, vw, 0.0);
            double uy = sulfur_svg_attr_length(ch, "y", dpi, cp_style.font_size, vh, 0.0);
            base_m = sulfur_mat3d_multiply(base_m, sulfur_transform_2d_translation_f64(ux, uy));
        }
        sulfur_svg_computed_style ch_st = {0};
        st = sulfur_svg_resolve_node_style(ctx->svg, geom, &cp_style, NULL, &ch_st);
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (!ch_st.display_none && !ch_st.visibility_hidden) {
            sulfur_mat3d ch_loc = sulfur_mat3d_identity();
            st = sulfur_svg_node_local_transform(geom, &ch_st, &ch_loc);
            sulfur_mat3d full_m = sulfur_mat3d_multiply(base_m, ch_loc);
            uint32_t shape_clip = 0U;
            if (st == SULFUR_STATUS_SUCCESS && ch_st.clip_path_id[0] != '\0') {
                st = sulfur_graphics_push_state(target);
                if (st == SULFUR_STATUS_SUCCESS) {
                    uint32_t shape_clip_count = 0U;
                    sulfur_graphics_reset_path_clip(target);
                    st = svg_push_node_clip_path(ctx, target, ch_st.clip_path_id, geom, &ch_st,
                                                 full_m, vw, vh, &shape_clip_count);
                    if (st == SULFUR_STATUS_SUCCESS) {
                        shape_clip = sulfur_graphics_current_path_clip(target);
                        (void)sulfur_graphics_pop_state(target);
                    } else {
                        (void)sulfur_graphics_discard_state(target);
                    }
                }
            }
            sulfur_contour_f64 *flat = NULL;
            size_t flat_n = 0U;
            if (st == SULFUR_STATUS_SUCCESS) {
                if (strcmp(sulfur_svg_node_name(geom), "text") == 0 &&
                    sulfur_svg_node_text(geom) != NULL) {
                    sulfur_graphics_font *font = NULL;
                    if (svg_get_font(ctx, &font) == SULFUR_STATUS_SUCCESS) {
                        double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
                        double tx = sulfur_svg_attr_length(geom, "x", dpi, ch_st.font_size, vw, 0.0);
                        double ty = sulfur_svg_attr_length(geom, "y", dpi, ch_st.font_size, vh, 0.0);
                        st = sulfur_graphics_font_text_contours(
                            font, sulfur_svg_node_text(geom),
                            (float)tx, (float)ty, (float)ch_st.font_size,
                            &flat, &flat_n, NULL);
                    }
                } else {
                    sulfur_svg_path path = {0};
                    bool drawable = false;
                    st = sulfur_svg_build_shape_path(
                        ctx->svg, geom, ch_st.font_size, vw, vh, &path, &drawable);
                    if (st == SULFUR_STATUS_SUCCESS && drawable) {
                        st = sulfur_svg_path_flatten(&path, full_m, 0.2, &flat, &flat_n);
                    }
                    sulfur_svg_path_free(&path);
                }
            }
            if (st == SULFUR_STATUS_SUCCESS && flat_n > 0U) {
                for (size_t c = 0U; c < flat_n; ++c) {
                    for (size_t p = 0U; p < flat[c].count; ++p) {
                        flat[c].points[p] = sulfur_transform_2d_point_f64(full_m, flat[c].points[p]);
                    }
                }
                sulfur_graphics_path_contour *fc = NULL;
                float **fbufs = NULL;
                size_t fn = 0U;
                st = svg_contours_f64_to_f32(flat, flat_n, &fc, &fbufs, &fn);
                if (st == SULFUR_STATUS_SUCCESS && fn > 0U) {
                    shape_ptrs[shape_n] = fc;
                    owned_shapes[shape_n] = fc;
                    shape_clips[shape_n] = shape_clip;
                    owned_bufs[shape_n] = fbufs;
                    shape_counts[shape_n] = fn;
                    shape_rules[shape_n] = ch_st.clip_rule != 0
                                               ? SULFUR_GRAPHICS_FILL_EVEN_ODD
                                               : SULFUR_GRAPHICS_FILL_NONZERO;
                    ++shape_n;
                } else {
                    svg_free_f32_contours(fc, fbufs, fn);
                }
            }
            sulfur_contours_free_f64(flat, flat_n);
        }
        sulfur_svg_style_free(&ch_st);
    }

    if (st == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f prev_map = {0};
        (void)sulfur_graphics_get_mapping(target, &prev_map);
        st = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
        if (st == SULFUR_STATUS_SUCCESS) {
            st = sulfur_graphics_push_clip_union_with_shape_clips(
                target, shape_ptrs, shape_counts, shape_rules, shape_clips, shape_n);
            if (st == SULFUR_STATUS_SUCCESS) {
                (*pushed_count_out)++;
            }
        }
        (void)sulfur_graphics_set_mapping(target, prev_map);
    }

    for (size_t i = 0U; i < shape_n; ++i) {
        svg_free_f32_contours(owned_shapes[i], owned_bufs[i], shape_counts[i]);
    }
    free(shape_ptrs);
    free(owned_shapes);
    free(shape_clips);
    free(owned_bufs);
    free(shape_counts);
    free(shape_rules);
    sulfur_svg_style_free(&cp_style);
    svg_gpu_ref_leave(ctx);
    return st;
}

typedef struct svg_filter_slot {
    char name[64];
    sulfur_graphics_texture *tex;
} svg_filter_slot;

static sulfur_status svg_run_one_filter_pass(
    svg_gpu_ctx *ctx, uint32_t fw, uint32_t fh,
    const sulfur_graphics_filter_description *fdesc,
    sulfur_graphics_texture **out_tex)
{
    sulfur_graphics_target *ft = NULL;
    sulfur_status st = svg_create_temp_offscreen(ctx, fw, fh, &ft);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    st = sulfur_graphics_begin(ft, fw, fh, 1U);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_set_orthographic(ft, 0.0f, (float)fw, 0.0f, (float)fh);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_apply_filter(ft, fdesc);
    }
    sulfur_status end_st = sulfur_graphics_target_recording(ft).active ? sulfur_graphics_end(ft) : SULFUR_STATUS_SUCCESS;
    if (st == SULFUR_STATUS_SUCCESS) {
        st = end_st;
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_target_take_texture(ft, out_tex);
    }
    sulfur_graphics_target_destroy(ft);
    return st;
}

static size_t svg_parse_float_list(const char *s, float *out, size_t max_out)
{
    if (s == NULL) {
        return 0U;
    }
    size_t n = 0U;
    const char *p = s;
    while (*p != '\0') {
        while (svg_ws(*p) || *p == ',') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        double v = 0.0;
        const char *end = NULL;
        if (n == max_out || !sulfur_svg_parse_number(p, &v, &end) ||
            v > FLT_MAX || v < -FLT_MAX) {
            return SIZE_MAX;
        }
        out[n++] = (float)v;
        p = end;
    }
    return n;
}

static sulfur_status svg_blur_gpu(
    svg_gpu_ctx *ctx, uint32_t fw, uint32_t fh,
    sulfur_graphics_texture *in_tex, double std_x, double std_y,
    int edge_mode, bool linear_cs, const float subreg[4],
    sulfur_graphics_texture **out_tex)
{
    if (std_x < 0.0 || std_y < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!isfinite(std_x) || !isfinite(std_y) || std_x > 128.0 / 3.0 || std_y > 128.0 / 3.0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t rx = (uint32_t)ceil(std_x * 3.0);
    uint32_t ry = (uint32_t)ceil(std_y * 3.0);
    float wx[257] = {1.0f};
    float wy[257] = {1.0f};
    if (rx > 0U) {
        sulfur_status kst = sulfur_gaussian_kernel_f32(rx, (float)std_x, wx);
        if (kst != SULFUR_STATUS_SUCCESS) {
            return kst;
        }
    }
    if (ry > 0U) {
        sulfur_status kst = sulfur_gaussian_kernel_f32(ry, (float)std_y, wy);
        if (kst != SULFUR_STATUS_SUCCESS) {
            return kst;
        }
    }
    sulfur_graphics_texture *mid_tex = NULL;
    sulfur_graphics_filter_description hdesc = {
        .op = SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_H,
        .in1 = in_tex,
        .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
        .linear_color_space = linear_cs,
        .subregion = {0.0f, 0.0f, (float)fw, (float)fh},
        .scalar_params = {(float)rx, (float)edge_mode, 0.0f, 0.0f},
        .params = wx,
        .param_count = (size_t)(2U * rx + 1U),
    };
    sulfur_status st = svg_run_one_filter_pass(ctx, fw, fh, &hdesc, &mid_tex);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_graphics_filter_description vdesc = {
        .op = SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_V,
        .in1 = mid_tex,
        .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
        .linear_color_space = linear_cs,
        .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
        .scalar_params = {(float)ry, (float)edge_mode, 0.0f, 0.0f},
        .params = wy,
        .param_count = (size_t)(2U * ry + 1U),
    };
    st = svg_run_one_filter_pass(ctx, fw, fh, &vdesc, out_tex);
    (void)sulfur_graphics_texture_destroy(mid_tex);
    return st;
}

static sulfur_graphics_texture *svg_find_filter_input(
    const char *in_attr, sulfur_graphics_texture *source_graphic,
    sulfur_graphics_texture *source_alpha, sulfur_graphics_texture *prev_tex,
    const svg_filter_slot *slots, size_t slot_count)
{
    if (in_attr == NULL || in_attr[0] == '\0') {
        return prev_tex != NULL ? prev_tex : source_graphic;
    }
    if (strcmp(in_attr, "SourceGraphic") == 0) {
        return source_graphic;
    }
    if (strcmp(in_attr, "SourceAlpha") == 0) {
        return source_alpha;
    }
    for (size_t i = slot_count; i-- > 0U;) {
        if (strcmp(slots[i].name, in_attr) == 0) {
            return slots[i].tex;
        }
    }
    return NULL;
}

static bool svg_filter_uses_source_alpha(const sulfur_svg_node *node)
{
    const char *input = sulfur_svg_node_attribute(node, "in");
    const char *second = sulfur_svg_node_attribute(node, "in2");
    if ((input != NULL && strcmp(input, "SourceAlpha") == 0) ||
        (second != NULL && strcmp(second, "SourceAlpha") == 0)) {
        return true;
    }
    for (const sulfur_svg_node *child = sulfur_svg_node_children(node);
         child != NULL; child = sulfur_svg_node_next(child)) {
        if (svg_filter_uses_source_alpha(child)) {
            return true;
        }
    }
    return false;
}

static sulfur_status svg_eval_transfer_channel(const sulfur_svg_node *fn_node, float lut[256])
{
    for (size_t i = 0U; i < 256U; ++i) {
        lut[i] = (float)i / 255.0f;
    }
    if (fn_node == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *type = sulfur_svg_node_attribute(fn_node, "type");
    if (type == NULL || strcmp(type, "identity") == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(type, "table") == 0 || strcmp(type, "discrete") == 0) {
        float vals[128];
        size_t n = svg_parse_float_list(
            sulfur_svg_node_attribute(fn_node, "tableValues"), vals, 128U);
        if (n == SIZE_MAX) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (n == 0U) {
            return SULFUR_STATUS_SUCCESS;
        }
        bool disc = strcmp(type, "discrete") == 0;
        for (size_t i = 0U; i < 256U; ++i) {
            float c = (float)i / 255.0f;
            if (disc) {
                size_t k = (size_t)fminf(floorf(c * (float)n), (float)(n - 1U));
                lut[i] = fminf(1.0f, fmaxf(0.0f, vals[k]));
            } else if (n == 1U) {
                lut[i] = fminf(1.0f, fmaxf(0.0f, vals[0]));
            } else {
                float pos = c * (float)(n - 1U);
                size_t k0 = (size_t)fminf(floorf(pos), (float)(n - 1U));
                size_t k1 = k0 + 1U < n ? k0 + 1U : n - 1U;
                float f = pos - (float)k0;
                float v = vals[k0] + (vals[k1] - vals[k0]) * f;
                lut[i] = fminf(1.0f, fmaxf(0.0f, v));
            }
        }
    } else if (strcmp(type, "linear") == 0) {
        double slope = sulfur_svg_attr_length(fn_node, "slope", 96.0, 16.0, 1.0, 1.0);
        double inter = sulfur_svg_attr_length(fn_node, "intercept", 96.0, 16.0, 1.0, 0.0);
        for (size_t i = 0U; i < 256U; ++i) {
            double v = slope * ((double)i / 255.0) + inter;
            lut[i] = (float)sulfur_math_clamp_f64(v, 0.0, 1.0);
        }
    } else if (strcmp(type, "gamma") == 0) {
        double amp = sulfur_svg_attr_length(fn_node, "amplitude", 96.0, 16.0, 1.0, 1.0);
        double exp_v = sulfur_svg_attr_length(fn_node, "exponent", 96.0, 16.0, 1.0, 1.0);
        double off = sulfur_svg_attr_length(fn_node, "offset", 96.0, 16.0, 1.0, 0.0);
        for (size_t i = 0U; i < 256U; ++i) {
            double v = amp * pow((double)i / 255.0, exp_v) + off;
            lut[i] = (float)sulfur_math_clamp_f64(v, 0.0, 1.0);
        }
    } else {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_execute_filter_graph(
    svg_gpu_ctx *ctx, const char *filter_id,
    const sulfur_svg_node *filtered_node,
    const sulfur_svg_computed_style *filtered_style,
    sulfur_mat3d filtered_ctm, double vw, double vh,
    uint32_t fw, uint32_t fh,
    sulfur_graphics_texture *source_graphic,
    sulfur_graphics_texture **result_tex_out)
{
    const sulfur_svg_node *fnode = sulfur_svg_find_element(ctx->svg, filter_id);
    if (fnode == NULL || !sulfur_svg_node_is_svg_ns(fnode) ||
        strcmp(sulfur_svg_node_name(fnode), "filter") != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = svg_gpu_ref_enter(ctx, fnode);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_svg_computed_style fstyle = {0};
    st = sulfur_svg_resolve_node_style(ctx->svg, fnode, NULL, NULL, &fstyle);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }

    double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
    const char *funits = sulfur_svg_node_attribute(fnode, "filterUnits");
    const char *punits = sulfur_svg_node_attribute(fnode, "primitiveUnits");
    bool f_obb = (funits == NULL || strcmp(funits, "userSpaceOnUse") != 0);
    bool p_obb = (punits != NULL && strcmp(punits, "objectBoundingBox") == 0);

    sulfur_svg_rect bbox = {0.0, 0.0, vw, vh};
    bool has_bbox = true;
    if (f_obb || p_obb) {
        st = sulfur_svg_subtree_local_bbox(
            ctx->svg, filtered_node, filtered_style, vw, vh, &bbox, &has_bbox);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&fstyle);
            svg_gpu_ref_leave(ctx);
            return st;
        }
    }

    float filter_region[4] = {0.0f, 0.0f, (float)fw, (float)fh};
    if (has_bbox && bbox.width > 0.0 && bbox.height > 0.0) {
        double rx, ry, rw, rh;
        if (f_obb) {
            const sulfur_svg_node *fchain[1] = {fnode};
            double fx = svg_grad_coord(fchain, 1U, "x", true, dpi, 16.0, 1.0, -0.1);
            double fy = svg_grad_coord(fchain, 1U, "y", true, dpi, 16.0, 1.0, -0.1);
            double fwidth = svg_grad_coord(fchain, 1U, "width", true, dpi, 16.0, 1.0, 1.2);
            double fheight = svg_grad_coord(fchain, 1U, "height", true, dpi, 16.0, 1.0, 1.2);
            rx = bbox.x + fx * bbox.width;
            ry = bbox.y + fy * bbox.height;
            rw = fwidth * bbox.width;
            rh = fheight * bbox.height;
        } else {
            rx = sulfur_svg_attr_length(fnode, "x", dpi, fstyle.font_size, vw, -0.1 * vw);
            ry = sulfur_svg_attr_length(fnode, "y", dpi, fstyle.font_size, vh, -0.1 * vh);
            rw = sulfur_svg_attr_length(fnode, "width", dpi, fstyle.font_size, vw, 1.2 * vw);
            rh = sulfur_svg_attr_length(fnode, "height", dpi, fstyle.font_size, vh, 1.2 * vh);
        }
        if (rw <= 0.0 || rh <= 0.0) {
            sulfur_graphics_target *empty_t = NULL;
            st = svg_create_temp_offscreen(ctx, fw, fh, &empty_t);
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_begin(empty_t, fw, fh, 1U);
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_clear(empty_t, (sulfur_graphics_color){0, 0, 0, 0});
                }
                if (sulfur_graphics_target_recording(empty_t).active) {
                    (void)sulfur_graphics_end(empty_t);
                }
                st = sulfur_graphics_target_take_texture(empty_t, result_tex_out);
                sulfur_graphics_target_destroy(empty_t);
            }
            sulfur_svg_style_free(&fstyle);
            svg_gpu_ref_leave(ctx);
            return st;
        }
        double bx0, by0, bx1, by1;
        sulfur_transform_2d_bounds_f64(filtered_ctm, rx, ry, rx + rw, ry + rh,
                                       &bx0, &by0, &bx1, &by1);
        filter_region[0] = fmaxf(0.0f, floorf((float)bx0));
        filter_region[1] = fmaxf(0.0f, floorf((float)by0));
        filter_region[2] = fminf((float)fw, ceilf((float)bx1)) - filter_region[0];
        filter_region[3] = fminf((float)fh, ceilf((float)by1)) - filter_region[1];
        if (filter_region[2] < 0.0f) filter_region[2] = 0.0f;
        if (filter_region[3] < 0.0f) filter_region[3] = 0.0f;
    }

    double sx_scale = hypot(filtered_ctm.m[0], filtered_ctm.m[3]);
    double sy_scale = hypot(filtered_ctm.m[1], filtered_ctm.m[4]);
    if (p_obb && has_bbox) {
        sx_scale *= bbox.width;
        sy_scale *= bbox.height;
    }

    sulfur_graphics_texture *source_alpha = NULL;
    const float alpha_mat[20] = {
        0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 1,  0, 0, 0, 0,
    };
    sulfur_graphics_filter_description sa_desc = {
        .op = SULFUR_GRAPHICS_FILTER_COLOR_MATRIX,
        .in1 = source_graphic,
        .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
        .linear_color_space = true,
        .subregion = {0.0f, 0.0f, (float)fw, (float)fh},
        .params = alpha_mat,
        .param_count = 20U,
    };
    if (svg_filter_uses_source_alpha(fnode)) {
        st = svg_run_one_filter_pass(ctx, fw, fh, &sa_desc, &source_alpha);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&fstyle);
        svg_gpu_ref_leave(ctx);
        return st;
    }

    svg_filter_slot slots[64];
    size_t slot_count = 0U;
    sulfur_graphics_texture *owned_temps[128];
    size_t owned_count = 0U;
    sulfur_graphics_texture *last_tex = NULL;

    for (const sulfur_svg_node *prim = sulfur_svg_node_children(fnode);
         prim != NULL && st == SULFUR_STATUS_SUCCESS;
         prim = sulfur_svg_node_next(prim)) {
        if (!sulfur_svg_node_is_svg_ns(prim)) {
            continue;
        }
        const char *ptag = sulfur_svg_node_name(prim);
        if (strncmp(ptag, "fe", 2U) != 0) {
            continue;
        }
        if (owned_count >= 124U) {
            st = SULFUR_STATUS_INVALID_RANGE;
            break;
        }

        sulfur_svg_computed_style pstyle = {0};
        st = sulfur_svg_resolve_node_style(ctx->svg, prim, &fstyle, NULL, &pstyle);
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }
        bool lin_cs = (pstyle.color_interpolation_filters == 1);

        float subreg[4] = {
            filter_region[0], filter_region[1], filter_region[2], filter_region[3]};
        if (sulfur_svg_attr_has(prim, "x") || sulfur_svg_attr_has(prim, "y") ||
            sulfur_svg_attr_has(prim, "width") || sulfur_svg_attr_has(prim, "height")) {
            double ref_width = p_obb ? 1.0 : vw;
            double ref_height = p_obb ? 1.0 : vh;
            double px = sulfur_svg_attr_length(prim, "x", dpi, pstyle.font_size, ref_width, 0.0);
            double py = sulfur_svg_attr_length(prim, "y", dpi, pstyle.font_size, ref_height, 0.0);
            double pw = sulfur_svg_attr_length(prim, "width", dpi, pstyle.font_size, ref_width, ref_width);
            double ph = sulfur_svg_attr_length(prim, "height", dpi, pstyle.font_size, ref_height, ref_height);
            if (p_obb && has_bbox) {
                px = bbox.x + px * bbox.width;
                py = bbox.y + py * bbox.height;
                pw *= bbox.width;
                ph *= bbox.height;
            }
            double bx0, by0, bx1, by1;
            sulfur_transform_2d_bounds_f64(filtered_ctm, px, py, px + pw, py + ph,
                                           &bx0, &by0, &bx1, &by1);
            float sx0 = fmaxf(filter_region[0], floorf((float)bx0));
            float sy0 = fmaxf(filter_region[1], floorf((float)by0));
            float sx1 = fminf(filter_region[0] + filter_region[2], ceilf((float)bx1));
            float sy1 = fminf(filter_region[1] + filter_region[3], ceilf((float)by1));
            subreg[0] = sx0;
            subreg[1] = sy0;
            subreg[2] = fmaxf(0.0f, sx1 - sx0);
            subreg[3] = fmaxf(0.0f, sy1 - sy0);
        }

        sulfur_graphics_texture *in1 = svg_find_filter_input(
            sulfur_svg_node_attribute(prim, "in"),
            source_graphic, source_alpha, last_tex, slots, slot_count);
        sulfur_graphics_texture *in2 = svg_find_filter_input(
            sulfur_svg_node_attribute(prim, "in2"),
            source_graphic, source_alpha, last_tex, slots, slot_count);
        sulfur_graphics_texture *out_tex = NULL;

        if (in1 == NULL || in2 == NULL ||
            sulfur_svg_attr_has(prim, "kernelUnitLength")) {
            sulfur_svg_style_free(&pstyle);
            st = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        if (strcmp(ptag, "feGaussianBlur") == 0) {
            float sdevs[2] = {0.0f, 0.0f};
            size_t sn = svg_parse_float_list(
                sulfur_svg_node_attribute(prim, "stdDeviation"), sdevs, 2U);
            double sdx = sn >= 1U ? (double)sdevs[0] : 0.0;
            double sdy = sn >= 2U ? (double)sdevs[1] : sdx;
            if (sn == SIZE_MAX || sdx < 0.0 || sdy < 0.0) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                const char *em = sulfur_svg_node_attribute(prim, "edgeMode");
                int edge_m = (em != NULL && strcmp(em, "duplicate") == 0) ? 1 :
                             (em != NULL && strcmp(em, "wrap") == 0) ? 2 : 0;
                st = svg_blur_gpu(ctx, fw, fh, in1, sdx * sx_scale, sdy * sy_scale,
                                  edge_m, lin_cs, subreg, &out_tex);
            }
        } else if (strcmp(ptag, "feOffset") == 0) {
            double dx = sulfur_svg_attr_length(prim, "dx", dpi, pstyle.font_size, p_obb ? 1.0 : vw, 0.0);
            double dy = sulfur_svg_attr_length(prim, "dy", dpi, pstyle.font_size, p_obb ? 1.0 : vh, 0.0);
            sulfur_vec2d offset = sulfur_transform_2d_direction_f64(filtered_ctm,
                (sulfur_vec2d){dx * (p_obb ? bbox.width : 1.0), dy * (p_obb ? bbox.height : 1.0)});
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_OFFSET,
                .in1 = in1,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {(float)offset.x, (float)offset.y, 0.0f, 0.0f},
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feFlood") == 0) {
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_FLOOD,
                .in1 = source_graphic,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {
                    pstyle.flood_color_rgba[0],
                    pstyle.flood_color_rgba[1],
                    pstyle.flood_color_rgba[2],
                    pstyle.flood_color_rgba[3] * pstyle.flood_opacity,
                },
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feColorMatrix") == 0) {
            const char *mtype = sulfur_svg_node_attribute(prim, "type");
            float m20[20] = {
                1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1,  0, 0, 0, 0,
            };
            float vals[20] = {0};
            size_t vn = svg_parse_float_list(
                sulfur_svg_node_attribute(prim, "values"), vals, 20U);
            if (vn == SIZE_MAX ||
                ((mtype == NULL || strcmp(mtype, "matrix") == 0) && vn != 0U && vn != 20U) ||
                (mtype != NULL && (strcmp(mtype, "saturate") == 0 ||
                    strcmp(mtype, "hueRotate") == 0) && vn > 1U)) {
                sulfur_svg_style_free(&pstyle);
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (mtype == NULL || strcmp(mtype, "matrix") == 0) {
                if (vn == 20U) {
                    for (size_t r = 0U; r < 4U; ++r) {
                        m20[r * 4U + 0U] = vals[r * 5U + 0U];
                        m20[r * 4U + 1U] = vals[r * 5U + 1U];
                        m20[r * 4U + 2U] = vals[r * 5U + 2U];
                        m20[r * 4U + 3U] = vals[r * 5U + 3U];
                        m20[16U + r] = vals[r * 5U + 4U];
                    }
                }
            } else if (strcmp(mtype, "saturate") == 0) {
                float s = vn >= 1U ? vals[0] : 1.0f;
                m20[0] = 0.213f + 0.787f * s; m20[1] = 0.715f - 0.715f * s; m20[2] = 0.072f - 0.072f * s;
                m20[4] = 0.213f - 0.213f * s; m20[5] = 0.715f + 0.285f * s; m20[6] = 0.072f - 0.072f * s;
                m20[8] = 0.213f - 0.213f * s; m20[9] = 0.715f - 0.715f * s; m20[10] = 0.072f + 0.928f * s;
            } else if (strcmp(mtype, "hueRotate") == 0) {
                float a = (vn >= 1U ? vals[0] : 0.0f) * (3.1415926535f / 180.0f);
                float c = cosf(a), s = sinf(a);
                m20[0] = 0.213f + 0.787f * c - 0.213f * s;
                m20[1] = 0.715f - 0.715f * c - 0.715f * s;
                m20[2] = 0.072f - 0.072f * c + 0.928f * s;
                m20[4] = 0.213f - 0.213f * c + 0.143f * s;
                m20[5] = 0.715f + 0.285f * c + 0.140f * s;
                m20[6] = 0.072f - 0.072f * c - 0.283f * s;
                m20[8] = 0.213f - 0.213f * c - 0.787f * s;
                m20[9] = 0.715f - 0.715f * c + 0.715f * s;
                m20[10] = 0.072f + 0.928f * c + 0.072f * s;
            } else if (strcmp(mtype, "luminanceToAlpha") == 0) {
                memset(m20, 0, sizeof(m20));
                m20[12] = 0.2125f; m20[13] = 0.7154f; m20[14] = 0.0721f;
            } else {
                sulfur_svg_style_free(&pstyle);
                st = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_COLOR_MATRIX,
                .in1 = in1,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .params = m20,
                .param_count = 20U,
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feComponentTransfer") == 0) {
            const sulfur_svg_node *funcs[4] = {NULL, NULL, NULL, NULL};
            for (const sulfur_svg_node *fc = sulfur_svg_node_children(prim);
                 fc != NULL; fc = sulfur_svg_node_next(fc)) {
                const char *fn = sulfur_svg_node_name(fc);
                if (strcmp(fn, "feFuncR") == 0) funcs[0] = fc;
                else if (strcmp(fn, "feFuncG") == 0) funcs[1] = fc;
                else if (strcmp(fn, "feFuncB") == 0) funcs[2] = fc;
                else if (strcmp(fn, "feFuncA") == 0) funcs[3] = fc;
            }
            float luts[4][256];
            for (size_t c = 0U; c < 4U && st == SULFUR_STATUS_SUCCESS; ++c) {
                st = svg_eval_transfer_channel(funcs[c], luts[c]);
            }
            if (st != SULFUR_STATUS_SUCCESS) {
                sulfur_svg_style_free(&pstyle);
                break;
            }
            float packed[1024];
            for (size_t i = 0U; i < 256U; ++i) {
                packed[i * 4U + 0U] = luts[0][i];
                packed[i * 4U + 1U] = luts[1][i];
                packed[i * 4U + 2U] = luts[2][i];
                packed[i * 4U + 3U] = luts[3][i];
            }
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_COMPONENT_TRANSFER,
                .in1 = in1,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .params = packed,
                .param_count = 1024U,
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feBlend") == 0) {
            const char *bm = sulfur_svg_node_attribute(prim, "mode");
            float mode_id = 0.0f;
            if (bm != NULL) {
                if (strcmp(bm, "multiply") == 0) mode_id = 1.0f;
                else if (strcmp(bm, "screen") == 0) mode_id = 2.0f;
                else if (strcmp(bm, "darken") == 0) mode_id = 3.0f;
                else if (strcmp(bm, "lighten") == 0) mode_id = 4.0f;
                else if (strcmp(bm, "normal") != 0) {
                    sulfur_svg_style_free(&pstyle);
                    st = SULFUR_STATUS_UNSUPPORTED;
                    break;
                }
            }
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_BLEND,
                .in1 = in1,
                .in2 = in2,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {mode_id, 0.0f, 0.0f, 0.0f},
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feComposite") == 0) {
            const char *op_s = sulfur_svg_node_attribute(prim, "operator");
            float op_vec[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (op_s != NULL) {
                if (strcmp(op_s, "in") == 0) op_vec[0] = 1.0f;
                else if (strcmp(op_s, "out") == 0) op_vec[0] = 2.0f;
                else if (strcmp(op_s, "atop") == 0) op_vec[0] = 3.0f;
                else if (strcmp(op_s, "xor") == 0) op_vec[0] = 4.0f;
                else if (strcmp(op_s, "lighter") == 0) op_vec[0] = 5.0f;
                else if (strcmp(op_s, "arithmetic") == 0) op_vec[0] = 6.0f;
                else if (strcmp(op_s, "over") != 0) {
                    sulfur_svg_style_free(&pstyle);
                    st = SULFUR_STATUS_UNSUPPORTED;
                    break;
                }
            }
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_COMPOSITE,
                .in1 = in1,
                .in2 = in2,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {
                    (float)sulfur_svg_attr_length(prim, "k1", 96.0, 16.0, 1.0, 0.0),
                    (float)sulfur_svg_attr_length(prim, "k2", 96.0, 16.0, 1.0, 0.0),
                    (float)sulfur_svg_attr_length(prim, "k3", 96.0, 16.0, 1.0, 0.0),
                    (float)sulfur_svg_attr_length(prim, "k4", 96.0, 16.0, 1.0, 0.0),
                },
                .params = op_vec,
                .param_count = 4U,
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feMerge") == 0) {
            sulfur_graphics_target *mt = NULL;
            st = svg_create_temp_offscreen(ctx, fw, fh, &mt);
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_begin(mt, fw, fh, 1U);
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_set_orthographic(mt, 0.0f, (float)fw, 0.0f, (float)fh);
                }
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_clear(mt, (sulfur_graphics_color){0, 0, 0, 0});
                }
                if (st == SULFUR_STATUS_SUCCESS && subreg[2] > 0.0f && subreg[3] > 0.0f) {
                    (void)sulfur_graphics_set_clip(mt, subreg[0], subreg[1], subreg[2], subreg[3]);
                    for (const sulfur_svg_node *mn = sulfur_svg_node_children(prim);
                         mn != NULL && st == SULFUR_STATUS_SUCCESS;
                         mn = sulfur_svg_node_next(mn)) {
                        if (!sulfur_svg_node_is_svg_ns(mn) ||
                            strcmp(sulfur_svg_node_name(mn), "feMergeNode") != 0) {
                            continue;
                        }
                        sulfur_graphics_texture *minp = svg_find_filter_input(
                            sulfur_svg_node_attribute(mn, "in"),
                            source_graphic, source_alpha, last_tex, slots, slot_count);
                        if (minp == NULL) {
                            st = SULFUR_STATUS_UNSUPPORTED;
                            break;
                        }
                        st = sulfur_graphics_draw_masked(
                            mt, 0.0f, 0.0f, (float)fw, (float)fh,
                            minp, SULFUR_GRAPHICS_FILTER_NEAREST,
                            NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
                            SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
                    }
                }
                sulfur_status end_st = sulfur_graphics_target_recording(mt).active ? sulfur_graphics_end(mt) : SULFUR_STATUS_SUCCESS;
                if (st == SULFUR_STATUS_SUCCESS) st = end_st;
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_target_take_texture(mt, &out_tex);
                }
                sulfur_graphics_target_destroy(mt);
            }
        } else if (strcmp(ptag, "feDropShadow") == 0) {
            double dx = sulfur_svg_attr_length(prim, "dx", dpi, pstyle.font_size, vw, 2.0) * sx_scale;
            double dy = sulfur_svg_attr_length(prim, "dy", dpi, pstyle.font_size, vh, 2.0) * sy_scale;
            float sdevs[2] = {2.0f, 2.0f};
            size_t sn = svg_parse_float_list(
                sulfur_svg_node_attribute(prim, "stdDeviation"), sdevs, 2U);
            if (sn == SIZE_MAX) {
                sulfur_svg_style_free(&pstyle);
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            double sdx = sn >= 1U ? (double)sdevs[0] : 2.0;
            double sdy = sn >= 2U ? (double)sdevs[1] : sdx;
            sulfur_graphics_texture *blurred = NULL;
            st = svg_blur_gpu(ctx, fw, fh, in1, sdx * sx_scale, sdy * sy_scale,
                              0, lin_cs, subreg, &blurred);
            sulfur_graphics_texture *shifted = NULL;
            if (st == SULFUR_STATUS_SUCCESS) {
                sulfur_graphics_filter_description ofd = {
                    .op = SULFUR_GRAPHICS_FILTER_OFFSET,
                    .in1 = blurred,
                    .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
                    .linear_color_space = lin_cs,
                    .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                    .scalar_params = {(float)dx, (float)dy, 0.0f, 0.0f},
                };
                st = svg_run_one_filter_pass(ctx, fw, fh, &ofd, &shifted);
            }
            if (blurred != NULL) {
                (void)sulfur_graphics_texture_destroy(blurred);
            }
            sulfur_graphics_texture *tinted = NULL;
            if (st == SULFUR_STATUS_SUCCESS) {
                float fc_r = pstyle.flood_color_rgba[0];
                float fc_g = pstyle.flood_color_rgba[1];
                float fc_b = pstyle.flood_color_rgba[2];
                float fc_a = pstyle.flood_color_rgba[3] * pstyle.flood_opacity;
                const float tint_m[20] = {
                    0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, fc_a,
                    fc_r, fc_g, fc_b, 0,
                };
                sulfur_graphics_filter_description tfd = {
                    .op = SULFUR_GRAPHICS_FILTER_COLOR_MATRIX,
                    .in1 = shifted,
                    .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                    .linear_color_space = false,
                    .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                    .params = tint_m,
                    .param_count = 20U,
                };
                st = svg_run_one_filter_pass(ctx, fw, fh, &tfd, &tinted);
            }
            if (shifted != NULL) {
                (void)sulfur_graphics_texture_destroy(shifted);
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                const float over_op[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                sulfur_graphics_filter_description cfd = {
                    .op = SULFUR_GRAPHICS_FILTER_COMPOSITE,
                    .in1 = in1,
                    .in2 = tinted,
                    .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                    .linear_color_space = lin_cs,
                    .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                    .params = over_op,
                    .param_count = 4U,
                };
                st = svg_run_one_filter_pass(ctx, fw, fh, &cfd, &out_tex);
            }
            if (tinted != NULL) {
                (void)sulfur_graphics_texture_destroy(tinted);
            }
        } else if (strcmp(ptag, "feMorphology") == 0) {
            float rads[2] = {0.0f, 0.0f};
            size_t rn = svg_parse_float_list(
                sulfur_svg_node_attribute(prim, "radius"), rads, 2U);
            float rx = (rn >= 1U ? rads[0] : 0.0f) * (float)sx_scale;
            float ry = (rn >= 2U ? rads[1] : (rn >= 1U ? rads[0] : 0.0f)) * (float)sy_scale;
            const char *op_s = sulfur_svg_node_attribute(prim, "operator");
            if (rn == SIZE_MAX || rx < 0.0f || ry < 0.0f || rx > 64.0f || ry > 64.0f ||
                (op_s != NULL && strcmp(op_s, "erode") != 0 && strcmp(op_s, "dilate") != 0)) {
                sulfur_svg_style_free(&pstyle);
                st = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            float dil = (op_s != NULL && strcmp(op_s, "dilate") == 0) ? 1.0f : 0.0f;
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_MORPHOLOGY,
                .in1 = in1,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {roundf(rx), roundf(ry), dil, 0.0f},
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feConvolveMatrix") == 0) {
            float ord[2] = {3.0f, 3.0f};
            size_t on = svg_parse_float_list(
                sulfur_svg_node_attribute(prim, "order"), ord, 2U);
            float order_x = on >= 1U ? ord[0] : 3.0f;
            float order_y = on >= 2U ? ord[1] : order_x;
            if (on == SIZE_MAX || order_x < 1.0f || order_y < 1.0f ||
                order_x > 16.0f || order_y > 16.0f ||
                truncf(order_x) != order_x || truncf(order_y) != order_y) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                int ox = (int)order_x;
                int oy = (int)order_y;
                float kvals[264] = {0};
                size_t need = (size_t)(ox * oy);
                size_t kn = svg_parse_float_list(
                    sulfur_svg_node_attribute(prim, "kernelMatrix"), kvals + 8U, need);
                if (kn != need) {
                    st = SULFUR_STATUS_INVALID_ARGUMENT;
                } else {
                    float ksum = 0.0f;
                    for (size_t i = 0U; i < need; ++i) ksum += kvals[8U + i];
                    double div_d = sulfur_svg_attr_has(prim, "divisor")
                                       ? sulfur_svg_attr_length(prim, "divisor", 96.0, 16.0, 1.0, 1.0)
                                       : (fabsf(ksum) > 1e-6f ? (double)ksum : 1.0);
                    double bias_d = sulfur_svg_attr_length(prim, "bias", 96.0, 16.0, 1.0, 0.0);
                    double tx = sulfur_svg_attr_length(prim, "targetX", 96.0, 16.0, 1.0, ox / 2);
                    double ty = sulfur_svg_attr_length(prim, "targetY", 96.0, 16.0, 1.0, oy / 2);
                    if (tx < 0.0 || tx >= ox || ty < 0.0 || ty >= oy ||
                        trunc(tx) != tx || trunc(ty) != ty || div_d == 0.0) {
                        sulfur_svg_style_free(&pstyle);
                        st = SULFUR_STATUS_INVALID_ARGUMENT;
                        break;
                    }
                    const char *em = sulfur_svg_node_attribute(prim, "edgeMode");
                    float edge_f = (em == NULL || strcmp(em, "duplicate") == 0) ? 1.0f :
                                   (strcmp(em, "wrap") == 0) ? 2.0f : 0.0f;
                    const char *pa = sulfur_svg_node_attribute(prim, "preserveAlpha");
                    float pa_f = (pa != NULL && strcmp(pa, "true") == 0) ? 1.0f : 0.0f;
                    kvals[0] = (float)ox; kvals[1] = (float)oy;
                    kvals[2] = (float)tx; kvals[3] = (float)ty;
                    kvals[4] = (float)div_d; kvals[5] = (float)bias_d;
                    kvals[6] = edge_f; kvals[7] = pa_f;
                    sulfur_graphics_filter_description fd = {
                        .op = SULFUR_GRAPHICS_FILTER_CONVOLVE_MATRIX,
                        .in1 = in1,
                        .sampler_filter = SULFUR_GRAPHICS_FILTER_NEAREST,
                        .linear_color_space = lin_cs,
                        .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                        .params = kvals,
                        .param_count = 8U + need,
                    };
                    st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
                }
            }
        } else if (strcmp(ptag, "feDisplacementMap") == 0) {
            double sc = sulfur_svg_attr_length(prim, "scale", dpi, pstyle.font_size, vw, 0.0) * sx_scale;
            const char *xs = sulfur_svg_node_attribute(prim, "xChannelSelector");
            const char *ys = sulfur_svg_node_attribute(prim, "yChannelSelector");
            float xc = xs && xs[0] == 'R' ? 0.0f : xs && xs[0] == 'G' ? 1.0f : xs && xs[0] == 'B' ? 2.0f : 3.0f;
            float yc = ys && ys[0] == 'R' ? 0.0f : ys && ys[0] == 'G' ? 1.0f : ys && ys[0] == 'B' ? 2.0f : 3.0f;
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_DISPLACEMENT_MAP,
                .in1 = in1,
                .in2 = in2,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .scalar_params = {(float)sc, xc, yc, 0.0f},
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else if (strcmp(ptag, "feDiffuseLighting") == 0 ||
                   strcmp(ptag, "feSpecularLighting") == 0) {
            bool is_spec = strcmp(ptag, "feSpecularLighting") == 0;
            double surf = sulfur_svg_attr_length(prim, "surfaceScale", 96.0, 16.0, 1.0, 1.0);
            double kd_ks = is_spec
                ? sulfur_svg_attr_length(prim, "specularConstant", 96.0, 16.0, 1.0, 1.0)
                : sulfur_svg_attr_length(prim, "diffuseConstant", 96.0, 16.0, 1.0, 1.0);
            double sexp = sulfur_svg_attr_length(prim, "specularExponent", 96.0, 16.0, 1.0, 1.0);
            float lparams[16] = {
                (float)surf, (float)kd_ks, (float)sexp, is_spec ? 1.0f : 0.0f,
                pstyle.lighting_color_rgba[0], pstyle.lighting_color_rgba[1],
                pstyle.lighting_color_rgba[2], 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f,
            };
            for (const sulfur_svg_node *lc = sulfur_svg_node_children(prim);
                 lc != NULL; lc = sulfur_svg_node_next(lc)) {
                const char *ln = sulfur_svg_node_name(lc);
                if (strcmp(ln, "feDistantLight") == 0) {
                    double az = sulfur_math_deg_to_rad_f64(
                        sulfur_svg_attr_length(lc, "azimuth", 96.0, 16.0, 1.0, 0.0));
                    double el = sulfur_math_deg_to_rad_f64(
                        sulfur_svg_attr_length(lc, "elevation", 96.0, 16.0, 1.0, 0.0));
                    lparams[7] = 0.0f;
                    lparams[8] = (float)(cos(az) * cos(el));
                    lparams[9] = (float)(sin(az) * cos(el));
                    lparams[10] = (float)sin(el);
                    break;
                } else if (strcmp(ln, "fePointLight") == 0 || strcmp(ln, "feSpotLight") == 0) {
                    double lx = sulfur_svg_attr_length(lc, "x", dpi, 16.0, vw, 0.0);
                    double ly = sulfur_svg_attr_length(lc, "y", dpi, 16.0, vh, 0.0);
                    double lz = sulfur_svg_attr_length(lc, "z", dpi, 16.0, vw, 0.0) * sx_scale;
                    sulfur_vec2d lp = sulfur_transform_2d_point_f64(filtered_ctm, (sulfur_vec2d){lx, ly});
                    lparams[7] = strcmp(ln, "feSpotLight") == 0 ? 2.0f : 1.0f;
                    lparams[8] = (float)lp.x;
                    lparams[9] = (float)lp.y;
                    lparams[10] = (float)lz;
                    if (strcmp(ln, "feSpotLight") == 0) {
                        double px2 = sulfur_svg_attr_length(lc, "pointsAtX", dpi, 16.0, vw, 0.0);
                        double py2 = sulfur_svg_attr_length(lc, "pointsAtY", dpi, 16.0, vh, 0.0);
                        double pz2 = sulfur_svg_attr_length(lc, "pointsAtZ", dpi, 16.0, vw, 0.0) * sx_scale;
                        sulfur_vec2d pp = sulfur_transform_2d_point_f64(filtered_ctm, (sulfur_vec2d){px2, py2});
                        lparams[12] = (float)pp.x;
                        lparams[13] = (float)pp.y;
                        lparams[14] = (float)pz2;
                        lparams[15] = (float)sulfur_svg_attr_length(lc, "specularExponent", 96.0, 16.0, 1.0, 1.0);
                        if (sulfur_svg_attr_has(lc, "limitingConeAngle")) {
                            double ca = sulfur_math_deg_to_rad_f64(
                                sulfur_svg_attr_length(lc, "limitingConeAngle", 96.0, 16.0, 1.0, 90.0));
                            lparams[11] = (float)cos(ca);
                        }
                    }
                    break;
                }
            }
            sulfur_graphics_filter_description fd = {
                .op = SULFUR_GRAPHICS_FILTER_LIGHTING,
                .in1 = in1,
                .sampler_filter = SULFUR_GRAPHICS_FILTER_LINEAR,
                .linear_color_space = lin_cs,
                .subregion = {subreg[0], subreg[1], subreg[2], subreg[3]},
                .params = lparams,
                .param_count = 16U,
            };
            st = svg_run_one_filter_pass(ctx, fw, fh, &fd, &out_tex);
        } else {
            sulfur_svg_style_free(&pstyle);
            st = SULFUR_STATUS_UNSUPPORTED;
            break;
        }

        if (st == SULFUR_STATUS_SUCCESS && out_tex != NULL) {
            owned_temps[owned_count++] = out_tex;
            last_tex = out_tex;
            const char *res_name = sulfur_svg_node_attribute(prim, "result");
            if (res_name != NULL && res_name[0] != '\0' && slot_count < 64U) {
                size_t rl = strlen(res_name);
                if (rl < sizeof(slots[0].name)) {
                    memcpy(slots[slot_count].name, res_name, rl + 1U);
                    slots[slot_count].tex = out_tex;
                    ++slot_count;
                }
            }
        }
        sulfur_svg_style_free(&pstyle);
    }

    if (source_alpha != NULL) {
        (void)sulfur_graphics_texture_destroy(source_alpha);
    }

    if (st == SULFUR_STATUS_SUCCESS && last_tex != NULL) {
        *result_tex_out = last_tex;
        for (size_t i = 0U; i < owned_count; ++i) {
            if (owned_temps[i] != last_tex) {
                (void)sulfur_graphics_texture_destroy(owned_temps[i]);
            }
        }
    } else {
        for (size_t i = 0U; i < owned_count; ++i) {
            (void)sulfur_graphics_texture_destroy(owned_temps[i]);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            *result_tex_out = NULL;
        }
    }

    sulfur_svg_style_free(&fstyle);
    svg_gpu_ref_leave(ctx);
    return st;
}

static sulfur_status svg_paint_contours(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_node *node, const sulfur_svg_computed_style *style,
    sulfur_mat3d ctm, double vw, double vh,
    sulfur_svg_paint paint, float paint_opacity,
    const sulfur_contour_f64 *contours_f64, size_t count_f64,
    sulfur_graphics_fill_rule rule)
{
    if (paint.kind == SULFUR_SVG_PAINT_NONE || paint_opacity <= 0.0f || count_f64 == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_graphics_path_contour *f32_c = NULL;
    float **f32_bufs = NULL;
    size_t f32_n = 0U;
    sulfur_status st = svg_contours_f64_to_f32(
        contours_f64, count_f64, &f32_c, &f32_bufs, &f32_n);
    if (st != SULFUR_STATUS_SUCCESS || f32_n == 0U) {
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return st;
    }

    st = sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(ctm));
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return st;
    }

    if (paint.kind == SULFUR_SVG_PAINT_COLOR) {
        sulfur_graphics_color col = {
            paint.rgba[0], paint.rgba[1], paint.rgba[2],
            paint.rgba[3] * paint_opacity,
        };
        if (col.alpha > 0.0f) {
            st = sulfur_graphics_fill_path(target, f32_c, f32_n, rule, col);
        }
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return st;
    }

    const sulfur_svg_node *srv = sulfur_svg_find_element(ctx->svg, paint.ref_id);
    if (srv == NULL || !sulfur_svg_node_is_svg_ns(srv)) {
        if (paint.has_fallback) {
            if (paint.fallback_kind == SULFUR_SVG_PAINT_COLOR) {
                sulfur_graphics_color col = {
                    paint.rgba[0], paint.rgba[1], paint.rgba[2],
                    paint.rgba[3] * paint_opacity,
                };
                st = sulfur_graphics_fill_path(target, f32_c, f32_n, rule, col);
            }
            svg_free_f32_contours(f32_c, f32_bufs, f32_n);
            return st;
        }
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const char *sname = sulfur_svg_node_name(srv);
    if (strcmp(sname, "linearGradient") == 0 || strcmp(sname, "radialGradient") == 0) {
        sulfur_svg_gradient gradient;
        st = svg_build_gradient_desc(ctx->svg, srv, node, style, vw, vh, &gradient);
        if (st == SULFUR_STATUS_SUCCESS && gradient.stop_count == 1U) {
            const float *rgba = gradient.stops[0].rgba;
            sulfur_graphics_color color = {rgba[0], rgba[1], rgba[2], rgba[3] * paint_opacity};
            st = sulfur_graphics_fill_path(target, f32_c, f32_n, rule, color);
        } else if (st == SULFUR_STATUS_SUCCESS && gradient.stop_count > 1U) {
            sulfur_graphics_gradient_stop stops[256];
            for (size_t i = 0U; i < gradient.stop_count; ++i) {
                const float *rgba = gradient.stops[i].rgba;
                stops[i] = (sulfur_graphics_gradient_stop){
                    .color = {rgba[0], rgba[1], rgba[2], rgba[3]},
                    .offset = gradient.stops[i].offset,
                };
            }
            const sulfur_graphics_gradient_description desc = {
                .type = gradient.radial ? SULFUR_GRAPHICS_GRADIENT_RADIAL : SULFUR_GRAPHICS_GRADIENT_LINEAR,
                .spread = (sulfur_graphics_spread_mode)gradient.spread,
                .linear_interpolation = gradient.linear_interpolation,
                .p0 = {gradient.p0[0], gradient.p0[1]},
                .p1 = {gradient.p1[0], gradient.p1[1]},
                .r0 = gradient.r0,
                .r1 = gradient.r1,
                .opacity = paint_opacity,
                .gradient_to_geometry = gradient.gradient_to_geometry,
                .stops = stops,
                .stop_count = gradient.stop_count,
            };
            st = sulfur_graphics_fill_path_gradient(target, f32_c, f32_n, rule, &desc);
        }
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return st;
    }

    if (strcmp(sname, "pattern") == 0) {
        sulfur_graphics_texture *tile_tex = NULL;
        sulfur_mat3d tile_to_geom = sulfur_mat3d_identity();
        float tile_w = 0.0f, tile_h = 0.0f;
        bool valid = false;
        st = svg_render_pattern_tile(ctx, srv, node, style, ctm, vw, vh,
                                     &tile_tex, &tile_to_geom, &tile_w, &tile_h, &valid);
        if (st != SULFUR_STATUS_SUCCESS || !valid) {
            svg_free_f32_contours(f32_c, f32_bufs, f32_n);
            return st;
        }
        const struct sulfur_graphics_recording_info frame = sulfur_graphics_target_recording(target);
        uint32_t fw = sulfur_graphics_scaled_extent(frame.width, frame.scale);
        uint32_t fh = sulfur_graphics_scaled_extent(frame.height, frame.scale);
        sulfur_graphics_target *sil = NULL;
        st = svg_create_temp_offscreen(ctx, fw, fh, &sil);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = sulfur_graphics_begin(sil, frame.width, frame.height, frame.scale);
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_clear(sil, (sulfur_graphics_color){0, 0, 0, 0});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                sulfur_mat4f m = sulfur_transform_2d_to_mat4f(
                    sulfur_mat3d_multiply(
                        sulfur_transform_2d_translation_f64(
                            frame.pane_x, frame.pane_y),
                        ctm));
                st = sulfur_graphics_set_mapping(sil, m);
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_fill_path(
                    sil, f32_c, f32_n, rule,
                    (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
            }
            sulfur_status end_st = sulfur_graphics_target_recording(sil).active ? sulfur_graphics_end(sil) : SULFUR_STATUS_SUCCESS;
            if (st == SULFUR_STATUS_SUCCESS) st = end_st;
            sulfur_graphics_texture *sil_tex = NULL;
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_target_take_texture(sil, &sil_tex);
            }
            sulfur_graphics_target_destroy(sil);
            if (st == SULFUR_STATUS_SUCCESS && sil_tex != NULL) {
                sulfur_mat4f saved_m;
                (void)sulfur_graphics_get_mapping(target, &saved_m);
                (void)sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
                sulfur_mat3d tile_to_pane = sulfur_mat3d_multiply(ctm, tile_to_geom);
                st = sulfur_graphics_draw_pattern_masked(
                    target, -frame.pane_x, -frame.pane_y,
                    (float)frame.width, (float)frame.height,
                    tile_tex, SULFUR_GRAPHICS_FILTER_LINEAR,
                    tile_to_pane, tile_w, tile_h, sil_tex, paint_opacity);
                (void)sulfur_graphics_set_mapping(target, saved_m);
                if (st == SULFUR_STATUS_SUCCESS) {
                    sulfur_graphics_target_defer_texture_destroy(target, sil_tex);
                } else {
                    (void)sulfur_graphics_texture_destroy(sil_tex);
                }
            }
        }
        svg_free_f32_contours(f32_c, f32_bufs, f32_n);
        return st;
    }

    svg_free_f32_contours(f32_c, f32_bufs, f32_n);
    return SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_status svg_draw_marker_instance(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const char *marker_id, double vx, double vy, double angle_rad,
    double stroke_w, sulfur_mat3d shape_ctm, double vw, double vh, bool is_start)
{
    const sulfur_svg_node *mk = sulfur_svg_find_element(ctx->svg, marker_id);
    if (mk == NULL || !sulfur_svg_node_is_svg_ns(mk) ||
        strcmp(sulfur_svg_node_name(mk), "marker") != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = svg_gpu_ref_enter(ctx, mk);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_svg_computed_style mk_style = {0};
    st = sulfur_svg_resolve_node_style(ctx->svg, mk, NULL, NULL, &mk_style);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }

    double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
    const char *munits = sulfur_svg_node_attribute(mk, "markerUnits");
    double unit_scale = (munits != NULL && strcmp(munits, "userSpaceOnUse") == 0)
                            ? 1.0
                            : stroke_w;
    double mw = sulfur_svg_attr_length(mk, "markerWidth", dpi, mk_style.font_size, vw, 3.0) * unit_scale;
    double mh = sulfur_svg_attr_length(mk, "markerHeight", dpi, mk_style.font_size, vh, 3.0) * unit_scale;
    if (mw <= 0.0 || mh <= 0.0) {
        sulfur_svg_style_free(&mk_style);
        svg_gpu_ref_leave(ctx);
        return SULFUR_STATUS_SUCCESS;
    }

    double rot = 0.0;
    const char *orient = sulfur_svg_node_attribute(mk, "orient");
    if (orient != NULL) {
        if (strcmp(orient, "auto") == 0) {
            rot = angle_rad;
        } else if (strcmp(orient, "auto-start-reverse") == 0) {
            rot = is_start ? angle_rad + SULFUR_MATH_PI_F64 : angle_rad;
        } else {
            double deg = 0.0;
            const char *end = NULL;
            if (sulfur_svg_parse_number(orient, &deg, &end)) {
                rot = (end != NULL && strncmp(end, "rad", 3U) == 0)
                          ? deg
                          : sulfur_math_deg_to_rad_f64(deg);
            }
        }
    }

    sulfur_mat3d m = sulfur_mat3d_multiply(
        shape_ctm,
        sulfur_mat3d_multiply(sulfur_transform_2d_translation_f64(vx, vy),
                         sulfur_transform_2d_rotation_f64(rot)));
    double cvw = mw, cvh = mh;
    sulfur_svg_rect vb;
    if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(mk, "viewBox"), &vb)) {
        double ref_x = sulfur_svg_attr_length(mk, "refX", dpi, mk_style.font_size, vb.width, 0.0);
        double ref_y = sulfur_svg_attr_length(mk, "refY", dpi, mk_style.font_size, vb.height, 0.0);
        sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
            sulfur_svg_node_attribute(mk, "preserveAspectRatio"));
        sulfur_mat3d vbm = sulfur_svg_viewbox_transform(
            (sulfur_svg_rect){0.0, 0.0, mw, mh}, vb, asp);
        sulfur_vec2d rpt = sulfur_transform_2d_point_f64(vbm, (sulfur_vec2d){ref_x, ref_y});
        m = sulfur_mat3d_multiply(
            m, sulfur_mat3d_multiply(sulfur_transform_2d_translation_f64(-rpt.x, -rpt.y), vbm));
        cvw = vb.width;
        cvh = vb.height;
    } else {
        double ref_x = sulfur_svg_attr_length(mk, "refX", dpi, mk_style.font_size, vw, 0.0) * unit_scale;
        double ref_y = sulfur_svg_attr_length(mk, "refY", dpi, mk_style.font_size, vh, 0.0) * unit_scale;
        m = sulfur_mat3d_multiply(
            m, sulfur_mat3d_multiply(sulfur_transform_2d_translation_f64(-ref_x, -ref_y),
                                sulfur_transform_2d_scale_f64(unit_scale, unit_scale)));
    }

    for (const sulfur_svg_node *ch = sulfur_svg_node_children(mk);
         ch != NULL && st == SULFUR_STATUS_SUCCESS;
         ch = sulfur_svg_node_next(ch)) {
        st = svg_draw_node(ctx, target, ch, &mk_style, NULL, m, cvw, cvh, false);
    }
    sulfur_svg_style_free(&mk_style);
    svg_gpu_ref_leave(ctx);
    return st;
}

static sulfur_status svg_emit_markers(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_computed_style *style,
    const sulfur_contour_f64 *flat, size_t flat_n,
    double stroke_w, sulfur_mat3d ctm, double vw, double vh)
{
    if (style->marker_start_id[0] == '\0' &&
        style->marker_mid_id[0] == '\0' &&
        style->marker_end_id[0] == '\0') {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status st = SULFUR_STATUS_SUCCESS;
    for (size_t c = 0U; c < flat_n && st == SULFUR_STATUS_SUCCESS; ++c) {
        const sulfur_contour_f64 *cnt = &flat[c];
        if (cnt->count == 0U) {
            continue;
        }
        size_t vcount = cnt->count;
        for (size_t i = 0U; i < vcount && st == SULFUR_STATUS_SUCCESS; ++i) {
            bool is_first = (c == 0U && i == 0U);
            bool is_last = (c + 1U == flat_n && i + 1U == vcount && !cnt->closed);
            const char *mid = NULL;
            if (is_first && style->marker_start_id[0] != '\0') {
                mid = style->marker_start_id;
            } else if (is_last && style->marker_end_id[0] != '\0') {
                mid = style->marker_end_id;
            } else if (!is_first && !is_last && style->marker_mid_id[0] != '\0') {
                mid = style->marker_mid_id;
            }
            if (mid == NULL) {
                continue;
            }
            sulfur_vec2d in_dir = {0.0, 0.0};
            sulfur_vec2d out_dir = {0.0, 0.0};
            if (i > 0U) {
                in_dir = sulfur_vec2d_sub(cnt->points[i], cnt->points[i - 1U]);
                (void)sulfur_vec2d_normalize(in_dir, &in_dir);
            } else if (cnt->closed && vcount > 1U) {
                in_dir = sulfur_vec2d_sub(cnt->points[0], cnt->points[vcount - 1U]);
                (void)sulfur_vec2d_normalize(in_dir, &in_dir);
            }
            if (i + 1U < vcount) {
                out_dir = sulfur_vec2d_sub(cnt->points[i + 1U], cnt->points[i]);
                (void)sulfur_vec2d_normalize(out_dir, &out_dir);
            } else if (cnt->closed && vcount > 1U) {
                out_dir = sulfur_vec2d_sub(cnt->points[0], cnt->points[vcount - 1U]);
                (void)sulfur_vec2d_normalize(out_dir, &out_dir);
            }
            sulfur_vec2d bis = sulfur_vec2d_add(in_dir, out_dir);
            double ang = (bis.x != 0.0 || bis.y != 0.0) ? atan2(bis.y, bis.x) : 0.0;
            st = svg_draw_marker_instance(ctx, target, mid,
                                          cnt->points[i].x, cnt->points[i].y,
                                          ang, stroke_w, ctm, vw, vh, is_first);
        }
        if (st == SULFUR_STATUS_SUCCESS && cnt->closed && c + 1U == flat_n &&
            style->marker_end_id[0] != '\0' && vcount >= 2U) {
            sulfur_vec2d d0 = sulfur_vec2d_sub(cnt->points[0], cnt->points[vcount - 1U]);
            sulfur_vec2d d1 = sulfur_vec2d_sub(cnt->points[1], cnt->points[0]);
            (void)sulfur_vec2d_normalize(d0, &d0);
            (void)sulfur_vec2d_normalize(d1, &d1);
            sulfur_vec2d bis = sulfur_vec2d_add(d0, d1);
            double ang = (bis.x != 0.0 || bis.y != 0.0) ? atan2(bis.y, bis.x) : 0.0;
            st = svg_draw_marker_instance(ctx, target, style->marker_end_id,
                                          cnt->points[0].x, cnt->points[0].y,
                                          ang, stroke_w, ctm, vw, vh, false);
        }
    }
    return st;
}

static char *svg_normalize_text_slice(const char *raw, size_t len,
                                      bool preserve_space, bool *prev_was_space)
{
    char *out = malloc(len + 1U);
    if (out == NULL) {
        return NULL;
    }
    size_t w = 0U;
    for (size_t i = 0U; i < len; ++i) {
        char c = raw[i];
        if (preserve_space) {
            out[w++] = (c == '\t' || c == '\r' || c == '\n') ? ' ' : c;
        } else {
            if (svg_ws(c)) {
                if (!*prev_was_space) {
                    out[w++] = ' ';
                    *prev_was_space = true;
                }
            } else {
                out[w++] = c;
                *prev_was_space = false;
            }
        }
    }
    out[w] = '\0';
    return out;
}

static sulfur_status svg_draw_text_piece(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    sulfur_graphics_font *font, const char *str,
    const sulfur_svg_node *style_node, const sulfur_svg_computed_style *style,
    sulfur_mat3d ctm, double vw, double vh,
    double draw_x, double draw_y)
{
    sulfur_contour_f64 *contours = NULL;
    size_t c_count = 0U;
    sulfur_status st = sulfur_graphics_font_text_contours(
        font, str, (float)draw_x, (float)draw_y, (float)style->font_size,
        &contours, &c_count, NULL);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    if (!style->visibility_hidden && c_count > 0U) {
        st = svg_paint_contours(ctx, target, style_node, style, ctm, vw, vh,
                                style->fill, style->fill_opacity,
                                contours, c_count, SULFUR_GRAPHICS_FILL_NONZERO);
        double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
        double diag = sulfur_svg_viewport_diag(vw, vh);
        double sw = sulfur_svg_resolve_length(style->stroke_width, dpi, style->font_size, diag);
        if (st == SULFUR_STATUS_SUCCESS && style->stroke.kind != SULFUR_SVG_PAINT_NONE &&
            style->stroke_opacity > 0.0f && sw > 0.0) {
            sulfur_stroke_style_f64 sdesc = {
                .width = sw,
                .miter_limit = style->stroke_miterlimit,
                .cap = style->stroke_linecap,
                .join = style->stroke_linejoin,
                .tolerance = 0.25 / svg_ctm_max_scale(ctm),
            };
            sulfur_contour_f64 *stroked = NULL;
            size_t stroked_n = 0U;
            st = sulfur_stroke_expand_contours_f64(
                contours, c_count, &sdesc, &stroked, &stroked_n, 262144U);
            if (st == SULFUR_STATUS_SUCCESS && stroked_n > 0U) {
                st = svg_paint_contours(ctx, target, style_node, style, ctm, vw, vh,
                                        style->stroke, style->stroke_opacity,
                                        stroked, stroked_n, SULFUR_GRAPHICS_FILL_NONZERO);
            }
            sulfur_contours_free_f64(stroked, stroked_n);
        }
    }

    sulfur_contours_free_f64(contours, c_count);
    return st;
}

typedef struct svg_text_run {
    char *text;
    const sulfur_svg_node *node;
    sulfur_svg_computed_style style;
    sulfur_mat3d transform;
    double x;
    double y;
    bool preserve_space;
} svg_text_run;

typedef struct svg_text_layout {
    svg_text_run *runs;
    size_t count;
    size_t capacity;
    size_t chunk_start;
    double chunk_x;
    int chunk_anchor;
    double x;
    double y;
    bool prev_space;
} svg_text_layout;

static sulfur_status svg_finish_text_chunk(svg_text_layout *layout, sulfur_graphics_font *font)
{
    for (size_t i = layout->count; i > layout->chunk_start;) {
        svg_text_run *run = &layout->runs[--i];
        size_t len = strlen(run->text);
        if (len == 0U) {
            continue;
        }
        if (!run->preserve_space && run->text[len - 1U] == ' ') {
            float width = 0.0f;
            sulfur_status st = sulfur_graphics_font_measure(font, " ",
                (float)run->style.font_size, &width);
            if (st != SULFUR_STATUS_SUCCESS) {
                return st;
            }
            run->text[--len] = '\0';
            layout->x -= width;
        }
        if (len != 0U) {
            break;
        }
    }
    double advance = layout->x - layout->chunk_x;
    double shift = layout->chunk_anchor == 1 ? advance * 0.5 :
                   layout->chunk_anchor == 2 ? advance : 0.0;
    for (size_t i = layout->chunk_start; i < layout->count; ++i) {
        layout->runs[i].x -= shift;
    }
    layout->chunk_start = layout->count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_append_text_run(svg_text_layout *layout,
    sulfur_graphics_font *font, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *style, sulfur_mat3d transform,
    const char *text, size_t length, bool preserve_space)
{
    char *normalized = svg_normalize_text_slice(text, length, preserve_space, &layout->prev_space);
    if (normalized == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t normalized_length = strlen(normalized);
    if (normalized_length == 0U) {
        free(normalized);
        return SULFUR_STATUS_SUCCESS;
    }
    layout->prev_space = normalized[normalized_length - 1U] == ' ';
    float width = 0.0f;
    sulfur_status st = sulfur_graphics_font_measure(font, normalized, (float)style->font_size, &width);
    if (st != SULFUR_STATUS_SUCCESS) {
        free(normalized);
        return st;
    }
    if (layout->count == layout->capacity) {
        if (layout->capacity > SIZE_MAX / sizeof(*layout->runs) / 2U) {
            free(normalized);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        size_t capacity = layout->capacity == 0U ? 8U : layout->capacity * 2U;
        svg_text_run *runs = realloc(layout->runs, capacity * sizeof(*runs));
        if (runs == NULL) {
            free(normalized);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        layout->runs = runs;
        layout->capacity = capacity;
    }
    svg_text_run run = {
        .text = normalized, .node = node, .transform = transform,
        .x = layout->x, .y = layout->y, .preserve_space = preserve_space,
    };
    st = sulfur_svg_style_clone(style, &run.style);
    if (st != SULFUR_STATUS_SUCCESS) {
        free(normalized);
        return st;
    }
    layout->runs[layout->count++] = run;
    layout->x += width;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_walk_text_node(
    svg_gpu_ctx *ctx, sulfur_graphics_font *font, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *style, sulfur_mat3d ctm, double vw, double vh,
    bool preserve_space, bool root, svg_text_layout *layout)
{
    const char *xml_space = sulfur_svg_node_attribute(node, "http://www.w3.org/XML/1998/namespace|space");
    if (xml_space != NULL) {
        preserve_space = strcmp(xml_space, "preserve") == 0;
    }
    const char *x = sulfur_svg_node_attribute(node, "x");
    const char *y = sulfur_svg_node_attribute(node, "y");
    bool starts_chunk = root || x != NULL || y != NULL;
    if (starts_chunk) {
        sulfur_status st = svg_finish_text_chunk(layout, font);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        layout->prev_space = true;
        layout->chunk_anchor = style->text_anchor;
    }
    if (sulfur_svg_attr_has(node, "rotate") || sulfur_svg_attr_has(node, "textLength") ||
        sulfur_svg_attr_has(node, "lengthAdjust")) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *positions[] = {
        x, y, sulfur_svg_node_attribute(node, "dx"), sulfur_svg_node_attribute(node, "dy"),
    };
    double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
    for (size_t i = 0U; i < sizeof(positions) / sizeof(positions[0]); ++i) {
        if (positions[i] == NULL) {
            continue;
        }
        sulfur_svg_length length;
        if (!sulfur_svg_parse_length(positions[i], true, &length)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        double *pen = i % 2U == 0U ? &layout->x : &layout->y;
        double resolved = sulfur_svg_resolve_length(length, dpi, style->font_size,
                                                    i % 2U == 0U ? vw : vh);
        *pen = i < 2U ? resolved : *pen + resolved;
    }
    if (starts_chunk) {
        layout->chunk_x = layout->x;
    }

    const char *text = sulfur_svg_node_text(node);
    size_t length = sulfur_svg_node_text_length(node);
    size_t cursor = 0U;
    sulfur_status st = SULFUR_STATUS_SUCCESS;
    for (const sulfur_svg_node *ch = sulfur_svg_node_children(node);
         ch != NULL && st == SULFUR_STATUS_SUCCESS; ch = sulfur_svg_node_next(ch)) {
        size_t split = sulfur_svg_node_text_offset_before(ch);
        if (text != NULL && split > cursor && split <= length) {
            st = svg_append_text_run(layout, font, node, style, ctm,
                                     text + cursor, split - cursor, preserve_space);
            cursor = split;
        }
        if (st == SULFUR_STATUS_SUCCESS && sulfur_svg_node_is_svg_ns(ch)) {
            if (strcmp(sulfur_svg_node_name(ch), "textPath") == 0) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            if (strcmp(sulfur_svg_node_name(ch), "tspan") != 0) {
                continue;
            }
            sulfur_svg_computed_style span_style = {0};
            st = sulfur_svg_resolve_node_style(ctx->svg, ch, style, NULL, &span_style);
            if (st == SULFUR_STATUS_SUCCESS && !span_style.display_none) {
                sulfur_mat3d local = sulfur_mat3d_identity();
                st = sulfur_svg_node_local_transform(ch, &span_style, &local);
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = svg_walk_text_node(ctx, font, ch, &span_style,
                        sulfur_mat3d_multiply(ctm, local), vw, vh, preserve_space, false, layout);
                }
            }
            sulfur_svg_style_free(&span_style);
        }
    }
    if (st == SULFUR_STATUS_SUCCESS && text != NULL && length > cursor) {
        st = svg_append_text_run(layout, font, node, style, ctm,
                                 text + cursor, length - cursor, preserve_space);
    }
    return st;
}

static sulfur_status svg_draw_node_inner(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_node *node,
    const sulfur_svg_computed_style *style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_mat3d m, double vw, double vh)
{
    const char *tag = sulfur_svg_node_name(node);
    double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
    sulfur_status st = SULFUR_STATUS_SUCCESS;

    if (strcmp(tag, "use") == 0) {
        const char *href = sulfur_svg_node_href(node);
        if (href == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (href[0] != '#') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_svg_node *ref = sulfur_svg_find_element(ctx->svg, href + 1);
        if (ref == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        st = svg_gpu_ref_enter(ctx, ref);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        double ux = sulfur_svg_attr_length(node, "x", dpi, style->font_size, vw, 0.0);
        double uy = sulfur_svg_attr_length(node, "y", dpi, style->font_size, vh, 0.0);
        sulfur_mat3d use_m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(ux, uy));
        const char *rtag = sulfur_svg_node_name(ref);
        if (strcmp(rtag, "symbol") == 0 || strcmp(rtag, "svg") == 0) {
            double uw = sulfur_svg_attr_has(node, "width")
                            ? sulfur_svg_attr_length(node, "width", dpi, style->font_size, vw, vw)
                            : sulfur_svg_attr_length(ref, "width", dpi, style->font_size, vw, vw);
            double uh = sulfur_svg_attr_has(node, "height")
                            ? sulfur_svg_attr_length(node, "height", dpi, style->font_size, vh, vh)
                            : sulfur_svg_attr_length(ref, "height", dpi, style->font_size, vh, vh);
            if (uw > 0.0 && uh > 0.0) {
                double cvw = uw, cvh = uh;
                sulfur_svg_rect vb;
                if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(ref, "viewBox"), &vb)) {
                    sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                        sulfur_svg_node_attribute(ref, "preserveAspectRatio"));
                    use_m = sulfur_mat3d_multiply(
                        use_m, sulfur_svg_viewbox_transform(
                                   (sulfur_svg_rect){0.0, 0.0, uw, uh}, vb, asp));
                    cvw = vb.width;
                    cvh = vb.height;
                }
                for (const sulfur_svg_node *ch = sulfur_svg_node_children(ref);
                     ch != NULL && st == SULFUR_STATUS_SUCCESS;
                     ch = sulfur_svg_node_next(ch)) {
                    st = svg_draw_node(ctx, target, ch, style, node, use_m, cvw, cvh, false);
                }
            }
        } else {
            st = svg_draw_node(ctx, target, ref, style, node, use_m, vw, vh, true);
        }
        svg_gpu_ref_leave(ctx);
        return st;
    }

    if (strcmp(tag, "svg") == 0 || strcmp(tag, "g") == 0 ||
        strcmp(tag, "a") == 0 || strcmp(tag, "symbol") == 0) {
        double sub_vw = vw;
        double sub_vh = vh;
        bool pushed_vp_clip = false;
        if (strcmp(tag, "svg") == 0 && sulfur_svg_node_parent(node) != NULL) {
            double sx = sulfur_svg_attr_length(node, "x", dpi, style->font_size, vw, 0.0);
            double sy = sulfur_svg_attr_length(node, "y", dpi, style->font_size, vh, 0.0);
            double sw = sulfur_svg_attr_length(node, "width", dpi, style->font_size, vw, vw);
            double sh = sulfur_svg_attr_length(node, "height", dpi, style->font_size, vh, vh);
            if (sw <= 0.0 || sh <= 0.0) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (style->overflow_hidden) {
                const float vp_pts[8] = {
                    (float)sx, (float)sy, (float)(sx + sw), (float)sy,
                    (float)(sx + sw), (float)(sy + sh), (float)sx, (float)(sy + sh),
                };
                sulfur_graphics_path_contour vp_c = {.points = vp_pts, .point_count = 4U};
                (void)sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(m));
                st = sulfur_graphics_push_clip_path(
                    target, &vp_c, 1U, SULFUR_GRAPHICS_FILL_NONZERO);
                if (st != SULFUR_STATUS_SUCCESS) {
                    return st;
                }
                pushed_vp_clip = true;
            }
            sulfur_svg_rect vb;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(node, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(node, "preserveAspectRatio"));
                m = sulfur_mat3d_multiply(
                    m, sulfur_svg_viewbox_transform(
                           (sulfur_svg_rect){sx, sy, sw, sh}, vb, asp));
                sub_vw = vb.width;
                sub_vh = vb.height;
            } else {
                m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(sx, sy));
                sub_vw = sw;
                sub_vh = sh;
            }
        }
        for (const sulfur_svg_node *ch = sulfur_svg_node_children(node);
             ch != NULL && st == SULFUR_STATUS_SUCCESS;
             ch = sulfur_svg_node_next(ch)) {
            st = svg_draw_node(ctx, target, ch, style, selector_parent_override,
                               m, sub_vw, sub_vh, false);
        }
        if (pushed_vp_clip) {
            (void)sulfur_graphics_pop_clip_path(target);
        }
        return st;
    }

    if (style->visibility_hidden) {
        return SULFUR_STATUS_SUCCESS;
    }

    if (strcmp(tag, "text") == 0) {
        sulfur_graphics_font *font = NULL;
        st = svg_get_font(ctx, &font);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        svg_text_layout layout = {.prev_space = true};
        st = svg_walk_text_node(ctx, font, node, style, m, vw, vh, false, true, &layout);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_finish_text_chunk(&layout, font);
        }
        for (size_t i = 0U; i < layout.count; ++i) {
            svg_text_run *run = &layout.runs[i];
            if (st == SULFUR_STATUS_SUCCESS && run->text[0] != '\0') {
                st = svg_draw_text_piece(ctx, target, font, run->text, run->node, &run->style,
                                         run->transform, vw, vh, run->x, run->y);
            }
            sulfur_svg_style_free(&run->style);
            free(run->text);
        }
        free(layout.runs);
        return st;
    }

    if (strcmp(tag, "image") == 0) {
        const char *href = sulfur_svg_node_href(node);
        if (href == NULL || href[0] == '\0') {
            return SULFUR_STATUS_SUCCESS;
        }
        double ix = sulfur_svg_attr_length(node, "x", dpi, style->font_size, vw, 0.0);
        double iy = sulfur_svg_attr_length(node, "y", dpi, style->font_size, vh, 0.0);
        double iw = sulfur_svg_attr_length(node, "width", dpi, style->font_size, vw, 0.0);
        double ih = sulfur_svg_attr_length(node, "height", dpi, style->font_size, vh, 0.0);
        if (iw <= 0.0 || ih <= 0.0) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
            sulfur_svg_node_attribute(node, "preserveAspectRatio"));
        const sulfur_svg_rect image_viewport = {ix, iy, iw, ih};

        const sulfur_svg_configuration *cfg = sulfur_svg_get_config(ctx->svg);
        const char *source = svg_source_location(ctx->svg);
        char media[64] = {0};
        sulfur_asset_resource resource = {0};
        sulfur_asset_location identity = {0};
        if (ctx->remaining_image_bytes == 0U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const bool embedded = strncasecmp(href, "data:", 5U) == 0;
        if (embedded) {
            st = sulfur_asset_data_uri_decode(href, ctx->remaining_image_bytes, media, &resource);
        } else if (source != NULL || asset_location_available(href)) {
            st = sulfur_asset_resolve(source, href, ctx->remaining_image_bytes, NULL, &resource, &identity);
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        const unsigned char *raw = resource.data;
        const size_t raw_len = resource.size;
        ctx->remaining_image_bytes -= raw_len;
        size_t first = raw_len >= 3 && memcmp(raw, "\xef\xbb\xbf", 3) == 0 ? 3 : 0;
        while (first < raw_len && isspace(raw[first])) {
            ++first;
        }
        if (strcmp(media, "image/svg+xml") == 0 || (!embedded && first < raw_len && raw[first] == '<')) {
            size_t remaining_retained = ctx->max_retained_image_bytes - ctx->retained_image_bytes;
            if (ctx->nested_svg_image_depth >= 8U || remaining_retained == 0U ||
                ctx->ref_expansions >= 4096U) {
                sulfur_asset_resource_release(&resource);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_svg *sub_svg = NULL;
            sulfur_svg_configuration sub_cfg = *cfg;
            sub_cfg.max_retained_bytes = remaining_retained;
            st = svg_load_memory_from(raw, raw_len, identity.effective != NULL ? identity.effective : source, &sub_cfg, &sub_svg);
            sulfur_asset_resource_release(&resource);
            if (st != SULFUR_STATUS_SUCCESS) {
                return st;
            }
            ++ctx->nested_svg_image_depth;
            ++ctx->ref_expansions;
            size_t retained = sulfur_svg_retained_xml_bytes(sub_svg);
            ctx->retained_image_bytes += retained;
            const sulfur_svg *parent_svg = ctx->svg;
            size_t parent_pattern_count = ctx->pattern_cache_count;
            ctx->svg = sub_svg;
            sulfur_mat4f saved_map;
            (void)sulfur_graphics_get_mapping(target, &saved_map);
            bool clipped = false;
            if (style->overflow_hidden) {
                const float points[] = {
                    (float)ix, (float)iy, (float)(ix + iw), (float)iy,
                    (float)(ix + iw), (float)(iy + ih), (float)ix, (float)(iy + ih),
                };
                const sulfur_graphics_path_contour contour = {.points = points, .point_count = 4U};
                (void)sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(m));
                st = sulfur_graphics_push_clip_path(target, &contour, 1U, SULFUR_GRAPHICS_FILL_NONZERO);
                clipped = st == SULFUR_STATUS_SUCCESS;
            }
            sulfur_svg_information image_info;
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_svg_get_information(sub_svg, &image_info);
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                sulfur_svg_rect viewport = image_viewport;
                sulfur_mat3d mapping = m;
                if (image_info.has_aspect_ratio && !asp.defer) {
                    double width = image_info.has_intrinsic_pixels
                        ? image_info.intrinsic_pixel_width : image_info.viewbox.width;
                    double height = image_info.has_intrinsic_pixels
                        ? image_info.intrinsic_pixel_height : image_info.viewbox.height;
                    viewport = (sulfur_svg_rect){0.0, 0.0, width, height};
                    mapping = sulfur_mat3d_multiply(m, sulfur_svg_viewbox_transform(
                        image_viewport, viewport, asp));
                }
                (void)sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(mapping));
                st = svg_draw_document(ctx, target, NULL, (float)viewport.x, (float)viewport.y,
                                       (float)viewport.width, (float)viewport.height);
            }
            if (clipped) {
                (void)sulfur_graphics_pop_clip_path(target);
            }
            (void)sulfur_graphics_set_mapping(target, saved_map);
            ctx->svg = parent_svg;
            ctx->pattern_cache_count = parent_pattern_count;
            ctx->retained_image_bytes -= retained;
            --ctx->nested_svg_image_depth;
            sulfur_svg_destroy(sub_svg);
            return st;
        }

        sulfur_image *decoded = NULL;
        uint64_t max_pixels = cfg->max_output_bytes / 4U;
        if (max_pixels > cfg->max_output_pixels) {
            max_pixels = cfg->max_output_pixels;
        }
        st = max_pixels == 0U ? SULFUR_STATUS_INVALID_RANGE
                             : sulfur_image_decode_memory(raw, raw_len,
                                                          cfg->max_output_dimension,
                                                          max_pixels, &decoded);
        sulfur_asset_resource_release(&resource);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        sulfur_image_information im_info = {0};
        const uint8_t *im_px = NULL;
        (void)sulfur_image_get_information(decoded, &im_info);
        st = sulfur_image_get_pixels(decoded, &im_px);
        if (st == SULFUR_STATUS_SUCCESS) st = sulfur_svg_validate_output(ctx->svg, im_info.width, im_info.height);
        sulfur_graphics_texture *im_tex = NULL;
        if (st == SULFUR_STATUS_SUCCESS) {
            st = sulfur_graphics_texture_create_budgeted(
                ctx->graphics, im_info.width, im_info.height, im_px, true, ctx->gpu_budget, &im_tex);
        }
        sulfur_image_destroy(decoded);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }

        sulfur_mat3d vb_m = sulfur_svg_viewbox_transform(
            image_viewport,
            (sulfur_svg_rect){0.0, 0.0, (double)im_info.width, (double)im_info.height},
            asp);
        bool pushed_slice_clip = false;
        if (asp.slice && style->overflow_hidden) {
            const float vp_pts[8] = {
                (float)ix, (float)iy, (float)(ix + iw), (float)iy,
                (float)(ix + iw), (float)(iy + ih), (float)ix, (float)(iy + ih),
            };
            sulfur_graphics_path_contour vp_c = {.points = vp_pts, .point_count = 4U};
            (void)sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(m));
            st = sulfur_graphics_push_clip_path(target, &vp_c, 1U, SULFUR_GRAPHICS_FILL_NONZERO);
            if (st != SULFUR_STATUS_SUCCESS) {
                (void)sulfur_graphics_texture_destroy(im_tex);
                return st;
            }
            pushed_slice_clip = true;
        }

        sulfur_mat3d full_im = sulfur_mat3d_multiply(m, vb_m);
        if (fabs(full_im.m[1]) < 1e-6 && fabs(full_im.m[3]) < 1e-6 &&
            full_im.m[0] > 0.0 && full_im.m[4] > 0.0) {
            (void)sulfur_graphics_set_mapping(target, sulfur_transform_2d_to_mat4f(full_im));
            st = sulfur_graphics_draw_masked(
                target, 0.0f, 0.0f, (float)im_info.width, (float)im_info.height,
                im_tex, SULFUR_GRAPHICS_FILTER_LINEAR,
                NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
                SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
        } else {
            const float qpos[8] = {
                0.0f, 0.0f, (float)im_info.width, 0.0f,
                (float)im_info.width, (float)im_info.height, 0.0f, (float)im_info.height,
            };
            const float quv[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
            const uint32_t qidx[6] = {0U, 1U, 2U, 0U, 2U, 3U};
            sulfur_graphics_geometry_description qdesc = {
                .positions = qpos, .position_components = 2U, .vertex_count = 4U,
                .texcoords = quv, .indices = qidx, .index_count = 6U,
                .topology = SULFUR_GRAPHICS_TRIANGLES,
            };
            const struct sulfur_graphics_recording_info frame = sulfur_graphics_target_recording(target);
            uint32_t fw = sulfur_graphics_scaled_extent(frame.width, frame.scale);
            uint32_t fh = sulfur_graphics_scaled_extent(frame.height, frame.scale);
            sulfur_graphics_target *rot_t = NULL;
            sulfur_graphics_geometry *quad = NULL;
            st = sulfur_graphics_geometry_create_budgeted(
                ctx->graphics, &qdesc, ctx->gpu_budget, &quad);
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_create_temp_offscreen(ctx, fw, fh, &rot_t);
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_graphics_begin(rot_t, frame.width, frame.height, frame.scale);
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_clear(rot_t, (sulfur_graphics_color){0, 0, 0, 0});
                }
                if (st == SULFUR_STATUS_SUCCESS) {
                    sulfur_mat3d pane_m = sulfur_mat3d_multiply(
                        sulfur_transform_2d_translation_f64(
                            frame.pane_x, frame.pane_y),
                        full_im);
                    (void)sulfur_graphics_set_mapping(rot_t, sulfur_transform_2d_to_mat4f(pane_m));
                    st = sulfur_graphics_draw_textured(
                        rot_t, quad, im_tex, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                        (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
                }
                sulfur_status end_st = sulfur_graphics_target_recording(rot_t).active ? sulfur_graphics_end(rot_t) : SULFUR_STATUS_SUCCESS;
                if (st == SULFUR_STATUS_SUCCESS) st = end_st;
                sulfur_graphics_texture *rot_tex = NULL;
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_graphics_target_take_texture(rot_t, &rot_tex);
                }
                sulfur_graphics_target_destroy(rot_t);
                if (st == SULFUR_STATUS_SUCCESS && rot_tex != NULL) {
                    (void)sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
                    st = sulfur_graphics_draw_masked(
                        target, -frame.pane_x, -frame.pane_y,
                        (float)frame.width, (float)frame.height,
                        rot_tex, SULFUR_GRAPHICS_FILTER_NEAREST,
                        NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
                        SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
                    if (st == SULFUR_STATUS_SUCCESS) {
                        sulfur_graphics_target_defer_texture_destroy(target, rot_tex);
                    } else {
                        (void)sulfur_graphics_texture_destroy(rot_tex);
                    }
                }
            }
            if (quad != NULL) {
                (void)sulfur_graphics_geometry_destroy(quad);
            }
        }
        if (pushed_slice_clip) {
            (void)sulfur_graphics_pop_clip_path(target);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_target_defer_texture_destroy(target, im_tex);
        } else {
            (void)sulfur_graphics_texture_destroy(im_tex);
        }
        return st;
    }

    sulfur_svg_path path = {0};
    bool drawable = false;
    st = sulfur_svg_build_shape_path(ctx->svg, node, style->font_size, vw, vh, &path, &drawable);
    if (st != SULFUR_STATUS_SUCCESS || !drawable) {
        sulfur_svg_path_free(&path);
        return st;
    }

    sulfur_contour_f64 *flat = NULL;
    size_t flat_n = 0U;
    st = sulfur_svg_path_flatten(&path, m, 0.2, &flat, &flat_n);
    if (st == SULFUR_STATUS_SUCCESS && flat_n > 0U) {
        if (strcmp(tag, "line") != 0 && style->fill.kind != SULFUR_SVG_PAINT_NONE &&
            style->fill_opacity > 0.0f) {
            st = svg_paint_contours(
                ctx, target, node, style, m, vw, vh,
                style->fill, style->fill_opacity, flat, flat_n,
                style->fill_rule != 0 ? SULFUR_GRAPHICS_FILL_EVEN_ODD
                                      : SULFUR_GRAPHICS_FILL_NONZERO);
        }

        double diag = sulfur_svg_viewport_diag(vw, vh);
        double sw = sulfur_svg_resolve_length(style->stroke_width, dpi, style->font_size, diag);
        if (st == SULFUR_STATUS_SUCCESS && style->stroke.kind != SULFUR_SVG_PAINT_NONE &&
            style->stroke_opacity > 0.0f && sw > 0.0) {
            double *dashes = NULL;
            if (style->dash_count > 0U) {
                dashes = malloc(style->dash_count * sizeof(*dashes));
                if (dashes == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                } else {
                    for (size_t d = 0U; d < style->dash_count; ++d) {
                        dashes[d] = sulfur_svg_resolve_length(
                            style->dash_array[d], dpi, style->font_size, diag);
                    }
                }
            }
            double dash_off = sulfur_svg_resolve_length(
                style->dash_offset, dpi, style->font_size, diag);

            if (st == SULFUR_STATUS_SUCCESS) {
                if (style->non_scaling_stroke) {
                    sulfur_contour_f64 *pane_flat = calloc(flat_n, sizeof(*pane_flat));
                    if (pane_flat == NULL) {
                        st = SULFUR_STATUS_ALLOCATION_FAILED;
                    } else {
                        for (size_t c = 0U; c < flat_n; ++c) {
                            pane_flat[c].count = flat[c].count;
                            pane_flat[c].closed = flat[c].closed;
                            pane_flat[c].points = malloc(flat[c].count * sizeof(sulfur_vec2d));
                            if (pane_flat[c].points == NULL) {
                                st = SULFUR_STATUS_ALLOCATION_FAILED;
                                break;
                            }
                            for (size_t p = 0U; p < flat[c].count; ++p) {
                                pane_flat[c].points[p] =
                                    sulfur_transform_2d_point_f64(m, flat[c].points[p]);
                            }
                        }
                        sulfur_stroke_style_f64 sdesc = {
                            .width = sw,
                            .miter_limit = style->stroke_miterlimit,
                            .cap = style->stroke_linecap,
                            .join = style->stroke_linejoin,
                            .dash_array = dashes,
                            .dash_count = style->dash_count,
                            .dash_offset = dash_off,
                            .tolerance = 0.25,
                        };
                        sulfur_contour_f64 *stroked = NULL;
                        size_t stroked_n = 0U;
                        if (st == SULFUR_STATUS_SUCCESS) {
                            st = sulfur_stroke_expand_contours_f64(
                                pane_flat, flat_n, &sdesc, &stroked, &stroked_n, 262144U);
                        }
                        if (st == SULFUR_STATUS_SUCCESS && stroked_n > 0U) {
                            sulfur_mat3d stroke_mapping = sulfur_mat3d_identity();
                            if (style->stroke.kind == SULFUR_SVG_PAINT_URL) {
                                sulfur_mat3d inverse;
                                st = sulfur_mat3d_inverse(m, &inverse);
                                if (st == SULFUR_STATUS_SUCCESS) {
                                    for (size_t c = 0U; c < stroked_n; ++c) {
                                        for (size_t p = 0U; p < stroked[c].count; ++p) {
                                            stroked[c].points[p] = sulfur_transform_2d_point_f64(
                                                inverse, stroked[c].points[p]);
                                        }
                                    }
                                    stroke_mapping = m;
                                }
                            }
                            if (st == SULFUR_STATUS_SUCCESS) {
                                st = svg_paint_contours(
                                    ctx, target, node, style, stroke_mapping,
                                    vw, vh, style->stroke, style->stroke_opacity,
                                    stroked, stroked_n, SULFUR_GRAPHICS_FILL_NONZERO);
                            }
                        }
                        sulfur_contours_free_f64(stroked, stroked_n);
                        sulfur_contours_free_f64(pane_flat, flat_n);
                    }
                } else {
                    sulfur_stroke_style_f64 sdesc = {
                        .width = sw,
                        .miter_limit = style->stroke_miterlimit,
                        .cap = style->stroke_linecap,
                        .join = style->stroke_linejoin,
                        .dash_array = dashes,
                        .dash_count = style->dash_count,
                        .dash_offset = dash_off,
                        .tolerance = 0.25 / svg_ctm_max_scale(m),
                    };
                    sulfur_contour_f64 *stroked = NULL;
                    size_t stroked_n = 0U;
                    st = sulfur_stroke_expand_contours_f64(
                        flat, flat_n, &sdesc, &stroked, &stroked_n, 262144U);
                    if (st == SULFUR_STATUS_SUCCESS && stroked_n > 0U) {
                        st = svg_paint_contours(
                            ctx, target, node, style, m, vw, vh,
                            style->stroke, style->stroke_opacity,
                            stroked, stroked_n, SULFUR_GRAPHICS_FILL_NONZERO);
                    }
                    sulfur_contours_free_f64(stroked, stroked_n);
                }
            }
            free(dashes);
        }

        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_emit_markers(ctx, target, style, flat, flat_n,
                                  sw > 0.0 ? sw : 1.0, m, vw, vh);
        }
    }

    sulfur_contours_free_f64(flat, flat_n);
    sulfur_svg_path_free(&path);
    return st;
}

static bool svg_is_skip_tag(const char *tag)
{
    return strcmp(tag, "defs") == 0 || strcmp(tag, "symbol") == 0 ||
           strcmp(tag, "clipPath") == 0 || strcmp(tag, "mask") == 0 ||
           strcmp(tag, "pattern") == 0 || strcmp(tag, "marker") == 0 ||
           strcmp(tag, "filter") == 0 || strcmp(tag, "linearGradient") == 0 ||
           strcmp(tag, "radialGradient") == 0 || strcmp(tag, "style") == 0 ||
           strcmp(tag, "title") == 0 || strcmp(tag, "desc") == 0 ||
           strcmp(tag, "metadata") == 0 || strcmp(tag, "foreignObject") == 0;
}

static sulfur_status svg_render_mask_texture(
    svg_gpu_ctx *ctx, const char *mask_id,
    const sulfur_svg_node *masked_node,
    const sulfur_svg_computed_style *masked_style,
    sulfur_mat3d masked_ctm_fb, double vw, double vh,
    uint32_t fw, uint32_t fh,
    sulfur_graphics_texture **mask_tex_out,
    sulfur_graphics_mask_mode *mask_mode_out)
{
    const sulfur_svg_node *mk = sulfur_svg_find_element(ctx->svg, mask_id);
    if (mk == NULL || !sulfur_svg_node_is_svg_ns(mk) ||
        strcmp(sulfur_svg_node_name(mk), "mask") != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = svg_gpu_ref_enter(ctx, mk);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_svg_computed_style mk_style = {0};
    st = sulfur_svg_resolve_node_style(ctx->svg, mk, NULL, NULL, &mk_style);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_gpu_ref_leave(ctx);
        return st;
    }

    *mask_mode_out = mk_style.mask_type == 1 ? SULFUR_GRAPHICS_MASK_ALPHA
                                              : SULFUR_GRAPHICS_MASK_LUMINANCE;

    const char *munits = sulfur_svg_node_attribute(mk, "maskUnits");
    const char *cunits = sulfur_svg_node_attribute(mk, "maskContentUnits");
    bool m_obb = (munits == NULL || strcmp(munits, "userSpaceOnUse") != 0);
    bool c_obb = (cunits != NULL && strcmp(cunits, "objectBoundingBox") == 0);

    sulfur_svg_rect bbox = {0.0, 0.0, vw, vh};
    bool has_bbox = true;
    if (m_obb || c_obb) {
        st = sulfur_svg_subtree_local_bbox(
            ctx->svg, masked_node, masked_style, vw, vh, &bbox, &has_bbox);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&mk_style);
            svg_gpu_ref_leave(ctx);
            return st;
        }
    }

    sulfur_graphics_target *mt = NULL;
    st = svg_create_temp_offscreen(ctx, fw, fh, &mt);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&mk_style);
        svg_gpu_ref_leave(ctx);
        return st;
    }
    st = sulfur_graphics_begin(mt, fw, fh, 1U);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_set_orthographic(mt, 0.0f, (float)fw, 0.0f, (float)fh);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_clear(mt, (sulfur_graphics_color){0, 0, 0, 0});
    }

    if (st == SULFUR_STATUS_SUCCESS && has_bbox && bbox.width > 0.0 && bbox.height > 0.0) {
        double dpi = sulfur_svg_get_config(ctx->svg)->dpi;
        double mx, my, mw, mh;
        if (m_obb) {
            const sulfur_svg_node *mchain[1] = {mk};
            mx = bbox.x + svg_grad_coord(mchain, 1U, "x", true, dpi, 16.0, 1.0, -0.1) * bbox.width;
            my = bbox.y + svg_grad_coord(mchain, 1U, "y", true, dpi, 16.0, 1.0, -0.1) * bbox.height;
            mw = svg_grad_coord(mchain, 1U, "width", true, dpi, 16.0, 1.0, 1.2) * bbox.width;
            mh = svg_grad_coord(mchain, 1U, "height", true, dpi, 16.0, 1.0, 1.2) * bbox.height;
        } else {
            mx = sulfur_svg_attr_length(mk, "x", dpi, mk_style.font_size, vw, -0.1 * vw);
            my = sulfur_svg_attr_length(mk, "y", dpi, mk_style.font_size, vh, -0.1 * vh);
            mw = sulfur_svg_attr_length(mk, "width", dpi, mk_style.font_size, vw, 1.2 * vw);
            mh = sulfur_svg_attr_length(mk, "height", dpi, mk_style.font_size, vh, 1.2 * vh);
        }
        if (mw > 0.0 && mh > 0.0) {
            const float mpts[8] = {
                (float)mx, (float)my, (float)(mx + mw), (float)my,
                (float)(mx + mw), (float)(my + mh), (float)mx, (float)(my + mh),
            };
            sulfur_graphics_path_contour mc = {.points = mpts, .point_count = 4U};
            (void)sulfur_graphics_set_mapping(mt, sulfur_transform_2d_to_mat4f(masked_ctm_fb));
            st = sulfur_graphics_push_clip_path(mt, &mc, 1U, SULFUR_GRAPHICS_FILL_NONZERO);
            sulfur_mat3d content_m = masked_ctm_fb;
            double cvw = vw, cvh = vh;
            if (c_obb) {
                content_m = sulfur_mat3d_multiply(
                    content_m, sulfur_transform_2d_matrix_f64(
                                   bbox.width, 0.0, 0.0, bbox.height, bbox.x, bbox.y));
                cvw = 1.0;
                cvh = 1.0;
            }
            for (const sulfur_svg_node *ch = sulfur_svg_node_children(mk);
                 ch != NULL && st == SULFUR_STATUS_SUCCESS;
                 ch = sulfur_svg_node_next(ch)) {
                st = svg_draw_node(ctx, mt, ch, &mk_style, NULL, content_m, cvw, cvh, false);
            }
            (void)sulfur_graphics_pop_clip_path(mt);
        }
    }

    sulfur_status end_st = sulfur_graphics_target_recording(mt).active ? sulfur_graphics_end(mt) : SULFUR_STATUS_SUCCESS;
    if (st == SULFUR_STATUS_SUCCESS) st = end_st;
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_target_take_texture(mt, mask_tex_out);
    }
    sulfur_graphics_target_destroy(mt);
    sulfur_svg_style_free(&mk_style);
    svg_gpu_ref_leave(ctx);
    return st;
}

static sulfur_status svg_draw_node(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_mat3d ctm, double vw, double vh, bool is_direct_target)
{
    if (node == NULL || !sulfur_svg_node_is_svg_ns(node)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (ctx->remaining_node_visits == 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    --ctx->remaining_node_visits;
    const char *tag = sulfur_svg_node_name(node);
    if (!is_direct_target && svg_is_skip_tag(tag)) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_computed_style style = {0};
    sulfur_status st = sulfur_svg_resolve_node_style(
        ctx->svg, node, parent_style, selector_parent_override, &style);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    if (style.display_none || style.opacity <= 0.0f) {
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_mat3d loc = sulfur_mat3d_identity();
    st = sulfur_svg_node_local_transform(node, &style, &loc);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&style);
        return st;
    }
    sulfur_mat3d m = sulfur_mat3d_multiply(ctm, loc);

    bool is_container = (strcmp(tag, "g") == 0 || strcmp(tag, "svg") == 0 ||
                         strcmp(tag, "use") == 0 || strcmp(tag, "a") == 0 ||
                         strcmp(tag, "symbol") == 0);
    bool has_both_paints = !is_container &&
                           style.fill.kind != SULFUR_SVG_PAINT_NONE &&
                           style.stroke.kind != SULFUR_SVG_PAINT_NONE;
    bool needs_isolation = (style.filter_id[0] != '\0') ||
                           (style.mask_id[0] != '\0') ||
                           (style.opacity < 0.9999f &&
                            (is_container || has_both_paints || strcmp(tag, "image") == 0));

    if (!needs_isolation) {
        if (style.opacity < 0.9999f) {
            style.fill_opacity *= style.opacity;
            style.stroke_opacity *= style.opacity;
            style.opacity = 1.0f;
        }
        uint32_t pushed_clips = 0U;
        if (style.clip_path_id[0] != '\0') {
            st = svg_push_node_clip_path(ctx, target, style.clip_path_id,
                                         node, &style, m, vw, vh, &pushed_clips);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_draw_node_inner(ctx, target, node, &style,
                                     selector_parent_override, m, vw, vh);
        }
        while (pushed_clips-- > 0U) {
            (void)sulfur_graphics_pop_clip_path(target);
        }
        sulfur_svg_style_free(&style);
        return st;
    }

    const struct sulfur_graphics_recording_info frame = sulfur_graphics_target_recording(target);
    uint32_t fw = sulfur_graphics_scaled_extent(frame.width, frame.scale);
    uint32_t fh = sulfur_graphics_scaled_extent(frame.height, frame.scale);
    sulfur_mat3d pane_to_fb = sulfur_mat3d_multiply(
        sulfur_transform_2d_scale_f64((double)frame.scale, (double)frame.scale),
        sulfur_transform_2d_translation_f64(frame.pane_x, frame.pane_y));
    sulfur_mat3d m_fb = sulfur_mat3d_multiply(pane_to_fb, m);

    sulfur_graphics_target *iso_t = NULL;
    st = svg_create_temp_offscreen(ctx, fw, fh, &iso_t);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&style);
        return st;
    }
    st = sulfur_graphics_begin(iso_t, fw, fh, 1U);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_set_orthographic(iso_t, 0.0f, (float)fw, 0.0f, (float)fh);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_clear(iso_t, (sulfur_graphics_color){0, 0, 0, 0});
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = svg_draw_node_inner(ctx, iso_t, node, &style,
                                 selector_parent_override, m_fb, vw, vh);
    }
    sulfur_status end_st = sulfur_graphics_target_recording(iso_t).active ? sulfur_graphics_end(iso_t) : SULFUR_STATUS_SUCCESS;
    if (st == SULFUR_STATUS_SUCCESS) st = end_st;
    sulfur_graphics_texture *content_tex = NULL;
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_graphics_target_take_texture(iso_t, &content_tex);
    }
    sulfur_graphics_target_destroy(iso_t);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&style);
        return st;
    }

    if (style.filter_id[0] != '\0') {
        sulfur_graphics_texture *filtered_tex = NULL;
        st = svg_execute_filter_graph(ctx, style.filter_id, node, &style,
                                      m_fb, vw, vh, fw, fh,
                                      content_tex, &filtered_tex);
        (void)sulfur_graphics_texture_destroy(content_tex);
        content_tex = filtered_tex;
        if (st != SULFUR_STATUS_SUCCESS || content_tex == NULL) {
            sulfur_svg_style_free(&style);
            return st;
        }
    }

    sulfur_graphics_texture *mask_tex = NULL;
    sulfur_graphics_mask_mode mask_mode = SULFUR_GRAPHICS_MASK_LUMINANCE;
    if (st == SULFUR_STATUS_SUCCESS && style.mask_id[0] != '\0') {
        st = svg_render_mask_texture(ctx, style.mask_id, node, &style,
                                     m_fb, vw, vh, fw, fh, &mask_tex, &mask_mode);
    }

    uint32_t pushed_clips = 0U;
    if (st == SULFUR_STATUS_SUCCESS && style.clip_path_id[0] != '\0') {
        st = svg_push_node_clip_path(ctx, target, style.clip_path_id,
                                     node, &style, m, vw, vh, &pushed_clips);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f saved_map;
        (void)sulfur_graphics_get_mapping(target, &saved_map);
        (void)sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
        st = sulfur_graphics_draw_masked(
            target, -frame.pane_x, -frame.pane_y,
            (float)frame.width, (float)frame.height,
            content_tex, SULFUR_GRAPHICS_FILTER_NEAREST,
            mask_tex, SULFUR_GRAPHICS_FILTER_NEAREST,
            mask_mode, style.opacity);
        (void)sulfur_graphics_set_mapping(target, saved_map);
    }
    while (pushed_clips-- > 0U) {
        (void)sulfur_graphics_pop_clip_path(target);
    }

    if (st == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target_defer_texture_destroy(target, content_tex);
        if (mask_tex != NULL) {
            sulfur_graphics_target_defer_texture_destroy(target, mask_tex);
        }
    } else {
        (void)sulfur_graphics_texture_destroy(content_tex);
        if (mask_tex != NULL) {
            (void)sulfur_graphics_texture_destroy(mask_tex);
        }
    }

    sulfur_svg_style_free(&style);
    return st;
}

static sulfur_status svg_draw_document(
    svg_gpu_ctx *ctx, sulfur_graphics_target *target,
    const sulfur_svg_raster_options *options,
    float x, float y, float width, float height)
{
    const sulfur_svg *svg = ctx->svg;
    sulfur_svg_information info = {0};
    sulfur_status status = sulfur_svg_get_information(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_svg_node *selected =
        (options != NULL && options->element_id != NULL)
            ? sulfur_svg_find_element(svg, options->element_id)
            : sulfur_svg_root(svg);
    if (selected == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    sulfur_mat4f mapping;
    status = sulfur_graphics_get_mapping(target, &mapping);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_mat3d caller_m = sulfur_transform_2d_matrix_f64(
        mapping.m[0], mapping.m[4],
        mapping.m[1], mapping.m[5],
        mapping.m[3], mapping.m[7]);

    bool isolated = (options != NULL && options->element_id != NULL &&
                     options->element_mode == SULFUR_SVG_ELEMENT_ISOLATED);

    double vw = info.has_viewbox
                    ? info.viewbox.width
                    : (info.has_intrinsic_pixels ? info.intrinsic_pixel_width : (double)width);
    double vh = info.has_viewbox
                    ? info.viewbox.height
                    : (info.has_intrinsic_pixels ? info.intrinsic_pixel_height : (double)height);
    sulfur_mat3d doc_to_pane = caller_m;
    bool push_root_slice_clip = false;

    if (isolated) {
        sulfur_svg_rect bounds = {0};
        status = sulfur_svg_get_bounds(svg, options->element_id,
                                       SULFUR_SVG_ELEMENT_ISOLATED,
                                       (uint32_t)ceilf(width),
                                       (uint32_t)ceilf(height), &bounds);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (bounds.width <= 0.0 || bounds.height <= 0.0) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        double sx = (double)width / bounds.width;
        double sy = (double)height / bounds.height;
        sulfur_mat3d iso_m = sulfur_transform_2d_matrix_f64(
            sx, 0.0, 0.0, sy,
            (double)x - bounds.x * sx,
            (double)y - bounds.y * sy);
        doc_to_pane = sulfur_mat3d_multiply(caller_m, iso_m);
    } else if (info.has_viewbox || info.has_intrinsic_pixels) {
        sulfur_svg_preserve_aspect asp = options != NULL && options->stretch
            ? (sulfur_svg_preserve_aspect){.none = true}
            : sulfur_svg_parse_aspect(
                  sulfur_svg_node_attribute(sulfur_svg_root(svg), "preserveAspectRatio"));
        sulfur_svg_rect viewbox = info.has_viewbox ? info.viewbox :
            (sulfur_svg_rect){0.0, 0.0, info.intrinsic_pixel_width, info.intrinsic_pixel_height};
        sulfur_mat3d vb_m = sulfur_svg_viewbox_transform(
            (sulfur_svg_rect){x, y, width, height}, viewbox, asp);
        doc_to_pane = sulfur_mat3d_multiply(caller_m, vb_m);
        push_root_slice_clip = asp.slice;
    } else {
        doc_to_pane = sulfur_mat3d_multiply(
            caller_m, sulfur_transform_2d_translation_f64((double)x, (double)y));
    }

    status = sulfur_graphics_push_state(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (options != NULL && options->background_enabled) {
        (void)sulfur_graphics_set_mapping(target, mapping);
        sulfur_graphics_color bg = {
            options->background_rgba[0] / 255.0f,
            options->background_rgba[1] / 255.0f,
            options->background_rgba[2] / 255.0f,
            options->background_rgba[3] / 255.0f,
        };
        status = sulfur_graphics_fill_rect(target, x, y, width, height, bg);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_graphics_discard_state(target);
            return status;
        }
    }

    if (push_root_slice_clip) {
        const float rpts[8] = {
            x, y, x + width, y, x + width, y + height, x, y + height,
        };
        sulfur_graphics_path_contour rc = {.points = rpts, .point_count = 4U};
        (void)sulfur_graphics_set_mapping(target, mapping);
        status = sulfur_graphics_push_clip_path(target, &rc, 1U, SULFUR_GRAPHICS_FILL_NONZERO);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_graphics_discard_state(target);
            return status;
        }
    }

    const sulfur_svg_configuration *cfg = sulfur_svg_get_config(svg);
    uint32_t anc_clips = 0U;
    if (!isolated && selected != sulfur_svg_root(svg)) {
        const sulfur_svg_node *anc_chain[256];
        size_t anc_n = 0U;
        for (const sulfur_svg_node *p = sulfur_svg_node_parent(selected);
             p != NULL && anc_n < 256U; p = sulfur_svg_node_parent(p)) {
            anc_chain[anc_n++] = p;
        }
        for (size_t i = anc_n; i-- > 0U && status == SULFUR_STATUS_SUCCESS;) {
            const sulfur_svg_node *anc = anc_chain[i];
            sulfur_svg_computed_style ast = {0};
            status = sulfur_svg_resolve_node_style(svg, anc, NULL, NULL, &ast);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (ast.display_none) {
                sulfur_svg_style_free(&ast);
                goto finish_draw;
            }
            sulfur_mat3d aloc = sulfur_mat3d_identity();
            status = sulfur_svg_node_local_transform(anc, &ast, &aloc);
            doc_to_pane = sulfur_mat3d_multiply(doc_to_pane, aloc);
            if (status == SULFUR_STATUS_SUCCESS && ast.clip_path_id[0] != '\0') {
                status = svg_push_node_clip_path(ctx, target, ast.clip_path_id,
                                                 anc, &ast, doc_to_pane, vw, vh, &anc_clips);
            }
            if (status == SULFUR_STATUS_SUCCESS &&
                sulfur_svg_node_parent(anc) != NULL &&
                strcmp(sulfur_svg_node_name(anc), "svg") == 0) {
                double dpi = cfg->dpi;
                double sx = sulfur_svg_attr_length(anc, "x", dpi, ast.font_size, vw, 0.0);
                double sy = sulfur_svg_attr_length(anc, "y", dpi, ast.font_size, vh, 0.0);
                double sw = sulfur_svg_attr_length(anc, "width", dpi, ast.font_size, vw, vw);
                double sh = sulfur_svg_attr_length(anc, "height", dpi, ast.font_size, vh, vh);
                sulfur_svg_rect vb;
                if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(anc, "viewBox"), &vb)) {
                    sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                        sulfur_svg_node_attribute(anc, "preserveAspectRatio"));
                    doc_to_pane = sulfur_mat3d_multiply(
                        doc_to_pane, sulfur_svg_viewbox_transform(
                                         (sulfur_svg_rect){sx, sy, sw, sh}, vb, asp));
                    vw = vb.width;
                    vh = vb.height;
                } else {
                    doc_to_pane = sulfur_mat3d_multiply(
                        doc_to_pane, sulfur_transform_2d_translation_f64(sx, sy));
                    vw = sw;
                    vh = sh;
                }
            }
            sulfur_svg_style_free(&ast);
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = svg_draw_node(ctx, target, selected, NULL, NULL,
                               doc_to_pane, vw, vh, true);
    }

finish_draw:
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_graphics_discard_state(target);
        return status;
    }

    return sulfur_graphics_pop_state(target);
}

sulfur_status sulfur_graphics_draw_svg_with_font(
    sulfur_graphics_target *target, const sulfur_svg *svg,
    const sulfur_svg_raster_options *options, sulfur_graphics_font *font,
    float x, float y, float width, float height)
{
    const struct sulfur_graphics_recording_info frame = sulfur_graphics_target_recording(target);
    if (!frame.active || svg == NULL ||
        !isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        width <= 0.0f || height <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const sulfur_svg_configuration *cfg = sulfur_svg_get_config(svg);
    const uint64_t budget_limit = cfg->max_output_bytes > UINT64_MAX / 4U
        ? UINT64_MAX : (uint64_t)cfg->max_output_bytes * 4U;
    struct sulfur_memory_budget *budget = sulfur_memory_budget_create(budget_limit);
    if (budget == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    svg_gpu_ctx ctx = {
        .svg = svg,
        .graphics = frame.context,
        .explicit_font = font,
        .gpu_budget = budget,
        .owner_target = target,
        .remaining_image_bytes = cfg->max_source_bytes,
        .retained_image_bytes = sulfur_svg_retained_xml_bytes(svg),
        .max_retained_image_bytes = cfg->max_retained_bytes,
        .remaining_node_visits = cfg->max_elements > SIZE_MAX / 16U
                                     ? SIZE_MAX : cfg->max_elements * 16U,
    };
    const char *source = svg_source_location(svg);
    char *root = source != NULL && !asset_location_is_uri(source) ? asset_parent_directory(source) : NULL;
    asset_load_scope scope = {.root = root};
    const bool owner = asset_scope_begin(&scope);
    sulfur_status status = svg_draw_document(&ctx, target, options, x, y, width, height);
    asset_scope_end(&scope, owner);
    free(root);
    sulfur_memory_budget_release(budget, 0U);
    return status;
}

sulfur_status sulfur_graphics_draw_svg(sulfur_graphics_target *target,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    float x, float y, float width, float height)
{
    return sulfur_graphics_draw_svg_with_font(
        target, svg, options, NULL, x, y, width, height);
}

sulfur_status sulfur_graphics_draw_visual(sulfur_graphics_target *target, const sulfur_visual *visual,
    float x, float y, float width, float height)
{
    if (visual == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return visual->svg != NULL ? sulfur_graphics_draw_svg(target, visual->svg, NULL, x, y, width, height) :
        sulfur_graphics_draw_image(target, visual->image, x, y, width, height);
}

static sulfur_status draw_offscreen(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_font *font, sulfur_graphics_target **target)
{
    *target = NULL;
    sulfur_status status = sulfur_svg_validate_output(svg, options->width,
                                                      options->height);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_offscreen_target_create(graphics,
        options->width, options->height, target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_begin(*target, options->width, options->height, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_status draw = sulfur_graphics_set_orthographic(*target, 0.0f,
        (float)options->width, 0.0f, (float)options->height);
    if (draw == SULFUR_STATUS_SUCCESS) {
        draw = sulfur_graphics_clear(*target,
            (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
    }
    if (draw == SULFUR_STATUS_SUCCESS) {
        draw = sulfur_graphics_draw_svg_with_font(*target, svg, options, font,
            0.0f, 0.0f, (float)options->width, (float)options->height);
    }
    sulfur_status end = sulfur_graphics_end(*target);
    if (draw != SULFUR_STATUS_SUCCESS) {
        return draw;
    }
    return end;
}

static sulfur_status svg_rasterize_with_font(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_font *font, sulfur_image **image)
{
    if (graphics == NULL || svg == NULL || options == NULL || image == NULL ||
        options->width == 0U || options->height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(graphics, svg, options, font, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_internal_create(options->width, options->height, image);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_read_rgba8(
            target, (*image)->pixels, (*image)->info.byte_count);
    }
    sulfur_graphics_target_destroy(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(*image);
        *image = NULL;
    }
    return status;
}

sulfur_status sulfur_graphics_svg_rasterize(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options, sulfur_image **image)
{
    return svg_rasterize_with_font(graphics, svg, options, NULL, image);
}

sulfur_status sulfur_graphics_svg_hit_test(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    uint32_t x, uint32_t y, uint8_t alpha_threshold, bool *inside)
{
    if (graphics == NULL || svg == NULL || options == NULL || inside == NULL ||
        (options->element_id != NULL && sulfur_svg_find_element(svg, options->element_id) == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *inside = false;
    sulfur_status status = sulfur_svg_validate_output(svg, options->width, options->height);
    if (status != SULFUR_STATUS_SUCCESS || x >= options->width || y >= options->height ||
        alpha_threshold == UINT8_MAX) {
        return status;
    }
    sulfur_svg_raster_options coverage_options = *options;
    coverage_options.background_enabled = false;
    sulfur_image *coverage = NULL;
    status = svg_rasterize_with_font(graphics, svg, &coverage_options, NULL, &coverage);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_alpha_hit_test(coverage, x, y, alpha_threshold, inside);
    }
    sulfur_image_destroy(coverage);
    return status;
}

sulfur_status sulfur_graphics_svg_get_ink_bounds(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_font *font, sulfur_svg_rect *bounds)
{
    if (options == NULL || bounds == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bounds = (sulfur_svg_rect){0};
    sulfur_svg_raster_options coverage_options = *options;
    coverage_options.background_enabled = false;
    sulfur_image *coverage = NULL;
    sulfur_status status = svg_rasterize_with_font(graphics, svg, &coverage_options, font, &coverage);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t xmin = coverage->info.width, ymin = coverage->info.height;
    uint32_t xmax = 0U, ymax = 0U;
    for (uint32_t y = 0U; y < coverage->info.height; ++y) {
        const uint8_t *row = coverage->pixels + (size_t)y * coverage->info.stride;
        for (uint32_t x = 0U; x < coverage->info.width; ++x) {
            if (row[(size_t)x * 4U + 3U] != 0U) {
                xmin = x < xmin ? x : xmin;
                ymin = y < ymin ? y : ymin;
                xmax = x + 1U > xmax ? x + 1U : xmax;
                ymax = y + 1U;
            }
        }
    }
    if (xmax > xmin && ymax > ymin) {
        *bounds = (sulfur_svg_rect){xmin, ymin, xmax - xmin, ymax - ymin};
    }
    sulfur_image_destroy(coverage);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_svg_rasterize_natural(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    sulfur_image **image)
{
    if (graphics == NULL || svg == NULL || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg_information info = {0};
    sulfur_status status = sulfur_svg_get_information(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!info.has_intrinsic_pixels ||
        info.intrinsic_pixel_width > UINT32_MAX ||
        info.intrinsic_pixel_height > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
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
        height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg_raster_options options = {.width = width, .height = height};
    return sulfur_graphics_texture_create_from_svg_options(
        graphics, svg, &options, texture);
}

sulfur_status sulfur_graphics_texture_create_from_svg_options(
    sulfur_graphics_context *graphics, const sulfur_svg *svg,
    const sulfur_svg_raster_options *options,
    sulfur_graphics_texture **texture)
{
    if (graphics == NULL || svg == NULL || options == NULL || texture == NULL ||
        options->width == 0U || options->height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *texture = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(graphics, svg, options, NULL, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_take_texture(target, texture);
    }
    sulfur_graphics_target_destroy(target);
    return status;
}

sulfur_status sulfur_graphics_texture_update_from_svg(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    const sulfur_svg *svg)
{
    sulfur_graphics_context *context = sulfur_graphics_texture_update_context(texture);
    if (context == NULL || svg == NULL || region.width == 0U || region.height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg_raster_options options = {
        .width = region.width, .height = region.height,
    };
    sulfur_graphics_target *target = NULL;
    sulfur_status status = draw_offscreen(context, svg, &options, NULL, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_copy_from_target(texture, region, target);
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
        height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *sprite = NULL;
    sulfur_svg_raster_options options = {.width = width, .height = height};
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(
            graphics, width, height, image->pixels, settings, required_vertices, sprite);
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
    if (sprite == NULL || svg == NULL || width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg_raster_options options = {.width = width, .height = height};
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_graphics_svg_rasterize(
        sulfur_graphics_sprite_context(sprite), svg, &options, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(
            sprite, width, height, image->pixels, settings, required_vertices, regenerated);
    }
    sulfur_image_destroy(image);
    return status;
}
