#ifndef SULFUR_FORMAT_IMAGE_INTERNAL_H
#define SULFUR_FORMAT_IMAGE_INTERNAL_H

#include <sulfur/format/image.h>

struct sulfur_image {
    sulfur_image_info info;
    uint8_t *pixels;
    uint8_t *data_pixels;
    sulfur_image_png_info png;
    sulfur_image_jpeg_info jpeg;
};

static inline sulfur_status check_image_limits(uint32_t width, uint32_t height, const sulfur_image_limits *limits)
{
    if (width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t total = (uint64_t)width * height;
    if (width > limits->max_dimension || height > limits->max_dimension || total > limits->max_pixels ||
        total > limits->max_decoded_bytes / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height,
                                            sulfur_image **image);
sulfur_status sulfur_image_decode_jpeg(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    sulfur_image **image);
sulfur_status sulfur_data_uri_decode(const char *uri, size_t max_bytes,
                                     char media_out[64], uint8_t **bytes_out,
                                     size_t *length_out);

#endif
