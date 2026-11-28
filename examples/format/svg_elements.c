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
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_svg_node *node = sulfur_svg_find_element(svg, ids[i]);
            printf("element %s: %s\n", ids[i], sulfur_svg_node_name(node));
        }
    }
    sulfur_svg_destroy(svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG elements example failed: %d\n", status);
        return 1;
    }
    return 0;
}
