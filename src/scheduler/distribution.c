#define _POSIX_C_SOURCE 200809L

#include "scheduler_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double scheduler_now(void)
{
    struct timespec time;
    if (sulfur_monotonic_time(&time) != 0) {
        return NAN;
    }
    return (double)time.tv_sec + (double)time.tv_nsec / 1.0e9;
}

static double device_bias(const sulfur_scheduler_device *device)
{
    return device != NULL && device->bias_scale > 0.0 ? device->bias_scale : 1.0;
}

static double device_variable_rate(const sulfur_scheduler_device *device)
{
    return fmax(device->variable_seconds_per_element,
                device->seconds_per_element / 64.0);
}

static double clamp_anomaly(double observed, double predicted, bool isolated)
{
    if (!isolated || !(predicted > 0.0)) {
        return observed;
    }
    const double low = predicted * 0.85;
    const double high = predicted * 1.15;
    if (observed < low) {
        return low;
    }
    if (observed > high) {
        return high;
    }
    return observed;
}

static void update_transfer_model(double *fixed, double *per_element,
                                  double observed, uint64_t count,
                                  double previous_observed, uint64_t previous_count,
                                  double alpha, bool allow_slope, bool cold_recovery)
{
    const double predicted = *fixed + *per_element * (double)count;
    const uint64_t difference = count > previous_count
        ? count - previous_count : previous_count - count;
    const uint64_t larger = count > previous_count ? count : previous_count;
    if (allow_slope && count != previous_count && difference >= larger / 4U) {
        const double divisor = (double)count - (double)previous_count;
        const double slope = (observed - previous_observed) / divisor;
        if (slope >= 0.0) {
            const double bounded_slope = fmin(slope, observed / (double)count);
            const double intercept = fmax(0.0, observed - bounded_slope * (double)count);
            const double weight = cold_recovery ? fmax(alpha, 0.75) : alpha;
            *per_element = *per_element <= 0.0 ? bounded_slope :
                (1.0 - weight) * (*per_element) + weight * bounded_slope;
            *fixed = (1.0 - weight) * (*fixed) + weight * intercept;
            return;
        }
        if (cold_recovery || observed < predicted * 0.85) {
            const double weight = cold_recovery ? fmax(alpha, 0.75) : alpha;
            const double target_fixed = 0.25 * observed;
            const double target_slope = 0.75 * observed / (double)count;
            *fixed = (1.0 - weight) * (*fixed) + weight * target_fixed;
            *per_element = (1.0 - weight) * (*per_element) + weight * target_slope;
            return;
        }
    }
    if (predicted > 0.0) {
        const double ratio = observed / predicted;
        const double scale = 1.0 + alpha * (ratio - 1.0);
        *fixed *= scale;
        *per_element *= scale;
    } else {
        *fixed = observed;
        *per_element = 0.0;
    }
}

static uint64_t device_elements_within(const sulfur_scheduler_device *device,
                                       uint64_t capacity, uint64_t limit,
                                       double target_seconds)
{
    if (device == NULL || device->profile_samples == 0U || capacity == 0U ||
        limit == 0U || !(target_seconds > 0.0)) {
        return 0U;
    }
    const double bias = device_bias(device);
    const double fixed = bias * device->fixed_seconds;
    const double variable = bias * device_variable_rate(device);
    if (!(variable > 0.0) || target_seconds < fixed + variable) {
        return 0U;
    }
    const double full_partition = fixed + variable * (double)capacity;
    const double max_full = floor(target_seconds / full_partition);
    if (max_full >= (double)limit / (double)capacity) {
        return limit;
    }
    const uint64_t full = (uint64_t)max_full;
    uint64_t total = full * capacity;
    const double leftover = target_seconds - (double)full * full_partition;
    if (leftover > fixed) {
        const double extra = floor((leftover - fixed) / variable);
        const uint64_t partial = extra >= (double)capacity ? capacity : (uint64_t)extra;
        total = partial > limit - total ? limit : total + partial;
    }
    return total > limit ? limit : total;
}

static bool history_matches(const sulfur_scheduler_history *history,
                            const sulfur_scheduler_workload *workload,
                            uint64_t layout,
                            const sulfur_scheduler_worker *workers,
                            size_t worker_count)
{
    if (history == NULL || !history->used || workload == NULL || workload->program == NULL ||
        history->active_mask == NULL ||
        history->last_shares == NULL || history->best_shares == NULL ||
        history->device_count != worker_count ||
        history->program_id != workload->program->id ||
        history->profile_key != workload->profile_key ||
        history->element_count != workload->element_count ||
        history->layout != layout) {
        return false;
    }
    for (size_t i = 0U; i < worker_count; ++i) {
        if (history->active_mask[i] != (workers[i].target != 0U)) {
            return false;
        }
    }
    return true;
}

static sulfur_scheduler_history *scheduler_find_history(sulfur_scheduler *scheduler,
                                                        const sulfur_scheduler_workload *workload,
                                                        uint64_t layout,
                                                        const sulfur_scheduler_worker *workers,
                                                        size_t worker_count)
{
    if (scheduler == NULL) {
        return NULL;
    }
    for (uint32_t i = 0U; i < scheduler->history_count; ++i) {
        if (history_matches(&scheduler->histories[i], workload, layout, workers, worker_count)) {
            return &scheduler->histories[i];
        }
    }
    return NULL;
}

static sulfur_scheduler_history *scheduler_acquire_history(sulfur_scheduler *scheduler,
                                                           const sulfur_scheduler_workload *workload,
                                                           uint64_t layout,
                                                           const sulfur_scheduler_worker *workers,
                                                           size_t worker_count)
{
    sulfur_scheduler_history *found = scheduler_find_history(scheduler, workload, layout,
                                                             workers, worker_count);
    if (found != NULL) {
        return found;
    }
    uint32_t slot = 0U;
    if (scheduler->history_count < SULFUR_SCHEDULER_HISTORY_MAX) {
        slot = scheduler->history_count++;
    } else {
        slot = scheduler->history_next++;
        if (scheduler->history_next >= SULFUR_SCHEDULER_HISTORY_MAX) {
            scheduler->history_next = 0U;
        }
    }
    sulfur_scheduler_history *history = &scheduler->histories[slot];
    if (history->active_mask == NULL || history->last_shares == NULL ||
        history->best_shares == NULL) {
        return NULL;
    }
    history->program_id = workload->program->id;
    history->profile_key = workload->profile_key;
    history->element_count = workload->element_count;
    history->layout = layout;
    history->device_count = worker_count;
    for (size_t i = 0U; i < worker_count; ++i) {
        history->active_mask[i] = workers[i].target != 0U;
        history->last_shares[i] = 0.0;
        history->best_shares[i] = 0.0;
    }
    history->last_elapsed = 0.0;
    history->best_elapsed = 0.0;
    history->ema_elapsed = 0.0;
    history->warm_runs = 0U;
    history->regression_streak = 0U;
    history->imbalance_streak = 0U;
    history->last_bottleneck = SIZE_MAX;
    history->revert_to_best = false;
    history->used = true;
    return history;
}

double sulfur_scheduler_cost(const sulfur_scheduler_device *device, uint64_t elements)
{
    if (elements == 0U) {
        return 0.0;
    }
    if (device == NULL || device->profile_samples == 0U) {
        return INFINITY;
    }
    const double bias = device_bias(device);
    return bias * (device->fixed_seconds + device_variable_rate(device) * (double)elements);
}

double sulfur_scheduler_completion_time(const sulfur_scheduler_device *device,
                                        uint64_t elements, uint64_t capacity)
{
    if (elements == 0U) {
        return 0.0;
    }
    if (device == NULL || device->profile_samples == 0U || capacity == 0U) {
        return INFINITY;
    }
    const uint64_t partitions = (elements - 1U) / capacity + 1U;
    const double bias = device_bias(device);
    return bias * ((double)partitions * device->fixed_seconds +
                   device_variable_rate(device) * (double)elements);
}

void sulfur_scheduler_plan(sulfur_scheduler_run *run)
{
    const uint64_t remaining = run->workload->element_count - run->next;
    if (remaining == 0U) {
        return;
    }
    size_t best_single = SIZE_MAX;
    double single_time = INFINITY;
    for (size_t i = 0U; i < run->worker_count; ++i) {
        sulfur_scheduler_worker *worker = &run->workers[i];
        worker->reserved_count = 0U;
        worker->planned_elements = 0U;
        worker->predicted_seconds = 0.0;
        if (worker->target == 0U) {
            continue;
        }
        const double cost = sulfur_scheduler_completion_time(
            &run->scheduler->devices[i], remaining, worker->capacity);
        if (cost < single_time) {
            single_time = cost;
            best_single = i;
        }
    }
    if (best_single == SIZE_MAX || !isfinite(single_time)) {
        return;
    }
    double low = 0.0;
    double high = single_time;
    for (uint32_t iteration = 0U; iteration < 64U; ++iteration) {
        const double middle = 0.5 * (low + high);
        uint64_t assigned = 0U;
        for (size_t i = 0U; i < run->worker_count; ++i) {
            const sulfur_scheduler_worker *worker = &run->workers[i];
            if (worker->target == 0U) {
                continue;
            }
            const uint64_t count = device_elements_within(
                &run->scheduler->devices[i], worker->capacity, remaining - assigned, middle);
            assigned += count;
            if (assigned >= remaining) {
                break;
            }
        }
        if (assigned >= remaining) {
            high = middle;
        } else {
            low = middle;
        }
    }
    uint64_t allocated = 0U;
    for (size_t i = 0U; i < run->worker_count; ++i) {
        sulfur_scheduler_worker *worker = &run->workers[i];
        if (worker->target == 0U) {
            continue;
        }
        const uint64_t count = device_elements_within(
            &run->scheduler->devices[i], worker->capacity, remaining - allocated, low);
        worker->reserved_count = count;
        allocated += count;
    }
    while (allocated < remaining) {
        size_t best = SIZE_MAX;
        double cost = INFINITY;
        for (size_t i = 0U; i < run->worker_count; ++i) {
            const sulfur_scheduler_worker *worker = &run->workers[i];
            if (worker->target == 0U) {
                continue;
            }
            const double candidate = sulfur_scheduler_completion_time(
                &run->scheduler->devices[i], worker->reserved_count + 1U, worker->capacity);
            if (candidate < cost) {
                cost = candidate;
                best = i;
            }
        }
        if (best == SIZE_MAX) {
            break;
        }
        ++run->workers[best].reserved_count;
        ++allocated;
    }
    size_t participants = 0U;
    double multi_time = 0.0;
    for (size_t i = 0U; i < run->worker_count; ++i) {
        const sulfur_scheduler_worker *worker = &run->workers[i];
        if (worker->reserved_count == 0U) {
            continue;
        }
        ++participants;
        const double cost = sulfur_scheduler_completion_time(
            &run->scheduler->devices[i], worker->reserved_count, worker->capacity);
        if (cost > multi_time) {
            multi_time = cost;
        }
    }
    const double coordination = participants > 1U ? 0.00015 * (double)(participants - 1U) : 0.0;
    if (participants > 1U && multi_time + coordination >= single_time * 0.98) {
        for (size_t i = 0U; i < run->worker_count; ++i) {
            run->workers[i].reserved_count = i == best_single ? remaining : 0U;
        }
    }
    sulfur_scheduler_history *history = scheduler_find_history(
        run->scheduler, run->workload, run->layout, run->workers, run->worker_count);
    if (run->next == 0U && !run->exploring && history != NULL && history->warm_runs > 0U) {
        bool sustained_shift = false;
        bool trend_shift = false;
        for (size_t i = 0U; i < run->worker_count; ++i) {
            if (run->workers[i].target == 0U) {
                continue;
            }
            const int32_t streak = run->scheduler->devices[i].shift_streak;
            sustained_shift |= streak >= 3 || streak <= -3;
            trend_shift |= streak >= 2 || streak <= -2;
        }
        double *planned_shares = calloc(run->worker_count, sizeof(*planned_shares));
        if (planned_shares != NULL) {
            double max_delta = 0.0;
            for (size_t i = 0U; i < run->worker_count; ++i) {
                planned_shares[i] = (double)run->workers[i].reserved_count / (double)remaining;
                const double delta = fabs(planned_shares[i] - history->last_shares[i]);
                if (delta > max_delta) {
                    max_delta = delta;
                }
            }
            bool adjust = false;
            if (history->revert_to_best && !sustained_shift) {
                for (size_t i = 0U; i < run->worker_count; ++i) {
                    planned_shares[i] = 0.75 * history->best_shares[i] + 0.25 * planned_shares[i];
                }
                history->revert_to_best = false;
                adjust = true;
            } else if (!sustained_shift && !trend_shift && history->imbalance_streak == 0U &&
                       max_delta < 0.04) {
                for (size_t i = 0U; i < run->worker_count; ++i) {
                    planned_shares[i] = history->last_shares[i];
                }
                adjust = true;
            } else {
                double max_step = history->warm_runs <= 2U ? 0.25 :
                                  history->warm_runs <= 5U ? 0.12 : 0.06;
                if (sustained_shift) {
                    max_step = 0.30;
                } else if (trend_shift || history->imbalance_streak >= 2U) {
                    max_step = fmax(max_step, 0.20);
                }
                if (max_delta > max_step && max_delta > 0.0) {
                    const double factor = max_step / max_delta;
                    for (size_t i = 0U; i < run->worker_count; ++i) {
                        planned_shares[i] = history->last_shares[i] +
                            factor * (planned_shares[i] - history->last_shares[i]);
                    }
                    adjust = true;
                }
            }
            if (adjust) {
                uint64_t assigned = 0U;
                for (size_t i = 0U; i < run->worker_count; ++i) {
                    if (run->workers[i].target == 0U || planned_shares[i] <= 0.0) {
                        run->workers[i].reserved_count = 0U;
                        continue;
                    }
                    const double scaled = floor(planned_shares[i] * (double)remaining + 0.5);
                    uint64_t count = scaled >= (double)remaining ? remaining : (uint64_t)scaled;
                    if (count > remaining - assigned) {
                        count = remaining - assigned;
                    }
                    run->workers[i].reserved_count = count;
                    assigned += count;
                }
                while (assigned < remaining) {
                    size_t best = SIZE_MAX;
                    double cost = INFINITY;
                    for (size_t i = 0U; i < run->worker_count; ++i) {
                        if (run->workers[i].target == 0U ||
                            (planned_shares[i] <= 0.0 && assigned > 0U)) {
                            continue;
                        }
                        const double candidate = sulfur_scheduler_completion_time(
                            &run->scheduler->devices[i], run->workers[i].reserved_count + 1U,
                            run->workers[i].capacity);
                        if (candidate < cost) {
                            cost = candidate;
                            best = i;
                        }
                    }
                    if (best == SIZE_MAX) {
                        best = best_single;
                    }
                    ++run->workers[best].reserved_count;
                    ++assigned;
                }
            }
            free(planned_shares);
        }
    }
    for (size_t i = 0U; i < run->worker_count; ++i) {
        sulfur_scheduler_worker *worker = &run->workers[i];
        worker->reserved_first = run->next;
        worker->planned_elements = worker->reserved_count;
        worker->predicted_seconds = sulfur_scheduler_completion_time(
            &run->scheduler->devices[i], worker->reserved_count, worker->capacity);
        run->next += worker->reserved_count;
        run->result->devices[i].assigned_elements += worker->reserved_count;
    }
}

static bool scheduler_buffers_compatible(sulfur_buffer **buffers, uint32_t buffer_count,
                                         const sulfur_scheduler_workload *workload,
                                         uint64_t elements)
{
    if (buffers == NULL || buffer_count != workload->binding_count) {
        return false;
    }
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        const uint64_t halo_elements = binding->halo_elements != 0U
            ? (elements + 2U * binding->halo_elements < workload->element_count
               ? elements + 2U * binding->halo_elements : workload->element_count)
            : elements;
        const uint64_t required = binding->shared_bytes != 0U ? binding->shared_bytes :
                                  binding->partial_bytes != 0U ? binding->partial_bytes :
                                  halo_elements * binding->bytes_per_element;
        uint32_t usage = SULFUR_BUFFER_STORAGE;
        for (uint32_t j = 0U; j < workload->program->binding_count; ++j) {
            if (workload->program->bindings[j].binding == binding->binding) {
                usage = workload->program->bindings[j].kind == SULFUR_COMPUTE_UNIFORM_BUFFER
                    ? SULFUR_BUFFER_UNIFORM : SULFUR_BUFFER_STORAGE;
                break;
            }
        }
        sulfur_buffer_information info;
        if (sulfur_buffer_get_information(buffers[i], &info) != SULFUR_STATUS_SUCCESS ||
            info.size < required || (info.usage & usage) == 0U) {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_scheduler_buffers(sulfur_scheduler_device *device,
                                      const sulfur_scheduler_workload *workload,
                                      uint64_t elements, uint64_t capacity,
                                      sulfur_scheduler_device_result *result)
{
    bool reused = scheduler_buffers_compatible(device->buffers, device->buffer_count,
                                               workload, elements);
    if (!reused && scheduler_buffers_compatible(device->cached_buffers,
                                                 device->cached_count, workload, elements)) {
        sulfur_buffer **buffers = device->buffers;
        uint32_t count = device->buffer_count;
        uint64_t size = device->buffer_elements;
        device->buffers = device->cached_buffers;
        device->buffer_count = device->cached_count;
        device->buffer_elements = device->cached_elements;
        device->cached_buffers = buffers;
        device->cached_count = count;
        device->cached_elements = size;
        reused = true;
    }
    if (reused) {
        ++result->buffer_reuses;
    } else {
        for (uint32_t i = 0U; i < device->cached_count; ++i) {
            sulfur_buffer_destroy(device->cached_buffers[i]);
        }
        free(device->cached_buffers);
        device->cached_buffers = NULL;
        device->cached_count = 0U;
        device->cached_elements = 0U;
        sulfur_buffer **buffers = calloc(workload->binding_count == 0U ? 1U :
                                         workload->binding_count, sizeof(*buffers));
        if (buffers == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const uint64_t requested = elements != 0U ? elements : 1U;
        const uint64_t bounded = requested < workload->element_count ? requested :
                                 workload->element_count;
        const uint64_t reserved = capacity < bounded ? capacity : bounded;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        uint32_t created = 0U;
        for (uint32_t i = 0U; i < workload->binding_count; ++i) {
            const sulfur_scheduler_binding *binding = &workload->bindings[i];
            const uint64_t halo_reserved = binding->halo_elements != 0U
                ? (reserved + 2U * binding->halo_elements < workload->element_count
                   ? reserved + 2U * binding->halo_elements : workload->element_count)
                : reserved;
            const uint64_t size = binding->shared_bytes != 0U ? binding->shared_bytes :
                                  binding->partial_bytes != 0U ? binding->partial_bytes :
                                  halo_reserved * binding->bytes_per_element;
            sulfur_compute_binding_kind kind = SULFUR_COMPUTE_STORAGE_BUFFER;
            for (uint32_t j = 0U; j < workload->program->binding_count; ++j) {
                if (workload->program->bindings[j].binding == binding->binding) {
                    kind = workload->program->bindings[j].kind;
                    break;
                }
            }
            const sulfur_buffer_description desc = {
                .size = size,
                .usage = kind == SULFUR_COMPUTE_UNIFORM_BUFFER ? SULFUR_BUFFER_UNIFORM :
                         SULFUR_BUFFER_STORAGE,
                .preference = SULFUR_MEMORY_DEVICE,
            };
            status = sulfur_buffer_create_on_device(device->device, &desc, &buffers[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            ++created;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            for (uint32_t i = 0U; i < created; ++i) {
                sulfur_buffer_destroy(buffers[i]);
            }
            free(buffers);
            for (uint32_t i = 0U; i < device->buffer_count; ++i) {
                sulfur_buffer_destroy(device->buffers[i]);
            }
            free(device->buffers);
            device->buffers = NULL;
            device->buffer_count = 0U;
            device->buffer_elements = 0U;
            return status;
        }
        device->cached_buffers = device->buffers;
        device->cached_count = device->buffer_count;
        device->cached_elements = device->buffer_elements;
        device->buffers = buffers;
        device->buffer_count = workload->binding_count;
        device->buffer_elements = reserved;
        result->buffer_allocations += created;
        sulfur_memory_stats stats;
        if (device->cached_buffers != NULL &&
            sulfur_device_memory_stats(device->device, &stats) == SULFUR_STATUS_SUCCESS) {
            bool pressure = false;
            for (uint32_t i = 0U; i < stats.heap_count; ++i) {
                if (stats.heaps[i].budget_available &&
                    stats.heaps[i].usage > stats.heaps[i].budget - stats.heaps[i].budget / 10U) {
                    pressure = true;
                }
            }
            if (pressure) {
                for (uint32_t i = 0U; i < device->cached_count; ++i) {
                    sulfur_buffer_destroy(device->cached_buffers[i]);
                }
                free(device->cached_buffers);
                device->cached_buffers = NULL;
                device->cached_count = 0U;
                device->cached_elements = 0U;
            }
        }
    }
    uint64_t upload_size = 0U;
    uint64_t readback_size = 0U;
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        sulfur_buffer_information info;
        sulfur_status status = sulfur_buffer_get_information(device->buffers[i], &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (info.memory.host_visible) {
            continue;
        }
        const uint64_t halo_elements = binding->halo_elements != 0U
            ? (elements + 2U * binding->halo_elements < workload->element_count
               ? elements + 2U * binding->halo_elements : workload->element_count)
            : elements;
        const uint64_t size = binding->shared_bytes != 0U ? binding->shared_bytes :
                              binding->partial_bytes != 0U ? binding->partial_bytes :
                              halo_elements * binding->bytes_per_element;
        if (binding->input != NULL && size > upload_size) {
            upload_size = size;
        }
        if ((binding->output != NULL || binding->partial_bytes != 0U) &&
            size > readback_size) {
            readback_size = size;
        }
    }
    sulfur_buffer *stages[2] = {device->upload_staging, device->readback_staging};
    const uint64_t sizes[2] = {upload_size, readback_size};
    for (uint32_t i = 0U; i < 2U; ++i) {
        if (sizes[i] == 0U) {
            continue;
        }
        sulfur_buffer_information info;
        if (stages[i] != NULL &&
            sulfur_buffer_get_information(stages[i], &info) == SULFUR_STATUS_SUCCESS &&
            info.size >= sizes[i] && info.memory.host_visible &&
            (info.usage & (i == 0U ? SULFUR_BUFFER_TRANSFER_SOURCE :
                           SULFUR_BUFFER_TRANSFER_DESTINATION)) != 0U) {
            continue;
        }
        const sulfur_buffer_description desc = {
            .size = sizes[i],
            .usage = i == 0U ? SULFUR_BUFFER_TRANSFER_SOURCE :
                     SULFUR_BUFFER_TRANSFER_DESTINATION,
            .preference = i == 0U ? SULFUR_MEMORY_UPLOAD : SULFUR_MEMORY_READBACK,
        };
        sulfur_buffer *replacement = NULL;
        sulfur_status status = sulfur_buffer_create_on_device(device->device, &desc, &replacement);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED && device->cached_buffers != NULL) {
            for (uint32_t j = 0U; j < device->cached_count; ++j) {
                sulfur_buffer_destroy(device->cached_buffers[j]);
            }
            free(device->cached_buffers);
            device->cached_buffers = NULL;
            device->cached_count = 0U;
            device->cached_elements = 0U;
            status = sulfur_buffer_create_on_device(device->device, &desc, &replacement);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_buffer_destroy(stages[i]);
        stages[i] = replacement;
        if (i == 0U) {
            device->upload_staging = replacement;
        } else {
            device->readback_staging = replacement;
        }
        ++result->buffer_allocations;
    }
    device->upload_staging = stages[0];
    device->readback_staging = stages[1];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status scheduler_partition(sulfur_scheduler_worker *worker, uint64_t first,
                                         uint32_t count, void *push,
                                         sulfur_compute_buffer_binding *bindings)
{
    sulfur_scheduler_run *run = worker->run;
    sulfur_scheduler_device *device = &run->scheduler->devices[worker->index];
    sulfur_scheduler_device_result *detail = &run->result->devices[worker->index];
    const sulfur_scheduler_workload *workload = run->workload;
    const double started = scheduler_now();
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        uint64_t size = 0U;
        uint64_t offset = 0U;
        if (binding->shared_bytes != 0U) {
            size = binding->shared_bytes;
        } else if (binding->partial_bytes != 0U) {
            size = binding->partial_bytes;
        } else if (binding->halo_elements != 0U) {
            const uint64_t start_elem = first > binding->halo_elements
                ? first - binding->halo_elements : 0U;
            const uint64_t tail = workload->element_count - (first + count);
            const uint64_t end_elem = binding->halo_elements < tail
                ? first + count + binding->halo_elements : workload->element_count;
            size = (end_elem - start_elem) * binding->bytes_per_element;
            offset = start_elem * binding->bytes_per_element;
        } else {
            size = (uint64_t)count * binding->bytes_per_element;
            offset = first * binding->bytes_per_element;
        }
        bindings[i] = (sulfur_compute_buffer_binding){
            .binding = binding->binding,
            .buffer = device->buffers[i],
            .size = size,
        };
        if (binding->input != NULL) {
            sulfur_status status = device->upload_staging != NULL
                ? sulfur_buffer_write_staged(device->buffers[i], 0U,
                    (const char *)binding->input + (size_t)offset, size,
                    device->upload_staging)
                : sulfur_buffer_write(device->buffers[i], 0U,
                    (const char *)binding->input + (size_t)offset, size);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    const double uploaded = scheduler_now();
    uint32_t workgroups[3] = {0};
    sulfur_status status = workload->partition(workload->user, first, count, push,
                                               workload->program->push_constant_size, workgroups);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_compute_dispatch dispatch = {
        .bindings = bindings,
        .binding_count = workload->binding_count,
        .push_constants = push,
        .push_constant_size = workload->program->push_constant_size,
        .workgroups = {workgroups[0], workgroups[1], workgroups[2]},
    };
    sulfur_compute_timing timing = {0};
    status = sulfur_compute_execute(device->pipeline, &dispatch, &timing);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double computed = scheduler_now();
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        if (binding->output != NULL) {
            const uint64_t size = (uint64_t)count * binding->bytes_per_element;
            status = device->readback_staging != NULL
                ? sulfur_buffer_read_staged(device->buffers[i], 0U,
                    (char *)binding->output + (size_t)(first * binding->bytes_per_element), size,
                    device->readback_staging)
                : sulfur_buffer_read(device->buffers[i], 0U,
                    (char *)binding->output + (size_t)(first * binding->bytes_per_element), size);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } else if (binding->partial_bytes != 0U) {
            if (device->partial_scratch_size < binding->partial_bytes) {
                void *scratch = realloc(device->partial_scratch, (size_t)binding->partial_bytes);
                if (scratch == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                device->partial_scratch = scratch;
                device->partial_scratch_size = binding->partial_bytes;
            }
            status = device->readback_staging != NULL
                ? sulfur_buffer_read_staged(device->buffers[i], 0U, device->partial_scratch,
                    binding->partial_bytes, device->readback_staging)
                : sulfur_buffer_read(device->buffers[i], 0U, device->partial_scratch,
                                     binding->partial_bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                pthread_mutex_lock(run->mutex);
                status = binding->collect(workload->user, first, count, device->partial_scratch,
                                          binding->partial_bytes);
                pthread_mutex_unlock(run->mutex);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    const double finished = scheduler_now();
    if (!isfinite(finished) || !isfinite(started)) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    sulfur_scheduler_observe(device, count, uploaded - started, computed - uploaded,
                             timing.device_seconds, finished - computed,
                             timing.device_time_available);
    detail->upload_seconds += uploaded - started;
    detail->compute_host_seconds += computed - uploaded;
    detail->compute_device_seconds += timing.device_seconds;
    detail->readback_seconds += finished - computed;
    detail->completed_elements += count;
    ++detail->partitions;
    if (detail->min_partition == 0U || count < detail->min_partition) {
        detail->min_partition = count;
    }
    if (count > detail->max_partition) {
        detail->max_partition = count;
    }
    detail->estimated_elements_per_second = 1.0 / device->seconds_per_element;
    sulfur_memory_stats memory;
    if (sulfur_device_memory_stats(device->device, &memory) == SULFUR_STATUS_SUCCESS) {
        detail->peak_allocated_bytes = memory.peak_allocated_bytes;
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scheduler_observe(sulfur_scheduler_device *device, uint64_t count,
                              double upload, double host_compute, double device_compute,
                              double readback, bool device_time_available)
{
    if (device == NULL || count == 0U) {
        return;
    }
    upload = fmax(0.0, upload);
    host_compute = fmax(0.0, host_compute);
    readback = fmax(0.0, readback);
    const double duration = fmax(1.0e-9, upload + host_compute + readback);
    const double compute = device_time_available ? fmax(0.0, device_compute) : host_compute;
    const double submission = device_time_available ? fmax(0.0, host_compute - compute) : 0.0;
    if (device->profile_samples == 0U) {
        device->upload_fixed = 0.98 * upload;
        device->upload_per_element = 0.02 * upload / (double)count;
        device->readback_fixed = 0.98 * readback;
        device->readback_per_element = 0.02 * readback / (double)count;
        device->compute_per_element = compute / (double)count;
        device->submission_fixed = submission;
        device->relative_variability = 0.15;
        device->bias_scale = 1.0;
        device->shift_streak = 0;
        device->previous_profile_elements = count;
        device->previous_upload = upload;
        device->previous_readback = readback;
    } else {
        const double pred_upload = device->upload_fixed +
                                   device->upload_per_element * (double)count;
        const double pred_readback = device->readback_fixed +
                                     device->readback_per_element * (double)count;
        const double pred_compute = device->compute_per_element * (double)count;
        const double pred_submission = device->submission_fixed;
        const double pred_total = pred_upload + pred_readback + pred_compute + pred_submission;
        const double rel_err = pred_total > 0.0 ? (duration - pred_total) / pred_total : 0.0;
        if (rel_err > 0.15) {
            device->shift_streak = device->shift_streak > 0 ? device->shift_streak + 1 : 1;
        } else if (rel_err < -0.15) {
            device->shift_streak = device->shift_streak < 0 ? device->shift_streak - 1 : -1;
        } else {
            device->shift_streak = 0;
        }
        const double abs_err = fabs(rel_err);
        const double variability = device->relative_variability > 0.0
            ? device->relative_variability : 0.15;
        const bool cold_drop = device->profile_samples <= 2U && duration < pred_total * 0.75;
        const bool sustained_shift = device->shift_streak >= 3 || device->shift_streak <= -3;
        const bool isolated_anomaly = device->profile_samples >= 3U && !sustained_shift &&
            (device->shift_streak == 1 || device->shift_streak == -1) &&
            abs_err > fmax(0.25, 2.0 * variability);
        double alpha = 1.0 / (double)(device->profile_samples + 1U);
        if (alpha < 0.12) {
            alpha = 0.12;
        }
        if (cold_drop) {
            alpha = 0.75;
        } else if (sustained_shift) {
            alpha = 0.40;
        } else if (isolated_anomaly) {
            alpha = 0.06;
        }
        device->relative_variability = 0.85 * variability + 0.15 * fmin(abs_err, 0.50);
        const double eff_upload = clamp_anomaly(upload, pred_upload, isolated_anomaly);
        const double eff_readback = clamp_anomaly(readback, pred_readback, isolated_anomaly);
        const double eff_compute = clamp_anomaly(compute, pred_compute, isolated_anomaly);
        const double eff_submission = clamp_anomaly(submission, pred_submission, isolated_anomaly);
        const bool cold_recovery = device->profile_samples == 1U || cold_drop;
        update_transfer_model(&device->upload_fixed, &device->upload_per_element,
                              eff_upload, count, device->previous_upload,
                              device->previous_profile_elements, alpha,
                              !isolated_anomaly, cold_recovery);
        update_transfer_model(&device->readback_fixed, &device->readback_per_element,
                              eff_readback, count, device->previous_readback,
                              device->previous_profile_elements, alpha,
                              !isolated_anomaly, cold_recovery);
        device->compute_per_element = (1.0 - alpha) * device->compute_per_element +
                                      alpha * (eff_compute / (double)count);
        if (eff_submission < device->submission_fixed / 4.0 && !isolated_anomaly) {
            device->submission_fixed = eff_submission;
        } else {
            device->submission_fixed = (1.0 - alpha) * device->submission_fixed +
                                       alpha * eff_submission;
        }
        if (sustained_shift && device->bias_scale > 0.0) {
            device->bias_scale = 0.7 * device->bias_scale + 0.3;
        }
        if (!isolated_anomaly) {
            device->previous_profile_elements = count;
            device->previous_upload = eff_upload;
            device->previous_readback = eff_readback;
        }
    }
    device->fixed_seconds = device->upload_fixed + device->readback_fixed +
                            device->submission_fixed;
    device->variable_seconds_per_element = device->upload_per_element +
        device->readback_per_element + device->compute_per_element;
    const double modeled = (device->fixed_seconds +
                            device->variable_seconds_per_element * (double)count) / (double)count;
    device->seconds_per_element = modeled > 0.0 ? modeled : duration / (double)count;
    ++device->profile_samples;
}

static void store_participating_profiles(sulfur_scheduler *scheduler,
                                         const sulfur_scheduler_workload *workload,
                                         uint64_t layout,
                                         const sulfur_scheduler_result *result)
{
    for (size_t i = 0U; i < scheduler->count; ++i) {
        if (result->devices[i].participated && scheduler->devices[i].profile_samples != 0U) {
            sulfur_scheduler_profile_store(&scheduler->devices[i], workload->program,
                                           workload->profile_key, layout);
        }
    }
}

void sulfur_scheduler_evaluate(sulfur_scheduler *scheduler,
                               const sulfur_scheduler_workload *workload,
                               uint64_t layout,
                               const sulfur_scheduler_worker *workers,
                               const sulfur_scheduler_result *result,
                               bool explored)
{
    if (scheduler == NULL || workload == NULL || workers == NULL || result == NULL ||
        scheduler->count == 0U || result->total_elements == 0U ||
        !(result->execution_seconds > 0.0)) {
        return;
    }
    sulfur_scheduler_history *history = scheduler_acquire_history(
        scheduler, workload, layout, workers, scheduler->count);
    if (history == NULL) {
        store_participating_profiles(scheduler, workload, layout, result);
        return;
    }
    if (explored) {
        store_participating_profiles(scheduler, workload, layout, result);
        return;
    }
    double max_obs = 0.0;
    double min_obs = INFINITY;
    size_t bottleneck = SIZE_MAX;
    size_t participants = 0U;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        const sulfur_scheduler_device_result *detail = &result->devices[i];
        if (!detail->participated) {
            continue;
        }
        const double observed = detail->upload_seconds + detail->compute_host_seconds +
                                detail->readback_seconds;
        if (observed > max_obs) {
            max_obs = observed;
            bottleneck = i;
        }
        if (observed < min_obs) {
            min_obs = observed;
        }
        ++participants;
    }
    const double imbalance = participants >= 2U && max_obs > 0.0
        ? (max_obs - min_obs) / max_obs : 0.0;
    if (participants >= 2U && imbalance > 0.10) {
        if (history->last_bottleneck == bottleneck) {
            ++history->imbalance_streak;
        } else {
            history->imbalance_streak = 1U;
            history->last_bottleneck = bottleneck;
        }
    } else {
        history->imbalance_streak = 0U;
        history->last_bottleneck = SIZE_MAX;
    }
    for (size_t i = 0U; i < scheduler->count; ++i) {
        const sulfur_scheduler_device_result *detail = &result->devices[i];
        if (!detail->participated) {
            continue;
        }
        sulfur_scheduler_device *device = &scheduler->devices[i];
        double bias = device_bias(device);
        const double observed = detail->upload_seconds + detail->compute_host_seconds +
                                detail->readback_seconds;
        const double predicted = workers[i].predicted_seconds;
        if (predicted > 0.0) {
            const double ratio = observed / predicted;
            if (history->imbalance_streak >= 2U && i == bottleneck && ratio > 1.05) {
                const double step = fmin(1.15, 1.0 + 0.25 * (ratio - 1.0));
                bias = fmin(2.0, bias * step);
            } else if (ratio < 0.90 && bias > 1.0) {
                bias = fmax(1.0, bias * (1.0 - 0.25 * (1.0 - ratio)));
            } else if (history->imbalance_streak == 0U) {
                bias = 0.9 * bias + 0.1;
            }
        }
        device->bias_scale = bias;
    }
    bool sustained_shift = false;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        if (workers[i].target != 0U) {
            const int32_t streak = scheduler->devices[i].shift_streak;
            sustained_shift |= streak >= 3 || streak <= -3;
        }
    }
    if (history->warm_runs == 0U || sustained_shift) {
        history->best_elapsed = result->execution_seconds;
        history->ema_elapsed = result->execution_seconds;
        history->regression_streak = 0U;
        history->revert_to_best = false;
        for (size_t i = 0U; i < scheduler->count; ++i) {
            const double share = (double)result->devices[i].completed_elements /
                                 (double)result->total_elements;
            history->best_shares[i] = share;
            history->last_shares[i] = share;
        }
        history->last_elapsed = result->execution_seconds;
        ++history->warm_runs;
        store_participating_profiles(scheduler, workload, layout, result);
        return;
    }
    double max_diff_from_best = 0.0;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        const double share = (double)result->devices[i].completed_elements /
                             (double)result->total_elements;
        const double diff = fabs(share - history->best_shares[i]);
        if (diff > max_diff_from_best) {
            max_diff_from_best = diff;
        }
    }
    const double clamped_elapsed = fmin(history->ema_elapsed * 1.30,
                                        fmax(history->ema_elapsed * 0.70,
                                             result->execution_seconds));
    history->ema_elapsed = 0.8 * history->ema_elapsed + 0.2 * clamped_elapsed;
    if (result->execution_seconds < history->best_elapsed) {
        history->best_elapsed = 0.5 * history->best_elapsed + 0.5 * result->execution_seconds;
        for (size_t i = 0U; i < scheduler->count; ++i) {
            history->best_shares[i] = (double)result->devices[i].completed_elements /
                                      (double)result->total_elements;
        }
        history->regression_streak = 0U;
    } else if (max_diff_from_best < 0.03) {
        const double bounded = fmin(result->execution_seconds, history->best_elapsed * 1.25);
        history->best_elapsed = 0.85 * history->best_elapsed + 0.15 * bounded;
        history->regression_streak = 0U;
    } else if (result->execution_seconds > history->best_elapsed * 1.08) {
        ++history->regression_streak;
        if (history->regression_streak >= 2U) {
            history->revert_to_best = true;
            history->regression_streak = 0U;
        }
    } else {
        history->regression_streak = 0U;
    }
    for (size_t i = 0U; i < scheduler->count; ++i) {
        history->last_shares[i] = (double)result->devices[i].completed_elements /
                                  (double)result->total_elements;
    }
    history->last_elapsed = result->execution_seconds;
    ++history->warm_runs;
    store_participating_profiles(scheduler, workload, layout, result);
}

void *sulfur_scheduler_worker_run(void *argument)
{
    sulfur_scheduler_worker *worker = argument;
    sulfur_scheduler_run *run = worker->run;
    const sulfur_scheduler_workload *workload = run->workload;
    sulfur_scheduler_device *device = &run->scheduler->devices[worker->index];
    sulfur_scheduler_device_result *detail = &run->result->devices[worker->index];
    const uint32_t push_size = workload->program->push_constant_size == 0U ? 1U :
                               workload->program->push_constant_size;
    const uint32_t binding_count = workload->binding_count == 0U ? 1U :
                                   workload->binding_count;
    if (device->push_capacity < push_size) {
        void *storage = realloc(device->push_storage, push_size);
        if (storage != NULL) {
            device->push_storage = storage;
            device->push_capacity = push_size;
        }
    }
    if (device->binding_capacity < binding_count) {
        sulfur_compute_buffer_binding *storage = realloc(device->binding_storage,
            (size_t)binding_count * sizeof(*storage));
        if (storage != NULL) {
            device->binding_storage = storage;
            device->binding_capacity = binding_count;
        }
    }
    if (device->push_capacity < push_size || device->binding_capacity < binding_count) {
        pthread_mutex_lock(run->mutex);
        run->error = SULFUR_STATUS_ALLOCATION_FAILED;
        (void)pthread_cond_broadcast(run->phase);
        pthread_mutex_unlock(run->mutex);
        return NULL;
    }
    void *push = device->push_storage;
    sulfur_compute_buffer_binding *bindings = device->binding_storage;
    memset(push, 0, push_size);
    memset(bindings, 0, (size_t)binding_count * sizeof(*bindings));
    for (;;) {
        pthread_mutex_lock(run->mutex);
        if (run->error != SULFUR_STATUS_SUCCESS ||
            (worker->reserved_count == 0U &&
             (run->exploring || run->next == workload->element_count))) {
            pthread_mutex_unlock(run->mutex);
            break;
        }
        uint64_t first;
        uint64_t count;
        if (worker->reserved_count != 0U) {
            first = worker->reserved_first;
            count = worker->reserved_count > worker->capacity
                ? worker->capacity : worker->reserved_count;
            worker->reserved_first += count;
            worker->reserved_count -= count;
        } else {
            first = run->next;
            count = workload->element_count - run->next;
            if (count > worker->capacity) {
                count = worker->capacity;
            }
            run->next += count;
            detail->assigned_elements += count;
        }
        pthread_mutex_unlock(run->mutex);
        sulfur_status status = scheduler_partition(worker, first, (uint32_t)count, push, bindings);
        if (status != SULFUR_STATUS_SUCCESS) {
            pthread_mutex_lock(run->mutex);
            ++run->result->failed_partitions;
            if (run->error == SULFUR_STATUS_SUCCESS) {
                run->error = status;
            }
            (void)pthread_cond_broadcast(run->phase);
            pthread_mutex_unlock(run->mutex);
            break;
        }
    }
    return NULL;
}

static void profile_store_by_id(sulfur_scheduler_device *device,
                                uint64_t program_id,
                                uint64_t profile_key, uint64_t layout)
{
    if (device == NULL || program_id == 0U || device->profile_samples == 0U) {
        return;
    }
    uint32_t index = SULFUR_SCHEDULER_PROFILE_MAX;
    for (uint32_t i = 0U; i < device->profile_count; ++i) {
        if (device->profiles[i].program_id == program_id &&
            device->profiles[i].profile_key == profile_key &&
            device->profiles[i].layout == layout) {
            index = i;
            break;
        }
    }
    if (index == SULFUR_SCHEDULER_PROFILE_MAX) {
        if (device->profile_count < SULFUR_SCHEDULER_PROFILE_MAX) {
            index = device->profile_count++;
        } else {
            index = device->profile_next++;
            if (device->profile_next >= SULFUR_SCHEDULER_PROFILE_MAX) {
                device->profile_next = 0U;
            }
        }
    }
    sulfur_scheduler_profile *profile = &device->profiles[index];
    *profile = (sulfur_scheduler_profile){
        .program_id = program_id,
        .profile_key = profile_key,
        .layout = layout,
        .element_count = device->previous_profile_elements,
        .samples = device->profile_samples,
        .fixed_seconds = device->fixed_seconds,
        .variable_seconds_per_element = device->variable_seconds_per_element,
        .seconds_per_element = device->seconds_per_element,
        .upload_fixed = device->upload_fixed,
        .upload_per_element = device->upload_per_element,
        .readback_fixed = device->readback_fixed,
        .readback_per_element = device->readback_per_element,
        .compute_per_element = device->compute_per_element,
        .submission_fixed = device->submission_fixed,
        .previous_upload = device->previous_upload,
        .previous_readback = device->previous_readback,
        .relative_variability = device->relative_variability,
        .bias_scale = device->bias_scale,
        .shift_streak = device->shift_streak,
    };
}

void sulfur_scheduler_profile_load(sulfur_scheduler_device *device,
                                   const sulfur_compute_program *program,
                                   uint64_t profile_key, uint64_t layout)
{
    if (device == NULL || program == NULL) {
        return;
    }
    const uint64_t pid = program->id;
    if (device->profile_program_id == pid &&
        device->profile_key == profile_key &&
        device->profile_layout == layout) {
        return;
    }
    if (device->profile_program_id != 0U && device->profile_samples != 0U) {
        profile_store_by_id(device, device->profile_program_id,
                            device->profile_key, device->profile_layout);
    }
    for (uint32_t i = 0U; i < device->profile_count; ++i) {
        const sulfur_scheduler_profile *profile = &device->profiles[i];
        if (profile->program_id == pid && profile->profile_key == profile_key &&
            profile->layout == layout) {
            device->profile_program_id = pid;
            device->profile_key = profile_key;
            device->profile_layout = layout;
            device->profile_samples = profile->samples;
            device->seconds_per_element = profile->seconds_per_element;
            device->fixed_seconds = profile->fixed_seconds;
            device->variable_seconds_per_element = profile->variable_seconds_per_element;
            device->upload_fixed = profile->upload_fixed;
            device->upload_per_element = profile->upload_per_element;
            device->readback_fixed = profile->readback_fixed;
            device->readback_per_element = profile->readback_per_element;
            device->compute_per_element = profile->compute_per_element;
            device->submission_fixed = profile->submission_fixed;
            device->previous_profile_elements = profile->element_count;
            device->previous_upload = profile->previous_upload;
            device->previous_readback = profile->previous_readback;
            device->relative_variability = profile->relative_variability;
            device->bias_scale = profile->bias_scale;
            device->shift_streak = profile->shift_streak;
            return;
        }
    }
    device->profile_program_id = pid;
    device->profile_key = profile_key;
    device->profile_layout = layout;
    device->seconds_per_element = 0.0;
    device->fixed_seconds = 0.0;
    device->variable_seconds_per_element = 0.0;
    device->upload_fixed = 0.0;
    device->upload_per_element = 0.0;
    device->readback_fixed = 0.0;
    device->readback_per_element = 0.0;
    device->compute_per_element = 0.0;
    device->submission_fixed = 0.0;
    device->previous_upload = 0.0;
    device->previous_readback = 0.0;
    device->previous_profile_elements = 0U;
    device->profile_samples = 0U;
    device->relative_variability = 0.0;
    device->bias_scale = 1.0;
    device->shift_streak = 0;
}

void sulfur_scheduler_profile_store(sulfur_scheduler_device *device,
                                    const sulfur_compute_program *program,
                                    uint64_t profile_key, uint64_t layout)
{
    if (device == NULL || program == NULL) {
        return;
    }
    profile_store_by_id(device, program->id, profile_key, layout);
}
