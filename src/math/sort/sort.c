#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/sort/bitonic_block_u32.inc"
#include "src/math/sort/radix_u32.inc"
#include "src/math/sort/radix_u64.inc"

typedef struct radix_pair {
    uint32_t low;
    uint32_t high;
} radix_pair;

typedef struct radix_push {
    uint32_t count;
    uint32_t shift;
    uint32_t blocks;
    uint32_t phase;
} radix_push;

static sulfur_status radix_sort_device(sulfur_math_context *context, void *keys,
                                       uint64_t count, bool wide)
{
    if (context == NULL || context->scheduler_unavailable || count > UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t element_bytes = wide ? sizeof(radix_pair) : sizeof(uint32_t);
    const uint64_t data_bytes = count * element_bytes;
    const uint64_t blocks = (count - 1U) / 1024U + 1U;
    const uint64_t histogram_bytes = blocks * 16U * sizeof(uint32_t);
    if (data_bytes > SIZE_MAX || histogram_bytes > SIZE_MAX ||
        data_bytes > (UINT64_MAX - histogram_bytes * 2U) / 2U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_compute_binding_desc bindings[4] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
         .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
         .access = SULFUR_COMPUTE_READ_WRITE},
    };
    const sulfur_compute_program_desc description = {
        .spirv = wide ? (const void *)sulfur_math_radix_u64_spirv :
                        (const void *)sulfur_math_radix_u32_spirv,
        .spirv_size = wide ? sizeof(sulfur_math_radix_u64_spirv) :
                             sizeof(sulfur_math_radix_u32_spirv),
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = 4U,
        .push_constant_size = sizeof(radix_push),
        .local_size = {256U, 1U, 1U},
        .shared_memory_bytes = 16U * sizeof(uint32_t),
    };
    sulfur_compute_program *program = NULL;
    const sulfur_math_program_id id = wide ? SULFUR_MATH_PROG_RADIX_U64 :
                                           SULFUR_MATH_PROG_RADIX_U32;
    sulfur_status status = sulfur_math_get_program(context, id, &description, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (context->scheduler == NULL) {
        status = sulfur_scheduler_create(&context->scheduler);
        if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
            status == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_device *device = NULL;
    size_t device_index = SIZE_MAX;
    status = sulfur_scheduler_resident_device(context->scheduler, program,
                                             data_bytes > histogram_bytes ? data_bytes :
                                             histogram_bytes,
                                             data_bytes * 2U + histogram_bytes * 2U,
                                             &device, &device_index);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double setup_started = sulfur_math_now();
    if (context->sort_device != device) {
        for (size_t i = 0U; i < 4U; ++i) {
            sulfur_buffer_destroy(context->sort_buffers[i]);
            context->sort_buffers[i] = NULL;
        }
        for (size_t i = 0U; i < 2U; ++i) {
            if (context->sort_pipelines[i] != NULL) {
                (void)sulfur_compute_pipeline_destroy(context->sort_pipelines[i]);
                context->sort_pipelines[i] = NULL;
            }
        }
        context->sort_data_capacity = 0U;
        context->sort_histogram_capacity = 0U;
        context->sort_device = device;
    }
    const size_t pipeline_index = wide ? 1U : 0U;
    if (context->sort_pipelines[pipeline_index] == NULL) {
        status = sulfur_compute_prepare(program, device,
                                        &context->sort_pipelines[pipeline_index]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    bool allocated = false;
    if (context->sort_data_capacity < data_bytes ||
        context->sort_histogram_capacity < histogram_bytes) {
        for (size_t i = 0U; i < 4U; ++i) {
            sulfur_buffer_destroy(context->sort_buffers[i]);
            context->sort_buffers[i] = NULL;
        }
        context->sort_data_capacity = 0U;
        context->sort_histogram_capacity = 0U;
        for (size_t i = 0U; i < 4U; ++i) {
            const sulfur_buffer_desc buffer = {
                .size = i < 2U ? data_bytes : histogram_bytes,
                .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                         SULFUR_BUFFER_TRANSFER_DESTINATION,
                .preference = SULFUR_MEMORY_DEVICE,
            };
            status = sulfur_buffer_create(device, &buffer, &context->sort_buffers[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                for (size_t j = 0U; j < 4U; ++j) {
                    sulfur_buffer_destroy(context->sort_buffers[j]);
                    context->sort_buffers[j] = NULL;
                }
                return status == SULFUR_STATUS_ALLOCATION_FAILED ?
                       SULFUR_STATUS_UNSUPPORTED : status;
            }
        }
        context->sort_data_capacity = data_bytes;
        context->sort_histogram_capacity = histogram_bytes;
        allocated = true;
    }
    const double setup_seconds = sulfur_math_now() - setup_started;
    const double operation_started = sulfur_math_now();
    const double upload_started = sulfur_math_now();
    status = sulfur_buffer_write(context->sort_buffers[0], 0U, keys, data_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double upload_seconds = sulfur_math_now() - upload_started;
    sulfur_buffer *source = context->sort_buffers[0];
    sulfur_buffer *target = context->sort_buffers[1];
    double compute_host = 0.0;
    double compute_device = 0.0;
    for (uint32_t shift = 0U; shift < (wide ? 64U : 32U); shift += 4U) {
        for (uint32_t phase = 0U; phase < 3U; ++phase) {
            const sulfur_compute_buffer_binding buffer_bindings[4] = {
                {.binding = 0U, .buffer = source, .size = data_bytes},
                {.binding = 1U, .buffer = target, .size = data_bytes},
                {.binding = 2U, .buffer = context->sort_buffers[2],
                 .size = histogram_bytes},
                {.binding = 3U, .buffer = context->sort_buffers[3],
                 .size = histogram_bytes},
            };
            const radix_push push = {(uint32_t)count, shift, (uint32_t)blocks, phase};
            const sulfur_compute_dispatch dispatch = {
                .bindings = buffer_bindings,
                .binding_count = 4U,
                .push_constants = &push,
                .push_constant_size = sizeof(push),
                .workgroups = {phase == 1U ? 1U : (uint32_t)blocks, 1U, 1U},
            };
            sulfur_compute_timing timing = {0};
            status = sulfur_compute_execute(context->sort_pipelines[pipeline_index],
                                            &dispatch, &timing);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            compute_host += timing.complete_host_seconds;
            if (timing.device_time_available) {
                compute_device += timing.device_seconds;
            }
        }
        sulfur_buffer *swap = source;
        source = target;
        target = swap;
    }
    const double readback_started = sulfur_math_now();
    status = sulfur_buffer_read(source, 0U, keys, data_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double readback_seconds = sulfur_math_now() - readback_started;
    sulfur_memory_stats memory = {0};
    (void)sulfur_device_memory_stats(device, &memory);
    const double elapsed = sulfur_math_now() - operation_started;
    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = elapsed + setup_seconds,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = compute_host,
        .compute_device_seconds = compute_device,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = 1U,
        .participating_devices = 1U,
        .partitions = 1U,
        .scheduled_stages = (wide ? 16U : 8U) * 3U,
        .buffer_allocations = allocated ? 4U : 0U,
        .buffer_reuses = allocated ? 0U : 4U,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = memory.allocated_bytes,
    };
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_SORT][wide ? 1U : 0U];
    const double work_ops = (double)count * log2((double)count);
    const double observed = elapsed / work_ops;
    if (profile->scheduled_samples == 0U) {
        profile->scheduled_seconds_per_op = observed;
    } else {
        const double alpha = profile->scheduled_samples < 4U ? 0.35 : 0.15;
        profile->scheduled_seconds_per_op =
            (1.0 - alpha) * profile->scheduled_seconds_per_op + alpha * observed;
    }
    profile->scheduled_fixed_seconds = 0.0;
    profile->scheduled_seconds_per_byte = 0.0;
    ++profile->scheduled_samples;
    (void)device_index;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct sort_push {
    uint32_t count;
    uint32_t mode;
    uint32_t stage_k;
    uint32_t step_j;
} sort_push;

static sulfur_status sort_block_partition(void *user, uint64_t first, uint32_t count,
                                          void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)user;
    (void)first;
    if (size != sizeof(sort_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sort_push *p = push;
    p->count = count;
    p->mode = 0U;
    p->stage_k = 0U;
    p->step_j = 0U;
    workgroups[0] = (count - 1U) / 1024U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status radix_sort_u32(uint32_t *values, uint64_t count)
{
    if (count < 2U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *tmp = malloc((size_t)(count * sizeof(uint32_t)));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t *src = values;
    uint32_t *dst = tmp;
    for (uint32_t shift = 0U; shift < 32U; shift += 8U) {
        uint64_t hist[256] = {0};
        for (uint64_t i = 0U; i < count; ++i) {
            ++hist[(src[i] >> shift) & 0xFFU];
        }
        uint64_t sum = 0U;
        for (uint32_t b = 0U; b < 256U; ++b) {
            const uint64_t c = hist[b];
            hist[b] = sum;
            sum += c;
        }
        for (uint64_t i = 0U; i < count; ++i) {
            const uint32_t v = src[i];
            dst[hist[(v >> shift) & 0xFFU]++] = v;
        }
        uint32_t *swap = src;
        src = dst;
        dst = swap;
    }
    free(tmp);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status radix_sort_u64(uint64_t *values, uint64_t count)
{
    if (count < 2U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t *tmp = malloc((size_t)(count * sizeof(uint64_t)));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint64_t *src = values;
    uint64_t *dst = tmp;
    for (uint32_t shift = 0U; shift < 64U; shift += 8U) {
        uint64_t hist[256] = {0};
        for (uint64_t i = 0U; i < count; ++i) {
            ++hist[(src[i] >> shift) & 0xFFU];
        }
        uint64_t sum = 0U;
        for (uint32_t b = 0U; b < 256U; ++b) {
            const uint64_t c = hist[b];
            hist[b] = sum;
            sum += c;
        }
        for (uint64_t i = 0U; i < count; ++i) {
            const uint64_t v = src[i];
            dst[hist[(v >> shift) & 0xFFU]++] = v;
        }
        uint64_t *swap = src;
        src = dst;
        dst = swap;
    }
    free(tmp);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status merge_natural_runs_u32(uint32_t *values, uint64_t count)
{
    uint64_t *runs = malloc((size_t)((count / 2U + 3U) * sizeof(uint64_t)));
    if (runs == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint64_t run_count = 0U;
    runs[run_count++] = 0U;
    for (uint64_t i = 1U; i < count; ++i) {
        if (values[i] < values[i - 1U]) {
            runs[run_count++] = i;
        }
    }
    runs[run_count] = count;
    if (run_count <= 1U) {
        free(runs);
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *tmp = malloc((size_t)(count * sizeof(uint32_t)));
    if (tmp == NULL) {
        free(runs);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t *src = values;
    uint32_t *dst = tmp;
    while (run_count > 1U) {
        uint64_t next_runs = 0U;
        for (uint64_t r = 0U; r < run_count; r += 2U) {
            const uint64_t left = runs[r];
            if (r + 1U >= run_count) {
                const uint64_t end = runs[r + 1U];
                memcpy(&dst[left], &src[left], (size_t)((end - left) * sizeof(uint32_t)));
                runs[next_runs++] = left;
                break;
            }
            const uint64_t mid = runs[r + 1U];
            const uint64_t right = runs[r + 2U];
            uint64_t i = left;
            uint64_t j = mid;
            uint64_t k = left;
            while (i < mid && j < right) {
                if (src[i] <= src[j]) {
                    dst[k++] = src[i++];
                } else {
                    dst[k++] = src[j++];
                }
            }
            while (i < mid) {
                dst[k++] = src[i++];
            }
            while (j < right) {
                dst[k++] = src[j++];
            }
            runs[next_runs++] = left;
        }
        runs[next_runs] = count;
        run_count = next_runs;
        uint32_t *swap = src;
        src = dst;
        dst = swap;
    }
    if (src != values) {
        memcpy(values, src, (size_t)(count * sizeof(uint32_t)));
    }
    free(tmp);
    free(runs);
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t f32_to_sortable_u32(float v)
{
    uint32_t bits = 0U;
    memcpy(&bits, &v, sizeof(bits));
    const uint32_t mask = (bits & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U;
    return bits ^ mask;
}

static float sortable_u32_to_f32(uint32_t key)
{
    const uint32_t mask = (key & 0x80000000U) != 0U ? 0x80000000U : 0xFFFFFFFFU;
    const uint32_t bits = key ^ mask;
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static uint64_t f64_to_sortable_u64(double v)
{
    uint64_t bits = 0U;
    memcpy(&bits, &v, sizeof(bits));
    const uint64_t mask = (bits & 0x8000000000000000ULL) != 0U
        ? 0xFFFFFFFFFFFFFFFFULL : 0x8000000000000000ULL;
    return bits ^ mask;
}

static double sortable_u64_to_f64(uint64_t key)
{
    const uint64_t mask = (key & 0x8000000000000000ULL) != 0U
        ? 0x8000000000000000ULL : 0xFFFFFFFFFFFFFFFFULL;
    const uint64_t bits = key ^ mask;
    double v = 0.0;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

sulfur_status sulfur_sort_u32(sulfur_math_context *context, uint32_t *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double operation_started = sulfur_math_now();
    const double work_ops = (double)count * log2((double)count);
    const uint64_t xfer = bytes * 2U;

    if (context != NULL &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_SORT, false,
                                    work_ops, xfer)) {
        const sulfur_status accelerated = radix_sort_device(context, values, count, false);
        if (accelerated == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (accelerated != SULFUR_STATUS_UNSUPPORTED) {
            return accelerated;
        }
    }

    if (count <= UINT32_MAX &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_SORT, false, work_ops, xfer)) {
        const sulfur_compute_binding_desc descs[1] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
             .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = (const void *)sulfur_math_bitonic_block_u32_spirv,
            .spirv_size = sizeof(sulfur_math_bitonic_block_u32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 1U,
            .push_constant_size = sizeof(sort_push),
            .local_size = {256U, 1U, 1U},
            .shared_memory_bytes = 1024U * sizeof(uint32_t),
        };
        sulfur_compute_program *program = NULL;
        if (sulfur_math_get_program(context, SULFUR_MATH_PROG_SORT_U32, &prog_desc, &program) ==
            SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[1] = {
                {.binding = 0U, .input = values, .output = values,
                 .bytes_per_element = sizeof(uint32_t)},
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 1U,
                .partition = sort_block_partition,
                .profile_key = 1000U,
            };
            sulfur_math_begin_operation(context);
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_SORT, false, work_ops, xfer, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                const sulfur_status merged = merge_natural_runs_u32(values, count);
                sulfur_math_end_operation(context, operation_started);
                return merged;
            }
            sulfur_math_end_operation(context, operation_started);
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    const sulfur_status status = radix_sort_u32(values, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, false,
                                  work_ops, xfer, sulfur_math_now() - started);
    }
    return status;
}

sulfur_status sulfur_sort_u64(sulfur_math_context *context, uint64_t *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint64_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)count * log2((double)count);
    if (context != NULL && bytes <= UINT64_MAX / 2U &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_SORT, true,
                                    work_ops, bytes * 2U) &&
        count <= UINT32_MAX) {
        radix_pair *pairs = malloc((size_t)bytes);
        if (pairs == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint64_t i = 0U; i < count; ++i) {
            pairs[i] = (radix_pair){(uint32_t)values[i], (uint32_t)(values[i] >> 32U)};
        }
        const sulfur_status accelerated = radix_sort_device(context, pairs, count, true);
        if (accelerated == SULFUR_STATUS_SUCCESS) {
            for (uint64_t i = 0U; i < count; ++i) {
                values[i] = ((uint64_t)pairs[i].high << 32U) | pairs[i].low;
            }
        }
        free(pairs);
        if (accelerated == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (accelerated != SULFUR_STATUS_UNSUPPORTED) {
            return accelerated;
        }
    }
    const double started = sulfur_math_now();
    const sulfur_status status = radix_sort_u64(values, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, true,
                                  work_ops, bytes * 2U, sulfur_math_now() - started);
    }
    return status;
}

sulfur_status sulfur_sort_f32(sulfur_math_context *context, float *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        if (isnan(values[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (count == 1U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double operation_started = sulfur_math_now();
    uint32_t *keys = malloc((size_t)bytes);
    if (keys == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        keys[i] = f32_to_sortable_u32(values[i]);
    }
    const sulfur_status status = sulfur_sort_u32(context, keys, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint64_t i = 0U; i < count; ++i) {
            values[i] = sortable_u32_to_f32(keys[i]);
        }
        if (context != NULL) {
            context->last_diagnostics.elapsed_seconds = sulfur_math_now() - operation_started;
        }
    }
    free(keys);
    return status;
}

sulfur_status sulfur_sort_f64(sulfur_math_context *context, double *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        if (isnan(values[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (count == 1U) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint64_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double operation_started = sulfur_math_now();
    uint64_t *keys = malloc((size_t)bytes);
    if (keys == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        keys[i] = f64_to_sortable_u64(values[i]);
    }
    const sulfur_status status = sulfur_sort_u64(context, keys, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint64_t i = 0U; i < count; ++i) {
            values[i] = sortable_u64_to_f64(keys[i]);
        }
        if (context != NULL) {
            context->last_diagnostics.elapsed_seconds = sulfur_math_now() - operation_started;
        }
    }
    free(keys);
    return status;
}
