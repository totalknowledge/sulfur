#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <cmocka.h>

#include "scheduler/scheduler_internal.h"

static sulfur_status partition(void *user, uint64_t first, uint32_t count, void *push,
                               uint32_t size, uint32_t workgroups[3])
{
    (void)user;
    (void)first;
    (void)count;
    (void)push;
    (void)size;
    workgroups[0] = 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static void test_large_workload_partition_capacity(void **state)
{
    (void)state;
    sulfur_compute_binding_desc descriptors[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    sulfur_compute_program program = {
        .bindings = descriptors,
        .binding_count = 2U,
        .local_size = {64U, 1U, 1U},
    };
    sulfur_scheduler_binding bindings[2] = {
        {.binding = 0U, .input = (const void *)1, .bytes_per_element = 72U},
        {.binding = 1U, .output = (void *)1, .bytes_per_element = 72U},
    };
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 2097152U,
        .bindings = bindings,
        .binding_count = 2U,
        .partition = partition,
    };
    sulfur_device_info info = {0};
    info.limits.max_workgroup_count[0] = 65535U;
    info.limits.max_storage_buffer_range = 128ULL * 1024ULL * 1024ULL;
    info.memory_heap_count = 1U;
    info.memory_heaps[0].size = 512ULL * 1024ULL * 1024ULL;
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_SUCCESS);
    const uint64_t capacity = sulfur_scheduler_capacity(&info, &workload);
    assert_true(capacity > 0U);
    assert_true(capacity < workload.element_count);
    assert_int_equal(capacity, (512ULL * 1024ULL * 1024ULL / 2ULL) / 288ULL);
    info.limits.max_workgroup_count[0] = 1U;
    assert_int_equal(sulfur_scheduler_capacity(&info, &workload), 64U);
}

static void test_invalid_workloads(void **state)
{
    (void)state;
    sulfur_compute_binding_desc descriptor = {
        .binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ,
    };
    sulfur_compute_program program = {.bindings = &descriptor, .binding_count = 1U};
    sulfur_scheduler_binding binding = {
        .binding = 0U, .input = (const void *)1, .bytes_per_element = 8U,
    };
    sulfur_scheduler_workload workload = {
        .program = &program, .element_count = 1U, .bindings = &binding,
        .binding_count = 1U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_SUCCESS);
    workload.element_count = UINT64_MAX;
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_INVALID_ARGUMENT);
    workload.element_count = 1U;
    binding.input = NULL;
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_INVALID_ARGUMENT);
    binding.input = (const void *)1;
    binding.shared_bytes = 8U;
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_overlapping_outputs(void **state)
{
    (void)state;
    sulfur_compute_binding_desc descriptors[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    sulfur_compute_program program = {.bindings = descriptors, .binding_count = 2U};
    uint32_t output[8] = {0};
    sulfur_scheduler_binding bindings[2] = {
        {.binding = 0U, .output = output, .bytes_per_element = sizeof(uint32_t)},
        {.binding = 1U, .output = output + 2U, .bytes_per_element = sizeof(uint32_t)},
    };
    sulfur_scheduler_workload workload = {
        .program = &program, .element_count = 4U, .bindings = bindings,
        .binding_count = 2U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_INVALID_ARGUMENT);
    bindings[1].output = output + 4U;
    assert_int_equal(sulfur_scheduler_validate(&workload), SULFUR_STATUS_SUCCESS);
}

static void test_cost_based_plan(void **state)
{
    (void)state;
    sulfur_scheduler_device devices[2] = {
        {.fixed_seconds = 0.001, .variable_seconds_per_element = 1.0e-7,
         .seconds_per_element = 1.0e-7, .profile_samples = 2U},
        {.fixed_seconds = 0.0002, .variable_seconds_per_element = 1.0e-6,
         .seconds_per_element = 1.0e-6, .profile_samples = 2U},
    };
    sulfur_scheduler scheduler = {.devices = devices, .count = 2U};
    sulfur_scheduler_workload workload = {.element_count = 100000U};
    sulfur_scheduler_device_result details[2] = {0};
    sulfur_scheduler_result result = {.devices = details};
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 100000U, .target = 100000U},
        {.capacity = 100000U, .target = 100000U},
    };
    sulfur_scheduler_run run = {
        .workload = &workload, .scheduler = &scheduler, .result = &result,
        .workers = workers, .worker_count = 2U,
    };
    sulfur_scheduler_plan(&run);
    assert_int_equal(run.next, workload.element_count);
    assert_true(workers[0].reserved_count > 90000U);
    assert_true(workers[1].reserved_count < 10000U);
    assert_int_equal(workers[0].reserved_count + workers[1].reserved_count,
                     workload.element_count);
    assert_int_equal(workers[1].reserved_first, workers[0].reserved_count);
    assert_int_equal(details[0].assigned_elements + details[1].assigned_elements,
                     workload.element_count);
}

static void test_tail_and_capacity(void **state)
{
    (void)state;
    sulfur_scheduler_device devices[2] = {
        {.fixed_seconds = 0.002, .variable_seconds_per_element = 1.0e-7,
         .seconds_per_element = 1.0e-7, .profile_samples = 1U},
        {.fixed_seconds = 0.0001, .variable_seconds_per_element = 1.0e-6,
         .seconds_per_element = 1.0e-6, .profile_samples = 1U},
    };
    sulfur_scheduler scheduler = {.devices = devices, .count = 2U};
    sulfur_scheduler_workload workload = {.element_count = 1000U};
    sulfur_scheduler_device_result details[2] = {0};
    sulfur_scheduler_result result = {.devices = details};
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 10000U, .target = 10000U},
        {.capacity = 10000U, .target = 10000U},
    };
    sulfur_scheduler_run run = {
        .workload = &workload, .scheduler = &scheduler, .result = &result,
        .workers = workers, .worker_count = 2U,
    };
    sulfur_scheduler_plan(&run);
    assert_int_equal(workers[0].reserved_count, 0U);
    assert_int_equal(workers[1].reserved_count, 1000U);
    workload.element_count = 50000U;
    workers[0].reserved_count = 0U;
    workers[1].reserved_count = 0U;
    run.next = 0U;
    sulfur_scheduler_plan(&run);
    assert_int_equal(run.next, 50000U);
    assert_int_equal(workers[0].reserved_count + workers[1].reserved_count, 50000U);
    assert_true(workers[0].reserved_count > workers[0].capacity);
    assert_true(workers[0].reserved_count > workers[1].reserved_count);
    const double t0 = sulfur_scheduler_completion_time(&devices[0], workers[0].reserved_count,
                                                       workers[0].capacity);
    const double t1 = sulfur_scheduler_completion_time(&devices[1], workers[1].reserved_count,
                                                       workers[1].capacity);
    assert_true(fmax(t0, t1) <= 0.012);
    assert_true(fabs(t0 - t1) < 0.001);
}

static void test_transfer_model_reconciles_cold_start(void **state)
{
    (void)state;
    sulfur_scheduler_device device = {0};
    sulfur_scheduler_observe(&device, 4096U, 0.0025, 0.00201, 0.00001, 0.0030, true);
    sulfur_scheduler_observe(&device, 230000U, 0.0010, 0.00125, 0.00045, 0.0010, true);
    for (uint32_t step = 0U; step < 6U; ++step) {
        sulfur_scheduler_observe(&device, 230000U, 0.0010, 0.00125, 0.00045, 0.0010, true);
    }
    const double predicted = sulfur_scheduler_cost(&device, 230000U);
    assert_true(fabs(predicted - 0.00325) < 0.00035);
}

typedef struct simulated_device {
    double upload_fixed;
    double upload_rate;
    double readback_fixed;
    double readback_rate;
    double submission_fixed;
    double compute_rate;
} simulated_device;

static double simulate_step(sulfur_scheduler *scheduler, const sulfur_scheduler_workload *workload,
                            const simulated_device sim[2], const uint64_t capacities[2],
                            double multipliers[2], uint64_t assigned_out[2],
                            double observed_out[2])
{
    sulfur_scheduler_device_result details[2] = {0};
    sulfur_scheduler_result result = {
        .total_elements = workload->element_count,
        .device_result_count = 2U,
        .devices = details,
    };
    sulfur_scheduler_worker workers[2] = {
        {.capacity = capacities[0], .target = capacities[0]},
        {.capacity = capacities[1], .target = capacities[1]},
    };
    sulfur_scheduler_run run = {
        .workload = workload,
        .result = &result,
        .scheduler = scheduler,
        .layout = 1U,
        .workers = workers,
        .worker_count = 2U,
        .active_workers = 2U,
    };
    sulfur_scheduler_plan(&run);
    double elapsed = 0.0;
    for (size_t i = 0U; i < 2U; ++i) {
        assigned_out[i] = workers[i].reserved_count;
        observed_out[i] = 0.0;
        if (workers[i].reserved_count == 0U) {
            continue;
        }
        uint64_t left = workers[i].reserved_count;
        while (left > 0U) {
            const uint32_t part = (uint32_t)(left > capacities[i] ? capacities[i] : left);
            const double mult = multipliers[i];
            const double upload = mult * (sim[i].upload_fixed + sim[i].upload_rate * part);
            const double compute = mult * (sim[i].compute_rate * part);
            const double host_compute = mult * sim[i].submission_fixed + compute;
            const double readback = mult * (sim[i].readback_fixed + sim[i].readback_rate * part);
            sulfur_scheduler_observe(&scheduler->devices[i], part, upload, host_compute,
                                     compute, readback, true);
            details[i].upload_seconds += upload;
            details[i].compute_host_seconds += host_compute;
            details[i].compute_device_seconds += compute;
            details[i].readback_seconds += readback;
            details[i].completed_elements += part;
            ++details[i].partitions;
            left -= part;
        }
        details[i].participated = true;
        observed_out[i] = details[i].upload_seconds + details[i].compute_host_seconds +
                          details[i].readback_seconds;
        if (observed_out[i] > elapsed) {
            elapsed = observed_out[i];
        }
        result.completed_elements += details[i].completed_elements;
    }
    result.execution_seconds = elapsed;
    sulfur_scheduler_evaluate(scheduler, workload, 1U, workers, &result, false);
    return elapsed;
}

static void test_completion_balancing_and_convergence(void **state)
{
    (void)state;
    sulfur_compute_program program = {0};
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 262144U,
        .profile_key = 64U,
    };
    sulfur_scheduler_device devices[2] = {0};
    bool active_mask[2] = {false, false};
    double last_shares[2] = {0.0, 0.0};
    double best_shares[2] = {0.0, 0.0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .history = {
            .device_count = 2U,
            .active_mask = active_mask,
            .last_shares = last_shares,
            .best_shares = best_shares,
            .last_bottleneck = SIZE_MAX,
        },
    };
    const simulated_device sim[2] = {
        {0.0004, 4.0e-9, 0.0004, 4.0e-9, 0.0008, 1.1e-7},
        {0.0002, 2.0e-9, 0.0002, 2.0e-9, 0.0002, 2.2e-7},
    };
    const uint64_t capacities[2] = {262144U, 262144U};
    sulfur_scheduler_observe(&devices[0], 4096U, 0.0030, 0.0035, 0.00045, 0.0030, true);
    sulfur_scheduler_observe(&devices[1], 4096U, 0.0003, 0.0012, 0.00090, 0.0003, true);
    double multipliers[2] = {1.0, 1.0};
    uint64_t assigned[2] = {0U, 0U};
    double observed[2] = {0.0, 0.0};
    double last_elapsed = 0.0;
    for (uint32_t step = 0U; step < 12U; ++step) {
        last_elapsed = simulate_step(&scheduler, &workload, sim, capacities,
                                     multipliers, assigned, observed);
    }
    const double imbalance = fabs(observed[0] - observed[1]) / fmax(observed[0], observed[1]);
    assert_true(imbalance < 0.08);
    assert_true(last_elapsed < 0.0235);
    assert_true(assigned[0] > 160000U && assigned[0] < 190000U);
}

static void test_anomaly_resistance(void **state)
{
    (void)state;
    sulfur_compute_program program = {0};
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 262144U,
        .profile_key = 32U,
    };
    sulfur_scheduler_device devices[2] = {0};
    bool active_mask[2] = {false, false};
    double last_shares[2] = {0.0, 0.0};
    double best_shares[2] = {0.0, 0.0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .history = {
            .device_count = 2U,
            .active_mask = active_mask,
            .last_shares = last_shares,
            .best_shares = best_shares,
            .last_bottleneck = SIZE_MAX,
        },
    };
    const simulated_device sim[2] = {
        {0.0003, 4.0e-9, 0.0003, 4.0e-9, 0.0008, 1.0e-7},
        {0.0002, 2.0e-9, 0.0002, 2.0e-9, 0.0002, 2.0e-7},
    };
    const uint64_t capacities[2] = {262144U, 262144U};
    sulfur_scheduler_observe(&devices[0], 4096U, 0.0004, 0.0012, 0.00041, 0.0004, true);
    sulfur_scheduler_observe(&devices[1], 4096U, 0.0002, 0.0010, 0.00082, 0.0002, true);
    double multipliers[2] = {1.0, 1.0};
    uint64_t assigned[2] = {0U, 0U};
    double observed[2] = {0.0, 0.0};
    for (uint32_t step = 0U; step < 6U; ++step) {
        (void)simulate_step(&scheduler, &workload, sim, capacities,
                            multipliers, assigned, observed);
    }
    const double before_share = (double)assigned[0] / (double)workload.element_count;
    multipliers[0] = 5.0;
    (void)simulate_step(&scheduler, &workload, sim, capacities, multipliers, assigned, observed);
    multipliers[0] = 1.0;
    (void)simulate_step(&scheduler, &workload, sim, capacities, multipliers, assigned, observed);
    const double after_spike_share = (double)assigned[0] / (double)workload.element_count;
    assert_true(fabs(after_spike_share - before_share) < 0.05);
}

static void test_sustained_performance_shift_adaptation(void **state)
{
    (void)state;
    sulfur_compute_program program = {0};
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 262144U,
        .profile_key = 99U,
    };
    sulfur_scheduler_device devices[2] = {0};
    bool active_mask[2] = {false, false};
    double last_shares[2] = {0.0, 0.0};
    double best_shares[2] = {0.0, 0.0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .history = {
            .device_count = 2U,
            .active_mask = active_mask,
            .last_shares = last_shares,
            .best_shares = best_shares,
            .last_bottleneck = SIZE_MAX,
        },
    };
    const simulated_device sim[2] = {
        {0.0003, 3.0e-9, 0.0003, 3.0e-9, 0.0005, 5.0e-8},
        {0.0002, 2.0e-9, 0.0002, 2.0e-9, 0.0002, 1.5e-7},
    };
    const uint64_t capacities[2] = {262144U, 262144U};
    sulfur_scheduler_observe(&devices[0], 4096U, 0.0003, 0.0007, 0.00020, 0.0003, true);
    sulfur_scheduler_observe(&devices[1], 4096U, 0.0002, 0.0008, 0.00061, 0.0002, true);
    double multipliers[2] = {1.0, 1.0};
    uint64_t assigned[2] = {0U, 0U};
    double observed[2] = {0.0, 0.0};
    for (uint32_t step = 0U; step < 6U; ++step) {
        (void)simulate_step(&scheduler, &workload, sim, capacities,
                            multipliers, assigned, observed);
    }
    assert_true(assigned[0] > assigned[1]);
    multipliers[0] = 6.0;
    double elapsed_first_slow = simulate_step(&scheduler, &workload, sim, capacities,
                                              multipliers, assigned, observed);
    double elapsed_adapted = elapsed_first_slow;
    for (uint32_t step = 0U; step < 8U; ++step) {
        elapsed_adapted = simulate_step(&scheduler, &workload, sim, capacities,
                                        multipliers, assigned, observed);
    }
    assert_true(assigned[1] > assigned[0]);
    assert_true(elapsed_adapted < elapsed_first_slow * 0.65);
}

static void test_effectiveness_reverts_worse_distribution(void **state)
{
    (void)state;
    sulfur_compute_program program = {0};
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 100000U,
        .profile_key = 7U,
    };
    sulfur_scheduler_device devices[2] = {
        {.fixed_seconds = 0.001, .variable_seconds_per_element = 1.0e-7,
         .seconds_per_element = 1.0e-7, .profile_samples = 5U, .bias_scale = 1.0},
        {.fixed_seconds = 0.001, .variable_seconds_per_element = 1.0e-7,
         .seconds_per_element = 1.0e-7, .profile_samples = 5U, .bias_scale = 1.0},
    };
    bool active_mask[2] = {false, false};
    double last_shares[2] = {0.0, 0.0};
    double best_shares[2] = {0.0, 0.0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .history = {
            .device_count = 2U,
            .active_mask = active_mask,
            .last_shares = last_shares,
            .best_shares = best_shares,
            .last_bottleneck = SIZE_MAX,
        },
    };
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 100000U, .target = 100000U, .predicted_seconds = 0.008},
        {.capacity = 100000U, .target = 100000U, .predicted_seconds = 0.008},
    };
    sulfur_scheduler_device_result details[2] = {
        {.participated = true, .completed_elements = 80000U, .compute_host_seconds = 0.005},
        {.participated = true, .completed_elements = 20000U, .compute_host_seconds = 0.005},
    };
    sulfur_scheduler_result result = {
        .total_elements = 100000U,
        .completed_elements = 100000U,
        .execution_seconds = 0.005,
        .device_result_count = 2U,
        .devices = details,
    };
    sulfur_scheduler_evaluate(&scheduler, &workload, 1U, workers, &result, false);
    details[0].completed_elements = 50000U;
    details[1].completed_elements = 50000U;
    details[0].compute_host_seconds = 0.009;
    details[1].compute_host_seconds = 0.009;
    result.execution_seconds = 0.009;
    sulfur_scheduler_evaluate(&scheduler, &workload, 1U, workers, &result, false);
    assert_false(scheduler.history.revert_to_best);
    sulfur_scheduler_evaluate(&scheduler, &workload, 1U, workers, &result, false);
    assert_true(scheduler.history.revert_to_best);
    sulfur_scheduler_run run = {
        .workload = &workload,
        .result = &result,
        .scheduler = &scheduler,
        .layout = 1U,
        .workers = workers,
        .worker_count = 2U,
    };
    sulfur_scheduler_plan(&run);
    assert_false(scheduler.history.revert_to_best);
    assert_true(workers[0].reserved_count > 65000U);
}

static void test_single_device_when_peer_hurts_completion(void **state)
{
    (void)state;
    sulfur_scheduler_device devices[2] = {
        {.fixed_seconds = 0.001, .variable_seconds_per_element = 1.0e-8,
         .seconds_per_element = 1.0e-8, .profile_samples = 4U, .bias_scale = 1.0},
        {.fixed_seconds = 0.0005, .variable_seconds_per_element = 5.0e-6,
         .seconds_per_element = 5.0e-6, .profile_samples = 4U, .bias_scale = 1.0},
    };
    sulfur_scheduler scheduler = {.devices = devices, .count = 2U};
    sulfur_scheduler_workload workload = {.element_count = 100000U};
    sulfur_scheduler_device_result details[2] = {0};
    sulfur_scheduler_result result = {.devices = details};
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 100000U, .target = 100000U},
        {.capacity = 100000U, .target = 100000U},
    };
    sulfur_scheduler_run run = {
        .workload = &workload,
        .scheduler = &scheduler,
        .result = &result,
        .workers = workers,
        .worker_count = 2U,
    };
    sulfur_scheduler_plan(&run);
    assert_int_equal(workers[0].reserved_count, 100000U);
    assert_int_equal(workers[1].reserved_count, 0U);
}

static void test_profile_separates_costs(void **state)
{
    (void)state;
    sulfur_scheduler_device device = {0};
    sulfur_scheduler_observe(&device, 4096U, 0.001, 0.0002, 0.0001, 0.001, true);
    assert_int_equal(device.profile_samples, 1U);
    assert_true(device.fixed_seconds > 0.002);
    sulfur_scheduler_observe(&device, 16384U, 0.0012, 0.0005, 0.0004, 0.0012, true);
    assert_int_equal(device.profile_samples, 2U);
    assert_true(device.upload_per_element > 0.0);
    assert_true(device.readback_per_element > 0.0);
    assert_true(device.compute_per_element > 0.0);
    assert_true(sulfur_scheduler_cost(&device, 262144U) < 0.03);
    assert_true(sulfur_scheduler_cost(&device, 262144U) >
                sulfur_scheduler_cost(&device, 4096U));
    sulfur_scheduler_device cold = {0};
    sulfur_scheduler_observe(&cold, 4096U, 0.0001, 0.05, 0.0001, 0.0001, true);
    sulfur_scheduler_observe(&cold, 16384U, 0.0002, 0.0002, 0.0001, 0.0002, true);
    assert_true(cold.submission_fixed < 0.001);
}

static void test_input_output_overlap_validation(void **state)
{
    (void)state;
    uint32_t data[64] = {0};
    const sulfur_compute_binding_desc halo_desc[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    sulfur_compute_program halo_prog = {
        .bindings = (sulfur_compute_binding_desc *)halo_desc,
        .binding_count = 2U,
        .local_size = {16U, 1U, 1U},
    };
    const sulfur_scheduler_binding halo_alias[2] = {
        {.binding = 0U, .input = data, .bytes_per_element = 4U, .halo_elements = 2U},
        {.binding = 1U, .output = data, .bytes_per_element = 4U},
    };
    const sulfur_scheduler_workload halo_wl = {
        .program = &halo_prog, .element_count = 32U,
        .bindings = halo_alias, .binding_count = 2U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&halo_wl), SULFUR_STATUS_INVALID_ARGUMENT);

    const sulfur_scheduler_binding shared_alias[2] = {
        {.binding = 0U, .input = data, .shared_bytes = 64U},
        {.binding = 1U, .output = data, .bytes_per_element = 4U},
    };
    const sulfur_scheduler_workload shared_wl = {
        .program = &halo_prog, .element_count = 16U,
        .bindings = shared_alias, .binding_count = 2U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&shared_wl), SULFUR_STATUS_INVALID_ARGUMENT);

    const sulfur_scheduler_binding partial_alias[2] = {
        {.binding = 0U, .input = data, .bytes_per_element = 4U},
        {.binding = 1U, .output = &data[4], .bytes_per_element = 4U},
    };
    const sulfur_scheduler_workload partial_wl = {
        .program = &halo_prog, .element_count = 16U,
        .bindings = partial_alias, .binding_count = 2U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&partial_wl), SULFUR_STATUS_INVALID_ARGUMENT);

    const sulfur_scheduler_binding exact_inplace[2] = {
        {.binding = 0U, .input = data, .bytes_per_element = 4U},
        {.binding = 1U, .output = data, .bytes_per_element = 4U},
    };
    const sulfur_scheduler_workload inplace_wl = {
        .program = &halo_prog, .element_count = 16U,
        .bindings = exact_inplace, .binding_count = 2U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&inplace_wl), SULFUR_STATUS_SUCCESS);

    const sulfur_compute_binding_desc rw_desc[1] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
    };
    sulfur_compute_program rw_prog = {
        .bindings = (sulfur_compute_binding_desc *)rw_desc,
        .binding_count = 1U,
        .local_size = {16U, 1U, 1U},
    };
    const sulfur_scheduler_binding rw_inplace[1] = {
        {.binding = 0U, .input = data, .output = data, .bytes_per_element = 4U},
    };
    const sulfur_scheduler_workload rw_wl = {
        .program = &rw_prog, .element_count = 16U,
        .bindings = rw_inplace, .binding_count = 1U, .partition = partition,
    };
    assert_int_equal(sulfur_scheduler_validate(&rw_wl), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_large_workload_partition_capacity),
        cmocka_unit_test(test_invalid_workloads),
        cmocka_unit_test(test_overlapping_outputs),
        cmocka_unit_test(test_input_output_overlap_validation),
        cmocka_unit_test(test_cost_based_plan),
        cmocka_unit_test(test_tail_and_capacity),
        cmocka_unit_test(test_transfer_model_reconciles_cold_start),
        cmocka_unit_test(test_completion_balancing_and_convergence),
        cmocka_unit_test(test_anomaly_resistance),
        cmocka_unit_test(test_sustained_performance_shift_adaptation),
        cmocka_unit_test(test_effectiveness_reverts_worse_distribution),
        cmocka_unit_test(test_single_device_when_peer_hurts_completion),
        cmocka_unit_test(test_profile_separates_costs),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
