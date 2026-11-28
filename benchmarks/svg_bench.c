#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics_svg.h>

#include <stdint.h>
#include <stdio.h>
#include <time.h>

static uint64_t now_ns(void)
{
    struct timespec value = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) {
        return 0U;
    }
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static int measure(const char *name, const char *markup)
{
    const uint32_t sizes[] = {32U, 128U, 512U};
    const uint32_t iterations = 30U;
    sulfur_svg *svg = NULL;
    uint64_t start = now_ns();
    for (uint32_t i = 0U; i < iterations; ++i) {
        if (sulfur_svg_load_string(markup, &svg) != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s: parse failed\n", name);
            return 1;
        }
        sulfur_svg_destroy(svg);
    }
    uint64_t parse_ns = now_ns() - start;
    if (sulfur_svg_load_string(markup, &svg) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    printf("%s parse_ms=%.3f\n", name,
           (double)parse_ns / (double)iterations / 1000000.0);
    sulfur_graphics_context *graphics = NULL;
    if (sulfur_graphics_context_create(&graphics) != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_destroy(svg);
        return 1;
    }
    for (size_t size = 0U; size < sizeof(sizes) / sizeof(sizes[0]); ++size) {
        start = now_ns();
        for (uint32_t i = 0U; i < iterations; ++i) {
            sulfur_image *image = NULL;
            sulfur_svg_raster_options options = {
                .width = sizes[size], .height = sizes[size],
            };
            sulfur_status status = sulfur_graphics_svg_rasterize(graphics,
                svg, &options, &image);
            if (status != SULFUR_STATUS_SUCCESS) {
                fprintf(stderr, "%s: rasterization failed: %d\n", name, status);
                (void)sulfur_graphics_context_destroy(graphics);
                sulfur_svg_destroy(svg);
                return 1;
            }
            sulfur_image_destroy(image);
        }
        printf("%s raster_%u_ms=%.3f\n", name, sizes[size],
               (double)(now_ns() - start) / (double)iterations / 1000000.0);
    }
    (void)sulfur_graphics_context_destroy(graphics);
    sulfur_svg_destroy(svg);
    return 0;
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
    return measure("sample", markup);
}

int main(void)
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
    return measure("simple", simple) || measure("artwork", artwork) ||
           measure_file();
}
