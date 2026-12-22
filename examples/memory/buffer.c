#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <sulfur/memory.h>

enum { ELEMENT_COUNT = 1024 };

int main(void)
{
    puts("Sulfur Memory Example\n=====================");
    uint32_t original[ELEMENT_COUNT];
    uint32_t received[ELEMENT_COUNT] = {0};
    for (size_t i = 0U; i < ELEMENT_COUNT; ++i) {
        original[i] = (uint32_t)(i * 17U + 3U);
    }
    const sulfur_buffer_description preferred = {
        .size = sizeof(original),
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    sulfur_buffer *source = NULL;
    sulfur_buffer *destination = NULL;
    sulfur_buffer *host = NULL;
    sulfur_status status = sulfur_buffer_create(&preferred, &source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_create(&preferred, &destination);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Buffer creation failed: %s\n", sulfur_status_string(status));
        goto failure;
    }
    sulfur_buffer_information info;
    status = sulfur_buffer_get_information(source, &info);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto failure;
    }
    printf("Buffer size: %" PRIu64 " bytes; allocated: %" PRIu64 " bytes\n",
           info.size, info.allocated_size);
    printf("Device local: %s; host visible: %s; host coherent: %s; host cached: %s\n",
           info.memory.device_local ? "Yes" : "No",
           info.memory.host_visible ? "Yes" : "No",
           info.memory.host_coherent ? "Yes" : "No",
           info.memory.host_cached ? "Yes" : "No");
    printf("Upload/readback method: %s\n", info.memory.host_visible ? "Direct mapping" : "Staging");
    status = sulfur_buffer_write(source, 0U, original, sizeof(original));
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Host to device: Passed");
        status = sulfur_buffer_copy(source, 0U, destination, 0U, sizeof(original));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Device buffer copy: Passed");
        status = sulfur_buffer_read(destination, 0U, received, sizeof(received));
    }
    if (status != SULFUR_STATUS_SUCCESS || memcmp(original, received, sizeof(original)) != 0) {
        fprintf(stderr, "Transfer verification failed: %s\n",
                sulfur_status_string(status));
        goto failure;
    }
    puts("Device to host: Passed");

    const sulfur_buffer_description host_desc = {
        .size = sizeof(original),
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST,
    };
    status = sulfur_buffer_create(&host_desc, &host);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Host buffer creation failed: %s\n",
                sulfur_status_string(status));
        goto failure;
    }
    void *mapped = NULL;
    status = sulfur_buffer_map(host, 0U, sizeof(original), SULFUR_MAP_WRITE, &mapped);
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(mapped, original, sizeof(original));
        status = sulfur_buffer_unmap(host);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        memset(received, 0, sizeof(received));
        status = sulfur_buffer_read(host, 0U, received, sizeof(received));
    }
    if (status != SULFUR_STATUS_SUCCESS || memcmp(original, received, sizeof(original)) != 0) {
        fprintf(stderr, "Direct mapping verification failed\n");
        goto failure;
    }
    puts("Direct mapping: Passed");
    sulfur_buffer_destroy(host);
    sulfur_buffer_destroy(destination);
    sulfur_buffer_destroy(source);
    return 0;

failure:
    sulfur_buffer_destroy(host);
    sulfur_buffer_destroy(destination);
    sulfur_buffer_destroy(source);
    return 1;
}
