#include <sulfur/format/svg.h>

#include <stdio.h>

int main(void)
{
    const char *markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<circle id='sun' cx='25' cy='50' r='20' fill='#ffcc33'/>"
        "<path id='wave' d='M50 50 Q75 0 100 50 Q75 100 50 50Z' fill='#3388ff'/>"
        "</svg>";
    sulfur_svg *svg = NULL;
    sulfur_status status = sulfur_svg_load_string(markup, &svg);
    const char *ids[] = {"sun", "wave"};
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 2U; ++i) {
        bool exists = false;
        status = sulfur_svg_has_element(svg, ids[i], &exists);
        if (status == SULFUR_STATUS_SUCCESS && !exists) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_svg_raster_options options = {
            .width = 64U,
            .height = 64U,
            .element_id = ids[i],
            .element_mode = SULFUR_SVG_ELEMENT_ISOLATED,
        };
        sulfur_image *image = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_svg_rasterize_with_options(svg, &options, &image);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_image_info info = {0};
            status = sulfur_image_get_info(image, &info);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("element %s: %u x %u, %zu bytes\n", ids[i],
                       info.width, info.height, info.byte_count);
            }
        }
        sulfur_image_destroy(image);
    }
    sulfur_svg_destroy(svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG elements example failed: %d\n", status);
        return 1;
    }
    return 0;
}
