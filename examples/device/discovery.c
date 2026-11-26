#include <inttypes.h>
#include <sulfur/device.h>
#include <stdio.h>

static const char *device_type_name(sulfur_device_type type)
{
    switch (type) {
    case SULFUR_DEVICE_TYPE_CPU:
        return "CPU";
    case SULFUR_DEVICE_TYPE_INTEGRATED_GPU:
        return "Integrated GPU";
    case SULFUR_DEVICE_TYPE_DISCRETE_GPU:
        return "Discrete GPU";
    case SULFUR_DEVICE_TYPE_VIRTUAL_GPU:
        return "Virtual GPU";
    case SULFUR_DEVICE_TYPE_OTHER:
    default:
        return "Other";
    }
}

static const char *yes_or_no(bool value)
{
    return value ? "Yes" : "No";
}

int main(void)
{
    sulfur_device_context *context = NULL;
    const sulfur_status status = sulfur_device_init(&context);

    puts("Sulfur Device Discovery");
    puts("=======================");
    puts("");

    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Device discovery failed: %s\n", sulfur_status_string(status));
        return 1;
    }

    size_t count = 0U;
    const sulfur_status count_status = sulfur_device_count(context, &count);
    if (count_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Could not obtain device count: %s\n", sulfur_status_string(count_status));
        sulfur_device_destroy(context);
        return 1;
    }

    printf("Discovered devices: %zu\n", count);

    for (size_t index = 0U; index < count; ++index) {
        sulfur_device_info device;
        const sulfur_status get_status = sulfur_device_get(context, index, &device);
        if (get_status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Could not retrieve device %zu: %s\n", index,
                    sulfur_status_string(get_status));
            continue;
        }

        printf("\nDevice %zu\n", index);
        puts("--------");
        printf("Name: %s\n", device.name[0] != '\0' ? device.name : "Unavailable");
        printf("Type: %s\n", device_type_name(device.type));
        printf("Vendor: 0x%04X\n", device.vendor_id);
        printf("Device ID: 0x%04X\n", device.device_id);
        printf("Device UUID: ");
        for (size_t byte = 0U; byte < SULFUR_DEVICE_UUID_SIZE; ++byte) {
            printf("%02X", device.uuid[byte]);
            if (byte + 1U < SULFUR_DEVICE_UUID_SIZE) {
                putchar('-');
            }
        }
        printf("\nVulkan Version: %u.%u.%u\n",
               device.vulkan_api_major,
               device.vulkan_api_minor,
               device.vulkan_api_patch);
        printf("Driver: %s\n", device.driver_name[0] != '\0' ? device.driver_name : "Unavailable");
        if (device.driver_info[0] != '\0') {
            printf("Driver Information: %s\n", device.driver_info);
        }

        puts("\nMemory:");
        if (device.total_device_local_memory > 0U) {
            printf("  Device-local memory: %.2f GiB\n",
                   (double)device.total_device_local_memory / (1024.0 * 1024.0 * 1024.0));
        } else {
            puts("  Device-local memory: Unavailable");
        }

        for (uint32_t heap = 0U; heap < device.memory_heap_count; ++heap) {
            const sulfur_memory_heap *memory_heap = &device.memory_heaps[heap];
            printf("  Heap %u: %" PRIu64 " bytes; Device-local: %s",
                   memory_heap->index, memory_heap->size,
                   yes_or_no(memory_heap->device_local));
            if (memory_heap->budget_available) {
                printf("; Budget: %" PRIu64 "; Usage: %" PRIu64,
                       memory_heap->budget, memory_heap->usage);
            }
            putchar('\n');
        }

        puts("\nQueue Families:");
        for (uint32_t family = 0U; family < device.queue_family_count; ++family) {
            const sulfur_queue_family *queue = &device.queue_families[family];
            printf("  Family %u:\n", queue->index);
            printf("    Queues: %u\n", queue->queue_count);
            printf("    Compute: %s\n", yes_or_no(queue->compute));
            printf("    Graphics: %s\n", yes_or_no(queue->graphics));
            printf("    Transfer: %s\n", yes_or_no(queue->transfer));
            printf("    Sparse binding: %s\n", yes_or_no(queue->sparse_binding));
        }

        puts("\nComputational Capabilities:");
        printf("  Integer 8: %s\n", yes_or_no(device.capabilities.integer_8));
        printf("  Integer 16: %s\n", yes_or_no(device.capabilities.integer_16));
        printf("  Integer 32: %s\n", yes_or_no(device.capabilities.integer_32));
        printf("  Integer 64: %s\n", yes_or_no(device.capabilities.integer_64));
        printf("  Float 16: %s\n", yes_or_no(device.capabilities.float_16));
        printf("  Float 32: %s\n", yes_or_no(device.capabilities.float_32));
        printf("  Float 64: %s\n", yes_or_no(device.capabilities.float_64));
        printf("  Storage buffer 8-bit: %s\n", yes_or_no(device.capabilities.storage_buffer_8));
        printf("  Storage buffer 16-bit: %s\n", yes_or_no(device.capabilities.storage_buffer_16));
        printf("  Storage buffer 64-bit integers: %s\n", yes_or_no(device.capabilities.storage_buffer_integer_64));
        printf("  Storage buffer 16-bit floats: %s\n", yes_or_no(device.capabilities.storage_buffer_float_16));
        printf("  Storage buffer 32-bit floats: %s\n", yes_or_no(device.capabilities.storage_buffer_float_32));
        printf("  Storage buffer 64-bit floats: %s\n", yes_or_no(device.capabilities.storage_buffer_float_64));
        printf("  Subgroup arithmetic: %s\n", yes_or_no(device.capabilities.subgroup_arithmetic));
        printf("  Subgroup ballot: %s\n", yes_or_no(device.capabilities.subgroup_ballot));
        printf("  Subgroup vote: %s\n", yes_or_no(device.capabilities.subgroup_vote));

        puts("\nComputational Limits:");
        printf("  Maximum workgroup count: %u x %u x %u\n",
               device.limits.max_workgroup_count[0],
               device.limits.max_workgroup_count[1],
               device.limits.max_workgroup_count[2]);
        printf("  Maximum workgroup size: %u x %u x %u\n",
               device.limits.max_workgroup_size[0],
               device.limits.max_workgroup_size[1],
               device.limits.max_workgroup_size[2]);
        printf("  Maximum workgroup invocations: %u\n", device.limits.max_workgroup_invocations);
        printf("  Maximum shared memory: %u bytes\n", device.limits.max_shared_memory_size);
        printf("  Maximum storage buffer range: %" PRIu64 " bytes\n", device.limits.max_storage_buffer_range);
        printf("  Maximum uniform buffer range: %" PRIu64 " bytes\n", device.limits.max_uniform_buffer_range);
        printf("  Maximum memory allocation count: %u\n", device.limits.max_memory_allocation_count);
        printf("  Minimum storage buffer alignment: %" PRIu64 " bytes\n", device.limits.min_storage_buffer_offset_alignment);
        printf("  Minimum uniform buffer alignment: %" PRIu64 " bytes\n", device.limits.min_uniform_buffer_offset_alignment);
    }

    sulfur_device_destroy(context);
    return 0;
}
