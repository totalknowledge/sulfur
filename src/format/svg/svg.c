#define _POSIX_C_SOURCE 200809L

#include <sulfur/format/svg.h>

#include "format/image/image_internal.h"

#include <librsvg/rsvg.h>

#include <cairo.h>
#include <glib-object.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_svg {
    RsvgHandle *handle;
    sulfur_svg_config config;
    sulfur_svg_info info;
};

void sulfur_svg_config_default(sulfur_svg_config *config)
{
    if (config == NULL) {
        return;
    }
    *config = (sulfur_svg_config){
        .max_source_bytes = 16U * 1024U * 1024U,
        .max_output_dimension = 16384U,
        .max_output_pixels = 64U * 1024U * 1024U,
        .max_output_bytes = 256U * 1024U * 1024U,
        .dpi = 96.0,
    };
}

static sulfur_svg_unit convert_unit(RsvgUnit unit)
{
    switch (unit) {
    case RSVG_UNIT_PERCENT: return SULFUR_SVG_UNIT_PERCENT;
    case RSVG_UNIT_PX: return SULFUR_SVG_UNIT_PX;
    case RSVG_UNIT_EM: return SULFUR_SVG_UNIT_EM;
    case RSVG_UNIT_EX: return SULFUR_SVG_UNIT_EX;
    case RSVG_UNIT_IN: return SULFUR_SVG_UNIT_IN;
    case RSVG_UNIT_CM: return SULFUR_SVG_UNIT_CM;
    case RSVG_UNIT_MM: return SULFUR_SVG_UNIT_MM;
    case RSVG_UNIT_PT: return SULFUR_SVG_UNIT_PT;
    case RSVG_UNIT_PC: return SULFUR_SVG_UNIT_PC;
    case RSVG_UNIT_CH: return SULFUR_SVG_UNIT_CH;
    default: return SULFUR_SVG_UNIT_UNKNOWN;
    }
}

static bool pixel_length(RsvgLength length, double dpi, double *pixels)
{
    double factor = 0.0;
    switch (length.unit) {
    case RSVG_UNIT_PX: factor = 1.0; break;
    case RSVG_UNIT_IN: factor = dpi; break;
    case RSVG_UNIT_CM: factor = dpi / 2.54; break;
    case RSVG_UNIT_MM: factor = dpi / 25.4; break;
    case RSVG_UNIT_PT: factor = dpi / 72.0; break;
    case RSVG_UNIT_PC: factor = dpi / 6.0; break;
    default: return false;
    }
    *pixels = length.length * factor;
    return isfinite(*pixels) && *pixels > 0.0;
}

static void read_info(sulfur_svg *svg)
{
    gboolean has_width = FALSE;
    gboolean has_height = FALSE;
    gboolean has_viewbox = FALSE;
    RsvgLength width = {0};
    RsvgLength height = {0};
    RsvgRectangle viewbox = {0};
    rsvg_handle_get_intrinsic_dimensions(svg->handle, &has_width, &width,
        &has_height, &height, &has_viewbox, &viewbox);
    svg->info.has_width = has_width != FALSE;
    svg->info.width = (sulfur_svg_length){
        .value = width.length, .unit = convert_unit(width.unit),
    };
    svg->info.has_height = has_height != FALSE;
    svg->info.height = (sulfur_svg_length){
        .value = height.length, .unit = convert_unit(height.unit),
    };
    svg->info.has_viewbox = has_viewbox != FALSE;
    svg->info.viewbox = (sulfur_svg_rect){
        .x = viewbox.x, .y = viewbox.y,
        .width = viewbox.width, .height = viewbox.height,
    };
    svg->info.has_intrinsic_pixels = has_width && has_height &&
        pixel_length(width, svg->config.dpi, &svg->info.intrinsic_pixel_width) &&
        pixel_length(height, svg->config.dpi, &svg->info.intrinsic_pixel_height);
    if (svg->info.has_viewbox && viewbox.width > 0.0 && viewbox.height > 0.0) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = viewbox.width / viewbox.height;
    } else if (svg->info.has_intrinsic_pixels) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = svg->info.intrinsic_pixel_width /
                                 svg->info.intrinsic_pixel_height;
    }
    svg->info.requires_viewport = !svg->info.has_intrinsic_pixels;
}

sulfur_status sulfur_svg_load_memory_config(const void *data, size_t byte_count,
                                             const sulfur_svg_config *config,
                                             sulfur_svg **svg)
{
    if (svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_config effective;
    sulfur_svg_config_default(&effective);
    if (config != NULL) {
        effective = *config;
    }
    if (data == NULL || byte_count == 0U || effective.max_source_bytes == 0U ||
        effective.max_output_dimension == 0U || effective.max_output_pixels == 0U ||
        effective.max_output_bytes == 0U || !isfinite(effective.dpi) ||
        effective.dpi <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > effective.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    GError *error = NULL;
    RsvgHandle *handle = rsvg_handle_new_from_data(data, byte_count, &error);
    if (error != NULL) {
        g_error_free(error);
    }
    if (handle == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        g_object_unref(handle);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->handle = handle;
    created->config = effective;
    rsvg_handle_set_dpi(handle, effective.dpi);
    read_info(created);
    *svg = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_load_memory(const void *data, size_t byte_count,
                                      sulfur_svg **svg)
{
    return sulfur_svg_load_memory_config(data, byte_count, NULL, svg);
}

sulfur_status sulfur_svg_load_string(const char *markup, sulfur_svg **svg)
{
    if (markup == NULL) {
        if (svg != NULL) {
            *svg = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_svg_load_memory(markup, strlen(markup), svg);
}

sulfur_status sulfur_svg_load_file_config(const char *path,
                                           const sulfur_svg_config *config,
                                           sulfur_svg **svg)
{
    if (path == NULL || svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_config effective;
    sulfur_svg_config_default(&effective);
    if (config != NULL) {
        effective = *config;
    }
    if (effective.max_source_bytes == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    uint8_t *data = NULL;
    size_t used = 0U;
    size_t capacity = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (;;) {
        if (used == capacity) {
            size_t next = capacity == 0U ? 8192U : capacity * 2U;
            if (next < capacity || next > effective.max_source_bytes) {
                next = effective.max_source_bytes;
            }
            if (next == capacity) {
                int extra = fgetc(file);
                if (extra != EOF) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                } else if (ferror(file)) {
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
                break;
            }
            uint8_t *grown = realloc(data, next);
            if (grown == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            data = grown;
            capacity = next;
        }
        size_t count = fread(data + used, 1U, capacity - used, file);
        used += count;
        if (count == 0U) {
            if (ferror(file)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
            break;
        }
    }
    if (fclose(file) != 0 && status == SULFUR_STATUS_SUCCESS) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_memory_config(data, used, &effective, svg);
    }
    free(data);
    return status;
}

sulfur_status sulfur_svg_load_file(const char *path, sulfur_svg **svg)
{
    return sulfur_svg_load_file_config(path, NULL, svg);
}

void sulfur_svg_destroy(sulfur_svg *svg)
{
    if (svg == NULL) {
        return;
    }
    g_object_unref(svg->handle);
    free(svg);
}

sulfur_status sulfur_svg_get_info(const sulfur_svg *svg, sulfur_svg_info *info)
{
    if (svg == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = svg->info;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status make_fragment(const char *id, char **fragment)
{
    if (id == NULL || id[0] == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t length = strlen(id);
    if (length > SIZE_MAX - 2U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *fragment = malloc(length + 2U);
    if (*fragment == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*fragment)[0] = '#';
    memcpy(*fragment + 1U, id, length + 1U);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_has_element(const sulfur_svg *svg, const char *id,
                                      bool *exists)
{
    if (svg == NULL || exists == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *fragment = NULL;
    sulfur_status status = make_fragment(id, &fragment);
    if (status == SULFUR_STATUS_SUCCESS) {
        *exists = rsvg_handle_has_sub(svg->handle, fragment) != FALSE;
    }
    free(fragment);
    return status;
}

sulfur_status sulfur_svg_get_bounds(const sulfur_svg *svg, const char *id,
    sulfur_svg_element_mode mode, uint32_t viewport_width,
    uint32_t viewport_height, sulfur_svg_rect *bounds)
{
    if (svg == NULL || bounds == NULL ||
        (mode != SULFUR_SVG_ELEMENT_ISOLATED && mode != SULFUR_SVG_ELEMENT_LAYER)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *fragment = NULL;
    if (id != NULL) {
        sulfur_status status = make_fragment(id, &fragment);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!rsvg_handle_has_sub(svg->handle, fragment)) {
            free(fragment);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (mode == SULFUR_SVG_ELEMENT_LAYER &&
        (viewport_width == 0U || viewport_height == 0U)) {
        free(fragment);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    RsvgRectangle ink = {0};
    RsvgRectangle viewport = {0.0, 0.0, viewport_width, viewport_height};
    GError *error = NULL;
    gboolean ok = mode == SULFUR_SVG_ELEMENT_ISOLATED
        ? rsvg_handle_get_geometry_for_element(svg->handle, fragment, &ink,
                                                NULL, &error)
        : rsvg_handle_get_geometry_for_layer(svg->handle, fragment, &viewport,
                                              &ink, NULL, &error);
    free(fragment);
    if (error != NULL) {
        g_error_free(error);
    }
    if (!ok) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bounds = (sulfur_svg_rect){
        .x = ink.x, .y = ink.y, .width = ink.width, .height = ink.height,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_set_stylesheet(sulfur_svg *svg, const void *css,
                                         size_t byte_count)
{
    if (svg == NULL || css == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > svg->config.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    GError *error = NULL;
    gboolean ok = rsvg_handle_set_stylesheet(svg->handle, css, byte_count, &error);
    if (error != NULL) {
        g_error_free(error);
    }
    return ok ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static uint8_t unpremultiply(uint8_t component, uint8_t alpha)
{
    if (alpha == 0U) {
        return 0U;
    }
    unsigned int value = ((unsigned int)component * 255U + alpha / 2U) / alpha;
    return (uint8_t)(value > 255U ? 255U : value);
}

sulfur_status sulfur_svg_rasterize_with_options(const sulfur_svg *svg,
    const sulfur_svg_raster_options *options, sulfur_image **image)
{
    if (image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if (svg == NULL || options == NULL || options->width == 0U ||
        options->height == 0U ||
        (options->element_mode != SULFUR_SVG_ELEMENT_ISOLATED &&
         options->element_mode != SULFUR_SVG_ELEMENT_LAYER)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (options->width > svg->config.max_output_dimension ||
        options->height > svg->config.max_output_dimension ||
        options->width > INT_MAX || options->height > INT_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t pixels = (uint64_t)options->width * options->height;
    if (pixels > svg->config.max_output_pixels ||
        pixels > SIZE_MAX / 4U || pixels * 4U > svg->config.max_output_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *fragment = NULL;
    if (options->element_id != NULL) {
        sulfur_status status = make_fragment(options->element_id, &fragment);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!rsvg_handle_has_sub(svg->handle, fragment)) {
            free(fragment);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        (int)options->width, (int)options->height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        free(fragment);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    cairo_t *cr = cairo_create(surface);
    sulfur_status status = cairo_status(cr) == CAIRO_STATUS_SUCCESS
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS && options->background_enabled) {
        const uint8_t *bg = options->background_rgba;
        cairo_set_source_rgba(cr, bg[0] / 255.0, bg[1] / 255.0,
                              bg[2] / 255.0, bg[3] / 255.0);
        cairo_paint(cr);
    }
    RsvgRectangle viewport = {0.0, 0.0, options->width, options->height};
    GError *error = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        gboolean ok = fragment == NULL
            ? rsvg_handle_render_document(svg->handle, cr, &viewport, &error)
            : options->element_mode == SULFUR_SVG_ELEMENT_ISOLATED
                ? rsvg_handle_render_element(svg->handle, cr, fragment,
                                              &viewport, &error)
                : rsvg_handle_render_layer(svg->handle, cr, fragment,
                                            &viewport, &error);
        if (!ok || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (error != NULL) {
        g_error_free(error);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        cairo_surface_flush(surface);
        status = sulfur_image_internal_create(options->width, options->height,
                                               image);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint8_t *source = cairo_image_surface_get_data(surface);
        int source_stride = cairo_image_surface_get_stride(surface);
        for (uint32_t y = 0U; y < options->height; ++y) {
            const uint8_t *row = source + (size_t)y * (size_t)source_stride;
            uint8_t *destination = (*image)->pixels + (size_t)y * (*image)->info.stride;
            for (uint32_t x = 0U; x < options->width; ++x) {
                uint32_t pixel = 0U;
                memcpy(&pixel, row + (size_t)x * 4U, sizeof(pixel));
                uint8_t alpha = (uint8_t)(pixel >> 24U);
                destination[(size_t)x * 4U] = unpremultiply((uint8_t)(pixel >> 16U), alpha);
                destination[(size_t)x * 4U + 1U] = unpremultiply((uint8_t)(pixel >> 8U), alpha);
                destination[(size_t)x * 4U + 2U] = unpremultiply((uint8_t)pixel, alpha);
                destination[(size_t)x * 4U + 3U] = alpha;
            }
        }
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    free(fragment);
    return status;
}

sulfur_status sulfur_svg_rasterize(const sulfur_svg *svg, uint32_t width,
                                    uint32_t height, sulfur_image **image)
{
    sulfur_svg_raster_options options = {
        .width = width, .height = height,
        .element_mode = SULFUR_SVG_ELEMENT_ISOLATED,
    };
    return sulfur_svg_rasterize_with_options(svg, &options, image);
}

sulfur_status sulfur_svg_rasterize_natural(const sulfur_svg *svg,
                                            sulfur_image **image)
{
    if (svg == NULL || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if (!svg->info.has_intrinsic_pixels ||
        svg->info.intrinsic_pixel_width > UINT32_MAX ||
        svg->info.intrinsic_pixel_height > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return sulfur_svg_rasterize(svg,
        (uint32_t)ceil(svg->info.intrinsic_pixel_width),
        (uint32_t)ceil(svg->info.intrinsic_pixel_height), image);
}
