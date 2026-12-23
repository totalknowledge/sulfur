#include <sulfur/format.h>
#include <sulfur/graphics_svg.h>

#include <assert.h>

#include <stdio.h>
#include <string.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
           status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
           status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static sulfur_status test_nested_images(sulfur_graphics_context *graphics)
{
    char documents[2][16384] = {
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 8 8'>"
        "<rect width='8' height='8' fill='red'/></svg>"
    };
    const char prefix[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 8 8'>"
        "<image width='8' height='8' href='data:image/svg+xml,";
    const char suffix[] = "'/></svg>";
    const char hex[] = "0123456789ABCDEF";
    for (size_t depth = 1U; depth <= 9U; ++depth) {
        char *dst = documents[depth % 2U];
        const char *src = documents[(depth - 1U) % 2U];
        size_t length = sizeof(prefix) - 1U;
        memcpy(dst, prefix, length);
        while (*src != '\0') {
            if (length + 3U + sizeof(suffix) > sizeof(documents[0])) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            unsigned char ch = (unsigned char)*src++;
            if (ch == '<' || ch == '>' || ch == '\'' || ch == '%') {
                dst[length++] = '%';
                dst[length++] = hex[ch >> 4U];
                dst[length++] = hex[ch & 15U];
            } else {
                dst[length++] = (char)ch;
            }
        }
        memcpy(dst + length, suffix, sizeof(suffix));
    }
    const sulfur_svg_raster_options options = {.width = 8U, .height = 8U};
    for (size_t depth = 8U; depth <= 9U; ++depth) {
        sulfur_svg *svg = NULL;
        sulfur_status status = sulfur_svg_load_string(documents[depth % 2U], &svg);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_image *image = NULL;
        status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
        sulfur_svg_destroy(svg);
        if (depth == 8U && status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(image, &pixels);
            if (status == SULFUR_STATUS_SUCCESS &&
                (pixels[0] != 255U || pixels[1] != 0U || pixels[3] != 255U)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        } else if (depth == 9U) {
            status = status == SULFUR_STATUS_INVALID_RANGE && image == NULL
                         ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sulfur_image_destroy(image);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_deferred_budget(sulfur_graphics_context *graphics)
{
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 32 32'>"
        "<defs><g id='group' opacity='0.5'><rect width='32' height='32'/>"
        "<rect width='16' height='16'/></g></defs>"
        "<use href='#group'/><use href='#group'/><use href='#group'/>"
        "<use href='#group'/><use href='#group'/><use href='#group'/></svg>";
    sulfur_svg_configuration cfg;
    sulfur_svg_configuration_default(&cfg);
    cfg.max_output_bytes = 32U * 32U * 4U;
    sulfur_svg *svg = NULL;
    sulfur_status status = sulfur_svg_load_memory_configuration(
        markup, sizeof(markup) - 1U, &cfg, &svg);
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 32U, 32U, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(target, 32U, 32U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){1, 0, 0, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t attempt = 0U; attempt < 2U; ++attempt) {
            if (sulfur_graphics_draw_svg(target, svg, NULL, 0, 0, 32, 32) !=
                SULFUR_STATUS_INVALID_RANGE) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint8_t pixels[32U * 32U * 4U];
        status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels));
        if (status == SULFUR_STATUS_SUCCESS && (pixels[0] != 255U || pixels[3] != 255U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_graphics_target_destroy(target);
    sulfur_svg_destroy(svg);
    return status;
}

static sulfur_status test_texture_alpha(sulfur_graphics_context *graphics)
{
    sulfur_svg *svg = NULL;
    sulfur_graphics_target *source = NULL;
    sulfur_graphics_target *output = NULL;
    sulfur_graphics_texture *straight = NULL;
    sulfur_graphics_texture *premultiplied = NULL;
    sulfur_graphics_texture *transferred = NULL;
    const uint8_t initial[] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 51, 102, 153, 255,
    };
    const sulfur_graphics_image_region update = {0U, 0U, 1U, 1U};
    const sulfur_graphics_image_region copy = {1U, 0U, 2U, 1U};
    const uint8_t upload[] = {96, 160, 224, 128};
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, 3U, 1U, &source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(source, 3U, 1U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(source, (sulfur_graphics_color){0, 0, 0, 0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(source, 0, 0, 1, 1,
            (sulfur_graphics_color){1, 0, 0, 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(source, 1, 0, 1, 1,
            (sulfur_graphics_color){0, 1, 0, 0.25f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(source);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint8_t pixels[12];
        status = sulfur_graphics_target_read_rgba8(source, pixels, sizeof(pixels));
        if (status == SULFUR_STATUS_SUCCESS &&
            (pixels[0] < 252U || pixels[3] < 127U || pixels[3] > 129U ||
             pixels[5] < 252U || pixels[7] < 63U || pixels[7] > 65U ||
             memcmp(pixels + 8U, initial, 4U) != 0)) {
            fprintf(stderr, "offscreen RGBA readback: %u %u %u %u, %u %u %u %u, %u %u %u %u\n",
                pixels[0], pixels[1], pixels[2], pixels[3],
                pixels[4], pixels[5], pixels[6], pixels[7],
                pixels[8], pixels[9], pixels[10], pixels[11]);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 4U, 1U, initial, &straight);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_string(
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 4 1'>"
            "<rect x='3' width='1' height='1' fill='#336699'/></svg>", &svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_svg(graphics, svg, 4U, 1U, &premultiplied);
    }
    sulfur_graphics_texture *textures[] = {straight, premultiplied};
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 2U; ++i) {
        status = sulfur_graphics_texture_update(textures[i], update, upload);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_texture_copy_from_target(textures[i], copy, source);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_take_texture(source, &transferred);
    }
    sulfur_graphics_target_destroy(source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 4U, 5U, &output);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(output, 4U, 5U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(output, (sulfur_graphics_color){0, 0, 0, 0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(output, 0, 2, 4, 2,
            (sulfur_graphics_color){1, 1, 1, 1});
    }
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 4U; ++i) {
        status = sulfur_graphics_draw_masked(output, 0, (float)i, 4, 1,
            textures[i % 2U], SULFUR_GRAPHICS_FILTER_NEAREST, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_masked(output, 0, 4, 3, 1,
            transferred, SULFUR_GRAPHICS_FILTER_NEAREST, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(output);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint8_t pixels[4U * 5U * 4U];
        status = sulfur_graphics_target_read_rgba8(output, pixels, sizeof(pixels));
        const uint8_t expected[] = {
            96,160,224,128, 255,0,0,128, 0,255,0,64, 51,102,153,255,
            96,160,224,128, 255,0,0,128, 0,255,0,64, 51,102,153,255,
            197,215,240,255, 255,187,187,255, 224,255,224,255, 51,102,153,255,
            197,215,240,255, 255,187,187,255, 224,255,224,255, 51,102,153,255,
            255,0,0,128, 0,255,0,64, 0,0,0,0, 0,0,0,0,
        };
        for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(pixels); ++i) {
            int difference = (int)pixels[i] - (int)expected[i];
            if (difference < -3 || difference > 3) {
                fprintf(stderr, "texture alpha channel %zu: got %u, expected %u\n",
                    i, pixels[i], expected[i]);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_graphics_target_destroy(output);
    (void)sulfur_graphics_texture_destroy(transferred);
    (void)sulfur_graphics_texture_destroy(premultiplied);
    (void)sulfur_graphics_texture_destroy(straight);
    sulfur_svg_destroy(svg);
    return status;
}

static sulfur_status test_svg_paints(sulfur_graphics_context *graphics)
{
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 52 8'><defs>"
        "<radialGradient id='radial' gradientUnits='userSpaceOnUse' cx='2.5' cy='3.5' r='2' "
        "spreadMethod='reflect' gradientTransform='translate(1 0)'>"
        "<stop stop-color='red'/><stop offset='.5' stop-color='lime'/>"
        "<stop offset='1' stop-color='blue'/></radialGradient>"
        "<clipPath id='top'><path d='M8 0h4v4H8z'/></clipPath>"
        "<clipPath id='union'><path d='M8 0h4v8H8z' clip-path='url(#top)'/>"
        "<rect x='14' width='2' height='8'/></clipPath>"
        "<mask id='alpha' style='mask-type:alpha'><rect x='16' width='8' height='8' "
        "fill='black' fill-opacity='.5'/></mask>"
        "<mask id='lum' mask-type='alpha' style='mask-type:luminance'>"
        "<rect x='24' width='4' height='8' fill='red'/></mask>"
        "<pattern id='pat' width='4' height='4' patternUnits='userSpaceOnUse' "
        "patternTransform='translate(1 0)'><rect width='2' height='4' fill='red'/></pattern>"
        "<pattern id='bbox' width='.5' height='1' patternContentUnits='objectBoundingBox' "
        "patternTransform='translate(.125 0)'><rect width='.25' height='1' fill='red'/></pattern>"
        "</defs><rect width='8' height='8' fill='url(#radial)'/>"
        "<rect x='8' width='8' height='8' clip-path='url(#union)' fill='blue'/>"
        "<g mask='url(#alpha)' opacity='.5'><rect x='16' width='8' height='8' fill='lime'/>"
        "<rect x='16' width='4' height='8' fill='lime'/></g>"
        "<rect x='24' width='4' height='8' fill='white' mask='url(#lum)'/>"
        "<rect x='28' width='8' height='8' fill='url(#pat)'/>"
        "<rect x='36' width='16' height='8' fill='url(#bbox)'/></svg>";
    sulfur_svg *svg = NULL;
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_load_string(markup, &svg);
    const sulfur_svg_raster_options options = {.width = 52U, .height = 8U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
    }
    const uint8_t *pixels = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_pixels(image, &pixels);
    }
    const uint8_t expected[][4] = {
        {3,3,0,255}, {4,3,1,255}, {5,3,2,255}, {7,3,0,255},
        {9,2,2,255}, {9,6,3,0}, {14,6,2,255}, {12,2,3,0},
        {17,2,3,64}, {22,2,3,64}, {25,2,3,54},
        {29,2,0,255}, {31,2,3,32}, {32,2,3,0}, {33,2,0,255},
        {36,2,3,0}, {39,2,0,255}, {44,2,3,0}, {48,2,0,255},
    };
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS &&
         i < sizeof(expected) / sizeof(expected[0]); ++i) {
        const uint8_t *sample = expected[i];
        uint8_t value = pixels[(sample[1] * 52U + sample[0]) * 4U + sample[2]];
        int delta = (int)value - (int)sample[3];
        if (delta < -3 || delta > 3) {
            fprintf(stderr, "SVG paint (%u,%u) channel %u: got %u, expected %u\n",
                sample[0], sample[1], sample[2], value, sample[3]);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
    return status;
}

static sulfur_status test_svg_text_and_filters(sulfur_graphics_context *graphics)
{
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 84 44'><defs>"
        "<filter id='shadow' filterUnits='userSpaceOnUse' x='0' y='0' width='84' height='44'>"
        "<feOffset in='SourceAlpha' dx='8' result='offset'/>"
        "<feFlood flood-color='lime' result='flood'/>"
        "<feComposite in='flood' in2='offset' operator='in' result='shadow'/>"
        "<feMerge><feMergeNode in='shadow'/><feMergeNode in='SourceGraphic'/></feMerge></filter>"
        "</defs><text id='text' x='42' y='16' font-size='16' text-anchor='middle'>"
        "A <tspan>é </tspan>B</text>"
        "<text x='42' y='36' font-size='16' text-anchor='middle'>A é B</text>"
        "<rect x='1' y='5' width='5' height='5' fill='red' fill-opacity='.5' filter='url(#shadow)'/>"
        "<image x='76' y='1' width='4' height='4' "
        "href='data:image/x-portable-pixmap,P6%0A1%201%0A255%0A%01%02%FF'/>"
        "<image x='76' y='6' width='4' height='2' href='data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABAQMAAADO7O3JAAAABlBMVEX/AAAA/wDSh+9x"
        "AAAAAnRSTlMAgJsrThgAAAAKSURBVHicY3AAAABCAEEpN/TvAAAAAElFTkSuQmCC'/></svg>";
    sulfur_svg *svg = NULL;
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_svg_load_string(markup, &svg);
    const sulfur_svg_raster_options options = {.width = 84U, .height = 44U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint8_t *pixels = NULL;
        status = sulfur_image_get_pixels(image, &pixels);
        size_t glyph_pixels = 0U;
        for (size_t y = 0U; status == SULFUR_STATUS_SUCCESS && y < 20U; ++y) {
            for (size_t x = 16U; x < 72U; ++x) {
                uint8_t top = pixels[(y * 84U + x) * 4U + 3U];
                uint8_t bottom = pixels[((y + 20U) * 84U + x) * 4U + 3U];
                if (top != bottom) {
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                    break;
                }
                glyph_pixels += top > 0U;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *red = pixels + (7U * 84U + 3U) * 4U;
            const uint8_t *green = pixels + (7U * 84U + 11U) * 4U;
            const uint8_t *blue = pixels + (2U * 84U + 77U) * 4U;
            const uint8_t *png = pixels + (6U * 84U + 76U) * 4U;
            if (glyph_pixels == 0U || red[0] < 250U || green[1] < 250U || blue[2] < 250U ||
                red[3] < 127U || red[3] > 129U || green[3] < 127U || green[3] > 129U ||
                blue[3] != 255U || png[3] != 0U || png[4] > 3U || png[5] < 248U ||
                png[7] < 30U || png[7] > 34U || png[15] < 127U || png[15] > 129U) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_font *font = NULL;
        status = sulfur_graphics_get_default_font(graphics, &font);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_svg_raster_options text_options = options;
            text_options.element_id = "text";
            text_options.element_mode = SULFUR_SVG_ELEMENT_LAYER;
            sulfur_svg_rect bounds;
            status = sulfur_graphics_svg_get_ink_bounds(graphics, svg, &text_options, font, &bounds);
            if (status == SULFUR_STATUS_SUCCESS &&
                (bounds.width <= 0.0 || bounds.height <= 0.0 || bounds.y + bounds.height > 17.0)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_svg_destroy(svg);
    return status;
}

static sulfur_status test_rendered_hit_and_bounds(sulfur_graphics_context *graphics)
{
    sulfur_svg *svg = NULL;
    sulfur_status status = sulfur_svg_load_string(
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 12 12'>"
        "<defs><mask id='m' mask-type='alpha'><rect x='2' y='4' width='6' height='3'"
        " fill-opacity='.5'/></mask></defs>"
        "<rect width='12' height='12' mask='url(#m)'/></svg>", &svg);
    const sulfur_svg_raster_options options = {
        .width = 12U, .height = 12U, .background_enabled = true, .background_rgba = {0,0,0,255},
    };
    bool inside = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_svg_hit_test(graphics, svg, &options, 4, 5, 100, &inside);
        if (status == SULFUR_STATUS_SUCCESS && !inside) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_svg_hit_test(graphics, svg, &options, 0, 0, 0, &inside);
        if (status == SULFUR_STATUS_SUCCESS && inside) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_svg_rect bounds;
        status = sulfur_graphics_svg_get_ink_bounds(graphics, svg, &options, NULL, &bounds);
        if (status == SULFUR_STATUS_SUCCESS &&
            (bounds.x != 2 || bounds.y != 4 || bounds.width != 6 || bounds.height != 3)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_svg_destroy(svg);
    return status;
}

static sulfur_status test_filter_primitives(sulfur_graphics_context *graphics)
{
    const struct {
        const char *markup;
        uint8_t x, y;
        uint8_t minimum[4], maximum[4];
    } cases[] = {
        {"<feGaussianBlur stdDeviation='1'/>", 6, 7, {248,0,0,22}, {255,3,3,66}},
        {"<feComponentTransfer><feFuncR type='linear' slope='0'/>"
         "<feFuncG type='linear' intercept='1'/><feFuncA type='linear' slope='.5'/>"
         "</feComponentTransfer>", 7, 7, {0,250,0,126}, {3,255,3,130}},
        {"<feFlood flood-color='cyan' result='c'/><feBlend in='SourceGraphic' in2='c' mode='multiply'/>",
         7, 7, {0,0,0,254}, {3,3,3,255}},
        {"<feDropShadow dx='4' dy='0' stdDeviation='0' flood-color='lime'/>",
         11, 7, {0,250,0,254}, {3,255,3,255}},
        {"<feMorphology radius='1' operator='dilate'/>", 6, 7, {250,0,0,254}, {255,3,3,255}},
        {"<feConvolveMatrix order='1' kernelMatrix='1'/>", 7, 7, {250,0,0,254}, {255,3,3,255}},
        {"<feDisplacementMap in2='SourceGraphic' scale='0'/>", 7, 7, {250,0,0,254}, {255,3,3,255}},
        {"<feDiffuseLighting><feDistantLight elevation='90'/></feDiffuseLighting>",
         1, 1, {250,250,250,254}, {255,255,255,255}},
        {"<feSpecularLighting specularConstant='.5'><feDistantLight elevation='90'/>"
         "</feSpecularLighting>", 1, 1, {250,250,250,126}, {255,255,255,130}},
    };
    const sulfur_svg_raster_options options = {.width = 16U, .height = 16U};
    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char markup[512];
        int length = snprintf(markup, sizeof(markup),
            "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'>"
            "<defs><filter id='f' filterUnits='userSpaceOnUse' x='0' y='0' "
            "width='16' height='16'>%s</filter></defs>"
            "<rect x='7' y='7' width='2' height='2' fill='red' filter='url(#f)'/></svg>",
            cases[i].markup);
        if (length < 0 || (size_t)length >= sizeof(markup)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_svg *svg = NULL;
        sulfur_image *image = NULL;
        sulfur_status status = sulfur_svg_load_memory(markup, (size_t)length, &svg);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(image, &pixels);
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint8_t *pixel = pixels + (cases[i].y * 16U + cases[i].x) * 4U;
                for (size_t c = 0U; c < 4U; ++c) {
                    if (pixel[c] < cases[i].minimum[c] || pixel[c] > cases[i].maximum[c]) {
                        fprintf(stderr, "filter %s gave RGBA %u %u %u %u\n",
                            cases[i].markup, pixel[0], pixel[1], pixel[2], pixel[3]);
                        status = SULFUR_STATUS_INITIALIZATION_FAILED;
                        break;
                    }
                }
            }
        }
        sulfur_image_destroy(image);
        sulfur_svg_destroy(svg);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_visual_and_state(sulfur_graphics_context *graphics)
{
    static const char markup[] = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 4 4'>"
        "<rect width='4' height='4' fill='#00ff00'/></svg>";
    sulfur_visual *vector = NULL, *raster = NULL;
    assert(sulfur_visual_load_memory(markup, sizeof(markup) - 1U, NULL, &vector) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_visual_load("data:image/x-portable-pixmap;base64,UDYKMSAxCjI1NQr/AAA=", &raster) ==
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target = NULL;
    assert(sulfur_graphics_offscreen_target_create(graphics, 12U, 4U, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_begin(target, 12U, 4U, 1U) == SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_color black = {0.f, 0.f, 0.f, 1.f};
    assert(sulfur_graphics_clear(target, black) == SULFUR_STATUS_SUCCESS);

    assert(sulfur_graphics_push_state(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_set_mapping(target, sulfur_transform_translation_f32((sulfur_vec3f){4, 0, 0})) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_set_clip(target, 4.f, 0.f, 4.f, 4.f) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_draw_visual(target, vector, 0.f, 0.f, 4.f, 4.f) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_pop_state(target) == SULFUR_STATUS_SUCCESS);

    assert(sulfur_graphics_push_state(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_draw_visual(target, raster, 8.f, 0.f, 4.f, 4.f) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target, black) == SULFUR_STATUS_RESOURCE_BUSY);
    assert(sulfur_graphics_end(target) == SULFUR_STATUS_RESOURCE_BUSY);
    assert(sulfur_graphics_discard_state(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_draw_visual(target, raster, 0.f, 0.f, 4.f, 4.f) == SULFUR_STATUS_SUCCESS);
    sulfur_visual_destroy(vector);
    sulfur_visual_destroy(raster);

    assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
    uint8_t pixels[12U * 4U * 4U];
    assert(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)) == SULFUR_STATUS_SUCCESS);
    assert(memcmp(pixels + (12U + 1U) * 4U, (const uint8_t[]){255, 0, 0, 255}, 4U) == 0);
    assert(memcmp(pixels + (12U + 5U) * 4U, (const uint8_t[]){0, 255, 0, 255}, 4U) == 0);
    assert(memcmp(pixels + (12U + 9U) * 4U, (const uint8_t[]){0, 0, 0, 255}, 4U) == 0);
    sulfur_graphics_target_destroy(target);
}

int main(void)
{
    const char *markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
        "<circle cx='32' cy='32' r='24' fill='#4488ff' fill-opacity='0.7'/>"
        "</svg>";
    sulfur_svg *svg = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_texture *texture = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_sprite_geometry *sprite = NULL;
    const char *stage = "load";
    sulfur_status status = sulfur_svg_load_string(markup, &svg);
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "graphics context";
        status = sulfur_graphics_context_create(&graphics);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        sulfur_svg_destroy(svg);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        test_visual_and_state(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "nested image depth and pixels";
        status = test_nested_images(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "deferred allocation budget and rollback";
        status = test_deferred_budget(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "texture alpha, partial GPU copies, CPU upload, and transfer";
        status = test_texture_alpha(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "radial gradient, nested clip union, masks, opacity and pattern";
        status = test_svg_paints(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "mixed-span text, SourceAlpha filter chain, and embedded PNM";
        status = test_svg_text_and_filters(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "rendered alpha hit testing and ink bounds";
        status = test_rendered_hit_and_bounds(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "filter primitive pixels";
        status = test_filter_primitives(graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "offscreen target";
        status = sulfur_graphics_offscreen_target_create(graphics, 64U, 64U,
                                                          &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "texture create";
        status = sulfur_graphics_texture_create_from_svg(graphics, svg,
            64U, 64U, &texture);
    }
    sulfur_image *raster = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "Vulkan raster readback";
        sulfur_svg_raster_options options = {.width = 64U, .height = 64U};
        status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &raster);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(raster, &pixels);
            if (status == SULFUR_STATUS_SUCCESS &&
                (pixels[(32U * 64U + 32U) * 4U + 3U] < 160U ||
                 pixels[(2U * 64U + 2U) * 4U + 3U] != 0U)) {
                fprintf(stderr, "SVG readback alpha center=%u corner=%u\n",
                    pixels[(32U * 64U + 32U) * 4U + 3U],
                    pixels[(2U * 64U + 2U) * 4U + 3U]);
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_image_destroy(raster);
    raster = NULL;
    const char *composed =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
        "<defs><linearGradient id='gradient'><stop stop-color='#ff0000'/>"
        "<stop offset='1' stop-color='#0000ff'/></linearGradient>"
        "<clipPath id='clip'><rect width='10' height='20'/></clipPath>"
        "</defs><g transform='translate(2 0)' clip-path='url(#clip)'>"
        "<rect width='20' height='20' fill='url(#gradient)'/></g></svg>";
    sulfur_svg *composed_svg = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "composed SVG load";
        status = sulfur_svg_load_string(composed, &composed_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "gradient and clip readback";
        sulfur_svg_raster_options options = {.width = 20U, .height = 20U};
        status = sulfur_graphics_svg_rasterize(graphics, composed_svg,
            &options, &raster);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(raster, &pixels);
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint8_t *left = pixels + (10U * 20U + 4U) * 4U;
                const uint8_t *right = pixels + (10U * 20U + 14U) * 4U;
                if (left[3] < 250U || left[0] <= left[2] || right[3] != 0U)
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
    }
    sulfur_image_destroy(raster);
    sulfur_svg_destroy(composed_svg);
    const char *elements =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<rect id='left' width='20' height='100' fill='red'/>"
        "<rect id='right' class='themed' x='80' width='20' "
        "height='100' fill='blue'/></svg>";
    sulfur_svg *elements_svg = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "selected element load";
        status = sulfur_svg_load_string(elements, &elements_svg);
    }
    sulfur_svg_raster_options selected = {
        .width = 20U, .height = 20U, .element_id = "right",
        .element_mode = SULFUR_SVG_ELEMENT_ISOLATED,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "isolated element readback";
        status = sulfur_graphics_svg_rasterize(graphics, elements_svg,
            &selected, &raster);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(raster, &pixels);
            if (status == SULFUR_STATUS_SUCCESS &&
                (pixels[(10U * 20U + 2U) * 4U + 2U] < 250U ||
                 pixels[(10U * 20U + 2U) * 4U + 3U] < 250U))
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_image_destroy(raster);
    raster = NULL;
    const char css[] = ".themed { fill: #00ff00 !important; }";
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "stylesheet override";
        status = sulfur_svg_set_stylesheet(elements_svg, css,
            sizeof(css) - 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "styled element readback";
        status = sulfur_graphics_svg_rasterize(graphics, elements_svg,
            &selected, &raster);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(raster, &pixels);
            if (status == SULFUR_STATUS_SUCCESS &&
                (pixels[(10U * 20U + 2U) * 4U + 1U] < 250U ||
                 pixels[(10U * 20U + 2U) * 4U + 2U] != 0U))
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_image_destroy(raster);
    raster = NULL;
    sulfur_svg_destroy(elements_svg);
    const char *path_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
        "<path d='M10 1 19 10 10 19 1 10Z' fill='#ff0000'/></svg>";
    sulfur_svg *path_svg = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "filled path load";
        status = sulfur_svg_load_string(path_markup, &path_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "filled path readback";
        sulfur_svg_raster_options options = {.width = 20U, .height = 20U};
        status = sulfur_graphics_svg_rasterize(graphics, path_svg,
            &options, &raster);
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(raster, &pixels);
            if (status == SULFUR_STATUS_SUCCESS &&
                (pixels[(10U * 20U + 10U) * 4U + 3U] < 250U ||
                 pixels[(1U * 20U + 1U) * 4U + 3U] != 0U))
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_image_destroy(raster);
    raster = NULL;
    sulfur_svg_destroy(path_svg);
    const float positions[] = {0.0f, 0.0f, 64.0f, 0.0f, 64.0f, 64.0f, 0.0f, 64.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_description quad_desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "geometry create";
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "begin";
        status = sulfur_graphics_begin(target, 64U, 64U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "clear";
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.2f, 0.1f, 0.3f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "orthographic";
        status = sulfur_graphics_set_orthographic(target, 0.0f, 64.0f, 0.0f, 64.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "draw textured";
        status = sulfur_graphics_draw_textured(target, quad, texture, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "end";
        status = sulfur_graphics_end(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "wait";
        status = sulfur_graphics_target_wait(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "texture update";
        status = sulfur_graphics_texture_update_from_svg(texture,
            (sulfur_graphics_image_region){.width = 64U, .height = 64U}, svg);
    }
    sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 100U, .max_error = 0.5f,
        .max_vertices = 256U, .edge_padding = 0.0f,
    };
    uint32_t required_vertices = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite create";
        status = sulfur_graphics_sprite_geometry_create_from_svg(graphics,
            svg, 64U, 64U, &settings, &required_vertices, &sprite);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite mesh";
        sulfur_graphics_sprite_mesh_view mesh = {0};
        status = sulfur_graphics_sprite_geometry_get_mesh(sprite, &mesh);
        if (status == SULFUR_STATUS_SUCCESS && mesh.vertex_count == 0U) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite update";
        bool regenerated = true;
        status = sulfur_graphics_sprite_geometry_update_from_svg(sprite,
            svg, 64U, 64U, &settings, &required_vertices, &regenerated);
        if (status == SULFUR_STATUS_SUCCESS && regenerated) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (sprite != NULL) {
        sulfur_status end = sulfur_graphics_sprite_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_svg_destroy(svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG Graphics integration failed at %s: %d\n", stage, status);
        return 1;
    }
    return 0;
}
