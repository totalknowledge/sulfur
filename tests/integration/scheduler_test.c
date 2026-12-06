#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>
#include <string.h>

#include <sulfur/graphics.h>
#include <sulfur/scheduler.h>
#include "scheduler/scheduler_internal.h"

#include "tests/integration/compute.inc"

enum { ELEMENT_COUNT = 16384 };

static void verify_slice(void *user, uint64_t first, uint64_t last, uint32_t worker)
{
    uint32_t *values = user;
    for (uint64_t i = first; i < last; ++i) values[i] = worker + 1;
}

static sulfur_status verify_native_path(void *user)
{
    *(bool *)user = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status verify_device_path(void *user)
{
    *(bool *)user = true;
    return SULFUR_STATUS_SUCCESS;
}

static bool test_execution_policy(void)
{
    sulfur_scheduler_policy *policy = sulfur_scheduler_policy_create();
    sulfur_scheduler_policy *second = sulfur_scheduler_policy_create();
    if (policy == NULL || second == NULL) {
        sulfur_scheduler_policy_destroy(policy);
        sulfur_scheduler_policy_destroy(second);
        return false;
    }
    bool valid = sulfur_scheduler_choose_strategy(policy, 1, 64, 1024, true, true, NULL, 0) ==
        SULFUR_SCHEDULER_STRATEGY_NATIVE_SINGLE;
    const uint64_t key = 2;
    sulfur_scheduler_variant_observe_ex(policy, key, SULFUR_SCHEDULER_STRATEGY_NATIVE_SINGLE, .02, false);
    sulfur_scheduler_variant_observe_ex(policy, key, SULFUR_SCHEDULER_STRATEGY_NATIVE_MULTI, .01, false);
    sulfur_scheduler_variant_observe_ex(policy, key, SULFUR_SCHEDULER_STRATEGY_SCHEDULED, .003, false);
    valid = valid && sulfur_scheduler_choose_strategy(policy, key, 1e7, 1e6, true, true, NULL, 0) ==
        SULFUR_SCHEDULER_STRATEGY_SCHEDULED;
    valid = valid && sulfur_scheduler_choose_strategy(policy, key, 1e7, 1e6, true, false, NULL, 0) ==
        SULFUR_SCHEDULER_STRATEGY_NATIVE_MULTI;
    sulfur_scheduler_variant_mark_unavailable(policy, key, SULFUR_SCHEDULER_STRATEGY_NATIVE_MULTI);
    valid = valid && sulfur_scheduler_choose_strategy(policy, key, 1e7, 1e6, true, false, NULL, 0) ==
        SULFUR_SCHEDULER_STRATEGY_NATIVE_SINGLE;
    sulfur_scheduler_observe_native(policy, 3, false, 1e7, .02, 1);
    sulfur_scheduler_observe_device(policy, 3, false, 1e7, 1e6, .008, .009, .002, .011, true);
    valid = valid && sulfur_scheduler_native_fraction(policy, 3, false, 1e7, 1e6) == 0;
    sulfur_scheduler_observe_device(policy, 3, false, 1e7, 1e6, .008, .009, .002, .011, false);
    valid = valid && fabs(sulfur_scheduler_native_fraction(policy, 3, false, 1e7, 1e6) - 11.0 / 30.0) < 1e-6;
    sulfur_scheduler_observe_native(policy, 3, false, 1e7, .004, 4);
    valid = valid && sulfur_scheduler_native_fraction(policy, 3, false, 1e7, 1e6) == 0;
    sulfur_scheduler_resident_policy residency = {.seconds = {.012, .005}, .samples = {2, 2}};
    bool used_device = false;
    valid = valid && sulfur_scheduler_execute_external_resident(&residency, SULFUR_DEVICE_TYPE_DISCRETE_GPU,
        100000, 3e6, 0, verify_native_path, verify_device_path, &used_device) == SULFUR_STATUS_SUCCESS && used_device;
    valid = valid && sulfur_scheduler_execute_external_resident(&residency, SULFUR_DEVICE_TYPE_CPU,
        8, 128, 0, verify_native_path, verify_device_path, &used_device) == SULFUR_STATUS_SUCCESS && !used_device;
    sulfur_native_pool *pool = sulfur_scheduler_native_pool(policy);
    valid = valid && pool != NULL && pool == sulfur_scheduler_native_pool(second);
    sulfur_scheduler_policy_destroy(policy);
    uint32_t values[129] = {0};
    const uint32_t workers = sulfur_scheduler_native_for(pool, 129, 129e6, verify_slice, values);
    valid = valid && workers == sulfur_native_pool_size(pool);
    for (size_t i = 0; i < sizeof(values) / sizeof(*values); ++i) {
        valid = valid && values[i] > 0 && values[i] <= workers;
    }
    sulfur_scheduler_policy_destroy(second);
    return valid;
}

static sulfur_status partition(void *user, uint64_t first, uint32_t count, void *push,
                               uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    if (size != 2U * sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t *parameters = push;
    parameters[0] = count;
    parameters[1] = *(const uint32_t *)user;
    workgroups[0] = count / 4U + (count % 4U != 0U);
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static int verify_transfers(void *user)
{
    sulfur_device *device = user;
    sulfur_buffer *upload = NULL, *readback = NULL;
    const uint32_t value = UINT32_C(0x12765483);
    uint32_t read = 0U;
    const sulfur_buffer_desc up = {.size = sizeof(value), .usage = SULFUR_BUFFER_TRANSFER_SOURCE,
        .preference = SULFUR_MEMORY_UPLOAD};
    const sulfur_buffer_desc down = {.size = sizeof(read), .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_READBACK};
    bool passed = sulfur_buffer_create_on_device(device, &up, &upload) == SULFUR_STATUS_SUCCESS &&
        sulfur_buffer_create_on_device(device, &down, &readback) == SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; passed && i < 8U; ++i) {
        passed = sulfur_buffer_write(upload, 0U, &value, sizeof(value)) == SULFUR_STATUS_SUCCESS &&
            sulfur_buffer_copy(upload, 0U, readback, 0U, sizeof(value)) == SULFUR_STATUS_SUCCESS &&
            sulfur_buffer_read(readback, 0U, &read, sizeof(read)) == SULFUR_STATUS_SUCCESS && read == value;
    }
    sulfur_buffer_destroy(readback);
    sulfur_buffer_destroy(upload);
    return passed ? 0 : 1;
}

static bool test_shared_device(bool scheduler_first)
{
    sulfur_scheduler *scheduler = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    bool passed = false;
    if (scheduler_first && sulfur_scheduler_create(&scheduler) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    const sulfur_status graphics_status = sulfur_graphics_context_create(&graphics);
    if (graphics_status == SULFUR_STATUS_UNSUPPORTED) {
        puts("SKIP: Vulkan presentation instance extensions are unavailable");
        passed = true;
        goto cleanup;
    }
    if (graphics_status != SULFUR_STATUS_SUCCESS ||
        (!scheduler_first && sulfur_scheduler_create(&scheduler) != SULFUR_STATUS_SUCCESS)) {
        goto cleanup;
    }
    if (scheduler_first) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            const sulfur_compute_capabilities required = {0};
            (void)sulfur_scheduler_open_device(scheduler, i, required);
        }
    }
    const sulfur_status target_status = sulfur_graphics_offscreen_target_create(graphics, 8U, 8U, &target);
    if (target_status == SULFUR_STATUS_UNSUPPORTED) {
        puts("SKIP: no usable Vulkan Graphics device");
        passed = true;
        goto cleanup;
    }
    if (target_status != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    sulfur_graphics_native native;
    sulfur_device *graphics_device = NULL;
    if (sulfur_graphics_get_native(graphics, &native) != SULFUR_STATUS_SUCCESS ||
        sulfur_graphics_get_device(graphics, &graphics_device) != SULFUR_STATUS_SUCCESS ||
        native.instance != scheduler->context->instance) {
        goto cleanup;
    }
    size_t index = 0U;
    while (index < scheduler->count && scheduler->context->physical_devices[index] != native.physical_device) {
        ++index;
    }
    if (index == scheduler->count) {
        goto cleanup;
    }
    const sulfur_compute_capabilities required = {0};
    if (sulfur_scheduler_open_device(scheduler, index, required) != SULFUR_STATUS_SUCCESS) {
        goto cleanup;
    }
    sulfur_device *scheduled = scheduler->devices[index].device;
    if (!scheduled->info->queue_families[scheduled->queue_family].graphics ||
        !graphics_device->info->queue_families[native.queue_family].compute) {
        puts("SKIP: Graphics and Scheduler require different queue capabilities");
        passed = scheduled->logical != native.device;
        goto cleanup;
    }
    if (scheduled == graphics_device || scheduled->logical != native.device ||
        scheduled->queue != native.queue || scheduled->command_pool == graphics_device->command_pool ||
        scheduled->transfer_fence == graphics_device->transfer_fence) {
        goto cleanup;
    }

    thrd_t worker;
    if (thrd_create(&worker, verify_transfers, scheduled) != thrd_success) {
        goto cleanup;
    }
    const int graphics_result = verify_transfers(graphics_device);
    int scheduler_result = 1;
    if (thrd_join(worker, &scheduler_result) != thrd_success || graphics_result != 0 || scheduler_result != 0) {
        goto cleanup;
    }

    if (scheduler_first) {
        sulfur_scheduler_destroy(scheduler);
        scheduler = NULL;
    } else {
        sulfur_graphics_target_destroy(target);
        target = NULL;
        if (sulfur_graphics_context_destroy(graphics) != SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
        graphics = NULL;
    }

    passed = verify_transfers(scheduler_first ? graphics_device : scheduled) == 0;

cleanup:
    if (target != NULL) {
        sulfur_graphics_target_destroy(target);
    }
    if (graphics != NULL) {
        passed &= sulfur_graphics_context_destroy(graphics) == SULFUR_STATUS_SUCCESS;
    }
    sulfur_scheduler_destroy(scheduler);
    return passed;
}

int main(void)
{
    if (!test_execution_policy()) {
        fputs("Scheduler policy verification failed\n", stderr);
        return 1;
    }
    sulfur_scheduler *scheduler = NULL;
    sulfur_status status = sulfur_scheduler_create(&scheduler);
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
        puts("SKIP: no Vulkan device available");
        return 0;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    if (!test_shared_device(false) || !test_shared_device(true)) {
        fputs("Graphics and Scheduler logical device reuse verification failed\n", stderr);
        sulfur_scheduler_destroy(scheduler);
        return 1;
    }
    const sulfur_compute_binding_desc descriptors[3] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_UNIFORM_BUFFER, .access = SULFUR_COMPUTE_READ},
    };
    const sulfur_compute_program_desc description = {
        .spirv = sulfur_test_spirv,
        .spirv_size = sizeof(sulfur_test_spirv),
        .entry_point = "main",
        .bindings = descriptors,
        .binding_count = 3U,
        .push_constant_size = 2U * sizeof(uint32_t),
        .local_size = {4U, 1U, 1U},
    };
    sulfur_compute_program *program = NULL;
    status = sulfur_compute_program_create(&description, &program);
    uint32_t *input = malloc(ELEMENT_COUNT * sizeof(*input));
    uint32_t *output = malloc(ELEMENT_COUNT * sizeof(*output));
    if (status != SULFUR_STATUS_SUCCESS || input == NULL || output == NULL) {
        free(input);
        free(output);
        if (program != NULL) {
            (void)sulfur_compute_program_destroy(program);
        }
        sulfur_scheduler_destroy(scheduler);
        return 1;
    }
    for (uint32_t i = 0U; i < ELEMENT_COUNT; ++i) {
        input[i] = i * 7U;
        output[i] = 0U;
    }
    const uint32_t factor = 5U;
    const uint32_t add = 11U;
    const sulfur_scheduler_binding bindings[3] = {
        {.binding = 0U, .input = input, .bytes_per_element = sizeof(*input)},
        {.binding = 1U, .output = output, .bytes_per_element = sizeof(*output)},
        {.binding = 2U, .input = &factor, .shared_bytes = sizeof(factor)},
    };
    const sulfur_scheduler_workload workload = {
        .program = program,
        .element_count = ELEMENT_COUNT,
        .bindings = bindings,
        .binding_count = 3U,
        .partition = partition,
        .user = (void *)&add,
        .profile_key = add,
    };
    bool passed = true;
    for (uint32_t repeat = 0U; repeat < 2U; ++repeat) {
        sulfur_scheduler_result result = {0};
        status = sulfur_scheduler_execute(scheduler, &workload, &result);
        passed &= status == SULFUR_STATUS_SUCCESS &&
                  result.completed_elements == ELEMENT_COUNT &&
                  result.partitions >= 1U &&
                  isfinite(result.initialization_seconds) &&
                  result.initialization_seconds >= 0.0 &&
                  isfinite(result.elapsed_seconds) &&
                  result.elapsed_seconds > 0.0 &&
                  isfinite(result.elements_per_second) &&
                  fabs(result.elements_per_second -
                       (double)result.completed_elements / result.elapsed_seconds) <=
                      result.elements_per_second * 1.0e-9 + 1.0e-9;
        uint64_t allocations = 0U;
        uint64_t reuses = 0U;
        double buffer_setup_total = 0.0;
        for (size_t i = 0U; i < result.device_result_count; ++i) {
            passed &= isfinite(result.devices[i].buffer_setup_seconds) &&
                      result.devices[i].buffer_setup_seconds >= 0.0;
            buffer_setup_total += result.devices[i].buffer_setup_seconds;
            allocations += result.devices[i].buffer_allocations;
            reuses += result.devices[i].buffer_reuses;
        }
        passed &= result.initialization_seconds + 1.0e-6 >= buffer_setup_total;
        if (repeat == 0U) {
            passed &= allocations != 0U;
            passed &= result.participating_devices > 1U
                ? result.worker_creations == result.participating_devices
                : result.worker_creations == 0U;
        } else {
            passed &= allocations == 0U && reuses != 0U && result.worker_creations == 0U;
        }
        if (!passed) {
            fprintf(stderr, "Repeat %u: status %s, completed %llu, partitions %llu, reuses %llu\n",
                    repeat, sulfur_status_string(status),
                    (unsigned long long)result.completed_elements,
                    (unsigned long long)result.partitions,
                    (unsigned long long)result.devices[0].buffer_reuses);
        }
        for (uint32_t i = 0U; i < ELEMENT_COUNT; ++i) {
            passed &= output[i] == i * 7U + factor + add;
        }
        sulfur_scheduler_result_destroy(&result);
    }
    sulfur_scheduler *cache_scheduler = NULL;
    uint32_t *cache_input = calloc(ELEMENT_COUNT * 2U, sizeof(uint32_t));
    uint32_t *cache_output = calloc(ELEMENT_COUNT * 2U, sizeof(uint32_t));
    if (cache_input == NULL || cache_output == NULL ||
        sulfur_scheduler_create(&cache_scheduler) != SULFUR_STATUS_SUCCESS) {
        passed = false;
    } else {
        for (uint32_t i = 0U; i < 4096U; ++i) {
            cache_input[i] = i * 7U;
        }
        sulfur_scheduler_binding cache_bindings[3] = {
            {.binding = 0U, .input = cache_input, .bytes_per_element = 8U * sizeof(uint32_t)},
            {.binding = 1U, .output = cache_output, .bytes_per_element = sizeof(uint32_t)},
            {.binding = 2U, .input = &factor, .shared_bytes = sizeof(factor)},
        };
        sulfur_scheduler_workload cache_workload = workload;
        cache_workload.element_count = 4096U;
        cache_workload.bindings = cache_bindings;
        for (uint32_t repeat = 0U; repeat < 6U; ++repeat) {
            const bool first_layout = repeat == 0U || repeat == 2U || repeat == 5U;
            const bool third_layout = repeat == 4U;
            cache_bindings[0].bytes_per_element =
                (first_layout ? 8U : third_layout ? 4U : 1U) * sizeof(uint32_t);
            cache_bindings[1].bytes_per_element =
                (first_layout ? 1U : third_layout ? 4U : 8U) * sizeof(uint32_t);
            sulfur_scheduler_result result = {0};
            status = sulfur_scheduler_execute(cache_scheduler, &cache_workload, &result);
            uint64_t allocations = 0U;
            uint64_t reuses = 0U;
            for (size_t i = 0U; i < result.device_result_count; ++i) {
                allocations += result.devices[i].buffer_allocations;
                reuses += result.devices[i].buffer_reuses;
            }
            passed &= status == SULFUR_STATUS_SUCCESS &&
                      result.completed_elements == 4096U &&
                      result.worker_creations == 0U &&
                      (repeat == 0U || repeat == 1U || repeat >= 4U
                           ? allocations > 0U : allocations == 0U && reuses > 0U);
            for (uint32_t i = 0U; i < 4096U; ++i) {
                passed &= cache_output[i] == i * 7U + factor + add;
            }
            sulfur_scheduler_result_destroy(&result);
        }
    }
    sulfur_scheduler_destroy(cache_scheduler);
    free(cache_output);
    free(cache_input);

    /* Operation-local residency state tracking & cross-device exchange test */
    if (passed && scheduler->count >= 1U) {
        sulfur_compute_pipeline *rpipe = NULL;
        passed &= sulfur_scheduler_resident_pipeline(scheduler, 0U, program, &rpipe) ==
                  SULFUR_STATUS_SUCCESS && rpipe != NULL;
        sulfur_scheduler_resident_begin(scheduler, 0U);
        sulfur_buffer *rbuf0 = NULL;
        uint64_t ralloc = 0U, rreuse = 0U;
        const uint64_t rbytes = 1024U * sizeof(uint32_t);
        passed &= sulfur_scheduler_resident_acquire(scheduler, 0U, 0U, rbytes,
                                                    &rbuf0, &ralloc, &rreuse) ==
                  SULFUR_STATUS_SUCCESS && ralloc == 1U;
        /* Reading an UNINITIALIZED resident slot must be rejected */
        uint32_t tmp_out[1024] = {0};
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, rbytes,
                                                     NULL, NULL) != SULFUR_STATUS_SUCCESS;
        /* Upload -> VALID -> readback succeeds */
        uint32_t tmp_in[1024];
        for (uint32_t i = 0U; i < 1024U; ++i) {
            tmp_in[i] = i * 13U + 5U;
        }
        uint64_t up_b = 0U, dn_b = 0U;
        passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in, 0U, rbytes,
                                                   NULL, &up_b) == SULFUR_STATUS_SUCCESS &&
                  up_b == rbytes;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, rbytes,
                                                     NULL, &dn_b) == SULFUR_STATUS_SUCCESS &&
                  dn_b == rbytes && memcmp(tmp_in, tmp_out, rbytes) == 0;
        /* Next operation resets state to UNINITIALIZED while reusing allocation */
        sulfur_scheduler_resident_begin(scheduler, 0U);
        ralloc = 0U; rreuse = 0U;
        passed &= sulfur_scheduler_resident_acquire(scheduler, 0U, 0U, rbytes,
                                                    &rbuf0, &ralloc, &rreuse) ==
                  SULFUR_STATUS_SUCCESS && ralloc == 0U && rreuse == 1U;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, rbytes,
                                                     NULL, NULL) != SULFUR_STATUS_SUCCESS;

        /* Regression: partial writes, nonzero offsets, gaps, coalescing, failed transfer atomicity */
        const uint64_t quarter = rbytes / 4U;
        /* Write ONLY [quarter, 2*quarter): prefix [0, quarter) and [0, 2*quarter) MUST fail */
        passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in + 256U, quarter,
                                                   quarter, NULL, NULL) == SULFUR_STATUS_SUCCESS;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, quarter,
                                                     NULL, NULL) == SULFUR_STATUS_INVALID_RANGE;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, quarter * 2U,
                                                     NULL, NULL) == SULFUR_STATUS_INVALID_RANGE;
        memset(tmp_out, 0, sizeof(tmp_out));
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, quarter, quarter,
                                                     NULL, NULL) == SULFUR_STATUS_SUCCESS &&
                  memcmp(tmp_in + 256U, tmp_out, quarter) == 0;
        /* Write disjoint [3*quarter, 4*quarter): gap [2*quarter, 3*quarter) MUST fail */
        passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in + 768U, quarter * 3U,
                                                   quarter, NULL, NULL) == SULFUR_STATUS_SUCCESS;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, quarter,
                                                     quarter * 3U, NULL, NULL) ==
                  SULFUR_STATUS_INVALID_RANGE;
        /* Out-of-bounds upload MUST fail and leave existing valid ranges intact */
        passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in, rbytes - 4U, 16U,
                                                   NULL, NULL) == SULFUR_STATUS_INVALID_RANGE;
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, quarter * 3U,
                                                     quarter, NULL, NULL) == SULFUR_STATUS_SUCCESS &&
                  memcmp(tmp_in + 768U, tmp_out, quarter) == 0;
        /* Fill prefix [0, quarter) and gap [2*quarter, 3*quarter) -> full range coalesces */
        passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in, 0U, quarter,
                                                   NULL, NULL) == SULFUR_STATUS_SUCCESS &&
                  sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in + 512U, quarter * 2U,
                                                   quarter, NULL, NULL) == SULFUR_STATUS_SUCCESS;
        memset(tmp_out, 0, sizeof(tmp_out));
        passed &= sulfur_scheduler_resident_readback(scheduler, 0U, 0U, tmp_out, 0U, rbytes,
                                                     NULL, NULL) == SULFUR_STATUS_SUCCESS &&
                  memcmp(tmp_in, tmp_out, rbytes) == 0;

        /* Regression: resident_observe records profile used by resident device selection */
        sulfur_scheduler_resident_observe(scheduler, 0U, program, 777U, 100000U,
                                          0.0005, 0.0010, 0.0008, 0.0004, true);
        size_t sel_idx[4] = {0};
        double sel_shares[4] = {0.0};
        size_t sel_count = 0U;
        passed &= sulfur_scheduler_select_devices(
                      scheduler, program, 777U, 2U, rbytes, rbytes * 2U, 0U, 1U,
                      true, 4U, sel_idx, sel_shares, &sel_count) == SULFUR_STATUS_SUCCESS &&
                  sel_count >= 1U && sel_count <= 2U;
        for (size_t s = 0U; s < sel_count; ++s) {
            passed &= (uint64_t)llround(2.0 * sel_shares[s]) >= 1U;
        }
        sulfur_scheduler_resident_begin(scheduler, 0U);
        passed &= sulfur_scheduler_resident_acquire(scheduler, 0U, 0U, rbytes,
                                                    &rbuf0, &ralloc, &rreuse) ==
                  SULFUR_STATUS_SUCCESS;
        /* Cross-device bounded host-staged exchange when >= 2 devices are present */
        if (passed && scheduler->count >= 2U) {
            sulfur_compute_pipeline *rpipe1 = NULL;
            if (sulfur_scheduler_resident_pipeline(scheduler, 1U, program, &rpipe1) ==
                SULFUR_STATUS_SUCCESS) {
                sulfur_scheduler_resident_begin(scheduler, 1U);
                sulfur_buffer *rbuf1 = NULL;
                passed &= sulfur_scheduler_resident_acquire(scheduler, 1U, 0U, rbytes,
                                                            &rbuf1, &ralloc, &rreuse) ==
                          SULFUR_STATUS_SUCCESS;
                passed &= sulfur_scheduler_resident_upload(scheduler, 0U, 0U, tmp_in, 0U, rbytes,
                                                           NULL, NULL) == SULFUR_STATUS_SUCCESS;
                uint64_t xdev = 0U;
                passed &= sulfur_scheduler_resident_exchange(scheduler, 0U, 0U, 1U, 0U, 0U, 0U,
                                                             rbytes, NULL, &xdev) ==
                          SULFUR_STATUS_SUCCESS && xdev == rbytes;
                memset(tmp_out, 0, sizeof(tmp_out));
                passed &= sulfur_scheduler_resident_readback(scheduler, 1U, 0U, tmp_out, 0U,
                                                             rbytes, NULL, NULL) ==
                          SULFUR_STATUS_SUCCESS && memcmp(tmp_in, tmp_out, rbytes) == 0;
            }
        }
    }

    sulfur_scheduler_destroy(scheduler);
    passed &= sulfur_compute_program_destroy(program) == SULFUR_STATUS_SUCCESS;
    if (!passed) {
        fprintf(stderr, "Scheduler integration failed: %s\n", sulfur_status_string(status));
    }
    free(output);
    free(input);
    return passed ? 0 : 1;
}
