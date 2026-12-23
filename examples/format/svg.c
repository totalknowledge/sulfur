#include <sulfur/format/svg.h>

#include <stdio.h>

static sulfur_status report_document(const char *name, sulfur_svg *svg)
{
    sulfur_svg_information info = {0};
    sulfur_status status = sulfur_svg_get_information(svg, &info);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    printf("%s: viewBox=%g,%g %g x %g intrinsic=%s\n", name,
        info.viewbox.x, info.viewbox.y, info.viewbox.width, info.viewbox.height,
        info.has_intrinsic_pixels ? "yes" : "no");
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
