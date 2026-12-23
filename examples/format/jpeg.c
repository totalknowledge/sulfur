#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include <sulfur/format/image.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("Usage: jpeg FILE\n", stderr);
        return 2;
    }
    const char *directory = getenv("BUILD_WORKING_DIRECTORY");
    if (argv[1][0] != '/' && directory != NULL && chdir(directory) != 0) {
        perror("JPEG working directory");
        return 1;
    }
    struct timespec start, end;
    if (sulfur_monotonic_time(&start) != 0) {
        return 1;
    }
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_image_load_file(argv[1], NULL, &image);
    if (sulfur_monotonic_time(&end) != 0) {
        sulfur_image_destroy(image);
        return 1;
    }
    sulfur_image_jpeg_information jpeg;
    sulfur_image_information decoded;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_jpeg_information(image, &jpeg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_information(image, &decoded);
    }
    sulfur_image_destroy(image);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Could not decode JPEG %s (Sulfur status %d)\n", argv[1], status);
        return 1;
    }
    const char *const colors[] = {"grayscale", "RGB", "YCbCr", "CMYK", "YCCK"};
    const char *const units[] = {"aspect ratio", "per inch", "per centimeter"};
    printf("%s\nSource dimensions: %u × %u\nDecoded dimensions: %u × %u\nEncoding: %s, Huffman, %u-bit\n"
           "Color: %s\nScans: %u\nEXIF orientation: %u\n", argv[1], jpeg.source_width, jpeg.source_height,
        decoded.width, decoded.height, jpeg.progressive ? "progressive DCT (SOF2)" : "baseline sequential DCT (SOF0)",
        (unsigned)jpeg.precision, colors[jpeg.color], jpeg.scans, (unsigned)jpeg.orientation);
    for (size_t i = 0U; i < jpeg.component_count; ++i) {
        const sulfur_image_jpeg_component component = jpeg.components[i];
        printf("Component %u sampling: %u × %u\n", (unsigned)component.id,
            (unsigned)component.horizontal_sampling, (unsigned)component.vertical_sampling);
    }
    if (jpeg.horizontal_density > 0.0 && jpeg.vertical_density > 0.0) {
        printf("Source density: %g × %g (%s)\n", jpeg.horizontal_density, jpeg.vertical_density, units[jpeg.density_unit]);
    }
    const double milliseconds = (double)(end.tv_sec - start.tv_sec) * 1000.0 + (double)(end.tv_nsec - start.tv_nsec) / 1e6;
    printf("Decoded format: RGBA8, opaque, sRGB\nDecoded pixels: %zu bytes\nFile load and decode: %.3f ms\n",
        decoded.byte_count, milliseconds);
    return 0;
}
