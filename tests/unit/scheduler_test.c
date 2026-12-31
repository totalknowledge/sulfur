#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cmocka.h>

#include "scheduler/scheduler_internal.h"
#include <sulfur/scheduler_native.h>
#include <threads.h>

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
    sulfur_compute_binding_description descriptors[2] = {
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
    sulfur_device_information info = {0};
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
    sulfur_compute_binding_description descriptor = {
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
    sulfur_compute_binding_description descriptors[2] = {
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
    sulfur_compute_program program = {.id = 1U};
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
        .histories = {
            [0] = {
                .device_count = 2U,
                .active_mask = active_mask,
                .last_shares = last_shares,
                .best_shares = best_shares,
                .last_bottleneck = SIZE_MAX,
            },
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
    sulfur_compute_program program = {.id = 2U};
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
        .histories = {
            [0] = {
                .device_count = 2U,
                .active_mask = active_mask,
                .last_shares = last_shares,
                .best_shares = best_shares,
                .last_bottleneck = SIZE_MAX,
            },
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
    sulfur_compute_program program = {.id = 3U};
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
        .histories = {
            [0] = {
                .device_count = 2U,
                .active_mask = active_mask,
                .last_shares = last_shares,
                .best_shares = best_shares,
                .last_bottleneck = SIZE_MAX,
            },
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
    sulfur_compute_program program = {.id = 4U};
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
        .histories = {
            [0] = {
                .device_count = 2U,
                .active_mask = active_mask,
                .last_shares = last_shares,
                .best_shares = best_shares,
                .last_bottleneck = SIZE_MAX,
            },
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
    assert_false(scheduler.histories[0].revert_to_best);
    sulfur_scheduler_evaluate(&scheduler, &workload, 1U, workers, &result, false);
    assert_true(scheduler.histories[0].revert_to_best);
    sulfur_scheduler_run run = {
        .workload = &workload,
        .result = &result,
        .scheduler = &scheduler,
        .layout = 1U,
        .workers = workers,
        .worker_count = 2U,
    };
    sulfur_scheduler_plan(&run);
    assert_false(scheduler.histories[0].revert_to_best);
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
    const sulfur_compute_binding_description halo_desc[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    sulfur_compute_program halo_prog = {
        .bindings = (sulfur_compute_binding_description *)halo_desc,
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

    const sulfur_compute_binding_description rw_desc[1] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
    };
    sulfur_compute_program rw_prog = {
        .bindings = (sulfur_compute_binding_description *)rw_desc,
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

static void test_profile_retained_across_exploratory_initial_and_shift(void **state)
{
    (void)state;
    sulfur_compute_program program = {.id = 101U};
    sulfur_scheduler_workload workload = {
        .program = &program,
        .element_count = 65536U,
        .profile_key = 42U,
    };
    sulfur_scheduler_device devices[2] = {0};
    bool active_mask[2] = {false, false};
    double last_shares[2] = {0.0, 0.0};
    double best_shares[2] = {0.0, 0.0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .histories = {
            [0] = {
                .device_count = 2U,
                .active_mask = active_mask,
                .last_shares = last_shares,
                .best_shares = best_shares,
                .last_bottleneck = SIZE_MAX,
            },
        },
    };
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 65536U, .target = 65536U, .predicted_seconds = 0.005},
        {.capacity = 65536U, .target = 65536U, .predicted_seconds = 0.005},
    };
    sulfur_scheduler_device_result details[2] = {
        {.participated = true, .completed_elements = 4096U, .upload_seconds = 0.0005,
         .compute_host_seconds = 0.0010, .readback_seconds = 0.0004},
        {.participated = true, .completed_elements = 61440U, .upload_seconds = 0.0008,
         .compute_host_seconds = 0.0020, .readback_seconds = 0.0006},
    };
    sulfur_scheduler_result result = {
        .total_elements = 65536U,
        .completed_elements = 65536U,
        .execution_seconds = 0.0034,
        .device_result_count = 2U,
        .devices = details,
    };

    sulfur_scheduler_profile_load(&devices[0], &program, 42U, 7U);
    sulfur_scheduler_profile_load(&devices[1], &program, 42U, 7U);
    sulfur_scheduler_observe(&devices[0], 4096U, 0.0005, 0.0010, 0.0008, 0.0004, true);
    sulfur_scheduler_observe(&devices[1], 61440U, 0.0008, 0.0020, 0.0018, 0.0006, true);

    sulfur_scheduler_evaluate(&scheduler, &workload, 7U, workers, &result, true);
    assert_int_equal(devices[0].profile_count, 1U);
    assert_int_equal(devices[1].profile_count, 1U);
    assert_int_equal(devices[0].profiles[0].samples, 1U);
    assert_int_equal(devices[0].profiles[0].element_count, 4096U);
    assert_true(fabs(devices[0].profiles[0].previous_upload - 0.0005) < 1.0e-9);
    assert_true(fabs(devices[0].profiles[0].previous_readback - 0.0004) < 1.0e-9);

    sulfur_scheduler_observe(&devices[0], 16384U, 0.0009, 0.0025, 0.0022, 0.0007, true);
    sulfur_scheduler_evaluate(&scheduler, &workload, 7U, workers, &result, false);
    assert_int_equal(devices[0].profiles[0].samples, 2U);
    assert_int_equal(devices[0].profiles[0].element_count, 16384U);

    devices[0].shift_streak = 4;
    sulfur_scheduler_observe(&devices[0], 32768U, 0.0015, 0.0050, 0.0045, 0.0012, true);
    sulfur_scheduler_evaluate(&scheduler, &workload, 7U, workers, &result, false);
    assert_int_equal(devices[0].profiles[0].samples, 3U);

    const double saved_up = devices[0].previous_upload;
    const double saved_dn = devices[0].previous_readback;
    const uint64_t saved_elems = devices[0].previous_profile_elements;
    sulfur_compute_program other = {.id = 102U};
    sulfur_scheduler_profile_load(&devices[0], &other, 99U, 8U);
    assert_int_equal(devices[0].profile_samples, 0U);
    assert_int_equal(devices[0].profile_count, 1U);
    sulfur_scheduler_profile_load(&devices[0], &program, 42U, 7U);
    assert_int_equal(devices[0].profile_samples, 3U);
    assert_int_equal(devices[0].previous_profile_elements, saved_elems);
    assert_true(fabs(devices[0].previous_upload - saved_up) < 1.0e-9);
    assert_true(fabs(devices[0].previous_readback - saved_dn) < 1.0e-9);
}

static void test_alternating_workloads_and_program_identity(void **state)
{
    (void)state;
    sulfur_compute_program prog_a = {.id = 201U};
    sulfur_compute_program prog_b = {.id = 202U};
    sulfur_scheduler_workload wl_a = {.program = &prog_a, .element_count = 100000U, .profile_key = 1U};
    sulfur_scheduler_workload wl_b = {.program = &prog_b, .element_count = 100000U, .profile_key = 2U};

    sulfur_scheduler_device devices[2] = {0};
    bool mask0[2] = {0}, mask1[2] = {0};
    double last0[2] = {0}, last1[2] = {0};
    double best0[2] = {0}, best1[2] = {0};
    sulfur_scheduler scheduler = {
        .devices = devices,
        .count = 2U,
        .histories = {
            [0] = {.device_count = 2U, .active_mask = mask0, .last_shares = last0,
                   .best_shares = best0, .last_bottleneck = SIZE_MAX},
            [1] = {.device_count = 2U, .active_mask = mask1, .last_shares = last1,
                   .best_shares = best1, .last_bottleneck = SIZE_MAX},
        },
    };
    sulfur_scheduler_worker workers[2] = {
        {.capacity = 100000U, .target = 100000U, .predicted_seconds = 0.005},
        {.capacity = 100000U, .target = 100000U, .predicted_seconds = 0.005},
    };
    sulfur_scheduler_device_result det_a[2] = {
        {.participated = true, .completed_elements = 90000U, .compute_host_seconds = 0.004},
        {.participated = true, .completed_elements = 10000U, .compute_host_seconds = 0.004},
    };
    sulfur_scheduler_device_result det_b[2] = {
        {.participated = true, .completed_elements = 25000U, .compute_host_seconds = 0.006},
        {.participated = true, .completed_elements = 75000U, .compute_host_seconds = 0.006},
    };
    sulfur_scheduler_result res_a = {
        .total_elements = 100000U, .completed_elements = 100000U,
        .execution_seconds = 0.004, .device_result_count = 2U, .devices = det_a,
    };
    sulfur_scheduler_result res_b = {
        .total_elements = 100000U, .completed_elements = 100000U,
        .execution_seconds = 0.006, .device_result_count = 2U, .devices = det_b,
    };

    sulfur_scheduler_profile_load(&devices[0], &prog_a, 1U, 10U);
    sulfur_scheduler_observe(&devices[0], 90000U, 0.0005, 0.0030, 0.0028, 0.0005, true);
    sulfur_scheduler_evaluate(&scheduler, &wl_a, 10U, workers, &res_a, false);

    sulfur_scheduler_profile_load(&devices[0], &prog_b, 2U, 11U);
    sulfur_scheduler_observe(&devices[0], 25000U, 0.0010, 0.0040, 0.0038, 0.0010, true);
    sulfur_scheduler_evaluate(&scheduler, &wl_b, 11U, workers, &res_b, false);

    assert_int_equal(scheduler.history_count, 2U);
    assert_true(fabs(scheduler.histories[0].best_shares[0] - 0.90) < 1.0e-6);
    assert_true(fabs(scheduler.histories[1].best_shares[0] - 0.25) < 1.0e-6);

    sulfur_scheduler_profile_load(&devices[0], &prog_a, 1U, 10U);
    assert_int_equal(devices[0].profile_samples, 1U);
    sulfur_scheduler_evaluate(&scheduler, &wl_a, 10U, workers, &res_a, false);
    assert_int_equal(scheduler.histories[0].warm_runs, 2U);
    assert_int_equal(scheduler.histories[1].warm_runs, 1U);

    prog_a.id = 999U;
    sulfur_scheduler_profile_load(&devices[0], &prog_a, 1U, 10U);
    assert_int_equal(devices[0].profile_samples, 0U);
}

static void test_resident_selector_element_count_and_device_cap(void **state)
{
    (void)state;
    sulfur_compute_program prog = {
        .id = 301U,
        .local_size = {64U, 1U, 1U},
    };
    sulfur_scheduler_device devs[20] = {0};
    for (size_t i = 0U; i < 20U; ++i) {
        devs[i].info.type = SULFUR_DEVICE_TYPE_DISCRETE_GPU;
        devs[i].info.queue_family_count = 1U;
        devs[i].info.queue_families[0].compute = true;
        devs[i].info.limits.max_workgroup_size[0] = 256U;
        devs[i].info.limits.max_workgroup_size[1] = 256U;
        devs[i].info.limits.max_workgroup_size[2] = 64U;
        devs[i].info.limits.max_workgroup_invocations = 256U;
        devs[i].info.limits.max_storage_buffer_range = 1ULL << 30U;
        devs[i].info.memory_heap_count = 1U;
        devs[i].info.memory_heaps[0].available = true;
        devs[i].info.memory_heaps[0].device_local = true;
        devs[i].info.memory_heaps[0].size = 1ULL << 32U;
        devs[i].device = (sulfur_device *)(uintptr_t)(i + 1U);
        devs[i].profiles[0] = (sulfur_scheduler_profile){
            .program_id = prog.id,
            .profile_key = 55U,
            .layout = SULFUR_SCHEDULER_RESIDENT_LAYOUT,
            .samples = 4U,
            .fixed_seconds = 0.050,
            .variable_seconds_per_element = 1.0e-6,
            .seconds_per_element = 1.0e-6,
            .bias_scale = 1.0,
        };
        devs[i].profile_count = 1U;
    }
    devs[0].profiles[0].fixed_seconds = 0.010;
    devs[0].profiles[0].variable_seconds_per_element = 1.0e-9;
    devs[0].profiles[0].seconds_per_element = 1.0e-9;
    devs[18].profiles[0].fixed_seconds = 0.0001;
    devs[18].profiles[0].variable_seconds_per_element = 1.0e-6;
    devs[18].profiles[0].seconds_per_element = 1.0e-6;

    sulfur_scheduler scheduler = {.devices = devs, .count = 20U};
    for (size_t i = 0U; i < 20U; ++i) {
        devs[i].device = NULL;
    }
    sulfur_scheduler_profile_load(&devs[0], &prog, 55U, SULFUR_SCHEDULER_RESIDENT_LAYOUT);
    sulfur_scheduler_profile_load(&devs[18], &prog, 55U, SULFUR_SCHEDULER_RESIDENT_LAYOUT);
    const double d0_small = sulfur_scheduler_cost(&devs[0], 16U);
    const double d18_small = sulfur_scheduler_cost(&devs[18], 16U);
    const double d0_large = sulfur_scheduler_cost(&devs[0], 1000000U);
    const double d18_large = sulfur_scheduler_cost(&devs[18], 1000000U);
    assert_true(d18_small < d0_small);
    assert_true(d0_large < d18_large);
    const size_t indices[] = {0U, 1U, 2U};
    devs[1].info.type = SULFUR_DEVICE_TYPE_INTEGRATED_GPU;
    devs[2].info.type = SULFUR_DEVICE_TYPE_CPU;
    for (size_t i = 0U; i < 3U; ++i) {
        devs[i].profiles[0] = devs[0].profiles[0];
    }
    const double fixed_bound[] = {0.011, 0.011, 0.011};
    assert_int_equal(sulfur_scheduler_resident_plan(&scheduler, &prog, 55U, 1000000U,
        4000000U, 0U, 1U, indices, fixed_bound, 2U), 1U);
    for (size_t i = 0U; i < 3U; ++i) {
        devs[i].profiles[0].variable_seconds_per_element = 1.0e-7;
    }
    const double estimates[] = {0.11, 0.11, 0.11};
    assert_int_equal(sulfur_scheduler_resident_plan(&scheduler, &prog, 55U, 1000000U,
        4000000U, 0U, 1U, indices, estimates, 1U), 1U);
    assert_int_equal(sulfur_scheduler_resident_plan(&scheduler, &prog, 55U, 1000000U,
        4000000U, 4000000U, 100U, indices, estimates, 3U), 1U);
    assert_int_equal(sulfur_scheduler_resident_plan(&scheduler, &prog, 55U, 1000000U,
        4000000U, 4000000U, 1U, indices, estimates, 3U), 3U);
    assert_int_equal(sulfur_scheduler_resident_plan(&scheduler, &prog, 55U, 1000000U,
        4000000U, 4000000U, 25U, indices, estimates, 3U), 2U);
}

typedef struct pool_test_state {
    uint64_t *slots;
    uint32_t worker_hits[64];
} pool_test_state;

static void pool_test_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    pool_test_state *s = raw;
    s->worker_hits[worker_index] += 1U;
    for (uint64_t i = start; i < end; ++i) {
        s->slots[i] = i * 3U + 7U;
    }
}

static void test_native_worker_pool_behavior(void **state)
{
    (void)state;
    sulfur_native_pool *pool = sulfur_native_pool_create(4U);
    assert_non_null(pool);
    assert_int_equal(sulfur_native_pool_size(pool), 4U);

    uint64_t buf[1024] = {0};
    pool_test_state st = {.slots = buf};
    assert_int_equal(sulfur_native_pool_parallel_for(pool, 0U, 1U, pool_test_fn, &st), 0U);
    assert_int_equal(sulfur_native_pool_parallel_for(pool, 64U, 128U, pool_test_fn, &st), 1U);
    for (uint64_t i = 0U; i < 64U; ++i) {
        assert_int_equal(buf[i], i * 3U + 7U);
    }

    memset(buf, 0, sizeof(buf));
    memset(st.worker_hits, 0, sizeof(st.worker_hits));
    for (uint32_t rep = 0U; rep < 3U; ++rep) {
        const uint32_t active = sulfur_native_pool_parallel_for(
            pool, 1024U, 64U, pool_test_fn, &st);
        assert_int_equal(active, 4U);
        for (uint64_t i = 0U; i < 1024U; ++i) {
            assert_int_equal(buf[i], i * 3U + 7U);
        }
    }
    for (uint32_t w = 0U; w < 4U; ++w) {
        assert_int_equal(st.worker_hits[w], 3U);
    }
    sulfur_native_pool_destroy(pool);
}

struct async_job_test {
    mtx_t mutex;
    cnd_t changed;
    bool unblock;
    size_t runs, completions;
};

static sulfur_status async_execute(const sulfur_scheduler_native_job *job, void *user)
{
    (void)job;
    struct async_job_test *test = user;
    mtx_lock(&test->mutex);
    ++test->runs;
    while (!test->unblock) cnd_wait(&test->changed, &test->mutex);
    mtx_unlock(&test->mutex);
    return SULFUR_STATUS_INVALID_RANGE;
}

static void async_complete(void *user, sulfur_scheduler_native_result result)
{
    (void)result;
    struct async_job_test *test = user;
    ++test->completions;
}

static void test_native_jobs(void **state)
{
    (void)state;
    struct async_job_test test = {0};
    sulfur_scheduler_native_job *first, *second;
    assert_int_equal(mtx_init(&test.mutex, mtx_plain), thrd_success);
    assert_int_equal(cnd_init(&test.changed), thrd_success);
    assert_int_equal(sulfur_scheduler_submit_native(async_execute, &test, async_complete, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scheduler_submit_native(async_execute, &test, async_complete, &second), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_scheduler_native_job_poll(first, NULL));
    sulfur_scheduler_native_job_cancel(second);
    mtx_lock(&test.mutex);
    test.unblock = true;
    cnd_signal(&test.changed);
    mtx_unlock(&test.mutex);
    sulfur_scheduler_native_result result;
    assert_int_equal(sulfur_scheduler_native_job_join(first, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.status, SULFUR_STATUS_INVALID_RANGE);
    assert_false(result.cancelled);
    assert_int_equal(sulfur_scheduler_native_job_join(second, &result), SULFUR_STATUS_SUCCESS);
    assert_true(result.cancelled);
    assert_true(sulfur_scheduler_native_job_poll(second, NULL));
    assert_int_equal(test.runs, 1);
    assert_int_equal(test.completions, 2);
    sulfur_scheduler_native_job_release(first);
    sulfur_scheduler_native_job_release(second);
    cnd_destroy(&test.changed);
    mtx_destroy(&test.mutex);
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
        cmocka_unit_test(test_profile_retained_across_exploratory_initial_and_shift),
        cmocka_unit_test(test_alternating_workloads_and_program_identity),
        cmocka_unit_test(test_resident_selector_element_count_and_device_cap),
        cmocka_unit_test(test_native_worker_pool_behavior),
        cmocka_unit_test(test_native_jobs),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
