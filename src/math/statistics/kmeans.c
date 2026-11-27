#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/statistics/kmeans_fp32.inc"
#include "src/math/statistics/kmeans_fp64.inc"

#define SULFUR_KMEANS_LOCAL_SIZE 128U
#define SULFUR_KMEANS_MAX_WORKGROUPS 512U
#define SULFUR_KMEANS_PARTIAL_BUDGET (16ULL * 1024ULL * 1024ULL)

typedef struct kmeans_push {
    uint32_t count;
    uint32_t dims;
    uint32_t k;
    uint32_t workgroups;
    uint32_t mode;
    uint32_t iter;
    uint32_t tol_lo;
    uint32_t tol_hi;
} kmeans_push;

static void kmeans_pack_tol(bool fp64, double tolerance, uint32_t *lo, uint32_t *hi)
{
    if (fp64) {
        uint64_t bits = 0U;
        memcpy(&bits, &tolerance, sizeof(bits));
        *lo = (uint32_t)(bits & 0xFFFFFFFFULL);
        *hi = (uint32_t)(bits >> 32U);
    } else {
        const float tf = (float)tolerance;
        uint32_t bits = 0U;
        memcpy(&bits, &tf, sizeof(bits));
        *lo = bits;
        *hi = 0U;
    }
}

static uint32_t kmeans_workgroup_count(uint64_t point_count, uint64_t cent_bytes)
{
    uint64_t groups = (point_count - 1U) / SULFUR_KMEANS_LOCAL_SIZE + 1U;
    if (groups > SULFUR_KMEANS_MAX_WORKGROUPS) {
        groups = SULFUR_KMEANS_MAX_WORKGROUPS;
    }
    if (cent_bytes > 0U) {
        uint64_t max_by_mem = SULFUR_KMEANS_PARTIAL_BUDGET / cent_bytes;
        if (max_by_mem == 0U) {
            max_by_mem = 1U;
        }
        if (groups > max_by_mem) {
            groups = max_by_mem;
        }
    }
    return (uint32_t)(groups == 0U ? 1U : groups);
}

static void record_kmeans_profile(sulfur_math_context *context, bool fp64,
                                  double work_ops, uint64_t xfer_bytes,
                                  double elapsed_s, double upload_s, double readback_s,
                                  double compute_host_s, double compute_dev_s,
                                  bool has_dev_time)
{
    if (context == NULL || !(work_ops > 0.0) || !(elapsed_s > 0.0)) {
        return;
    }
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_KMEANS][fp64 ? 1U : 0U];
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

static sulfur_status kmeans_execute_resident(sulfur_math_context *context,
                                             sulfur_compute_program *program,
                                             bool fp64, const void *points,
                                             uint64_t point_count, uint32_t dims,
                                             uint32_t k, uint32_t max_iterations,
                                             double tolerance, void *centroids,
                                             uint32_t *assignments,
                                             sulfur_kmeans_result *result_out,
                                             double operation_started)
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

    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    const uint64_t kd = (uint64_t)k * (uint64_t)dims;
    const uint64_t point_bytes = point_count * (uint64_t)dims * elem;
    const uint64_t cent_bytes = kd * elem;
    const uint64_t assign_bytes = point_count * sizeof(uint32_t);
    const uint32_t full_wg = kmeans_workgroup_count(point_count, cent_bytes);
    const uint64_t full_psums = (uint64_t)full_wg * cent_bytes;
    const uint64_t full_pcnts = (uint64_t)full_wg * (uint64_t)k * sizeof(uint32_t);
    const uint64_t full_meta_n = full_wg < 2U ? 2U : (uint64_t)full_wg;
    const uint64_t full_ms = full_meta_n * elem;
    const uint64_t full_mu = full_meta_n * sizeof(uint32_t);
    uint64_t largest_buf = point_bytes > assign_bytes ? point_bytes : assign_bytes;
    if (full_psums > largest_buf) {
        largest_buf = full_psums;
    }
    if (cent_bytes > largest_buf) {
        largest_buf = cent_bytes;
    }
    const uint64_t total_buf = point_bytes + cent_bytes + assign_bytes +
                               full_psums + full_pcnts + full_ms + full_mu;
    const uint64_t comm_per_step = cent_bytes * 2U + (uint64_t)k * sizeof(uint32_t) + 32U;

    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0x5100ULL << 32U) ^
                                 ((uint64_t)k << 16U) ^ dims;
    size_t dev_indices[4] = {0};
    double dev_shares[4] = {0.0};
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, point_count, largest_buf, total_buf,
        comm_per_step, max_iterations, true, 4U, dev_indices, dev_shares, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : status;
    }
    if (point_count < dev_count * 256U) {
        dev_count = 1U;
        dev_shares[0] = 1.0;
    }

    uint32_t tol_lo = 0U;
    uint32_t tol_hi = 0U;
    kmeans_pack_tol(fp64, tolerance, &tol_lo, &tol_hi);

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

    if (dev_count == 1U) {
        const size_t d = dev_indices[0];
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
        }
        sulfur_scheduler_resident_begin(context->scheduler, d);
        const uint64_t sizes[7] = {
            point_bytes, cent_bytes, assign_bytes,
            full_psums, full_pcnts, full_ms, full_mu,
        };
        sulfur_buffer *bufs[7] = {NULL};
        for (uint32_t s = 0U; s < 7U && status == SULFUR_STATUS_SUCCESS; ++s) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, s, sizes[s],
                                                       &bufs[s], &allocs, &reuses);
        }
        const double setup_s = sulfur_math_now() - setup_started;
        if (status != SULFUR_STATUS_SUCCESS) {
            return status == SULFUR_STATUS_ALLOCATION_FAILED ||
                   status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_STATUS_UNSUPPORTED : status;
        }

        const double run_started = sulfur_math_now();
        status = sulfur_scheduler_resident_upload(context->scheduler, d, 0U, points, 0U,
                                                  point_bytes, &upload_s, &up_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_upload(context->scheduler, d, 1U, centroids, 0U,
                                                      cent_bytes, &upload_s, &up_bytes);
        }

        sulfur_compute_buffer_binding bindings[7];
        for (uint32_t s = 0U; s < 7U; ++s) {
            bindings[s] = (sulfur_compute_buffer_binding){
                .binding = s, .buffer = bufs[s], .offset = 0U, .size = sizes[s],
            };
        }

        uint32_t iterations_run = 0U;
        double inertia = 0.0;
        bool converged = false;

        for (uint32_t iter = 0U; iter < max_iterations && status == SULFUR_STATUS_SUCCESS; ++iter) {
            const kmeans_push push_assign = {
                .count = (uint32_t)point_count, .dims = dims, .k = k,
                .workgroups = full_wg, .mode = 0U, .iter = iter,
                .tol_lo = tol_lo, .tol_hi = tol_hi,
            };
            const kmeans_push push_update = {
                .count = (uint32_t)point_count, .dims = dims, .k = k,
                .workgroups = full_wg, .mode = 1U, .iter = iter,
                .tol_lo = tol_lo, .tol_hi = tol_hi,
            };
            const sulfur_compute_stage stages[2] = {
                {
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings, .binding_count = 7U,
                        .push_constants = &push_assign,
                        .push_constant_size = (uint32_t)sizeof(push_assign),
                        .workgroups = {full_wg, 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
                },
                {
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings, .binding_count = 7U,
                        .push_constants = &push_update,
                        .push_constant_size = (uint32_t)sizeof(push_update),
                        .workgroups = {1U, 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                },
            };
            const sulfur_compute_batch batch = {
                .stages = stages, .stage_count = 2U, .measure_stages = false,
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
            dispatches += 2U;
            barriers += timing.barrier_count;

            sulfur_scheduler_resident_mark_written(context->scheduler, d, 1U, cent_bytes);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 2U, assign_bytes);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 5U, full_ms);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 6U, full_mu);

            double meta_s[2] = {0.0, 0.0};
            float meta_f[2] = {0.0f, 0.0f};
            uint32_t meta_u[2] = {0U, 0U};
            status = sulfur_scheduler_resident_readback(
                context->scheduler, d, 5U, fp64 ? (void *)meta_s : (void *)meta_f,
                0U, 2U * elem, &readback_s, &dn_bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_readback(
                    context->scheduler, d, 6U, meta_u, 0U, 2U * sizeof(uint32_t),
                    &readback_s, &dn_bytes);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            inertia = fp64 ? meta_s[0] : (double)meta_f[0];
            iterations_run = iter + 1U;
            if (meta_u[1] != 0U) {
                converged = true;
                break;
            }
        }

        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_readback(context->scheduler, d, 1U, centroids,
                                                        0U, cent_bytes, &readback_s, &dn_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS && assignments != NULL) {
            status = sulfur_scheduler_resident_readback(context->scheduler, d, 2U, assignments,
                                                        0U, assign_bytes, &readback_s, &dn_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            if (result_out != NULL) {
                result_out->iterations_run = iterations_run;
                result_out->inertia = inertia;
                result_out->converged = converged;
            }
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
                .compute_device_seconds = has_dev_time ? compute_dev_s : 0.0,
                .readback_seconds = readback_s,
                .discovered_devices = context->scheduler->count,
                .eligible_devices = 1U,
                .participating_devices = 1U,
                .partitions = 1U,
                .scheduled_stages = iterations_run * 2U,
                .buffer_allocations = allocs,
                .buffer_reuses = reuses,
                .peak_allocated_bytes = mem.peak_allocated_bytes,
                .retained_allocated_bytes = mem.allocated_bytes,
                .active_buffer_bytes = total_buf,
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
                     sizeof(context->last_diagnostics.variant), "resident-kmeans");
            const double actual_ops = (double)point_count * (double)k * (double)dims *
                                      (double)iterations_run * 3.0;
            sulfur_scheduler_resident_observe(context->scheduler, d, program, profile_key,
                                              point_count, upload_s, compute_host_s,
                                              compute_dev_s, readback_s, has_dev_time);
            record_kmeans_profile(context, fp64, actual_ops, up_bytes + dn_bytes,
                                  recurring_s, upload_s, readback_s, compute_host_s,
                                  compute_dev_s, has_dev_time);
        }
        return status;
    }

    /* Heterogeneous multi-device resident execution:
     * Each device holds its own points & assignments slice resident across all iterations;
     * only compact (k * dims) partial sums & (k) counts are exchanged per iteration. */
    uint64_t slice_first[4] = {0};
    uint64_t slice_count[4] = {0};
    uint64_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        slice_first[i] = assigned;
        if (i + 1U == dev_count) {
            slice_count[i] = point_count - assigned;
        } else {
            uint64_t c = (uint64_t)llround((double)point_count * dev_shares[i]);
            if (c == 0U) {
                c = 1U;
            }
            if (assigned + c >= point_count) {
                c = point_count - assigned - (dev_count - 1U - i);
            }
            slice_count[i] = c;
        }
        assigned += slice_count[i];
    }

    sulfur_compute_pipeline *pipes[4] = {NULL};
    sulfur_buffer *dev_bufs[4][7] = {{NULL}};
    uint64_t dev_sizes[4][7] = {{0}};
    uint32_t dev_wg[4] = {0};
    uint64_t total_active_bytes = 0U;

    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t s_pts = slice_count[i] * (uint64_t)dims * elem;
        const uint64_t s_asgn = slice_count[i] * sizeof(uint32_t);
        const uint32_t wg = kmeans_workgroup_count(slice_count[i], cent_bytes);
        const uint64_t s_psums = (uint64_t)wg * cent_bytes;
        const uint64_t s_pcnts = (uint64_t)wg * (uint64_t)k * sizeof(uint32_t);
        const uint64_t meta_n = wg < 2U ? 2U : (uint64_t)wg;
        const uint64_t s_ms = meta_n * elem;
        const uint64_t s_mu = meta_n * sizeof(uint32_t);
        dev_wg[i] = wg;
        dev_sizes[i][0] = s_pts;
        dev_sizes[i][1] = cent_bytes;
        dev_sizes[i][2] = s_asgn;
        dev_sizes[i][3] = s_psums;
        dev_sizes[i][4] = s_pcnts;
        dev_sizes[i][5] = s_ms;
        dev_sizes[i][6] = s_mu;
        total_active_bytes += s_pts + cent_bytes + s_asgn + s_psums + s_pcnts + s_ms + s_mu;

        sulfur_scheduler_resident_begin(context->scheduler, d);
        status = sulfur_scheduler_resident_pipeline(context->scheduler, d, program, &pipes[i]);
        for (uint32_t s = 0U; s < 7U && status == SULFUR_STATUS_SUCCESS; ++s) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, d, s,
                                                       dev_sizes[i][s], &dev_bufs[i][s],
                                                       &allocs, &reuses);
        }
    }
    const double setup_s = sulfur_math_now() - setup_started;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ||
               status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    double *agg_sums = malloc((size_t)kd * sizeof(double));
    uint64_t *agg_counts = malloc((size_t)k * sizeof(uint64_t));
    void *dev_sum_scratch = malloc((size_t)cent_bytes);
    uint32_t *dev_cnt_scratch = malloc((size_t)k * sizeof(uint32_t));
    if (agg_sums == NULL || agg_counts == NULL ||
        dev_sum_scratch == NULL || dev_cnt_scratch == NULL) {
        free(agg_sums);
        free(agg_counts);
        free(dev_sum_scratch);
        free(dev_cnt_scratch);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    const double run_started = sulfur_math_now();
    for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const size_t d = dev_indices[i];
        const uint64_t pt_off = slice_first[i] * (uint64_t)dims * elem;
        status = sulfur_scheduler_resident_upload(
            context->scheduler, d, 0U, (const char *)points + (size_t)pt_off, 0U,
            dev_sizes[i][0], &upload_s, &up_bytes);
    }

    uint32_t iterations_run = 0U;
    double inertia = 0.0;
    bool converged = false;
    uint64_t cross_bytes = 0U;

    for (uint32_t iter = 0U; iter < max_iterations && status == SULFUR_STATUS_SUCCESS; ++iter) {
        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scheduler_resident_upload(
                context->scheduler, dev_indices[i], 1U, centroids, 0U,
                cent_bytes, &upload_s, &up_bytes);
            if (iter > 0U) {
                cross_bytes += cent_bytes;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        sulfur_compute_execution *execs[4] = {NULL};
        sulfur_compute_buffer_binding binds[4][7];
        kmeans_push pushes[4][2];
        sulfur_compute_stage stages[4][2];
        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            for (uint32_t s = 0U; s < 7U; ++s) {
                binds[i][s] = (sulfur_compute_buffer_binding){
                    .binding = s, .buffer = dev_bufs[i][s], .offset = 0U, .size = dev_sizes[i][s],
                };
            }
            pushes[i][0] = (kmeans_push){
                .count = (uint32_t)slice_count[i], .dims = dims, .k = k,
                .workgroups = dev_wg[i], .mode = 0U, .iter = iter,
                .tol_lo = tol_lo, .tol_hi = tol_hi,
            };
            pushes[i][1] = (kmeans_push){
                .count = (uint32_t)slice_count[i], .dims = dims, .k = k,
                .workgroups = dev_wg[i], .mode = 2U, .iter = iter,
                .tol_lo = tol_lo, .tol_hi = tol_hi,
            };
            stages[i][0] = (sulfur_compute_stage){
                .pipeline = pipes[i],
                .dispatch = {
                    .bindings = binds[i], .binding_count = 7U,
                    .push_constants = &pushes[i][0],
                    .push_constant_size = (uint32_t)sizeof(kmeans_push),
                    .workgroups = {dev_wg[i], 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
            };
            stages[i][1] = (sulfur_compute_stage){
                .pipeline = pipes[i],
                .dispatch = {
                    .bindings = binds[i], .binding_count = 7U,
                    .push_constants = &pushes[i][1],
                    .push_constant_size = (uint32_t)sizeof(kmeans_push),
                    .workgroups = {1U, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            const sulfur_compute_batch batch = {
                .stages = stages[i], .stage_count = 2U, .measure_stages = false,
            };
            status = sulfur_compute_submit_batch(&batch, &execs[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                submissions += 1U;
                dispatches += 2U;
                barriers += 1U;
            }
        }

        double iter_host = 0.0;
        for (size_t i = 0U; i < dev_count; ++i) {
            if (execs[i] != NULL) {
                sulfur_compute_timing t = {0};
                const sulfur_status wst = sulfur_compute_wait(execs[i], &t);
                const sulfur_status dst = sulfur_compute_execution_destroy(execs[i]);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = wst != SULFUR_STATUS_SUCCESS ? wst : dst;
                }
                if (t.host_seconds > iter_host) {
                    iter_host = t.host_seconds;
                }
                if (t.device_time_available) {
                    compute_dev_s += t.device_seconds;
                } else {
                    has_dev_time = false;
                }
            }
        }
        compute_host_s += iter_host;
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        memset(agg_sums, 0, (size_t)kd * sizeof(double));
        memset(agg_counts, 0, (size_t)k * sizeof(uint64_t));
        double total_inertia = 0.0;
        uint64_t total_changed = 0U;

        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const size_t d = dev_indices[i];
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 2U, dev_sizes[i][2]);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 3U, dev_sizes[i][3]);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 4U, dev_sizes[i][4]);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 5U, dev_sizes[i][5]);
            sulfur_scheduler_resident_mark_written(context->scheduler, d, 6U, dev_sizes[i][6]);

            double dev_in_d = 0.0;
            float dev_in_f = 0.0f;
            uint32_t dev_chg = 0U;
            status = sulfur_scheduler_resident_readback(
                context->scheduler, d, 3U, dev_sum_scratch, 0U, cent_bytes,
                &readback_s, &dn_bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_readback(
                    context->scheduler, d, 4U, dev_cnt_scratch, 0U,
                    (uint64_t)k * sizeof(uint32_t), &readback_s, &dn_bytes);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_readback(
                    context->scheduler, d, 5U, fp64 ? (void *)&dev_in_d : (void *)&dev_in_f,
                    0U, elem, &readback_s, &dn_bytes);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_readback(
                    context->scheduler, d, 6U, &dev_chg, 0U, sizeof(uint32_t),
                    &readback_s, &dn_bytes);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            cross_bytes += cent_bytes + (uint64_t)k * sizeof(uint32_t) + elem + sizeof(uint32_t);
            if (fp64) {
                const double *ds = dev_sum_scratch;
                for (uint64_t j = 0U; j < kd; ++j) {
                    agg_sums[j] += ds[j];
                }
                total_inertia += dev_in_d;
            } else {
                const float *fs = dev_sum_scratch;
                for (uint64_t j = 0U; j < kd; ++j) {
                    agg_sums[j] += (double)fs[j];
                }
                total_inertia += (double)dev_in_f;
            }
            for (uint32_t c = 0U; c < k; ++c) {
                agg_counts[c] += (uint64_t)dev_cnt_scratch[c];
            }
            total_changed += (uint64_t)dev_chg;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        double max_shift_sq = 0.0;
        for (uint32_t c = 0U; c < k; ++c) {
            if (agg_counts[c] == 0U) {
                continue;
            }
            const double inv_cnt = 1.0 / (double)agg_counts[c];
            double shift_sq = 0.0;
            for (uint32_t dim = 0U; dim < dims; ++dim) {
                const uint64_t idx = (uint64_t)c * (uint64_t)dims + (uint64_t)dim;
                if (fp64) {
                    double *cd = centroids;
                    const double new_v = agg_sums[idx] * inv_cnt;
                    const double diff = new_v - cd[idx];
                    shift_sq += diff * diff;
                    cd[idx] = new_v;
                } else {
                    float *cf = centroids;
                    const float new_v = (float)(agg_sums[idx] * inv_cnt);
                    const double diff = (double)new_v - (double)cf[idx];
                    shift_sq += diff * diff;
                    cf[idx] = new_v;
                }
            }
            if (shift_sq > max_shift_sq) {
                max_shift_sq = shift_sq;
            }
        }
        inertia = total_inertia;
        iterations_run = iter + 1U;
        if ((iter > 0U && total_changed == 0U) || sqrt(max_shift_sq) <= tolerance) {
            converged = true;
            break;
        }
    }

    if (status == SULFUR_STATUS_SUCCESS && assignments != NULL) {
        for (size_t i = 0U; i < dev_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scheduler_resident_readback(
                context->scheduler, dev_indices[i], 2U,
                assignments + (size_t)slice_first[i], 0U,
                dev_sizes[i][2], &readback_s, &dn_bytes);
        }
    }

    free(agg_sums);
    free(agg_counts);
    free(dev_sum_scratch);
    free(dev_cnt_scratch);

    if (status == SULFUR_STATUS_SUCCESS) {
        if (result_out != NULL) {
            result_out->iterations_run = iterations_run;
            result_out->inertia = inertia;
            result_out->converged = converged;
        }
        const double total_elapsed = sulfur_math_now() - operation_started;
        const double recurring_s = sulfur_math_now() - run_started;
        uint64_t peak = 0U;
        uint64_t retained = 0U;
        uint64_t stg_bytes = 0U;
        for (size_t i = 0U; i < dev_count; ++i) {
            const size_t d = dev_indices[i];
            sulfur_memory_stats mem = {0};
            (void)sulfur_device_memory_stats(context->scheduler->devices[d].device, &mem);
            peak += mem.peak_allocated_bytes;
            retained += mem.allocated_bytes;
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
            .partitions = dev_count * (uint64_t)iterations_run,
            .scheduled_stages = iterations_run * 2U,
            .buffer_allocations = allocs,
            .buffer_reuses = reuses,
            .peak_allocated_bytes = peak,
            .retained_allocated_bytes = retained,
            .active_buffer_bytes = total_active_bytes,
            .staging_bytes = stg_bytes,
            .buffer_setup_seconds = setup_s,
            .queue_submissions = submissions,
            .dispatches = dispatches,
            .memory_barriers = barriers,
            .upload_bytes = up_bytes,
            .readback_bytes = dn_bytes,
            .cross_device_bytes = cross_bytes,
            .device_resident = true,
        };
        snprintf(context->last_diagnostics.variant,
                 sizeof(context->last_diagnostics.variant), "hetero-resident-kmeans");
        const double actual_ops = (double)point_count * (double)k * (double)dims *
                                  (double)iterations_run * 3.0;
        for (size_t i = 0U; i < dev_count; ++i) {
            sulfur_scheduler_resident_observe(context->scheduler, dev_indices[i], program,
                                              profile_key, slice_count[i],
                                              upload_s / (double)dev_count, compute_host_s,
                                              compute_dev_s / (double)dev_count,
                                              readback_s / (double)dev_count, has_dev_time);
        }
        record_kmeans_profile(context, fp64, actual_ops, up_bytes + dn_bytes + cross_bytes,
                              recurring_s, upload_s, readback_s, compute_host_s,
                              compute_dev_s, has_dev_time);
    }
    return status;
}

typedef struct kmeans_mt_args {
    bool fp64;
    const void *points;
    const void *centroids;
    uint32_t *assign_buf;
    uint32_t dims;
    uint32_t k;
    uint32_t iter;
    uint64_t cent_elems;
    double *worker_sums;
    uint64_t *worker_counts;
    double worker_inertia[64];
    uint64_t worker_changed[64];
} kmeans_mt_args;

static void kmeans_mt_assign_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    kmeans_mt_args *a = raw;
    double *sums = a->worker_sums + (size_t)((uint64_t)worker_index * a->cent_elems);
    uint64_t *counts = a->worker_counts + (size_t)((uint64_t)worker_index * (uint64_t)a->k);
    memset(sums, 0, (size_t)a->cent_elems * sizeof(double));
    memset(counts, 0, (size_t)a->k * sizeof(uint64_t));
    double iter_inertia = 0.0;
    uint64_t changed = 0U;
    const uint32_t dims = a->dims;
    const uint32_t k = a->k;
    const uint32_t iter = a->iter;
    uint32_t *assign_buf = a->assign_buf;

    if (a->fp64) {
        const double *pts = a->points;
        const double *cents = a->centroids;
        for (uint64_t i = start; i < end; ++i) {
            const double *p = pts + (size_t)(i * (uint64_t)dims);
            uint32_t best_c = 0U;
            double best_dist = 0.0;
            for (uint32_t d = 0U; d < dims; ++d) {
                const double diff = p[d] - cents[d];
                best_dist += diff * diff;
            }
            for (uint32_t c = 1U; c < k; ++c) {
                const double *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                double dist = 0.0;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const double diff = p[d] - cc[d];
                    dist += diff * diff;
                }
                if (dist < best_dist) {
                    best_dist = dist;
                    best_c = c;
                }
            }
            if (assign_buf != NULL) {
                if (iter > 0U && assign_buf[i] != best_c) {
                    ++changed;
                }
                assign_buf[i] = best_c;
            }
            iter_inertia += best_dist;
            counts[best_c] += 1U;
            double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
            for (uint32_t d = 0U; d < dims; ++d) {
                sc[d] += p[d];
            }
        }
    } else {
        const float *pts = a->points;
        const float *cents = a->centroids;
        for (uint64_t i = start; i < end; ++i) {
            const float *p = pts + (size_t)(i * (uint64_t)dims);
            uint32_t best_c = 0U;
            float best_dist = 0.0f;
            for (uint32_t d = 0U; d < dims; ++d) {
                const float diff = p[d] - cents[d];
                best_dist += diff * diff;
            }
            for (uint32_t c = 1U; c < k; ++c) {
                const float *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                float dist = 0.0f;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const float diff = p[d] - cc[d];
                    dist += diff * diff;
                }
                if (dist < best_dist) {
                    best_dist = dist;
                    best_c = c;
                }
            }
            if (assign_buf != NULL) {
                if (iter > 0U && assign_buf[i] != best_c) {
                    ++changed;
                }
                assign_buf[i] = best_c;
            }
            iter_inertia += (double)best_dist;
            counts[best_c] += 1U;
            double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
            for (uint32_t d = 0U; d < dims; ++d) {
                sc[d] += (double)p[d];
            }
        }
    }
    a->worker_inertia[worker_index] = iter_inertia;
    a->worker_changed[worker_index] = changed;
}

static sulfur_status kmeans_run(sulfur_math_context *context, bool fp64, const void *points,
                                uint64_t point_count, uint32_t dims, uint32_t k,
                                uint32_t max_iterations, double tolerance,
                                void *centroids, uint32_t *assignments,
                                sulfur_kmeans_result *result_out)
{
    if (points == NULL || centroids == NULL || point_count == 0U || dims == 0U ||
        k == 0U || max_iterations == 0U || !isfinite(tolerance) || tolerance < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (k == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t point_elems = 0U;
    uint64_t point_bytes = 0U;
    uint64_t cent_elems = 0U;
    uint64_t cent_bytes = 0U;
    uint64_t assign_bytes = 0U;
    if (!sulfur_math_mul_u64(point_count, dims, &point_elems) ||
        !sulfur_math_mul_u64(point_elems, elem, &point_bytes) ||
        !sulfur_math_mul_u64(k, dims, &cent_elems) ||
        !sulfur_math_mul_u64(cent_elems, elem, &cent_bytes) ||
        !sulfur_math_mul_u64(point_count, sizeof(uint32_t), &assign_bytes) ||
        point_bytes > SIZE_MAX || cent_bytes > SIZE_MAX || assign_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_overlap(points, point_bytes, centroids, cent_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (assignments != NULL &&
        (sulfur_math_ranges_overlap(points, point_bytes, assignments, assign_bytes) ||
         sulfur_math_ranges_overlap(centroids, cent_bytes, assignments, assign_bytes))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const double work_ops = (double)point_count * (double)k * (double)dims *
                            (double)max_iterations * 3.0;
    const uint64_t xfer_bytes = point_bytes + cent_bytes * 2U +
                                (assignments != NULL ? assign_bytes : 0U);
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_KMEANS, 0U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        point_count, ((uint64_t)k << 16U) ^ dims);
    const bool allow_multi = point_count >= 512U && work_ops >= 2.0e5 &&
                             cent_elems <= (16ULL * 1024ULL * 1024ULL) / (64U * sizeof(double));
    const bool allow_sched = context != NULL && !context->scheduler_unavailable &&
                             point_count <= UINT32_MAX && point_elems <= UINT32_MAX &&
                             cent_elems <= UINT32_MAX;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, xfer_bytes, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        const sulfur_compute_binding_desc descs[7] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 5U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            {.binding = 6U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_kmeans_fp64_spirv
                          : (const void *)sulfur_math_kmeans_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_kmeans_fp64_spirv)
                               : sizeof(sulfur_math_kmeans_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 7U,
            .push_constant_size = (uint32_t)sizeof(kmeans_push),
            .local_size = {SULFUR_KMEANS_LOCAL_SIZE, 1U, 1U},
            .shared_memory_bytes = fp64 ? 14336U : 7680U,
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_KMEANS_F64
                                               : SULFUR_MATH_PROG_KMEANS_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_status st = kmeans_execute_resident(
                context, program, fp64, points, point_count, dims, k, max_iterations,
                tolerance, centroids, assignments, result_out, operation_started);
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
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                return st;
            }
            if (st != SULFUR_STATUS_UNSUPPORTED) {
                return st;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-kmeans-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double started = sulfur_math_now();
    sulfur_native_pool *pool = (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi)
        ? sulfur_math_get_native_pool(context) : NULL;
    const uint32_t pool_sz = pool != NULL ? sulfur_native_pool_size(pool) : 1U;
    const bool use_mt = pool != NULL && pool_sz > 1U;

    double *sums = malloc((size_t)cent_elems * sizeof(double));
    uint64_t *counts = malloc((size_t)k * sizeof(uint64_t));
    double *worker_sums = use_mt ? malloc((size_t)(pool_sz * cent_elems) * sizeof(double)) : NULL;
    uint64_t *worker_counts = use_mt ? malloc((size_t)((uint64_t)pool_sz * (uint64_t)k) * sizeof(uint64_t)) : NULL;
    uint32_t *owned_assign = NULL;
    uint32_t *assign_buf = assignments;
    if (assign_buf == NULL && max_iterations > 1U) {
        owned_assign = malloc((size_t)assign_bytes);
        assign_buf = owned_assign;
    }
    if (sums == NULL || counts == NULL ||
        (use_mt && (worker_sums == NULL || worker_counts == NULL)) ||
        (assignments == NULL && max_iterations > 1U && owned_assign == NULL)) {
        free(sums);
        free(counts);
        free(worker_sums);
        free(worker_counts);
        free(owned_assign);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    uint32_t iterations_run = 0U;
    double inertia = 0.0;
    bool converged = false;
    uint32_t workers_used = 1U;

    for (uint32_t iter = 0U; iter < max_iterations; ++iter) {
        memset(sums, 0, (size_t)cent_elems * sizeof(double));
        memset(counts, 0, (size_t)k * sizeof(uint64_t));
        double iter_inertia = 0.0;
        uint64_t changed = 0U;

        if (use_mt) {
            kmeans_mt_args args = {
                .fp64 = fp64,
                .points = points,
                .centroids = centroids,
                .assign_buf = assign_buf,
                .dims = dims,
                .k = k,
                .iter = iter,
                .cent_elems = cent_elems,
                .worker_sums = worker_sums,
                .worker_counts = worker_counts,
            };
            workers_used = sulfur_native_pool_parallel_for(
                pool, point_count, 256U, kmeans_mt_assign_fn, &args);
            for (uint32_t w = 0U; w < workers_used; ++w) {
                iter_inertia += args.worker_inertia[w];
                changed += args.worker_changed[w];
                const double *ws = worker_sums + (size_t)((uint64_t)w * cent_elems);
                const uint64_t *wc = worker_counts + (size_t)((uint64_t)w * (uint64_t)k);
                for (uint64_t j = 0U; j < cent_elems; ++j) {
                    sums[j] += ws[j];
                }
                for (uint32_t c = 0U; c < k; ++c) {
                    counts[c] += wc[c];
                }
            }
        } else if (fp64) {
            const double *pts = points;
            const double *cents = centroids;
            for (uint64_t i = 0U; i < point_count; ++i) {
                const double *p = pts + (size_t)(i * (uint64_t)dims);
                uint32_t best_c = 0U;
                double best_dist = 0.0;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const double diff = p[d] - cents[d];
                    best_dist += diff * diff;
                }
                for (uint32_t c = 1U; c < k; ++c) {
                    const double *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                    double dist = 0.0;
                    for (uint32_t d = 0U; d < dims; ++d) {
                        const double diff = p[d] - cc[d];
                        dist += diff * diff;
                    }
                    if (dist < best_dist) {
                        best_dist = dist;
                        best_c = c;
                    }
                }
                if (assign_buf != NULL) {
                    if (iter > 0U && assign_buf[i] != best_c) {
                        ++changed;
                    }
                    assign_buf[i] = best_c;
                }
                iter_inertia += best_dist;
                counts[best_c] += 1U;
                double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
                for (uint32_t d = 0U; d < dims; ++d) {
                    sc[d] += p[d];
                }
            }
        } else {
            const float *pts = points;
            const float *cents = centroids;
            for (uint64_t i = 0U; i < point_count; ++i) {
                const float *p = pts + (size_t)(i * (uint64_t)dims);
                uint32_t best_c = 0U;
                float best_dist = 0.0f;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const float diff = p[d] - cents[d];
                    best_dist += diff * diff;
                }
                for (uint32_t c = 1U; c < k; ++c) {
                    const float *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                    float dist = 0.0f;
                    for (uint32_t d = 0U; d < dims; ++d) {
                        const float diff = p[d] - cc[d];
                        dist += diff * diff;
                    }
                    if (dist < best_dist) {
                        best_dist = dist;
                        best_c = c;
                    }
                }
                if (assign_buf != NULL) {
                    if (iter > 0U && assign_buf[i] != best_c) {
                        ++changed;
                    }
                    assign_buf[i] = best_c;
                }
                iter_inertia += (double)best_dist;
                counts[best_c] += 1U;
                double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
                for (uint32_t d = 0U; d < dims; ++d) {
                    sc[d] += (double)p[d];
                }
            }
        }

        double max_shift_sq = 0.0;
        for (uint32_t c = 0U; c < k; ++c) {
            if (counts[c] == 0U) {
                continue;
            }
            const double inv_cnt = 1.0 / (double)counts[c];
            double shift_sq = 0.0;
            for (uint32_t d = 0U; d < dims; ++d) {
                const uint64_t idx = (uint64_t)c * (uint64_t)dims + (uint64_t)d;
                if (fp64) {
                    double *cd = centroids;
                    const double new_v = sums[idx] * inv_cnt;
                    const double diff = new_v - cd[idx];
                    shift_sq += diff * diff;
                    cd[idx] = new_v;
                } else {
                    float *cf = centroids;
                    const float new_v = (float)(sums[idx] * inv_cnt);
                    const double diff = (double)new_v - (double)cf[idx];
                    shift_sq += diff * diff;
                    cf[idx] = new_v;
                }
            }
            if (shift_sq > max_shift_sq) {
                max_shift_sq = shift_sq;
            }
        }

        inertia = iter_inertia;
        iterations_run = iter + 1U;
        if ((iter > 0U && changed == 0U) || sqrt(max_shift_sq) <= tolerance) {
            converged = true;
            break;
        }
    }

    free(sums);
    free(counts);
    free(worker_sums);
    free(worker_counts);
    free(owned_assign);

    if (result_out != NULL) {
        result_out->iterations_run = iterations_run;
        result_out->inertia = inertia;
        result_out->converged = converged;
    }
    const double native_elapsed = sulfur_math_now() - started;
    const double actual_ops = (double)point_count * (double)k * (double)dims *
                              (double)iterations_run * 3.0;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_KMEANS, fp64,
                                 actual_ops, xfer_bytes, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-kmeans"
                                                   : "native-single-kmeans",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_kmeans_f32(sulfur_math_context *context, const float *points,
                                uint64_t point_count, uint32_t dims, uint32_t k,
                                uint32_t max_iterations, float tolerance,
                                float *centroids, uint32_t *assignments,
                                sulfur_kmeans_result *result_out)
{
    return kmeans_run(context, false, points, point_count, dims, k,
                      max_iterations, (double)tolerance, centroids, assignments, result_out);
}

sulfur_status sulfur_kmeans_f64(sulfur_math_context *context, const double *points,
                                uint64_t point_count, uint32_t dims, uint32_t k,
                                uint32_t max_iterations, double tolerance,
                                double *centroids, uint32_t *assignments,
                                sulfur_kmeans_result *result_out)
{
    return kmeans_run(context, true, points, point_count, dims, k,
                      max_iterations, tolerance, centroids, assignments, result_out);
}
