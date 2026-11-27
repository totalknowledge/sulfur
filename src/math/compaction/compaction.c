#include "sulfur/math/compaction.h"
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/compaction/compaction_i32.inc"
#include "src/math/compaction/compaction_u32.inc"
#include "src/math/compaction/compaction_i64.inc"
#include "src/math/compaction/compaction_u64.inc"
#include "src/math/compaction/compaction_f32.inc"
#include "src/math/compaction/compaction_f64.inc"

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define SULFUR_COMPACT_LITTLE_ENDIAN 1
#else
#define SULFUR_COMPACT_LITTLE_ENDIAN 0
#endif

typedef union compact_value {
    int32_t i32;
    uint32_t u32;
    int64_t i64;
    uint64_t u64;
    float f32;
    double f64;
} compact_value;

typedef struct compact_push_32 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    uint32_t thresh_a;
    uint32_t thresh_b;
} compact_push_32;

typedef struct compact_push_64 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    uint32_t thresh_a_lo;
    uint32_t thresh_a_hi;
    uint32_t thresh_b_lo;
    uint32_t thresh_b_hi;
} compact_push_64;

typedef struct compact_push_f64 {
    uint32_t count;
    uint32_t blocks;
    uint32_t mode;
    uint32_t op;
    uint32_t out_capacity;
    uint32_t pad0;
    double thresh_a;
    double thresh_b;
} compact_push_f64;

static_assert(sizeof(compact_push_32) == 32U, "compact_push_32 size");
static_assert(sizeof(compact_push_64) == 40U, "compact_push_64 size");
static_assert(sizeof(compact_push_f64) == 40U, "compact_push_f64 size");
static_assert(offsetof(compact_push_f64, thresh_a) == 24U, "compact_push_f64 thresh_a offset");

typedef union compact_push_storage {
    compact_push_32 p32;
    compact_push_64 p64;
    compact_push_f64 pf64;
} compact_push_storage;

enum {
    COMPACT_MODE_PREDICATE = 0U,
    COMPACT_MODE_SCAN_BLOCKS = 1U,
    COMPACT_MODE_SCAN_ADD = 2U,
    COMPACT_MODE_SCATTER = 3U,
    COMPACT_MAX_DEVICES = 4U,
    COMPACT_MAX_STAGES = 8U,
};

static uint64_t compact_elem_size(sulfur_math_type type)
{
    switch (type) {
        case SULFUR_MATH_I32:
        case SULFUR_MATH_U32:
        case SULFUR_MATH_F32:
            return 4U;
        case SULFUR_MATH_I64:
        case SULFUR_MATH_U64:
        case SULFUR_MATH_F64:
            return 8U;
        default:
            return 0U;
    }
}

static bool compute_dispatch_2d(uint64_t groups, uint32_t max_x, uint32_t max_y,
                                uint32_t out_wg[3])
{
    if (groups == 0U || max_x == 0U || max_y == 0U) {
        return false;
    }
    const uint64_t gx = groups > max_x ? max_x : groups;
    const uint64_t gy = (groups - 1U) / gx + 1U;
    if (gy > max_y) {
        return false;
    }
    out_wg[0] = (uint32_t)gx;
    out_wg[1] = (uint32_t)gy;
    out_wg[2] = 1U;
    return true;
}

static void fill_compact_push(sulfur_math_type type, uint32_t count, uint32_t blocks,
                              uint32_t mode, sulfur_compact_op op, uint32_t out_cap,
                              compact_value thresh_a, compact_value thresh_b,
                              compact_push_storage *out, uint32_t *size_out)
{
    memset(out, 0, sizeof(*out));
    if (type == SULFUR_MATH_I32 || type == SULFUR_MATH_U32 || type == SULFUR_MATH_F32) {
        out->p32.count = count;
        out->p32.blocks = blocks;
        out->p32.mode = mode;
        out->p32.op = (uint32_t)op;
        out->p32.out_capacity = out_cap;
        if (type == SULFUR_MATH_I32) {
            memcpy(&out->p32.thresh_a, &thresh_a.i32, sizeof(uint32_t));
            memcpy(&out->p32.thresh_b, &thresh_b.i32, sizeof(uint32_t));
        } else if (type == SULFUR_MATH_U32) {
            out->p32.thresh_a = thresh_a.u32;
            out->p32.thresh_b = thresh_b.u32;
        } else {
            memcpy(&out->p32.thresh_a, &thresh_a.f32, sizeof(uint32_t));
            memcpy(&out->p32.thresh_b, &thresh_b.f32, sizeof(uint32_t));
        }
        *size_out = (uint32_t)sizeof(compact_push_32);
    } else if (type == SULFUR_MATH_F64) {
        out->pf64.count = count;
        out->pf64.blocks = blocks;
        out->pf64.mode = mode;
        out->pf64.op = (uint32_t)op;
        out->pf64.out_capacity = out_cap;
        out->pf64.thresh_a = thresh_a.f64;
        out->pf64.thresh_b = thresh_b.f64;
        *size_out = (uint32_t)sizeof(compact_push_f64);
    } else {
        uint64_t a_bits = 0U;
        uint64_t b_bits = 0U;
        if (type == SULFUR_MATH_I64) {
            memcpy(&a_bits, &thresh_a.i64, sizeof(a_bits));
            memcpy(&b_bits, &thresh_b.i64, sizeof(b_bits));
        } else {
            a_bits = thresh_a.u64;
            b_bits = thresh_b.u64;
        }
        out->p64.count = count;
        out->p64.blocks = blocks;
        out->p64.mode = mode;
        out->p64.op = (uint32_t)op;
        out->p64.out_capacity = out_cap;
        out->p64.thresh_a_lo = (uint32_t)a_bits;
        out->p64.thresh_a_hi = (uint32_t)(a_bits >> 32U);
        out->p64.thresh_b_lo = (uint32_t)b_bits;
        out->p64.thresh_b_hi = (uint32_t)(b_bits >> 32U);
        *size_out = (uint32_t)sizeof(compact_push_64);
    }
}

typedef struct compact_device_plan {
    size_t dev_index;
    uint64_t slice_first;
    uint64_t slice_count;
    uint64_t slice_out_cap;
    uint64_t blocks;
    uint64_t g0;
    uint64_t g1;
    uint64_t in_bytes;
    uint64_t out_alloc_bytes;
    uint64_t flags_bytes;
    uint64_t offsets_bytes;
    uint64_t sums0_bytes;
    uint64_t sums1_bytes;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer *bufs[7];
    sulfur_compute_stage stages[COMPACT_MAX_STAGES];
    compact_push_storage pushes[COMPACT_MAX_STAGES];
    sulfur_compute_buffer_binding bindings[COMPACT_MAX_STAGES][5];
    uint32_t stage_count;
    uint32_t selected;
} compact_device_plan;

static void append_compact_stage(compact_device_plan *plan, sulfur_math_type type,
                                 uint32_t count, uint32_t blocks, uint32_t mode,
                                 sulfur_compact_op op, uint32_t out_cap,
                                 compact_value thresh_a, compact_value thresh_b,
                                 sulfur_buffer *b3, uint64_t s3,
                                 sulfur_buffer *b4, uint64_t s4,
                                 const uint32_t wg[3])
{
    const uint32_t idx = plan->stage_count++;
    uint32_t push_size = 0U;
    fill_compact_push(type, count, blocks, mode, op, out_cap, thresh_a, thresh_b,
                      &plan->pushes[idx], &push_size);
    plan->bindings[idx][0] = (sulfur_compute_buffer_binding){
        .binding = 0U, .buffer = plan->bufs[0], .size = plan->in_bytes,
    };
    plan->bindings[idx][1] = (sulfur_compute_buffer_binding){
        .binding = 1U, .buffer = plan->bufs[1], .size = plan->out_alloc_bytes,
    };
    plan->bindings[idx][2] = (sulfur_compute_buffer_binding){
        .binding = 2U, .buffer = plan->bufs[2], .size = plan->flags_bytes,
    };
    plan->bindings[idx][3] = (sulfur_compute_buffer_binding){
        .binding = 3U, .buffer = b3, .size = s3,
    };
    plan->bindings[idx][4] = (sulfur_compute_buffer_binding){
        .binding = 4U, .buffer = b4, .size = s4,
    };
    plan->stages[idx] = (sulfur_compute_stage){
        .pipeline = plan->pipeline,
        .dispatch = {
            .bindings = plan->bindings[idx],
            .binding_count = 5U,
            .push_constants = &plan->pushes[idx],
            .push_constant_size = push_size,
            .workgroups = {wg[0], wg[1], wg[2]},
        },
        .dependencies = idx == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                  : SULFUR_COMPUTE_DEPENDENCY_ALL,
    };
}

static void record_compact_profile(sulfur_math_context *context, bool fp64,
                                   double work_ops, uint64_t xfer_bytes,
                                   double elapsed_s, double upload_s, double readback_s,
                                   double compute_host_s, double compute_dev_s,
                                   bool has_dev_time)
{
    if (context == NULL || !(work_ops > 0.0) || !(elapsed_s > 0.0)) {
        return;
    }
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_COMPACTION][fp64 ? 1U : 0U];
    const double xfer_s = upload_s + readback_s;
    const double fixed_s = (has_dev_time && compute_host_s > compute_dev_s)
        ? (compute_host_s - compute_dev_s) : 0.0;
    const double comp_s = elapsed_s > (xfer_s + fixed_s) ? (elapsed_s - xfer_s - fixed_s) : 0.0;
    const double obs_op = comp_s / work_ops;
    const double obs_byte = xfer_bytes > 0U ? (xfer_s / (double)xfer_bytes) : 0.0;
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

static sulfur_status compact_execute_gpu(sulfur_math_context *context, sulfur_math_type type,
                                         const void *in, uint64_t count, sulfur_compact_op op,
                                         compact_value thresh_a, compact_value thresh_b,
                                         void *out, uint64_t out_capacity, uint64_t *out_count,
                                         double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t esz = compact_elem_size(type);
    const bool is_f64 = (type == SULFUR_MATH_F64);
    const bool is_int64 = (type == SULFUR_MATH_I64 || type == SULFUR_MATH_U64);
    if (context->scheduler == NULL) {
        const sulfur_status st = sulfur_scheduler_create(&context->scheduler);
        if (st == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
            st == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
    }

    const void *spirv = NULL;
    size_t spirv_size = 0U;
    sulfur_math_program_id prog_id = SULFUR_MATH_PROG_COMPACT_I32;
    uint32_t push_size = (uint32_t)sizeof(compact_push_32);
    switch (type) {
        case SULFUR_MATH_I32:
            spirv = sulfur_math_compaction_i32_spirv;
            spirv_size = sizeof(sulfur_math_compaction_i32_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_I32;
            push_size = (uint32_t)sizeof(compact_push_32);
            break;
        case SULFUR_MATH_U32:
            spirv = sulfur_math_compaction_u32_spirv;
            spirv_size = sizeof(sulfur_math_compaction_u32_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_U32;
            push_size = (uint32_t)sizeof(compact_push_32);
            break;
        case SULFUR_MATH_I64:
            spirv = sulfur_math_compaction_i64_spirv;
            spirv_size = sizeof(sulfur_math_compaction_i64_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_I64;
            push_size = (uint32_t)sizeof(compact_push_64);
            break;
        case SULFUR_MATH_U64:
            spirv = sulfur_math_compaction_u64_spirv;
            spirv_size = sizeof(sulfur_math_compaction_u64_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_U64;
            push_size = (uint32_t)sizeof(compact_push_64);
            break;
        case SULFUR_MATH_F32:
            spirv = sulfur_math_compaction_f32_spirv;
            spirv_size = sizeof(sulfur_math_compaction_f32_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_F32;
            push_size = (uint32_t)sizeof(compact_push_32);
            break;
        case SULFUR_MATH_F64:
            spirv = sulfur_math_compaction_f64_spirv;
            spirv_size = sizeof(sulfur_math_compaction_f64_spirv);
            prog_id = SULFUR_MATH_PROG_COMPACT_F64;
            push_size = (uint32_t)sizeof(compact_push_f64);
            break;
        default:
            return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const sulfur_compute_binding_desc bindings[5] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
    };
    const uint32_t shared_mem = (uint32_t)(1024U * sizeof(uint32_t) + 256U * sizeof(uint32_t) +
                                           32U * sizeof(uint32_t));
    const sulfur_compute_program_desc prog_desc = {
        .spirv = spirv,
        .spirv_size = spirv_size,
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = 5U,
        .push_constant_size = push_size,
        .local_size = {256U, 1U, 1U},
        .shared_memory_bytes = shared_mem,
        .required_features = {.float_64 = is_f64},
    };
    sulfur_compute_program *program = NULL;
    sulfur_status status = sulfur_math_get_program(context, prog_id, &prog_desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const uint64_t total_in_bytes = count * esz;
    const uint64_t total_out_cap = (out != NULL && out_capacity > 0U)
        ? (out_capacity < count ? out_capacity : count) : 0U;
    const uint64_t est_out_bytes = total_out_cap > 0U ? total_out_cap * esz : esz;
    const uint64_t est_blocks = (count - 1U) / 1024U + 1U;
    const uint64_t est_flags_bytes = est_blocks * 32U * sizeof(uint32_t);
    const uint64_t est_total_bytes = total_in_bytes + est_out_bytes + est_flags_bytes +
                                     est_blocks * sizeof(uint32_t) + 8192U;
    const uint64_t profile_key = ((uint64_t)type << 48U) ^ (1200ULL << 32U);

    size_t dev_indices[COMPACT_MAX_DEVICES] = {0};
    double dev_shares[COMPACT_MAX_DEVICES] = {0.0};
    size_t dev_count = 0U;
    status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, count, total_in_bytes, est_total_bytes,
        0U, 1U, count >= 4096U, COMPACT_MAX_DEVICES, dev_indices, dev_shares, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    compact_device_plan plans[COMPACT_MAX_DEVICES];
    memset(plans, 0, sizeof(plans));

    uint64_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        plans[i].dev_index = dev_indices[i];
        plans[i].slice_first = assigned;
        if (i + 1U == dev_count) {
            plans[i].slice_count = count - assigned;
        } else {
            uint64_t c = (uint64_t)llround((double)count * dev_shares[i]);
            if (c == 0U) {
                c = 1U;
            }
            if (assigned + c >= count) {
                c = count - assigned - (dev_count - 1U - i);
            }
            plans[i].slice_count = c;
        }
        assigned += plans[i].slice_count;

        if (plans[i].slice_count == 0U || plans[i].slice_count > UINT32_MAX) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        plans[i].blocks = (plans[i].slice_count - 1U) / 1024U + 1U;
        plans[i].g0 = (plans[i].blocks - 1U) / 1024U + 1U;
        plans[i].g1 = plans[i].g0 > 1U ? ((plans[i].g0 - 1U) / 1024U + 1U) : 1U;
        if (plans[i].g1 > 1024U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        plans[i].slice_out_cap = (out != NULL && out_capacity > 0U)
            ? (out_capacity < plans[i].slice_count ? out_capacity : plans[i].slice_count)
            : 0U;
        plans[i].in_bytes = plans[i].slice_count * esz;
        plans[i].out_alloc_bytes = plans[i].slice_out_cap > 0U
            ? plans[i].slice_out_cap * esz : esz;
        plans[i].flags_bytes = plans[i].blocks * 32U * sizeof(uint32_t);
        plans[i].offsets_bytes = plans[i].blocks * sizeof(uint32_t);
        plans[i].sums0_bytes = plans[i].g0 * sizeof(uint32_t);
        plans[i].sums1_bytes = plans[i].g1 * sizeof(uint32_t);

        const sulfur_device_info *dinfo = &context->scheduler->devices[dev_indices[i]].info;
        const uint64_t max_range = dinfo->limits.max_storage_buffer_range;
        if (plans[i].in_bytes > max_range || plans[i].out_alloc_bytes > max_range ||
            plans[i].flags_bytes > max_range || plans[i].offsets_bytes > max_range) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }

    const double setup_started = sulfur_math_now();
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    uint64_t active_bytes = 0U;
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = plans[i].dev_index;
        sulfur_scheduler_resident_begin(context->scheduler, d);
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program,
                                                    &plans[i].pipeline);
        const uint64_t slot_sizes[7] = {
            plans[i].in_bytes,
            plans[i].out_alloc_bytes,
            plans[i].flags_bytes,
            plans[i].offsets_bytes,
            plans[i].sums0_bytes,
            plans[i].sums1_bytes,
            sizeof(uint32_t),
        };
        for (uint32_t s = 0U; s < 7U && status == SULFUR_STATUS_SUCCESS; ++s) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, s, slot_sizes[s],
                                                       &plans[i].bufs[s], &allocs, &reuses);
            active_bytes += slot_sizes[s];
        }
    }
    const double setup_s = sulfur_math_now() - setup_started;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    void *packed_in = NULL;
    void *packed_out = NULL;
    const void *upload_src = in;
#if !SULFUR_COMPACT_LITTLE_ENDIAN
    if (is_int64) {
        packed_in = malloc((size_t)total_in_bytes);
        if (packed_in == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const uint64_t *src64 = in;
        uint32_t *dst32 = packed_in;
        for (uint64_t k = 0U; k < count; ++k) {
            dst32[k * 2U + 0U] = (uint32_t)src64[k];
            dst32[k * 2U + 1U] = (uint32_t)(src64[k] >> 32U);
        }
        upload_src = packed_in;
    }
#else
    (void)is_int64;
#endif

    const double run_started = sulfur_math_now();
    double upload_s = 0.0;
    double readback_s = 0.0;
    uint64_t up_bytes = 0U;
    uint64_t dn_bytes = 0U;

    /* Upload all device slices before any output write so out == in is always safe. */
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const void *slice_ptr = (const char *)upload_src + (size_t)(plans[i].slice_first * esz);
        status = sulfur_scheduler_resident_upload(context->scheduler, plans[i].dev_index, 0U,
                                                  slice_ptr, 0U, plans[i].in_bytes,
                                                  &upload_s, &up_bytes);
    }
    free(packed_in);
    packed_in = NULL;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    uint64_t total_dispatches = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        const sulfur_device_info *dinfo = &context->scheduler->devices[plans[i].dev_index].info;
        const uint32_t max_x = dinfo->limits.max_workgroup_count[0];
        const uint32_t max_y = dinfo->limits.max_workgroup_count[1];
        uint32_t wg_blocks[3] = {1U, 1U, 1U};
        uint32_t wg_g0[3] = {1U, 1U, 1U};
        uint32_t wg_g1[3] = {1U, 1U, 1U};
        const uint32_t wg_one[3] = {1U, 1U, 1U};
        if (!compute_dispatch_2d(plans[i].blocks, max_x, max_y, wg_blocks) ||
            !compute_dispatch_2d(plans[i].g0, max_x, max_y, wg_g0) ||
            !compute_dispatch_2d(plans[i].g1, max_x, max_y, wg_g1)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const uint32_t sc = (uint32_t)plans[i].slice_count;
        const uint32_t nb = (uint32_t)plans[i].blocks;
        const uint32_t g0 = (uint32_t)plans[i].g0;
        const uint32_t g1 = (uint32_t)plans[i].g1;
        const uint32_t ocap = (uint32_t)plans[i].slice_out_cap;

        /* Mode 0: predicate evaluation -> packed flags + per-workgroup counts in bufs[3] */
        append_compact_stage(&plans[i], type, sc, nb, COMPACT_MODE_PREDICATE, op, ocap,
                             thresh_a, thresh_b,
                             plans[i].bufs[3], plans[i].offsets_bytes,
                             plans[i].bufs[6], sizeof(uint32_t), wg_blocks);

        /* Mode 1/2: hierarchical exclusive prefix scan; final total always lands in bufs[6][0] */
        if (g0 == 1U) {
            append_compact_stage(&plans[i], type, nb, 1U, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[6], sizeof(uint32_t), wg_one);
        } else if (g1 == 1U) {
            append_compact_stage(&plans[i], type, nb, g0, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[4], plans[i].sums0_bytes, wg_g0);
            append_compact_stage(&plans[i], type, g0, 1U, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[4], plans[i].sums0_bytes,
                                 plans[i].bufs[6], sizeof(uint32_t), wg_one);
            append_compact_stage(&plans[i], type, nb, g0, COMPACT_MODE_SCAN_ADD, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[4], plans[i].sums0_bytes, wg_g0);
        } else {
            append_compact_stage(&plans[i], type, nb, g0, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[4], plans[i].sums0_bytes, wg_g0);
            append_compact_stage(&plans[i], type, g0, g1, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[4], plans[i].sums0_bytes,
                                 plans[i].bufs[5], plans[i].sums1_bytes, wg_g1);
            append_compact_stage(&plans[i], type, g1, 1U, COMPACT_MODE_SCAN_BLOCKS, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[5], plans[i].sums1_bytes,
                                 plans[i].bufs[6], sizeof(uint32_t), wg_one);
            append_compact_stage(&plans[i], type, g0, g1, COMPACT_MODE_SCAN_ADD, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[4], plans[i].sums0_bytes,
                                 plans[i].bufs[5], plans[i].sums1_bytes, wg_g1);
            append_compact_stage(&plans[i], type, nb, g0, COMPACT_MODE_SCAN_ADD, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[4], plans[i].sums0_bytes, wg_g0);
        }

        /* Mode 3: workgroup-local exclusive scan of flags + ordered scatter */
        if (ocap > 0U) {
            append_compact_stage(&plans[i], type, sc, nb, COMPACT_MODE_SCATTER, op, ocap,
                                 thresh_a, thresh_b,
                                 plans[i].bufs[3], plans[i].offsets_bytes,
                                 plans[i].bufs[6], sizeof(uint32_t), wg_blocks);
        }
        total_dispatches += plans[i].stage_count;
    }

    double compute_host_s = 0.0;
    double compute_dev_s = 0.0;
    uint64_t total_barriers = 0U;
    bool has_dev_time = true;

    if (dev_count == 1U) {
        const sulfur_compute_batch batch = {
            .stages = plans[0].stages,
            .stage_count = plans[0].stage_count,
            .measure_stages = false,
        };
        sulfur_compute_timing timing = {0};
        status = sulfur_compute_execute_batch(&batch, &timing);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        compute_host_s = timing.complete_host_seconds;
        compute_dev_s = timing.device_time_available ? timing.device_seconds : 0.0;
        has_dev_time = timing.device_time_available;
        total_barriers = timing.barrier_count;
    } else {
        sulfur_compute_execution *execs[COMPACT_MAX_DEVICES] = {NULL};
        const double submit_started = sulfur_math_now();
        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_compute_batch batch = {
                .stages = plans[i].stages,
                .stage_count = plans[i].stage_count,
                .measure_stages = false,
            };
            status = sulfur_compute_submit_batch(&batch, &execs[i]);
        }
        for (size_t i = 0U; i < dev_count; ++i) {
            if (execs[i] != NULL) {
                sulfur_compute_timing timing = {0};
                const sulfur_status w = sulfur_compute_wait(execs[i], &timing);
                (void)sulfur_compute_execution_destroy(execs[i]);
                if (status == SULFUR_STATUS_SUCCESS && w != SULFUR_STATUS_SUCCESS) {
                    status = w;
                }
                if (w == SULFUR_STATUS_SUCCESS) {
                    if (timing.device_time_available) {
                        if (timing.device_seconds > compute_dev_s) {
                            compute_dev_s = timing.device_seconds;
                        }
                    } else {
                        has_dev_time = false;
                    }
                    total_barriers += timing.barrier_count;
                }
            }
        }
        compute_host_s = sulfur_math_now() - submit_started;
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    uint64_t total_selected = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        sulfur_scheduler_resident_mark_written(context->scheduler, plans[i].dev_index, 6U,
                                               sizeof(uint32_t));
        status = sulfur_scheduler_resident_readback(context->scheduler, plans[i].dev_index, 6U,
                                                    &plans[i].selected, 0U, sizeof(uint32_t),
                                                    &readback_s, &dn_bytes);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        total_selected += (uint64_t)plans[i].selected;
    }

    const uint64_t to_write = (out != NULL && out_capacity > 0U)
        ? (total_selected < out_capacity ? total_selected : out_capacity)
        : 0U;

    if (to_write > 0U) {
        void *readback_dst = out;
#if !SULFUR_COMPACT_LITTLE_ENDIAN
        if (is_int64) {
            packed_out = malloc((size_t)(to_write * esz));
            if (packed_out == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            readback_dst = packed_out;
        }
#endif
        uint64_t written = 0U;
        for (size_t i = 0U; i < dev_count && written < to_write; ++i) {
            uint64_t slice_copy = plans[i].selected;
            if (slice_copy > to_write - written) {
                slice_copy = to_write - written;
            }
            if (slice_copy == 0U) {
                continue;
            }
            const uint64_t copy_bytes = slice_copy * esz;
            sulfur_scheduler_resident_mark_written(context->scheduler, plans[i].dev_index, 1U,
                                                   copy_bytes);
            status = sulfur_scheduler_resident_readback(
                context->scheduler, plans[i].dev_index, 1U,
                (char *)readback_dst + (size_t)(written * esz), 0U, copy_bytes,
                &readback_s, &dn_bytes);
            if (status != SULFUR_STATUS_SUCCESS) {
                free(packed_out);
                return status;
            }
            written += slice_copy;
        }
#if !SULFUR_COMPACT_LITTLE_ENDIAN
        if (packed_out != NULL) {
            const uint32_t *src32 = packed_out;
            uint64_t *dst64 = out;
            for (uint64_t k = 0U; k < to_write; ++k) {
                dst64[k] = ((uint64_t)src32[k * 2U + 1U] << 32U) | src32[k * 2U + 0U];
            }
            free(packed_out);
            packed_out = NULL;
        }
#endif
    }

    *out_count = total_selected;

    const double total_elapsed = sulfur_math_now() - operation_started;
    const double recurring_s = sulfur_math_now() - run_started;
    uint64_t peak_mem = 0U;
    uint64_t retained_mem = 0U;
    uint64_t stg_bytes = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        sulfur_memory_stats mem = {0};
        (void)sulfur_device_memory_stats(
            context->scheduler->devices[plans[i].dev_index].device, &mem);
        peak_mem += mem.peak_allocated_bytes;
        retained_mem += mem.allocated_bytes;
        stg_bytes += context->scheduler->devices[plans[i].dev_index].resident_staging_capacity * 2U;
        sulfur_scheduler_resident_observe(context->scheduler, plans[i].dev_index, program,
                                          profile_key, plans[i].slice_count,
                                          upload_s / (double)dev_count,
                                          compute_host_s, compute_dev_s,
                                          readback_s / (double)dev_count, has_dev_time);
    }

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = total_elapsed,
        .initialization_seconds = setup_s,
        .upload_seconds = upload_s,
        .compute_host_seconds = compute_host_s,
        .compute_device_seconds = has_dev_time ? compute_dev_s : 0.0,
        .readback_seconds = readback_s,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = dev_count,
        .participating_devices = dev_count,
        .partitions = dev_count,
        .scheduled_stages = total_dispatches,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = peak_mem,
        .retained_allocated_bytes = retained_mem,
        .active_buffer_bytes = active_bytes,
        .staging_bytes = stg_bytes,
        .buffer_setup_seconds = setup_s,
        .queue_submissions = dev_count,
        .dispatches = total_dispatches,
        .memory_barriers = total_barriers,
        .upload_bytes = up_bytes,
        .readback_bytes = dn_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             dev_count > 1U ? "hetero-resident-compaction" : "batched-resident-compaction");

    const double work_ops = (double)count * 12.0;
    record_compact_profile(context, is_f64, work_ops, up_bytes + dn_bytes, recurring_s,
                           upload_s, readback_s, compute_host_s,
                           has_dev_time ? compute_dev_s : 0.0, has_dev_time);

    if (out == NULL && out_capacity == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    return total_selected <= out_capacity ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

#define DEFINE_COMPACT_NATIVE(SUFFIX, CTYPE)                                                     \
static inline bool compact_pred_##SUFFIX(CTYPE x, sulfur_compact_op op,                          \
                                         CTYPE thresh_a, CTYPE thresh_b)                         \
{                                                                                                \
    switch (op) {                                                                                \
        case SULFUR_COMPACT_GT: return x > thresh_a;                                             \
        case SULFUR_COMPACT_GE: return x >= thresh_a;                                            \
        case SULFUR_COMPACT_LT: return x < thresh_a;                                             \
        case SULFUR_COMPACT_LE: return x <= thresh_a;                                            \
        case SULFUR_COMPACT_EQ: return x == thresh_a;                                            \
        case SULFUR_COMPACT_NE: return x != thresh_a;                                            \
        case SULFUR_COMPACT_RANGE: return (thresh_a <= x) && (x <= thresh_b);                    \
        default: return false;                                                                   \
    }                                                                                            \
}                                                                                                \
static uint64_t compact_native_##SUFFIX(const CTYPE *in, uint64_t count, sulfur_compact_op op,   \
                                        CTYPE thresh_a, CTYPE thresh_b,                          \
                                        CTYPE *out, uint64_t out_capacity)                       \
{                                                                                                \
    uint64_t selected = 0U;                                                                      \
    for (uint64_t i = 0U; i < count; ++i) {                                                      \
        const CTYPE x = in[i];                                                                   \
        if (compact_pred_##SUFFIX(x, op, thresh_a, thresh_b)) {                                  \
            if (out != NULL && selected < out_capacity) {                                        \
                out[selected] = x;                                                               \
            }                                                                                    \
            ++selected;                                                                          \
        }                                                                                        \
    }                                                                                            \
    return selected;                                                                             \
}

DEFINE_COMPACT_NATIVE(i32, int32_t)
DEFINE_COMPACT_NATIVE(u32, uint32_t)
DEFINE_COMPACT_NATIVE(i64, int64_t)
DEFINE_COMPACT_NATIVE(u64, uint64_t)
DEFINE_COMPACT_NATIVE(f32, float)
DEFINE_COMPACT_NATIVE(f64, double)

typedef struct compact_mt_args {
    sulfur_math_type type;
    const void *in;
    void *out;
    uint64_t out_capacity;
    sulfur_compact_op op;
    compact_value thresh_a;
    compact_value thresh_b;
    uint64_t starts[64];
    uint64_t ends[64];
    uint64_t counts[64];
    uint64_t offsets[64];
} compact_mt_args;

static void compact_mt_count_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    compact_mt_args *a = raw;
    a->starts[worker_index] = start;
    a->ends[worker_index] = end;
    uint64_t n = 0U;
    switch (a->type) {
        case SULFUR_MATH_I32: {
            const int32_t *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_i32(in[i], a->op, a->thresh_a.i32, a->thresh_b.i32)) {
                    ++n;
                }
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_u32(in[i], a->op, a->thresh_a.u32, a->thresh_b.u32)) {
                    ++n;
                }
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_i64(in[i], a->op, a->thresh_a.i64, a->thresh_b.i64)) {
                    ++n;
                }
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_u64(in[i], a->op, a->thresh_a.u64, a->thresh_b.u64)) {
                    ++n;
                }
            }
            break;
        }
        case SULFUR_MATH_F32: {
            const float *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_f32(in[i], a->op, a->thresh_a.f32, a->thresh_b.f32)) {
                    ++n;
                }
            }
            break;
        }
        case SULFUR_MATH_F64: {
            const double *in = a->in;
            for (uint64_t i = start; i < end; ++i) {
                if (compact_pred_f64(in[i], a->op, a->thresh_a.f64, a->thresh_b.f64)) {
                    ++n;
                }
            }
            break;
        }
        default:
            break;
    }
    a->counts[worker_index] = n;
}

static void compact_mt_scatter_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)start;
    (void)end;
    compact_mt_args *a = raw;
    const uint64_t s = a->starts[worker_index];
    const uint64_t e = a->ends[worker_index];
    uint64_t pos = a->offsets[worker_index];
    const uint64_t cap = a->out_capacity;
    if (pos >= cap || a->counts[worker_index] == 0U) {
        return;
    }
    switch (a->type) {
        case SULFUR_MATH_I32: {
            const int32_t *in = a->in;
            int32_t *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_i32(in[i], a->op, a->thresh_a.i32, a->thresh_b.i32)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *in = a->in;
            uint32_t *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_u32(in[i], a->op, a->thresh_a.u32, a->thresh_b.u32)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *in = a->in;
            int64_t *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_i64(in[i], a->op, a->thresh_a.i64, a->thresh_b.i64)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *in = a->in;
            uint64_t *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_u64(in[i], a->op, a->thresh_a.u64, a->thresh_b.u64)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        case SULFUR_MATH_F32: {
            const float *in = a->in;
            float *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_f32(in[i], a->op, a->thresh_a.f32, a->thresh_b.f32)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        case SULFUR_MATH_F64: {
            const double *in = a->in;
            double *out = a->out;
            for (uint64_t i = s; i < e && pos < cap; ++i) {
                if (compact_pred_f64(in[i], a->op, a->thresh_a.f64, a->thresh_b.f64)) {
                    out[pos++] = in[i];
                }
            }
            break;
        }
        default:
            break;
    }
}

static sulfur_status compact_dispatch(sulfur_math_context *context, sulfur_math_type type,
                                      const void *in, uint64_t count, sulfur_compact_op op,
                                      compact_value thresh_a, compact_value thresh_b,
                                      void *out, uint64_t out_capacity, uint64_t *out_count)
{
    if (in == NULL || count == 0U || out_count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (op < SULFUR_COMPACT_GT || op > SULFUR_COMPACT_RANGE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (out == NULL && out_capacity != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t esz = compact_elem_size(type);
    uint64_t in_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!sulfur_math_mul_u64(count, esz, &in_bytes) || in_bytes > SIZE_MAX ||
        !sulfur_math_mul_u64(out_capacity, esz, &out_bytes) || out_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (out != NULL && out != in && out_bytes > 0U &&
        sulfur_math_ranges_overlap(in, in_bytes, out, out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const bool is_f64 = (type == SULFUR_MATH_F64);
    const double work_ops = (double)count * 12.0;
    const double op_started = sulfur_math_now();
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_COMPACTION, (uint32_t)op, type, count,
        (out == NULL || out_capacity == 0U) ? 0U : (out == in ? 2U : 1U));
    const bool allow_multi = (out != in) && count >= 16384U;
    const bool allow_sched = (context != NULL) && !context->scheduler_unavailable;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, in_bytes, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && context != NULL) {
        const sulfur_status gpu_status = compact_execute_gpu(
            context, type, in, count, op, thresh_a, thresh_b,
            out, out_capacity, out_count, op_started);
        if (gpu_status == SULFUR_STATUS_SUCCESS || gpu_status == SULFUR_STATUS_INVALID_RANGE) {
            const double rec = context->last_diagnostics.upload_seconds +
                               context->last_diagnostics.compute_host_seconds +
                               context->last_diagnostics.readback_seconds;
            const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                              context->last_diagnostics.initialization_seconds > 0.0005;
            sulfur_math_observe_strategy(
                context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
            snprintf(context->last_diagnostics.selection_reason,
                     sizeof(context->last_diagnostics.selection_reason), "%s", reason);
            return gpu_status;
        }
        if (gpu_status != SULFUR_STATUS_UNSUPPORTED) {
            return gpu_status;
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-compaction-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    uint64_t selected = 0U;
    uint32_t workers_used = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            compact_mt_args args = {
                .type = type,
                .in = in,
                .out = out,
                .out_capacity = out_capacity,
                .op = op,
                .thresh_a = thresh_a,
                .thresh_b = thresh_b,
            };
            workers_used = sulfur_native_pool_parallel_for(
                pool, count, 8192U, compact_mt_count_fn, &args);
            uint64_t running = 0U;
            for (uint32_t w = 0U; w < workers_used; ++w) {
                args.offsets[w] = running;
                running += args.counts[w];
            }
            selected = running;
            if (out != NULL && out_capacity > 0U && selected > 0U) {
                (void)sulfur_native_pool_parallel_for(
                    pool, workers_used, 1U, compact_mt_scatter_fn, &args);
            }
        }
    }
    if (workers_used <= 1U) {
        switch (type) {
            case SULFUR_MATH_I32:
                selected = compact_native_i32(in, count, op, thresh_a.i32, thresh_b.i32,
                                              out, out_capacity);
                break;
            case SULFUR_MATH_U32:
                selected = compact_native_u32(in, count, op, thresh_a.u32, thresh_b.u32,
                                              out, out_capacity);
                break;
            case SULFUR_MATH_I64:
                selected = compact_native_i64(in, count, op, thresh_a.i64, thresh_b.i64,
                                              out, out_capacity);
                break;
            case SULFUR_MATH_U64:
                selected = compact_native_u64(in, count, op, thresh_a.u64, thresh_b.u64,
                                              out, out_capacity);
                break;
            case SULFUR_MATH_F32:
                selected = compact_native_f32(in, count, op, thresh_a.f32, thresh_b.f32,
                                              out, out_capacity);
                break;
            case SULFUR_MATH_F64:
                selected = compact_native_f64(in, count, op, thresh_a.f64, thresh_b.f64,
                                              out, out_capacity);
                break;
            default:
                return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    *out_count = selected;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_COMPACTION, is_f64,
                                 work_ops, in_bytes, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-compaction"
                                                   : "native-single-compaction",
                                 reason, exclusion);

    if (out == NULL && out_capacity == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    return selected <= out_capacity ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_compact_i32(sulfur_math_context *context,
                                 const int32_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 int32_t threshold_a, int32_t threshold_b,
                                 int32_t *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_I32, in, count, op,
                            (compact_value){.i32 = threshold_a},
                            (compact_value){.i32 = threshold_b},
                            out, out_capacity, out_count);
}

sulfur_status sulfur_compact_u32(sulfur_math_context *context,
                                 const uint32_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 uint32_t threshold_a, uint32_t threshold_b,
                                 uint32_t *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_U32, in, count, op,
                            (compact_value){.u32 = threshold_a},
                            (compact_value){.u32 = threshold_b},
                            out, out_capacity, out_count);
}

sulfur_status sulfur_compact_i64(sulfur_math_context *context,
                                 const int64_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 int64_t threshold_a, int64_t threshold_b,
                                 int64_t *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_I64, in, count, op,
                            (compact_value){.i64 = threshold_a},
                            (compact_value){.i64 = threshold_b},
                            out, out_capacity, out_count);
}

sulfur_status sulfur_compact_u64(sulfur_math_context *context,
                                 const uint64_t *in, uint64_t count,
                                 sulfur_compact_op op,
                                 uint64_t threshold_a, uint64_t threshold_b,
                                 uint64_t *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_U64, in, count, op,
                            (compact_value){.u64 = threshold_a},
                            (compact_value){.u64 = threshold_b},
                            out, out_capacity, out_count);
}

sulfur_status sulfur_compact_f32(sulfur_math_context *context,
                                 const float *in, uint64_t count,
                                 sulfur_compact_op op,
                                 float threshold_a, float threshold_b,
                                 float *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_F32, in, count, op,
                            (compact_value){.f32 = threshold_a},
                            (compact_value){.f32 = threshold_b},
                            out, out_capacity, out_count);
}

sulfur_status sulfur_compact_f64(sulfur_math_context *context,
                                 const double *in, uint64_t count,
                                 sulfur_compact_op op,
                                 double threshold_a, double threshold_b,
                                 double *out, uint64_t out_capacity,
                                 uint64_t *out_count)
{
    return compact_dispatch(context, SULFUR_MATH_F64, in, count, op,
                            (compact_value){.f64 = threshold_a},
                            (compact_value){.f64 = threshold_b},
                            out, out_capacity, out_count);
}
