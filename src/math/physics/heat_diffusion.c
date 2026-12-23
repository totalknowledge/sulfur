#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/physics/heat_diffusion_fp32.inc"
#include "src/math/physics/heat_diffusion_fp64.inc"

sulfur_status sulfur_heat_diffusion_2d_heterogeneous(sulfur_math_context *context,
                                                     bool fp64,
                                                     const void *initial,
                                                     void *out,
                                                     uint32_t width,
                                                     uint32_t height,
                                                     double alpha,
                                                     double dx,
                                                     double dy,
                                                     double dt,
                                                     uint32_t steps,
                                                     sulfur_heat_boundary boundary);

typedef struct heat_push_f32 {
    uint32_t width;
    uint32_t row_start;
    uint32_t row_count;
    uint32_t global_height;
    uint32_t halo_top;
    uint32_t halo_bottom;
    uint32_t boundary_mode;
    uint32_t pad0;
    float rx;
    float ry;
} heat_push_f32;

typedef struct heat_push_f64 {
    uint32_t width;
    uint32_t row_start;
    uint32_t row_count;
    uint32_t global_height;
    uint32_t halo_top;
    uint32_t halo_bottom;
    uint32_t boundary_mode;
    uint32_t pad0;
    double rx;
    double ry;
} heat_push_f64;

static void record_resident_heat_profile(sulfur_math_context *context, bool fp64,
                                         double work_ops, uint64_t xfer_bytes,
                                         double elapsed_s, double upload_s, double readback_s,
                                         double compute_host_s, double compute_dev_s,
                                         bool has_dev_time)
{
    sulfur_scheduler_observe_resident(context->policy, SULFUR_MATH_CLASS_HEAT_DIFFUSION, fp64, work_ops,
        xfer_bytes, upload_s + readback_s, elapsed_s,
        has_dev_time ? fmax(0.0, compute_host_s - compute_dev_s) : 0.0);
}

static sulfur_status heat_execute_single_resident(sulfur_math_context *context,
                                                  sulfur_compute_program *program,
                                                  size_t dev_idx, bool fp64,
                                                  const void *initial, const void *previous, void *out,
                                                  uint32_t width, uint32_t height,
                                                  double rx, double ry, uint32_t steps,
                                                  sulfur_heat_boundary boundary,
                                                  uint64_t grid_bytes, double work_ops,
                                                  uint64_t profile_key, double operation_started)
{
    const uint32_t wg_x = (width - 1U) / 16U + 1U;
    const uint32_t wg_y = (height - 1U) / 16U + 1U;
    const sulfur_device_information *dinfo = &context->scheduler->devices[dev_idx].info;
    if (wg_x > dinfo->limits.max_workgroup_count[0] ||
        wg_y > dinfo->limits.max_workgroup_count[1] ||
        grid_bytes > dinfo->limits.max_storage_buffer_range) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipe = NULL;
    sulfur_status status =
        sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, program, &pipe);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
    sulfur_buffer *bufs[2] = {NULL, NULL};
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, grid_bytes,
                                               &bufs[0], &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, grid_bytes,
                                                   &bufs[1], &allocs, &reuses);
    }
    const double setup_s = sulfur_math_now() - setup_started;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    const double run_started = sulfur_math_now();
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

    status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, initial, 0U,
                                              grid_bytes, &upload_s, &up_bytes);
    if (status == SULFUR_STATUS_SUCCESS && previous != NULL) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, previous, 0U,
                                                  grid_bytes, &upload_s, &up_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const heat_push_f32 push32 = {
            .width = width,
            .row_start = 0U,
            .row_count = height,
            .global_height = height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)boundary,
            .pad0 = previous != NULL,
            .rx = (float)rx,
            .ry = (float)ry,
        };
        const heat_push_f64 push64 = {
            .width = width,
            .row_start = 0U,
            .row_count = height,
            .global_height = height,
            .halo_top = 0U,
            .halo_bottom = 0U,
            .boundary_mode = (uint32_t)boundary,
            .pad0 = previous != NULL,
            .rx = rx,
            .ry = ry,
        };
        const void *push_ptr = fp64 ? (const void *)&push64 : (const void *)&push32;
        const uint32_t push_sz = fp64 ? (uint32_t)sizeof(push64) : (uint32_t)sizeof(push32);
        const sulfur_compute_buffer_binding ping[2] = {
            {.binding = 0U, .buffer = bufs[0], .size = grid_bytes},
            {.binding = 1U, .buffer = bufs[1], .size = grid_bytes},
        };
        const sulfur_compute_buffer_binding pong[2] = {
            {.binding = 0U, .buffer = bufs[1], .size = grid_bytes},
            {.binding = 1U, .buffer = bufs[0], .size = grid_bytes},
        };

        const uint32_t max_chunk = 4096U;
        const uint32_t alloc_stages = steps < max_chunk ? steps : max_chunk;
        sulfur_compute_stage *stages = calloc(alloc_stages, sizeof(*stages));
        if (stages == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        uint32_t done = 0U;
        while (done < steps && status == SULFUR_STATUS_SUCCESS) {
            const uint32_t chunk = (steps - done) < max_chunk ? (steps - done) : max_chunk;
            for (uint32_t k = 0U; k < chunk; ++k) {
                const uint32_t step_idx = done + k;
                stages[k] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = (step_idx & 1U) == 0U ? ping : pong,
                        .binding_count = 2U,
                        .push_constants = push_ptr,
                        .push_constant_size = push_sz,
                        .workgroups = {wg_x, wg_y, 1U},
                    },
                    .dependencies = k == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                        : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                           SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
                };
            }
            const sulfur_compute_batch batch = {
                .stages = stages,
                .stage_count = chunk,
                .measure_stages = false,
            };
            sulfur_compute_timing timing = {0};
            status = sulfur_compute_execute_batch(&batch, &timing);
            if (status == SULFUR_STATUS_SUCCESS) {
                compute_host_s += timing.complete_host_seconds;
                if (timing.device_time_available) {
                    compute_dev_s += timing.device_seconds;
                } else {
                    has_dev_time = false;
                }
                ++submissions;
                dispatches += chunk;
                barriers += timing.barrier_count;
            }
            done += chunk;
        }
        free(stages);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t final_slot = (steps & 1U) != 0U ? 1U : 0U;
        sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, final_slot, grid_bytes);
        status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, final_slot, out,
                                                    0U, grid_bytes, &readback_s, &dn_bytes);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const double total_elapsed = sulfur_math_now() - operation_started;
        const double recurring_s = sulfur_math_now() - run_started;
        sulfur_memory_stats mem = {0};
        (void)sulfur_device_memory_stats(context->scheduler->devices[dev_idx].device, &mem);
        const uint64_t stg_bytes =
            context->scheduler->devices[dev_idx].resident_staging_capacity * 2U;
        context->last_diagnostics = (sulfur_math_diagnostics){
            .path = SULFUR_MATH_EXECUTION_SCHEDULED,
            .elapsed_seconds = total_elapsed,
            .initialization_seconds = setup_s,
            .upload_seconds = upload_s,
            .compute_host_seconds = compute_host_s,
            .compute_device_seconds = has_dev_time ? compute_dev_s : 0.0,
            .readback_seconds = readback_s,
            .discovered_devices = context->scheduler->count,
            .eligible_devices = 1U,
            .participating_devices = 1U,
            .partitions = 1U,
            .scheduled_stages = steps,
            .buffer_allocations = allocs,
            .buffer_reuses = reuses,
            .peak_allocated_bytes = mem.peak_allocated_bytes,
            .retained_allocated_bytes = mem.allocated_bytes,
            .active_buffer_bytes = grid_bytes * 2U,
            .staging_bytes = stg_bytes,
            .buffer_setup_seconds = setup_s,
            .queue_submissions = submissions,
            .dispatches = dispatches,
            .memory_barriers = barriers,
            .upload_bytes = up_bytes,
            .readback_bytes = dn_bytes,
            .cross_device_bytes = 0U,
            .device_resident = true,
        };
        snprintf(context->last_diagnostics.variant,
                 sizeof(context->last_diagnostics.variant),
                 previous != NULL ? "batched-resident-wave" : "batched-resident-heat");
        sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                          height, upload_s, compute_host_s, compute_dev_s,
                                          readback_s, has_dev_time);
        record_resident_heat_profile(context, fp64, work_ops, up_bytes + dn_bytes, recurring_s,
                                     upload_s, readback_s, compute_host_s, compute_dev_s,
                                     has_dev_time);
    }
    return status;
}

static sulfur_status heat_execute_hetero_resident(sulfur_math_context *context,
                                                  sulfur_compute_program *program,
                                                  const size_t *dev_indices,
                                                  const double *dev_shares,
                                                  size_t dev_count, bool fp64,
                                                  const void *initial, void *out,
                                                  uint32_t width, uint32_t height,
                                                  double rx, double ry, uint32_t steps,
                                                  sulfur_heat_boundary boundary,
                                                  uint64_t row_bytes, double work_ops,
                                                  uint64_t profile_key,
                                                  bool force_heterogeneous,
                                                  double operation_started)
{
    uint32_t row_start[4] = {0};
    uint32_t row_count[4] = {0};
    uint32_t halo_top[4] = {0};
    uint32_t halo_bottom[4] = {0};
    uint64_t slab_bytes[4] = {0};
    const uint32_t wg_x = (width - 1U) / 16U + 1U;

    uint32_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        row_start[i] = assigned;
        if (i + 1U == dev_count) {
            row_count[i] = height - assigned;
        } else {
            uint32_t c = (uint32_t)llround((double)height * dev_shares[i]);
            if (c == 0U) {
                c = 1U;
            }
            const uint32_t remaining_devs = (uint32_t)(dev_count - 1U - i);
            if (assigned + c + remaining_devs > height) {
                c = height - assigned - remaining_devs;
            }
            row_count[i] = c;
        }
        assigned += row_count[i];
        halo_top[i] = row_start[i] > 0U ? 1U : 0U;
        halo_bottom[i] = (row_start[i] + row_count[i]) < height ? 1U : 0U;
        const uint32_t local_rows = halo_top[i] + row_count[i] + halo_bottom[i];
        slab_bytes[i] = (uint64_t)local_rows * row_bytes;

        const uint32_t wg_y = (row_count[i] - 1U) / 16U + 1U;
        const sulfur_device_information *dinfo = &context->scheduler->devices[dev_indices[i]].info;
        if (wg_x > dinfo->limits.max_workgroup_count[0] ||
            wg_y > dinfo->limits.max_workgroup_count[1] ||
            slab_bytes[i] > dinfo->limits.max_storage_buffer_range) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipes[4] = {NULL};
    sulfur_buffer *buf_a[4] = {NULL};
    sulfur_buffer *buf_b[4] = {NULL};
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        sulfur_scheduler_resident_begin(context->scheduler, d);
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipes[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 0U, slab_bytes[i],
                                                       &buf_a[i], &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 1U, slab_bytes[i],
                                                       &buf_b[i], &allocs, &reuses);
        }
    }
    const double setup_s = sulfur_math_now() - setup_started;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    const double run_started = sulfur_math_now();
    double upload_s = 0.0;
    double readback_s = 0.0;
    double compute_host_s = 0.0;
    double compute_dev_s = 0.0;
    uint64_t up_bytes = 0U;
    uint64_t dn_bytes = 0U;
    uint64_t cross_bytes = 0U;
    uint64_t submissions = 0U;
    uint64_t dispatches = 0U;
    bool has_dev_time = true;

    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t src_row = (uint64_t)(row_start[i] - halo_top[i]);
        const char *src_ptr = (const char *)initial + (size_t)(src_row * row_bytes);
        status = sulfur_scheduler_resident_upload(context->scheduler, d, 0U, src_ptr, 0U,
                                                  slab_bytes[i], &upload_s, &up_bytes);
    }

    for (uint32_t s = 0U; s < steps && status == SULFUR_STATUS_SUCCESS; ++s) {
        const uint32_t cur = s & 1U;
        const uint32_t nxt = cur ^ 1U;
        sulfur_compute_execution *execs[4] = {NULL};

        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint32_t wg_y = (row_count[i] - 1U) / 16U + 1U;
            const heat_push_f32 push32 = {
                .width = width,
                .row_start = row_start[i],
                .row_count = row_count[i],
                .global_height = height,
                .halo_top = halo_top[i],
                .halo_bottom = halo_bottom[i],
                .boundary_mode = (uint32_t)boundary,
                .pad0 = 0U,
                .rx = (float)rx,
                .ry = (float)ry,
            };
            const heat_push_f64 push64 = {
                .width = width,
                .row_start = row_start[i],
                .row_count = row_count[i],
                .global_height = height,
                .halo_top = halo_top[i],
                .halo_bottom = halo_bottom[i],
                .boundary_mode = (uint32_t)boundary,
                .pad0 = 0U,
                .rx = rx,
                .ry = ry,
            };
            const sulfur_compute_buffer_binding bindings[2] = {
                {.binding = 0U, .buffer = cur == 0U ? buf_a[i] : buf_b[i], .size = slab_bytes[i]},
                {.binding = 1U, .buffer = nxt == 0U ? buf_a[i] : buf_b[i], .size = slab_bytes[i]},
            };
            const sulfur_compute_dispatch dispatch = {
                .bindings = bindings,
                .binding_count = 2U,
                .push_constants = fp64 ? (const void *)&push64 : (const void *)&push32,
                .push_constant_size = fp64 ? (uint32_t)sizeof(push64) : (uint32_t)sizeof(push32),
                .workgroups = {wg_x, wg_y, 1U},
            };
            status = sulfur_compute_submit(pipes[i], &dispatch, &execs[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                ++submissions;
                ++dispatches;
            }
        }

        double step_host = 0.0;
        for (size_t i = 0U; i < dev_count; ++i) {
            if (execs[i] != NULL) {
                sulfur_compute_timing t = {0};
                const sulfur_status wst = sulfur_compute_wait(execs[i], &t);
                const sulfur_status dst = sulfur_compute_execution_destroy(execs[i]);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = wst != SULFUR_STATUS_SUCCESS ? wst : dst;
                }
                if (t.host_seconds > step_host) {
                    step_host = t.host_seconds;
                }
                if (t.device_time_available) {
                    compute_dev_s += t.device_seconds;
                } else {
                    has_dev_time = false;
                }
            }
        }
        compute_host_s += step_host;

        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_scheduler_resident_mark_written(context->scheduler, dev_indices[i], nxt,
                                                   slab_bytes[i]);
        }

        if (s + 1U < steps) {
            for (size_t i = 0U; i + 1U < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const uint64_t upper_last_off =
                    (uint64_t)(halo_top[i] + row_count[i] - 1U) * row_bytes;
                const uint64_t upper_halo_off =
                    (uint64_t)(halo_top[i] + row_count[i]) * row_bytes;
                const uint64_t lower_first_off = (uint64_t)halo_top[i + 1U] * row_bytes;

                status = sulfur_scheduler_resident_exchange(
                    context->scheduler, dev_indices[i], nxt, dev_indices[i + 1U], nxt,
                    upper_last_off, 0U, row_bytes, &upload_s, &cross_bytes);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_scheduler_resident_exchange(
                        context->scheduler, dev_indices[i + 1U], nxt, dev_indices[i], nxt,
                        lower_first_off, upper_halo_off, row_bytes, &upload_s, &cross_bytes);
                }
            }
        }
    }

    const uint32_t final_slot = (steps & 1U) != 0U ? 1U : 0U;
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t src_off = (uint64_t)halo_top[i] * row_bytes;
        const uint64_t owned_bytes = (uint64_t)row_count[i] * row_bytes;
        char *dst_ptr = (char *)out + (size_t)((uint64_t)row_start[i] * row_bytes);
        status = sulfur_scheduler_resident_readback(context->scheduler, d, final_slot, dst_ptr,
                                                    src_off, owned_bytes, &readback_s, &dn_bytes);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const double total_elapsed = sulfur_math_now() - operation_started;
        const double recurring_s = sulfur_math_now() - run_started;
        uint64_t peak = 0U;
        uint64_t retained = 0U;
        uint64_t active_bytes = 0U;
        uint64_t stg_bytes = 0U;
        for (size_t i = 0U; i < dev_count; ++i) {
            const size_t d = dev_indices[i];
            sulfur_memory_stats mem = {0};
            (void)sulfur_device_memory_stats(context->scheduler->devices[d].device, &mem);
            peak += mem.peak_allocated_bytes;
            retained += mem.allocated_bytes;
            active_bytes += slab_bytes[i] * 2U;
            stg_bytes += context->scheduler->devices[d].resident_staging_capacity * 2U;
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
            .partitions = dev_count * (uint64_t)steps,
            .scheduled_stages = steps,
            .buffer_allocations = allocs,
            .buffer_reuses = reuses,
            .peak_allocated_bytes = peak,
            .retained_allocated_bytes = retained,
            .active_buffer_bytes = active_bytes,
            .staging_bytes = stg_bytes,
            .buffer_setup_seconds = setup_s,
            .queue_submissions = submissions,
            .dispatches = dispatches,
            .memory_barriers = 0U,
            .upload_bytes = up_bytes,
            .readback_bytes = dn_bytes,
            .cross_device_bytes = cross_bytes,
            .device_resident = true,
        };
        snprintf(context->last_diagnostics.variant,
                 sizeof(context->last_diagnostics.variant), "hetero-resident-heat");
        if (!force_heterogeneous) {
            for (size_t i = 0U; i < dev_count; ++i) {
                sulfur_scheduler_resident_observe(
                    context->scheduler, dev_indices[i], program, profile_key, row_count[i],
                    upload_s / (double)dev_count, compute_host_s,
                    compute_dev_s / (double)dev_count, readback_s / (double)dev_count,
                    has_dev_time);
            }
            record_resident_heat_profile(context, fp64, work_ops,
                                         up_bytes + dn_bytes + cross_bytes, recurring_s, upload_s,
                                         readback_s, compute_host_s, compute_dev_s, has_dev_time);
        }
    }
    return status;
}

typedef struct heat_mt_args {
    bool fp64;
    bool wave;
    const void *src;
    void *dst;
    uint32_t width;
    uint32_t height;
    double rx;
    double ry;
    sulfur_heat_boundary boundary;
} heat_mt_args;

static void heat_step_cpu_f32_range(const float *src, float *dst, uint32_t width, uint32_t height,
                                    uint32_t y_start, uint32_t y_end,
                                    float rx, float ry, sulfur_heat_boundary boundary, bool wave)
{
    const size_t w = width;
    for (uint32_t y = y_start; y < y_end; ++y) {
        const size_t row = (size_t)y * w;
        const bool is_y_edge = (y == 0U || y + 1U == height);
        if (boundary == SULFUR_HEAT_BC_DIRICHLET && is_y_edge) {
            memcpy(&dst[row], &src[row], w * sizeof(float));
            continue;
        }
        const size_t up_row = (size_t)(y > 0U ? y - 1U : 0U) * w;
        const size_t dn_row = (size_t)(y + 1U < height ? y + 1U : height - 1U) * w;
        if (boundary == SULFUR_HEAT_BC_DIRICHLET) {
            dst[row] = src[row];
            dst[row + w - 1U] = src[row + w - 1U];
        } else {
            const float c0 = src[row];
            dst[row] = (wave ? c0 + (c0 - dst[row]) : c0) + rx * (src[row + 1U] - c0) +
                       ry * ((src[up_row] - c0) + (src[dn_row] - c0));
            const float cn = src[row + w - 1U];
            dst[row + w - 1U] = (wave ? cn + (cn - dst[row + w - 1U]) : cn) + rx * (src[row + w - 2U] - cn) +
                                ry * ((src[up_row + w - 1U] - cn) + (src[dn_row + w - 1U] - cn));
        }
        for (uint32_t x = 1U; x + 1U < width; ++x) {
            const float c = src[row + x];
            dst[row + x] = (wave ? c + (c - dst[row + x]) : c) +
                           rx * ((src[row + x - 1U] - c) + (src[row + x + 1U] - c)) +
                           ry * ((src[up_row + x] - c) + (src[dn_row + x] - c));
        }
    }
}

static void heat_step_cpu_f64_range(const double *src, double *dst, uint32_t width, uint32_t height,
                                    uint32_t y_start, uint32_t y_end,
                                    double rx, double ry, sulfur_heat_boundary boundary, bool wave)
{
    const size_t w = width;
    for (uint32_t y = y_start; y < y_end; ++y) {
        const size_t row = (size_t)y * w;
        const bool is_y_edge = (y == 0U || y + 1U == height);
        if (boundary == SULFUR_HEAT_BC_DIRICHLET && is_y_edge) {
            memcpy(&dst[row], &src[row], w * sizeof(double));
            continue;
        }
        const size_t up_row = (size_t)(y > 0U ? y - 1U : 0U) * w;
        const size_t dn_row = (size_t)(y + 1U < height ? y + 1U : height - 1U) * w;
        if (boundary == SULFUR_HEAT_BC_DIRICHLET) {
            dst[row] = src[row];
            dst[row + w - 1U] = src[row + w - 1U];
        } else {
            const double c0 = src[row];
            dst[row] = (wave ? c0 + (c0 - dst[row]) : c0) + rx * (src[row + 1U] - c0) +
                       ry * ((src[up_row] - c0) + (src[dn_row] - c0));
            const double cn = src[row + w - 1U];
            dst[row + w - 1U] = (wave ? cn + (cn - dst[row + w - 1U]) : cn) + rx * (src[row + w - 2U] - cn) +
                                ry * ((src[up_row + w - 1U] - cn) + (src[dn_row + w - 1U] - cn));
        }
        for (uint32_t x = 1U; x + 1U < width; ++x) {
            const double c = src[row + x];
            dst[row + x] = (wave ? c + (c - dst[row + x]) : c) +
                           rx * ((src[row + x - 1U] - c) + (src[row + x + 1U] - c)) +
                           ry * ((src[up_row + x] - c) + (src[dn_row + x] - c));
        }
    }
}

static void heat_mt_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    const heat_mt_args *a = raw;
    if (a->fp64) {
        heat_step_cpu_f64_range(a->src, a->dst, a->width, a->height,
                                (uint32_t)start, (uint32_t)end, a->rx, a->ry, a->boundary, a->wave);
    } else {
        heat_step_cpu_f32_range(a->src, a->dst, a->width, a->height,
                                (uint32_t)start, (uint32_t)end,
                                (float)a->rx, (float)a->ry, a->boundary, a->wave);
    }
}

static sulfur_status heat_run_internal(sulfur_math_context *context, bool fp64,
                                       const void *initial, const void *previous, void *out,
                                       uint32_t width, uint32_t height,
                                       double alpha, double dx, double dy, double dt,
                                       uint32_t steps, sulfur_heat_boundary boundary,
                                       bool force_heterogeneous)
{
    if (initial == NULL || out == NULL || width < 3U || height < 3U ||
        (boundary != SULFUR_HEAT_BC_DIRICHLET && boundary != SULFUR_HEAT_BC_NEUMANN) ||
        !isfinite(alpha) || !isfinite(dx) || !isfinite(dy) || !isfinite(dt) ||
        dx <= 0.0 || dy <= 0.0 || dt < 0.0 || alpha < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const bool wave = previous != NULL;
    const double inv_dx2 = wave ? 0.0 : 1.0 / (dx * dx);
    const double inv_dy2 = wave ? 0.0 : 1.0 / (dy * dy);
    const double courant_x = wave ? alpha * (dt / dx) : 0.0;
    const double courant_y = wave ? alpha * (dt / dy) : 0.0;
    const double rx = wave ? courant_x * courant_x : alpha * dt * inv_dx2;
    const double ry = wave ? courant_y * courant_y : alpha * dt * inv_dy2;
    const double cfl = wave ? rx + ry : alpha * dt * (inv_dx2 + inv_dy2);
    if (!isfinite(inv_dx2) || !isfinite(inv_dy2) || !isfinite(rx) || !isfinite(ry) ||
        !isfinite(cfl) || cfl > (wave ? 1.0 : 0.5)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t elem_sz = fp64 ? sizeof(double) : sizeof(float);
    uint64_t cells = 0U;
    uint64_t grid_bytes = 0U;
    uint64_t row_bytes = 0U;
    if (!sulfur_math_mul_u64(width, height, &cells) ||
        !sulfur_math_mul_u64(cells, elem_sz, &grid_bytes) ||
        !sulfur_math_mul_u64(width, elem_sz, &row_bytes) ||
        grid_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (sulfur_math_ranges_partial_overlap(initial, out, grid_bytes) ||
        (wave && sulfur_math_ranges_partial_overlap(previous, out, grid_bytes))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    if (steps == 0U) {
        const double started = sulfur_math_now();
        if (initial != out) {
            memcpy(out, initial, (size_t)grid_bytes);
        }
        if (context != NULL) {
            context->last_diagnostics = (sulfur_math_diagnostics){
                .path = SULFUR_MATH_EXECUTION_NATIVE,
                .elapsed_seconds = sulfur_math_now() - started,
            };
        }
        return SULFUR_STATUS_SUCCESS;
    }

    const double operation_started = sulfur_math_now();
    const double work_ops = (double)cells * (double)steps * 8.0;
    const uint64_t transfers = wave ? 3U : 2U;
    const uint64_t xfer = grid_bytes <= UINT64_MAX / transfers ? grid_bytes * transfers : UINT64_MAX;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_HEAT_DIFFUSION, (uint32_t)boundary + (wave ? 2U : 0U),
        fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32, cells, steps);
    const bool allow_multi = !force_heterogeneous && height > 1U;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable;
    char reason[128] = {0};
    sulfur_math_strategy strat = force_heterogeneous
        ? SULFUR_MATH_STRATEGY_SCHEDULED
        : sulfur_math_choose_strategy(context, strat_key, work_ops, xfer,
                                      allow_multi, allow_sched, reason, sizeof(reason));
    const char *exclusion = "";

    if (context != NULL && !context->scheduler_unavailable &&
        (force_heterogeneous || strat == SULFUR_MATH_STRATEGY_SCHEDULED)) {
        if (context->scheduler == NULL) {
            const sulfur_status st = sulfur_scheduler_create(&context->scheduler);
            if (st == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
                st == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
                context->scheduler_unavailable = true;
                if (force_heterogeneous) {
                    return SULFUR_STATUS_UNSUPPORTED;
                }
            } else if (st != SULFUR_STATUS_SUCCESS) {
                return st;
            }
        }
        if (context->scheduler != NULL) {
            const sulfur_compute_binding_description descs[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
                 .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
            };
            const sulfur_compute_program_description prog_desc = {
                .spirv = fp64 ? (const void *)sulfur_math_heat_diffusion_fp64_spirv :
                                (const void *)sulfur_math_heat_diffusion_fp32_spirv,
                .spirv_size = fp64 ? sizeof(sulfur_math_heat_diffusion_fp64_spirv) :
                                     sizeof(sulfur_math_heat_diffusion_fp32_spirv),
                .entry_point = "main",
                .bindings = descs,
                .binding_count = 2U,
                .push_constant_size = fp64 ? (uint32_t)sizeof(heat_push_f64) :
                                             (uint32_t)sizeof(heat_push_f32),
                .local_size = {16U, 16U, 1U},
                .shared_memory_bytes = (uint32_t)(18U * 18U * elem_sz),
                .required_features = {.float_64 = fp64},
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_HEAT_DIFFUSION_F64 :
                                                     SULFUR_MATH_PROG_HEAT_DIFFUSION_F32;
            if (sulfur_math_get_program(context, id, &prog_desc, &program) ==
                SULFUR_STATUS_SUCCESS) {
                const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ ((wave ? 721ULL : 720ULL) << 32U) ^
                                             ((uint64_t)width << 16U) ^ steps;
                size_t dev_indices[4] = {0};
                double dev_shares[4] = {0.0};
                size_t dev_count = 0U;
                const sulfur_status sel = sulfur_scheduler_select_devices(
                    context->scheduler, program, profile_key, height, grid_bytes,
                    grid_bytes <= UINT64_MAX / 2U ? grid_bytes * 2U : UINT64_MAX,
                    row_bytes * 2U, steps, !wave, wave ? 1U : 4U,
                    dev_indices, dev_shares, &dev_count);
                if (sel == SULFUR_STATUS_SUCCESS && dev_count > 0U) {
                    if (force_heterogeneous && dev_count == 1U &&
                        context->scheduler->count >= 2U && height >= 2U) {
                        size_t found = 0U;
                        for (size_t i = 0U; i < context->scheduler->count && found < 2U; ++i) {
                            sulfur_compute_pipeline *test_pipe = NULL;
                            const sulfur_device_information *di = &context->scheduler->devices[i].info;
                            if (grid_bytes <= di->limits.max_storage_buffer_range &&
                                sulfur_scheduler_resident_pipeline(context->scheduler, i, program,
                                                                   &test_pipe) ==
                                    SULFUR_STATUS_SUCCESS) {
                                dev_indices[found++] = i;
                            }
                        }
                        if (found >= 2U) {
                            dev_count = 2U;
                            dev_shares[0] = 0.6;
                            dev_shares[1] = 0.4;
                        }
                    }

                    if (force_heterogeneous) {
                        if (dev_count >= 2U) {
                            return heat_execute_hetero_resident(
                                context, program, dev_indices, dev_shares, dev_count, fp64,
                                initial, out, width, height, rx, ry, steps, boundary, row_bytes,
                                work_ops, profile_key, true, operation_started);
                        }
                        return heat_execute_single_resident(
                            context, program, dev_indices[0], fp64, initial, previous, out, width, height,
                            rx, ry, steps, boundary, grid_bytes, work_ops, profile_key,
                            operation_started);
                    }

                    if (dev_count >= 2U) {
                        const uint64_t dim_bucket = cells < (512ULL * 512ULL) ? 0U :
                                                    cells < (2048ULL * 2048ULL) ? 1U :
                                                    cells < (4096ULL * 4096ULL) ? 2U : 3U;
                        const uint64_t step_bucket = steps <= 10U ? 0U : steps <= 50U ? 1U : 2U;
                        const uint64_t variant_key = (0x720ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                                     (step_bucket << 8U) | dim_bucket;
                        const uint32_t cands[2] = {0U, 1U};
                        const uint32_t pref =
                            sulfur_math_variant_choose(context, variant_key, cands, 2U);
                        const uint32_t order[2] = {pref, pref == 0U ? 1U : 0U};
                        for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
                            const uint32_t cand = order[attempt];
                            const sulfur_status st = cand == 0U
                                ? heat_execute_single_resident(
                                      context, program, dev_indices[0], fp64, initial, previous, out, width,
                                      height, rx, ry, steps, boundary, grid_bytes, work_ops,
                                      profile_key, operation_started)
                                : heat_execute_hetero_resident(
                                      context, program, dev_indices, dev_shares, dev_count, fp64,
                                      initial, out, width, height, rx, ry, steps, boundary,
                                      row_bytes, work_ops, profile_key, false, operation_started);
                            if (st == SULFUR_STATUS_SUCCESS) {
                                const double rec = context->last_diagnostics.upload_seconds +
                                                   context->last_diagnostics.compute_host_seconds +
                                                   context->last_diagnostics.readback_seconds;
                                const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                                  context->last_diagnostics.initialization_seconds > 0.0005;
                                sulfur_math_variant_observe_ex(
                                    context, variant_key, cand,
                                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds,
                                    cold);
                                sulfur_math_observe_strategy(
                                    context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds,
                                    cold);
                                snprintf(context->last_diagnostics.selection_reason,
                                         sizeof(context->last_diagnostics.selection_reason),
                                         "%s", reason);
                                return SULFUR_STATUS_SUCCESS;
                            }
                            if (st != SULFUR_STATUS_UNSUPPORTED) {
                                return st;
                            }
                            sulfur_math_variant_mark_unavailable(context, variant_key, cand);
                        }
                    } else {
                        const sulfur_status st = heat_execute_single_resident(
                            context, program, dev_indices[0], fp64, initial, previous, out, width, height,
                            rx, ry, steps, boundary, grid_bytes, work_ops, profile_key,
                            operation_started);
                        if (st == SULFUR_STATUS_SUCCESS) {
                            const double rec = context->last_diagnostics.upload_seconds +
                                               context->last_diagnostics.compute_host_seconds +
                                               context->last_diagnostics.readback_seconds;
                            const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                              context->last_diagnostics.initialization_seconds > 0.0005;
                            sulfur_math_observe_strategy(
                                context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                            snprintf(context->last_diagnostics.selection_reason,
                                     sizeof(context->last_diagnostics.selection_reason),
                                     "%s", reason);
                            return SULFUR_STATUS_SUCCESS;
                        }
                        if (st != SULFUR_STATUS_UNSUPPORTED) {
                            return st;
                        }
                    }
                } else if (force_heterogeneous) {
                    return sel == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : sel;
                }
            }
        }
        if (!force_heterogeneous) {
            sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
            exclusion = "scheduled-heat-unsupported";
            strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
        }
    } else if (force_heterogeneous) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double native_started = sulfur_math_now();
    void *tmp = NULL;
    if (wave || steps > 1U || initial == out) {
        tmp = malloc((size_t)grid_bytes);
        if (tmp == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }

    const void *cur = initial;
    void *dst = NULL;
    if (wave) {
        memcpy(tmp, initial, (size_t)grid_bytes);
        if (previous != out) {
            memcpy(out, previous, (size_t)grid_bytes);
        }
        cur = tmp;
        dst = out;
    } else if (initial == out) {
        dst = tmp;
    } else {
        dst = (steps & 1U) != 0U ? out : tmp;
    }

    sulfur_native_pool *pool = (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi)
        ? sulfur_math_get_native_pool(context) : NULL;
    const bool use_mt = pool != NULL && sulfur_native_pool_size(pool) > 1U;
    uint32_t workers_used = 1U;

    for (uint32_t s = 0U; s < steps; ++s) {
        if (use_mt) {
            heat_mt_args args = {
                .fp64 = fp64,
                .wave = wave,
                .src = cur,
                .dst = dst,
                .width = width,
                .height = height,
                .rx = rx,
                .ry = ry,
                .boundary = boundary,
            };
            workers_used = sulfur_scheduler_native_for(
                pool, height, work_ops / steps, heat_mt_fn, &args);
        } else if (fp64) {
            heat_step_cpu_f64_range(cur, dst, width, height, 0U, height, rx, ry, boundary, wave);
        } else {
            heat_step_cpu_f32_range(cur, dst, width, height, 0U, height,
                                    (float)rx, (float)ry, boundary, wave);
        }
        cur = dst;
        dst = (dst == out) ? tmp : out;
    }

    if (cur != out) {
        memcpy(out, cur, (size_t)grid_bytes);
    }
    free(tmp);

    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_HEAT_DIFFUSION, fp64, work_ops, xfer,
                                 native_elapsed, workers_used,
                                 wave ? "native-wave" : (workers_used > 1U ? "native-multi-heat" : "native-single-heat"),
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_heat_diffusion_2d_heterogeneous(sulfur_math_context *context,
                                                     bool fp64,
                                                     const void *initial,
                                                     void *out,
                                                     uint32_t width,
                                                     uint32_t height,
                                                     double alpha,
                                                     double dx,
                                                     double dy,
                                                     double dt,
                                                     uint32_t steps,
                                                     sulfur_heat_boundary boundary)
{
    return heat_run_internal(context, fp64, initial, NULL, out, width, height, alpha, dx, dy, dt,
                             steps, boundary, true);
}

sulfur_status sulfur_heat_diffusion_2d_f32(sulfur_math_context *context,
                                           const float *initial,
                                           float *out,
                                           uint32_t width,
                                           uint32_t height,
                                           float alpha,
                                           float dx,
                                           float dy,
                                           float dt,
                                           uint32_t steps,
                                           sulfur_heat_boundary boundary)
{
    return heat_run_internal(context, false, initial, NULL, out, width, height,
                             (double)alpha, (double)dx, (double)dy, (double)dt,
                             steps, boundary, false);
}

sulfur_status sulfur_heat_diffusion_2d_f64(sulfur_math_context *context,
                                           const double *initial,
                                           double *out,
                                           uint32_t width,
                                           uint32_t height,
                                           double alpha,
                                           double dx,
                                           double dy,
                                           double dt,
                                           uint32_t steps,
                                           sulfur_heat_boundary boundary)
{
    return heat_run_internal(context, true, initial, NULL, out, width, height,
                             alpha, dx, dy, dt, steps, boundary, false);
}

sulfur_status sulfur_acoustic_wave_2d_f32(sulfur_math_context *context, const float *current, const float *previous,
                                         float *out, uint32_t width, uint32_t height, float speed,
                                         float dx, float dy, float dt, uint32_t steps, sulfur_heat_boundary boundary)
{
    if (previous == NULL || speed <= 0.0f || dt <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return heat_run_internal(context, false, current, previous, out, width, height, speed, dx, dy, dt,
                             steps, boundary, false);
}

sulfur_status sulfur_acoustic_wave_2d_f64(sulfur_math_context *context, const double *current, const double *previous,
                                         double *out, uint32_t width, uint32_t height, double speed,
                                         double dx, double dy, double dt, uint32_t steps, sulfur_heat_boundary boundary)
{
    if (previous == NULL || speed <= 0.0 || dt <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return heat_run_internal(context, true, current, previous, out, width, height, speed, dx, dy, dt,
                             steps, boundary, false);
}
