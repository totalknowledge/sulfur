#include <stdio.h>
#include <string.h>

#include <sulfur/memory.h>
#include "memory/memory_internal.h"

enum { DATA_SIZE = 257 };

static bool geometry_buffer_reuse(sulfur_device *device)
{
    const sulfur_buffer_description desc = {
        .size = 64U * 1024U, .usage = SULFUR_BUFFER_VERTEX, .preference = SULFUR_MEMORY_HOST,
    };
    sulfur_buffer *buffers[4] = {0};
    uint32_t values[] = {11, 22, 33, 44};
    bool passed = false;
    for (size_t i = 0; i < 4; ++i) {
        if (sulfur_buffer_create_budgeted(device, &desc, NULL, &buffers[i]) != SULFUR_STATUS_SUCCESS ||
            sulfur_buffer_write(buffers[i], 12, &values[i], sizeof(values[i])) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
    }
    const bool shared = buffers[0]->block != NULL && buffers[0]->block == buffers[3]->block;
    const VkDeviceSize offset = buffers[1]->block_offset;
    sulfur_buffer_destroy(buffers[1]);
    values[1] = 55;
    if (sulfur_buffer_create_budgeted(device, &desc, NULL, &buffers[1]) != SULFUR_STATUS_SUCCESS ||
        (shared && (buffers[1]->block != buffers[0]->block || buffers[1]->block_offset != offset)) ||
        sulfur_buffer_write(buffers[1], 12, &values[1], sizeof(values[1])) != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    for (size_t i = 0; i < 4; ++i) {
        uint32_t value = 0;
        if (sulfur_buffer_read(buffers[i], 12, &value, sizeof(value)) != SULFUR_STATUS_SUCCESS || value != values[i]) {
            goto cleanup;
        }
    }
    passed = true;
cleanup:
    for (size_t i = 0; i < 4; ++i) {
        sulfur_buffer_destroy(buffers[i]);
    }
    return passed && device->geometry_blocks == NULL;
}

int main(void)
{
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
    sulfur_device *first_device = NULL;
    sulfur_buffer *first_buffer = NULL;
    size_t tested = 0U;
    bool passed = true;
    bool saw_staging = false;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_device *device = NULL;
        status = sulfur_device_open(context, i, NULL, &device);
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            printf("SKIP: device %zu has no transfer queue\n", i);
            continue;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            passed = false;
            break;
        }
        sulfur_compute_capabilities enabled;
        status = sulfur_device_enabled_features(device, &enabled);
        if (status != SULFUR_STATUS_SUCCESS || !enabled.integer_32 || !enabled.float_32) {
            (void)sulfur_device_close(device);
            passed = false;
            break;
        }
        sulfur_device_information device_info;
        status = sulfur_device_get(context, i, &device_info);
        if (status == SULFUR_STATUS_SUCCESS && device_info.capabilities.storage_buffer_16) {
            sulfur_compute_capabilities requested = {
                .storage_buffer_16 = true,
                .storage_buffer_float_16 = device_info.capabilities.storage_buffer_float_16,
            };
            sulfur_device *optional = NULL;
            status = sulfur_device_open(context, i, &requested, &optional);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_device_enabled_features(optional, &enabled);
            }
            if (status == SULFUR_STATUS_SUCCESS &&
                (!enabled.storage_buffer_16 ||
                 (requested.storage_buffer_float_16 && !enabled.storage_buffer_float_16))) {
                status = SULFUR_STATUS_UNSUPPORTED;
            }
            if (optional != NULL && sulfur_device_close(optional) != SULFUR_STATUS_SUCCESS) {
                status = SULFUR_STATUS_RESOURCE_BUSY;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_device_close(device);
            passed = false;
            break;
        }
        ++tested;
        if (!geometry_buffer_reuse(device)) {
            fprintf(stderr, "Geometry buffer reuse failed on device %zu\n", i);
            passed = false;
        }
        sulfur_buffer *source = NULL;
        sulfur_buffer *destination = NULL;
        sulfur_buffer *host = NULL;
        const sulfur_buffer_description device_desc = {
            .size = DATA_SIZE,
            .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_DEVICE,
        };
        const sulfur_buffer_description host_desc = {
            .size = DATA_SIZE,
            .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_HOST,
        };
        unsigned char input[DATA_SIZE];
        unsigned char output[DATA_SIZE] = {0};
        for (size_t j = 0U; j < DATA_SIZE; ++j) {
            input[j] = (unsigned char)(j ^ 0xA5U);
        }
        status = sulfur_buffer_create_on_device(device, &device_desc, &source);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create_on_device(device, &device_desc, &destination);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create_on_device(device, &host_desc, &host);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_buffer_information source_info;
            status = sulfur_buffer_get_information(source, &source_info);
            if (status == SULFUR_STATUS_SUCCESS) {
                saw_staging |= !source_info.memory.host_visible;
                printf("Device %zu: %s transfer path\n", i,
                       source_info.memory.host_visible ? "direct mapping" : "staging");
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && sulfur_device_close(device) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_write(source, 7U, input + 7U, DATA_SIZE - 7U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_copy(source, 7U, destination, 3U, DATA_SIZE - 7U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_read(destination, 3U, output + 7U, DATA_SIZE - 7U);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            memcmp(input + 7U, output + 7U, DATA_SIZE - 7U) != 0) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            sulfur_buffer_copy(source, 0U, source, 1U, 8U) != SULFUR_STATUS_INVALID_RANGE) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
        }
        void *mapped = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_map(host, 0U, DATA_SIZE, SULFUR_MAP_WRITE, &mapped);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(mapped, input, DATA_SIZE);
            if (sulfur_buffer_read(host, 0U, output, DATA_SIZE) != SULFUR_STATUS_RESOURCE_BUSY) {
                status = SULFUR_STATUS_TRANSFER_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_unmap(host);
        } else if (mapped != NULL) {
            (void)sulfur_buffer_unmap(host);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_read(host, 0U, output, DATA_SIZE);
        }
        if (status == SULFUR_STATUS_SUCCESS && memcmp(input, output, DATA_SIZE) != 0) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
        }
        for (size_t repetition = 0U; status == SULFUR_STATUS_SUCCESS && repetition < 8U;
             ++repetition) {
            sulfur_buffer *temporary = NULL;
            status = sulfur_buffer_create_on_device(device, &host_desc, &temporary);
            sulfur_buffer_destroy(temporary);
        }
        if (status == SULFUR_STATUS_SUCCESS && first_buffer != NULL) {
            status = sulfur_buffer_copy(first_buffer, 7U, destination, 3U, DATA_SIZE - 7U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_buffer_read(destination, 3U, output + 7U, DATA_SIZE - 7U);
            }
            if (status == SULFUR_STATUS_SUCCESS &&
                memcmp(input + 7U, output + 7U, DATA_SIZE - 7U) != 0) {
                status = SULFUR_STATUS_TRANSFER_FAILED;
            }
        }
        sulfur_buffer_destroy(host);
        sulfur_buffer_destroy(destination);
        if (status == SULFUR_STATUS_SUCCESS && first_buffer == NULL) {
            first_buffer = source;
            first_device = device;
        } else {
            sulfur_buffer_destroy(source);
            if (sulfur_device_close(device) != SULFUR_STATUS_SUCCESS) {
                status = SULFUR_STATUS_RESOURCE_BUSY;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Device %zu memory test failed: %s\n", i, sulfur_status_string(status));
            passed = false;
            break;
        }
    }
    if (tested < 2U) {
        puts("SKIP: cross-device transfer requires two suitable devices");
    }
    if (!saw_staging) {
        puts("SKIP: no selected device memory required staging");
    }
    sulfur_device_destroy(context);
    context = NULL;
    if (first_buffer != NULL) {
        unsigned char verify[DATA_SIZE] = {0};
        status = sulfur_buffer_read(first_buffer, 7U, verify + 7U, DATA_SIZE - 7U);
        for (size_t i = 7U; status == SULFUR_STATUS_SUCCESS && i < DATA_SIZE; ++i) {
            if (verify[i] != (unsigned char)(i ^ 0xA5U)) {
                status = SULFUR_STATUS_TRANSFER_FAILED;
            }
        }
        passed = passed && status == SULFUR_STATUS_SUCCESS;
    }
    sulfur_buffer_destroy(first_buffer);
    if (first_device != NULL) {
        sulfur_memory_stats stats;
        status = sulfur_device_memory_stats(first_device, &stats);
        passed = passed && status == SULFUR_STATUS_SUCCESS &&
                 stats.active_buffers == 0U && stats.active_allocations == 0U &&
                 stats.allocated_bytes == 0U;
        passed = sulfur_device_close(first_device) == SULFUR_STATUS_SUCCESS && passed;
    }
    if (tested == 0U) {
        puts("FAIL: no suitable transfer-capable device");
        return 1;
    }
    puts(passed ? "PASS: memory integration test" : "FAIL: memory integration test");
    return passed ? 0 : 1;
}
