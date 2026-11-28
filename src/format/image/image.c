#include "format/image/image_internal.h"

#include <stdlib.h>

sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height,
                                            sulfur_image **image)
{
    if (image == NULL || width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if ((size_t)width > SIZE_MAX / 4U ||
        (size_t)height > SIZE_MAX / ((size_t)width * 4U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_image *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t stride = (size_t)width * 4U;
    size_t byte_count = stride * (size_t)height;
    created->pixels = malloc(byte_count);
    if (created->pixels == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->info = (sulfur_image_info){
        .width = width,
        .height = height,
        .stride = stride,
        .byte_count = byte_count,
        .pixel_format = SULFUR_IMAGE_RGBA8,
        .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = SULFUR_IMAGE_COLOR_SRGB,
    };
    *image = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_info(const sulfur_image *image,
                                    sulfur_image_info *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = image->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_pixels(const sulfur_image *image,
                                      const uint8_t **pixels)
{
    if (image == NULL || pixels == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pixels = image->pixels;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_image_destroy(sulfur_image *image)
{
    if (image == NULL) {
        return;
    }
    free(image->pixels);
    free(image);
}
