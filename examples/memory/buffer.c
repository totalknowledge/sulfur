#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <sulfur/memory.h>

enum { ELEMENT_COUNT = 1024 };

static bool demonstrate_device(sulfur_device *device, const char *name,
                               sulfur_buffer **cross_source)
{
    uint32_t original[ELEMENT_COUNT];
    uint32_t received[ELEMENT_COUNT] = {0};
    for (size_t i = 0U; i < ELEMENT_COUNT; ++i) {
        original[i] = (uint32_t)(i * 17U + 3U);
    }
    const sulfur_buffer_desc preferred = {
        .size = sizeof(original),
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    sulfur_buffer *source = NULL;
    sulfur_buffer *destination = NULL;
    sulfur_buffer *host = NULL;
    sulfur_status status = sulfur_buffer_create(device, &preferred, &source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_create(device, &preferred, &destination);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: buffer creation failed: %s\n", name, sulfur_status_string(status));
        goto failure;
    }
    sulfur_buffer_info info;
    status = sulfur_buffer_get_info(source, &info);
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
        fprintf(stderr, "%s: transfer verification failed: %s\n", name,
                sulfur_status_string(status));
        goto failure;
    }
    puts("Device to host: Passed");

    const sulfur_buffer_desc host_desc = {
        .size = sizeof(original),
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST,
    };
    status = sulfur_buffer_create(device, &host_desc, &host);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: host buffer creation failed: %s\n", name,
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
        fprintf(stderr, "%s: direct mapping verification failed\n", name);
        goto failure;
    }
    puts("Direct mapping: Passed");
    sulfur_buffer_destroy(host);
    sulfur_buffer_destroy(destination);
    if (cross_source != NULL) {
        *cross_source = source;
    } else {
        sulfur_buffer_destroy(source);
    }
    sulfur_memory_stats stats;
    status = sulfur_device_memory_stats(device, &stats);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (cross_source != NULL) {
            *cross_source = NULL;
            sulfur_buffer_destroy(source);
        }
        return false;
    }
    printf("Active buffers: %u; allocations: %u; current bytes: %" PRIu64
           "; peak bytes: %" PRIu64 "\n", stats.active_buffers,
           stats.active_allocations, stats.allocated_bytes, stats.peak_allocated_bytes);
    printf("Uploaded: %" PRIu64 "; downloaded: %" PRIu64
           "; same-device copied: %" PRIu64 "\n",
           stats.uploaded_bytes, stats.downloaded_bytes, stats.same_device_copied_bytes);
    return true;

failure:
    sulfur_buffer_destroy(host);
    sulfur_buffer_destroy(destination);
    sulfur_buffer_destroy(source);
    return false;
}

int main(void)
{
    puts("Sulfur Memory Example\n=====================");
    sulfur_device_context *context = NULL;
    sulfur_status status = sulfur_device_init(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Discovery failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    size_t count = 0U;
    status = sulfur_device_count(context, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_device_destroy(context);
        return 1;
    }
    printf("Discovered devices: %zu\n", count);
    sulfur_device *first_device = NULL;
    sulfur_buffer *first_buffer = NULL;
    char first_name[256] = {0};
    size_t suitable = 0U;
    bool passed = true;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_device_info info;
        status = sulfur_device_get(context, i, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            passed = false;
            break;
        }
        sulfur_device *device = NULL;
        status = sulfur_device_open(context, i, NULL, &device);
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            printf("Device %zu (%s): skipped, no transfer queue\n", i, info.name);
            continue;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Device %zu: open failed: %s\n", i, sulfur_status_string(status));
            passed = false;
            break;
        }
        ++suitable;
        printf("\nDevice %zu\n--------\nName: %s\n", i, info.name);
        sulfur_buffer *source = NULL;
        if (!demonstrate_device(device, info.name, first_device == NULL ? &source : NULL)) {
            passed = false;
        }
        if (passed && first_device != NULL) {
            const sulfur_buffer_desc desc = {
                .size = ELEMENT_COUNT * sizeof(uint32_t),
                .usage = SULFUR_BUFFER_STORAGE,
                .preference = SULFUR_MEMORY_DEVICE,
            };
            sulfur_buffer *cross = NULL;
            status = sulfur_buffer_create(device, &desc, &cross);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_buffer_copy(first_buffer, 0U, cross, 0U, desc.size);
            }
            uint32_t values[ELEMENT_COUNT];
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_buffer_read(cross, 0U, values, sizeof(values));
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                for (size_t j = 0U; j < ELEMENT_COUNT; ++j) {
                    if (values[j] != (uint32_t)(j * 17U + 3U)) {
                        status = SULFUR_STATUS_TRANSFER_FAILED;
                        break;
                    }
                }
            }
            printf("Cross-device transfer: %s -> %s; %" PRIu64 " bytes; %s\n",
                   first_name, info.name, desc.size,
                   status == SULFUR_STATUS_SUCCESS ? "Passed" : "Failed");
            if (status != SULFUR_STATUS_SUCCESS) {
                passed = false;
            }
            sulfur_buffer_destroy(cross);
        }
        if (first_device == NULL && passed) {
            first_device = device;
            first_buffer = source;
            (void)snprintf(first_name, sizeof(first_name), "%s", info.name);
        } else {
            sulfur_memory_stats final_stats;
            if (sulfur_device_memory_stats(device, &final_stats) == SULFUR_STATUS_SUCCESS) {
                printf("Final device accounting: active buffers %u, allocations %u\n",
                       final_stats.active_buffers, final_stats.active_allocations);
                passed = passed && final_stats.active_buffers == 0U &&
                         final_stats.active_allocations == 0U;
            } else {
                passed = false;
            }
            if (sulfur_device_close(device) != SULFUR_STATUS_SUCCESS) {
                passed = false;
            }
        }
        if (!passed) {
            break;
        }
    }
    if (suitable < 2U) {
        puts("Cross-device transfer: skipped (fewer than two suitable devices)");
    }
    if (first_device != NULL) {
        sulfur_buffer_destroy(first_buffer);
        sulfur_memory_stats stats;
        status = sulfur_device_memory_stats(first_device, &stats);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("\nFinal memory accounting: active buffers %u, allocations %u\n",
                   stats.active_buffers, stats.active_allocations);
            passed = passed && stats.active_buffers == 0U && stats.active_allocations == 0U;
        } else {
            passed = false;
        }
        if (sulfur_device_close(first_device) != SULFUR_STATUS_SUCCESS) {
            passed = false;
        }
    }
    sulfur_device_destroy(context);
    return passed && suitable > 0U ? 0 : 1;
}
