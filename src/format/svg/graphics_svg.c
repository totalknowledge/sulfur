#include <sulfur/graphics_svg.h>

sulfur_status sulfur_graphics_texture_create_from_svg(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    uint32_t width, uint32_t height, sulfur_graphics_texture **texture)
{
    if (context == NULL || svg == NULL || texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *texture = NULL;
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_rasterize(svg, width, height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t *pixels = NULL;
    status = sulfur_image_get_pixels(image, &pixels);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(context, width, height,
                                                 pixels, texture);
    }
    sulfur_image_destroy(image);
    return status;
}

sulfur_status sulfur_graphics_texture_update_from_svg(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    const sulfur_svg *svg)
{
    if (texture == NULL || svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_rasterize(svg, region.width,
                                                region.height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t *pixels = NULL;
    status = sulfur_image_get_pixels(image, &pixels);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_update(texture, region, pixels);
    }
    sulfur_image_destroy(image);
    return status;
}

sulfur_status sulfur_graphics_sprite_geometry_create_from_svg(
    sulfur_graphics_context *context, const sulfur_svg *svg,
    uint32_t width, uint32_t height,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite)
{
    if (context == NULL || svg == NULL || sprite == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *sprite = NULL;
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_rasterize(svg, width, height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t *pixels = NULL;
    status = sulfur_image_get_pixels(image, &pixels);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(context, width, height,
            pixels, settings, required_vertices, sprite);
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
    if (sprite == NULL || svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_rasterize(svg, width, height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint8_t *pixels = NULL;
    status = sulfur_image_get_pixels(image, &pixels);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, width, height,
            pixels, settings, required_vertices, regenerated);
    }
    sulfur_image_destroy(image);
    return status;
}
