#include <stdio.h>

#include <sulfur/device.h>

int main(void)
{
    sulfur_device_context *context = NULL;
    sulfur_status status = sulfur_device_init(&context);

    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
        puts("SKIP: No suitable Vulkan implementation or physical device is available");
        return 0;
    }

    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "FAIL: %s\n", sulfur_status_string(status));
        return 1;
    }

    size_t count = 0U;
    status = sulfur_device_count(context, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "FAIL: device count failed: %s\n", sulfur_status_string(status));
        sulfur_device_destroy(context);
        return 1;
    }

    for (size_t i = 0U; i < count; ++i) {
        sulfur_device_info info;
        status = sulfur_device_get(context, i, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "FAIL: device retrieval failed: %s\n", sulfur_status_string(status));
            sulfur_device_destroy(context);
            return 1;
        }
    }

    if (sulfur_device_get(context, count, &(sulfur_device_info){0}) != SULFUR_STATUS_INVALID_DEVICE_INDEX) {
        fprintf(stderr, "FAIL: invalid device index was not rejected\n");
        sulfur_device_destroy(context);
        return 1;
    }

    sulfur_device_destroy(context);

    context = NULL;
    status = sulfur_device_init(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_device_destroy(context);
    }

    puts("PASS: Vulkan device discovery integration test");
    return 0;
}
