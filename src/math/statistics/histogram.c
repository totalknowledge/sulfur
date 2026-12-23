#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/statistics/histogram_i32.inc"
#include "src/math/statistics/histogram_u32.inc"
#include "src/math/statistics/histogram_i64.inc"
#include "src/math/statistics/histogram_u64.inc"
#include "src/math/statistics/histogram_f32.inc"
#include "src/math/statistics/histogram_f64.inc"

#define SULFUR_HIST_SHARED_BINS 1024U
#define SULFUR_HIST_MAX_PARTIAL_WG 512U
#define SULFUR_HIST_PARTIAL_UINTS_BUDGET 524288U
#define SULFUR_HIST_DIRECT_MAX_WG 2048U
#define SULFUR_HIST_CHUNK_BYTES (128ULL * 1024ULL * 1024ULL)

typedef struct hist_push {
    uint32_t count;
    uint32_t bin_count;
    uint32_t workgroups;
    uint32_t mode;
    uint32_t flags;
    uint32_t pad0;
    uint32_t min_lo;
    uint32_t min_hi;
    uint32_t max_lo;
    uint32_t max_hi;
    uint32_t scale_lo;
    uint32_t scale_hi;
} hist_push;

typedef struct hist_params {
    sulfur_math_type type;
    uint32_t bin_count;
    uint32_t flags;
    uint32_t min_lo;
    uint32_t min_hi;
    uint32_t max_lo;
    uint32_t max_hi;
    uint32_t scale_lo;
    uint32_t scale_hi;
    bool gpu_scale_valid;
    int32_t min_i32, max_i32;
    uint32_t min_u32, max_u32;
    int64_t min_i64, max_i64;
    uint64_t min_u64, max_u64;
    float min_f32, max_f32, scale_f32;
    double min_f64, max_f64, scale_f64;
} hist_params;

typedef struct hist_sched_state {
    const hist_params *hp;
    uint32_t max_wg;
    uint64_t *bins_out;
} hist_sched_state;

static uint32_t hist_bin_u64_offset(uint64_t offset, uint64_t span, uint32_t bin_count)
{
    if (span <= UINT32_MAX) {
        return (uint32_t)((offset * (uint64_t)bin_count) / span);
    }
    const uint64_t lo_prod = (offset & 0xFFFFFFFFULL) * (uint64_t)bin_count;
    const uint64_t hi_prod = (offset >> 32U) * (uint64_t)bin_count + (lo_prod >> 32U);
    uint64_t rem = hi_prod;
    uint32_t q = (uint32_t)(lo_prod & 0xFFFFFFFFULL);
    for (uint32_t i = 0U; i < 32U; ++i) {
        const uint64_t carry = rem >> 63U;
        rem = (rem << 1U) | (uint64_t)(q >> 31U);
        q <<= 1U;
        if (carry != 0U || rem >= span) {
            rem -= span;
            q |= 1U;
        }
    }
    return q;
}

static uint32_t hist_partial_wg_count(uint32_t count, uint32_t max_wg)
{
    const uint32_t groups = (count - 1U) / 256U + 1U;
    return groups > max_wg ? max_wg : groups;
}

static sulfur_status hist_partition(void *user, uint64_t first, uint32_t count,
                                    void *push, uint32_t size, uint32_t workgroups[3])
{
    const hist_sched_state *state = user;
    (void)first;
    if (size != sizeof(hist_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t groups = hist_partial_wg_count(count, state->max_wg);
    hist_push *p = push;
    *p = (hist_push){
        .count = count,
        .bin_count = state->hp->bin_count,
        .workgroups = groups,
        .mode = 0U,
        .flags = state->hp->flags,
        .pad0 = 0U,
        .min_lo = state->hp->min_lo,
        .min_hi = state->hp->min_hi,
        .max_lo = state->hp->max_lo,
        .max_hi = state->hp->max_hi,
        .scale_lo = state->hp->scale_lo,
        .scale_hi = state->hp->scale_hi,
    };
    workgroups[0] = groups;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status hist_collect(void *user, uint64_t first, uint32_t count,
                                  const void *data, uint64_t size)
{
    hist_sched_state *state = user;
    (void)first;
    const uint32_t groups = hist_partial_wg_count(count, state->max_wg);
    const uint32_t bins = state->hp->bin_count;
    const uint64_t needed = (uint64_t)groups * (uint64_t)bins * sizeof(uint32_t);
    if (size < needed) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    const uint32_t *partials = data;
    for (uint32_t g = 0U; g < groups; ++g) {
        const uint32_t *row = partials + (size_t)g * (size_t)bins;
        for (uint32_t b = 0U; b < bins; ++b) {
            state->bins_out[b] += (uint64_t)row[b];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void hist_program_spec(sulfur_math_type type, const void **spirv, size_t *spirv_size,
                              sulfur_math_program_id *id, uint64_t *elem_size, bool *needs_fp64)
{
    switch (type) {
        case SULFUR_MATH_I32:
            *spirv = sulfur_math_histogram_i32_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_i32_spirv);
            *id = SULFUR_MATH_PROG_HIST_I32;
            *elem_size = sizeof(int32_t);
            *needs_fp64 = false;
            break;
        case SULFUR_MATH_U32:
            *spirv = sulfur_math_histogram_u32_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_u32_spirv);
            *id = SULFUR_MATH_PROG_HIST_U32;
            *elem_size = sizeof(uint32_t);
            *needs_fp64 = false;
            break;
        case SULFUR_MATH_I64:
            *spirv = sulfur_math_histogram_i64_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_i64_spirv);
            *id = SULFUR_MATH_PROG_HIST_I64;
            *elem_size = sizeof(int64_t);
            *needs_fp64 = false;
            break;
        case SULFUR_MATH_U64:
            *spirv = sulfur_math_histogram_u64_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_u64_spirv);
            *id = SULFUR_MATH_PROG_HIST_U64;
            *elem_size = sizeof(uint64_t);
            *needs_fp64 = false;
            break;
        case SULFUR_MATH_F32:
            *spirv = sulfur_math_histogram_f32_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_f32_spirv);
            *id = SULFUR_MATH_PROG_HIST_F32;
            *elem_size = sizeof(float);
            *needs_fp64 = false;
            break;
        case SULFUR_MATH_F64:
        default:
            *spirv = sulfur_math_histogram_f64_spirv;
            *spirv_size = sizeof(sulfur_math_histogram_f64_spirv);
            *id = SULFUR_MATH_PROG_HIST_F64;
            *elem_size = sizeof(double);
            *needs_fp64 = true;
            break;
    }
}

static sulfur_status hist_execute_large_bins(sulfur_math_context *context,
                                             sulfur_compute_program *program,
                                             const hist_params *hp, const void *values,
                                             uint64_t count, uint64_t elem_size,
                                             uint64_t *bins_out, double operation_started)
{
    if (context == NULL || context->scheduler_unavailable) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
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

    const uint64_t bins_bytes = (uint64_t)hp->bin_count * 2U * sizeof(uint32_t);
    uint64_t chunk_elems = SULFUR_HIST_CHUNK_BYTES / elem_size;
    if (chunk_elems > UINT32_MAX) {
        chunk_elems = UINT32_MAX;
    }
    if (chunk_elems > count) {
        chunk_elems = count;
    }
    if (chunk_elems == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t chunk_bytes = chunk_elems * elem_size;
    const uint64_t largest_buf = chunk_bytes > bins_bytes ? chunk_bytes : bins_bytes;
    const uint64_t total_buf = chunk_bytes + bins_bytes;
    const uint64_t profile_key = (0x5200ULL << 32U) | ((uint64_t)hp->type << 24U) | 1ULL;

    size_t dev_indices[4] = {0};
    double dev_shares[4] = {0.0};
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, count, largest_buf, total_buf,
        bins_bytes, 1U, true, 4U, dev_indices, dev_shares, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : status;
    }
    if (count < dev_count * 4096U) {
        dev_count = 1U;
        dev_shares[0] = 1.0;
    }

    uint32_t *raw_bins = malloc((size_t)bins_bytes);
    if (raw_bins == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    uint64_t slice_first[4] = {0};
    uint64_t slice_count[4] = {0};
    uint64_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        slice_first[i] = assigned;
        if (i + 1U == dev_count) {
            slice_count[i] = count - assigned;
        } else {
            uint64_t c = (uint64_t)llround((double)count * dev_shares[i]);
            if (c == 0U) {
                c = 1U;
            }
            if (assigned + c >= count) {
                c = count - assigned - (dev_count - 1U - i);
            }
            slice_count[i] = c;
        }
        assigned += slice_count[i];
    }

    const double setup_started = sulfur_math_now();
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    double upload_s = 0.0;
    double readback_s = 0.0;
    double compute_host_s = 0.0;
    double compute_dev_s = 0.0;
    uint64_t up_bytes = 0U;
    uint64_t dn_bytes = 0U;
    uint64_t submissions = 0U;
    uint64_t dispatches = 0U;
    uint64_t barriers = 0U;
    bool has_dev_time = true;

    memset(bins_out, 0, (size_t)hp->bin_count * sizeof(uint64_t));

    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        uint64_t dev_chunk_elems = slice_count[i] < chunk_elems ? slice_count[i] : chunk_elems;
        const uint64_t max_range = context->scheduler->devices[d].info.limits.max_storage_buffer_range;
        if (max_range > 0U && dev_chunk_elems * elem_size > max_range) {
            dev_chunk_elems = max_range / elem_size;
        }
        if (dev_chunk_elems == 0U || (max_range > 0U && bins_bytes > max_range)) {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        const uint64_t dev_chunk_bytes = dev_chunk_elems * elem_size;
        sulfur_scheduler_resident_begin(context->scheduler, d);
        sulfur_buffer *in_buf = NULL;
        sulfur_buffer *out_buf = NULL;
        status = sulfur_scheduler_resident_acquire(context->scheduler, d, 0U, dev_chunk_bytes,
                                                   &in_buf, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 1U, bins_bytes,
                                                       &out_buf, &allocs, &reuses);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        const uint32_t zero_wg = (hp->bin_count - 1U) / 256U + 1U;
        uint64_t offset_elems = 0U;
        while (offset_elems < slice_count[i] && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t rem = slice_count[i] - offset_elems;
            const uint32_t cur = (uint32_t)(rem < dev_chunk_elems ? rem : dev_chunk_elems);
            const uint64_t cur_bytes = (uint64_t)cur * elem_size;
            const uint64_t src_off = (slice_first[i] + offset_elems) * elem_size;
            status = sulfur_scheduler_resident_upload(
                context->scheduler, d, 0U, (const char *)values + (size_t)src_off,
                0U, cur_bytes, &upload_s, &up_bytes);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            const sulfur_compute_buffer_binding binds[2] = {
                {.binding = 0U, .buffer = in_buf, .offset = 0U, .size = cur_bytes},
                {.binding = 1U, .buffer = out_buf, .offset = 0U, .size = bins_bytes},
            };
            uint32_t acc_wg = (cur - 1U) / 256U + 1U;
            if (acc_wg > SULFUR_HIST_DIRECT_MAX_WG) {
                acc_wg = SULFUR_HIST_DIRECT_MAX_WG;
            }
            const hist_push push_zero = {
                .count = 0U, .bin_count = hp->bin_count, .workgroups = zero_wg, .mode = 1U,
                .flags = hp->flags, .min_lo = hp->min_lo, .min_hi = hp->min_hi,
                .max_lo = hp->max_lo, .max_hi = hp->max_hi,
                .scale_lo = hp->scale_lo, .scale_hi = hp->scale_hi,
            };
            const hist_push push_acc = {
                .count = cur, .bin_count = hp->bin_count, .workgroups = acc_wg, .mode = 2U,
                .flags = hp->flags, .min_lo = hp->min_lo, .min_hi = hp->min_hi,
                .max_lo = hp->max_lo, .max_hi = hp->max_hi,
                .scale_lo = hp->scale_lo, .scale_hi = hp->scale_hi,
            };
            sulfur_compute_stage stages[2];
            uint32_t stage_count = 0U;
            if (offset_elems == 0U) {
                stages[stage_count++] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = binds, .binding_count = 2U,
                        .push_constants = &push_zero,
                        .push_constant_size = (uint32_t)sizeof(push_zero),
                        .workgroups = {zero_wg, 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
                };
            }
            stages[stage_count] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = binds, .binding_count = 2U,
                    .push_constants = &push_acc,
                    .push_constant_size = (uint32_t)sizeof(push_acc),
                    .workgroups = {acc_wg, 1U, 1U},
                },
                .dependencies = stage_count == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                                  : SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++stage_count;
            const sulfur_compute_batch batch = {
                .stages = stages, .stage_count = stage_count, .measure_stages = false,
            };
            sulfur_compute_timing timing = {0};
            status = sulfur_compute_execute_batch(&batch, &timing);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            compute_host_s += timing.complete_host_seconds;
            if (timing.device_time_available) {
                compute_dev_s += timing.device_seconds;
            } else {
                has_dev_time = false;
            }
            submissions += 1U;
            dispatches += stage_count;
            barriers += timing.barrier_count;
            offset_elems += cur;
        }

        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 1U, bins_bytes);
            status = sulfur_scheduler_resident_readback(context->scheduler, d, 1U, raw_bins,
                                                        0U, bins_bytes, &readback_s, &dn_bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                for (uint32_t b = 0U; b < hp->bin_count; ++b) {
                    const uint64_t lo = (uint64_t)raw_bins[(size_t)b * 2U];
                    const uint64_t hi = (uint64_t)raw_bins[(size_t)b * 2U + 1U];
                    bins_out[b] += lo | (hi << 32U);
                }
            }
        }
    }

    free(raw_bins);

    if (status == SULFUR_STATUS_SUCCESS) {
        const double total_elapsed = sulfur_math_now() - operation_started;
        const double setup_s = sulfur_math_now() - setup_started - upload_s - compute_host_s - readback_s;
        context->last_diagnostics = (sulfur_math_diagnostics){
            .path = SULFUR_MATH_EXECUTION_SCHEDULED,
            .elapsed_seconds = total_elapsed,
            .initialization_seconds = setup_s > 0.0 ? setup_s : 0.0,
            .upload_seconds = upload_s,
            .compute_host_seconds = compute_host_s,
            .compute_device_seconds = has_dev_time ? compute_dev_s : 0.0,
            .readback_seconds = readback_s,
            .discovered_devices = context->scheduler->count,
            .eligible_devices = dev_count,
            .participating_devices = dev_count,
            .partitions = submissions,
            .scheduled_stages = dispatches,
            .buffer_allocations = allocs,
            .buffer_reuses = reuses,
            .queue_submissions = submissions,
            .dispatches = dispatches,
            .memory_barriers = barriers,
            .upload_bytes = up_bytes,
            .readback_bytes = dn_bytes,
            .device_resident = true,
        };
        snprintf(context->last_diagnostics.variant,
                 sizeof(context->last_diagnostics.variant), "direct-atomic-histogram");
    } else if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_INVALID_RANGE) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    return status;
}

static void hist_run_native(const hist_params *hp, const void *values, uint64_t count,
                            uint64_t *bins_out)
{
    const uint32_t bins = hp->bin_count;
    memset(bins_out, 0, (size_t)bins * sizeof(uint64_t));

    if (hp->type == SULFUR_MATH_I32) {
        const int32_t *v = values;
        const int32_t mn = hp->min_i32;
        const int32_t mx = hp->max_i32;
        const uint32_t span = (uint32_t)mx - (uint32_t)mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const int32_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const uint32_t off = (uint32_t)val - (uint32_t)mn;
                bin = (uint32_t)(((uint64_t)off * (uint64_t)bins) / (uint64_t)span);
            }
            ++bins_out[bin];
        }
    } else if (hp->type == SULFUR_MATH_U32) {
        const uint32_t *v = values;
        const uint32_t mn = hp->min_u32;
        const uint32_t mx = hp->max_u32;
        const uint32_t span = mx - mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const uint32_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const uint32_t off = val - mn;
                bin = (uint32_t)(((uint64_t)off * (uint64_t)bins) / (uint64_t)span);
            }
            ++bins_out[bin];
        }
    } else if (hp->type == SULFUR_MATH_I64) {
        const int64_t *v = values;
        const int64_t mn = hp->min_i64;
        const int64_t mx = hp->max_i64;
        const uint64_t span = (uint64_t)mx - (uint64_t)mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const int64_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const uint64_t off = (uint64_t)val - (uint64_t)mn;
                bin = hist_bin_u64_offset(off, span, bins);
            }
            ++bins_out[bin];
        }
    } else if (hp->type == SULFUR_MATH_U64) {
        const uint64_t *v = values;
        const uint64_t mn = hp->min_u64;
        const uint64_t mx = hp->max_u64;
        const uint64_t span = mx - mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const uint64_t val = v[i];
            if (val < mn || val > mx) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                const uint64_t off = val - mn;
                bin = hist_bin_u64_offset(off, span, bins);
            }
            ++bins_out[bin];
        }
    } else if (hp->type == SULFUR_MATH_F32) {
        const float *v = values;
        const float mn = hp->min_f32;
        const float mx = hp->max_f32;
        const float scale = hp->scale_f32;
        const bool half_scale = hp->flags != 0U;
        const bool use_double_fallback = !hp->gpu_scale_valid;
        const double d_span = (double)mx - (double)mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const float val = v[i];
            if (!(val >= mn && val <= mx)) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                if (use_double_fallback) {
                    const double scaled = floor(((double)val - (double)mn) / d_span * (double)bins);
                    if (scaled <= 0.0) {
                        bin = 0U;
                    } else if (scaled >= (double)bins) {
                        bin = bins - 1U;
                    } else {
                        bin = (uint32_t)scaled;
                        if (bin >= bins) {
                            bin = bins - 1U;
                        }
                    }
                } else {
                    const float diff = half_scale ? (val * 0.5f - mn * 0.5f) : (val - mn);
                    const float scaled = floorf(diff * scale);
                    if (scaled <= 0.0f) {
                        bin = 0U;
                    } else if (scaled >= (float)bins) {
                        bin = bins - 1U;
                    } else {
                        bin = (uint32_t)scaled;
                        if (bin >= bins) {
                            bin = bins - 1U;
                        }
                    }
                }
            }
            ++bins_out[bin];
        }
    } else {
        const double *v = values;
        const double mn = hp->min_f64;
        const double mx = hp->max_f64;
        const double scale = hp->scale_f64;
        const bool half_scale = hp->flags != 0U;
        const bool use_div_fallback = !hp->gpu_scale_valid;
        const double d_span = mx - mn;
        for (uint64_t i = 0U; i < count; ++i) {
            const double val = v[i];
            if (!(val >= mn && val <= mx)) {
                continue;
            }
            uint32_t bin = bins - 1U;
            if (val != mx) {
                double scaled = 0.0;
                if (use_div_fallback) {
                    scaled = floor(((val - mn) / d_span) * (double)bins);
                } else {
                    const double diff = half_scale ? (val * 0.5 - mn * 0.5) : (val - mn);
                    scaled = floor(diff * scale);
                }
                if (scaled <= 0.0) {
                    bin = 0U;
                } else if (scaled >= (double)bins) {
                    bin = bins - 1U;
                } else {
                    bin = (uint32_t)scaled;
                    if (bin >= bins) {
                        bin = bins - 1U;
                    }
                }
            }
            ++bins_out[bin];
        }
    }
}

typedef struct hist_native_parallel_ctx {
    const hist_params *hp;
    const void *values;
    uint64_t elem_size;
    uint64_t *worker_bins;
} hist_native_parallel_ctx;

static void hist_native_parallel_slice(void *user, uint64_t begin, uint64_t end,
                                       uint32_t worker_idx)
{
    const hist_native_parallel_ctx *c = user;
    if (begin >= end) {
        return;
    }
    uint64_t *dst = c->worker_bins + (size_t)worker_idx * (size_t)c->hp->bin_count;
    hist_run_native(c->hp, (const char *)c->values + (size_t)(begin * c->elem_size),
                    end - begin, dst);
}

static sulfur_status histogram_run(sulfur_math_context *context, const hist_params *hp,
                                   const void *values, uint64_t count, uint64_t *bins_out)
{
    if (values == NULL || bins_out == NULL || count == 0U || hp->bin_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const void *spirv = NULL;
    size_t spirv_size = 0U;
    sulfur_math_program_id prog_id = SULFUR_MATH_PROG_HIST_I32;
    uint64_t elem_size = 0U;
    bool needs_fp64 = false;
    hist_program_spec(hp->type, &spirv, &spirv_size, &prog_id, &elem_size, &needs_fp64);

    uint64_t input_bytes = 0U;
    uint64_t bins_bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem_size, &input_bytes) ||
        !sulfur_math_mul_u64(hp->bin_count, sizeof(uint64_t), &bins_bytes) ||
        input_bytes > SIZE_MAX || bins_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_overlap(values, input_bytes, bins_out, bins_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const double work_ops = (double)count * 8.0;
    const uint64_t xfer_bytes = input_bytes + bins_bytes;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_HISTOGRAM, 0U, hp->type, count, hp->bin_count);
    char reason[128] = {0};
    const bool allow_mt = count > 1U && hp->bin_count <= 65536U;
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, xfer_bytes, allow_mt, hp->gpu_scale_valid,
        reason, sizeof(reason));
    const char *excl = hp->gpu_scale_valid ? NULL : "histogram range requires native precision";

    if (hp->gpu_scale_valid && strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
        const sulfur_compute_binding_description descs[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description prog_desc = {
            .spirv = spirv,
            .spirv_size = spirv_size,
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 2U,
            .push_constant_size = (uint32_t)sizeof(hist_push),
            .local_size = {256U, 1U, 1U},
            .shared_memory_bytes = SULFUR_HIST_SHARED_BINS * (uint32_t)sizeof(uint32_t),
            .required_features = {.float_64 = needs_fp64},
        };
        sulfur_compute_program *program = NULL;
        if (sulfur_math_get_program(context, prog_id, &prog_desc, &program) ==
            SULFUR_STATUS_SUCCESS) {
            if (hp->bin_count <= SULFUR_HIST_SHARED_BINS) {
                uint32_t max_wg = SULFUR_HIST_PARTIAL_UINTS_BUDGET / hp->bin_count;
                if (max_wg == 0U) {
                    max_wg = 1U;
                }
                if (max_wg > SULFUR_HIST_MAX_PARTIAL_WG) {
                    max_wg = SULFUR_HIST_MAX_PARTIAL_WG;
                }
                const uint64_t partial_bytes = (uint64_t)max_wg * (uint64_t)hp->bin_count *
                                               sizeof(uint32_t);
                memset(bins_out, 0, (size_t)bins_bytes);
                const sulfur_scheduler_binding bindings[2] = {
                    {.binding = 0U, .input = values, .bytes_per_element = elem_size},
                    {.binding = 1U, .partial_bytes = partial_bytes, .collect = hist_collect},
                };
                hist_sched_state state = {
                    .hp = hp,
                    .max_wg = max_wg,
                    .bins_out = bins_out,
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = count,
                    .bindings = bindings,
                    .binding_count = 2U,
                    .partition = hist_partition,
                    .user = &state,
                    .profile_key = (0x5200ULL << 32U) | ((uint64_t)hp->type << 24U) |
                                   (uint64_t)hp->bin_count,
                };
                const sulfur_status sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_HISTOGRAM, needs_fp64,
                    work_ops, xfer_bytes, &workload);
                if (sched == SULFUR_STATUS_SUCCESS) {
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005 ||
                                          context->last_diagnostics.partitions >
                                              context->last_diagnostics.participating_devices;
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_observe_strategy(
                        context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                        rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                    snprintf(context->last_diagnostics.variant,
                             sizeof(context->last_diagnostics.variant), "privatized-histogram");
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                    return SULFUR_STATUS_SUCCESS;
                }
                if (sched != SULFUR_STATUS_UNSUPPORTED) {
                    return sched;
                }
            } else {
                const sulfur_status st = hist_execute_large_bins(
                    context, program, hp, values, count, elem_size, bins_out, operation_started);
                if (st == SULFUR_STATUS_SUCCESS) {
                    const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.005;
                    const double rec = context->last_diagnostics.upload_seconds +
                                       context->last_diagnostics.compute_host_seconds +
                                       context->last_diagnostics.readback_seconds;
                    sulfur_math_observe_strategy(
                        context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                        rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                    snprintf(context->last_diagnostics.selection_reason,
                             sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                    return SULFUR_STATUS_SUCCESS;
                }
                if (st != SULFUR_STATUS_UNSUPPORTED) {
                    return st;
                }
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled histogram execution unsupported";
    }

    const double started = sulfur_math_now();
    uint32_t workers = 1U;
    if (allow_mt && (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
                     strat == SULFUR_MATH_STRATEGY_SCHEDULED)) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        const uint32_t max_w = sulfur_native_pool_size(pool);
        uint64_t *worker_bins = max_w > 1U
            ? calloc((size_t)max_w * (size_t)hp->bin_count, sizeof(uint64_t))
            : NULL;
        if (worker_bins != NULL) {
            hist_native_parallel_ctx pctx = {hp, values, elem_size, worker_bins};
            workers = sulfur_scheduler_native_for(
                pool, count, work_ops, hist_native_parallel_slice, &pctx);
            memset(bins_out, 0, (size_t)bins_bytes);
            for (uint32_t w = 0U; w < workers; ++w) {
                const uint64_t *wb = worker_bins + (size_t)w * (size_t)hp->bin_count;
                for (uint32_t b = 0U; b < hp->bin_count; ++b) {
                    bins_out[b] += wb[b];
                }
            }
            free(worker_bins);
        } else {
            hist_run_native(hp, values, count, bins_out);
        }
    } else {
        hist_run_native(hp, values, count, bins_out);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_HISTOGRAM, needs_fp64,
                                 work_ops, xfer_bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_histogram_i32(sulfur_math_context *context, const int32_t *values,
                                   uint64_t count, int32_t min_val, int32_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    hist_params hp = {
        .type = SULFUR_MATH_I32,
        .bin_count = bin_count,
        .min_lo = (uint32_t)min_val,
        .max_lo = (uint32_t)max_val,
        .gpu_scale_valid = true,
        .min_i32 = min_val,
        .max_i32 = max_val,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}

sulfur_status sulfur_histogram_u32(sulfur_math_context *context, const uint32_t *values,
                                   uint64_t count, uint32_t min_val, uint32_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    hist_params hp = {
        .type = SULFUR_MATH_U32,
        .bin_count = bin_count,
        .min_lo = min_val,
        .max_lo = max_val,
        .gpu_scale_valid = true,
        .min_u32 = min_val,
        .max_u32 = max_val,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}

sulfur_status sulfur_histogram_i64(sulfur_math_context *context, const int64_t *values,
                                   uint64_t count, int64_t min_val, int64_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t umin = (uint64_t)min_val;
    const uint64_t umax = (uint64_t)max_val;
    hist_params hp = {
        .type = SULFUR_MATH_I64,
        .bin_count = bin_count,
        .min_lo = (uint32_t)(umin & 0xFFFFFFFFULL),
        .min_hi = (uint32_t)(umin >> 32U),
        .max_lo = (uint32_t)(umax & 0xFFFFFFFFULL),
        .max_hi = (uint32_t)(umax >> 32U),
        .gpu_scale_valid = true,
        .min_i64 = min_val,
        .max_i64 = max_val,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}

sulfur_status sulfur_histogram_u64(sulfur_math_context *context, const uint64_t *values,
                                   uint64_t count, uint64_t min_val, uint64_t max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    hist_params hp = {
        .type = SULFUR_MATH_U64,
        .bin_count = bin_count,
        .min_lo = (uint32_t)(min_val & 0xFFFFFFFFULL),
        .min_hi = (uint32_t)(min_val >> 32U),
        .max_lo = (uint32_t)(max_val & 0xFFFFFFFFULL),
        .max_hi = (uint32_t)(max_val >> 32U),
        .gpu_scale_valid = true,
        .min_u64 = min_val,
        .max_u64 = max_val,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}

sulfur_status sulfur_histogram_f32(sulfur_math_context *context, const float *values,
                                   uint64_t count, float min_val, float max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!isfinite(min_val) || !isfinite(max_val) || !(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float span = max_val - min_val;
    uint32_t flags = 0U;
    float scale = 0.0f;
    if (isfinite(span) && span > 0.0f) {
        flags = 0U;
        scale = (float)((double)bin_count / ((double)max_val - (double)min_val));
    } else {
        flags = 1U;
        const double half_span = (double)max_val * 0.5 - (double)min_val * 0.5;
        scale = (float)((double)bin_count / half_span);
    }
    uint32_t min_bits = 0U;
    uint32_t max_bits = 0U;
    uint32_t scale_bits = 0U;
    memcpy(&min_bits, &min_val, sizeof(min_bits));
    memcpy(&max_bits, &max_val, sizeof(max_bits));
    memcpy(&scale_bits, &scale, sizeof(scale_bits));
    hist_params hp = {
        .type = SULFUR_MATH_F32,
        .bin_count = bin_count,
        .flags = flags,
        .min_lo = min_bits,
        .max_lo = max_bits,
        .scale_lo = scale_bits,
        .gpu_scale_valid = isfinite(scale) && scale > 0.0f,
        .min_f32 = min_val,
        .max_f32 = max_val,
        .scale_f32 = scale,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}

sulfur_status sulfur_histogram_f64(sulfur_math_context *context, const double *values,
                                   uint64_t count, double min_val, double max_val,
                                   uint32_t bin_count, uint64_t *bins_out)
{
    if (!isfinite(min_val) || !isfinite(max_val) || !(min_val < max_val)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double span = max_val - min_val;
    uint32_t flags = 0U;
    double scale = 0.0;
    if (isfinite(span) && span > 0.0) {
        flags = 0U;
        scale = (double)bin_count / span;
    } else {
        flags = 1U;
        const double half_span = max_val * 0.5 - min_val * 0.5;
        scale = (double)bin_count / half_span;
    }
    uint64_t min_bits = 0U;
    uint64_t max_bits = 0U;
    uint64_t scale_bits = 0U;
    memcpy(&min_bits, &min_val, sizeof(min_bits));
    memcpy(&max_bits, &max_val, sizeof(max_bits));
    memcpy(&scale_bits, &scale, sizeof(scale_bits));
    hist_params hp = {
        .type = SULFUR_MATH_F64,
        .bin_count = bin_count,
        .flags = flags,
        .min_lo = (uint32_t)(min_bits & 0xFFFFFFFFULL),
        .min_hi = (uint32_t)(min_bits >> 32U),
        .max_lo = (uint32_t)(max_bits & 0xFFFFFFFFULL),
        .max_hi = (uint32_t)(max_bits >> 32U),
        .scale_lo = (uint32_t)(scale_bits & 0xFFFFFFFFULL),
        .scale_hi = (uint32_t)(scale_bits >> 32U),
        .gpu_scale_valid = isfinite(scale) && scale > 0.0,
        .min_f64 = min_val,
        .max_f64 = max_val,
        .scale_f64 = scale,
    };
    return histogram_run(context, &hp, values, count, bins_out);
}
