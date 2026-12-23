#ifndef SULFUR_FORMAT_IMAGE_INTERNAL_H
#define SULFUR_FORMAT_IMAGE_INTERNAL_H

typedef struct sulfur_asset_resource sulfur_asset_resource;
#include <sulfur/format/image.h>
#include <stdatomic.h>

struct asset_deadline;

typedef struct image_animation {
    sulfur_image_animation_information info;
    uint64_t ends_ms[];
} image_animation;

struct sulfur_image {
    atomic_size_t references;
    sulfur_image_information info;
    uint8_t *pixels;
    uint8_t *data_pixels;
    sulfur_image_png_information png;
    sulfur_image_jpeg_information jpeg;
    uint8_t webp_components, ktx_components;
    uint8_t block_width, block_height;
    bool basis_texture, has_layout, basis_mapping, basis_uastc;
    uint32_t mip_count;
    size_t *mip_offsets;
    image_animation *animation;
    sulfur_image *gpu_variant;
    uint64_t texture_hash;
    sulfur_image_layout layout[];
};

typedef struct asset_decoded_image {
    sulfur_image *image;
    sulfur_image_information info;
    bool transparent;
} asset_decoded_image;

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

typedef struct ktx2_format {
    uint32_t vk_format;
    sulfur_image_pixel_format pixel_format;
    uint8_t model, block_bytes, components, block_width, block_height;
    bool srgb, bgr;
} ktx2_format;

extern const ktx2_format ktx2_formats[];
extern const size_t ktx2_format_count;

sulfur_status image_create_rgba8(uint32_t width, uint32_t height, uint32_t frame_count, sulfur_image **image);
sulfur_image_limits image_limits(const sulfur_image_limits *limits);
sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height,
                                            sulfur_image **image);
sulfur_status sulfur_image_decode_jpeg(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    const struct asset_deadline *deadline, bool ignore_color_metadata, sulfur_image **image);
static inline size_t asset_image_pixel_bytes(const sulfur_image *image)
{
    if (image->mip_offsets != NULL) {
        return image->mip_offsets[image->mip_count];
    }
    return image->info.byte_count * (image->animation != NULL ? image->animation->info.frame_count : 1U);
}

static inline size_t asset_image_retained_bytes(const sulfur_image *image)
{
    if (image->animation != NULL) {
        return asset_image_pixel_bytes(image) + sizeof(*image->animation) +
            (size_t)image->animation->info.frame_count * sizeof(*image->animation->ends_ms);
    }
    if (image->mip_offsets != NULL) {
        size_t total = 0;
        for (const sulfur_image *variant = image; variant != NULL; variant = variant->gpu_variant) {
            const size_t bytes = variant->mip_offsets[variant->mip_count];
            const size_t overhead = ((size_t)variant->mip_count + 1) * sizeof(*variant->mip_offsets) +
                (variant->has_layout ? sizeof(*variant->layout) : 0) + (variant != image ? sizeof(*variant) : 0);
            if (overhead > SIZE_MAX - total || bytes > SIZE_MAX - total - overhead) {
                return SIZE_MAX;
            }
            total += bytes + overhead;
        }
        return total;
    }
    const sulfur_image_information *info = &image->info;
    return info->has_separate_data && info->byte_count > SIZE_MAX / 2 ? SIZE_MAX :
        info->byte_count * (info->has_separate_data ? 2U : 1U);
}

unsigned asset_image_source_components(const sulfur_image *image);
sulfur_status asset_image_decode_texture(const void *bytes, size_t size, const char *media,
    const sulfur_image_limits *limits, const struct asset_deadline *deadline, sulfur_image **image);
sulfur_status asset_image_info(const sulfur_image *image, sulfur_image_information *info, bool *has_alpha);
sulfur_status asset_image_decode_memory_resource(const sulfur_asset_resource *resource,
    const sulfur_image_limits *limits, sulfur_image **image);
sulfur_status asset_image_decode_resource(const sulfur_asset_resource *resource, const char *data_uri,
    const char *media, bool ignore_color_metadata, size_t temporary_source_bytes, size_t embedded_limit,
    size_t *embedded_bytes, const sulfur_image_limits *limits, const struct asset_deadline *deadline,
    asset_decoded_image *decoded);

#endif
