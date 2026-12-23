#include <sulfur/format/image.h>

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2U || data[0] != 0xffU || data[1] != 0xd8U) {
        return 0;
    }
    const sulfur_image_limits limits = {.max_source_bytes = 512U * 1024U, .max_dimension = 1024U,
        .max_pixels = 256U * 1024U, .max_decoded_bytes = 1024U * 1024U, .max_temporary_bytes = 8U * 1024U * 1024U,
        .max_jpeg_coefficient_bytes = 4U * 1024U * 1024U, .max_jpeg_scans = 80U};
    sulfur_image *image = NULL;
    const sulfur_status status = sulfur_image_decode_memory_with_limits(data, size, &limits, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_image_information info;
        sulfur_image_jpeg_information jpeg;
        const uint8_t *pixels = NULL;
        if (sulfur_image_get_information(image, &info) != SULFUR_STATUS_SUCCESS ||
            sulfur_image_get_jpeg_information(image, &jpeg) != SULFUR_STATUS_SUCCESS ||
            sulfur_image_get_pixels(image, &pixels) != SULFUR_STATUS_SUCCESS ||
            info.width == 0U || info.height == 0U || info.width > limits.max_dimension ||
            info.height > limits.max_dimension || jpeg.precision != 8U || jpeg.orientation < 1U ||
            jpeg.orientation > 8U || jpeg.scans == 0U || jpeg.scans > limits.max_jpeg_scans ||
            info.byte_count != (size_t)info.width * info.height * 4U || info.byte_count > limits.max_decoded_bytes ||
            pixels == NULL || pixels[3] != 255U || pixels[info.byte_count - 1U] != 255U) {
            abort();
        }
        sulfur_image_destroy(image);
    } else if (image != NULL) {
        abort();
    }
    return 0;
}
