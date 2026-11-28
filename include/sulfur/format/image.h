#ifndef SULFUR_FORMAT_IMAGE_H
#define SULFUR_FORMAT_IMAGE_H

#include <sulfur/device.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_image sulfur_image;

typedef enum sulfur_image_pixel_format {
    SULFUR_IMAGE_RGBA8,
} sulfur_image_pixel_format;

typedef enum sulfur_image_alpha_mode {
    SULFUR_IMAGE_ALPHA_STRAIGHT,
} sulfur_image_alpha_mode;

typedef enum sulfur_image_color_encoding {
    SULFUR_IMAGE_COLOR_SRGB,
} sulfur_image_color_encoding;

typedef struct sulfur_image_info {
    uint32_t width;
    uint32_t height;
    size_t stride;
    size_t byte_count;
    sulfur_image_pixel_format pixel_format;
    sulfur_image_alpha_mode alpha_mode;
    sulfur_image_color_encoding color_encoding;
} sulfur_image_info;

/* Pixels are borrowed from the image as straight-alpha, sRGB RGBA8. */
sulfur_status sulfur_image_get_info(const sulfur_image *image,
                                    sulfur_image_info *info);
sulfur_status sulfur_image_get_pixels(const sulfur_image *image,
                                      const uint8_t **pixels);
/* The hit is true when the pixel is in range and its alpha exceeds the threshold. */
sulfur_status sulfur_image_alpha_hit_test(const sulfur_image *image, uint32_t x, uint32_t y,
                                           uint8_t alpha_threshold, bool *inside);
/* Decode into an owned image. Zero limits select the default dimension or pixel limit. */
sulfur_status sulfur_image_decode_memory(const void *data, size_t byte_count,
                                         uint32_t max_dimension,
                                         uint64_t max_pixels,
                                         sulfur_image **image);
sulfur_status sulfur_image_decode_data_uri(const char *uri,
                                           uint32_t max_dimension,
                                           uint64_t max_pixels,
                                           sulfur_image **image);
void sulfur_image_destroy(sulfur_image *image);

#ifdef __cplusplus
}
#endif

#endif
