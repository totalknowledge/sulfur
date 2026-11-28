#include <sulfur/format/svg.h>

#include <stdio.h>

static sulfur_status report_document(const char *name, sulfur_svg *svg)
{
    sulfur_svg_info info = {0};
    sulfur_status status = sulfur_svg_get_info(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    printf("%s: viewBox=%g,%g %g x %g intrinsic=%s\n", name,
        info.viewbox.x, info.viewbox.y, info.viewbox.width, info.viewbox.height,
        info.has_intrinsic_pixels ? "yes" : "no");
    const uint32_t sizes[] = {16U, 64U, 256U};
    for (size_t i = 0U; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        sulfur_image *image = NULL;
        status = sulfur_svg_rasterize(svg, sizes[i], sizes[i], &image);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_image_info image_info = {0};
        status = sulfur_image_get_info(image, &image_info);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("  %u x %u: %zu RGBA8 bytes\n", image_info.width,
                   image_info.height, image_info.byte_count);
        }
        sulfur_image_destroy(image);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

int main(int argc, char **argv)
{
    const char *inline_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<circle cx='50' cy='50' r='40' fill='#4488ff'/></svg>";
    const char *path = argc > 1 ? argv[1] : "examples/format/sample.svg";
    sulfur_svg *inline_svg = NULL;
    sulfur_svg *file_svg = NULL;
    sulfur_status status = sulfur_svg_load_string(inline_markup, &inline_svg);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_file(path, &file_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = report_document("inline", inline_svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = report_document(path, file_svg);
    }
    sulfur_svg_destroy(file_svg);
    sulfur_svg_destroy(inline_svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG example failed: %d\n", status);
        return 1;
    }
    return 0;
}
