#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#include <sulfur/graphics_svg.h>
#include <sulfur/ui.h>

#include "format/svg/svg_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

static uint64_t now_ns(void)
{
    struct timespec value = {0};
    if (sulfur_monotonic_time(&value) != 0) {
        return 0U;
    }
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

typedef struct svg_timings {
    uint64_t interpretation;
    uint64_t geometry;
    uint64_t recording;
    uint64_t submission;
    uint64_t texture;
    uint64_t readback;
    uint64_t cached_ui;
    uint64_t raster;
} svg_timings;

static sulfur_status measure_cpu(const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent, double width, double height, svg_timings *times)
{
    sulfur_svg_computed_style style = {0};
    uint64_t start = now_ns();
    sulfur_status status = sulfur_svg_resolve_node_style(svg, node, parent, NULL, &style);
    times->interpretation += now_ns() - start;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_svg_path path = {0};
    bool drawable = false;
    start = now_ns();
    status = sulfur_svg_build_shape_path(svg, node, style.font_size, width, height, &path, &drawable);
    if (status == SULFUR_STATUS_SUCCESS && drawable) {
        sulfur_contour_f64 *contours = NULL;
        size_t count = 0U;
        status = sulfur_svg_path_flatten(&path, sulfur_mat3d_identity(), .25, &contours, &count);
        sulfur_contours_free_f64(contours, count);
    }
    sulfur_svg_path_free(&path);
    times->geometry += now_ns() - start;
    for (const sulfur_svg_node *child = sulfur_svg_node_children(node);
         status == SULFUR_STATUS_SUCCESS && child != NULL; child = sulfur_svg_node_next(child)) {
        status = measure_cpu(svg, child, &style, width, height, times);
    }
    sulfur_svg_style_free(&style);
    return status;
}

static sulfur_status measure_graphics(sulfur_graphics_context *graphics,
    const sulfur_svg *svg, uint32_t size, uint32_t iterations, svg_timings *times)
{
    sulfur_graphics_target *target = NULL;
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    size_t bytes = (size_t)size * size * 4U;
    uint8_t *pixels = malloc(bytes);
    if (pixels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, size, size, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    const sulfur_ui_configuration config = {
        .events = events, .graphics = graphics, .context_id = 1U, .width = size, .height = size,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(ui, &button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){0, 0, size, size});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_skin_svg(button, SULFUR_UI_VISUAL_NORMAL,
            svg, NULL, SULFUR_UI_SKIN_CONTAIN, (sulfur_ui_insets){0});
    }

    for (uint32_t i = 0U; i <= iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint64_t start = now_ns();
        status = sulfur_graphics_begin(target, size, size, 1U);
        bool active = status == SULFUR_STATUS_SUCCESS;
        if (active) {
            status = sulfur_graphics_draw_svg(target, svg, NULL, 0, 0, (float)size, (float)size);
        }
        uint64_t recording = now_ns() - start;
        start = now_ns();
        if (active) {
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
        uint64_t submission = now_ns() - start;
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        start = now_ns();
        status = sulfur_graphics_target_read_rgba8(target, pixels, bytes);
        uint64_t readback = now_ns() - start;
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_graphics_texture *texture = NULL;
        start = now_ns();
        status = sulfur_graphics_texture_create_from_svg(graphics, svg, size, size, &texture);
        uint64_t creation = now_ns() - start;
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_graphics_texture_destroy(texture);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        sulfur_image *image = NULL;
        const sulfur_svg_raster_options options = {.width = size, .height = size};
        start = now_ns();
        status = sulfur_graphics_svg_rasterize(graphics, svg, &options, &image);
        uint64_t raster = now_ns() - start;
        sulfur_image_destroy(image);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        start = now_ns();
        status = sulfur_graphics_begin(target, size, size, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_render(ui, target, 1.0);
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
        uint64_t cached_ui = now_ns() - start;
        if (i > 0U) {
            times->recording += recording;
            times->submission += submission;
            times->texture += creation;
            times->readback += readback;
            times->cached_ui += cached_ui;
            times->raster += raster;
        }
    }
    sulfur_graphics_target_destroy(target);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    free(pixels);
    return status;
}

static int measure(const char *name, const char *markup, uint32_t iterations, bool trace_run)
{
    const uint32_t sizes[] = {32U, 128U, 512U};
    sulfur_svg *svg = NULL;
    uint64_t parse_ns = 0U;
    svg_timings cpu = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_svg_destroy(svg);
        uint64_t start = now_ns();
        status = sulfur_svg_load_string(markup, &svg);
        parse_ns += now_ns() - start;
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_svg_information info = {0};
            status = sulfur_svg_get_information(svg, &info);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = measure_cpu(svg, sulfur_svg_root(svg), NULL,
                    info.has_viewbox ? info.viewbox.width : 128.0,
                    info.has_viewbox ? info.viewbox.height : 128.0, &cpu);
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: document preparation failed: %d\n", name, status);
        sulfur_svg_destroy(svg);
        return 1;
    }
    double ns_per_result = (double)iterations * 1000000.0;
    printf("%s parse_ms=%.3f style_ms=%.3f geometry_ms=%.3f\n", name,
        (double)parse_ns / ns_per_result, (double)cpu.interpretation / ns_per_result,
        (double)cpu.geometry / ns_per_result);
    sulfur_graphics_context *graphics = NULL;
    status = sulfur_graphics_context_create(&graphics);
    for (size_t i = trace_run ? 1U : 0U; status == SULFUR_STATUS_SUCCESS &&
         i < (trace_run ? 2U : sizeof(sizes) / sizeof(sizes[0])); ++i) {
        svg_timings gpu = {0};
        status = measure_graphics(graphics, svg, sizes[i], iterations, &gpu);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("%s %u draw_record_ms=%.3f submit_wait_ms=%.3f texture_ms=%.3f "
                   "readback_ms=%.3f cached_ui_ms=%.3f raster_ms=%.3f\n",
                name, sizes[i], (double)gpu.recording / ns_per_result,
                (double)gpu.submission / ns_per_result, (double)gpu.texture / ns_per_result,
                (double)gpu.readback / ns_per_result, (double)gpu.cached_ui / ns_per_result,
                (double)gpu.raster / ns_per_result);
        }
    }
    if (graphics != NULL) {
        sulfur_status cleanup = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    sulfur_svg_destroy(svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: graphics benchmark failed: %d\n", name, status);
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

static int measure_file(void)
{
    const char *path = "examples/format/sample.svg";
    const uint32_t iterations = 30U;
    char markup[8192];
    size_t length = 0U;
    uint64_t start = now_ns();
    for (uint32_t i = 0U; i < iterations; ++i) {
        FILE *file = fopen(path, "rb");
        if (file == NULL) {
            return 1;
        }
        length = fread(markup, 1U, sizeof(markup) - 1U, file);
        int failed = ferror(file);
        if (fclose(file) != 0 || failed || length == sizeof(markup) - 1U) {
            return 1;
        }
    }
    uint64_t read_ns = now_ns() - start;
    markup[length] = '\0';
    start = now_ns();
    for (uint32_t i = 0U; i < iterations; ++i) {
        sulfur_svg *svg = NULL;
        if (sulfur_svg_load_file(path, &svg) != SULFUR_STATUS_SUCCESS) {
            return 1;
        }
        sulfur_svg_destroy(svg);
    }
    uint64_t file_load_ns = now_ns() - start;
    printf("sample file_read_ms=%.3f file_load_ms=%.3f\n",
           (double)read_ns / (double)iterations / 1000000.0,
           (double)file_load_ns / (double)iterations / 1000000.0);
    return measure("sample", markup, iterations, false);
}

int main(int argc, char **argv)
{
    const char *simple =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
        "<circle cx='32' cy='32' r='28' fill='#358cdf'/></svg>";
    const char *artwork =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
        "<defs><linearGradient id='g'><stop stop-color='#fa4'/>"
        "<stop offset='1' stop-color='#45c'/></linearGradient>"
        "<clipPath id='c'><circle cx='32' cy='32' r='29'/></clipPath>"
        "<filter id='f'><feGaussianBlur stdDeviation='1'/></filter></defs>"
        "<g clip-path='url(#c)'><path d='M0 64 C10 4 24 4 32 32 S55 60 64 0 L64 64 Z' "
        "fill='url(#g)' filter='url(#f)'/>"
        "<path d='M4 12 Q32 -10 60 12 T60 50' fill='none' stroke='#fff' "
        "stroke-width='3'/></g></svg>";
    if (argc == 2 && strcmp(argv[1], "--trace") == 0) {
        return measure("artwork", artwork, 1U, true);
    }
    if (argc != 1) {
        fputs("Usage: svg_benchmark [--trace]\n", stderr);
        return 1;
    }
    return measure("simple", simple, 30U, false) ||
           measure("artwork", artwork, 30U, false) || measure_file();
}
