#ifndef SULFUR_GRAPHICS_SVG_H
#define SULFUR_GRAPHICS_SVG_H

#include <sulfur/format/svg.h>
#include <sulfur/graphics.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_graphics_texture_create_from_svg(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    uint32_t width, uint32_t height, sulfur_graphics_texture **texture);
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
