#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/physics/nbody_fp32.inc"
#include "src/math/physics/nbody_fp64.inc"

typedef struct nbody_push_f32 {
    uint32_t first;
    uint32_t count;
    uint32_t total;
    uint32_t pad;
    float g;
    float softening_sq;
    float dt;
    float pad2;
} nbody_push_f32;

typedef struct nbody_push_f64 {
    uint32_t first;
    uint32_t count;
    uint32_t total;
    uint32_t pad;
    double g;
    double softening_sq;
    double dt;
    double pad2;
} nbody_push_f64;

typedef struct nbody_state {
    uint32_t total;
    bool fp64;
    double g;
    double softening_sq;
    double dt;
} nbody_state;

static sulfur_status nbody_partition(void *user, uint64_t first, uint32_t count,
                                     void *push, uint32_t size, uint32_t workgroups[3])
{
    const nbody_state *state = user;
    if (state->fp64) {
        if (size != sizeof(nbody_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        nbody_push_f64 *p = push;
        p->first = (uint32_t)first;
        p->count = count;
        p->total = state->total;
        p->pad = 0U;
        p->g = state->g;
        p->softening_sq = state->softening_sq;
        p->dt = state->dt;
        p->pad2 = 0.0;
    } else {
        if (size != sizeof(nbody_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        nbody_push_f32 *p = push;
        p->first = (uint32_t)first;
        p->count = count;
        p->total = state->total;
        p->pad = 0U;
        p->g = (float)state->g;
        p->softening_sq = (float)state->softening_sq;
        p->dt = (float)state->dt;
        p->pad2 = 0.0f;
    }
    workgroups[0] = (count - 1U) / 128U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static void pack_nbody_host(bool fp64, uint64_t count, const void *positions,
                            const void *velocities, const void *masses,
                            void *pos_vec4, void *vel_vec4)
{
    if (fp64) {
        const sulfur_vec3d *p = positions;
        const sulfur_vec3d *v = velocities;
        const double *m = masses;
        double *pa = pos_vec4;
        double *va = vel_vec4;
        for (uint64_t i = 0U; i < count; ++i) {
            pa[i * 4U + 0U] = p[i].x;
            pa[i * 4U + 1U] = p[i].y;
            pa[i * 4U + 2U] = p[i].z;
            pa[i * 4U + 3U] = m[i];
            va[i * 4U + 0U] = v[i].x;
            va[i * 4U + 1U] = v[i].y;
            va[i * 4U + 2U] = v[i].z;
            va[i * 4U + 3U] = 0.0;
        }
    } else {
        const sulfur_vec3f *p = positions;
        const sulfur_vec3f *v = velocities;
        const float *m = masses;
        float *pa = pos_vec4;
        float *va = vel_vec4;
        for (uint64_t i = 0U; i < count; ++i) {
            pa[i * 4U + 0U] = p[i].x;
            pa[i * 4U + 1U] = p[i].y;
            pa[i * 4U + 2U] = p[i].z;
            pa[i * 4U + 3U] = m[i];
            va[i * 4U + 0U] = v[i].x;
            va[i * 4U + 1U] = v[i].y;
            va[i * 4U + 2U] = v[i].z;
            va[i * 4U + 3U] = 0.0f;
        }
    }
}

static void unpack_nbody_host(bool fp64, uint64_t count, const void *pos_vec4,
                              const void *vel_vec4, void *positions, void *velocities)
{
    if (fp64) {
        sulfur_vec3d *p = positions;
        sulfur_vec3d *v = velocities;
        const double *pa = pos_vec4;
        const double *va = vel_vec4;
        for (uint64_t i = 0U; i < count; ++i) {
            p[i] = (sulfur_vec3d){pa[i * 4U + 0U], pa[i * 4U + 1U], pa[i * 4U + 2U]};
            v[i] = (sulfur_vec3d){va[i * 4U + 0U], va[i * 4U + 1U], va[i * 4U + 2U]};
        }
    } else {
        sulfur_vec3f *p = positions;
        sulfur_vec3f *v = velocities;
        const float *pa = pos_vec4;
        const float *va = vel_vec4;
        for (uint64_t i = 0U; i < count; ++i) {
            p[i] = (sulfur_vec3f){pa[i * 4U + 0U], pa[i * 4U + 1U], pa[i * 4U + 2U]};
            v[i] = (sulfur_vec3f){va[i * 4U + 0U], va[i * 4U + 1U], va[i * 4U + 2U]};
        }
    }
}

static void record_resident_nbody_profile(sulfur_math_context *context, bool fp64,
                                          double work_ops, uint64_t xfer_bytes,
                                          double elapsed_s, double upload_s, double readback_s,
                                          double compute_host_s, double compute_dev_s,
                                          bool has_dev_time)
{
    if (context == NULL || !(work_ops > 0.0) || !(elapsed_s > 0.0)) {
        return;
    }
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_NBODY][fp64 ? 1U : 0U];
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

static sulfur_status nbody_execute_resident(sulfur_math_context *context,
                                            sulfur_compute_program *program,
                                            bool fp64, uint64_t count,
                                            void *positions, void *velocities, const void *masses,
                                            double g, double softening, double dt, uint32_t steps,
                                            bool force_heterogeneous, double operation_started)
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
    const uint64_t vec4_bytes = fp64 ? (4U * sizeof(double)) : (4U * sizeof(float));
    const uint64_t buf_bytes = count * vec4_bytes;
    const double step_ops = (double)count * (double)count * 20.0;

    const uint64_t nbody_profile_key = ((uint64_t)fp64 << 48U) ^ (700ULL << 32U) ^ steps;
    size_t dev_indices[4] = {0};
    double dev_shares[4] = {0.0};
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, program, nbody_profile_key, count, buf_bytes, buf_bytes * 4U,
        buf_bytes, steps, true, 4U, dev_indices, dev_shares, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : status;
    }
    if (force_heterogeneous && dev_count == 1U && context->scheduler->count >= 2U && count >= 2U) {
        /* Collect up to 2 compatible devices for explicit heterogeneous integration verification */
        size_t found = 0U;
        for (size_t i = 0U; i < context->scheduler->count && found < 2U; ++i) {
            sulfur_compute_pipeline *test_pipe = NULL;
            if (sulfur_scheduler_resident_pipeline(context->scheduler, i, program, &test_pipe) ==
                SULFUR_STATUS_SUCCESS) {
                dev_indices[found++] = i;
            }
        }
        if (found >= 2U) {
            dev_count = 2U;
            dev_shares[0] = 0.75;
            dev_shares[1] = 0.25;
        }
    }

    void *pos_host = malloc((size_t)buf_bytes);
    void *vel_host = malloc((size_t)buf_bytes);
    if (pos_host == NULL || vel_host == NULL) {
        free(pos_host);
        free(vel_host);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    pack_nbody_host(fp64, count, positions, velocities, masses, pos_host, vel_host);

    const double setup_started = sulfur_math_now();
    uint64_t allocs = 0U, reuses = 0U;
    double upload_s = 0.0, readback_s = 0.0, compute_host_s = 0.0, compute_dev_s = 0.0;
    uint64_t up_bytes = 0U, dn_bytes = 0U, cross_bytes = 0U;
    uint64_t submissions = 0U, dispatches = 0U, barriers = 0U;
    bool has_dev_time = true;

    if (dev_count == 1U) {
        const size_t d = dev_indices[0];
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(pos_host); free(vel_host);
            return status;
        }
        sulfur_scheduler_resident_begin(context->scheduler, d);
        sulfur_buffer *bufs[4] = {NULL};
        for (uint32_t s = 0U; s < 4U && status == SULFUR_STATUS_SUCCESS; ++s) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, s, buf_bytes,
                                                       &bufs[s], &allocs, &reuses);
        }
        const double setup_s = sulfur_math_now() - setup_started;
        if (status != SULFUR_STATUS_SUCCESS) {
            free(pos_host); free(vel_host);
            return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
        }

        const double run_started = sulfur_math_now();
        status = sulfur_scheduler_resident_upload(context->scheduler, d, 0U, pos_host, 0U,
                                                  buf_bytes, &upload_s, &up_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_upload(context->scheduler, d, 1U, vel_host, 0U,
                                                      buf_bytes, &upload_s, &up_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const uint32_t wgx = ((uint32_t)count - 1U) / 128U + 1U;
            nbody_push_f32 push32 = {
                .first = 0U, .count = (uint32_t)count, .total = (uint32_t)count,
                .g = (float)g, .softening_sq = (float)(softening * softening), .dt = (float)dt,
            };
            nbody_push_f64 push64 = {
                .first = 0U, .count = (uint32_t)count, .total = (uint32_t)count,
                .g = g, .softening_sq = softening * softening, .dt = dt,
            };
            const void *push_ptr = fp64 ? (const void *)&push64 : (const void *)&push32;
            const uint32_t push_sz = fp64 ? (uint32_t)sizeof(push64) : (uint32_t)sizeof(push32);
            const sulfur_compute_buffer_binding ping[4] = {
                {.binding = 0U, .buffer = bufs[0], .size = buf_bytes},
                {.binding = 1U, .buffer = bufs[1], .size = buf_bytes},
                {.binding = 2U, .buffer = bufs[2], .size = buf_bytes},
                {.binding = 3U, .buffer = bufs[3], .size = buf_bytes},
            };
            const sulfur_compute_buffer_binding pong[4] = {
                {.binding = 0U, .buffer = bufs[2], .size = buf_bytes},
                {.binding = 1U, .buffer = bufs[3], .size = buf_bytes},
                {.binding = 2U, .buffer = bufs[0], .size = buf_bytes},
                {.binding = 3U, .buffer = bufs[1], .size = buf_bytes},
            };
            sulfur_compute_stage *stages = calloc(steps, sizeof(*stages));
            if (stages == NULL) {
                free(pos_host); free(vel_host);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (uint32_t s = 0U; s < steps; ++s) {
                stages[s] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = (s & 1U) == 0U ? ping : pong,
                        .binding_count = 4U,
                        .push_constants = push_ptr,
                        .push_constant_size = push_sz,
                        .workgroups = {wgx, 1U, 1U},
                    },
                    .dependencies = s == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                        : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                           SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
                };
            }
            const sulfur_compute_batch batch = {
                .stages = stages,
                .stage_count = steps,
                .measure_stages = false,
            };
            sulfur_compute_timing timing = {0};
            status = sulfur_compute_execute_batch(&batch, &timing);
            free(stages);
            if (status == SULFUR_STATUS_SUCCESS) {
                compute_host_s = timing.complete_host_seconds;
                compute_dev_s = timing.device_time_available ? timing.device_seconds : 0.0;
                has_dev_time = timing.device_time_available;
                submissions = 1U;
                dispatches = steps;
                barriers = timing.barrier_count;
                const uint32_t out_p = (steps & 1U) != 0U ? 2U : 0U;
                const uint32_t out_v = (steps & 1U) != 0U ? 3U : 1U;
                sulfur_scheduler_resident_mark_written(context->scheduler, d, out_p, buf_bytes);
                sulfur_scheduler_resident_mark_written(context->scheduler, d, out_v, buf_bytes);
                status = sulfur_scheduler_resident_readback(context->scheduler, d, out_p, pos_host,
                                                            0U, buf_bytes, &readback_s, &dn_bytes);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_scheduler_resident_readback(context->scheduler, d, out_v,
                                                                vel_host, 0U, buf_bytes,
                                                                &readback_s, &dn_bytes);
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            unpack_nbody_host(fp64, count, pos_host, vel_host, positions, velocities);
            const double total_elapsed = sulfur_math_now() - operation_started;
            const double recurring_s = sulfur_math_now() - run_started;
            sulfur_memory_stats mem = {0};
            (void)sulfur_device_memory_stats(context->scheduler->devices[d].device, &mem);
            const uint64_t stg_bytes = context->scheduler->devices[d].resident_staging_capacity * 2U;
            context->last_diagnostics = (sulfur_math_diagnostics){
                .path = SULFUR_MATH_EXECUTION_SCHEDULED,
                .elapsed_seconds = total_elapsed,
                .initialization_seconds = setup_s,
                .upload_seconds = upload_s,
                .compute_host_seconds = compute_host_s,
                .compute_device_seconds = compute_dev_s,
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
                .active_buffer_bytes = buf_bytes * 4U,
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
                     sizeof(context->last_diagnostics.variant), "batched-resident-nbody");
            sulfur_scheduler_resident_observe(context->scheduler, d, program, nbody_profile_key,
                                              count, upload_s, compute_host_s, compute_dev_s,
                                              readback_s, has_dev_time);
            record_resident_nbody_profile(context, fp64, step_ops * (double)steps,
                                          up_bytes + dn_bytes, recurring_s, upload_s, readback_s,
                                          compute_host_s, compute_dev_s, has_dev_time);
        }
        free(pos_host);
        free(vel_host);
        return status;
    }

    /* Heterogeneous multi-device resident execution:
     * Each device owns its velocity ping-pong buffers permanently on-device across all steps,
     * and exchanges ONLY updated position slices between devices each step. */
    uint64_t slice_first[4] = {0};
    uint64_t slice_count[4] = {0};
    uint64_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        slice_first[i] = assigned;
        if (i + 1U == dev_count) {
            slice_count[i] = count - assigned;
        } else {
            uint64_t c = (uint64_t)llround((double)count * dev_shares[i]);
            if (c == 0U) c = 1U;
            if (assigned + c >= count) c = count - assigned - (dev_count - 1U - i);
            slice_count[i] = c;
        }
        assigned += slice_count[i];
    }

    sulfur_compute_pipeline *pipes[4] = {NULL};
    sulfur_buffer *dev_pos_full[4] = {NULL};
    sulfur_buffer *dev_vel_a[4] = {NULL};
    sulfur_buffer *dev_pos_out[4] = {NULL};
    sulfur_buffer *dev_vel_b[4] = {NULL};
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t sbytes = slice_count[i] * vec4_bytes;
        sulfur_scheduler_resident_begin(context->scheduler, d);
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipes[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 0U, buf_bytes,
                                                       &dev_pos_full[i], &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 1U, sbytes,
                                                       &dev_vel_a[i], &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 2U, sbytes,
                                                       &dev_pos_out[i], &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, 3U, sbytes,
                                                       &dev_vel_b[i], &allocs, &reuses);
        }
    }
    const double setup_s = sulfur_math_now() - setup_started;
    if (status != SULFUR_STATUS_SUCCESS) {
        free(pos_host); free(vel_host);
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    const double run_started = sulfur_math_now();
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t off = slice_first[i] * vec4_bytes;
        const uint64_t sbytes = slice_count[i] * vec4_bytes;
        status = sulfur_scheduler_resident_upload(context->scheduler, d, 0U, pos_host, 0U,
                                                  buf_bytes, &upload_s, &up_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_upload(context->scheduler, d, 1U,
                                                      (const char *)vel_host + (size_t)off, 0U,
                                                      sbytes, &upload_s, &up_bytes);
        }
    }

    for (uint32_t s = 0U; s < steps && status == SULFUR_STATUS_SUCCESS; ++s) {
        sulfur_compute_execution *execs[4] = {NULL};
        const bool odd = (s & 1U) != 0U;
        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint64_t sbytes = slice_count[i] * vec4_bytes;
            const uint32_t wgx = ((uint32_t)slice_count[i] - 1U) / 128U + 1U;
            nbody_push_f32 push32 = {
                .first = (uint32_t)slice_first[i], .count = (uint32_t)slice_count[i],
                .total = (uint32_t)count, .g = (float)g,
                .softening_sq = (float)(softening * softening), .dt = (float)dt,
            };
            nbody_push_f64 push64 = {
                .first = (uint32_t)slice_first[i], .count = (uint32_t)slice_count[i],
                .total = (uint32_t)count, .g = g,
                .softening_sq = softening * softening, .dt = dt,
            };
            const sulfur_compute_buffer_binding bindings[4] = {
                {.binding = 0U, .buffer = dev_pos_full[i], .size = buf_bytes},
                {.binding = 1U, .buffer = odd ? dev_vel_b[i] : dev_vel_a[i], .size = sbytes},
                {.binding = 2U, .buffer = dev_pos_out[i], .size = sbytes},
                {.binding = 3U, .buffer = odd ? dev_vel_a[i] : dev_vel_b[i], .size = sbytes},
            };
            const sulfur_compute_dispatch dispatch = {
                .bindings = bindings,
                .binding_count = 4U,
                .push_constants = fp64 ? (const void *)&push64 : (const void *)&push32,
                .push_constant_size = fp64 ? (uint32_t)sizeof(push64) : (uint32_t)sizeof(push32),
                .workgroups = {wgx, 1U, 1U},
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
            const size_t d = dev_indices[i];
            const uint64_t sbytes = slice_count[i] * vec4_bytes;
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 2U, sbytes);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, odd ? 1U : 3U, sbytes);
        }
        if (s + 1U < steps) {
            /* Synchronize updated global positions across participating devices */
            for (size_t src = 0U; src < dev_count && status == SULFUR_STATUS_SUCCESS; ++src) {
                const uint64_t off = slice_first[src] * vec4_bytes;
                const uint64_t sbytes = slice_count[src] * vec4_bytes;
                for (size_t dst = 0U; dst < dev_count && status == SULFUR_STATUS_SUCCESS; ++dst) {
                    status = sulfur_scheduler_resident_exchange(
                        context->scheduler, dev_indices[src], 2U, dev_indices[dst], 0U,
                        0U, off, sbytes, &upload_s, &cross_bytes);
                }
            }
        }
    }

    const uint32_t final_vel_slot = (steps & 1U) != 0U ? 3U : 1U;
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t off = slice_first[i] * vec4_bytes;
        const uint64_t sbytes = slice_count[i] * vec4_bytes;
        status = sulfur_scheduler_resident_readback(context->scheduler, d, 2U,
                                                    (char *)pos_host + (size_t)off, 0U, sbytes,
                                                    &readback_s, &dn_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_readback(context->scheduler, d, final_vel_slot,
                                                        (char *)vel_host + (size_t)off, 0U, sbytes,
                                                        &readback_s, &dn_bytes);
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        unpack_nbody_host(fp64, count, pos_host, vel_host, positions, velocities);
        const double total_elapsed = sulfur_math_now() - operation_started;
        const double recurring_s = sulfur_math_now() - run_started;
        uint64_t peak = 0U, retained = 0U, active_bytes = 0U, stg_bytes = 0U;
        for (size_t i = 0U; i < dev_count; ++i) {
            const size_t d = dev_indices[i];
            sulfur_memory_stats mem = {0};
            (void)sulfur_device_memory_stats(context->scheduler->devices[d].device, &mem);
            peak += mem.peak_allocated_bytes;
            retained += mem.allocated_bytes;
            active_bytes += buf_bytes + slice_count[i] * vec4_bytes * 3U;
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
                 sizeof(context->last_diagnostics.variant), "hetero-resident-nbody");
        if (!force_heterogeneous) {
            for (size_t i = 0U; i < dev_count; ++i) {
                sulfur_scheduler_resident_observe(context->scheduler, dev_indices[i], program,
                                                  nbody_profile_key, slice_count[i],
                                                  upload_s / (double)dev_count, compute_host_s,
                                                  compute_dev_s / (double)dev_count,
                                                  readback_s / (double)dev_count, has_dev_time);
            }
            record_resident_nbody_profile(context, fp64, step_ops * (double)steps,
                                          up_bytes + dn_bytes + cross_bytes, recurring_s,
                                          upload_s, readback_s, compute_host_s, compute_dev_s,
                                          has_dev_time);
        }
    }
    free(pos_host);
    free(vel_host);
    return status;
}

typedef struct nbody_mt_args {
    bool fp64;
    uint64_t count;
    const void *p_in;
    void *p_out;
    void *velocities;
    const void *masses;
    double g;
    double softening;
    double dt;
} nbody_mt_args;

static void nbody_mt_step_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    const nbody_mt_args *a = raw;
    if (a->fp64) {
        const sulfur_vec3d *p = a->p_in;
        sulfur_vec3d *next_p = a->p_out;
        sulfur_vec3d *v = a->velocities;
        const double *m = a->masses;
        const double eps2 = a->softening * a->softening;
        const double gdt = a->g * a->dt;
        const double dt = a->dt;
        for (uint64_t i = start; i < end; ++i) {
            double ax = 0.0, ay = 0.0, az = 0.0;
            const double px = p[i].x, py = p[i].y, pz = p[i].z;
            for (uint64_t j = 0U; j < a->count; ++j) {
                const double dx = p[j].x - px, dy = p[j].y - py, dz = p[j].z - pz;
                const double dist2 = dx * dx + dy * dy + dz * dz + eps2;
                const double inv = 1.0 / sqrt(dist2);
                const double inv3 = inv * inv * inv * m[j];
                ax += dx * inv3;
                ay += dy * inv3;
                az += dz * inv3;
            }
            v[i].x += ax * gdt;
            v[i].y += ay * gdt;
            v[i].z += az * gdt;
            next_p[i].x = px + v[i].x * dt;
            next_p[i].y = py + v[i].y * dt;
            next_p[i].z = pz + v[i].z * dt;
        }
    } else {
        const sulfur_vec3f *p = a->p_in;
        sulfur_vec3f *next_p = a->p_out;
        sulfur_vec3f *v = a->velocities;
        const float *m = a->masses;
        const float gdt = (float)(a->g * a->dt);
        const float dtf = (float)a->dt;
        const float eps2 = (float)(a->softening * a->softening);
        for (uint64_t i = start; i < end; ++i) {
            float ax = 0.0f, ay = 0.0f, az = 0.0f;
            const float px = p[i].x, py = p[i].y, pz = p[i].z;
            for (uint64_t j = 0U; j < a->count; ++j) {
                const float dx = p[j].x - px, dy = p[j].y - py, dz = p[j].z - pz;
                const float dist2 = dx * dx + dy * dy + dz * dz + eps2;
                const float inv = 1.0f / sqrtf(dist2);
                const float inv3 = inv * inv * inv * m[j];
                ax += dx * inv3;
                ay += dy * inv3;
                az += dz * inv3;
            }
            v[i].x += ax * gdt;
            v[i].y += ay * gdt;
            v[i].z += az * gdt;
            next_p[i].x = px + v[i].x * dtf;
            next_p[i].y = py + v[i].y * dtf;
            next_p[i].z = pz + v[i].z * dtf;
        }
    }
}

static sulfur_status nbody_run_internal(sulfur_math_context *context, bool fp64, uint64_t count,
                                        void *positions, void *velocities, const void *masses,
                                        double g, double softening, double dt, uint32_t steps,
                                        bool force_heterogeneous)
{
    if (positions == NULL || velocities == NULL || masses == NULL || count == 0U || steps == 0U ||
        !isfinite(g) || !isfinite(softening) || !isfinite(dt) || softening <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t vec4_bytes = fp64 ? (4U * sizeof(double)) : (4U * sizeof(float));
    uint64_t buf_bytes = 0U;
    if (!sulfur_math_mul_u64(count, vec4_bytes, &buf_bytes) || buf_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double step_ops = (double)count * (double)count * 20.0;
    const double total_work_ops = step_ops * (double)steps;
    const uint64_t xfer = buf_bytes * 4U;

    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_NBODY, 0U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        count, steps);
    const bool allow_multi = !force_heterogeneous && count >= 64U && total_work_ops >= 2.0e5;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable &&
                             count <= UINT32_MAX;
    char reason[128] = {0};
    sulfur_math_strategy strat = force_heterogeneous
        ? SULFUR_MATH_STRATEGY_SCHEDULED
        : sulfur_math_choose_strategy(context, strat_key, total_work_ops, xfer,
                                      allow_multi, allow_sched, reason, sizeof(reason));
    const char *exclusion = "";

    if (count <= UINT32_MAX &&
        (force_heterogeneous || strat == SULFUR_MATH_STRATEGY_SCHEDULED)) {
        const sulfur_compute_binding_desc descs[4] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_nbody_fp64_spirv :
                            (const void *)sulfur_math_nbody_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_nbody_fp64_spirv) :
                                 sizeof(sulfur_math_nbody_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 4U,
            .push_constant_size = fp64 ? (uint32_t)sizeof(nbody_push_f64) :
                                         (uint32_t)sizeof(nbody_push_f32),
            .local_size = {128U, 1U, 1U},
            .shared_memory_bytes = (uint32_t)(128U * vec4_bytes),
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_NBODY_F64 :
                                                 SULFUR_MATH_PROG_NBODY_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const uint64_t body_bucket = count < 1024U ? 0U : count < 4096U ? 1U :
                                         count < 16384U ? 2U : 3U;
            const uint64_t step_bucket = steps == 1U ? 0U : steps <= 10U ? 1U : 2U;
            const uint64_t variant_key = (0x700ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                         (step_bucket << 8U) | body_bucket;
            const uint32_t cands[2] = {0U, 1U}; /* 0 = resident, 1 = partitioned */
            const uint32_t pref = (force_heterogeneous || steps > 1U)
                ? 0U : sulfur_math_variant_choose(context, variant_key, cands, 2U);
            const uint32_t order[2] = {pref, pref == 0U ? 1U : 0U};
            const uint32_t tries = force_heterogeneous ? 1U : 2U;
            for (uint32_t attempt = 0U; attempt < tries; ++attempt) {
                if (order[attempt] == 0U) {
                    const sulfur_status resident = nbody_execute_resident(
                        context, program, fp64, count, positions, velocities, masses,
                        g, softening, dt, steps, force_heterogeneous, operation_started);
                    if (resident == SULFUR_STATUS_SUCCESS) {
                        if (!force_heterogeneous) {
                            const double rec = context->last_diagnostics.upload_seconds +
                                               context->last_diagnostics.compute_host_seconds +
                                               context->last_diagnostics.readback_seconds;
                            const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                              context->last_diagnostics.initialization_seconds > 0.0005;
                            sulfur_math_variant_observe_ex(
                                context, variant_key, 0U,
                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                            sulfur_math_observe_strategy(
                                context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                            snprintf(context->last_diagnostics.selection_reason,
                                     sizeof(context->last_diagnostics.selection_reason),
                                     "%s", reason);
                        }
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (resident != SULFUR_STATUS_UNSUPPORTED || force_heterogeneous) {
                        return resident;
                    }
                    sulfur_math_variant_mark_unavailable(context, variant_key, 0U);
                } else {
                    void *pos_a = malloc((size_t)buf_bytes);
                    void *vel_a = malloc((size_t)buf_bytes);
                    void *pos_b = malloc((size_t)buf_bytes);
                    void *vel_b = malloc((size_t)buf_bytes);
                    if (pos_a == NULL || vel_a == NULL || pos_b == NULL || vel_b == NULL) {
                        free(pos_a); free(vel_a); free(pos_b); free(vel_b);
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    pack_nbody_host(fp64, count, positions, velocities, masses, pos_a, vel_a);
                    nbody_state state = {
                        .total = (uint32_t)count, .fp64 = fp64, .g = g,
                        .softening_sq = softening * softening, .dt = dt,
                    };
                    sulfur_status sched = SULFUR_STATUS_SUCCESS;
                    void *cur_p = pos_a, *cur_v = vel_a, *nxt_p = pos_b, *nxt_v = vel_b;
                    sulfur_math_begin_operation(context);
                    for (uint32_t s = 0U; s < steps; ++s) {
                        const sulfur_scheduler_binding bindings[4] = {
                            {.binding = 0U, .input = cur_p, .shared_bytes = buf_bytes},
                            {.binding = 1U, .input = cur_v, .bytes_per_element = vec4_bytes},
                            {.binding = 2U, .output = nxt_p, .bytes_per_element = vec4_bytes},
                            {.binding = 3U, .output = nxt_v, .bytes_per_element = vec4_bytes},
                        };
                        const sulfur_scheduler_workload workload = {
                            .program = program, .element_count = count, .bindings = bindings,
                            .binding_count = 4U, .partition = nbody_partition, .user = &state,
                            .profile_key = ((uint64_t)fp64 << 48U) ^ (700ULL << 32U) ^ count,
                        };
                        sched = sulfur_math_execute_scheduled(
                            context, SULFUR_MATH_CLASS_NBODY, fp64, step_ops, xfer, &workload);
                        if (sched != SULFUR_STATUS_SUCCESS) {
                            break;
                        }
                        void *tp = cur_p; cur_p = nxt_p; nxt_p = tp;
                        void *tv = cur_v; cur_v = nxt_v; nxt_v = tv;
                    }
                    if (sched == SULFUR_STATUS_SUCCESS) {
                        unpack_nbody_host(fp64, count, cur_p, cur_v, positions, velocities);
                        free(pos_a); free(vel_a); free(pos_b); free(vel_b);
                        sulfur_math_end_operation(context, operation_started);
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.0005 ||
                                          context->last_diagnostics.participating_devices > 1U;
                        sulfur_math_variant_observe_ex(
                            context, variant_key, 1U,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        sulfur_math_observe_strategy(
                            context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        snprintf(context->last_diagnostics.variant,
                                 sizeof(context->last_diagnostics.variant), "partitioned-nbody");
                        snprintf(context->last_diagnostics.selection_reason,
                                 sizeof(context->last_diagnostics.selection_reason),
                                 "%s", reason);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    sulfur_math_end_operation(context, operation_started);
                    free(pos_a); free(vel_a); free(pos_b); free(vel_b);
                    if (sched != SULFUR_STATUS_UNSUPPORTED) {
                        return sched;
                    }
                    sulfur_math_variant_mark_unavailable(context, variant_key, 1U);
                }
            }
        }
        if (!force_heterogeneous) {
            sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
            exclusion = "scheduled-nbody-unsupported";
            strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
        }
    }

    const double started = sulfur_math_now();
    sulfur_native_pool *pool = (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi)
        ? sulfur_math_get_native_pool(context) : NULL;
    const bool use_mt = pool != NULL && sulfur_native_pool_size(pool) > 1U;
    uint32_t workers_used = 1U;

    const uint64_t pos_bytes = count * (fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    void *next_p = malloc((size_t)pos_bytes);
    if (next_p == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    nbody_mt_args args = {
        .fp64 = fp64,
        .count = count,
        .p_in = positions,
        .p_out = next_p,
        .velocities = velocities,
        .masses = masses,
        .g = g,
        .softening = softening,
        .dt = dt,
    };
    for (uint32_t s = 0U; s < steps; ++s) {
        if (use_mt) {
            workers_used = sulfur_native_pool_parallel_for(
                pool, count, 16U, nbody_mt_step_fn, &args);
        } else {
            nbody_mt_step_fn(&args, 0U, count, 0U);
        }
        memcpy(positions, next_p, (size_t)pos_bytes);
    }
    free(next_p);
    const double native_elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_NBODY, fp64, total_work_ops,
                                 xfer * steps, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-nbody" : "native-single-nbody",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nbody_step_heterogeneous(sulfur_math_context *context, bool fp64,
                                              uint64_t count, void *positions, void *velocities,
                                              const void *masses, double g, double softening,
                                              double dt, uint32_t steps)
{
    return nbody_run_internal(context, fp64, count, positions, velocities, masses,
                              g, softening, dt, steps, true);
}

sulfur_status sulfur_nbody_step_f32(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3f *positions, sulfur_vec3f *velocities,
                                    const float *masses, float g, float softening,
                                    float dt, uint32_t steps)
{
    return nbody_run_internal(context, false, count, positions, velocities, masses,
                              (double)g, (double)softening, (double)dt, steps, false);
}

sulfur_status sulfur_nbody_step_f64(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3d *positions, sulfur_vec3d *velocities,
                                    const double *masses, double g, double softening,
                                    double dt, uint32_t steps)
{
    return nbody_run_internal(context, true, count, positions, velocities, masses,
                              g, softening, dt, steps, false);
}

static void circles_solve_f32(sulfur_vec2f *positions, sulfur_vec2f *velocities,
                              const float *radii, const float *inverse_masses,
                              uint32_t count, const sulfur_circle_step_config_f32 *config)
{
    for (uint32_t iteration = 0U; iteration < config->solver_iterations; ++iteration) {
        for (uint32_t i = 0U; i < count; ++i) {
            for (uint32_t j = i + 1U; j < count; ++j) {
                float inverse_mass_sum = inverse_masses[i] + inverse_masses[j];
                if (inverse_mass_sum == 0.0f) {
                    continue;
                }
                sulfur_vec2f displacement = sulfur_vec2f_sub(positions[j], positions[i]);
                float distance = sulfur_vec2f_length(displacement);
                float minimum_distance = radii[i] + radii[j];
                if (distance > minimum_distance) {
                    continue;
                }
                float nx = distance > 0.0f ? displacement.x / distance : 1.0f;
                float ny = distance > 0.0f ? displacement.y / distance : 0.0f;
                float penetration = minimum_distance - distance;
                float correction = penetration / inverse_mass_sum;
                positions[i].x -= nx * correction * inverse_masses[i];
                positions[i].y -= ny * correction * inverse_masses[i];
                positions[j].x += nx * correction * inverse_masses[j];
                positions[j].y += ny * correction * inverse_masses[j];
                float normal_speed = sulfur_vec2f_dot(
                    sulfur_vec2f_sub(velocities[j], velocities[i]),
                    (sulfur_vec2f){nx, ny});
                if (normal_speed < 0.0f) {
                    float restitution = -normal_speed < config->restitution_velocity_threshold
                        ? 0.0f : config->restitution;
                    float impulse = -(1.0f + restitution) * normal_speed / inverse_mass_sum;
                    velocities[i].x -= nx * impulse * inverse_masses[i];
                    velocities[i].y -= ny * impulse * inverse_masses[i];
                    velocities[j].x += nx * impulse * inverse_masses[j];
                    velocities[j].y += ny * impulse * inverse_masses[j];
                }
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] == 0.0f) {
                continue;
            }
            float left = config->min.x + radii[i];
            float right = config->max.x - radii[i];
            float top = config->min.y + radii[i];
            float bottom = config->max.y - radii[i];
            if (positions[i].x <= left) {
                positions[i].x = left;
                if (velocities[i].x < 0.0f) {
                    velocities[i].x = -velocities[i].x < config->restitution_velocity_threshold
                        ? 0.0f : -velocities[i].x * config->restitution;
                }
            } else if (positions[i].x >= right) {
                positions[i].x = right;
                if (velocities[i].x > 0.0f) {
                    velocities[i].x = velocities[i].x < config->restitution_velocity_threshold
                        ? 0.0f : -velocities[i].x * config->restitution;
                }
            }
            if (positions[i].y <= top) {
                positions[i].y = top;
                if (velocities[i].y < 0.0f) {
                    velocities[i].y = -velocities[i].y < config->restitution_velocity_threshold
                        ? 0.0f : -velocities[i].y * config->restitution;
                }
            } else if (positions[i].y >= bottom) {
                positions[i].y = bottom;
                if (velocities[i].y > 0.0f) {
                    velocities[i].y = velocities[i].y < config->restitution_velocity_threshold
                        ? 0.0f : -velocities[i].y * config->restitution;
                }
            }
        }
    }
}

sulfur_status sulfur_circles_step_f32(sulfur_vec2f *positions,
                                      sulfur_vec2f *velocities,
                                      const float *radii,
                                      const float *inverse_masses,
                                      uint32_t count,
                                      const sulfur_circle_step_config_f32 *config)
{
    if (positions == NULL || velocities == NULL || radii == NULL ||
        inverse_masses == NULL || config == NULL || count == 0U ||
        config->substeps == 0U || config->solver_iterations == 0U ||
        !isfinite(config->min.x) || !isfinite(config->min.y) ||
        !isfinite(config->max.x) || !isfinite(config->max.y) ||
        !isfinite(config->acceleration.x) || !isfinite(config->acceleration.y) ||
        !isfinite(config->dt) || config->dt <= 0.0f ||
        !isfinite(config->restitution) || config->restitution < 0.0f ||
        config->restitution > 1.0f ||
        !isfinite(config->restitution_velocity_threshold) ||
        config->restitution_velocity_threshold < 0.0f ||
        config->min.x >= config->max.x || config->min.y >= config->max.y) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!isfinite(config->max.x - config->min.x) ||
        !isfinite(config->max.y - config->min.y)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (!isfinite(positions[i].x) || !isfinite(positions[i].y) ||
            !isfinite(velocities[i].x) || !isfinite(velocities[i].y) ||
            !isfinite(radii[i]) || radii[i] <= 0.0f ||
            !isfinite(inverse_masses[i]) || inverse_masses[i] < 0.0f ||
            radii[i] > (config->max.x - config->min.x) * 0.5f ||
            radii[i] > (config->max.y - config->min.y) * 0.5f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    float step = config->dt / config->substeps;
    float half_step_squared = 0.5f * step * step;
    if (!isfinite(step) || !isfinite(half_step_squared) || step == 0.0f) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t substep = 0U; substep < config->substeps; ++substep) {
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] != 0.0f &&
                (!isfinite(velocities[i].x * step +
                           config->acceleration.x * half_step_squared) ||
                 !isfinite(velocities[i].y * step +
                           config->acceleration.y * half_step_squared) ||
                 !isfinite(velocities[i].x + config->acceleration.x * step) ||
                 !isfinite(velocities[i].y + config->acceleration.y * step))) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] == 0.0f) {
                continue;
            }
            positions[i].x += velocities[i].x * step +
                              config->acceleration.x * half_step_squared;
            positions[i].y += velocities[i].y * step +
                              config->acceleration.y * half_step_squared;
            velocities[i].x += config->acceleration.x * step;
            velocities[i].y += config->acceleration.y * step;
        }
        circles_solve_f32(positions, velocities, radii, inverse_masses, count, config);
        for (uint32_t i = 0U; i < count; ++i) {
            if (!isfinite(positions[i].x) || !isfinite(positions[i].y) ||
                !isfinite(velocities[i].x) || !isfinite(velocities[i].y)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void circles_solve_f64(sulfur_vec2d *positions, sulfur_vec2d *velocities,
                              const double *radii, const double *inverse_masses,
                              uint32_t count, const sulfur_circle_step_config_f64 *config)
{
    for (uint32_t iteration = 0U; iteration < config->solver_iterations; ++iteration) {
        for (uint32_t i = 0U; i < count; ++i) {
            for (uint32_t j = i + 1U; j < count; ++j) {
                double inverse_mass_sum = inverse_masses[i] + inverse_masses[j];
                if (inverse_mass_sum == 0.0) {
                    continue;
                }
                sulfur_vec2d displacement = sulfur_vec2d_sub(positions[j], positions[i]);
                double distance = sulfur_vec2d_length(displacement);
                double minimum_distance = radii[i] + radii[j];
                if (distance > minimum_distance) {
                    continue;
                }
                double nx = distance > 0.0 ? displacement.x / distance : 1.0;
                double ny = distance > 0.0 ? displacement.y / distance : 0.0;
                double penetration = minimum_distance - distance;
                double correction = penetration / inverse_mass_sum;
                positions[i].x -= nx * correction * inverse_masses[i];
                positions[i].y -= ny * correction * inverse_masses[i];
                positions[j].x += nx * correction * inverse_masses[j];
                positions[j].y += ny * correction * inverse_masses[j];
                double normal_speed = sulfur_vec2d_dot(
                    sulfur_vec2d_sub(velocities[j], velocities[i]),
                    (sulfur_vec2d){nx, ny});
                if (normal_speed < 0.0) {
                    double restitution = -normal_speed < config->restitution_velocity_threshold
                        ? 0.0 : config->restitution;
                    double impulse = -(1.0 + restitution) * normal_speed / inverse_mass_sum;
                    velocities[i].x -= nx * impulse * inverse_masses[i];
                    velocities[i].y -= ny * impulse * inverse_masses[i];
                    velocities[j].x += nx * impulse * inverse_masses[j];
                    velocities[j].y += ny * impulse * inverse_masses[j];
                }
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] == 0.0) {
                continue;
            }
            double left = config->min.x + radii[i];
            double right = config->max.x - radii[i];
            double top = config->min.y + radii[i];
            double bottom = config->max.y - radii[i];
            if (positions[i].x <= left) {
                positions[i].x = left;
                if (velocities[i].x < 0.0) {
                    velocities[i].x = -velocities[i].x < config->restitution_velocity_threshold
                        ? 0.0 : -velocities[i].x * config->restitution;
                }
            } else if (positions[i].x >= right) {
                positions[i].x = right;
                if (velocities[i].x > 0.0) {
                    velocities[i].x = velocities[i].x < config->restitution_velocity_threshold
                        ? 0.0 : -velocities[i].x * config->restitution;
                }
            }
            if (positions[i].y <= top) {
                positions[i].y = top;
                if (velocities[i].y < 0.0) {
                    velocities[i].y = -velocities[i].y < config->restitution_velocity_threshold
                        ? 0.0 : -velocities[i].y * config->restitution;
                }
            } else if (positions[i].y >= bottom) {
                positions[i].y = bottom;
                if (velocities[i].y > 0.0) {
                    velocities[i].y = velocities[i].y < config->restitution_velocity_threshold
                        ? 0.0 : -velocities[i].y * config->restitution;
                }
            }
        }
    }
}

sulfur_status sulfur_circles_step_f64(sulfur_vec2d *positions,
                                      sulfur_vec2d *velocities,
                                      const double *radii,
                                      const double *inverse_masses,
                                      uint32_t count,
                                      const sulfur_circle_step_config_f64 *config)
{
    if (positions == NULL || velocities == NULL || radii == NULL ||
        inverse_masses == NULL || config == NULL || count == 0U ||
        config->substeps == 0U || config->solver_iterations == 0U ||
        !isfinite(config->min.x) || !isfinite(config->min.y) ||
        !isfinite(config->max.x) || !isfinite(config->max.y) ||
        !isfinite(config->acceleration.x) || !isfinite(config->acceleration.y) ||
        !isfinite(config->dt) || config->dt <= 0.0 ||
        !isfinite(config->restitution) || config->restitution < 0.0 ||
        config->restitution > 1.0 ||
        !isfinite(config->restitution_velocity_threshold) ||
        config->restitution_velocity_threshold < 0.0 ||
        config->min.x >= config->max.x || config->min.y >= config->max.y) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!isfinite(config->max.x - config->min.x) ||
        !isfinite(config->max.y - config->min.y)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (!isfinite(positions[i].x) || !isfinite(positions[i].y) ||
            !isfinite(velocities[i].x) || !isfinite(velocities[i].y) ||
            !isfinite(radii[i]) || radii[i] <= 0.0 ||
            !isfinite(inverse_masses[i]) || inverse_masses[i] < 0.0 ||
            radii[i] > (config->max.x - config->min.x) * 0.5 ||
            radii[i] > (config->max.y - config->min.y) * 0.5) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    double step = config->dt / config->substeps;
    double half_step_squared = 0.5 * step * step;
    if (!isfinite(step) || !isfinite(half_step_squared) || step == 0.0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t substep = 0U; substep < config->substeps; ++substep) {
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] != 0.0 &&
                (!isfinite(velocities[i].x * step +
                           config->acceleration.x * half_step_squared) ||
                 !isfinite(velocities[i].y * step +
                           config->acceleration.y * half_step_squared) ||
                 !isfinite(velocities[i].x + config->acceleration.x * step) ||
                 !isfinite(velocities[i].y + config->acceleration.y * step))) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (inverse_masses[i] == 0.0) {
                continue;
            }
            positions[i].x += velocities[i].x * step +
                              config->acceleration.x * half_step_squared;
            positions[i].y += velocities[i].y * step +
                              config->acceleration.y * half_step_squared;
            velocities[i].x += config->acceleration.x * step;
            velocities[i].y += config->acceleration.y * step;
        }
        circles_solve_f64(positions, velocities, radii, inverse_masses, count, config);
        for (uint32_t i = 0U; i < count; ++i) {
            if (!isfinite(positions[i].x) || !isfinite(positions[i].y) ||
                !isfinite(velocities[i].x) || !isfinite(velocities[i].y)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
