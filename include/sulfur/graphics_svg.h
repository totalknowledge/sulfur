#ifndef SULFUR_GRAPHICS_SVG_H
#define SULFUR_GRAPHICS_SVG_H

#include <sulfur/format/svg.h>
#include <sulfur/graphics.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_graphics_draw_svg(sulfur_graphics_target *target,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    float x, float y, float width, float height);
sulfur_status sulfur_graphics_draw_svg_with_font(sulfur_graphics_target *target,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_font *font, float x, float y, float width, float height);
sulfur_status sulfur_graphics_svg_rasterize(sulfur_graphics_context *context,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_image **image);
sulfur_status sulfur_graphics_svg_rasterize_natural(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    sulfur_image **image);
sulfur_status sulfur_graphics_svg_hit_test(sulfur_graphics_context *context,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    uint32_t x, uint32_t y, uint8_t alpha_threshold, bool *inside);
sulfur_status sulfur_graphics_svg_get_ink_bounds(sulfur_graphics_context *context,
    const sulfur_svg *svg, const sulfur_svg_raster_options *options,
    sulfur_graphics_font *font, sulfur_svg_rect *bounds);
sulfur_status sulfur_graphics_texture_create_from_svg(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    uint32_t width, uint32_t height, sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_create_from_svg_options(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    const sulfur_svg_raster_options *options,
    sulfur_graphics_texture **texture);
sulfur_status sulfur_graphics_texture_update_from_svg(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    const sulfur_svg *svg);
sulfur_status sulfur_graphics_sprite_geometry_create_from_svg(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    uint32_t width, uint32_t height,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite);
sulfur_status sulfur_graphics_sprite_geometry_update_from_svg(
    sulfur_graphics_sprite_geometry *sprite, const sulfur_svg *svg,
    uint32_t width, uint32_t height,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, bool *regenerated);

#ifdef __cplusplus
}
#endif

#endif
