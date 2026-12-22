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
        fputs("Usage: png FILE\n", stderr);
        return 2;
    }
    const char *working_directory = getenv("BUILD_WORKING_DIRECTORY");
    if (argv[1][0] != '/' && working_directory != NULL && chdir(working_directory) != 0) {
        perror("PNG working directory");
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
    sulfur_image_information decoded;
    sulfur_image_png_information png;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_png_information(image, &png);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_information(image, &decoded);
    }
    sulfur_image_destroy(image);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Could not decode PNG %s (Sulfur status %d)\n", argv[1], status);
        return 1;
    }
    const char *const types[] = {[0] = "grayscale", [2] = "RGB", [3] = "indexed", [4] = "grayscale with alpha", [6] = "RGBA"};
    const char *transparency = png.alpha_channel ? "alpha channel" : !png.transparency_chunk ? "opaque" :
        png.color_type == 3U ? "palette alpha" : "transparent sample key";
    const double milliseconds = (double)(end.tv_sec - start.tv_sec) * 1000.0 + (double)(end.tv_nsec - start.tv_nsec) / 1e6;
    printf("%s\nDimensions: %u × %u\nPNG color type: %u (%s)\nPNG bit depth: %u\nInterlace: %s\nTransparency: %s\n"
           "Decoded format: RGBA8, straight alpha, sRGB\nDecoded pixels: %zu bytes\nFile load and decode: %.3f ms\n",
        argv[1], decoded.width, decoded.height, (unsigned)png.color_type, types[png.color_type], (unsigned)png.bit_depth,
        png.interlaced ? "Adam7" : "none", transparency, decoded.byte_count, milliseconds);
    return 0;
}
