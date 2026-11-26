#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/sort/bitonic_block_u32.inc"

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
    uint32_t *keys = malloc((size_t)bytes);
    if (keys == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        keys[i] = f32_to_sortable_u32(values[i]);
    }
    const sulfur_status status = radix_sort_u32(keys, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint64_t i = 0U; i < count; ++i) {
            values[i] = sortable_u32_to_f32(keys[i]);
        }
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, false,
                                  (double)count * log2((double)count), bytes * 2U,
                                  sulfur_math_now() - started);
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
    uint64_t *keys = malloc((size_t)bytes);
    if (keys == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        keys[i] = f64_to_sortable_u64(values[i]);
    }
    const sulfur_status status = radix_sort_u64(keys, count);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint64_t i = 0U; i < count; ++i) {
            values[i] = sortable_u64_to_f64(keys[i]);
        }
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, true,
                                  (double)count * log2((double)count), bytes * 2U,
                                  sulfur_math_now() - started);
    }
    free(keys);
    return status;
}
