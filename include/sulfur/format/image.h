#ifndef SULFUR_FORMAT_IMAGE_H
#define SULFUR_FORMAT_IMAGE_H

#include <sulfur/status.h>

#include <stdbool.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_image sulfur_image;

typedef enum sulfur_image_pixel_format {
    SULFUR_IMAGE_RGBA8,
    SULFUR_IMAGE_RGBA32F,
    SULFUR_IMAGE_BC1_RGB,
    SULFUR_IMAGE_BC1_RGBA,
    SULFUR_IMAGE_BC2,
    SULFUR_IMAGE_BC3,
    SULFUR_IMAGE_BC4_UNORM,
    SULFUR_IMAGE_BC4_SNORM,
    SULFUR_IMAGE_BC5_UNORM,
    SULFUR_IMAGE_BC5_SNORM,
    SULFUR_IMAGE_BC6H_UFLOAT,
    SULFUR_IMAGE_BC6H_SFLOAT,
    SULFUR_IMAGE_BC7,
    SULFUR_IMAGE_ETC2_RGB,
    SULFUR_IMAGE_ETC2_RGBA1,
    SULFUR_IMAGE_ETC2_RGBA8,
    SULFUR_IMAGE_EAC_R11_UNORM,
    SULFUR_IMAGE_EAC_R11_SNORM,
    SULFUR_IMAGE_EAC_RG11_UNORM,
    SULFUR_IMAGE_EAC_RG11_SNORM,
    SULFUR_IMAGE_ASTC_4X4,
    SULFUR_IMAGE_ASTC_5X4,
    SULFUR_IMAGE_ASTC_5X5,
    SULFUR_IMAGE_ASTC_6X5,
    SULFUR_IMAGE_ASTC_6X6,
    SULFUR_IMAGE_ASTC_8X5,
    SULFUR_IMAGE_ASTC_8X6,
    SULFUR_IMAGE_ASTC_8X8,
    SULFUR_IMAGE_ASTC_10X5,
    SULFUR_IMAGE_ASTC_10X6,
    SULFUR_IMAGE_ASTC_10X8,
    SULFUR_IMAGE_ASTC_10X10,
    SULFUR_IMAGE_ASTC_12X10,
    SULFUR_IMAGE_ASTC_12X12,
} sulfur_image_pixel_format;

typedef enum sulfur_image_alpha_mode {
    SULFUR_IMAGE_ALPHA_STRAIGHT,
} sulfur_image_alpha_mode;

typedef enum sulfur_image_color_encoding {
    SULFUR_IMAGE_COLOR_SRGB,
    SULFUR_IMAGE_COLOR_LINEAR,
} sulfur_image_color_encoding;

typedef struct sulfur_image_information {
    uint32_t width;
    uint32_t height;
    size_t stride;
    size_t byte_count;
    sulfur_image_pixel_format pixel_format;
    sulfur_image_alpha_mode alpha_mode;
    sulfur_image_color_encoding color_encoding;
    bool has_separate_data;
} sulfur_image_information;

typedef struct sulfur_image_animation_information {
    uint32_t frame_count;
    uint32_t loop_count;
    uint64_t duration_ms;
} sulfur_image_animation_information;

typedef struct sulfur_image_frame {
    const uint8_t *pixels;
    uint64_t start_ms;
    uint64_t duration_ms;
} sulfur_image_frame;

typedef enum sulfur_image_swizzle {
    SULFUR_IMAGE_SWIZZLE_R,
    SULFUR_IMAGE_SWIZZLE_G,
    SULFUR_IMAGE_SWIZZLE_B,
    SULFUR_IMAGE_SWIZZLE_A,
    SULFUR_IMAGE_SWIZZLE_ZERO,
    SULFUR_IMAGE_SWIZZLE_ONE,
} sulfur_image_swizzle;

typedef struct sulfur_image_layout {
    uint32_t dimensions;
    uint32_t depth;
    uint32_t layers;
    uint32_t faces;
    bool array;
    bool flip_x, flip_y, flip_z;
    sulfur_image_swizzle swizzle[4];
} sulfur_image_layout;

typedef struct sulfur_image_limits {
    size_t max_source_bytes;
    uint32_t max_dimension;
    uint64_t max_pixels;
    size_t max_decoded_bytes;
    size_t max_temporary_bytes;
    size_t max_jpeg_coefficient_bytes;
    uint32_t max_jpeg_scans;
    bool retain_png_samples;
} sulfur_image_limits;

typedef struct sulfur_image_png_information {
    uint8_t color_type;
    uint8_t bit_depth;
    bool interlaced;
    bool alpha_channel;
    bool transparency_chunk;
    bool srgb;
    bool chromaticities;
    double gamma;
} sulfur_image_png_information;

typedef enum sulfur_image_jpeg_color {
    SULFUR_IMAGE_JPEG_GRAYSCALE,
    SULFUR_IMAGE_JPEG_RGB,
    SULFUR_IMAGE_JPEG_YCBCR,
    SULFUR_IMAGE_JPEG_CMYK,
    SULFUR_IMAGE_JPEG_YCCK,
} sulfur_image_jpeg_color;

typedef enum sulfur_image_jpeg_density_unit {
    SULFUR_IMAGE_JPEG_DENSITY_ASPECT,
    SULFUR_IMAGE_JPEG_DENSITY_INCH,
    SULFUR_IMAGE_JPEG_DENSITY_CENTIMETER,
} sulfur_image_jpeg_density_unit;

typedef struct sulfur_image_jpeg_component {
    uint8_t id;
    uint8_t horizontal_sampling;
    uint8_t vertical_sampling;
} sulfur_image_jpeg_component;

typedef struct sulfur_image_jpeg_information {
    uint32_t source_width;
    uint32_t source_height;
    uint32_t scans;
    uint8_t precision;
    uint8_t component_count;
    uint8_t orientation;
    uint8_t adobe_transform;
    bool progressive;
    bool jfif;
    bool exif;
    bool adobe;
    sulfur_image_jpeg_color color;
    sulfur_image_jpeg_component components[4];
    sulfur_image_jpeg_density_unit density_unit;
    double horizontal_density;
    double vertical_density;
} sulfur_image_jpeg_information;

sulfur_status sulfur_image_create(const sulfur_image_information *info, const void *pixels,
    const sulfur_image_limits *limits, sulfur_image **image);
/* Converts a 2D RGBA8 or RGBA32F image to RGBA8 or RGBA32F with the requested
   color encoding. RGBA32F is always linear. */
sulfur_status sulfur_image_convert(const sulfur_image *image, sulfur_image_pixel_format format,
    sulfur_image_color_encoding color_encoding, sulfur_image **converted);
sulfur_status sulfur_image_get_information(const sulfur_image *image,
                                    sulfur_image_information *info);
uint32_t sulfur_image_mip_level_count(const sulfur_image *image);
sulfur_status sulfur_image_get_layout(const sulfur_image *image, sulfur_image_layout *layout);
sulfur_status sulfur_image_get_mip_level(const sulfur_image *image, uint32_t level,
    sulfur_image_information *info, const void **bytes);
sulfur_status sulfur_image_get_pixels(const sulfur_image *image,
                                      const uint8_t **pixels);
sulfur_status sulfur_image_get_data_pixels(const sulfur_image *image, const uint8_t **pixels);
sulfur_status sulfur_image_get_pixels_rgba32f(const sulfur_image *image, const float **pixels);
sulfur_status sulfur_image_get_png_information(const sulfur_image *image, sulfur_image_png_information *info);
sulfur_status sulfur_image_get_jpeg_information(const sulfur_image *image, sulfur_image_jpeg_information *info);
sulfur_status sulfur_image_get_animation_information(const sulfur_image *image, sulfur_image_animation_information *info);
sulfur_status sulfur_image_get_animation_frame(const sulfur_image *image, uint32_t index, sulfur_image_frame *frame);
sulfur_status sulfur_image_animation_frame_at(const sulfur_image *image, uint64_t elapsed_milliseconds, uint32_t *index);
sulfur_status sulfur_image_load(const char *location, const sulfur_image_limits *limits, sulfur_image **image);
sulfur_status sulfur_image_load_file(const char *path, const sulfur_image_limits *limits, sulfur_image **image);
sulfur_status sulfur_image_decode_memory_with_limits(const void *data, size_t byte_count,
    const sulfur_image_limits *limits, sulfur_image **image);
sulfur_status sulfur_image_decode_data_uri_with_limits(const char *uri,
    const sulfur_image_limits *limits, sulfur_image **image);
sulfur_status sulfur_image_alpha_hit_test(const sulfur_image *image, uint32_t x, uint32_t y,
                                           uint8_t alpha_threshold, bool *inside);
sulfur_status sulfur_image_decode_memory(const void *data, size_t byte_count,
                                         uint32_t max_dimension,
                                         uint64_t max_pixels,
                                         sulfur_image **image);
sulfur_status sulfur_image_decode_data_uri(const char *uri,
                                           uint32_t max_dimension,
                                           uint64_t max_pixels,
                                           sulfur_image **image);
sulfur_status sulfur_image_create_packed_u32(uint32_t width, uint32_t height, unsigned components,
    const uint32_t *pixels, size_t count, bool bottom_up, const sulfur_image_limits *limits, sulfur_image **image);

typedef const sulfur_image *(*sulfur_image_lookup_function)(uint32_t index, const void *user);
uint32_t sulfur_image_find_equivalent(const sulfur_image *image, uint32_t count,
    sulfur_image_lookup_function lookup, const void *user);
bool sulfur_image_charge_retention(const sulfur_image *image, size_t overhead, size_t limit, size_t *used);

sulfur_status sulfur_image_retain(const sulfur_image *image, sulfur_image **reference);
void sulfur_image_destroy(sulfur_image *image);

#ifdef __cplusplus
}
#endif

#endif
