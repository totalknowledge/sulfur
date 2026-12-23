#include "format/image/image_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static double image_srgb_to_linear(double value)
{
    return value <= .04045 ? value / 12.92 : pow((value + .055) / 1.055, 2.4);
}

static double image_linear_to_srgb(double value)
{
    return value <= .0031308 ? 12.92 * value : 1.055 * pow(value, 1.0 / 2.4) - .055;
}

#ifndef SULFUR_IMAGE_DECODERS
sulfur_status image_create_rgba8(uint32_t width, uint32_t height, uint32_t frame_count, sulfur_image **image)
{
    if (image == NULL || width == 0U || height == 0U || frame_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if ((size_t)width > SIZE_MAX / 4U ||
        (size_t)height > SIZE_MAX / ((size_t)width * 4U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t stride = (size_t)width * 4U;
    const size_t byte_count = stride * height;
    if (frame_count > SIZE_MAX / byte_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_image *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&created->references, 1);
    created->pixels = malloc(byte_count * frame_count);
    if (created->pixels == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->info = (sulfur_image_information){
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

sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height, sulfur_image **image)
{
    return image_create_rgba8(width, height, 1, image);
}

sulfur_status sulfur_image_get_information(const sulfur_image *image,
                                    sulfur_image_information *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = image->info;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_image_mip_level_count(const sulfur_image *image)
{
    return image == NULL ? 0 : image->mip_count != 0 ? image->mip_count : 1;
}

sulfur_status sulfur_image_get_layout(const sulfur_image *image, sulfur_image_layout *layout)
{
    if (image == NULL || layout == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (image->has_layout) {
        *layout = image->layout[0];
    } else {
        *layout = (sulfur_image_layout){.dimensions = 2, .depth = 1, .layers = 1, .faces = 1,
            .swizzle = {SULFUR_IMAGE_SWIZZLE_R, SULFUR_IMAGE_SWIZZLE_G, SULFUR_IMAGE_SWIZZLE_B, SULFUR_IMAGE_SWIZZLE_A}};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_mip_level(const sulfur_image *image, uint32_t level,
    sulfur_image_information *info, const void **bytes)
{
    if (image == NULL || info == NULL || bytes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bytes = NULL;
    if (level >= sulfur_image_mip_level_count(image)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *info = image->info;
    *bytes = image->pixels;
    if (level != 0) {
        info->width = image->info.width >> level;
        info->height = image->info.height >> level;
        if (info->width == 0) {
            info->width = 1;
        }
        if (info->height == 0) {
            info->height = 1;
        }
        const size_t rows = ((uint64_t)info->height + image->block_height - 1) / image->block_height;
        sulfur_image_layout layout;
        sulfur_image_get_layout(image, &layout);
        const uint32_t depth = layout.depth >> level;
        const size_t offset = image->mip_offsets[level];
        info->byte_count = image->mip_offsets[level + 1] - offset;
        info->stride = info->byte_count / rows / layout.faces / layout.layers / (depth != 0 ? depth : 1U);
        *bytes = image->pixels + offset;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool image_is_2d(const sulfur_image *image)
{
    return !image->has_layout || (image->layout[0].dimensions == 2 && !image->layout[0].array &&
        image->layout[0].faces == 1);
}

sulfur_status sulfur_image_get_pixels(const sulfur_image *image,
                                      const uint8_t **pixels)
{
    if (image == NULL || pixels == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pixels = NULL;
    if (image->info.pixel_format != SULFUR_IMAGE_RGBA8 || !image_is_2d(image)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *pixels = image->pixels;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_data_pixels(const sulfur_image *image, const uint8_t **pixels)
{
    const sulfur_status status = sulfur_image_get_pixels(image, pixels);
    if (status == SULFUR_STATUS_SUCCESS && image->data_pixels != NULL) *pixels = image->data_pixels;
    return status;
}

sulfur_status sulfur_image_get_pixels_rgba32f(const sulfur_image *image, const float **pixels)
{
    if (image == NULL || pixels == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *pixels = NULL;
    if (image->info.pixel_format != SULFUR_IMAGE_RGBA32F) return SULFUR_STATUS_UNSUPPORTED;
    *pixels = (const float *)image->pixels;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_png_information(const sulfur_image *image, sulfur_image_png_information *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (image->png.bit_depth == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *info = image->png;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_jpeg_information(const sulfur_image *image, sulfur_image_jpeg_information *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (image->jpeg.precision == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *info = image->jpeg;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_animation_information(const sulfur_image *image, sulfur_image_animation_information *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (image->animation == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *info = image->animation->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_animation_frame(const sulfur_image *image, uint32_t index, sulfur_image_frame *frame)
{
    if (image == NULL || frame == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const image_animation *animation = image->animation;
    if (animation == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (index >= animation->info.frame_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t start = index == 0 ? 0 : animation->ends_ms[index - 1];
    *frame = (sulfur_image_frame){
        .pixels = image->pixels + (size_t)index * image->info.byte_count,
        .start_ms = start,
        .duration_ms = animation->ends_ms[index] - start,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_animation_frame_at(const sulfur_image *image, uint64_t elapsed_ms, uint32_t *index)
{
    if (image == NULL || index == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const image_animation *animation = image->animation;
    if (animation == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_image_animation_information *info = &animation->info;
    if (info->loop_count != 0 && elapsed_ms / info->duration_ms >= info->loop_count) {
        *index = info->frame_count - 1;
        return SULFUR_STATUS_SUCCESS;
    }
    const uint64_t time = elapsed_ms % info->duration_ms;
    uint32_t first = 0, end = info->frame_count;
    while (first < end) {
        const uint32_t middle = first + (end - first) / 2;
        if (animation->ends_ms[middle] <= time) {
            first = middle + 1;
        } else {
            end = middle;
        }
    }
    *index = first;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_retain(const sulfur_image *image, sulfur_image **reference)
{
    if (image == NULL || reference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_image *shared = (sulfur_image *)image;
    size_t count = atomic_load_explicit(&shared->references, memory_order_relaxed);
    do {
        if (count == SIZE_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } while (!atomic_compare_exchange_weak_explicit(&shared->references, &count, count + 1,
        memory_order_relaxed, memory_order_relaxed));
    *reference = shared;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_image_destroy(sulfur_image *image)
{
    if (image == NULL || atomic_fetch_sub_explicit(&image->references, 1, memory_order_acq_rel) != 1) {
        return;
    }
    free(image->data_pixels);
    free(image->mip_offsets);
    free(image->animation);
    free(image->pixels);
    sulfur_image_destroy(image->gpu_variant);
    free(image);
}

sulfur_status sulfur_image_alpha_hit_test(const sulfur_image *image, uint32_t x, uint32_t y,
                                           uint8_t alpha_threshold, bool *inside)
{
    if (image == NULL || inside == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (image->info.pixel_format >= SULFUR_IMAGE_BC1_RGB || !image_is_2d(image)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (image->info.pixel_format == SULFUR_IMAGE_RGBA32F) {
        const float *pixels = (const float *)image->pixels;
        *inside = x < image->info.width && y < image->info.height &&
            pixels[4U * ((size_t)y * image->info.width + x) + 3U] > (float)alpha_threshold / 255.f;
        return SULFUR_STATUS_SUCCESS;
    }
    *inside = x < image->info.width && y < image->info.height &&
              image->pixels[(size_t)y * image->info.stride + (size_t)x * 4U + 3U] >
                  alpha_threshold;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_image_limits image_limits(const sulfur_image_limits *limits)
{
    sulfur_image_limits resolved = limits == NULL ? (sulfur_image_limits){0} : *limits;
    if (resolved.max_source_bytes == 0U) {
        resolved.max_source_bytes = 64U * 1024U * 1024U;
    }
    if (resolved.max_dimension == 0U) {
        resolved.max_dimension = 16384U;
    }
    if (resolved.max_pixels == 0U) {
        resolved.max_pixels = 64U * 1024U * 1024U;
    }
    if (resolved.max_decoded_bytes == 0U) {
        resolved.max_decoded_bytes = 256U * 1024U * 1024U;
    }
    if (resolved.max_temporary_bytes == 0U) {
        resolved.max_temporary_bytes = 640U * 1024U * 1024U;
    }
    if (resolved.max_jpeg_coefficient_bytes == 0U) {
        resolved.max_jpeg_coefficient_bytes = 512U * 1024U * 1024U;
    }
    if (resolved.max_jpeg_scans == 0U) {
        resolved.max_jpeg_scans = 256U;
    }
    return resolved;
}

const ktx2_format ktx2_formats[] = {
    {9, SULFUR_IMAGE_RGBA8, 1, 1, 1, 1, 1, false, false},
    {15, SULFUR_IMAGE_RGBA8, 1, 1, 1, 1, 1, true, false},
    {16, SULFUR_IMAGE_RGBA8, 1, 2, 2, 1, 1, false, false},
    {22, SULFUR_IMAGE_RGBA8, 1, 2, 2, 1, 1, true, false},
    {23, SULFUR_IMAGE_RGBA8, 1, 3, 3, 1, 1, false, false},
    {29, SULFUR_IMAGE_RGBA8, 1, 3, 3, 1, 1, true, false},
    {30, SULFUR_IMAGE_RGBA8, 1, 3, 3, 1, 1, false, true},
    {36, SULFUR_IMAGE_RGBA8, 1, 3, 3, 1, 1, true, true},
    {37, SULFUR_IMAGE_RGBA8, 1, 4, 4, 1, 1, false, false},
    {43, SULFUR_IMAGE_RGBA8, 1, 4, 4, 1, 1, true, false},
    {44, SULFUR_IMAGE_RGBA8, 1, 4, 4, 1, 1, false, true},
    {50, SULFUR_IMAGE_RGBA8, 1, 4, 4, 1, 1, true, true},
    {131, SULFUR_IMAGE_BC1_RGB, 128, 8, 3, 4, 4, false, false},
    {132, SULFUR_IMAGE_BC1_RGB, 128, 8, 3, 4, 4, true, false},
    {133, SULFUR_IMAGE_BC1_RGBA, 128, 8, 4, 4, 4, false, false},
    {134, SULFUR_IMAGE_BC1_RGBA, 128, 8, 4, 4, 4, true, false},
    {135, SULFUR_IMAGE_BC2, 129, 16, 4, 4, 4, false, false},
    {136, SULFUR_IMAGE_BC2, 129, 16, 4, 4, 4, true, false},
    {137, SULFUR_IMAGE_BC3, 130, 16, 4, 4, 4, false, false},
    {138, SULFUR_IMAGE_BC3, 130, 16, 4, 4, 4, true, false},
    {139, SULFUR_IMAGE_BC4_UNORM, 131, 8, 3, 4, 4, false, false},
    {140, SULFUR_IMAGE_BC4_SNORM, 131, 8, 3, 4, 4, false, false},
    {141, SULFUR_IMAGE_BC5_UNORM, 132, 16, 3, 4, 4, false, false},
    {142, SULFUR_IMAGE_BC5_SNORM, 132, 16, 3, 4, 4, false, false},
    {143, SULFUR_IMAGE_BC6H_UFLOAT, 133, 16, 3, 4, 4, false, false},
    {144, SULFUR_IMAGE_BC6H_SFLOAT, 133, 16, 3, 4, 4, false, false},
    {145, SULFUR_IMAGE_BC7, 134, 16, 4, 4, 4, false, false},
    {146, SULFUR_IMAGE_BC7, 134, 16, 4, 4, 4, true, false},
    {147, SULFUR_IMAGE_ETC2_RGB, 161, 8, 3, 4, 4, false, false},
    {148, SULFUR_IMAGE_ETC2_RGB, 161, 8, 3, 4, 4, true, false},
    {149, SULFUR_IMAGE_ETC2_RGBA1, 161, 8, 4, 4, 4, false, false},
    {150, SULFUR_IMAGE_ETC2_RGBA1, 161, 8, 4, 4, 4, true, false},
    {151, SULFUR_IMAGE_ETC2_RGBA8, 161, 16, 4, 4, 4, false, false},
    {152, SULFUR_IMAGE_ETC2_RGBA8, 161, 16, 4, 4, 4, true, false},
    {153, SULFUR_IMAGE_EAC_R11_UNORM, 161, 8, 3, 4, 4, false, false},
    {154, SULFUR_IMAGE_EAC_R11_SNORM, 161, 8, 3, 4, 4, false, false},
    {155, SULFUR_IMAGE_EAC_RG11_UNORM, 161, 16, 3, 4, 4, false, false},
    {156, SULFUR_IMAGE_EAC_RG11_SNORM, 161, 16, 3, 4, 4, false, false},
    {157, SULFUR_IMAGE_ASTC_4X4, 162, 16, 4, 4, 4, false, false},
    {158, SULFUR_IMAGE_ASTC_4X4, 162, 16, 4, 4, 4, true, false},
    {159, SULFUR_IMAGE_ASTC_5X4, 162, 16, 4, 5, 4, false, false},
    {160, SULFUR_IMAGE_ASTC_5X4, 162, 16, 4, 5, 4, true, false},
    {161, SULFUR_IMAGE_ASTC_5X5, 162, 16, 4, 5, 5, false, false},
    {162, SULFUR_IMAGE_ASTC_5X5, 162, 16, 4, 5, 5, true, false},
    {163, SULFUR_IMAGE_ASTC_6X5, 162, 16, 4, 6, 5, false, false},
    {164, SULFUR_IMAGE_ASTC_6X5, 162, 16, 4, 6, 5, true, false},
    {165, SULFUR_IMAGE_ASTC_6X6, 162, 16, 4, 6, 6, false, false},
    {166, SULFUR_IMAGE_ASTC_6X6, 162, 16, 4, 6, 6, true, false},
    {167, SULFUR_IMAGE_ASTC_8X5, 162, 16, 4, 8, 5, false, false},
    {168, SULFUR_IMAGE_ASTC_8X5, 162, 16, 4, 8, 5, true, false},
    {169, SULFUR_IMAGE_ASTC_8X6, 162, 16, 4, 8, 6, false, false},
    {170, SULFUR_IMAGE_ASTC_8X6, 162, 16, 4, 8, 6, true, false},
    {171, SULFUR_IMAGE_ASTC_8X8, 162, 16, 4, 8, 8, false, false},
    {172, SULFUR_IMAGE_ASTC_8X8, 162, 16, 4, 8, 8, true, false},
    {173, SULFUR_IMAGE_ASTC_10X5, 162, 16, 4, 10, 5, false, false},
    {174, SULFUR_IMAGE_ASTC_10X5, 162, 16, 4, 10, 5, true, false},
    {175, SULFUR_IMAGE_ASTC_10X6, 162, 16, 4, 10, 6, false, false},
    {176, SULFUR_IMAGE_ASTC_10X6, 162, 16, 4, 10, 6, true, false},
    {177, SULFUR_IMAGE_ASTC_10X8, 162, 16, 4, 10, 8, false, false},
    {178, SULFUR_IMAGE_ASTC_10X8, 162, 16, 4, 10, 8, true, false},
    {179, SULFUR_IMAGE_ASTC_10X10, 162, 16, 4, 10, 10, false, false},
    {180, SULFUR_IMAGE_ASTC_10X10, 162, 16, 4, 10, 10, true, false},
    {181, SULFUR_IMAGE_ASTC_12X10, 162, 16, 4, 12, 10, false, false},
    {182, SULFUR_IMAGE_ASTC_12X10, 162, 16, 4, 12, 10, true, false},
    {183, SULFUR_IMAGE_ASTC_12X12, 162, 16, 4, 12, 12, false, false},
    {184, SULFUR_IMAGE_ASTC_12X12, 162, 16, 4, 12, 12, true, false},
};

const size_t ktx2_format_count = sizeof(ktx2_formats) / sizeof(*ktx2_formats);

static bool image_block_layout(const sulfur_image_information *info, unsigned *width, unsigned *height,
    unsigned *bytes, unsigned *components)
{
    const bool srgb = info->color_encoding == SULFUR_IMAGE_COLOR_SRGB;
    for (size_t i = 0; i < sizeof(ktx2_formats) / sizeof(*ktx2_formats); ++i) {
        const ktx2_format *format = &ktx2_formats[i];
        if (format->pixel_format == info->pixel_format && format->srgb == srgb) {
            *width = format->block_width;
            *height = format->block_height;
            *bytes = format->block_bytes;
            *components = format->components;
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_image_create(const sulfur_image_information *info, const void *pixels,
    const sulfur_image_limits *limits, sulfur_image **image)
{
    if (image == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *image = NULL;
    if (info == NULL || pixels == NULL || info->alpha_mode != SULFUR_IMAGE_ALPHA_STRAIGHT ||
        (info->color_encoding != SULFUR_IMAGE_COLOR_SRGB && info->color_encoding != SULFUR_IMAGE_COLOR_LINEAR) ||
        (info->pixel_format == SULFUR_IMAGE_RGBA32F && info->color_encoding != SULFUR_IMAGE_COLOR_LINEAR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    unsigned block_width = 1, block_height = 1, components = 0;
    unsigned block_bytes = info->pixel_format == SULFUR_IMAGE_RGBA8 ? 4U : 4U * sizeof(float);
    if (info->pixel_format != SULFUR_IMAGE_RGBA8 && info->pixel_format != SULFUR_IMAGE_RGBA32F &&
        !image_block_layout(info, &block_width, &block_height, &block_bytes, &components)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (info->width == 0 || info->height == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_image_limits resolved = image_limits(limits);
    const size_t columns = ((uint64_t)info->width + block_width - 1) / block_width;
    const size_t rows = ((uint64_t)info->height + block_height - 1) / block_height;
    if (info->width > resolved.max_dimension || info->height > resolved.max_dimension ||
        (uint64_t)info->width * info->height > resolved.max_pixels ||
        columns > resolved.max_decoded_bytes / block_bytes / rows) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t row = columns * block_bytes;
    if (info->stride < row || info->byte_count < row || rows - 1 > (info->byte_count - row) / info->stride) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_image *created = calloc(1, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    atomic_init(&created->references, 1);
    created->info = *info;
    created->info.stride = row;
    created->info.byte_count = row * rows;
    created->info.has_separate_data = false;
    created->block_width = (uint8_t)block_width;
    created->block_height = (uint8_t)block_height;
    created->ktx_components = components;
    created->pixels = malloc(created->info.byte_count);
    if (created->pixels == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t y = 0; y < rows; ++y) {
        memcpy(created->pixels + y * row, (const uint8_t *)pixels + y * info->stride, row);
    }
    *image = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_convert(const sulfur_image *image, sulfur_image_pixel_format format,
    sulfur_image_color_encoding color_encoding, sulfur_image **converted)
{
    if (converted == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *converted = NULL;
    if (image == NULL || (color_encoding != SULFUR_IMAGE_COLOR_SRGB && color_encoding != SULFUR_IMAGE_COLOR_LINEAR) ||
        (format == SULFUR_IMAGE_RGBA32F && color_encoding != SULFUR_IMAGE_COLOR_LINEAR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_image_pixel_format source_format = image->info.pixel_format;
    if ((format != SULFUR_IMAGE_RGBA8 && format != SULFUR_IMAGE_RGBA32F) ||
        (source_format != SULFUR_IMAGE_RGBA8 && source_format != SULFUR_IMAGE_RGBA32F) || !image_is_2d(image)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t width = image->info.width;
    const uint32_t height = image->info.height;
    const size_t pixel_size = format == SULFUR_IMAGE_RGBA8 ? 4U : 4U * sizeof(float);
    if ((size_t)width > SIZE_MAX / pixel_size / height) return SULFUR_STATUS_INVALID_RANGE;
    const size_t stride = (size_t)width * pixel_size;
    uint8_t *pixels = malloc(stride * height);
    if (pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const bool source_srgb = source_format == SULFUR_IMAGE_RGBA8 && image->info.color_encoding == SULFUR_IMAGE_COLOR_SRGB;
    const bool target_srgb = color_encoding == SULFUR_IMAGE_COLOR_SRGB;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *source_row = image->pixels + (size_t)y * image->info.stride;
        for (size_t x = 0; x < (size_t)width * 4U; ++x) {
            const bool color = x % 4U != 3U;
            double value = source_format == SULFUR_IMAGE_RGBA8 ? source_row[x] / 255.0 :
                ((const float *)(const void *)source_row)[x];
            if (color && source_srgb != target_srgb) {
                value = source_srgb ? image_srgb_to_linear(value) : image_linear_to_srgb(fmin(1.0, fmax(0.0, value)));
            }
            if (format == SULFUR_IMAGE_RGBA8) {
                pixels[(size_t)y * stride + x] = (uint8_t)lround(255.0 * fmin(1.0, fmax(0.0, value)));
            } else {
                ((float *)(void *)(pixels + (size_t)y * stride))[x] = (float)value;
            }
        }
    }
    const sulfur_image_information info = {.width = width, .height = height, .stride = stride, .byte_count = stride * height,
        .pixel_format = format, .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT, .color_encoding = color_encoding};
    const sulfur_image_limits limits = {.max_dimension = UINT32_MAX, .max_pixels = UINT64_MAX,
        .max_decoded_bytes = SIZE_MAX};
    const sulfur_status status = sulfur_image_create(&info, pixels, &limits, converted);
    free(pixels);
    return status;
}

unsigned asset_image_source_components(const sulfur_image *image)
{
    sulfur_image_png_information png;
    sulfur_image_jpeg_information jpeg;
    if (sulfur_image_get_png_information(image, &png) == SULFUR_STATUS_SUCCESS) {
        const bool gray = png.color_type == 0 || png.color_type == 4;
        const bool alpha = png.alpha_channel || png.transparency_chunk;
        return (gray ? 1U : 3U) + alpha;
    }
    if (sulfur_image_get_jpeg_information(image, &jpeg) == SULFUR_STATUS_SUCCESS) {
        return jpeg.color == SULFUR_IMAGE_JPEG_GRAYSCALE ? 1U : 3U;
    }
    if (image == NULL) {
        return 0;
    }
    return image->ktx_components != 0 ? image->ktx_components : image->webp_components;
}

sulfur_status asset_image_info(const sulfur_image *image, sulfur_image_information *info, bool *has_alpha)
{
    sulfur_status status = sulfur_image_get_information(image,info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (!image_is_2d(image)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (info->pixel_format >= SULFUR_IMAGE_BC1_RGB) {
        *has_alpha = image->ktx_components == 4;
        return SULFUR_STATUS_SUCCESS;
    }
    const uint8_t *pixels;
    status = sulfur_image_get_pixels(image,&pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *has_alpha = false;
    const size_t rows = image->animation != NULL ? (size_t)info->height * image->animation->info.frame_count : info->height;
    for (size_t y = 0U; y < rows && !*has_alpha; ++y) {
        const uint8_t *row = pixels + y * info->stride;
        for (size_t i = 3U; i < (size_t)info->width * 4U; i += 4U) {
            if (row[i] != 255U) {
                *has_alpha = true;
                break;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool png_metadata_equal(const sulfur_image_png_information *a, const sulfur_image_png_information *b)
{
    return a->color_type == b->color_type && a->bit_depth == b->bit_depth && a->interlaced == b->interlaced &&
        a->alpha_channel == b->alpha_channel && a->transparency_chunk == b->transparency_chunk &&
        a->srgb == b->srgb && a->chromaticities == b->chromaticities && a->gamma == b->gamma;
}

static bool jpeg_metadata_equal(const sulfur_image_jpeg_information *a, const sulfur_image_jpeg_information *b)
{
    if (a->source_width != b->source_width || a->source_height != b->source_height || a->scans != b->scans ||
        a->precision != b->precision || a->component_count != b->component_count ||
        a->orientation != b->orientation || a->adobe_transform != b->adobe_transform ||
        a->progressive != b->progressive || a->jfif != b->jfif || a->exif != b->exif || a->adobe != b->adobe ||
        a->color != b->color || a->density_unit != b->density_unit ||
        a->horizontal_density != b->horizontal_density || a->vertical_density != b->vertical_density) {
        return false;
    }
    for (unsigned i = 0; i < a->component_count; ++i) {
        const sulfur_image_jpeg_component *first = &a->components[i], *second = &b->components[i];
        if (first->id != second->id || first->horizontal_sampling != second->horizontal_sampling ||
            first->vertical_sampling != second->vertical_sampling) return false;
    }
    return true;
}

static bool asset_image_equal(const sulfur_image *a, const sulfur_image *b)
{
    sulfur_image_layout first, second;
    sulfur_image_get_layout(a, &first);
    sulfur_image_get_layout(b, &second);
    return (a->texture_hash == 0 || b->texture_hash == 0 || a->texture_hash == b->texture_hash) &&
        a->info.width == b->info.width && a->info.height == b->info.height &&
        a->info.stride == b->info.stride && a->info.byte_count == b->info.byte_count &&
        a->info.pixel_format == b->info.pixel_format && a->info.alpha_mode == b->info.alpha_mode &&
        a->info.color_encoding == b->info.color_encoding && a->info.has_separate_data == b->info.has_separate_data &&
        png_metadata_equal(&a->png, &b->png) &&
        jpeg_metadata_equal(&a->jpeg, &b->jpeg) &&
        a->webp_components == b->webp_components && a->ktx_components == b->ktx_components &&
        first.dimensions == second.dimensions && first.depth == second.depth &&
        first.layers == second.layers && first.faces == second.faces && first.array == second.array &&
        first.flip_x == second.flip_x && first.flip_y == second.flip_y && first.flip_z == second.flip_z &&
        memcmp(first.swizzle, second.swizzle, sizeof(first.swizzle)) == 0 &&
        a->mip_count == b->mip_count &&
        ((a->mip_offsets == NULL && b->mip_offsets == NULL) ||
         (a->mip_offsets != NULL && b->mip_offsets != NULL &&
          memcmp(a->mip_offsets, b->mip_offsets, ((size_t)a->mip_count + 1U) * sizeof(*a->mip_offsets)) == 0)) &&
        ((a->gpu_variant == NULL && b->gpu_variant == NULL) ||
         (a->gpu_variant != NULL && b->gpu_variant != NULL &&
          asset_image_equal(a->gpu_variant, b->gpu_variant))) &&
        ((a->animation == NULL && b->animation == NULL) ||
         (a->animation != NULL && b->animation != NULL &&
          a->animation->info.frame_count == b->animation->info.frame_count &&
          a->animation->info.loop_count == b->animation->info.loop_count &&
          memcmp(a->animation->ends_ms, b->animation->ends_ms,
              (size_t)a->animation->info.frame_count * sizeof(uint64_t)) == 0)) &&
        memcmp(a->pixels, b->pixels, asset_image_pixel_bytes(a)) == 0 &&
        (!a->info.has_separate_data || memcmp(a->data_pixels, b->data_pixels, a->info.byte_count) == 0);
}

uint32_t sulfur_image_find_equivalent(const sulfur_image *image, uint32_t count,
    sulfur_image_lookup_function lookup, const void *user)
{
    if (image == NULL || lookup == NULL) {
        return UINT32_MAX;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_image *entry = lookup(i, user);
        if (entry == image || (entry != NULL && asset_image_equal(entry, image))) {
            return i;
        }
    }
    return UINT32_MAX;
}

sulfur_status sulfur_image_create_packed_u32(uint32_t width, uint32_t height, unsigned components,
    const uint32_t *pixels, size_t count, bool bottom_up, const sulfur_image_limits *limits, sulfur_image **image)
{
    if (image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if (components < 1U || components > 4U || pixels == NULL || (uint64_t)width * height != count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_image_limits resolved = image_limits(limits);
    sulfur_status status = check_image_limits(width, height, &resolved);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    (*image)->block_width = (*image)->block_height = 1;
    const size_t row = (*image)->info.stride;
    uint8_t *rgba = (*image)->pixels;
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t *source = pixels + (size_t)(bottom_up ? height - 1U - y : y) * width;
        uint8_t *destination = rgba + y * row;
        for (uint32_t x = 0; x < width; ++x, destination += 4) {
            const uint32_t packed = source[x];
            if (components <= 2U) {
                const uint8_t intensity = (uint8_t)(packed >> (8U * (components - 1U)));
                destination[0] = destination[1] = destination[2] = intensity;
            } else {
                const unsigned alpha_shift = components == 4U ? 8U : 0U;
                destination[0] = (uint8_t)(packed >> (16U + alpha_shift));
                destination[1] = (uint8_t)(packed >> (8U + alpha_shift));
                destination[2] = (uint8_t)(packed >> alpha_shift);
            }
            destination[3] = components == 2U || components == 4U ? (uint8_t)packed : 255U;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

#else
#include "../asset_io_internal.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <lcms2_plugin.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>
#include <webp/demux.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) | (uint32_t)p[3];
}

typedef struct deflate_bits {
    const uint8_t *data;
    size_t size;
    size_t byte_pos;
    uint32_t bit_buf;
    unsigned bit_count;
} deflate_bits;

static bool bits_ensure(deflate_bits *b, unsigned n)
{
    while (b->bit_count < n) {
        if (b->byte_pos >= b->size) {
            return false;
        }
        b->bit_buf |= (uint32_t)b->data[b->byte_pos++] << b->bit_count;
        b->bit_count += 8U;
    }
    return true;
}

static bool bits_read(deflate_bits *b, unsigned n, uint32_t *out)
{
    if (n == 0U) {
        *out = 0U;
        return true;
    }
    if (!bits_ensure(b, n)) {
        return false;
    }
    *out = b->bit_buf & ((1U << n) - 1U);
    b->bit_buf >>= n;
    b->bit_count -= n;
    return true;
}

typedef struct huff_table {
    uint16_t counts[16];
    uint16_t symbols[288];
} huff_table;

static bool huff_build_codes(uint16_t *counts, uint16_t *symbols, unsigned max_bits, const uint8_t *lengths,
    size_t num_syms, bool allow_single, bool allow_empty)
{
    memset(counts, 0, (max_bits + 1) * sizeof(*counts));
    for (size_t i = 0U; i < num_syms; ++i) {
        if (lengths[i] > max_bits) {
            return false;
        }
        if (lengths[i] > 0U) {
            ++counts[lengths[i]];
        }
    }
    uint16_t offsets[17] = {0};
    unsigned code = 0U;
    for (unsigned bits = 1U; bits <= max_bits; ++bits) {
        code = (code + counts[bits - 1U]) << 1U;
        if (code + counts[bits] > (1U << bits)) {
            return false;
        }
        offsets[bits] = (uint16_t)(offsets[bits - 1U] + counts[bits - 1U]);
    }
    if (code + counts[max_bits] != (1U << max_bits)) {
        size_t symbol_count = (size_t)offsets[max_bits] + counts[max_bits];
        if (!(allow_single && symbol_count == 1U && counts[1] == 1U) &&
            !(allow_empty && symbol_count == 0U)) {
            return false;
        }
    }
    for (size_t i = 0U; i < num_syms; ++i) {
        uint8_t len = lengths[i];
        if (len != 0U) {
            symbols[offsets[len]++] = (uint16_t)i;
        }
    }
    return true;
}

static bool huff_build(huff_table *h, const uint8_t *lengths, size_t num_syms, bool allow_single, bool allow_empty)
{
    return huff_build_codes(h->counts, h->symbols, 15, lengths, num_syms, allow_single, allow_empty);
}

static bool huff_decode_codes(deflate_bits *b, const uint16_t *counts, const uint16_t *symbols,
    unsigned max_bits, uint16_t *sym)
{
    unsigned code = 0U;
    unsigned first = 0U;
    unsigned index = 0U;
    for (unsigned len = 1U; len <= max_bits; ++len) {
        uint32_t bit = 0U;
        if (!bits_read(b, 1U, &bit)) {
            return false;
        }
        code |= bit;
        unsigned count = counts[len];
        if (code < first + count) {
            *sym = symbols[index + (code - first)];
            return true;
        }
        index += count;
        first = (first + count) << 1U;
        code <<= 1U;
    }
    return false;
}

static bool huff_decode(deflate_bits *b, const huff_table *h, uint16_t *sym)
{
    return huff_decode_codes(b, h->counts, h->symbols, 15, sym);
}

static sulfur_status zlib_inflate(const uint8_t *src, size_t src_len,
                                  uint8_t *dst, size_t dst_cap,
                                  size_t *dst_len_out, const asset_deadline *deadline)
{
    if (src_len < 6U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0FU) != 8U || (cmf >> 4U) > 7U ||
        (((uint16_t)cmf * 256U + flg) % 31U) != 0U ||
        (flg & 0x20U) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    deflate_bits bits = {.data = src, .size = src_len - 4U, .byte_pos = 2U};
    size_t window_size = (size_t)1U << ((cmf >> 4U) + 8U);
    size_t out_pos = 0U;

    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static const uint8_t clen_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    uint32_t bfinal = 0U;
    size_t work = 0;
    do {
        const sulfur_status interrupted = asset_deadline_status(deadline);
        if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
        uint32_t btype = 0U;
        if (!bits_read(&bits, 1U, &bfinal) || !bits_read(&bits, 2U, &btype)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (btype == 0U) {
            bits.bit_buf = 0U;
            bits.bit_count = 0U;
            if (bits.size - bits.byte_pos < 4U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            uint16_t len = (uint16_t)asset_read_le(&bits.data[bits.byte_pos], 2U);
            uint16_t nlen = (uint16_t)asset_read_le(&bits.data[bits.byte_pos + 2U], 2U);
            bits.byte_pos += 4U;
            if ((uint16_t)~nlen != len || len > bits.size - bits.byte_pos) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (len > dst_cap - out_pos) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            memcpy(&dst[out_pos], &bits.data[bits.byte_pos], len);
            bits.byte_pos += len;
            out_pos += len;
        } else if (btype == 1U || btype == 2U) {
            huff_table lit_huff;
            huff_table dist_huff;
            if (btype == 1U) {
                uint8_t lit_lens[288];
                uint8_t dist_lens[32];
                for (size_t i = 0U; i < 144U; ++i) lit_lens[i] = 8U;
                for (size_t i = 144U; i < 256U; ++i) lit_lens[i] = 9U;
                for (size_t i = 256U; i < 280U; ++i) lit_lens[i] = 7U;
                for (size_t i = 280U; i < 288U; ++i) lit_lens[i] = 8U;
                for (size_t i = 0U; i < 32U; ++i) dist_lens[i] = 5U;
                if (!huff_build(&lit_huff, lit_lens, 288U, false, false) ||
                    !huff_build(&dist_huff, dist_lens, 32U, false, false)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            } else {
                uint32_t hlit = 0U, hdist = 0U, hclen = 0U;
                if (!bits_read(&bits, 5U, &hlit) ||
                    !bits_read(&bits, 5U, &hdist) ||
                    !bits_read(&bits, 4U, &hclen)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                hlit += 257U;
                hdist += 1U;
                hclen += 4U;
                if (hlit > 286U || hdist > 32U) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                uint8_t clens[19] = {0};
                for (uint32_t i = 0U; i < hclen; ++i) {
                    uint32_t v = 0U;
                    if (!bits_read(&bits, 3U, &v)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    clens[clen_order[i]] = (uint8_t)v;
                }
                huff_table code_huff;
                if (!huff_build(&code_huff, clens, 19U, false, false)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                uint8_t all_lens[320] = {0};
                uint32_t total_codes = hlit + hdist;
                uint32_t idx = 0U;
                while (idx < total_codes) {
                    uint16_t s = 0U;
                    if (!huff_decode(&bits, &code_huff, &s)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    if (s < 16U) {
                        all_lens[idx++] = (uint8_t)s;
                    } else {
                        uint32_t rep = 0U;
                        uint8_t val = 0U;
                        if (s == 16U) {
                            if (idx == 0U || !bits_read(&bits, 2U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 3U;
                            val = all_lens[idx - 1U];
                        } else if (s == 17U) {
                            if (!bits_read(&bits, 3U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 3U;
                        } else if (s == 18U) {
                            if (!bits_read(&bits, 7U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 11U;
                        } else {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                        if (idx + rep > total_codes) {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                        for (uint32_t r = 0U; r < rep; ++r) {
                            all_lens[idx++] = val;
                        }
                    }
                }
                if (all_lens[256] == 0U || !huff_build(&lit_huff, all_lens, hlit, true, false) ||
                    !huff_build(&dist_huff, &all_lens[hlit], hdist, true, true)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            for (;;) {
                if (deadline != NULL && (++work & 4095U) == 0U) {
                    const sulfur_status interrupted = asset_deadline_status(deadline);
                    if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
                }
                uint16_t sym = 0U;
                if (!huff_decode(&bits, &lit_huff, &sym)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (sym < 256U) {
                    if (out_pos >= dst_cap) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    dst[out_pos++] = (uint8_t)sym;
                } else if (sym == 256U) {
                    break;
                } else if (sym <= 285U) {
                    uint32_t extra = 0U;
                    if (!bits_read(&bits, len_extra[sym - 257U], &extra)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    size_t length = (size_t)len_base[sym - 257U] + extra;
                    uint16_t dsym = 0U;
                    if (!huff_decode(&bits, &dist_huff, &dsym) || dsym >= 30U) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    uint32_t dextra = 0U;
                    if (!bits_read(&bits, dist_extra[dsym], &dextra)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    size_t distance = (size_t)dist_base[dsym] + dextra;
                    if (distance > window_size || distance > out_pos ||
                        length > dst_cap - out_pos) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    for (size_t k = 0U; k < length; ++k) {
                        dst[out_pos] = dst[out_pos - distance];
                        ++out_pos;
                    }
                } else {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } while (bfinal == 0U);

    if (bits.byte_pos != bits.size) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t s1 = 1U, s2 = 0U;
    for (size_t i = 0U; i < out_pos; ++i) {
        if (deadline != NULL && (i & 65535U) == 0U) {
            const sulfur_status interrupted = asset_deadline_status(deadline);
            if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
        }
        s1 = (s1 + dst[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    if (((s2 << 16U) | s1) != read_be32(&src[src_len - 4U])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *dst_len_out = out_pos;
    return SULFUR_STATUS_SUCCESS;
}

static uint8_t paeth_predictor(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc) return (uint8_t)b;
    return (uint8_t)c;
}

static uint32_t png_crc(const uint8_t *bytes, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0U; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xedb88320U : 0U);
        }
    }
    return ~crc;
}

typedef struct png_decoder {
    sulfur_image_png_information info;
    uint32_t width, height;
    uint8_t palette[256][4];
    size_t palette_count;
    uint16_t key[3];
    uint32_t chromaticities[8];
    bool icc_profile;
    bool cicp;
    bool cicp_srgb;
} png_decoder;

typedef struct png_pass {
    uint32_t x, y, step_x, step_y;
    uint32_t width, height;
    size_t row_bytes;
} png_pass;

static bool png_color_matrix(const uint32_t coordinates[8], double matrix[3][3])
{
    double primaries[3][3], white[3];
    for (size_t i = 0U; i < 4U; ++i) {
        const double x = coordinates[i * 2U] / 100000.0;
        const double y = coordinates[i * 2U + 1U] / 100000.0;
        const double z = 1.0 - x - y;
        if (i == 0U) {
            if (!(y > 0.0)) {
                return false;
            }
            white[0] = x / y;
            white[1] = 1.0;
            white[2] = z / y;
        } else {
            primaries[0][i - 1U] = x;
            primaries[1][i - 1U] = y;
            primaries[2][i - 1U] = z;
        }
    }
    double inverse[3][3];
    for (size_t row = 0U; row < 3U; ++row) {
        for (size_t column = 0U; column < 3U; ++column) {
            inverse[row][column] = primaries[(column + 1U) % 3U][(row + 1U) % 3U] *
                primaries[(column + 2U) % 3U][(row + 2U) % 3U] -
                primaries[(column + 1U) % 3U][(row + 2U) % 3U] *
                primaries[(column + 2U) % 3U][(row + 1U) % 3U];
        }
    }
    const double determinant = primaries[0][0] * inverse[0][0] + primaries[0][1] * inverse[1][0] +
        primaries[0][2] * inverse[2][0];
    if (fabs(determinant) < 1e-12) {
        return false;
    }
    const double bradford[3][3] = {{.8951, .2664, -.1614}, {-.7502, 1.7135, .0367}, {.0389, -.0685, 1.0296}};
    const double from_bradford[3][3] = {{.9869929, -.1470543, .1599627},
        {.4323053, .5183603, .0492912}, {-.0085287, .0400428, .9684867}};
    const double to_srgb[3][3] = {{3.24096994, -1.53738318, -.49861076},
        {-.96924364, 1.87596750, .04155506}, {.05563008, -.20397696, 1.05697151}};
    const double d65[] = {.3127 / .3290, 1.0, (1.0 - .3127 - .3290) / .3290};
    double adaptation[3];
    for (size_t i = 0U; i < 3U; ++i) {
        const double source = bradford[i][0] * white[0] + bradford[i][1] * white[1] + bradford[i][2] * white[2];
        if (fabs(source) < 1e-12) {
            return false;
        }
        adaptation[i] = (bradford[i][0] * d65[0] + bradford[i][1] * d65[1] + bradford[i][2] * d65[2]) / source;
    }
    for (size_t column = 0U; column < 3U; ++column) {
        const double scale = (inverse[column][0] * white[0] + inverse[column][1] * white[1] +
            inverse[column][2] * white[2]) / determinant;
        double cones[3], xyz[3];
        for (size_t i = 0U; i < 3U; ++i) {
            cones[i] = (bradford[i][0] * primaries[0][column] + bradford[i][1] * primaries[1][column] +
                bradford[i][2] * primaries[2][column]) * scale * adaptation[i];
        }
        for (size_t i = 0U; i < 3U; ++i) {
            xyz[i] = from_bradford[i][0] * cones[0] + from_bradford[i][1] * cones[1] + from_bradford[i][2] * cones[2];
        }
        for (size_t i = 0U; i < 3U; ++i) {
            matrix[i][column] = to_srgb[i][0] * xyz[0] + to_srgb[i][1] * xyz[1] + to_srgb[i][2] * xyz[2];
        }
    }
    return true;
}

static void png_write_rgb(uint8_t *output, const uint16_t color[3], uint32_t maximum,
    double gamma, const double (*matrix)[3])
{
    if (gamma == 0.0 && matrix == NULL) {
        for (size_t c = 0U; c < 3U; ++c) {
            output[c] = (uint8_t)(((uint32_t)color[c] * 255U + maximum / 2U) / maximum);
        }
        return;
    }
    double linear[3];
    for (size_t c = 0U; c < 3U; ++c) {
        const double value = (double)color[c] / maximum;
        linear[c] = gamma != 0.0 ? pow(value, 1.0 / gamma) : image_srgb_to_linear(value);
    }
    for (size_t c = 0U; c < 3U; ++c) {
        const double value = matrix != NULL ? matrix[c][0] * linear[0] + matrix[c][1] * linear[1] +
            matrix[c][2] * linear[2] : linear[c];
        const double clamped = fmin(1.0, fmax(0.0, value));
        output[c] = (uint8_t)lround(255.0 * image_linear_to_srgb(clamped));
    }
}

static bool png_valid_icc_header(const uint8_t *data, size_t length)
{
    size_t name = 0U;
    while (name < length && name < 80U && data[name] != 0U) {
        if (data[name] < 32U || (data[name] > 126U && data[name] < 161U) ||
            (data[name] == 32U && (name == 0U || data[name - 1U] == 32U))) {
            return false;
        }
        ++name;
    }
    return name > 0U && name <= 79U && length >= name + 8U &&
        data[name - 1U] != 32U && data[name] == 0U && data[name + 1U] == 0U;
}

static bool png_chunk_type_valid(const uint8_t *type)
{
    for (size_t i = 0U; i < 4U; ++i) {
        if ((type[i] < 'A' || type[i] > 'Z') && (type[i] < 'a' || type[i] > 'z')) {
            return false;
        }
    }
    return true;
}

static sulfur_status png_chunks(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    png_decoder *png, size_t *idat_length, const asset_deadline *deadline)
{
    bool header = false, data = false, ended_data = false;
    size_t pos = 8U;
    while (size - pos >= 12U) {
        const sulfur_status interrupted = asset_deadline_status(deadline);
        if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
        const uint32_t length = read_be32(bytes + pos);
        const uint8_t *type = bytes + pos + 4U;
        const uint8_t *chunk = type + 4U;
        if (length > INT32_MAX || length > size - pos - 12U || !png_chunk_type_valid(type) ||
            png_crc(type, (size_t)length + 4U) != read_be32(chunk + length) ||
            (!header && memcmp(type, "IHDR", 4U) != 0)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (data && memcmp(type, "IDAT", 4U) != 0) {
            ended_data = true;
        }
        if (memcmp(type, "IHDR", 4U) == 0) {
            if (header || length != 13U || chunk[9] > 6U || chunk[9] == 1U || chunk[9] == 5U ||
                chunk[10] != 0U || chunk[11] != 0U || chunk[12] > 1U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->width = read_be32(chunk);
            png->height = read_be32(chunk + 4U);
            png->info = (sulfur_image_png_information){.bit_depth = chunk[8], .color_type = chunk[9],
                .interlaced = chunk[12] == 1U, .alpha_channel = (chunk[9] & 4U) != 0U};
            const uint8_t depth = png->info.bit_depth, color = png->info.color_type;
            if (png->width > INT32_MAX || png->height > INT32_MAX ||
                !(depth == 8U || (depth == 16U && color != 3U) ||
                ((depth == 1U || depth == 2U || depth == 4U) && (color == 0U || color == 3U)))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const sulfur_status status = check_image_limits(png->width, png->height, limits);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            header = true;
        } else if (memcmp(type, "PLTE", 4U) == 0) {
            const uint8_t color = png->info.color_type;
            const unsigned maximum = color == 3U ? 1U << png->info.bit_depth : 256U;
            if (png->palette_count != 0U || png->info.transparency_chunk || data || color == 0U || color == 4U ||
                length == 0U || length % 3U != 0U || length / 3U > maximum) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->palette_count = length / 3U;
            for (size_t i = 0U; i < png->palette_count; ++i) {
                memcpy(png->palette[i], chunk + 3U * i, 3U);
                png->palette[i][3] = 255U;
            }
        } else if (memcmp(type, "tRNS", 4U) == 0) {
            const uint8_t color = png->info.color_type;
            if (png->info.transparency_chunk || data) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (color == 3U && length > 0U && length <= png->palette_count) {
                for (size_t i = 0U; i < length; ++i) {
                    png->palette[i][3] = chunk[i];
                }
            } else if ((color == 0U && length == 2U) || (color == 2U && length == 6U)) {
                const uint32_t mask = (UINT32_C(1) << png->info.bit_depth) - 1U;
                for (size_t i = 0U; i < length / 2U; ++i) {
                    png->key[i] = (uint16_t)((((uint32_t)chunk[2U * i] << 8U) | chunk[2U * i + 1U]) & mask);
                }
            } else {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->info.transparency_chunk = true;
        } else if (memcmp(type, "gAMA", 4U) == 0) {
            if (png->info.gamma != 0.0 || data || png->palette_count != 0U || length != 4U ||
                read_be32(chunk) == 0U || read_be32(chunk) > INT32_MAX) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->info.gamma = read_be32(chunk) / 100000.0;
        } else if (memcmp(type, "cHRM", 4U) == 0) {
            if (png->info.chromaticities || data || png->palette_count != 0U || length != 32U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (size_t i = 0U; i < 8U; ++i) {
                png->chromaticities[i] = read_be32(chunk + 4U * i);
                if (png->chromaticities[i] > 100000U ||
                    (i % 2U == 1U && png->chromaticities[i] + png->chromaticities[i - 1U] > 100000U)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            if (png->chromaticities[1] == 0U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->info.chromaticities = true;
        } else if (memcmp(type, "sRGB", 4U) == 0) {
            if (png->info.srgb || data || png->palette_count != 0U || length != 1U || chunk[0] > 3U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->info.srgb = true;
        } else if (memcmp(type, "iCCP", 4U) == 0) {
            if (png->icc_profile || data || png->palette_count != 0U || !png_valid_icc_header(chunk, length)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->icc_profile = true;
        } else if (memcmp(type, "cICP", 4U) == 0) {
            if (png->cicp || data || png->palette_count != 0U || length != 4U || chunk[2] != 0U || chunk[3] > 1U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            png->cicp = true;
            png->cicp_srgb = chunk[0] == 1U && chunk[1] == 13U && chunk[3] == 1U;
        } else if (memcmp(type, "IDAT", 4U) == 0) {
            if (ended_data || (png->info.color_type == 3U && png->palette_count == 0U)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            data = true;
            *idat_length += length;
        } else if (memcmp(type, "IEND", 4U) == 0) {
            if (length != 0U || size - pos != 12U || *idat_length == 0U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            return SULFUR_STATUS_SUCCESS;
        } else if ((type[0] & 0x20U) == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        pos += (size_t)length + 12U;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static uint16_t png_sample(const uint8_t *row, size_t sample, uint8_t depth)
{
    if (depth == 16U) {
        return (uint16_t)((uint16_t)row[sample * 2U] << 8U | row[sample * 2U + 1U]);
    }
    if (depth == 8U) {
        return row[sample];
    }
    const size_t bit = sample * depth;
    return (uint16_t)((row[bit / 8U] >> (8U - depth - (unsigned)(bit % 8U))) & ((1U << depth) - 1U));
}

static sulfur_status png_unfilter(uint8_t *current, const uint8_t *previous, size_t length,
    size_t pixel_bytes, uint8_t filter)
{
    if (filter > 4U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (filter == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t x = 0U; x < length; ++x) {
        const int left = x >= pixel_bytes ? current[x - pixel_bytes] : 0;
        const int above = previous != NULL ? previous[x] : 0;
        const int diagonal = previous != NULL && x >= pixel_bytes ? previous[x - pixel_bytes] : 0;
        const int predictor = filter == 1U ? left : filter == 2U ? above :
            filter == 3U ? (left + above) / 2 : paeth_predictor(left, above, diagonal);
        current[x] = (uint8_t)(current[x] + predictor);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status png_pixels(png_decoder *png, const png_pass *passes, size_t pass_count,
    size_t channels, uint8_t *raw, const sulfur_image_limits *limits, const asset_deadline *deadline, sulfur_image *image)
{
    const uint8_t type = png->info.color_type, depth = png->info.bit_depth;
    const bool grayscale = type == 0U || type == 4U;
    const uint32_t maximum = (UINT32_C(1) << depth) - 1U;
    const bool srgb = png->info.srgb || png->cicp_srgb;
    const double gamma = srgb ? 0.0 : png->info.gamma;
    double transform[3][3];
    const double (*matrix)[3] = NULL;
    if (!srgb && png->info.chromaticities && !grayscale) {
        if (!png_color_matrix(png->chromaticities, transform)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        matrix = transform;
    }
    if (limits->retain_png_samples && (gamma != 0.0 || matrix != NULL)) {
        if (image->info.byte_count > limits->max_decoded_bytes / 2U) return SULFUR_STATUS_INVALID_RANGE;
        image->data_pixels = malloc(image->info.byte_count);
        if (image->data_pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        image->info.has_separate_data = true;
    }
    uint8_t source_palette[sizeof(png->palette)];
    if (image->data_pixels != NULL && type == 3U) {
        memcpy(source_palette, png->palette, sizeof(source_palette));
    }
    for (size_t i = 0U; i < png->palette_count && type == 3U; ++i) {
        uint8_t *entry = png->palette[i];
        const uint16_t color[] = {entry[0], entry[1], entry[2]};
        png_write_rgb(entry, color, 255U, gamma, matrix);
    }
    for (size_t pass = 0U; pass < pass_count; ++pass) {
        const png_pass *layout = &passes[pass];
        if (layout->width == 0U || layout->height == 0U) {
            continue;
        }
        const uint8_t *previous = NULL;
        for (uint32_t y = 0U; y < layout->height; ++y) {
            const sulfur_status interrupted = asset_deadline_status(deadline);
            if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
            const uint8_t filter = *raw++;
            sulfur_status status = png_unfilter(raw, previous, layout->row_bytes, (channels * depth + 7U) / 8U, filter);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            const size_t row_start = (size_t)(layout->y + y * layout->step_y) * image->info.stride;
            for (uint32_t x = 0U; x < layout->width; ++x) {
                const size_t offset = row_start + (size_t)(layout->x + x * layout->step_x) * 4U;
                uint8_t *pixel = image->pixels + offset;
                uint8_t *sample = image->data_pixels != NULL ? image->data_pixels + offset : NULL;
                const size_t index = (size_t)x * channels;
                const uint16_t first = png_sample(raw, index, depth);
                if (type == 3U) {
                    if (first >= png->palette_count) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    memcpy(pixel, png->palette[first], 4U);
                    if (sample != NULL) memcpy(sample, source_palette + (size_t)first * 4U, 4U);
                    continue;
                }
                const uint16_t color[] = {first, grayscale ? first : png_sample(raw, index + 1U, depth),
                    grayscale ? first : png_sample(raw, index + 2U, depth)};
                uint32_t alpha = png->info.alpha_channel ? png_sample(raw, index + channels - 1U, depth) : maximum;
                if (png->info.transparency_chunk && (grayscale ? first == png->key[0] :
                    color[0] == png->key[0] && color[1] == png->key[1] && color[2] == png->key[2])) {
                    alpha = 0U;
                }
                png_write_rgb(pixel, color, maximum, gamma, matrix);
                pixel[3] = (uint8_t)((alpha * 255U + maximum / 2U) / maximum);
                if (sample != NULL) {
                    png_write_rgb(sample, color, maximum, 0.0, NULL);
                    sample[3] = pixel[3];
                }
            }
            previous = raw;
            raw += layout->row_bytes;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_png(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    const asset_deadline *deadline, bool ignore_color_metadata, sulfur_image **image)
{
    png_decoder png = {0};
    size_t idat_length = 0U;
    sulfur_status status = png_chunks(bytes, size, limits, &png, &idat_length, deadline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!ignore_color_metadata && ((png.cicp && !png.cicp_srgb) || (png.icc_profile && !png.cicp_srgb))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    png_pass passes[7] = {
        {.x = 0, .y = 0, .step_x = 8, .step_y = 8}, {.x = 4, .y = 0, .step_x = 8, .step_y = 8},
        {.x = 0, .y = 4, .step_x = 4, .step_y = 8}, {.x = 2, .y = 0, .step_x = 4, .step_y = 4},
        {.x = 0, .y = 2, .step_x = 2, .step_y = 4}, {.x = 1, .y = 0, .step_x = 2, .step_y = 2},
        {.x = 0, .y = 1, .step_x = 1, .step_y = 2},
    };
    const size_t pass_count = png.info.interlaced ? 7U : 1U;
    if (!png.info.interlaced) {
        passes[0] = (png_pass){.step_x = 1U, .step_y = 1U};
    }
    const uint8_t type = png.info.color_type;
    const size_t channels = type == 2U ? 3U : type == 4U ? 2U : type == 6U ? 4U : 1U;
    size_t raw_size = 0U;
    if (idat_length > limits->max_temporary_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t available = limits->max_temporary_bytes - idat_length;
    for (size_t i = 0U; i < pass_count; ++i) {
        png_pass *pass = &passes[i];
        if (png.width <= pass->x || png.height <= pass->y) {
            continue;
        }
        pass->width = 1U + (png.width - 1U - pass->x) / pass->step_x;
        pass->height = 1U + (png.height - 1U - pass->y) / pass->step_y;
        const uint64_t row = ((uint64_t)pass->width * channels * png.info.bit_depth + 7U) / 8U;
        if (row >= SIZE_MAX || pass->height > (available - raw_size) / ((size_t)row + 1U)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        pass->row_bytes = (size_t)row;
        raw_size += (pass->row_bytes + 1U) * pass->height;
    }
    uint8_t *idat = malloc(idat_length);
    uint8_t *raw = malloc(raw_size);
    if (idat == NULL || raw == NULL) {
        free(idat);
        free(raw);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t copied = 0U;
    for (size_t pos = 8U; pos < size && copied < idat_length;) {
        const uint32_t length = read_be32(bytes + pos);
        if (memcmp(bytes + pos + 4U, "IDAT", 4U) == 0) {
            memcpy(idat + copied, bytes + pos + 8U, length);
            copied += length;
        }
        pos += (size_t)length + 12U;
    }
    size_t expanded = 0U;
    status = zlib_inflate(idat, idat_length, raw, raw_size, &expanded, deadline);
    free(idat);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = expanded == raw_size ? sulfur_image_internal_create(png.width, png.height, image) :
            SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_image_png_information metadata = png.info;
        if (ignore_color_metadata) {
            png.info.srgb = true;
        }
        status = png_pixels(&png, passes, pass_count, channels, raw, limits, deadline, *image);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_image *decoded = *image;
            if (decoded->data_pixels != NULL &&
                memcmp(decoded->pixels, decoded->data_pixels, decoded->info.byte_count) == 0) {
                free(decoded->data_pixels);
                decoded->data_pixels = NULL;
                decoded->info.has_separate_data = false;
            }
            decoded->png = metadata;
        } else {
            sulfur_image_destroy(*image);
            *image = NULL;
        }
    }
    free(raw);
    return status;
}

static sulfur_status decode_bmp(const uint8_t *bytes, size_t size,
                                const sulfur_image_limits *limits,
                                sulfur_image **image)
{
    if (size < 54U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t pixel_offset = asset_read_le(&bytes[10], 4U);
    uint32_t header_size = asset_read_le(&bytes[14], 4U);
    if (header_size < 40U || pixel_offset < 14U || header_size > pixel_offset - 14U ||
        pixel_offset >= size) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int32_t raw_w = (int32_t)asset_read_le(&bytes[18], 4U);
    int32_t raw_h = (int32_t)asset_read_le(&bytes[22], 4U);
    uint16_t planes = (uint16_t)asset_read_le(&bytes[26], 2U);
    uint16_t bpp = (uint16_t)asset_read_le(&bytes[28], 2U);
    uint32_t compression = asset_read_le(&bytes[30], 4U);
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN || planes != 1U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((bpp != 24U && bpp != 32U) || compression != 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool top_down = raw_h < 0;
    uint32_t width = (uint32_t)raw_w;
    uint32_t height = (uint32_t)(top_down ? -raw_h : raw_h);
    sulfur_status status = check_image_limits(width, height, limits);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t row_stride = (((size_t)width * (bpp / 8U)) + 3U) & ~(size_t)3U;
    if ((size_t)height > (size - pixel_offset) / row_stride) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t y = 0U; y < height; ++y) {
        uint32_t src_y = top_down ? y : (height - 1U - y);
        const uint8_t *row = &bytes[pixel_offset + (size_t)src_y * row_stride];
        uint8_t *dst = &(*image)->pixels[(size_t)y * (size_t)width * 4U];
        for (uint32_t x = 0U; x < width; ++x) {
            const uint8_t *px = &row[(size_t)x * (bpp / 8U)];
            dst[(size_t)x * 4U] = px[2];
            dst[(size_t)x * 4U + 1U] = px[1];
            dst[(size_t)x * 4U + 2U] = px[0];
            dst[(size_t)x * 4U + 3U] = bpp == 32U ? px[3] : 255U;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool pnm_next_token(const uint8_t *bytes, size_t size, size_t *pos,
                           char *tok, size_t tok_cap)
{
    while (*pos < size) {
        if (bytes[*pos] == '#') {
            while (*pos < size && bytes[*pos] != '\n') ++(*pos);
        } else if (isspace(bytes[*pos])) {
            ++(*pos);
        } else {
            break;
        }
    }
    if (*pos >= size) return false;
    size_t len = 0U;
    while (*pos < size && !isspace(bytes[*pos]) && bytes[*pos] != '#') {
        if (len + 1U >= tok_cap) return false;
        if (bytes[*pos] == 0U) {
            return false;
        }
        tok[len++] = (char)bytes[(*pos)++];
    }
    tok[len] = '\0';
    return len > 0U;
}

static sulfur_status decode_pnm(const uint8_t *bytes, size_t size,
                                const sulfur_image_limits *limits,
                                sulfur_image **image)
{
    char magic[8];
    size_t pos = 0U;
    if (!pnm_next_token(bytes, size, &pos, magic, sizeof(magic))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(magic, "P5") != 0 && strcmp(magic, "P6") != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    char w_tok[16], h_tok[16], m_tok[16];
    if (!pnm_next_token(bytes, size, &pos, w_tok, sizeof(w_tok)) ||
        !pnm_next_token(bytes, size, &pos, h_tok, sizeof(h_tok)) ||
        !pnm_next_token(bytes, size, &pos, m_tok, sizeof(m_tok)) ||
        pos >= size || !isspace(bytes[pos])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++pos;
    if (w_tok[strspn(w_tok, "0123456789")] != '\0' ||
        h_tok[strspn(h_tok, "0123456789")] != '\0' ||
        m_tok[strspn(m_tok, "0123456789")] != '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    errno = 0;
    unsigned long w_ul = strtoul(w_tok, NULL, 10);
    unsigned long h_ul = strtoul(h_tok, NULL, 10);
    unsigned long maxv = strtoul(m_tok, NULL, 10);
    if (errno == ERANGE || w_ul > UINT32_MAX || h_ul > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (w_ul == 0UL || h_ul == 0UL || maxv != 255UL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t width = (uint32_t)w_ul, height = (uint32_t)h_ul;
    sulfur_status status = check_image_limits(width, height, limits);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    size_t channels = magic[1] == '6' ? 3U : 1U;
    size_t needed = (size_t)width * (size_t)height * channels;
    if (size - pos < needed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint8_t *src = &bytes[pos];
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0U; i < count; ++i) {
        uint8_t *dst = &(*image)->pixels[i * 4U];
        if (channels == 3U) {
            dst[0] = src[i * 3U];
            dst[1] = src[i * 3U + 1U];
            dst[2] = src[i * 3U + 2U];
        } else {
            dst[0] = dst[1] = dst[2] = src[i];
        }
        dst[3] = 255U;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool hdr_line(const uint8_t *bytes, size_t size, size_t *position, const uint8_t **start, size_t *length)
{
    *start = bytes + *position;
    const uint8_t *end = memchr(*start, '\n', size - *position);
    if (end == NULL) return false;
    *position = (size_t)(end - bytes) + 1U;
    if (end != *start && end[-1] == '\r') --end;
    *length = (size_t)(end - *start);
    return true;
}

static bool hdr_resolution(const uint8_t *text, size_t length, unsigned axes[2], bool invert[2], uint32_t sizes[2])
{
    const uint8_t *end = text + length;
    for (unsigned i = 0U; i < 2U; ++i) {
        while (text < end && isspace(*text)) ++text;
        if (end-text < 3 || (*text != '-' && *text != '+') || (text[1] != 'X' && text[1] != 'Y') ||
            !isspace(text[2])) return false;
        axes[i] = text[1] == 'Y';
        invert[i] = axes[i] ? *text == '+' : *text == '-';
        text += 2;
        while (text < end && isspace(*text)) ++text;
        uint64_t n = 0U;
        while (text < end && isdigit(*text)) {
            n = n * 10U + (*text++ - '0');
            if (n > UINT32_MAX) return false;
        }
        if (n == 0U) return false;
        sizes[i] = (uint32_t)n;
    }
    while (text < end && isspace(*text)) ++text;
    return text == end && axes[0] != axes[1];
}

static bool hdr_scanline(const uint8_t *bytes, size_t size, size_t *position, uint32_t width, uint8_t *row)
{
    if (size - *position < 4U) return false;
    const uint8_t *first = bytes + *position;
    if (width >= 8U && width <= 32767U && first[0] == 2U && first[1] == 2U && first[2] < 128U) {
        if (((uint32_t)first[2] << 8U | first[3]) != width) return false;
        *position += 4U;
        for (unsigned channel = 0U; channel < 4U; ++channel) {
            for (uint32_t x = 0U; x < width;) {
                if (size - *position < 2U) return false;
                const unsigned packet = bytes[(*position)++];
                const unsigned count = packet > 128U ? packet - 128U : packet;
                const unsigned wanted = packet > 128U ? 1U : count;
                if (count == 0U || count > width - x || wanted > size - *position) return false;
                for (unsigned j = 0U; j < count; ++j) {
                    row[4U * (x + j) + channel] = bytes[*position + (packet > 128U ? 0U : j)];
                }
                *position += wanted;
                x += count;
            }
        }
    } else {
        unsigned shift = 0U;
        for (uint32_t x = 0U; x < width;) {
            if (size - *position < 4U) return false;
            const uint8_t *pixel = bytes + *position;
            *position += 4U;
            if (pixel[0] == 1U && pixel[1] == 1U && pixel[2] == 1U) {
                if (x == 0U || shift >= 32U) return false;
                const uint64_t count = (uint64_t)pixel[3] << shift;
                if (count > width - x) return false;
                for (uint64_t j = 0U; j < count; ++j) {
                    memcpy(row + 4U * (x + j), row + 4U * (x - 1U), 4U);
                }
                x += (uint32_t)count;
                shift += 8U;
            } else {
                memcpy(row + 4U * x++, pixel, 4U);
                shift = 0U;
            }
        }
    }
    return true;
}

static sulfur_status decode_hdr(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits, sulfur_image **out)
{
    size_t position = 0U, length;
    const uint8_t *line;
    if (!hdr_line(bytes, size, &position, &line, &length)) return SULFUR_STATUS_INVALID_ARGUMENT;
    static const char format[] = "FORMAT=32-bit_rle_rgbe";
    bool rgb = false;
    for (;;) {
        if (!hdr_line(bytes, size, &position, &line, &length)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (length == 0U) break;
        if (length >= 7U && memcmp(line, "FORMAT=", 7U) == 0) {
            if (rgb) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (length != sizeof(format) - 1U || memcmp(line, format, length) != 0) return SULFUR_STATUS_UNSUPPORTED;
            rgb = true;
        }
    }
    unsigned axes[2];
    bool invert[2];
    uint32_t sizes[2];
    if (!rgb || !hdr_line(bytes, size, &position, &line, &length) ||
        !hdr_resolution(line, length, axes, invert, sizes)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t width = sizes[axes[0]], height = sizes[axes[1]];
    const sulfur_status status = check_image_limits(width, height, limits);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if ((uint64_t)width * height > limits->max_decoded_bytes / (4U * sizeof(float)) ||
        sizes[1] > limits->max_temporary_bytes / 4U) return SULFUR_STATUS_INVALID_RANGE;
    const size_t stride = (size_t)width * 4U * sizeof(float), count = stride * height;
    sulfur_image *image = calloc(1U, sizeof(*image));
    if (image == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    atomic_init(&image->references, 1);
    uint8_t *row = malloc((size_t)sizes[1] * 4U);
    image->pixels = malloc(count);
    if (row == NULL || image->pixels == NULL) {
        free(row);
        sulfur_image_destroy(image);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    float *pixels = (float *)image->pixels;
    for (uint32_t i = 0U; i < sizes[0]; ++i) {
        if (!hdr_scanline(bytes, size, &position, sizes[1], row)) {
            free(row);
            sulfur_image_destroy(image);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t j = 0U; j < sizes[1]; ++j) {
            uint32_t coord[2];
            coord[axes[0]] = invert[0] ? sizes[0] - 1U - i : i;
            coord[axes[1]] = invert[1] ? sizes[1] - 1U - j : j;
            const uint8_t *src = row + 4U * j;
            float *dst = pixels + 4U * ((size_t)coord[1] * width + coord[0]);
            const float scale = src[3] != 0U ? ldexpf(1.f, (int)src[3] - 136) : 0.f;
            for (unsigned c = 0U; c < 3U; ++c) dst[c] = ((float)src[c] + .5f) * scale;
            dst[3] = 1.f;
        }
    }
    free(row);
    image->info = (sulfur_image_information){.width = width, .height = height, .stride = stride, .byte_count = count,
        .pixel_format = SULFUR_IMAGE_RGBA32F, .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = SULFUR_IMAGE_COLOR_LINEAR};
    *out = image;
    return SULFUR_STATUS_SUCCESS;
}

static const uint8_t png_signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
static const uint8_t ktx2_signature[] = {171, 75, 84, 88, 32, 50, 48, 187, 13, 10, 26, 10};

typedef struct ktx2_level {
    const uint8_t *bytes;
    size_t encoded, decoded;
    size_t width, height, depth;
} ktx2_level;

static uint64_t ktx2_read_u64(const uint8_t *bytes)
{
    return (uint64_t)asset_read_le(bytes, 4) | ((uint64_t)asset_read_le(bytes + 4, 4) << 32);
}

static sulfur_status ktx2_expand_level(const ktx2_level *level, uint8_t *destination, ZSTD_DCtx *zstd,
    const asset_deadline *deadline)
{
    if (zstd != NULL) {
        const size_t produced = ZSTD_decompressDCtx(zstd, destination, level->decoded, level->bytes, level->encoded);
        if (ZSTD_isError(produced) || produced != level->decoded) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return asset_deadline_status(deadline);
    }
    size_t produced = 0;
    const sulfur_status status = zlib_inflate(level->bytes, level->encoded, destination, level->decoded,
        &produced, deadline);
    return status == SULFUR_STATUS_SUCCESS && produced != level->decoded ? SULFUR_STATUS_INVALID_ARGUMENT : status;
}

static sulfur_status ktx2_read_mapping(const uint8_t *bytes, size_t size, sulfur_image_layout *mapping,
    const asset_deadline *deadline)
{
    bool orientation = false, swizzle = false;
    while (size != 0) {
        const sulfur_status status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (size < 4) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const uint32_t length = asset_read_le(bytes, 4);
        const uint64_t padded = ((uint64_t)length + 3) & ~UINT64_C(3);
        bytes += 4;
        size -= 4;
        if (length < 2 || padded > size) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const uint8_t *key_end = memchr(bytes, 0, length);
        if (key_end == NULL || key_end == bytes) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t key_length = (size_t)(key_end - bytes);
        const uint8_t *value = key_end + 1;
        const size_t value_length = length - key_length - 1;
        if (key_length == sizeof("KTXorientation") - 1 && memcmp(bytes, "KTXorientation", key_length) == 0) {
            const uint32_t dimensions = mapping->dimensions;
            if (orientation || (value_length != dimensions && (value_length != dimensions + 1 ||
                    value[dimensions] != 0)) || (value[0] != 'r' && value[0] != 'l') ||
                (dimensions >= 2 && value[1] != 'd' && value[1] != 'u') ||
                (dimensions == 3 && value[2] != 'i' && value[2] != 'o') ||
                (mapping->faces == 6 && (value[0] != 'r' || value[1] != 'd'))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            mapping->flip_x = value[0] == 'l';
            mapping->flip_y = dimensions >= 2 && value[1] == 'u';
            mapping->flip_z = dimensions == 3 && value[2] == 'o';
            orientation = true;
        } else if (key_length == sizeof("KTXswizzle") - 1 && memcmp(bytes, "KTXswizzle", key_length) == 0) {
            if (swizzle || (value_length != 4 && (value_length != 5 || value[4] != 0))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const char channels[] = "rgba01";
            for (unsigned i = 0; i < 4; ++i) {
                const char *channel = memchr(channels, value[i], sizeof(channels) - 1);
                if (channel == NULL) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                mapping->swizzle[i] = (sulfur_image_swizzle)(channel - channels);
            }
            swizzle = true;
        }
        bytes += padded;
        size -= padded;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status ktx2_unpack_rgba(uint8_t *out, const uint8_t *src, const ktx2_level *level,
    const ktx2_format *format, const sulfur_image_layout *mapping, const asset_deadline *deadline)
{
    uint8_t transfer[4][256];
    for (unsigned channel = 0; channel < 4; ++channel) {
        const uint8_t source = mapping->swizzle[channel];
        for (unsigned sample = 0; sample < 256; ++sample) {
            if (format->srgb && channel == 3 && source < 3) {
                transfer[channel][sample] = (uint8_t)lround(255.0 * image_srgb_to_linear(sample / 255.0));
            } else if (format->srgb && channel < 3 && source == 3) {
                transfer[channel][sample] = (uint8_t)lround(255.0 * image_linear_to_srgb(sample / 255.0));
            } else {
                transfer[channel][sample] = (uint8_t)sample;
            }
        }
    }
    const size_t slice_texels = level->width * level->height;
    const size_t slices = (size_t)mapping->layers * mapping->faces * level->depth;
    for (size_t slice = 0; slice < slices; ++slice) {
        const size_t z = slice % level->depth;
        const size_t source_slice = mapping->flip_z ? slice - z + (level->depth - 1 - z) : slice;
        const uint8_t *slice_bytes = src + source_slice * slice_texels * format->components;
        for (size_t y = 0; y < level->height; ++y) {
            const sulfur_status status = asset_deadline_status(deadline);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            const size_t row = mapping->flip_y ? level->height - 1 - y : y;
            for (size_t x = 0; x < level->width; ++x) {
                const size_t column = mapping->flip_x ? level->width - 1 - x : x;
                const uint8_t *input = slice_bytes + (row * level->width + column) * format->components;
                uint8_t pixel[6] = {0, 0, 0, 255, 0, 255};
                memcpy(pixel, input, format->components);
                if (format->bgr) {
                    pixel[0] = input[2];
                    pixel[2] = input[0];
                }
                for (unsigned channel = 0; channel < 4; ++channel) {
                    *out++ = transfer[channel][pixel[mapping->swizzle[channel]]];
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static const uint32_t uastc_two_subsets[] = {
    0x50505050U, 0x40404040U, 0x01010101U, 0x54505040U, 0x05151555U, 0x55545450U,
    0x00010515U, 0x01051555U, 0x50400000U, 0x00000105U, 0x55544000U, 0x01155555U,
    0x00000115U, 0x00005555U, 0x55555500U, 0x00555555U, 0x55551501U, 0x40545555U,
    0x00405054U, 0x00004050U, 0x15050100U, 0x50545555U, 0x15050501U, 0x00404050U,
    0x50545455U, 0x14141414U, 0x55000055U, 0x11111111U, 0x00550055U, 0x05145041U,
};

static const uint32_t uastc_mode7_subsets[] = {
    0x00005500U, 0x10101010U, 0x00010505U, 0x50504000U, 0x55005555U, 0x04040404U,
    0x55555040U, 0x50505054U, 0x05500005U, 0x00005454U, 0x15150000U, 0x05000005U,
    0x00005054U, 0x55554000U, 0x14555555U, 0x01050505U, 0x01015555U, 0x01051450U,
    0x00005455U,
};

static const uint32_t uastc_three_subsets[] = {
    0xa5a50000U, 0xaa005555U, 0xaa000055U, 0x0000aa55U, 0x25252525U, 0x94949494U,
    0x58585858U, 0x56560202U, 0x92929292U, 0x55aa0055U, 0xa05050a0U,
};

static const uint8_t uastc_trits_2[] = {
    0, 255, 69, 186, 23, 232, 92, 163, 46, 209, 116, 139,
};

static const uint8_t uastc_quints_3[] = {
    0, 255, 32, 223, 65, 190, 97, 158, 6, 249, 39, 216, 71, 184, 104, 151,
    13, 242, 45, 210, 78, 177, 110, 145, 19, 236, 52, 203, 84, 171, 117, 138,
    26, 229, 58, 197, 91, 164, 123, 132,
};

static const uint8_t uastc_trits_4[] = {
    0, 255, 16, 239, 32, 223, 48, 207, 65, 190, 81, 174, 97, 158, 113, 142,
    5, 250, 21, 234, 38, 217, 54, 201, 70, 185, 86, 169, 103, 152, 119, 136,
    11, 244, 27, 228, 43, 212, 59, 196, 76, 179, 92, 163, 108, 147, 124, 131,
};

static const uint8_t uastc_quints_5[] = {
    0, 255, 8, 247, 16, 239, 24, 231, 32, 223, 40, 215, 48, 207, 56, 199,
    64, 191, 72, 183, 80, 175, 88, 167, 96, 159, 104, 151, 112, 143, 120, 135,
    1, 254, 9, 246, 17, 238, 25, 230, 33, 222, 41, 214, 49, 206, 57, 198,
    65, 190, 73, 182, 81, 174, 89, 166, 97, 158, 105, 150, 113, 142, 121, 134,
    3, 252, 11, 244, 19, 236, 27, 228, 35, 220, 43, 212, 51, 204, 59, 196,
    67, 188, 75, 180, 83, 172, 91, 164, 99, 156, 107, 148, 115, 140, 123, 132,
    4, 251, 12, 243, 20, 235, 28, 227, 36, 219, 44, 211, 52, 203, 60, 195,
    68, 187, 76, 179, 84, 171, 92, 163, 100, 155, 108, 147, 116, 139, 124, 131,
    6, 249, 14, 241, 22, 233, 30, 225, 38, 217, 46, 209, 54, 201, 62, 193,
    70, 185, 78, 177, 86, 169, 94, 161, 102, 153, 110, 145, 118, 137, 126, 129,
};

static const uint8_t uastc_trits_6[] = {
    0, 255, 4, 251, 8, 247, 12, 243, 16, 239, 20, 235, 24, 231, 28, 227,
    32, 223, 36, 219, 40, 215, 44, 211, 48, 207, 52, 203, 56, 199, 60, 195,
    64, 191, 68, 187, 72, 183, 76, 179, 80, 175, 84, 171, 88, 167, 92, 163,
    96, 159, 100, 155, 104, 151, 108, 147, 112, 143, 116, 139, 120, 135, 124, 131,
    1, 254, 5, 250, 9, 246, 13, 242, 17, 238, 21, 234, 25, 230, 29, 226,
    33, 222, 37, 218, 41, 214, 45, 210, 49, 206, 53, 202, 57, 198, 61, 194,
    65, 190, 69, 186, 73, 182, 77, 178, 81, 174, 85, 170, 89, 166, 93, 162,
    97, 158, 101, 154, 105, 150, 109, 146, 113, 142, 117, 138, 121, 134, 125, 130,
    2, 253, 6, 249, 10, 245, 14, 241, 18, 237, 22, 233, 26, 229, 30, 225,
    34, 221, 38, 217, 42, 213, 46, 209, 50, 205, 54, 201, 58, 197, 62, 193,
    66, 189, 70, 185, 74, 181, 78, 177, 82, 173, 86, 169, 90, 165, 94, 161,
    98, 157, 102, 153, 106, 149, 110, 145, 114, 141, 118, 137, 122, 133, 126, 129,
};

typedef struct uastc_mode {
    uint8_t code, bits, hints, subsets, channels, endpoint_bits, weight_bits;
    bool dual_plane;
    const uint8_t *endpoints;
    uint8_t radix;
} uastc_mode;

static const uastc_mode uastc_modes[] = {
    {0x01,4,15,1,3,6,4,false,uastc_trits_6,3},
    {0x35,6,15,1,3,8,2,false,NULL,0},
    {0x1d,5,15,2,3,4,3,false,NULL,0},
    {0x03,5,15,3,3,2,2,false,uastc_trits_2,3},
    {0x13,5,15,2,3,3,2,false,uastc_quints_3,5},
    {0x0b,5,15,1,3,8,3,false,NULL,0},
    {0x1b,5,15,1,3,5,2,true,uastc_quints_5,5},
    {0x07,5,15,2,3,3,2,false,uastc_quints_3,5},
    {0x17,5,0,0,0,0,0,false,NULL,0},
    {0x0f,5,23,2,4,4,2,false,NULL,0},
    {0x02,3,17,1,4,4,4,false,uastc_trits_4,3},
    {0x00,2,17,1,4,4,2,true,uastc_trits_4,3},
    {0x06,3,17,1,4,6,3,false,uastc_trits_6,3},
    {0x1f,5,23,1,4,8,1,true,NULL,0},
    {0x0d,5,23,1,4,8,2,false,NULL,0},
    {0x05,7,23,1,2,8,4,false,NULL,0},
    {0x15,6,23,2,2,8,2,false,NULL,0},
    {0x25,6,23,1,2,8,2,true,NULL,0},
    {0x09,4,15,1,3,5,5,false,NULL,0},
};

static unsigned uastc_read(const uint8_t block[16], unsigned *position, unsigned bits)
{
    const unsigned offset = *position;
    *position += bits;
    if (bits == 0 || offset >= 128 || bits > 128 - offset) {
        return 0;
    }
    unsigned value = block[offset / 8];
    if (offset % 8 + bits > 8) {
        value |= (unsigned)block[offset / 8 + 1] << 8;
    }
    return (value >> (offset % 8)) & ((1U << bits) - 1);
}

static unsigned replicate_bits(unsigned value, unsigned width, unsigned target)
{
    unsigned expanded = value;
    unsigned bits = width;
    for (; bits < target; bits += width) {
        expanded = (expanded << width) | value;
    }
    return expanded >> (bits - target);
}


typedef struct bc7_partition {
    uint32_t subsets;
    uint8_t index, anchors[3];
} bc7_partition;

static const bc7_partition bc7_uastc_two[] = {
    {0x50505050U,  0, {0,15}},
    {0x40404040U,  1, {0,15}},
    {0x54545454U,  2, {0,15}},
    {0x54505040U,  3, {0,15}},
    {0x50404000U,  4, {0,15}},
    {0x55545450U,  5, {0,15}},
    {0x55545040U,  6, {0,15}},
    {0x54504000U,  7, {0,15}},
    {0x50400000U,  8, {0,15}},
    {0x55555450U,  9, {0,15}},
    {0x55544000U, 10, {0,15}},
    {0x54400000U, 11, {0,15}},
    {0x55555440U, 12, {0,15}},
    {0x55550000U, 13, {0,15}},
    {0x55555500U, 14, {0,15}},
    {0x55000000U, 15, {0,15}},
    {0x00004054U, 17, {0,2}},
    {0x15010000U, 18, {0,8}},
    {0x00405054U, 19, {0,2}},
    {0x00004050U, 20, {0,2}},
    {0x15050100U, 21, {0,8}},
    {0x05010000U, 22, {0,8}},
    {0x40505054U, 23, {0,15}},
    {0x00404050U, 24, {0,2}},
    {0x05010100U, 25, {0,8}},
    {0x14141414U, 26, {0,2}},
    {0x00555500U, 29, {0,8}},
    {0x44444444U, 32, {0,15}},
    {0x55005500U, 33, {0,15}},
    {0x50410514U, 52, {0,15}},
};

static const bc7_partition bc7_uastc_three[] = {
    {0xa5a50000U,  4, {0,8,15}},
    {0xaa550000U,  8, {0,8,15}},
    {0xaa555500U,  9, {0,8,15}},
    {0xaaaa5500U, 10, {0,6,15}},
    {0x90909090U, 11, {0,6,15}},
    {0x94949494U, 12, {0,6,15}},
    {0xa4a4a4a4U, 13, {0,5,15}},
    {0xa8a85454U, 20, {0,3,15}},
    {0x24242424U, 35, {0,5,10}},
    {0x00aa5500U, 36, {0,6,10}},
    {0xa05050a0U, 57, {0,10,15}},
};

static const bc7_partition bc7_uastc_split[] = {
    {0xaaaa5500U, 10, {0,6,15}},
    {0x90909090U, 11, {0,6,15}},
    {0xaa685050U,  0, {0,3,15}},
    {0x5a5a4200U,  2, {0,15,8}},
    {0xaa550000U,  8, {0,8,15}},
    {0xa4a4a4a4U, 13, {0,5,15}},
    {0x6a5a5040U,  1, {0,3,8}},
    {0x5090a0a8U, 33, {0,15,3}},
    {0x500aa550U, 40, {0,15,6}},
    {0xa8a85454U, 20, {0,3,15}},
    {0x6a6a4040U, 21, {0,3,8}},
    {0xa0a5a5a0U, 58, {0,8,15}},
    {0x5450a0a8U,  3, {0,15,3}},
    {0xa9a58000U, 32, {0,8,15}},
    {0x96000000U, 59, {0,13,15}},
    {0xa8a09050U, 34, {0,3,15}},
    {0xa8a85454U, 20, {0,3,15}},
    {0xa9a59450U, 14, {0,3,15}},
    {0x6a5a0200U, 31, {0,15,8}},
};

typedef struct bc7_mode {
    uint8_t subsets, partition_bits, rgb_bits, alpha_bits, weight_bits;
    bool endpoint_bits, subset_bits, dual_plane;
} bc7_mode;

static const bc7_mode bc7_modes[] = {
    [1] = {2,6,6,0,3,false,true,false},
    [2] = {3,6,5,0,2,false,false,false},
    [3] = {2,6,7,0,2,true,false,false},
    [5] = {1,0,7,8,2,false,false,true},
    [6] = {1,0,7,7,4,true,false,false},
    [7] = {2,6,5,5,2,true,false,false},
};

static void bc7_write_bits(uint8_t bytes[16], unsigned *position, unsigned value, unsigned count)
{
    while (count != 0) {
        const unsigned offset = *position & 7;
        const unsigned available = 8 - offset;
        const unsigned chunk = count < available ? count : available;
        bytes[*position >> 3] |= (uint8_t)((value & ((1U << chunk) - 1)) << offset);
        value >>= chunk;
        *position += chunk;
        count -= chunk;
    }
}

static void bc7_write_block(uint8_t bytes[16], unsigned index, const bc7_partition *partition, unsigned rotation,
    const uint8_t endpoints[3][4][2], const uint8_t pbits[3][2], const uint8_t weights[2][16])
{
    const bc7_mode *mode = &bc7_modes[index];
    unsigned position = 0, anchors = 0;
    memset(bytes, 0, 16);
    bc7_write_bits(bytes, &position, 1U << index, index + 1);
    bc7_write_bits(bytes, &position, partition->index, mode->partition_bits);
    if (mode->dual_plane) {
        bc7_write_bits(bytes, &position, rotation, 2);
    }
    for (unsigned c = 0; c < 4; ++c) {
        const unsigned bits = c == 3 ? mode->alpha_bits : mode->rgb_bits;
        for (unsigned subset = 0; subset < mode->subsets; ++subset) {
            for (unsigned end = 0; end < 2; ++end) {
                bc7_write_bits(bytes, &position, endpoints[subset][c][end], bits);
            }
        }
    }
    for (unsigned subset = 0; subset < mode->subsets; ++subset) {
        anchors |= 1U << partition->anchors[subset];
        if (mode->subset_bits || mode->endpoint_bits) {
            bc7_write_bits(bytes, &position, pbits[subset][0], 1);
        }
        if (mode->endpoint_bits) {
            bc7_write_bits(bytes, &position, pbits[subset][1], 1);
        }
    }
    for (unsigned plane = 0; plane < 1U + mode->dual_plane; ++plane) {
        for (unsigned i = 0; i < 16; ++i) {
            bc7_write_bits(bytes, &position, weights[plane][i], mode->weight_bits - ((anchors >> i) & 1U));
        }
    }
}

static void bc7_solid_color(uint8_t bytes[16], const uint8_t rgba[4])
{
    static const uint8_t weights[2][16] = {{1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}, {0}};
    uint8_t endpoints[3][4][2] = {0};
    for (unsigned c = 0; c < 3; ++c) {
        const int value = rgba[c];
        endpoints[0][c][0] = (uint8_t)(value >> 1);
        endpoints[0][c][1] = (uint8_t)((value >> 1) + (value < 128 && (value & 1)) -
            (value >= 128 && (value & 1) == 0));
    }
    endpoints[0][3][0] = endpoints[0][3][1] = rgba[3];
    bc7_write_block(bytes, 5, &(const bc7_partition){0}, 0, endpoints, (const uint8_t[3][2]){{0}}, weights);
}

static void bc7_quantize(const bc7_mode *mode, uint8_t endpoints[4][2], uint8_t pbits[2])
{
    const unsigned channels = mode->alpha_bits != 0 ? 4 : 3;
    const bool extra = mode->subset_bits || mode->endpoint_bits;
    unsigned best[2] = {UINT32_MAX, UINT32_MAX};
    uint8_t quantized[4][2] = {0};
    for (unsigned p = 0; p < 1U + extra; ++p) {
        uint8_t candidate[4][2];
        unsigned errors[2] = {0};
        for (unsigned c = 0; c < channels; ++c) {
            const unsigned bits = (c == 3 ? mode->alpha_bits : mode->rgb_bits) + extra;
            const unsigned scale = (1U << bits) - 1;
            for (unsigned end = 0; end < 2; ++end) {
                const unsigned value = endpoints[c][end];
                unsigned q = !extra ? (value * scale + 127) / 255 : (value * scale + 255 - p * 255) / 510;
                if (extra) {
                    if (q > scale / 2) {
                        q = scale / 2;
                    }
                    q = q * 2 + p;
                }
                const int error = (int)replicate_bits(q, bits, 8) - (int)value;
                errors[end] += (unsigned)(error * error);
                if (c == 3 && (value == 0 || value == 255) && error != 0 && extra) {
                    errors[end] += 512;
                }
                candidate[c][end] = (uint8_t)(q >> extra);
            }
        }
        for (unsigned end = 0; end < 2; ++end) {
            const unsigned error = mode->subset_bits ? errors[0] + errors[1] : errors[end];
            if (error < best[end]) {
                best[end] = error;
                pbits[end] = (uint8_t)p;
                for (unsigned c = 0; c < channels; ++c) {
                    quantized[c][end] = candidate[c][end];
                }
            }
        }
    }
    memcpy(endpoints, quantized, sizeof(quantized));
}

static void uastc_encode_bc7(uint8_t bytes[16], unsigned index, unsigned pattern, uint32_t subsets,
    unsigned second_channel, const uint8_t source_endpoints[3][4][2], uint8_t weights[2][16], bool alpha)
{
    static const uint8_t modes[] = {6,3,1,2,3,6,5,2,5,7,6,5,6,5,6,6,7,5,6};
    static const uint8_t to_four_3[] = {0,2,4,6,9,11,13,15};
    static const uint8_t to_four_5[] = {0,0,1,1,2,2,3,3,4,4,5,5,6,6,6,7,
        8,9,9,9,10,10,11,11,12,12,13,13,14,14,15,15};
    const unsigned bc7_index = modes[index];
    const bc7_mode *mode = &bc7_modes[bc7_index];
    const bc7_partition *partition = mode->subsets == 1 ? &(const bc7_partition){0} :
        index == 7 ? &bc7_uastc_split[pattern] : index == 3 ? &bc7_uastc_three[pattern] : &bc7_uastc_two[pattern];
    const unsigned source_bits = uastc_modes[index].weight_bits;
    for (unsigned i = 0; i < 16 && source_bits != mode->weight_bits; ++i) {
        if (bc7_index == 5) {
            weights[0][i] *= 3;
            weights[1][i] *= 3;
        } else {
            const unsigned value = weights[0][i];
            weights[0][i] = source_bits == 2 ? (uint8_t)(value * 5) :
                source_bits == 3 ? to_four_3[value] : to_four_5[value];
        }
    }
    const unsigned rotation = mode->dual_plane && second_channel < 3 ? second_channel + 1 : 0;
    uint8_t endpoints[3][4][2] = {0}, pbits[3][2] = {0};
    for (unsigned subset = 0; subset < mode->subsets; ++subset) {
        const unsigned anchor = partition->anchors[subset];
        const unsigned source = (subsets >> (anchor * 2)) & 3U;
        uint8_t *const color_weights = weights[0];
        const unsigned high = (1U << mode->weight_bits) - 1;
        const bool swap_color = color_weights[anchor] > high / 2;
        const bool swap_alpha = mode->dual_plane ? weights[1][anchor] > high / 2 : swap_color;
        for (unsigned c = 0; c < 4; ++c) {
            const unsigned chan = rotation == 0 ? c : c == 3 ? rotation - 1 : c == rotation - 1 ? 3 : c;
            const unsigned swap = c == 3 ? swap_alpha : swap_color;
            for (unsigned end = 0; end < 2; ++end) {
                endpoints[subset][c][end] = chan == 3 && !alpha ? 255 : source_endpoints[source][chan][end ^ swap];
            }
        }
        for (unsigned i = 0; i < 16; ++i) {
            if (((partition->subsets >> (i * 2)) & 3U) == subset) {
                if (swap_color) {
                    color_weights[i] = (uint8_t)(high - color_weights[i]);
                }
                if (mode->dual_plane && swap_alpha) {
                    weights[1][i] = (uint8_t)(high - weights[1][i]);
                }
            }
        }
        bc7_quantize(mode, endpoints[subset], pbits[subset]);
    }
    bc7_write_block(bytes, bc7_index, partition, rotation, endpoints, pbits, weights);
}

static void astc_write_endpoints(uint8_t bytes[16], unsigned position, const uastc_mode *mode,
    const uint8_t *endpoints, unsigned count)
{
    static const uint8_t trits[243] = {
        0, 1, 2, 4, 5, 6, 8, 9, 10, 16, 17, 18, 20, 21, 22, 24,
        25, 26, 3, 7, 11, 19, 23, 27, 12, 13, 14, 32, 33, 34, 36, 37,
        38, 40, 41, 42, 48, 49, 50, 52, 53, 54, 56, 57, 58, 35, 39, 43,
        51, 55, 59, 44, 45, 46, 64, 65, 66, 68, 69, 70, 72, 73, 74, 80,
        81, 82, 84, 85, 86, 88, 89, 90, 67, 71, 75, 83, 87, 91, 76, 77,
        78, 128, 129, 130, 132, 133, 134, 136, 137, 138, 144, 145, 146, 148, 149, 150,
        152, 153, 154, 131, 135, 139, 147, 151, 155, 140, 141, 142, 160, 161, 162, 164,
        165, 166, 168, 169, 170, 176, 177, 178, 180, 181, 182, 184, 185, 186, 163, 167,
        171, 179, 183, 187, 172, 173, 174, 192, 193, 194, 196, 197, 198, 200, 201, 202,
        208, 209, 210, 212, 213, 214, 216, 217, 218, 195, 199, 203, 211, 215, 219, 204,
        205, 206, 96, 97, 98, 100, 101, 102, 104, 105, 106, 112, 113, 114, 116, 117,
        118, 120, 121, 122, 99, 103, 107, 115, 119, 123, 108, 109, 110, 224, 225, 226,
        228, 229, 230, 232, 233, 234, 240, 241, 242, 244, 245, 246, 248, 249, 250, 227,
        231, 235, 243, 247, 251, 236, 237, 238, 28, 29, 30, 60, 61, 62, 92, 93,
        94, 156, 157, 158, 188, 189, 190, 220, 221, 222, 31, 63, 95, 159, 191, 223,
        124, 125, 126,
    };
    static const uint8_t quints[125] = {
        0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 16, 17, 18, 19, 20, 24,
        25, 26, 27, 28, 5, 13, 21, 29, 6, 32, 33, 34, 35, 36, 40, 41,
        42, 43, 44, 48, 49, 50, 51, 52, 56, 57, 58, 59, 60, 37, 45, 53,
        61, 14, 64, 65, 66, 67, 68, 72, 73, 74, 75, 76, 80, 81, 82, 83,
        84, 88, 89, 90, 91, 92, 69, 77, 85, 93, 22, 96, 97, 98, 99, 100,
        104, 105, 106, 107, 108, 112, 113, 114, 115, 116, 120, 121, 122, 123, 124, 101,
        109, 117, 125, 30, 102, 103, 70, 71, 38, 110, 111, 78, 79, 46, 118, 119,
        86, 87, 54, 126, 127, 94, 95, 62, 39, 47, 55, 63, 7,
    };
    if (mode->radix == 0) {
        for (unsigned i = 0; i < count; ++i) {
            bc7_write_bits(bytes, &position, endpoints[i], mode->endpoint_bits);
        }
        return;
    }
    const bool ternary = mode->radix == 3;
    const unsigned group = ternary ? 5 : 3;
    const uint8_t *interleave = ternary ? (const uint8_t[]){2,2,1,2,1} : (const uint8_t[]){3,2,2};
    const unsigned mask = (1U << mode->endpoint_bits) - 1U;
    for (unsigned offset = 0; offset < count; offset += group) {
        const unsigned values = count - offset < group ? count - offset : group;
        unsigned index = 0;
        for (unsigned i = values; i-- > 0;) {
            index = index * mode->radix + (endpoints[offset + i] >> mode->endpoint_bits);
        }
        unsigned packed = ternary ? trits[index] : quints[index];
        for (unsigned i = 0; i < values; ++i) {
            bc7_write_bits(bytes, &position, endpoints[offset + i] & mask, mode->endpoint_bits);
            bc7_write_bits(bytes, &position, packed, interleave[i]);
            packed >>= interleave[i];
        }
    }
}

static void uastc_encode_astc(uint8_t bytes[16], unsigned index, unsigned pattern, uint32_t subsets,
    unsigned second_channel, const uint8_t endpoints[3][4][2], uint8_t *codes, const uint8_t weights[2][16])
{
    static const uint16_t block_modes[] = {578,66,83,66,66,83,1090,66,0,66,578,1090,83,1089,66,578,66,1090,595};
    static const uint16_t two_subsets[] = {28,20,16,29,91,9,107,72,149,204,50,114,496,17,78,39,
        252,828,43,156,116,210,476,273,684,359,246,195,694,524};
    static const uint16_t split_subsets[] = {36,48,61,137,161,183,226,281,302,307,479,495,593,594,605,799,812,988,993};
    static const uint16_t three_subsets[] = {260,74,32,156,183,15,745,0,335,902,254};
    const uastc_mode *mode = &uastc_modes[index];
    const unsigned endpoint_mode = mode->channels == 2 ? 4 : mode->channels == 3 ? 8 : 12;
    unsigned position = 0;
    memset(bytes, 0, 16);
    bc7_write_bits(bytes, &position, block_modes[index], 11);
    bc7_write_bits(bytes, &position, mode->subsets - 1U, 2);
    if (mode->subsets > 1) {
        const uint16_t *seeds = index == 3 ? three_subsets : index == 7 ? split_subsets : two_subsets;
        bc7_write_bits(bytes, &position, seeds[pattern], 10);
        bc7_write_bits(bytes, &position, endpoint_mode << 2, 6);
    } else {
        bc7_write_bits(bytes, &position, endpoint_mode, 4);
    }
    bool invert[3] = {false};
    if (endpoint_mode != 4) {
        for (unsigned subset = 0; subset < mode->subsets; ++subset) {
            const uint8_t (*color)[2] = endpoints[subset];
            invert[subset] = color[0][0] + color[1][0] + color[2][0] > color[0][1] + color[1][1] + color[2][1];
            if (invert[subset]) {
                for (unsigned c = 0; c < mode->channels; ++c) {
                    uint8_t *pair = codes + 2U * (subset * mode->channels + c);
                    const uint8_t low = pair[0];
                    pair[0] = pair[1];
                    pair[1] = low;
                }
            }
        }
    }
    astc_write_endpoints(bytes, position, mode, codes, mode->subsets * mode->channels * 2U);
    unsigned weight_bit = 128;
    const unsigned mask = (1U << mode->weight_bits) - 1U;
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned subset = (subsets >> (2U * i)) & 3U;
        for (unsigned plane = 0; plane < 1U + mode->dual_plane; ++plane) {
            const unsigned weight = invert[subset] ? mask - weights[plane][i] : weights[plane][i];
            for (unsigned bit = 0; bit < mode->weight_bits; ++bit) {
                const unsigned offset = --weight_bit;
                bytes[offset / 8U] |= (uint8_t)(((weight >> bit) & 1U) << (offset % 8U));
            }
        }
    }
    if (mode->dual_plane) {
        position = weight_bit - 2U;
        bc7_write_bits(bytes, &position, second_channel, 2);
    }
}

static bool uastc_decode_block(const uint8_t block[16], bool srgb, bool alpha, uint8_t pixels[16][4],
    uint8_t *bc7, uint8_t *astc, unsigned *decoded_mode)
{
    unsigned index = 0;
    while (index < sizeof(uastc_modes) / sizeof(*uastc_modes) &&
        (block[0] & ((1U << uastc_modes[index].bits) - 1)) != uastc_modes[index].code) {
        ++index;
    }
    if (index == sizeof(uastc_modes) / sizeof(*uastc_modes)) {
        return false;
    }
    *decoded_mode = index;
    const uastc_mode *mode = &uastc_modes[index];
    unsigned position = mode->bits;
    if (index == 8) {
        for (unsigned c = 0; c < 4; ++c) {
            pixels[0][c] = (uint8_t)uastc_read(block, &position, 8);
        }
        for (unsigned i = 1; i < 16; ++i) {
            memcpy(pixels[i], pixels[0], 4);
        }
        if (bc7 != NULL) {
            const uint8_t *color = pixels[0];
            bc7_solid_color(bc7, (const uint8_t[]){color[0], color[1], color[2], alpha ? color[3] : 255});
        }
        if (astc != NULL) {
            memcpy(astc, (const uint8_t[]){0xfc,0xfd,0xff,0xff,0xff,0xff,0xff,0xff}, 8);
            for (unsigned c = 0; c < 4; ++c) {
                astc[8U + 2U*c] = astc[9U + 2U*c] = pixels[0][c];
            }
        }
        return true;
    }
    position += mode->hints;
    uint32_t partitions = 0;
    unsigned pattern = 0;
    if (mode->subsets > 1) {
        pattern = uastc_read(block, &position, mode->subsets == 3 ? 4 : 5);
        const uint32_t *table = mode->subsets == 3 ? uastc_three_subsets :
            index == 7 ? uastc_mode7_subsets : uastc_two_subsets;
        const unsigned count = mode->subsets == 3 ? 11 : index == 7 ? 19 : 30;
        if (pattern >= count) {
            return false;
        }
        partitions = table[pattern];
    }
    const unsigned second_channel = !mode->dual_plane ? 4 : index == 17 ? 3 : uastc_read(block, &position, 2);
    const unsigned endpoint_count = mode->subsets * mode->channels * 2;
    uint8_t digits[24] = {0}, codes[24];
    if (mode->radix != 0) {
        static const uint8_t trit_bits[] = {0,2,4,5,7,8}, quint_bits[] = {0,3,5,7};
        const unsigned group = mode->radix == 3 ? 5 : 3;
        const uint8_t *lengths = mode->radix == 3 ? trit_bits : quint_bits;
        for (unsigned i = 0; i < endpoint_count;) {
            const unsigned left = endpoint_count - i;
            const unsigned count = left < group ? left : group;
            unsigned packed = uastc_read(block, &position, lengths[count]);
            for (unsigned j = 0; j < count; ++j) {
                digits[i++] = (uint8_t)(packed % mode->radix);
                packed /= mode->radix;
            }
        }
    }
    uint8_t endpoints[3][4][2];
    memset(endpoints, 255, sizeof(endpoints));
    unsigned digit = 0;
    for (unsigned subset = 0; subset < mode->subsets; ++subset) {
        for (unsigned c = 0; c < mode->channels; ++c) {
            const unsigned channel = mode->channels == 2 && c == 1 ? 3 : c;
            for (unsigned end = 0; end < 2; ++end) {
                const unsigned value = uastc_read(block, &position, mode->endpoint_bits);
                codes[digit] = (uint8_t)((digits[digit] << mode->endpoint_bits) | value);
                endpoints[subset][channel][end] = (uint8_t)(mode->radix != 0 ?
                    mode->endpoints[codes[digit]] :
                    replicate_bits(value, mode->endpoint_bits, 8));
                ++digit;
            }
        }
        if (mode->channels == 2) {
            memcpy(endpoints[subset][1], endpoints[subset][0], 2);
            memcpy(endpoints[subset][2], endpoints[subset][0], 2);
        }
    }
    uint8_t weights[2][16];
    unsigned seen = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned subset = (partitions >> (i * 2)) & 3U;
        const unsigned bits = mode->weight_bits - ((seen & (1U << subset)) == 0);
        seen |= 1U << subset;
        const unsigned first = uastc_read(block, &position, bits);
        const unsigned second = mode->dual_plane ? uastc_read(block, &position, bits) : 0;
        weights[0][i] = (uint8_t)first;
        weights[1][i] = (uint8_t)second;
        for (unsigned c = 0; c < 4; ++c) {
            unsigned weight = replicate_bits(c == second_channel ? second : first, mode->weight_bits, 6);
            weight += weight > 32;
            const unsigned low = endpoints[subset][c][0], high = endpoints[subset][c][1];
            const unsigned lo = (low << 8) | (srgb ? 128 : low);
            const unsigned hi = (high << 8) | (srgb ? 128 : high);
            pixels[i][c] = (uint8_t)((lo * (64 - weight) + hi * weight + 32) >> 14);
        }
    }
    if (position <= 128 && astc != NULL) {
        uastc_encode_astc(astc, index, pattern, partitions, second_channel, endpoints, codes, weights);
    }
    if (position <= 128 && bc7 != NULL) {
        uastc_encode_bc7(bc7, index, pattern, partitions, second_channel, endpoints, weights, alpha);
    }
    return position <= 128;
}

static const int16_t etc_modifiers[8][4] = {{-8,-2,2,8},{-17,-5,5,17},{-29,-9,9,29},{-42,-13,13,42},
    {-60,-18,18,60},{-80,-24,24,80},{-106,-33,33,106},{-183,-47,47,183}};

static uint8_t etc_sample(int base, int modifier)
{
    const int value = base + modifier;
    return (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
}

static void etc_write_selectors(uint8_t bytes[4], const uint8_t selectors[4])
{
    static const uint8_t codes[] = {3,2,0,1};
    uint32_t packed = 0;
    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < 4; ++x) {
            const unsigned code = codes[(selectors[y] >> (2U*x)) & 3U];
            const unsigned shift = 4U*x+y;
            packed |= (code & 1U) << shift | (code >> 1U) << (16U+shift);
        }
    }
    for (unsigned i = 0; i < 4U; ++i) {
        bytes[i] = (uint8_t)(packed >> (24U - 8U*i));
    }
}

static int etc_bias_delta(unsigned bias, unsigned subset, unsigned channel)
{
    static const uint8_t single[32] = {
        [2]=1,[5]=2,[6]=3,[7]=4,[11]=5,[15]=6,
        [18]=7,[19]=8,[20]=9,[21]=10,[24]=11,[8]=12,
    };
    if (single[bias] != 0) {
        const unsigned rule = single[bias] - 1U;
        return subset == rule / 6U && channel == rule % 3U ? (rule % 6U < 3U ? -1 : 1) : 0;
    }
    switch (bias) {
        case 10: return -2;
        case 27: case 30: return subset == 0 ? -1 : 0;
        case 28: return subset == 0 ? 1 : -1;
        case 29: return subset == 0 ? 1 : 0;
        case 31: return subset == 0 ? 0 : 1;
        default: return (int)(bias / (const unsigned[]){1,3,9}[channel] % 3U) - 1;
    }
}

static unsigned etc_biased_base(int base, int limit, int delta)
{
    if (base == 0) {
        return delta == -2 ? 3U : (unsigned)(delta + 1);
    }
    if (base == limit) {
        return (unsigned)(base + delta - 1);
    }
    return (unsigned)(base + delta < 0 || base + delta > limit ? base - delta : base + delta);
}

static void etc_encode_solid(uint8_t bytes[8], const uint8_t pixel[4])
{
    unsigned best = UINT32_MAX;
    for (unsigned table = 0; table < 8U; ++table) {
        for (unsigned code = 0; code < 4U; ++code) {
            const int modifier = etc_modifiers[table][code];
            uint8_t bases[3];
            unsigned error = 0;
            for (unsigned c = 0; c < 3; ++c) {
                const unsigned original = etc_sample(pixel[c], -modifier);
                const unsigned base = (original * 31U + 127U) / 255U;
                const int delta = pixel[c] - etc_sample((int)replicate_bits(base, 5, 8), modifier);
                error += (unsigned)(delta * delta);
                bases[c] = (uint8_t)(base << 3U);
            }
            if (error < best) {
                best = error;
                memcpy(bytes, bases, sizeof(bases));
                bytes[3] = (uint8_t)(table << 5U | table << 2U | 2U);
                const uint8_t row = (uint8_t)(code * 85U);
                etc_write_selectors(bytes + 4, (const uint8_t[]){row,row,row,row});
            }
        }
        if (best == 0) {
            break;
        }
    }
}

static unsigned etc_encode_rgb(uint8_t bytes[8], const uint8_t block[16], unsigned index, const uint8_t pixels[16][4])
{
    if (index == 8) {
        etc_encode_solid(bytes, pixels[0]);
        return 0;
    }
    const bool has_bias = index < 10U || index > 12U;
    unsigned position = uastc_modes[index].bits + 1U + has_bias;
    const unsigned flip = uastc_read(block, &position, 1);
    const unsigned differential = uastc_read(block, &position, 1);
    const unsigned table0 = uastc_read(block, &position, 3);
    const unsigned table1 = uastc_read(block, &position, 3);
    const unsigned bias = has_bias ? uastc_read(block, &position, 5) : 0;
    const unsigned alpha_hint = uastc_modes[index].channels != 3 ? uastc_read(block, &position, 8) : 0;
    const unsigned split = flip != 0 ? 3U : 1U;
    const unsigned precision = 4U + differential;
    const unsigned limit = (1U << precision) - 1U;
    unsigned bases[2][3] = {{0}};
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned subset = (i >> split) & 1U;
        for (unsigned c = 0; c < 3; ++c) {
            bases[subset][c] += pixels[i][c];
        }
    }
    for (unsigned c = 0; c < 3; ++c) {
        for (unsigned subset = 0; subset < 2; ++subset) {
            const unsigned average = (bases[subset][c] * limit + 1020U) / 2040U;
            bases[subset][c] = has_bias ? etc_biased_base((int)average, (int)limit,
                etc_bias_delta(bias, subset, c)) : average;
        }
        unsigned second = bases[1][c];
        if (differential != 0) {
            const int delta = (int)second - (int)bases[0][c];
            const int limited = delta < -4 ? -4 : delta > 3 ? 3 : delta;
            bases[1][c] = (unsigned)((int)bases[0][c] + limited);
            second = (unsigned)limited & 7U;
        }
        bytes[c] = (uint8_t)((bases[0][c] << (8U - precision)) | second);
    }
    bytes[3] = (uint8_t)(table0 << 5 | table1 << 2 | differential << 1 | flip);
    uint8_t palette[2][4][3];
    for (unsigned subset = 0; subset < 2; ++subset) {
        const unsigned table = subset == 0 ? table0 : table1;
        for (unsigned code = 0; code < 4; ++code) {
            for (unsigned c = 0; c < 3; ++c) {
                const int base = (int)replicate_bits(bases[subset][c], precision, 8);
                palette[subset][code][c] = etc_sample(base, etc_modifiers[table][code]);
            }
        }
    }
    uint8_t selectors[4] = {0};
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned subset = (i >> split) & 1U;
        unsigned best = UINT32_MAX, nearest = 0;
        for (unsigned code = 0; code < 4; ++code) {
            unsigned error = 0;
            for (unsigned c = 0; c < 3; ++c) {
                const int delta = pixels[i][c] - palette[subset][code][c];
                error += (unsigned)(delta * delta);
            }
            if (error < best) {
                nearest = code;
                best = error;
            }
        }
        selectors[i / 4U] |= (uint8_t)(nearest << (2U*(i % 4U)));
    }
    etc_write_selectors(bytes + 4, selectors);
    return alpha_hint;
}

static void etc_encode_alpha(uint8_t bytes[8], const uint8_t alpha[16], unsigned hint)
{
    static const int8_t modifiers[16][8] = {
        {-3,-6,-9,-15,2,5,8,14},{-3,-7,-10,-13,2,6,9,12},{-2,-5,-8,-13,1,4,7,12},{-2,-4,-6,-13,1,3,5,12},
        {-3,-6,-8,-12,2,5,7,11},{-3,-7,-9,-11,2,6,8,10},{-4,-7,-8,-11,3,6,7,10},{-3,-5,-8,-11,2,4,7,10},
        {-2,-6,-8,-10,1,5,7,9},{-2,-5,-8,-10,1,4,7,9},{-2,-4,-8,-10,1,3,7,9},{-2,-5,-7,-10,1,4,6,9},
        {-3,-4,-7,-10,2,3,6,9},{-1,-2,-3,-10,0,1,2,9},{-4,-6,-8,-9,3,5,7,8},{-3,-5,-7,-9,2,4,6,8},
    };
    int minimum = 255, maximum = 0;
    for (unsigned i = 0; i < 16; ++i) {
        if (alpha[i] < minimum) {
            minimum = alpha[i];
        }
        if (alpha[i] > maximum) {
            maximum = alpha[i];
        }
    }
    const int range = maximum - minimum;
    if (range == 0) {
        memcpy(bytes, (const uint8_t[]){alpha[0],0x1d,0x92,0x49,0x24,0x92,0x49,0x24}, 8);
        return;
    }
    unsigned best = UINT32_MAX;
    const unsigned hinted_scale = hint >> 4;
    const unsigned first_table = hinted_scale != 0 ? hint & 15U : 0;
    const unsigned table_count = hinted_scale != 0 ? 1U : 16U;
    for (unsigned table = first_table; table < first_table + table_count; ++table) {
        const int low = -modifiers[table][3], span = low + modifiers[table][7];
        const int multiplier = (range + span/2) / span;
        const int scale = hinted_scale != 0 ? (int)hinted_scale : multiplier != 0 ? multiplier : 1;
        const int base = minimum + (range*low + span/2) / span;
        uint8_t palette[8];
        for (unsigned code = 0; code < 8; ++code) {
            palette[code] = etc_sample(base, scale*modifiers[table][code]);
        }
        uint64_t selectors = 0;
        unsigned score = 0;
        for (unsigned i = 0; i < 16; ++i) {
            unsigned nearest = 0, minimum_error = UINT32_MAX;
            for (unsigned code = 0; code < 8; ++code) {
                const int delta = alpha[i] - palette[code];
                const unsigned error = (unsigned)(delta * delta);
                if (error < minimum_error) {
                    nearest = code;
                    minimum_error = error;
                }
            }
            score += minimum_error;
            selectors |= (uint64_t)nearest << (45U - 3U*(4U*(i % 4U)+i / 4U));
        }
        if (score < best) {
            best = score;
            bytes[0] = (uint8_t)base;
            bytes[1] = (uint8_t)((unsigned)scale << 4 | table);
            for (unsigned i = 0; i < 6; ++i) {
                bytes[i+2] = (uint8_t)(selectors >> (40U-8U*i));
            }
        }
        if (best == 0) {
            break;
        }
    }
}

static sulfur_status uastc_decode_level(uint8_t *out, const ktx2_level *level,
    bool srgb, unsigned channels, uint8_t *bc7, uint8_t *astc, uint8_t *etc, const asset_deadline *deadline)
{
    const uint8_t *blocks = level->bytes;
    for (size_t y = 0; y < level->height; y += 4) {
        const sulfur_status status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (size_t x = 0; x < level->width; x += 4, blocks += 16) {
            uint8_t pixels[16][4];
            unsigned mode;
            if (!uastc_decode_block(blocks, srgb, channels == 3, pixels, bc7, astc, &mode)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (bc7 != NULL) {
                bc7 += 16;
            }
            if (astc != NULL) {
                astc += 16;
            }
            if (etc != NULL) {
                const bool second_channel = channels == 3 || channels == 5;
                const unsigned hint = etc_encode_rgb(etc + (second_channel ? 8U : 0U), blocks, mode, pixels);
                if (second_channel) {
                    uint8_t alpha[16];
                    for (unsigned i = 0; i < 16; ++i) {
                        alpha[i] = pixels[i][3];
                    }
                    etc_encode_alpha(etc, alpha, hint);
                }
                etc += second_channel ? 16U : 8U;
            }
            if (channels != 3) {
                for (unsigned i = 0; i < 16; ++i) {
                    if (channels == 5) {
                        pixels[i][1] = pixels[i][3];
                    }
                    pixels[i][3] = 255;
                }
            }
            const size_t columns = level->width - x < 4 ? level->width - x : 4;
            for (size_t row = 0; row < 4 && y + row < level->height; ++row) {
                memcpy(out + ((y + row) * level->width + x) * 4, pixels + row * 4, columns * 4);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

enum { ETC1S_SYMBOLS = 16383 };

typedef struct etc1s_huffman {
    uint16_t counts[17], symbols[ETC1S_SYMBOLS];
} etc1s_huffman;

typedef struct etc1s_codebook {
    etc1s_huffman tables[4];
    uint8_t lengths[ETC1S_SYMBOLS];
    uint8_t (*endpoints)[4], (*selectors)[4];
    unsigned endpoint_count, selector_count, history_size;
    const uint8_t *descriptors;
} etc1s_codebook;

static bool etc1s_read_table(deflate_bits *bits, etc1s_huffman *table, uint8_t lengths[ETC1S_SYMBOLS])
{
    static const uint8_t order[] = {17,18,19,20,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15,16};
    uint32_t symbols, codes;
    if (!bits_read(bits, 14, &symbols)) {
        return false;
    }
    if (symbols == 0) {
        memset(table->counts, 0, sizeof(table->counts));
        return true;
    }
    if (!bits_read(bits, 5, &codes) || codes == 0 || codes > sizeof(order)) {
        return false;
    }
    uint8_t sizes[21] = {0};
    for (unsigned i = 0; i < codes; ++i) {
        uint32_t value;
        if (!bits_read(bits, 3, &value)) {
            return false;
        }
        sizes[order[i]] = (uint8_t)value;
    }
    uint16_t counts[8], runs[21];
    if (!huff_build_codes(counts, runs, 7, sizes, 21, true, false)) {
        return false;
    }
    for (unsigned index = 0; index < symbols;) {
        uint16_t code;
        if (!huff_decode_codes(bits, counts, runs, 7, &code)) {
            return false;
        }
        if (code <= 16) {
            lengths[index++] = (uint8_t)code;
        } else {
            const unsigned widths[] = {3,7,2,7}, minimum[] = {3,11,3,7};
            uint32_t count;
            if (!bits_read(bits, widths[code - 17], &count) || (code >= 19 && (index == 0 || lengths[index - 1] == 0))) {
                return false;
            }
            count += minimum[code - 17];
            if (count > symbols - index) {
                return false;
            }
            memset(lengths + index, code < 19 ? 0 : lengths[index - 1], count);
            index += count;
        }
    }
    return huff_build_codes(table->counts, table->symbols, 16, lengths, symbols, true, false);
}

static bool etc1s_symbol(deflate_bits *bits, const etc1s_huffman *table, uint16_t *symbol)
{
    return huff_decode_codes(bits, table->counts, table->symbols, 16, symbol);
}

static bool etc1s_vlc(deflate_bits *bits, unsigned width, uint32_t *value)
{
    *value = 0;
    const uint32_t mask = (1U << width) - 1;
    for (unsigned offset = 0; offset < 32; offset += width) {
        uint32_t chunk;
        if (!bits_read(bits, width + 1, &chunk) || (chunk & mask) > (UINT32_MAX >> offset)) {
            return false;
        }
        *value |= (chunk & mask) << offset;
        if (chunk <= mask) {
            return true;
        }
    }
    return false;
}

static sulfur_status etc1s_prepare(etc1s_codebook *book, const uint8_t *global, size_t global_size, size_t images,
    const asset_deadline *deadline)
{
    const size_t descriptors = 20 + images * 20;
    if (global_size <= descriptors || asset_read_le(global + 16, 4) != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t endpoint_size = asset_read_le(global + 4, 4), selector_size = asset_read_le(global + 8, 4);
    if (endpoint_size > global_size - descriptors || selector_size > global_size - descriptors - endpoint_size ||
        asset_read_le(global + 12, 4) != global_size - descriptors - endpoint_size - selector_size) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    book->descriptors = global + 20;
    deflate_bits endpoints = {.data = global + descriptors, .size = endpoint_size};
    for (unsigned t = 0; t < 4; ++t) {
        if (!etc1s_read_table(&endpoints, &book->tables[t], book->lengths)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    uint32_t gray;
    if (!bits_read(&endpoints, 1, &gray)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    unsigned previous[4] = {16,16,16,0};
    for (unsigned i = 0; i < book->endpoint_count; ++i) {
        if ((i & 1023) == 0) {
            const sulfur_status status = asset_deadline_status(deadline);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        uint16_t delta;
        if (!etc1s_symbol(&endpoints, &book->tables[3], &delta)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        previous[3] = (previous[3] + delta) & 7;
        book->endpoints[i][3] = (uint8_t)previous[3];
        for (unsigned c = 0; c < (gray != 0 ? 1U : 3U); ++c) {
            const unsigned t = previous[c] < 10 ? 0 : previous[c] < 22 ? 1 : 2;
            if (!etc1s_symbol(&endpoints, &book->tables[t], &delta)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            previous[c] = (previous[c] + delta) & 31;
        }
        for (unsigned c = 0; c < 3; ++c) {
            book->endpoints[i][c] = (uint8_t)previous[gray != 0 ? 0 : c];
        }
    }
    deflate_bits selectors = {.data = endpoints.data + endpoint_size, .size = selector_size};
    uint32_t selector_mode;
    if (!bits_read(&selectors, 3, &selector_mode) || (selector_mode & 3) != 0 ||
        (selector_mode == 0 && !etc1s_read_table(&selectors, &book->tables[0], book->lengths))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (unsigned i = 0; i < book->selector_count; ++i) {
        if ((i & 1023) == 0) {
            const sulfur_status status = asset_deadline_status(deadline);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        for (unsigned row = 0; row < 4; ++row) {
            uint32_t value;
            if (i == 0 || selector_mode != 0) {
                if (!bits_read(&selectors, 8, &value)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            } else {
                uint16_t delta;
                if (!etc1s_symbol(&selectors, &book->tables[0], &delta) || delta > 255) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                value = book->selectors[i - 1][row] ^ delta;
            }
            book->selectors[i][row] = (uint8_t)value;
        }
    }
    deflate_bits tables = {.data = selectors.data + selector_size,
        .size = global_size - descriptors - endpoint_size - selector_size};
    for (unsigned t = 0; t < 4; ++t) {
        if (!etc1s_read_table(&tables, &book->tables[t], book->lengths)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return bits_read(&tables, 13, &book->history_size) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static void etc1s_write_block(uint8_t *out, size_t width, size_t height, size_t x, size_t y,
    const uint8_t endpoint[4], const uint8_t selector[4], unsigned channel)
{
    for (unsigned row = 0; row < 4 && y + row < height; ++row) {
        for (unsigned column = 0; column < 4 && x + column < width; ++column) {
            uint8_t *pixel = out + ((y + row) * width + x + column) * 4;
            const unsigned code = (selector[row] >> (column * 2)) & 3;
            const int modifier = etc_modifiers[endpoint[3]][code];
            const unsigned channels = channel == 0 ? 3 : 1;
            for (unsigned c = 0; c < channels; ++c) {
                const unsigned base = replicate_bits(endpoint[c], 5, 8);
                pixel[channel + c] = etc_sample((int)base, modifier);
            }
            if (channel == 0) {
                pixel[3] = 255;
            }
        }
    }
}

static sulfur_status etc1s_decode_slice(const etc1s_codebook *book, const ktx2_level *level, deflate_bits *bits,
    uint8_t *out, unsigned channel, uint16_t *scratch, uint8_t *etc, unsigned etc_bytes,
    const asset_deadline *deadline)
{
    const size_t columns = (level->width + 3) / 4, rows = (level->height + 3) / 4;
    uint16_t *history = scratch + 2 * columns;
    uint8_t *next_predictors = (uint8_t *)(history + book->history_size);
    memset(history, 0, book->history_size * sizeof(*history));
    unsigned rover = book->history_size / 2;
    uint64_t selector_run = 0, predictor_run = 0;
    unsigned prior_endpoint = 0, prior_predictors = 0, predictors = 0;
    for (size_t y = 0; y < rows; ++y) {
        const sulfur_status status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint16_t *current = scratch + (y & 1) * columns;
        const uint16_t *above = scratch + ((y + 1) & 1) * columns;
        for (size_t x = 0; x < columns; ++x) {
            if ((x & 1) == 0) {
                if ((y & 1) == 0) {
                    if (predictor_run != 0) {
                        --predictor_run;
                    } else {
                        uint16_t symbol;
                        if (!etc1s_symbol(bits, &book->tables[0], &symbol) || symbol > 256) {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                        if (symbol == 256) {
                            uint32_t run;
                            if ((x == 0 && y == 0) || !etc1s_vlc(bits, 4, &run)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            predictor_run = (uint64_t)run + 2;
                        } else {
                            prior_predictors = symbol;
                        }
                    }
                    predictors = prior_predictors;
                    next_predictors[x / 2] = (uint8_t)(predictors >> 4);
                } else {
                    predictors = next_predictors[x / 2];
                }
            }
            const unsigned prediction = predictors & 3;
            predictors >>= 2;
            if (prediction == 3) {
                uint16_t delta;
                if (!etc1s_symbol(bits, &book->tables[1], &delta) || delta >= book->endpoint_count) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                prior_endpoint = (prior_endpoint + delta) % book->endpoint_count;
            } else if (prediction != 0 && y != 0 && (prediction != 2 || x != 0)) {
                prior_endpoint = above[x - (prediction == 2)];
            } else if (prediction != 0 || x == 0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            current[x] = (uint16_t)prior_endpoint;

            uint16_t selector = (uint16_t)book->selector_count;
            if (selector_run != 0) {
                --selector_run;
            } else {
                if (!etc1s_symbol(bits, &book->tables[2], &selector)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (selector == book->selector_count + book->history_size) {
                    uint16_t symbol;
                    uint32_t run = 0;
                    if (!etc1s_symbol(bits, &book->tables[3], &symbol) || symbol > 63 ||
                        (symbol == 63 && !etc1s_vlc(bits, 7, &run))) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    selector_run = (uint64_t)(symbol == 63 ? run : symbol) + 2;
                    selector = (uint16_t)book->selector_count;
                }
            }
            if (selector >= book->selector_count) {
                const unsigned history_index = selector - book->selector_count;
                if (history_index >= book->history_size) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                selector = history[history_index];
                history[history_index] = history[history_index / 2];
                history[history_index / 2] = selector;
            } else if (book->history_size != 0) {
                history[rover++] = selector;
                if (rover == book->history_size) {
                    rover = book->history_size / 2;
                }
            }
            const uint8_t *endpoint = book->endpoints[prior_endpoint];
            const uint8_t *indices = book->selectors[selector];
            etc1s_write_block(out, level->width, level->height, x * 4, y * 4, endpoint, indices, channel);
            if (etc != NULL) {
                uint8_t *block = etc + (y * columns + x) * etc_bytes;
                if (channel == 0) {
                    for (unsigned c = 0; c < 3; ++c) {
                        block[c] = (uint8_t)(endpoint[c] << 3);
                    }
                    block[3] = (uint8_t)(endpoint[3] << 5 | endpoint[3] << 2 | 2U);
                    etc_write_selectors(block + 4, indices);
                } else {
                    uint8_t alpha[16];
                    const int base = (int)replicate_bits(endpoint[0], 5, 8);
                    for (unsigned i = 0; i < 16; ++i) {
                        const unsigned code = (indices[i / 4U] >> (2U*(i % 4U))) & 3U;
                        alpha[i] = etc_sample(base, etc_modifiers[endpoint[3]][code]);
                    }
                    etc_encode_alpha(block, alpha, 0);
                }
            }
        }
    }
    return selector_run == 0 && predictor_run == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status etc1s_decode_level(const etc1s_codebook *book, const ktx2_level *level, size_t index,
    unsigned second_channel, uint8_t *out, uint16_t *scratch, uint8_t *etc, const asset_deadline *deadline)
{
    const uint8_t *description = book->descriptors + index * 20;
    if (asset_read_le(description, 4) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (unsigned slice = 0; slice < 2; ++slice) {
        const size_t offset = asset_read_le(description + 4 + slice * 8, 4);
        const size_t length = asset_read_le(description + 8 + slice * 8, 4);
        if (slice == 1 && second_channel == 0) {
            return offset == 0 && length == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (offset > level->encoded || length == 0 || length > level->encoded - offset) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        deflate_bits bits = {.data = level->bytes + offset, .size = length};
        uint8_t *blocks = etc != NULL && slice == 0 && second_channel != 0 ? etc + 8 : etc;
        const sulfur_status status = etc1s_decode_slice(book, level, &bits, out, slice == 0 ? 0 : second_channel,
            scratch, blocks, second_channel != 0 ? 16U : 8U, deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status etc1s_encode_bc7(const uint8_t *rgba, const ktx2_level *level,
    uint8_t *bc7, const asset_deadline *deadline)
{
    static const unsigned interpolation[] = {0, 21, 43, 64};
    for (size_t y = 0; y < level->height; y += 4) {
        const sulfur_status status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (size_t x = 0; x < level->width; x += 4, bc7 += 16) {
            const uint8_t *pixels[16];
            unsigned minimum = UINT32_MAX, maximum = 0, alpha_min = 255, alpha_max = 0;
            const uint8_t *low = rgba + (y * level->width + x) * 4, *high = low;
            for (unsigned i = 0; i < 16; ++i) {
                const size_t col = x + i % 4, row = y + i / 4;
                const uint8_t *pixel = rgba + 4 * ((row < level->height ? row : level->height - 1) *
                    level->width + (col < level->width ? col : level->width - 1));
                pixels[i] = pixel;
                const unsigned sum = (unsigned)pixel[0] + pixel[1] + pixel[2];
                if (sum < minimum) {
                    minimum = sum;
                    low = pixel;
                }
                if (sum > maximum) {
                    maximum = sum;
                    high = pixel;
                }
                alpha_min = pixel[3] < alpha_min ? pixel[3] : alpha_min;
                alpha_max = pixel[3] > alpha_max ? pixel[3] : alpha_max;
            }
            if (minimum == maximum && alpha_min == alpha_max) {
                bc7_solid_color(bc7, low);
                continue;
            }
            uint8_t endpoints[3][4][2] = {0}, weights[2][16] = {0};
            const uint8_t pbits[3][2] = {0};
            for (unsigned c = 0; c < 3; ++c) {
                endpoints[0][c][0] = (uint8_t)((low[c] * 127 + 127) / 255);
                endpoints[0][c][1] = (uint8_t)((high[c] * 127 + 127) / 255);
            }
            endpoints[0][3][0] = (uint8_t)alpha_min;
            endpoints[0][3][1] = (uint8_t)alpha_max;
            for (unsigned plane = 0; plane < 2; ++plane) {
                const unsigned begin = plane == 0 ? 0 : 3, end = plane == 0 ? 3 : 4;
                uint8_t palette[4][4];
                for (unsigned w = 0; w < 4; ++w) {
                    for (unsigned c = begin; c < end; ++c) {
                        const unsigned bits = c == 3 ? 8 : 7;
                        const unsigned lo = replicate_bits(endpoints[0][c][0], bits, 8);
                        const unsigned hi = replicate_bits(endpoints[0][c][1], bits, 8);
                        palette[w][c] = (uint8_t)((lo * (64 - interpolation[w]) + hi * interpolation[w] + 32) / 64);
                    }
                }
                for (unsigned i = 0; i < 16; ++i) {
                    unsigned best = UINT32_MAX;
                    for (unsigned w = 0; w < 4; ++w) {
                        unsigned error = 0;
                        for (unsigned c = begin; c < end; ++c) {
                            const int difference = palette[w][c] - pixels[i][c];
                            error += (unsigned)(difference * difference);
                        }
                        if (error < best) {
                            best = error;
                            weights[plane][i] = (uint8_t)w;
                        }
                    }
                    if (best > 12U * 12U) {
                        return SULFUR_STATUS_UNSUPPORTED;
                    }
                }
                if (weights[plane][0] >= 2) {
                    for (unsigned c = begin; c < end; ++c) {
                        const uint8_t swap = endpoints[0][c][0];
                        endpoints[0][c][0] = endpoints[0][c][1];
                        endpoints[0][c][1] = swap;
                    }
                    for (unsigned i = 0; i < 16; ++i) {
                        weights[plane][i] = (uint8_t)(3 - weights[plane][i]);
                    }
                }
            }
            bc7_write_block(bc7, 5, &(const bc7_partition){0}, 0, endpoints, pbits, weights);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_image *basis_compressed_variant(const ktx2_level *levels, uint32_t count, bool srgb,
    const sulfur_image_layout *layout, sulfur_image_pixel_format format, size_t *available)
{
    const bool has_layout = layout->dimensions != 2 || layout->array || layout->faces != 1 ||
        layout->swizzle[1] != SULFUR_IMAGE_SWIZZLE_G || layout->swizzle[3] != SULFUR_IMAGE_SWIZZLE_A;
    const size_t layout_bytes = has_layout ? sizeof(*layout) : 0;
    const size_t metadata = sizeof(sulfur_image) + ((size_t)count + 1) * sizeof(size_t) + layout_bytes;
    if (*available < metadata) {
        return NULL;
    }
    const size_t remaining = *available - metadata;
    const unsigned block_bytes = format == SULFUR_IMAGE_ETC2_RGB ? 8U : 16U;
    const size_t faces = (size_t)layout->layers * layout->faces;
    size_t offsets[33] = {0};
    for (uint32_t i = 0; i < count; ++i) {
        const size_t columns = (levels[i].width + 3) / 4, rows = (levels[i].height + 3) / 4;
        const size_t slices = faces * levels[i].depth;
        if (columns > (remaining - offsets[i]) / block_bytes / rows / slices) {
            return NULL;
        }
        offsets[i + 1] = offsets[i] + columns * rows * block_bytes * slices;
    }
    sulfur_image *variant = calloc(1, sizeof(*variant) + layout_bytes);
    if (variant == NULL) {
        return NULL;
    }
    atomic_init(&variant->references, 1);
    variant->mip_offsets = malloc(((size_t)count + 1) * sizeof(*offsets));
    variant->pixels = malloc(offsets[count]);
    if (variant->mip_offsets == NULL || variant->pixels == NULL) {
        sulfur_image_destroy(variant);
        return NULL;
    }
    memcpy(variant->mip_offsets, offsets, ((size_t)count + 1) * sizeof(*offsets));
    variant->mip_count = count;
    variant->block_width = variant->block_height = 4;
    variant->has_layout = has_layout;
    if (has_layout) {
        variant->layout[0] = *layout;
    }
    variant->info = (sulfur_image_information){.width = (uint32_t)levels[0].width, .height = (uint32_t)levels[0].height,
        .stride = ((levels[0].width + 3) / 4) * block_bytes, .byte_count = offsets[1], .pixel_format = format,
        .color_encoding = srgb ? SULFUR_IMAGE_COLOR_SRGB : SULFUR_IMAGE_COLOR_LINEAR};
    *available -= offsets[count] + metadata;
    return variant;
}

static sulfur_image *basis_bc7_variant(const ktx2_level *levels, uint32_t count, bool srgb,
    const sulfur_image_layout *layout, size_t *available)
{
    return basis_compressed_variant(levels, count, srgb, layout, SULFUR_IMAGE_BC7, available);
}

static sulfur_status decode_ktx2(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    const asset_deadline *deadline, sulfur_image **out)
{
    if (size < 80) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t vk_format = asset_read_le(bytes + 12, 4);
    const uint32_t width = asset_read_le(bytes + 20, 4), file_height = asset_read_le(bytes + 24, 4);
    const uint32_t file_depth = asset_read_le(bytes + 28, 4), file_layers = asset_read_le(bytes + 32, 4);
    const uint32_t faces = asset_read_le(bytes + 36, 4), authored = asset_read_le(bytes + 40, 4);
    const uint32_t scheme = asset_read_le(bytes + 44, 4);
    const bool uastc = vk_format == 0 && (scheme == 0 || scheme == 2);
    const bool etc1s = vk_format == 0 && scheme == 1;
    const bool basis = uastc || etc1s;
    if (width == 0 || (faces != 1 && faces != 6) || (file_depth != 0 && file_height == 0) ||
        (faces == 6 && (file_height != width || file_depth != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!basis && scheme != 0 && scheme != 2 && scheme != 3) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const ktx2_format *format = NULL;
    ktx2_format universal = {0, SULFUR_IMAGE_RGBA8, 166, 16, 4, 4, 4, false, false};
    if (basis) {
        format = &universal;
    }
    if (etc1s) {
        universal.model = 163;
        universal.block_bytes = 8;
    }
    for (size_t i = 0; i < ktx2_format_count; ++i) {
        if (ktx2_formats[i].vk_format == vk_format) {
            format = &ktx2_formats[i];
            break;
        }
    }
    if (format == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t height = file_height != 0 ? file_height : 1;
    const uint32_t depth = file_depth != 0 ? file_depth : 1;
    const uint32_t layers = file_layers != 0 ? file_layers : 1;
    const uint64_t slice_count = (uint64_t)layers * faces;
    if (width > limits->max_dimension || height > limits->max_dimension || depth > limits->max_dimension ||
        (uint64_t)width * height > limits->max_pixels / slice_count / depth) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const bool compressed = format->pixel_format != SULFUR_IMAGE_RGBA8;
    const uint32_t count = authored != 0 ? authored : 1;
    uint32_t largest_dimension = width > height ? width : height;
    if (depth > largest_dimension) {
        largest_dimension = depth;
    }
    const uint64_t global_offset = ktx2_read_u64(bytes + 64), global_size = ktx2_read_u64(bytes + 72);
    if (count > 32 || (largest_dimension >> (count - 1)) == 0 || ((compressed || basis) && authored == 0) ||
        ((compressed || basis) && file_height == 0) ||
        asset_read_le(bytes + 16, 4) != 1 || (!etc1s && (global_offset != 0 || global_size != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t dfd_offset = asset_read_le(bytes + 48, 4), dfd_size = asset_read_le(bytes + 52, 4);
    const size_t kv_offset = asset_read_le(bytes + 56, 4), kv_size = asset_read_le(bytes + 60, 4);
    if (dfd_offset != 80U + 24U * count || dfd_offset > size || dfd_size < 44 || dfd_size > size - dfd_offset ||
        (kv_size != 0 ? kv_offset != dfd_offset + dfd_size || kv_size > size - kv_offset : kv_offset != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint8_t *dfd = bytes + dfd_offset + 4;
    const size_t descriptor_size = asset_read_le(dfd + 6, 2);
    unsigned second_channel = 0, channels = 0;
    if (basis) {
        if (dfd[8] != universal.model) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if ((descriptor_size != 40 && !(etc1s && descriptor_size == 56 && dfd_size >= 60)) ||
            dfd[10] < 1 || dfd[10] > 2) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        channels = dfd[27] & 15;
        if (uastc && channels != 0 && channels != 3 && channels != 4 && channels != 5 && channels != 6) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (etc1s) {
            const unsigned second = descriptor_size == 56 ? dfd[43] & 15 : 0;
            if (descriptor_size == 56 && ((channels == 0 && second == 15) || (channels == 3 && second == 4))) {
                second_channel = second == 15 ? 3 : 1;
            } else if (descriptor_size != 40 || (channels != 0 && channels != 3)) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        }
        universal.srgb = dfd[10] == 2;
        universal.components = (uastc ? channels == 3 : second_channel == 3) ? 4 : 3;
    }
    if (asset_read_le(bytes + dfd_offset, 4) != dfd_size || descriptor_size < 40 || descriptor_size > dfd_size - 4 ||
        (descriptor_size - 24) % 16 != 0 || asset_read_le(dfd, 4) != 0 || dfd[8] != format->model ||
        dfd[12] != format->block_width - 1 || dfd[13] != format->block_height - 1 || dfd[14] != 0 || dfd[15] != 0 ||
        (dfd[16] != format->block_bytes && !(scheme != 0 && dfd[16] == 0)) ||
        (dfd[17] != 0 && !(etc1s && second_channel != 0 && dfd[17] == 8)) ||
        memcmp(dfd + 18, (const uint8_t[6]){0}, 6) != 0 || (format->srgb && dfd[10] != 2)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (asset_read_le(dfd + 4, 2) != 2 || descriptor_size != dfd_size - 4 || dfd[9] > 1 || dfd[11] != 0 ||
        (!format->srgb && dfd[10] > 1)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_image_swizzle identity[] = {SULFUR_IMAGE_SWIZZLE_R, SULFUR_IMAGE_SWIZZLE_G,
        SULFUR_IMAGE_SWIZZLE_B, SULFUR_IMAGE_SWIZZLE_A};
    sulfur_image_layout mapping = {.dimensions = file_depth != 0 ? 3U : file_height != 0 ? 2U : 1U,
        .depth = depth, .layers = layers, .faces = faces, .array = file_layers != 0,
        .swizzle = {SULFUR_IMAGE_SWIZZLE_R, SULFUR_IMAGE_SWIZZLE_G, SULFUR_IMAGE_SWIZZLE_B, SULFUR_IMAGE_SWIZZLE_A}};
    sulfur_status status = ktx2_read_mapping(bytes + kv_offset, kv_size, &mapping, deadline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool mapped = mapping.flip_x || mapping.flip_y || mapping.flip_z ||
        memcmp(mapping.swizzle, identity, sizeof(identity)) != 0;
    ktx2_level levels[32];
    size_t offsets[33] = {0};
    size_t previous = dfd_offset + dfd_size + kv_size, largest = 0, etc_images = 0;
    if (etc1s) {
        if (global_offset < previous || global_offset % 8 != 0 || global_offset > size ||
            global_size < 20 || global_size > size - global_offset) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        previous = (size_t)(global_offset + global_size);
    }
    const uint32_t alignment = format->block_bytes == 3 ? 12 : format->block_bytes < 4 ? 4 : format->block_bytes;
    for (uint32_t i = count; i-- > 0;) {
        const uint8_t *index = bytes + 80 + (size_t)i * 24;
        const uint64_t offset = ktx2_read_u64(index), length = ktx2_read_u64(index + 8);
        const uint64_t decoded = ktx2_read_u64(index + 16);
        if (length == 0 || offset < previous || offset > size || length > size - offset ||
            (scheme == 0 && (length != decoded || offset % alignment != 0))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t w = width >> i ? width >> i : 1, h = height >> i ? height >> i : 1;
        const size_t d = depth >> i ? depth >> i : 1;
        const uint64_t columns = ((uint64_t)w + format->block_width - 1) / format->block_width;
        const uint64_t rows = ((uint64_t)h + format->block_height - 1) / format->block_height;
        const uint64_t texels = columns * rows;
        if (texels > SIZE_MAX / format->block_bytes / slice_count / d ||
            (!compressed && (uint64_t)w * h > SIZE_MAX / 4 / slice_count / d)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (decoded != (etc1s ? 0 : texels * format->block_bytes * slice_count * d)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (etc1s) {
            const uint64_t descriptor_capacity = (global_size - 20) / 20;
            if (slice_count * d > descriptor_capacity - etc_images) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            etc_images += (size_t)slice_count * d;
        }
        levels[i] = (ktx2_level){bytes + (size_t)offset, (size_t)length, (size_t)decoded, w, h, d};
        offsets[i + 1] = compressed ? (size_t)decoded : w * h * 4 * (size_t)slice_count * d;
        if ((size_t)decoded > largest) {
            largest = (size_t)decoded;
        }
        previous = (size_t)(offset + length);
    }
    for (uint32_t i = 1; i <= count; ++i) {
        if (offsets[i] > limits->max_decoded_bytes - offsets[i - 1]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        offsets[i] += offsets[i - 1];
    }
    const bool unpack = !compressed && !basis && (mapped || format->bgr || format->components != 4);
    const bool expand = scheme == 2 || scheme == 3;
    const size_t scratch_bytes = expand && (unpack || uastc) ? largest : 0;
    const size_t zstd_bytes = scheme == 2 ? ZSTD_estimateDCtxSize() : 0;
    const size_t mapping_bytes = basis && mapped ? offsets[1] : 0;
    size_t temporary = 0;
    if (!asset_charge(&temporary, scratch_bytes, limits->max_temporary_bytes) ||
        !asset_charge(&temporary, zstd_bytes, limits->max_temporary_bytes) ||
        !asset_charge(&temporary, mapping_bytes, limits->max_temporary_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    etc1s_codebook *codebook = NULL;
    uint16_t *etc_scratch = NULL;
    if (etc1s) {
        const uint8_t *global = bytes + (size_t)global_offset;
        const unsigned endpoints = asset_read_le(global, 2), selectors = asset_read_le(global + 2, 2);
        if (endpoints == 0 || selectors == 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t palette_bytes = (endpoints + selectors) * 4;
        const size_t columns = ((uint64_t)width + 3) / 4;
        const size_t workspace = sizeof(*codebook) + palette_bytes;
        if (!asset_charge(&temporary, workspace, limits->max_temporary_bytes)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        codebook = malloc(workspace);
        if (codebook == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        codebook->endpoint_count = endpoints;
        codebook->selector_count = selectors;
        codebook->endpoints = (void *)(codebook + 1);
        codebook->selectors = codebook->endpoints + endpoints;
        status = etc1s_prepare(codebook, global, (size_t)global_size, etc_images, deadline);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint64_t row_storage = columns * UINT64_C(4) + (columns + 1) / 2 + codebook->history_size * 2;
            if (row_storage > limits->max_temporary_bytes - temporary) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else {
                etc_scratch = malloc((size_t)row_storage);
                if (etc_scratch == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            free(codebook);
            return status;
        }
    }
    const bool has_layout = mapping.dimensions != 2 || mapping.array || faces != 1 || (compressed && mapped);
    sulfur_image *image = calloc(1, sizeof(*image) + (has_layout ? sizeof(mapping) : 0));
    if (image == NULL) {
        free(etc_scratch);
        free(codebook);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&image->references, 1);
    image->mip_count = count;
    image->block_width = basis ? 1 : format->block_width;
    image->block_height = basis ? 1 : format->block_height;
    image->basis_texture = basis;
    image->basis_uastc = uastc;
    image->has_layout = has_layout;
    image->basis_mapping = basis && mapped;
    image->mip_offsets = malloc(((size_t)count + 1) * sizeof(*offsets));
    image->pixels = malloc(offsets[count]);
    uint8_t *scratch = scratch_bytes != 0 ? malloc(scratch_bytes) : NULL;
    uint8_t *basis_pixels = mapping_bytes != 0 ? malloc(mapping_bytes) : NULL;
    void *zstd_workspace = zstd_bytes != 0 ? malloc(zstd_bytes) : NULL;
    ZSTD_DCtx *zstd = zstd_workspace != NULL ? ZSTD_initStaticDCtx(zstd_workspace, zstd_bytes) : NULL;
    if (image->pixels == NULL || image->mip_offsets == NULL || (scratch_bytes != 0 && scratch == NULL) ||
        (scheme == 2 && zstd == NULL) || (mapping_bytes != 0 && basis_pixels == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_image *bc7_variant = NULL, *astc_variant = NULL, *etc_variant = NULL;
    if (status == SULFUR_STATUS_SUCCESS && basis && !mapped) {
        size_t available = limits->max_decoded_bytes - offsets[count];
        if ((uastc && channels != 5) || (etc1s && second_channel != 1)) {
            bc7_variant = basis_bc7_variant(levels, count, format->srgb, &mapping, &available);
        }
        sulfur_image_layout gpu_layout = mapping;
        const bool second_is_green = uastc ? channels == 5 : second_channel == 1;
        const bool preserves_channels = !second_is_green || !format->srgb;
        if (second_is_green) {
            gpu_layout.swizzle[1] = SULFUR_IMAGE_SWIZZLE_A;
            gpu_layout.swizzle[3] = SULFUR_IMAGE_SWIZZLE_ONE;
        }
        if (uastc && preserves_channels) {
            sulfur_image_layout astc_layout = gpu_layout;
            if (channels != 3) {
                astc_layout.swizzle[3] = SULFUR_IMAGE_SWIZZLE_ONE;
            }
            astc_variant = basis_compressed_variant(levels, count, format->srgb, &astc_layout,
                SULFUR_IMAGE_ASTC_4X4, &available);
        }
        const sulfur_image_pixel_format etc_format = format->components == 4 || second_is_green ?
            SULFUR_IMAGE_ETC2_RGBA8 : SULFUR_IMAGE_ETC2_RGB;
        if (preserves_channels) {
            etc_variant = basis_compressed_variant(levels, count, format->srgb, &gpu_layout, etc_format, &available);
        }
        if (astc_variant != NULL) {
            astc_variant->gpu_variant = etc_variant;
        }
        image->gpu_variant = astc_variant != NULL ? astc_variant : etc_variant;
        if (bc7_variant != NULL) {
            bc7_variant->gpu_variant = image->gpu_variant;
            image->gpu_variant = bc7_variant;
        }
    }
    const ktx2_format basis_rgba = {.components = 4, .srgb = universal.srgb};
    size_t etc_index = 0;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const ktx2_level *level = &levels[i];
        uint8_t *destination = image->pixels + offsets[i];
        const uint8_t *source = level->bytes;
        if (expand) {
            uint8_t *expanded = scratch != NULL ? scratch : destination;
            status = ktx2_expand_level(level, expanded, zstd, deadline);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            source = expanded;
        }
        if (basis) {
            const size_t slices = (size_t)slice_count * level->depth;
            const size_t rgba_bytes = level->width * level->height * 4U;
            const size_t blocks = ((level->width + 3) / 4) * ((level->height + 3) / 4);
            const unsigned etc_block_bytes = etc_variant != NULL && etc_variant->info.pixel_format == SULFUR_IMAGE_ETC2_RGB ?
                8U : 16U;
            ktx2_level slice = *level;
            slice.bytes = source;
            if (uastc) {
                slice.encoded = slice.decoded = level->decoded / slices;
            }
            uint8_t *rgba = basis_pixels != NULL ? basis_pixels : destination;
            for (size_t j = 0; j < slices && status == SULFUR_STATUS_SUCCESS; ++j, rgba += rgba_bytes) {
                uint8_t *bc7 = bc7_variant != NULL ? bc7_variant->pixels + bc7_variant->mip_offsets[i] + j*blocks*16U : NULL;
                uint8_t *astc = astc_variant != NULL ? astc_variant->pixels + astc_variant->mip_offsets[i] + j*blocks*16U : NULL;
                uint8_t *etc = etc_variant != NULL ? etc_variant->pixels + etc_variant->mip_offsets[i] + j*blocks*etc_block_bytes : NULL;
                if (etc1s) {
                    status = etc1s_decode_level(codebook, &slice, etc_index++, second_channel, rgba, etc_scratch,
                        etc, deadline);
                    if (status == SULFUR_STATUS_SUCCESS && bc7 != NULL) {
                        status = etc1s_encode_bc7(rgba, &slice, bc7, deadline);
                        if (status == SULFUR_STATUS_UNSUPPORTED) {
                            image->gpu_variant = bc7_variant->gpu_variant;
                            bc7_variant->gpu_variant = NULL;
                            sulfur_image_destroy(bc7_variant);
                            bc7_variant = NULL;
                            status = SULFUR_STATUS_SUCCESS;
                        }
                    }
                } else {
                    status = uastc_decode_level(rgba, &slice, format->srgb, channels, bc7, astc, etc, deadline);
                    slice.bytes += slice.encoded;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS && basis_pixels != NULL) {
                status = ktx2_unpack_rgba(destination, basis_pixels, level, &basis_rgba, &mapping, deadline);
            }
        } else if (!unpack && !expand) {
            memcpy(destination, source, level->decoded);
        }
        if (status == SULFUR_STATUS_SUCCESS && unpack) {
            status = ktx2_unpack_rgba(destination, source, level, format, &mapping, deadline);
        }
    }
    free(etc_scratch);
    free(codebook);
    free(scratch);
    free(basis_pixels);
    free(zstd_workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(image);
        return status;
    }
    memcpy(image->mip_offsets, offsets, ((size_t)count + 1) * sizeof(*offsets));
    image->ktx_components = compressed ? (mapping.swizzle[3] == SULFUR_IMAGE_SWIZZLE_ONE ||
        (mapping.swizzle[3] == SULFUR_IMAGE_SWIZZLE_A && format->components != 4) ? 3U : 4U) :
        (mapping.swizzle[3] == 4 || mapping.swizzle[3] < format->components ? 4U : 3U);
    if (has_layout) {
        if (!compressed) {
            mapping.flip_x = mapping.flip_y = mapping.flip_z = false;
            memcpy(mapping.swizzle, identity, sizeof(identity));
        }
        image->layout[0] = mapping;
    }
    const size_t rows = ((uint64_t)height + image->block_height - 1) / image->block_height;
    image->info = (sulfur_image_information){.width = width, .height = height, .stride = offsets[1] / rows / slice_count / depth,
        .byte_count = offsets[1], .pixel_format = format->pixel_format, .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = format->srgb ? SULFUR_IMAGE_COLOR_SRGB : SULFUR_IMAGE_COLOR_LINEAR};
    *out = image;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct webp_memory {
    size_t available;
    bool exceeded, allocation_failed;
} webp_memory;

typedef union webp_allocation {
    max_align_t alignment;
    size_t size;
} webp_allocation;

static _Thread_local webp_memory *active_webp_memory;

static void *webp_allocate(size_t size, bool clear)
{
    webp_memory *memory = active_webp_memory;
    if (size > SIZE_MAX - sizeof(webp_allocation) ||
        (memory != NULL && size + sizeof(webp_allocation) > memory->available)) {
        if (memory != NULL) {
            memory->exceeded = true;
        }
        return NULL;
    }
    const size_t bytes = sizeof(webp_allocation) + size;
    webp_allocation *allocation = clear ? calloc(1, bytes) : malloc(bytes);
    if (allocation == NULL) {
        if (memory != NULL) {
            memory->allocation_failed = true;
        }
        return NULL;
    }
    allocation->size = bytes;
    if (memory != NULL) {
        memory->available -= bytes;
    }
    return allocation + 1;
}

void *sulfur_webp_malloc(size_t size)
{
    return webp_allocate(size, false);
}

void *sulfur_webp_calloc(size_t count, size_t width)
{
    if (width != 0 && count > SIZE_MAX / width) {
        return NULL;
    }
    return webp_allocate(count * width, true);
}

void sulfur_webp_free(void *pixels)
{
    if (pixels != NULL) {
        webp_allocation *allocation = (webp_allocation *)pixels - 1;
        if (active_webp_memory != NULL) {
            active_webp_memory->available += allocation->size;
        }
        free(allocation);
    }
}

static void *webp_icc_malloc(cmsContext context, cmsUInt32Number size)
{
    (void)context;
    return webp_allocate(size, false);
}

static void webp_icc_free(cmsContext context, void *pixels)
{
    (void)context;
    sulfur_webp_free(pixels);
}

static void *webp_icc_realloc(cmsContext context, void *pixels, cmsUInt32Number size)
{
    if (pixels == NULL) {
        return webp_icc_malloc(context, size);
    }
    webp_memory *budget = active_webp_memory;
    webp_allocation *allocation = (webp_allocation *)pixels - 1;
    const size_t available = budget->available + allocation->size;
    if (available < sizeof(*allocation) || size > available - sizeof(*allocation)) {
        budget->exceeded = true;
        return NULL;
    }
    const size_t bytes = sizeof(*allocation) + size;
    allocation = realloc(allocation, bytes);
    if (allocation == NULL) {
        budget->allocation_failed = true;
        return NULL;
    }
    allocation->size = bytes;
    budget->available = available - bytes;
    return allocation + 1;
}

typedef struct webp_color_transform {
    cmsContext context;
    cmsHTRANSFORM transform;
} webp_color_transform;

static sulfur_status webp_open_profile(const WebPDemuxer *demux, webp_color_transform *color)
{
    WebPChunkIterator chunk;
    if (!WebPDemuxGetChunk(demux, "ICCP", 1, &chunk)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (chunk.num_chunks == 1 && chunk.chunk.size >= 132 && chunk.chunk.size <= UINT32_MAX &&
        read_be32(chunk.chunk.bytes) == chunk.chunk.size) {
        cmsPluginMemHandler memory = {
            .base = {cmsPluginMagicNumber, LCMS_VERSION, cmsPluginMemHandlerSig, NULL},
            .MallocPtr = webp_icc_malloc,
            .FreePtr = webp_icc_free,
            .ReallocPtr = webp_icc_realloc,
        };
        color->context = cmsCreateContext(&memory, NULL);
        if (color->context != NULL) {
            cmsHPROFILE input = cmsOpenProfileFromMemTHR(color->context, chunk.chunk.bytes, (uint32_t)chunk.chunk.size);
            if (input != NULL) {
                if (cmsGetColorSpace(input) == cmsSigRgbData) {
                    cmsHPROFILE output = cmsCreate_sRGBProfileTHR(color->context);
                    if (output != NULL) {
                        color->transform = cmsCreateTransformTHR(color->context, input, TYPE_RGBA_8,
                            output, TYPE_RGBA_8, INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_COPY_ALPHA);
                        cmsCloseProfile(output);
                    }
                    if (color->transform != NULL) {
                        status = SULFUR_STATUS_SUCCESS;
                    }
                } else {
                    status = SULFUR_STATUS_UNSUPPORTED;
                }
                cmsCloseProfile(input);
            }
        }
    }
    WebPDemuxReleaseChunkIterator(&chunk);
    return status;
}

static sulfur_status webp_copy_frame(const sulfur_image_information *info, const uint8_t *source, uint8_t *destination,
    cmsHTRANSFORM transform, const asset_deadline *deadline)
{
    if (transform == NULL) {
        if (source != destination) {
            memcpy(destination, source, info->byte_count);
        }
        return asset_deadline_status(deadline);
    }
    for (uint32_t y = 0; y < info->height; ++y) {
        const sulfur_status status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        cmsDoTransform(transform, source + (size_t)y * info->stride,
            destination + (size_t)y * info->stride, info->width);
    }
    return asset_deadline_status(deadline);
}

static sulfur_status webp_decode_animation(WebPAnimDecoder *decoder, const WebPAnimInfo *info,
    const sulfur_image_limits *limits, cmsHTRANSFORM transform, const asset_deadline *deadline, sulfur_image **out)
{
    const size_t canvas_bytes = (size_t)info->canvas_width * info->canvas_height * 4;
    const uint32_t count = info->frame_count;
    if (count == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > limits->max_decoded_bytes / canvas_bytes ||
        count > (SIZE_MAX - sizeof(image_animation)) / canvas_bytes ||
        count > (SIZE_MAX - sizeof(image_animation) - (size_t)count * canvas_bytes) / sizeof(uint64_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    WebPIterator frame;
    if (!WebPDemuxGetFrame(WebPAnimDecoderGetDemuxer(decoder), 1, &frame)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t raw_duration = 0;
    sulfur_status status;
    do {
        raw_duration += (uint32_t)frame.duration;
        status = asset_deadline_status(deadline);
    } while (status == SULFUR_STATUS_SUCCESS && raw_duration <= INT_MAX && WebPDemuxNextFrame(&frame));
    WebPDemuxReleaseIterator(&frame);
    if (status != SULFUR_STATUS_SUCCESS || raw_duration > INT_MAX) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_image *image;
    status = image_create_rgba8(info->canvas_width, info->canvas_height, count, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = image;
    image->animation = malloc(sizeof(*image->animation) + (size_t)count * sizeof(uint64_t));
    if (image->animation == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint64_t elapsed = 0;
    int previous_timestamp = 0;
    for (uint32_t i = 0; i < count; ++i) {
        status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint8_t *pixels;
        int timestamp;
        if (!WebPAnimDecoderGetNext(decoder, &pixels, &timestamp)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        status = webp_copy_frame(&image->info, pixels, image->pixels + (size_t)i * canvas_bytes, transform, deadline);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        elapsed += timestamp == previous_timestamp ? 10U : (uint64_t)(timestamp - previous_timestamp);
        image->animation->ends_ms[i] = elapsed;
        previous_timestamp = timestamp;
    }
    image->animation->info = (sulfur_image_animation_information){
        .frame_count = count, .loop_count = info->loop_count, .duration_ms = elapsed,
    };
    return SULFUR_STATUS_SUCCESS;
}

static bool webp_signature(const uint8_t *bytes, size_t size)
{
    return size >= 12 && memcmp(bytes, "RIFF", 4) == 0 && memcmp(bytes + 8, "WEBP", 4) == 0;
}

static sulfur_status decode_webp(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    const asset_deadline *deadline, bool ignore_color_metadata, sulfur_image **out)
{
    const uint32_t riff_size = asset_read_le(bytes + 4, 4);
    if (riff_size < 4 || riff_size > size - 8) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size = (size_t)riff_size + 8;
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VP8StatusCode header = WebPGetFeatures(bytes, size, &config.input);
    if (header != VP8_STATUS_OK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config.input.has_animation && ignore_color_metadata) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool profile = !ignore_color_metadata && size >= 30 &&
        memcmp(bytes + 12, "VP8X", 4) == 0 && (bytes[20] & ICCP_FLAG) != 0;
    const uint32_t width = (uint32_t)config.input.width, height = (uint32_t)config.input.height;
    sulfur_status status = check_image_limits(width, height, limits);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = asset_deadline_status(deadline);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    webp_memory budget = {.available = limits->max_temporary_bytes};
    webp_memory *previous = active_webp_memory;
    active_webp_memory = &budget;

    const WebPData source = {.bytes = bytes, .size = size};
    WebPDemuxer *demux = NULL;
    WebPAnimDecoder *animation = NULL;
    WebPAnimInfo info;
    webp_color_transform color = {0};
    sulfur_image *decoded = NULL;
    if (config.input.has_animation) {
        animation = WebPAnimDecoderNew(&source, NULL);
        if (animation == NULL || !WebPAnimDecoderGetInfo(animation, &info) ||
            info.canvas_width != width || info.canvas_height != height) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (profile) {
        demux = WebPDemux(&source);
        if (demux == NULL) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && profile) {
        status = webp_open_profile(animation != NULL ? WebPAnimDecoderGetDemuxer(animation) : demux, &color);
    }
    if (status == SULFUR_STATUS_SUCCESS && animation != NULL) {
        status = webp_decode_animation(animation, &info, limits, color.transform, deadline, &decoded);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_internal_create(width, height, &decoded);
        if (status == SULFUR_STATUS_SUCCESS) {
            config.output.colorspace = MODE_RGBA;
            config.output.is_external_memory = 1;
            config.output.u.RGBA = (WebPRGBABuffer){.rgba = decoded->pixels, .stride = (int)decoded->info.stride,
                .size = decoded->info.byte_count};
            const VP8StatusCode result = WebPDecode(bytes, size, &config);
            WebPFreeDecBuffer(&config.output);
            if (result == VP8_STATUS_OK) {
                status = webp_copy_frame(&decoded->info, decoded->pixels, decoded->pixels, color.transform, deadline);
            } else {
                status = result == VP8_STATUS_OUT_OF_MEMORY ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    if (color.transform != NULL) {
        cmsDeleteTransform(color.transform);
    }
    if (color.context != NULL) {
        cmsDeleteContext(color.context);
    }
    WebPAnimDecoderDelete(animation);
    WebPDemuxDelete(demux);
    active_webp_memory = previous;

    const sulfur_status deadline_status = asset_deadline_status(deadline);
    if (deadline_status != SULFUR_STATUS_SUCCESS) {
        status = deadline_status;
    } else if (budget.exceeded) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else if (budget.allocation_failed) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(decoded);
        return status;
    }
    decoded->webp_components = config.input.has_alpha || config.input.has_animation ? 4U : 3U;
    *out = decoded;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status image_decode(const void *data, size_t byte_count, const sulfur_image_limits *limits,
    sulfur_image **image)
{
    if (data == NULL || byte_count == 0U || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if (byte_count > limits->max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint8_t *bytes = data;
    if ((byte_count >= 11U && memcmp(bytes, "#?RADIANCE", 10U) == 0 &&
            (bytes[10] == '\n' || bytes[10] == '\r')) ||
        (byte_count >= 7U && memcmp(bytes, "#?RGBE", 6U) == 0 &&
            (bytes[6] == '\n' || bytes[6] == '\r'))) {
        return decode_hdr(bytes, byte_count, limits, image);
    }
    if (byte_count >= sizeof(png_signature) && memcmp(bytes, png_signature, sizeof(png_signature)) == 0) {
        return decode_png(bytes, byte_count, limits, NULL, false, image);
    }
    if (byte_count >= 2U && bytes[0] == 0xffU && bytes[1] == 0xd8U) {
        return sulfur_image_decode_jpeg(bytes, byte_count, limits, NULL, false, image);
    }
    if (webp_signature(bytes, byte_count)) {
        return decode_webp(bytes, byte_count, limits, NULL, false, image);
    }
    if (byte_count >= sizeof(ktx2_signature) && memcmp(bytes, ktx2_signature, sizeof(ktx2_signature)) == 0) {
        return decode_ktx2(bytes, byte_count, limits, NULL, image);
    }
    if (byte_count >= 2U && bytes[0] == 'B' && bytes[1] == 'M') {
        return decode_bmp(bytes, byte_count, limits, image);
    }
    if (byte_count >= 2U && bytes[0] == 'P' &&
        (bytes[1] == '5' || bytes[1] == '6')) {
        return decode_pnm(bytes, byte_count, limits, image);
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_image_decode_memory_with_limits(const void *data, size_t byte_count,
    const sulfur_image_limits *limits, sulfur_image **image)
{
    const sulfur_image_limits resolved = image_limits(limits);
    return image_decode(data, byte_count, &resolved, image);
}

sulfur_status sulfur_image_decode_memory(const void *data, size_t byte_count, uint32_t max_dimension,
    uint64_t max_pixels, sulfur_image **image)
{
    const sulfur_image_limits limits = {.max_dimension = max_dimension, .max_pixels = max_pixels};
    return sulfur_image_decode_memory_with_limits(data, byte_count, &limits, image);
}

static sulfur_status decode_texture(const void *data, size_t size, const char *media,
    bool ignore_color_metadata, const sulfur_image_limits *limits, const asset_deadline *deadline, sulfur_image **out);

struct image_decode_request {
    const void *data;
    size_t size;
    const sulfur_image_limits *limits;
    const asset_deadline *deadline;
    const char *media;
    bool texture, ignore_color_metadata;
};

static sulfur_status create_cached_image(void *user, void **object, size_t *bytes)
{
    const struct image_decode_request *request = user;
    sulfur_image *image = NULL;
    sulfur_status status = request->texture ?
        decode_texture(request->data, request->size, request->media, request->ignore_color_metadata,
            request->limits, request->deadline, &image) :
        image_decode(request->data, request->size, request->limits, &image);
    if (status == SULFUR_STATUS_SUCCESS && request->texture) {
        uint64_t hash = UINT64_C(14695981039346656037);
        const size_t pixel_bytes = asset_image_pixel_bytes(image);
        for (size_t i = 0; i < pixel_bytes; ++i) {
            hash = (hash ^ image->pixels[i]) * UINT64_C(1099511628211);
        }
        image->texture_hash = hash != 0 ? hash : 1;
        status = asset_deadline_status(request->deadline);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const size_t retained = asset_image_retained_bytes(image);
        const bool shareable = !request->texture || image->gpu_variant == NULL;
        *bytes = shareable && retained <= SIZE_MAX - sizeof(*image) ? retained + sizeof(*image) : SIZE_MAX;
        *object = image;
    } else {
        sulfur_image_destroy(image);
    }
    return status;
}

static sulfur_status retain_cached_image(const void *object, void **reference)
{
    sulfur_image *retained;
    const sulfur_status status = sulfur_image_retain(object, &retained);
    if (status == SULFUR_STATUS_SUCCESS) {
        *reference = retained;
    }
    return status;
}

static void release_cached_image(void *object)
{
    sulfur_image_destroy(object);
}

static sulfur_status decode_asset_image(const sulfur_asset_resource *resource, struct image_decode_request *request,
    sulfur_image **image)
{
    const sulfur_image_limits *limits = request->limits;
    char variant[220];
    const int length = snprintf(variant, sizeof(variant),
        "image:%d:%d:%zu:%" PRIu32 ":%" PRIu64 ":%zu:%zu:%zu:%" PRIu32 ":%d:%d:%s",
        request->texture, request->ignore_color_metadata, limits->max_source_bytes, limits->max_dimension,
        limits->max_pixels, limits->max_decoded_bytes, limits->max_temporary_bytes,
        limits->max_jpeg_coefficient_bytes, limits->max_jpeg_scans, limits->retain_png_samples,
        request->media != NULL, request->media != NULL ? request->media : "");
    const asset_cache_derivation derivation = {.create = create_cached_image, .retain = retain_cached_image,
        .release = release_cached_image};
    void *object = NULL;
    size_t bytes;
    sulfur_status status = length >= 0 && (size_t)length < sizeof(variant) ?
        asset_cache_derive(resource, variant, &derivation, request, &object) :
        create_cached_image(request, &object, &bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = asset_deadline_status(request->deadline);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *image = object;
    } else {
        sulfur_image_destroy(object);
    }
    return status;
}

sulfur_status asset_image_decode_memory_resource(const sulfur_asset_resource *resource,
    const sulfur_image_limits *limits, sulfur_image **image)
{
    const sulfur_image_limits resolved = image_limits(limits);
    struct image_decode_request request = {.data = resource->data, .size = resource->size, .limits = &resolved};
    return decode_asset_image(resource, &request, image);
}

sulfur_status sulfur_image_load(const char *location, const sulfur_image_limits *limits, sulfur_image **image)
{
    if (image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    sulfur_image_limits resolved = image_limits(limits);
    const size_t limit = resolved.max_source_bytes < resolved.max_temporary_bytes ?
        resolved.max_source_bytes : resolved.max_temporary_bytes;
    sulfur_asset_resource resource;
    sulfur_status status = sulfur_asset_load(location, limit, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        resolved.max_temporary_bytes -= resource.size;
        struct image_decode_request request = {.data = resource.data, .size = resource.size, .limits = &resolved};
        status = decode_asset_image(&resource, &request, image);
    }
    sulfur_asset_resource_release(&resource);
    return status;
}

sulfur_status sulfur_image_load_file(const char *path, const sulfur_image_limits *limits, sulfur_image **image)
{
    return sulfur_image_load(path, limits, image);
}

static sulfur_status decode_texture(const void *data, size_t size, const char *media,
    bool ignore_color_metadata, const sulfur_image_limits *limits, const asset_deadline *deadline, sulfur_image **out)
{
    const uint8_t *bytes = data;
    *out = NULL;
    if (bytes == NULL || size < 2) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool png = size >= sizeof(png_signature) && memcmp(bytes, png_signature, sizeof(png_signature)) == 0;
    const bool webp = webp_signature(bytes, size);
    const bool ktx = size >= sizeof(ktx2_signature) && memcmp(bytes, ktx2_signature, sizeof(ktx2_signature)) == 0;
    if (!png && !webp && !ktx && (bytes[0] != 0xff || bytes[1] != 0xd8)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *detected = png ? "image/png" : webp ? "image/webp" : ktx ? "image/ktx2" : "image/jpeg";
    if (media != NULL && strcmp(media, detected) != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (size > limits->max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_image_limits bounded = image_limits(limits);
    if (ktx) {
        return decode_ktx2(bytes, size, &bounded, deadline, out);
    }
    if (webp) {
        return decode_webp(bytes, size, &bounded, deadline, ignore_color_metadata, out);
    }
    return png ? decode_png(bytes, size, &bounded, deadline, ignore_color_metadata, out) :
        sulfur_image_decode_jpeg(bytes, size, &bounded, deadline, ignore_color_metadata, out);
}

sulfur_status asset_image_decode_texture(const void *data, size_t size, const char *media,
    const sulfur_image_limits *limits, const asset_deadline *deadline, sulfur_image **out)
{
    return decode_texture(data, size, media, true, limits, deadline, out);
}

sulfur_status asset_image_decode_resource(const sulfur_asset_resource *resource, const char *data_uri,
    const char *media, bool ignore_color_metadata, size_t temporary_source_bytes, size_t embedded_limit,
    size_t *embedded_bytes, const sulfur_image_limits *limits, const asset_deadline *deadline,
    asset_decoded_image *decoded)
{
    *decoded = (asset_decoded_image){0};
    sulfur_status status = asset_deadline_status(deadline);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_image_limits bounded = image_limits(limits);
    const void *bytes = resource != NULL ? resource->data : NULL;
    size_t size = resource != NULL ? resource->size : 0;
    uint8_t *owned = NULL;
    char uri_media[64];
    if (data_uri != NULL) {
        const size_t remaining = *embedded_bytes < embedded_limit ? embedded_limit - *embedded_bytes : 0;
        size_t capacity = bounded.max_temporary_bytes - 1;
        if (capacity > remaining) capacity = remaining;
        if (capacity > bounded.max_source_bytes) capacity = bounded.max_source_bytes;
        status = asset_data_uri_decode_until(data_uri, capacity, uri_media, &owned, &size,
            &temporary_source_bytes, deadline);
        if (status == SULFUR_STATUS_SUCCESS) {
            *embedded_bytes += size;
            bytes = owned;
            if (ignore_color_metadata) {
                if (*uri_media == '\0' || (media != NULL && strcmp(media, uri_media) != 0)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                }
                media = uri_media;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (temporary_source_bytes >= bounded.max_temporary_bytes) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            bounded.max_temporary_bytes -= temporary_source_bytes;
            if (bounded.max_jpeg_coefficient_bytes > bounded.max_temporary_bytes)
                bounded.max_jpeg_coefficient_bytes = bounded.max_temporary_bytes;
            struct image_decode_request request = {.data = bytes, .size = size, .limits = &bounded,
                .deadline = deadline, .media = media, .texture = true, .ignore_color_metadata = ignore_color_metadata};
            status = decode_asset_image(data_uri == NULL ? resource : NULL, &request, &decoded->image);
        }
    }
    free(owned);
    if (status == SULFUR_STATUS_SUCCESS)
        status = asset_image_info(decoded->image, &decoded->info, &decoded->transparent);
    if (status == SULFUR_STATUS_SUCCESS)
        status = asset_deadline_status(deadline);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(decoded->image);
        *decoded = (asset_decoded_image){0};
    }
    return status;
}

sulfur_status sulfur_image_decode_data_uri_with_limits(const char *uri, const sulfur_image_limits *limits,
    sulfur_image **image)
{
    if (uri == NULL || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    char media[64];
    uint8_t *bytes = NULL;
    sulfur_image_limits resolved = image_limits(limits);
    const size_t capacity = resolved.max_source_bytes < resolved.max_temporary_bytes ?
        resolved.max_source_bytes : resolved.max_temporary_bytes - 1U;
    size_t len = 0U, allocation = 0U;
    sulfur_status status = asset_data_uri_decode(uri, capacity, media, &bytes, &len, &allocation);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    resolved.max_temporary_bytes -= allocation;
    status = image_decode(bytes, len, &resolved, image);
    free(bytes);
    return status;
}

sulfur_status sulfur_image_decode_data_uri(const char *uri, uint32_t max_dimension, uint64_t max_pixels,
    sulfur_image **image)
{
    const sulfur_image_limits limits = {.max_dimension = max_dimension, .max_pixels = max_pixels};
    return sulfur_image_decode_data_uri_with_limits(uri, &limits, image);
}
bool sulfur_image_charge_retention(const sulfur_image *image, size_t overhead, size_t limit, size_t *used)
{
    if (image == NULL || used == NULL) {
        return false;
    }
    size_t next = *used;
    if (!asset_charge(&next, sizeof(*image), limit) ||
        !asset_charge(&next, asset_image_retained_bytes(image), limit) ||
        !asset_charge(&next, overhead, limit)) {
        return false;
    }
    *used = next;
    return true;
}

#endif
