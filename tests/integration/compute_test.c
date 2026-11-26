#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sulfur/compute.h>

#include "tests/integration/compute.inc"

enum { VALUE_COUNT = 32 };

typedef struct test_device {
    sulfur_device *device;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer *input;
    sulfur_buffer *output;
    sulfur_buffer *dependent;
    sulfur_buffer *uniform;
    sulfur_compute_execution *execution;
} test_device;

static bool check_values(sulfur_buffer *buffer, uint32_t increment)
{
    uint32_t values[VALUE_COUNT] = {0};
    if (sulfur_buffer_read(buffer, 0U, values, sizeof(values)) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    for (uint32_t i = 0U; i < VALUE_COUNT; ++i) {
        if (values[i] != i * 7U + increment) {
            return false;
        }
    }
    return true;
}

int main(void)
{
    sulfur_device_context *context = NULL;
    sulfur_status status = sulfur_device_init(&context);
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
        puts("SKIP: no Vulkan device available");
        return 0;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    size_t count = 0U;
    status = sulfur_device_count(context, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_device_destroy(context);
        return 1;
    }
    const sulfur_compute_binding_desc binding_descs[3] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_UNIFORM_BUFFER, .access = SULFUR_COMPUTE_READ},
    };
    const sulfur_compute_program_desc description = {
        .spirv = sulfur_test_spirv,
        .spirv_size = sizeof(sulfur_test_spirv),
        .entry_point = "main",
        .bindings = binding_descs,
        .binding_count = 3U,
        .push_constant_size = 2U * sizeof(uint32_t),
        .local_size = {4U, 1U, 1U},
    };
    sulfur_compute_program *program = NULL;
    status = sulfur_compute_program_create(&description, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_device_destroy(context);
        return 1;
    }
    test_device *devices = calloc(count, sizeof(*devices));
    if (devices == NULL) {
        (void)sulfur_compute_program_destroy(program);
        sulfur_device_destroy(context);
        return 1;
    }
    size_t compatible = 0U;
    bool passed = true;
    for (size_t index = 0U; index < count; ++index) {
        sulfur_device_info info;
        status = sulfur_device_get(context, index, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            passed = false;
            break;
        }
        bool compute = false;
        for (uint32_t family = 0U; family < info.queue_family_count; ++family) {
            compute |= info.queue_families[family].compute;
        }
        if (!compute) {
            printf("SKIP: device %zu has no compute queue\n", index);
            continue;
        }
        test_device *current = &devices[compatible++];
        status = sulfur_device_open(context, index, NULL, &current->device);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_compute_prepare(program, current->device, &current->pipeline);
        }
        const sulfur_buffer_desc storage_desc = {
            .size = VALUE_COUNT * sizeof(uint32_t),
            .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_DEVICE,
        };
        const sulfur_buffer_desc uniform_desc = {
            .size = sizeof(uint32_t),
            .usage = SULFUR_BUFFER_UNIFORM,
            .preference = SULFUR_MEMORY_UPLOAD,
        };
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(current->device, &storage_desc, &current->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(current->device, &storage_desc, &current->output);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(current->device, &storage_desc, &current->dependent);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(current->device, &uniform_desc, &current->uniform);
        }
        uint32_t input[VALUE_COUNT];
        for (uint32_t i = 0U; i < VALUE_COUNT; ++i) {
            input[i] = i * 7U;
        }
        const uint32_t factor = 5U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_write(current->input, 0U, input, sizeof(input));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_write(current->uniform, 0U, &factor, sizeof(factor));
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Device %zu setup: %s\n", index, sulfur_status_string(status));
            passed = false;
            break;
        }
        const uint32_t push[2] = {VALUE_COUNT, 3U};
        sulfur_compute_buffer_binding bindings[3] = {
            {.binding = 0U, .buffer = current->input, .offset = 0U, .size = sizeof(input)},
            {.binding = 1U, .buffer = current->output, .offset = 0U, .size = sizeof(input)},
            {.binding = 2U, .buffer = current->uniform, .offset = 0U, .size = sizeof(factor)},
        };
        sulfur_compute_dispatch dispatch = {
            .bindings = bindings,
            .binding_count = 3U,
            .push_constants = push,
            .push_constant_size = sizeof(push),
            .workgroups = {8U, 1U, 1U},
        };
        sulfur_compute_timing timing = {0};
        status = sulfur_compute_execute(current->pipeline, &dispatch, &timing);
        if (status == SULFUR_STATUS_SUCCESS &&
            (!(timing.complete_host_seconds > 0.0) ||
             timing.complete_host_seconds < timing.host_seconds ||
             !(timing.preparation_seconds >= 0.0) ||
             !(timing.resource_acquisition_seconds >= 0.0) ||
             !(timing.descriptor_seconds > 0.0) ||
             !(timing.command_recording_seconds > 0.0) ||
             !(timing.queue_submission_seconds > 0.0) ||
             !(timing.fence_wait_seconds > 0.0) ||
             !(timing.cleanup_seconds >= 0.0))) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS && !check_values(current->output, 8U)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        dispatch.workgroups[0] = 2U;
        dispatch.workgroups[1] = 4U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_compute_submit(current->pipeline, &dispatch, &current->execution);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            sulfur_compute_pipeline_destroy(current->pipeline) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            sulfur_buffer_read(current->output, 0U, input, sizeof(input)) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (current->execution != NULL) {
            const sulfur_status waited = sulfur_compute_wait(current->execution, &timing);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = waited;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && !check_values(current->output, 8U)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        bindings[0].buffer = current->output;
        bindings[1].buffer = current->dependent;
        dispatch.workgroups[1] = 2U;
        dispatch.workgroups[2] = 2U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_compute_execute(current->pipeline, &dispatch, &timing);
        }
        if (current->execution != NULL) {
            const sulfur_status released = sulfur_compute_execution_destroy(current->execution);
            current->execution = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = released;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && !check_values(current->dependent, 16U)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        sulfur_compute_resource_stats resources = {0};
        if (status == SULFUR_STATUS_SUCCESS &&
            (sulfur_compute_device_stats(current->device, &resources) != SULFUR_STATUS_SUCCESS ||
             resources.descriptor_pool_creations != 1U ||
             resources.descriptor_set_allocations != 1U ||
             resources.descriptor_set_reuses < 2U ||
             resources.command_buffer_allocations != 1U ||
             resources.command_buffer_reuses < 2U ||
             resources.fence_creations != 1U || resources.fence_reuses < 2U ||
             resources.query_pool_creations > 1U ||
             (resources.query_pool_creations != 0U && resources.query_pool_reuses < 2U) ||
             resources.submissions != 3U)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            /* Test multi-stage dependent batch with multiple pipelines, ping-pong bindings,
             * RAW/WAR/WAW barriers, per-stage timestamps, async submit/wait, and reuse. */
            sulfur_compute_pipeline *pipe2 = NULL;
            status = sulfur_compute_prepare(program, current->device, &pipe2);
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint32_t p0[2] = {VALUE_COUNT, 3U};
                const uint32_t p1[2] = {VALUE_COUNT, 4U};
                const uint32_t p2[2] = {VALUE_COUNT, 2U};
                const uint32_t p3[2] = {VALUE_COUNT, 6U};
                sulfur_compute_buffer_binding b0[3] = {
                    {.binding = 0U, .buffer = current->input, .offset = 0U, .size = sizeof(input)},
                    {.binding = 1U, .buffer = current->output, .offset = 0U, .size = sizeof(input)},
                    {.binding = 2U, .buffer = current->uniform, .offset = 0U, .size = sizeof(factor)},
                };
                sulfur_compute_buffer_binding b1[3] = {
                    {.binding = 0U, .buffer = current->output, .offset = 0U, .size = sizeof(input)},
                    {.binding = 1U, .buffer = current->dependent, .offset = 0U, .size = sizeof(input)},
                    {.binding = 2U, .buffer = current->uniform, .offset = 0U, .size = sizeof(factor)},
                };
                sulfur_compute_buffer_binding b2[3] = {
                    {.binding = 0U, .buffer = current->dependent, .offset = 0U, .size = sizeof(input)},
                    {.binding = 1U, .buffer = current->output, .offset = 0U, .size = sizeof(input)},
                    {.binding = 2U, .buffer = current->uniform, .offset = 0U, .size = sizeof(factor)},
                };
                const sulfur_compute_stage stages[4] = {
                    {.pipeline = current->pipeline,
                     .dispatch = {.bindings = b0, .binding_count = 3U, .push_constants = p0,
                                  .push_constant_size = sizeof(p0), .workgroups = {8U, 1U, 1U}},
                     .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE},
                    {.pipeline = current->pipeline,
                     .dispatch = {.bindings = b1, .binding_count = 3U, .push_constants = p1,
                                  .push_constant_size = sizeof(p1), .workgroups = {8U, 1U, 1U}},
                     .dependencies = SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE},
                    {.pipeline = pipe2,
                     .dispatch = {.bindings = b2, .binding_count = 3U, .push_constants = p2,
                                  .push_constant_size = sizeof(p2), .workgroups = {8U, 1U, 1U}},
                     .dependencies = SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                                     SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ},
                    {.pipeline = current->pipeline,
                     .dispatch = {.bindings = b1, .binding_count = 3U, .push_constants = p3,
                                  .push_constant_size = sizeof(p3), .workgroups = {8U, 1U, 1U}},
                     .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL},
                };
                double stage_times[4] = {0.0, 0.0, 0.0, 0.0};
                const sulfur_compute_batch batch = {
                    .stages = stages,
                    .stage_count = 4U,
                    .measure_stages = true,
                    .stage_device_seconds = stage_times,
                    .stage_device_capacity = 4U,
                };
                sulfur_compute_timing btiming;
                memset(&btiming, 0xA5, sizeof(btiming));
                sulfur_compute_resource_stats before_batch = {0};
                sulfur_compute_resource_stats after_batch1 = {0};
                sulfur_compute_resource_stats after_batch2 = {0};
                (void)sulfur_compute_device_stats(current->device, &before_batch);
                status = sulfur_compute_execute_batch(&batch, &btiming);
                (void)sulfur_compute_device_stats(current->device, &after_batch1);
                if (status == SULFUR_STATUS_SUCCESS &&
                    (btiming.stage_count != 4U || btiming.barrier_count != 3U ||
                     after_batch1.submissions != before_batch.submissions + 1U ||
                     !check_values(current->dependent, 35U))) {
                    status = SULFUR_STATUS_COMPUTE_FAILED;
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    sulfur_compute_execution *bexec = NULL;
                    status = sulfur_compute_submit_batch(&batch, &bexec);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        if (sulfur_compute_pipeline_destroy(pipe2) != SULFUR_STATUS_RESOURCE_BUSY) {
                            status = SULFUR_STATUS_COMPUTE_FAILED;
                        }
                        sulfur_compute_timing async_timing;
                        memset(&async_timing, 0x5A, sizeof(async_timing));
                        const sulfur_status wst = sulfur_compute_wait(bexec, &async_timing);
                        double async_stages[4] = {0.0, 0.0, 0.0, 0.0};
                        uint32_t async_stage_count = 0U;
                        const sulfur_status st_stat = sulfur_compute_execution_stage_times(
                            bexec, async_stages, 4U, &async_stage_count);
                        if (wst == SULFUR_STATUS_SUCCESS && async_timing.device_time_available &&
                            (st_stat != SULFUR_STATUS_SUCCESS || async_stage_count != 4U)) {
                            status = SULFUR_STATUS_COMPUTE_FAILED;
                        }
                        const sulfur_status dst = sulfur_compute_execution_destroy(bexec);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            status = wst != SULFUR_STATUS_SUCCESS ? wst : dst;
                        }
                    }
                    (void)sulfur_compute_device_stats(current->device, &after_batch2);
                    if (status == SULFUR_STATUS_SUCCESS &&
                        (after_batch2.submissions != after_batch1.submissions + 1U ||
                         after_batch2.descriptor_pool_creations != after_batch1.descriptor_pool_creations ||
                         after_batch2.descriptor_set_allocations != after_batch1.descriptor_set_allocations ||
                         after_batch2.descriptor_set_reuses <= after_batch1.descriptor_set_reuses ||
                         !check_values(current->dependent, 35U))) {
                        status = SULFUR_STATUS_COMPUTE_FAILED;
                    }
                }
                const sulfur_status p2_destroy = sulfur_compute_pipeline_destroy(pipe2);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = p2_destroy;
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Device %zu compute: %s\n", index, sulfur_status_string(status));
            passed = false;
            break;
        }
        printf("Device %zu: 1D, 2D, 3D, uniform, push constants and dependencies passed; "
               "timestamps %s\n", index,
               timing.device_time_available ? "available" : "unavailable");
    }
    if (passed && compatible != 0U) {
        const uint32_t push[2] = {VALUE_COUNT, 3U};
        for (size_t i = 0U; i < compatible; ++i) {
            sulfur_compute_buffer_binding bindings[3] = {
                {.binding = 0U, .buffer = devices[i].input,
                 .offset = 0U, .size = VALUE_COUNT * sizeof(uint32_t)},
                {.binding = 1U, .buffer = devices[i].output,
                 .offset = 0U, .size = VALUE_COUNT * sizeof(uint32_t)},
                {.binding = 2U, .buffer = devices[i].uniform,
                 .offset = 0U, .size = sizeof(uint32_t)},
            };
            const sulfur_compute_dispatch dispatch = {
                .bindings = bindings,
                .binding_count = 3U,
                .push_constants = push,
                .push_constant_size = sizeof(push),
                .workgroups = {8U, 1U, 1U},
            };
            status = sulfur_compute_submit(devices[i].pipeline, &dispatch,
                                           &devices[i].execution);
            if (status != SULFUR_STATUS_SUCCESS) {
                passed = false;
                break;
            }
        }
        sulfur_buffer_destroy(devices[0].input);
        devices[0].input = NULL;
        for (size_t i = 0U; i < compatible; ++i) {
            if (devices[i].execution != NULL) {
                const sulfur_status waited = sulfur_compute_execution_destroy(devices[i].execution);
                devices[i].execution = NULL;
                if (waited != SULFUR_STATUS_SUCCESS || !check_values(devices[i].output, 8U)) {
                    passed = false;
                }
            }
        }
        if (compatible < 2U) {
            puts("SKIP: concurrent multi-device execution requires two compute devices");
        } else if (passed) {
            puts("PASS: concurrent multi-device execution");
        }
    } else if (compatible == 0U) {
        puts("SKIP: no suitable compute device");
    }
    for (size_t i = 0U; i < compatible; ++i) {
        if (devices[i].execution != NULL) {
            (void)sulfur_compute_execution_destroy(devices[i].execution);
        }
        sulfur_buffer_destroy(devices[i].uniform);
        sulfur_buffer_destroy(devices[i].dependent);
        sulfur_buffer_destroy(devices[i].output);
        sulfur_buffer_destroy(devices[i].input);
        if (devices[i].device != NULL) {
            sulfur_memory_stats stats;
            if (sulfur_device_memory_stats(devices[i].device, &stats) != SULFUR_STATUS_SUCCESS ||
                stats.active_buffers != 0U || stats.active_allocations != 0U) {
                passed = false;
            }
        }
        if (devices[i].pipeline != NULL &&
            sulfur_compute_pipeline_destroy(devices[i].pipeline) != SULFUR_STATUS_SUCCESS) {
            passed = false;
        }
        if (devices[i].device != NULL &&
            sulfur_device_close(devices[i].device) != SULFUR_STATUS_SUCCESS) {
            passed = false;
        }
    }
    if (sulfur_compute_program_destroy(program) != SULFUR_STATUS_SUCCESS) {
        passed = false;
    }
    sulfur_device_destroy(context);
    free(devices);
    puts(passed ? "PASS: compute integration" : "FAIL: compute integration");
    return passed ? 0 : 1;
}
