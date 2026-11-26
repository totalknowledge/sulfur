#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/geometry/collision_fp32.inc"
#include "src/math/geometry/collision_fp64.inc"

typedef struct collision_gpu_box_f32 {
    float min[4];
    float max[4];
} collision_gpu_box_f32;

typedef struct collision_gpu_box_f64 {
    double min[4];
    double max[4];
} collision_gpu_box_f64;

typedef struct collision_push {
    uint32_t box_count;
    uint32_t num_blocks;
    uint32_t pair_capacity;
    uint32_t mode;
} collision_push;

typedef struct sweep_box_f32 {
    float min_x;
    float max_x;
    float min_y;
    float max_y;
    float min_z;
    float max_z;
    uint32_t index;
} sweep_box_f32;

typedef struct sweep_box_f64 {
    double min_x;
    double max_x;
    double min_y;
    double max_y;
    double min_z;
    double max_z;
    uint32_t index;
} sweep_box_f64;

_Static_assert(sizeof(collision_gpu_box_f32) == 32U, "FP32 GPU box layout mismatch");
_Static_assert(sizeof(collision_gpu_box_f64) == 64U, "FP64 GPU box layout mismatch");
_Static_assert(sizeof(collision_push) == 16U, "Collision push constant layout mismatch");
_Static_assert(sizeof(sulfur_collision_pair) == 8U, "Collision pair layout mismatch");

static int compare_sweep_f32(const void *lhs, const void *rhs)
{
    const sweep_box_f32 *a = lhs;
    const sweep_box_f32 *b = rhs;
    if (a->min_x < b->min_x) {
        return -1;
    }
    if (a->min_x > b->min_x) {
        return 1;
    }
    if (a->index < b->index) {
        return -1;
    }
    if (a->index > b->index) {
        return 1;
    }
    return 0;
}

static int compare_sweep_f64(const void *lhs, const void *rhs)
{
    const sweep_box_f64 *a = lhs;
    const sweep_box_f64 *b = rhs;
    if (a->min_x < b->min_x) {
        return -1;
    }
    if (a->min_x > b->min_x) {
        return 1;
    }
    if (a->index < b->index) {
        return -1;
    }
    if (a->index > b->index) {
        return 1;
    }
    return 0;
}

static int compare_pairs(const void *lhs, const void *rhs)
{
    const sulfur_collision_pair *a = lhs;
    const sulfur_collision_pair *b = rhs;
    if (a->a != b->a) {
        return a->a < b->a ? -1 : 1;
    }
    if (a->b != b->b) {
        return a->b < b->b ? -1 : 1;
    }
    return 0;
}

static bool pair_buffer_append(sulfur_collision_pair *out, uint64_t out_capacity,
                               sulfur_collision_pair **spill, uint64_t *spill_capacity,
                               uint64_t *count, uint32_t i, uint32_t j)
{
    const sulfur_collision_pair pair = i < j ? (sulfur_collision_pair){i, j}
                                             : (sulfur_collision_pair){j, i};
    const uint64_t pos = *count;
    if (out == NULL || out_capacity == 0U) {
        *count = pos + 1U;
        return true;
    }
    if (*spill == NULL && pos < out_capacity) {
        out[pos] = pair;
        *count = pos + 1U;
        return true;
    }
    if (*spill == NULL) {
        uint64_t new_cap = out_capacity < 64U ? 128U : out_capacity * 2U;
        if (new_cap < pos + 1U || new_cap > SIZE_MAX / sizeof(**spill)) {
            new_cap = pos + 1U;
        }
        if (new_cap > SIZE_MAX / sizeof(**spill)) {
            return false;
        }
        sulfur_collision_pair *buf = malloc((size_t)(new_cap * sizeof(*buf)));
        if (buf == NULL) {
            return false;
        }
        memcpy(buf, out, (size_t)(pos * sizeof(*buf)));
        *spill = buf;
        *spill_capacity = new_cap;
    } else if (pos >= *spill_capacity) {
        uint64_t new_cap = *spill_capacity <= UINT64_MAX / 2U ? (*spill_capacity * 2U) : UINT64_MAX;
        if (new_cap < pos + 1U) {
            new_cap = pos + 1U;
        }
        if (new_cap > SIZE_MAX / sizeof(**spill)) {
            return false;
        }
        sulfur_collision_pair *buf = realloc(*spill, (size_t)(new_cap * sizeof(*buf)));
        if (buf == NULL) {
            return false;
        }
        *spill = buf;
        *spill_capacity = new_cap;
    }
    (*spill)[pos] = pair;
    *count = pos + 1U;
    return true;
}

static sulfur_status collision_native(bool wide, const void *boxes, uint32_t box_count,
                                      sulfur_collision_pair *pairs, uint64_t pair_capacity,
                                      uint64_t *pair_count_out)
{
    sulfur_collision_pair *spill = NULL;
    uint64_t spill_capacity = 0U;
    uint64_t total = 0U;
    if (wide) {
        sweep_box_f64 *sorted = malloc((size_t)box_count * sizeof(*sorted));
        if (sorted == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const sulfur_aabbd *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            sorted[i] = (sweep_box_f64){
                .min_x = src[i].min.x, .max_x = src[i].max.x,
                .min_y = src[i].min.y, .max_y = src[i].max.y,
                .min_z = src[i].min.z, .max_z = src[i].max.z,
                .index = i,
            };
        }
        qsort(sorted, box_count, sizeof(*sorted), compare_sweep_f64);
        for (uint32_t i = 0U; i < box_count; ++i) {
            const double max_x = sorted[i].max_x;
            const double min_y = sorted[i].min_y;
            const double max_y = sorted[i].max_y;
            const double min_z = sorted[i].min_z;
            const double max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = i + 1U; j < box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!pair_buffer_append(pairs, pair_capacity, &spill, &spill_capacity,
                                            &total, idx_i, sorted[j].index)) {
                        free(sorted);
                        free(spill);
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                }
            }
        }
        free(sorted);
    } else {
        sweep_box_f32 *sorted = malloc((size_t)box_count * sizeof(*sorted));
        if (sorted == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const sulfur_aabbf *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            sorted[i] = (sweep_box_f32){
                .min_x = src[i].min.x, .max_x = src[i].max.x,
                .min_y = src[i].min.y, .max_y = src[i].max.y,
                .min_z = src[i].min.z, .max_z = src[i].max.z,
                .index = i,
            };
        }
        qsort(sorted, box_count, sizeof(*sorted), compare_sweep_f32);
        for (uint32_t i = 0U; i < box_count; ++i) {
            const float max_x = sorted[i].max_x;
            const float min_y = sorted[i].min_y;
            const float max_y = sorted[i].max_y;
            const float min_z = sorted[i].min_z;
            const float max_z = sorted[i].max_z;
            const uint32_t idx_i = sorted[i].index;
            for (uint32_t j = i + 1U; j < box_count && sorted[j].min_x <= max_x; ++j) {
                if (min_y <= sorted[j].max_y && max_y >= sorted[j].min_y &&
                    min_z <= sorted[j].max_z && max_z >= sorted[j].min_z) {
                    if (!pair_buffer_append(pairs, pair_capacity, &spill, &spill_capacity,
                                            &total, idx_i, sorted[j].index)) {
                        free(sorted);
                        free(spill);
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                }
            }
        }
        free(sorted);
    }
    if (pairs != NULL && pair_capacity > 0U && total > 0U) {
        if (spill != NULL) {
            qsort(spill, (size_t)total, sizeof(*spill), compare_pairs);
            memcpy(pairs, spill, (size_t)(pair_capacity * sizeof(*pairs)));
        } else {
            qsort(pairs, (size_t)total, sizeof(*pairs), compare_pairs);
        }
    }
    free(spill);
    *pair_count_out = total;
    if (pairs != NULL && pair_capacity < total) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status collision_execute_resident(sulfur_math_context *context, bool wide,
                                                const void *boxes, uint32_t box_count,
                                                sulfur_collision_pair *pairs,
                                                uint64_t pair_capacity,
                                                uint64_t *pair_count_out,
                                                double work_ops, double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || box_count > 92682U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (context->scheduler == NULL) {
        const sulfur_status created = sulfur_scheduler_create(&context->scheduler);
        if (created == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
            created == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (created != SULFUR_STATUS_SUCCESS) {
            return created;
        }
    }
    const sulfur_compute_binding_desc descriptions[5] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    const uint32_t shared_bytes = wide ? (128U * 64U + 128U * 4U + 4U)
                                       : (128U * 32U + 128U * 4U + 4U);
    const sulfur_compute_program_desc program_desc = {
        .spirv = wide ? (const void *)sulfur_math_collision_fp64_spirv
                      : (const void *)sulfur_math_collision_fp32_spirv,
        .spirv_size = wide ? sizeof(sulfur_math_collision_fp64_spirv)
                           : sizeof(sulfur_math_collision_fp32_spirv),
        .entry_point = "main",
        .bindings = descriptions,
        .binding_count = 5U,
        .push_constant_size = sizeof(collision_push),
        .local_size = {128U, 1U, 1U},
        .shared_memory_bytes = shared_bytes,
        .required_features = {.float_64 = wide},
    };
    sulfur_compute_program *program = NULL;
    const sulfur_math_program_id prog_id = wide ? SULFUR_MATH_PROG_COLLISION_F64
                                                : SULFUR_MATH_PROG_COLLISION_F32;
    sulfur_status status = sulfur_math_get_program(context, prog_id, &program_desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const uint32_t num_blocks = (box_count - 1U) / 128U + 1U;
    const uint64_t gpu_box_size = wide ? sizeof(collision_gpu_box_f64)
                                       : sizeof(collision_gpu_box_f32);
    const uint64_t box_bytes = (uint64_t)box_count * gpu_box_size;
    const uint64_t count_bytes = (uint64_t)box_count * sizeof(uint32_t);
    const uint64_t offset_bytes = (uint64_t)box_count * sizeof(uint32_t);
    const uint64_t block_bytes = ((uint64_t)num_blocks + 1U) * sizeof(uint32_t);
    const uint64_t max_possible = (uint64_t)box_count * (uint64_t)(box_count - 1U) / 2U;
    const uint64_t effective_cap = pair_capacity < max_possible ? pair_capacity : max_possible;
    const uint64_t single_batch_limit = 128ULL * 1024ULL * 1024ULL;
    const uint64_t requested_pair_bytes = effective_cap * sizeof(sulfur_collision_pair);
    const bool try_single_batch = effective_cap > 0U && requested_pair_bytes <= single_batch_limit;
    uint64_t pair_buf_bytes = try_single_batch ? requested_pair_bytes
                                               : sizeof(sulfur_collision_pair);
    uint64_t largest = box_bytes;
    if (pair_buf_bytes > largest) {
        largest = pair_buf_bytes;
    }
    const uint64_t total_device_bytes = box_bytes + count_bytes + offset_bytes +
                                        block_bytes + pair_buf_bytes;
    const uint64_t profile_key = ((uint64_t)wide << 48U) ^ ((uint64_t)box_count << 12U) ^ 0x434F4C4CULL;

    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, (uint64_t)box_count, largest,
        total_device_bytes, 0U, try_single_batch ? 4U : 3U, false, 1U,
        &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    if (num_blocks > dinfo->limits.max_workgroup_count[0] ||
        box_bytes > dinfo->limits.max_storage_buffer_range ||
        count_bytes > dinfo->limits.max_storage_buffer_range ||
        block_bytes > dinfo->limits.max_storage_buffer_range) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool single_batch = try_single_batch &&
                              pair_buf_bytes <= dinfo->limits.max_storage_buffer_range;
    if (!single_batch) {
        pair_buf_bytes = sizeof(sulfur_collision_pair);
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipeline = NULL;
    status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, program, &pipeline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
    sulfur_buffer *buf_boxes = NULL;
    sulfur_buffer *buf_counts = NULL;
    sulfur_buffer *buf_offsets = NULL;
    sulfur_buffer *buf_blocks = NULL;
    sulfur_buffer *buf_pairs = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, box_bytes,
                                               &buf_boxes, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, count_bytes,
                                                   &buf_counts, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, offset_bytes,
                                                   &buf_offsets, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 3U, block_bytes,
                                                   &buf_blocks, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 4U, pair_buf_bytes,
                                                   &buf_pairs, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, box_bytes,
                                                   &buf_boxes, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, count_bytes,
                                                       &buf_counts, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, offset_bytes,
                                                       &buf_offsets, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 3U, block_bytes,
                                                       &buf_blocks, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 4U, pair_buf_bytes,
                                                       &buf_pairs, &allocs, &reuses);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }
    const double setup_seconds = sulfur_math_now() - setup_started;

    void *packed = malloc((size_t)box_bytes);
    if (packed == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (wide) {
        const sulfur_aabbd *src = boxes;
        collision_gpu_box_f64 *dst = packed;
        for (uint32_t i = 0U; i < box_count; ++i) {
            dst[i] = (collision_gpu_box_f64){
                .min = {src[i].min.x, src[i].min.y, src[i].min.z, 0.0},
                .max = {src[i].max.x, src[i].max.y, src[i].max.z, 0.0},
            };
        }
    } else {
        const sulfur_aabbf *src = boxes;
        collision_gpu_box_f32 *dst = packed;
        for (uint32_t i = 0U; i < box_count; ++i) {
            dst[i] = (collision_gpu_box_f32){
                .min = {src[i].min.x, src[i].min.y, src[i].min.z, 0.0f},
                .max = {src[i].max.x, src[i].max.y, src[i].max.z, 0.0f},
            };
        }
    }

    const double recurring_started = sulfur_math_now();
    double upload_seconds = 0.0;
    uint64_t upload_bytes = 0U;
    status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, packed, 0U,
                                              box_bytes, &upload_seconds, &upload_bytes);
    free(packed);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_compute_buffer_binding bindings[5] = {
        {.binding = 0U, .buffer = buf_boxes, .size = box_bytes},
        {.binding = 1U, .buffer = buf_counts, .size = count_bytes},
        {.binding = 2U, .buffer = buf_offsets, .size = offset_bytes},
        {.binding = 3U, .buffer = buf_blocks, .size = block_bytes},
        {.binding = 4U, .buffer = buf_pairs, .size = pair_buf_bytes},
    };
    const uint32_t emit_cap_u32 = single_batch ? (uint32_t)effective_cap : 0U;
    collision_push pushes[4] = {
        {.box_count = box_count, .num_blocks = num_blocks, .pair_capacity = emit_cap_u32, .mode = 0U},
        {.box_count = box_count, .num_blocks = num_blocks, .pair_capacity = emit_cap_u32, .mode = 1U},
        {.box_count = box_count, .num_blocks = num_blocks, .pair_capacity = emit_cap_u32, .mode = 2U},
        {.box_count = box_count, .num_blocks = num_blocks, .pair_capacity = emit_cap_u32, .mode = 3U},
    };
    const uint32_t stage_count = single_batch ? 4U : 3U;
    sulfur_compute_stage stages[4];
    for (uint32_t s = 0U; s < stage_count; ++s) {
        stages[s] = (sulfur_compute_stage){
            .pipeline = pipeline,
            .dispatch = {
                .bindings = bindings,
                .binding_count = 5U,
                .push_constants = &pushes[s],
                .push_constant_size = sizeof(collision_push),
                .workgroups = {s == 2U ? 1U : num_blocks, 1U, 1U},
            },
            .dependencies = s == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                    : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                                       SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
        };
    }

    const sulfur_compute_batch batch = {
        .stages = stages,
        .stage_count = stage_count,
        .measure_stages = false,
    };
    sulfur_compute_timing timing = {0};
    status = sulfur_compute_execute_batch(&batch, &timing);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 3U, block_bytes);
    if (single_batch) {
        sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 4U, pair_buf_bytes);
    }

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    uint32_t total_u32 = 0U;
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 3U, &total_u32,
                                                (uint64_t)num_blocks * sizeof(uint32_t),
                                                sizeof(uint32_t), &readback_seconds,
                                                &readback_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const uint64_t total = (uint64_t)total_u32;
    uint64_t submissions = 1U;
    uint64_t dispatches = stage_count;
    uint64_t barriers = timing.barrier_count;
    double compute_host_s = timing.complete_host_seconds;
    double compute_device_s = timing.device_time_available ? timing.device_seconds : 0.0;
    bool device_time_valid = timing.device_time_available;

    const uint64_t to_read = total < effective_cap ? total : effective_cap;
    if (to_read > 0U) {
        const uint64_t emit_bytes = to_read * sizeof(sulfur_collision_pair);
        if (!single_batch) {
            if (emit_bytes > dinfo->limits.max_storage_buffer_range) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 4U,
                                                       emit_bytes, &buf_pairs, &allocs, &reuses);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status == SULFUR_STATUS_ALLOCATION_FAILED
                    ? SULFUR_STATUS_UNSUPPORTED : status;
            }
            pair_buf_bytes = emit_bytes;
            const sulfur_compute_buffer_binding emit_bindings[5] = {
                {.binding = 0U, .buffer = buf_boxes, .size = box_bytes},
                {.binding = 1U, .buffer = buf_counts, .size = count_bytes},
                {.binding = 2U, .buffer = buf_offsets, .size = offset_bytes},
                {.binding = 3U, .buffer = buf_blocks, .size = block_bytes},
                {.binding = 4U, .buffer = buf_pairs, .size = emit_bytes},
            };
            collision_push emit_push = {
                .box_count = box_count,
                .num_blocks = num_blocks,
                .pair_capacity = (uint32_t)to_read,
                .mode = 3U,
            };
            const sulfur_compute_stage emit_stage = {
                .pipeline = pipeline,
                .dispatch = {
                    .bindings = emit_bindings,
                    .binding_count = 5U,
                    .push_constants = &emit_push,
                    .push_constant_size = sizeof(emit_push),
                    .workgroups = {num_blocks, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
            };
            const sulfur_compute_batch emit_batch = {
                .stages = &emit_stage,
                .stage_count = 1U,
                .measure_stages = false,
            };
            sulfur_compute_timing emit_timing = {0};
            status = sulfur_compute_execute_batch(&emit_batch, &emit_timing);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 4U, emit_bytes);
            ++submissions;
            ++dispatches;
            barriers += emit_timing.barrier_count;
            compute_host_s += emit_timing.complete_host_seconds;
            if (emit_timing.device_time_available) {
                compute_device_s += emit_timing.device_seconds;
            } else {
                device_time_valid = false;
            }
        }
        status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 4U, pairs, 0U,
                                                    emit_bytes, &readback_seconds,
                                                    &readback_bytes);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    if (context->scheduler->devices[dev_idx].buffer_count > 0U) {
        sulfur_scheduler_evict_idle(context->scheduler, dev_idx, true, false);
    }
    sulfur_memory_stats memory = {0};
    (void)sulfur_device_memory_stats(context->scheduler->devices[dev_idx].device, &memory);
    const double recurring_elapsed = sulfur_math_now() - recurring_started;
    const uint64_t staging_bytes =
        context->scheduler->devices[dev_idx].resident_staging_capacity * 2U;
    const uint64_t active_bytes = box_bytes + count_bytes + offset_bytes +
                                  block_bytes + pair_buf_bytes;

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = sulfur_math_now() - operation_started,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = compute_host_s,
        .compute_device_seconds = device_time_valid ? compute_device_s : 0.0,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = 1U,
        .participating_devices = 1U,
        .partitions = 1U,
        .scheduled_stages = dispatches,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = active_bytes,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = submissions,
        .dispatches = dispatches,
        .memory_barriers = barriers,
        .upload_bytes = upload_bytes,
        .readback_bytes = readback_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "%s", "batched-resident-collision");

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                      (uint64_t)box_count, upload_seconds, compute_host_s,
                                      compute_device_s, readback_seconds, device_time_valid);
    const double total_xfer = (double)(upload_bytes + readback_bytes);
    if (work_ops > 0.0 && total_xfer > 0.0 && isfinite(recurring_elapsed)) {
        sulfur_math_class_profile *profile =
            &context->profiles[SULFUR_MATH_CLASS_COLLISION][wide ? 1U : 0U];
        const double xfer_s = upload_seconds + readback_seconds;
        const double fixed_s = (device_time_valid && compute_host_s > compute_device_s)
            ? (compute_host_s - compute_device_s) : 0.0;
        const double comp_s = recurring_elapsed > (xfer_s + fixed_s)
            ? (recurring_elapsed - xfer_s - fixed_s) : 0.0;
        const double obs_op = comp_s / work_ops;
        const double obs_byte = xfer_s / total_xfer;
        if (profile->scheduled_samples == 0U) {
            profile->scheduled_fixed_seconds = fixed_s;
            profile->scheduled_seconds_per_op = obs_op;
            profile->scheduled_seconds_per_byte = obs_byte;
        } else {
            const double alpha = profile->scheduled_samples < 4U ? 0.35 : 0.15;
            profile->scheduled_fixed_seconds =
                (1.0 - alpha) * profile->scheduled_fixed_seconds + alpha * fixed_s;
            profile->scheduled_seconds_per_op =
                (1.0 - alpha) * profile->scheduled_seconds_per_op + alpha * obs_op;
            profile->scheduled_seconds_per_byte =
                (1.0 - alpha) * profile->scheduled_seconds_per_byte + alpha * obs_byte;
        }
        if (work_ops > profile->max_scheduled_work_ops) {
            profile->max_scheduled_work_ops = work_ops;
        }
        ++profile->scheduled_samples;
    }

    *pair_count_out = total;
    if (pairs != NULL && pair_capacity < total) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status collision_detect_batch(sulfur_math_context *context, bool wide,
                                            const void *boxes, uint32_t box_count,
                                            sulfur_collision_pair *pairs, uint64_t pair_capacity,
                                            uint64_t *pair_count_out)
{
    if (pair_count_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pair_count_out = 0U;
    if ((box_count > 0U && boxes == NULL) || (pair_capacity > 0U && pairs == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t box_size = wide ? sizeof(sulfur_aabbd) : sizeof(sulfur_aabbf);
    uint64_t box_bytes = 0U;
    uint64_t pair_bytes = 0U;
    if (!sulfur_math_mul_u64(box_count, box_size, &box_bytes) ||
        !sulfur_math_mul_u64(pair_capacity, sizeof(sulfur_collision_pair), &pair_bytes) ||
        box_bytes > SIZE_MAX || pair_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if ((box_bytes > 0U && pair_bytes > 0U &&
         sulfur_math_ranges_overlap(boxes, box_bytes, pairs, pair_bytes)) ||
        (box_bytes > 0U &&
         sulfur_math_ranges_overlap(boxes, box_bytes, pair_count_out, sizeof(*pair_count_out))) ||
        (pair_bytes > 0U &&
         sulfur_math_ranges_overlap(pairs, pair_bytes, pair_count_out, sizeof(*pair_count_out)))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (wide) {
        const sulfur_aabbd *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            if (!isfinite(src[i].min.x) || !isfinite(src[i].min.y) || !isfinite(src[i].min.z) ||
                !isfinite(src[i].max.x) || !isfinite(src[i].max.y) || !isfinite(src[i].max.z) ||
                src[i].min.x > src[i].max.x || src[i].min.y > src[i].max.y ||
                src[i].min.z > src[i].max.z) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    } else {
        const sulfur_aabbf *src = boxes;
        for (uint32_t i = 0U; i < box_count; ++i) {
            if (!isfinite(src[i].min.x) || !isfinite(src[i].min.y) || !isfinite(src[i].min.z) ||
                !isfinite(src[i].max.x) || !isfinite(src[i].max.y) || !isfinite(src[i].max.z) ||
                src[i].min.x > src[i].max.x || src[i].min.y > src[i].max.y ||
                src[i].min.z > src[i].max.z) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    if (box_count < 2U) {
        if (context != NULL) {
            sulfur_math_record_native(context, SULFUR_MATH_CLASS_COLLISION, wide, 0.0, 0U, 0.0);
        }
        return SULFUR_STATUS_SUCCESS;
    }

    const double operation_started = sulfur_math_now();
    const double pair_tests = (double)box_count * (double)(box_count - 1U) * 0.5;
    const double work_ops = pair_tests * 12.0;
    const uint64_t est_transfer = box_bytes + (uint64_t)box_count * 64U;
    if (context != NULL &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_COLLISION, wide,
                                    work_ops, est_transfer)) {
        const sulfur_status gpu_status = collision_execute_resident(
            context, wide, boxes, box_count, pairs, pair_capacity, pair_count_out,
            work_ops, operation_started);
        if (gpu_status != SULFUR_STATUS_UNSUPPORTED) {
            return gpu_status;
        }
    }

    const double native_started = sulfur_math_now();
    const sulfur_status status = collision_native(wide, boxes, box_count, pairs,
                                                  pair_capacity, pair_count_out);
    if (status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_INVALID_RANGE) {
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_COLLISION, wide, work_ops,
                                  est_transfer, sulfur_math_now() - native_started);
    }
    return status;
}

sulfur_status sulfur_aabb_detect_collisions_f32(sulfur_math_context *context,
                                                const sulfur_aabbf *boxes, uint32_t box_count,
                                                sulfur_collision_pair *pairs,
                                                uint64_t pair_capacity,
                                                uint64_t *pair_count_out)
{
    return collision_detect_batch(context, false, boxes, box_count, pairs,
                                  pair_capacity, pair_count_out);
}

sulfur_status sulfur_aabb_detect_collisions_f64(sulfur_math_context *context,
                                                const sulfur_aabbd *boxes, uint32_t box_count,
                                                sulfur_collision_pair *pairs,
                                                uint64_t pair_capacity,
                                                uint64_t *pair_count_out)
{
    return collision_detect_batch(context, true, boxes, box_count, pairs,
                                  pair_capacity, pair_count_out);
}
