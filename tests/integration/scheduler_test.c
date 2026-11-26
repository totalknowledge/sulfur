#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <sulfur/scheduler.h>

#include "tests/integration/compute.inc"

enum { ELEMENT_COUNT = 16384 };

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

int main(void)
{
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
        } else {
            passed &= allocations == 0U && reuses != 0U;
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
    sulfur_scheduler_destroy(scheduler);
    passed &= sulfur_compute_program_destroy(program) == SULFUR_STATUS_SUCCESS;
    if (!passed) {
        fprintf(stderr, "Scheduler integration failed: %s\n", sulfur_status_string(status));
    }
    free(output);
    free(input);
    return passed ? 0 : 1;
}
