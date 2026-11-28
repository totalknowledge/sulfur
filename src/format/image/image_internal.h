#ifndef SULFUR_FORMAT_IMAGE_INTERNAL_H
#define SULFUR_FORMAT_IMAGE_INTERNAL_H

#include <sulfur/format/image.h>

struct sulfur_image {
    sulfur_image_info info;
    uint8_t *pixels;
};

sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height,
                                            sulfur_image **image);
sulfur_status sulfur_data_uri_decode(const char *uri, size_t max_bytes,
                                     char media_out[64], uint8_t **bytes_out,
                                     size_t *length_out);

#endif
