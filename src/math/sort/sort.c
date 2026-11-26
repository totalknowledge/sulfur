#include "math/math_internal.h"
#include "memory/memory_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/sort/bitonic_block_u32.inc"
#include "src/math/sort/radix4_sg_u32.inc"
#include "src/math/sort/radix4_sg_u64.inc"
#include "src/math/sort/radix4_u32.inc"
#include "src/math/sort/radix4_u64.inc"
#include "src/math/sort/radix_sg_u32.inc"
#include "src/math/sort/radix_sg_u64.inc"
#include "src/math/sort/radix_u32.inc"
#include "src/math/sort/radix_u64.inc"

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define SULFUR_SORT_LITTLE_ENDIAN 1
#else
#define SULFUR_SORT_LITTLE_ENDIAN 0
#endif

typedef struct radix_pair {
    uint32_t low;
    uint32_t high;
} radix_pair;

typedef struct radix_push {
    uint32_t count;
    uint32_t shift;
    uint32_t blocks;
    uint32_t phase;
    uint32_t flags;
    uint32_t pad;
} radix_push;

enum {
    RADIX_PHASE_HISTOGRAM = 0U,
    RADIX_PHASE_SCAN_BLOCKS = 1U,
    RADIX_PHASE_SCAN_ADD = 2U,
    RADIX_PHASE_SCATTER = 3U,
    RADIX_FLAG_FLOAT_IN = 1U,
    RADIX_FLAG_FLOAT_OUT = 2U,
};

static void destroy_sort_buffers(sulfur_math_context *context)
{
    for (size_t i = 0U; i < 4U; ++i) {
        sulfur_buffer_destroy(context->sort_buffers[i]);
        context->sort_buffers[i] = NULL;
        sulfur_buffer_destroy(context->sort_scan_buffers[i]);
        context->sort_scan_buffers[i] = NULL;
    }
    sulfur_buffer_destroy(context->sort_upload_staging);
    context->sort_upload_staging = NULL;
    sulfur_buffer_destroy(context->sort_readback_staging);
    context->sort_readback_staging = NULL;
    sulfur_buffer_destroy(context->sort_flag_buffer);
    context->sort_flag_buffer = NULL;
    context->sort_data_capacity = 0U;
    context->sort_histogram_capacity = 0U;
    context->sort_scan_capacity[0] = 0U;
    context->sort_scan_capacity[1] = 0U;
    context->sort_staging_capacity = 0U;
}

static bool array_has_nan_f32(const float *values, uint64_t count)
{
    for (uint64_t i = 0U; i < count; i += 1024U) {
        const uint64_t end = (count - i) < 1024U ? count : i + 1024U;
        uint32_t bad = 0U;
        for (uint64_t j = i; j < end; ++j) {
            uint32_t bits = 0U;
            memcpy(&bits, &values[j], sizeof(bits));
            bad |= (uint32_t)((bits & 0x7FFFFFFFU) > 0x7F800000U);
        }
        if (bad != 0U) {
            return true;
        }
    }
    return false;
}

static bool array_has_nan_f64(const double *values, uint64_t count)
{
    for (uint64_t i = 0U; i < count; i += 1024U) {
        const uint64_t end = (count - i) < 1024U ? count : i + 1024U;
        uint32_t bad = 0U;
        for (uint64_t j = i; j < end; ++j) {
            uint64_t bits = 0U;
            memcpy(&bits, &values[j], sizeof(bits));
            bad |= (uint32_t)((bits & 0x7FFFFFFFFFFFFFFFULL) > 0x7FF0000000000000ULL);
        }
        if (bad != 0U) {
            return true;
        }
    }
    return false;
}

typedef struct radix_batch_builder {
    sulfur_compute_stage stages[128];
    radix_push pushes[128];
    sulfur_compute_buffer_binding bindings[128][5];
    uint8_t kinds[128];
    uint32_t count;
} radix_batch_builder;

static void append_radix_stage(radix_batch_builder *builder, sulfur_compute_pipeline *pipeline,
                               sulfur_buffer *source, sulfur_buffer *target, uint64_t data_bytes,
                               sulfur_buffer *scan_in, uint64_t scan_in_bytes,
                               sulfur_buffer *scan_out, uint64_t scan_out_bytes,
                               sulfur_buffer *scan_sums, uint64_t scan_sums_bytes,
                               const radix_push *push, uint32_t workgroups, uint8_t kind)
{
    const uint32_t idx = builder->count++;
    builder->pushes[idx] = *push;
    builder->bindings[idx][0] = (sulfur_compute_buffer_binding){
        .binding = 0U, .buffer = source, .size = data_bytes,
    };
    builder->bindings[idx][1] = (sulfur_compute_buffer_binding){
        .binding = 1U, .buffer = target, .size = data_bytes,
    };
    builder->bindings[idx][2] = (sulfur_compute_buffer_binding){
        .binding = 2U, .buffer = scan_in, .size = scan_in_bytes,
    };
    builder->bindings[idx][3] = (sulfur_compute_buffer_binding){
        .binding = 3U, .buffer = scan_out, .size = scan_out_bytes,
    };
    builder->bindings[idx][4] = (sulfur_compute_buffer_binding){
        .binding = 4U, .buffer = scan_sums, .size = scan_sums_bytes,
    };
    builder->stages[idx] = (sulfur_compute_stage){
        .pipeline = pipeline,
        .dispatch = {
            .bindings = builder->bindings[idx],
            .binding_count = 5U,
            .push_constants = &builder->pushes[idx],
            .push_constant_size = sizeof(radix_push),
            .workgroups = {workgroups, 1U, 1U},
        },
        .dependencies = idx == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                  : SULFUR_COMPUTE_DEPENDENCY_ALL,
    };
    builder->kinds[idx] = kind;
}

static sulfur_status radix_sort_device_impl(sulfur_math_context *context, void *values,
                                            uint64_t count, bool wide, bool is_float,
                                            uint32_t radix_bits, int force_subgroup,
                                            double pre_host_seconds, bool record_profile)
{
    if (context == NULL || context->scheduler_unavailable || count > UINT32_MAX ||
        (radix_bits != 4U && radix_bits != 8U)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t element_bytes = wide ? sizeof(radix_pair) : sizeof(uint32_t);
    uint64_t data_bytes = 0U;
    if (!sulfur_math_mul_u64(count, element_bytes, &data_bytes) || data_bytes > SIZE_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t bins = 1ULL << radix_bits;
    const uint64_t blocks = (count - 1U) / 1024U + 1U;
    uint64_t hist_elems = 0U;
    uint64_t hist_bytes = 0U;
    if (!sulfur_math_mul_u64(blocks, bins, &hist_elems) || hist_elems > UINT32_MAX ||
        !sulfur_math_mul_u64(hist_elems, sizeof(uint32_t), &hist_bytes) ||
        hist_bytes > SIZE_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t g0 = (hist_elems - 1U) / 1024U + 1U;
    const uint64_t g1 = g0 > 1U ? ((g0 - 1U) / 1024U + 1U) : 1U;
    if (g1 > 1024U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint64_t scan0_bytes = g0 * sizeof(uint32_t);
    const uint64_t scan1_bytes = g1 * sizeof(uint32_t);
    const uint64_t total_device_bytes = data_bytes * 2U + hist_bytes * 2U +
                                        scan0_bytes * 2U + scan1_bytes * 2U;
    const uint64_t largest_buffer = data_bytes > hist_bytes ? data_bytes : hist_bytes;

    const sulfur_compute_binding_desc bindings[5] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
         .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
         .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
         .access = SULFUR_COMPUTE_READ_WRITE},
    };
    if (context->scheduler == NULL) {
        sulfur_status s = sulfur_scheduler_create(&context->scheduler);
        if (s == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
            s == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (s != SULFUR_STATUS_SUCCESS) {
            return s;
        }
    }
    const uint32_t shared_mem = (uint32_t)(1024U * sizeof(uint32_t) + 1024U * element_bytes +
                                           512U * sizeof(uint32_t) + sizeof(uint32_t));
    bool use_sg = false;
    sulfur_compute_program *program = NULL;
    sulfur_device *device = NULL;
    size_t device_index = SIZE_MAX;
    size_t pipe_idx = 0U;
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    const uint64_t sort_profile_key = ((uint64_t)wide << 48U) ^ (1001ULL << 32U) ^
                                      ((uint64_t)radix_bits << 8U);
    const int sg_start = force_subgroup == 0 ? 0 : 1;
    const int sg_end = force_subgroup == 1 ? 1 : 0;
    for (int pass_sg = sg_start; pass_sg >= sg_end; --pass_sg) {
        const bool try_sg = pass_sg != 0;
        const void *spirv = NULL;
        size_t spirv_size = 0U;
        sulfur_math_program_id prog_id = SULFUR_MATH_PROG_RADIX_U32;
        if (radix_bits == 8U) {
            spirv = try_sg
                ? (wide ? (const void *)sulfur_math_radix_sg_u64_spirv
                        : (const void *)sulfur_math_radix_sg_u32_spirv)
                : (wide ? (const void *)sulfur_math_radix_u64_spirv
                        : (const void *)sulfur_math_radix_u32_spirv);
            spirv_size = try_sg
                ? (wide ? sizeof(sulfur_math_radix_sg_u64_spirv)
                        : sizeof(sulfur_math_radix_sg_u32_spirv))
                : (wide ? sizeof(sulfur_math_radix_u64_spirv)
                        : sizeof(sulfur_math_radix_u32_spirv));
            prog_id = try_sg
                ? (wide ? SULFUR_MATH_PROG_RADIX_SG_U64 : SULFUR_MATH_PROG_RADIX_SG_U32)
                : (wide ? SULFUR_MATH_PROG_RADIX_U64 : SULFUR_MATH_PROG_RADIX_U32);
            pipe_idx = (try_sg ? 4U : 0U) + (wide ? 1U : 0U);
        } else {
            spirv = try_sg
                ? (wide ? (const void *)sulfur_math_radix4_sg_u64_spirv
                        : (const void *)sulfur_math_radix4_sg_u32_spirv)
                : (wide ? (const void *)sulfur_math_radix4_u64_spirv
                        : (const void *)sulfur_math_radix4_u32_spirv);
            spirv_size = try_sg
                ? (wide ? sizeof(sulfur_math_radix4_sg_u64_spirv)
                        : sizeof(sulfur_math_radix4_sg_u32_spirv))
                : (wide ? sizeof(sulfur_math_radix4_u64_spirv)
                        : sizeof(sulfur_math_radix4_u32_spirv));
            prog_id = try_sg
                ? (wide ? SULFUR_MATH_PROG_RADIX4_SG_U64 : SULFUR_MATH_PROG_RADIX4_SG_U32)
                : (wide ? SULFUR_MATH_PROG_RADIX4_U64 : SULFUR_MATH_PROG_RADIX4_U32);
            pipe_idx = (try_sg ? 4U : 0U) + (wide ? 3U : 2U);
        }
        const sulfur_compute_program_desc description = {
            .spirv = spirv,
            .spirv_size = spirv_size,
            .entry_point = "main",
            .bindings = bindings,
            .binding_count = 5U,
            .push_constant_size = sizeof(radix_push),
            .local_size = {256U, 1U, 1U},
            .shared_memory_bytes = shared_mem,
            .required_features = {
                .subgroup_arithmetic = try_sg,
                .subgroup_compute = try_sg,
            },
        };
        status = sulfur_math_get_program(context, prog_id, &description, &program);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = sulfur_scheduler_resident_device(context->scheduler, program,
                                                  sort_profile_key ^ (uint64_t)try_sg, count,
                                                  largest_buffer, total_device_bytes,
                                                  &device, &device_index);
        if (status == SULFUR_STATUS_SUCCESS) {
            use_sg = try_sg;
            break;
        }
        if (status != SULFUR_STATUS_UNSUPPORTED) {
            return status;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_device_info *dinfo = &context->scheduler->devices[device_index].info;
    if (blocks > dinfo->limits.max_workgroup_count[0] ||
        g0 > dinfo->limits.max_workgroup_count[0]) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double setup_started = sulfur_math_now();
    if (context->sort_device != device) {
        destroy_sort_buffers(context);
        for (size_t i = 0U; i < 8U; ++i) {
            if (context->sort_pipelines[i] != NULL) {
                (void)sulfur_compute_pipeline_destroy(context->sort_pipelines[i]);
                context->sort_pipelines[i] = NULL;
            }
        }
        context->sort_device = device;
    }
    if (context->sort_pipelines[pipe_idx] == NULL) {
        status = sulfur_compute_prepare(program, device, &context->sort_pipelines[pipe_idx]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    uint64_t buffer_allocations = 0U;
    uint64_t buffer_reuses = 0U;
    if (context->sort_data_capacity < data_bytes ||
        context->sort_histogram_capacity < hist_bytes ||
        context->sort_scan_capacity[0] < scan0_bytes ||
        context->sort_scan_capacity[1] < scan1_bytes) {
        destroy_sort_buffers(context);
        const uint64_t main_sizes[4] = {data_bytes, data_bytes, hist_bytes, hist_bytes};
        for (size_t i = 0U; i < 4U; ++i) {
            const sulfur_buffer_desc desc = {
                .size = main_sizes[i],
                .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                         SULFUR_BUFFER_TRANSFER_DESTINATION,
                .preference = SULFUR_MEMORY_DEVICE,
            };
            status = sulfur_buffer_create(device, &desc, &context->sort_buffers[i]);
            if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
                sulfur_math_evict_idle(context, device_index);
                status = sulfur_buffer_create(device, &desc, &context->sort_buffers[i]);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                destroy_sort_buffers(context);
                return status == SULFUR_STATUS_ALLOCATION_FAILED ?
                       SULFUR_STATUS_UNSUPPORTED : status;
            }
            ++buffer_allocations;
        }
        const uint64_t scan_sizes[4] = {scan0_bytes, scan0_bytes, scan1_bytes, scan1_bytes};
        for (size_t i = 0U; i < 4U; ++i) {
            const sulfur_buffer_desc desc = {
                .size = scan_sizes[i],
                .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                         SULFUR_BUFFER_TRANSFER_DESTINATION,
                .preference = SULFUR_MEMORY_DEVICE,
            };
            status = sulfur_buffer_create(device, &desc, &context->sort_scan_buffers[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                destroy_sort_buffers(context);
                return status == SULFUR_STATUS_ALLOCATION_FAILED ?
                       SULFUR_STATUS_UNSUPPORTED : status;
            }
            ++buffer_allocations;
        }
        sulfur_buffer_info binfo = {0};
        if (sulfur_buffer_get_info(context->sort_buffers[0], &binfo) == SULFUR_STATUS_SUCCESS &&
            !binfo.memory.host_visible) {
            const uint64_t stg_bytes = data_bytes < (64ULL * 1024ULL * 1024ULL)
                ? data_bytes : (64ULL * 1024ULL * 1024ULL);
            const sulfur_buffer_desc up_desc = {
                .size = stg_bytes,
                .usage = SULFUR_BUFFER_TRANSFER_SOURCE,
                .preference = SULFUR_MEMORY_UPLOAD,
            };
            const sulfur_buffer_desc dn_desc = {
                .size = stg_bytes,
                .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
                .preference = SULFUR_MEMORY_READBACK,
            };
            if (sulfur_buffer_create(device, &up_desc, &context->sort_upload_staging) ==
                    SULFUR_STATUS_SUCCESS &&
                sulfur_buffer_create(device, &dn_desc, &context->sort_readback_staging) ==
                    SULFUR_STATUS_SUCCESS) {
                context->sort_staging_capacity = stg_bytes;
                buffer_allocations += 2U;
            } else {
                sulfur_buffer_destroy(context->sort_upload_staging);
                sulfur_buffer_destroy(context->sort_readback_staging);
                context->sort_upload_staging = NULL;
                context->sort_readback_staging = NULL;
            }
        }
        const sulfur_buffer_desc flag_desc = {
            .size = sizeof(uint32_t),
            .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                     SULFUR_BUFFER_TRANSFER_DESTINATION,
            .preference = SULFUR_MEMORY_HOST,
        };
        if (sulfur_buffer_create(device, &flag_desc, &context->sort_flag_buffer) ==
                SULFUR_STATUS_SUCCESS) {
            ++buffer_allocations;
        } else {
            context->sort_flag_buffer = NULL;
        }
        context->sort_data_capacity = data_bytes;
        context->sort_histogram_capacity = hist_bytes;
        context->sort_scan_capacity[0] = scan0_bytes;
        context->sort_scan_capacity[1] = scan1_bytes;
    } else {
        buffer_reuses = 8U + (context->sort_upload_staging != NULL ? 2U : 0U) +
                        (context->sort_flag_buffer != NULL ? 1U : 0U);
    }
    const double setup_seconds = sulfur_math_now() - setup_started;

    const double op_started = sulfur_math_now();
    double convert_seconds = 0.0;
    double reconstruct_seconds = 0.0;
    uint64_t temp_host_bytes = 0U;
    if (is_float) {
        if (context->sort_flag_buffer != NULL) {
            const uint32_t zero_flag = 0U;
            status = sulfur_buffer_write(context->sort_flag_buffer, 0U, &zero_flag,
                                         sizeof(zero_flag));
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } else {
            const double nt0 = sulfur_math_now();
            const bool has_nan = wide ? array_has_nan_f64(values, count)
                                      : array_has_nan_f32(values, count);
            convert_seconds += sulfur_math_now() - nt0;
            if (has_nan) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    void *transfer_ptr = values;
    radix_pair *packed = NULL;
#if !SULFUR_SORT_LITTLE_ENDIAN
    if (wide) {
        const double conv_t0 = sulfur_math_now();
        packed = malloc((size_t)data_bytes);
        if (packed == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        temp_host_bytes = data_bytes;
        const uint64_t *src64 = values;
        for (uint64_t i = 0U; i < count; ++i) {
            packed[i] = (radix_pair){(uint32_t)src64[i], (uint32_t)(src64[i] >> 32U)};
        }
        transfer_ptr = packed;
        convert_seconds = sulfur_math_now() - conv_t0;
    }
#endif

    const double upload_started = sulfur_math_now();
    if (context->sort_upload_staging != NULL) {
        uint64_t off = 0U;
        while (off < data_bytes && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (data_bytes - off) < context->sort_staging_capacity
                ? (data_bytes - off) : context->sort_staging_capacity;
            status = sulfur_buffer_write_staged(context->sort_buffers[0], off,
                                                (const char *)transfer_ptr + (size_t)off,
                                                chunk, context->sort_upload_staging);
            off += chunk;
        }
    } else {
        status = sulfur_buffer_write(context->sort_buffers[0], 0U, transfer_ptr, data_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(packed);
        return status;
    }
    const double upload_seconds = sulfur_math_now() - upload_started;

    sulfur_buffer *source = context->sort_buffers[0];
    sulfur_buffer *target = context->sort_buffers[1];
    sulfur_buffer *counts_buf = context->sort_buffers[2];
    sulfur_buffer *offsets_buf = context->sort_buffers[3];
    sulfur_buffer *sums0_buf = context->sort_scan_buffers[0];
    sulfur_buffer *scan0_buf = context->sort_scan_buffers[1];
    sulfur_buffer *sums1_buf = context->sort_scan_buffers[2];
    sulfur_buffer *scan1_buf = context->sort_scan_buffers[3];
    sulfur_compute_pipeline *pipe = context->sort_pipelines[pipe_idx];

    radix_batch_builder builder = {.count = 0U};
    const uint32_t total_bits = wide ? 64U : 32U;
    const uint32_t pass_count = total_bits / radix_bits;
    const bool check_gpu_nan = is_float && context->sort_flag_buffer != NULL;

    for (uint32_t pass = 0U; pass < pass_count; ++pass) {
        const uint32_t shift = pass * radix_bits;
        const uint32_t in_flag = (is_float && pass == 0U) ? RADIX_FLAG_FLOAT_IN : 0U;
        const uint32_t out_flag = (is_float && pass + 1U == pass_count) ? RADIX_FLAG_FLOAT_OUT : 0U;

        /* Phase 0: Privatized Histogram -> SoA counts_buf[bin * blocks + block] */
        const bool gpu_nan_stage = (check_gpu_nan && pass == 0U);
        const radix_push p_hist = {(uint32_t)count, shift, (uint32_t)blocks,
                                   RADIX_PHASE_HISTOGRAM, in_flag, 0U};
        append_radix_stage(&builder, pipe, source, target, data_bytes,
                           counts_buf, hist_bytes, offsets_buf, hist_bytes,
                           gpu_nan_stage ? context->sort_flag_buffer : sums0_buf,
                           gpu_nan_stage ? sizeof(uint32_t) : scan0_bytes,
                           &p_hist, (uint32_t)blocks, 0U);

        /* Phase 1/2: Hierarchical parallel exclusive prefix scan over hist_elems */
        const radix_push p_s0 = {(uint32_t)hist_elems, 0U, (uint32_t)g0,
                                 RADIX_PHASE_SCAN_BLOCKS, 0U, 0U};
        append_radix_stage(&builder, pipe, source, target, data_bytes,
                           counts_buf, hist_bytes, offsets_buf, hist_bytes,
                           sums0_buf, scan0_bytes, &p_s0, (uint32_t)g0, 1U);
        if (g0 > 1U) {
            const radix_push p_s1 = {(uint32_t)g0, 0U, (uint32_t)g1,
                                     RADIX_PHASE_SCAN_BLOCKS, 0U, 0U};
            append_radix_stage(&builder, pipe, source, target, data_bytes,
                               sums0_buf, scan0_bytes, scan0_buf, scan0_bytes,
                               sums1_buf, scan1_bytes, &p_s1, (uint32_t)g1, 1U);
            if (g1 > 1U) {
                /* Level 2: single workgroup scans <= 1024 entries; counts_buf is dead now */
                const radix_push p_s2 = {(uint32_t)g1, 0U, 1U,
                                         RADIX_PHASE_SCAN_BLOCKS, 0U, 0U};
                append_radix_stage(&builder, pipe, source, target, data_bytes,
                                   sums1_buf, scan1_bytes, scan1_buf, scan1_bytes,
                                   counts_buf, hist_bytes, &p_s2, 1U, 1U);
                const radix_push p_a1 = {(uint32_t)g0, 0U, (uint32_t)g1,
                                         RADIX_PHASE_SCAN_ADD, 0U, 0U};
                append_radix_stage(&builder, pipe, source, target, data_bytes,
                                   scan1_buf, scan1_bytes, scan0_buf, scan0_bytes,
                                   sums1_buf, scan1_bytes, &p_a1, (uint32_t)g1, 1U);
            }
            const radix_push p_a0 = {(uint32_t)hist_elems, 0U, (uint32_t)g0,
                                     RADIX_PHASE_SCAN_ADD, 0U, 0U};
            append_radix_stage(&builder, pipe, source, target, data_bytes,
                               scan0_buf, scan0_bytes, offsets_buf, hist_bytes,
                               sums0_buf, scan0_bytes, &p_a0, (uint32_t)g0, 1U);
        }

        /* Phase 3: Parallel stable local radix sort + coalesced global scatter */
        const radix_push p_scat = {(uint32_t)count, shift, (uint32_t)blocks,
                                   RADIX_PHASE_SCATTER, in_flag | out_flag, 0U};
        append_radix_stage(&builder, pipe, source, target, data_bytes,
                           offsets_buf, hist_bytes, offsets_buf, hist_bytes,
                           sums0_buf, scan0_bytes, &p_scat, (uint32_t)blocks, 2U);

        sulfur_buffer *swap = source;
        source = target;
        target = swap;
    }

    double stage_dev_seconds[128] = {0};
    const sulfur_compute_batch batch = {
        .stages = builder.stages,
        .stage_count = builder.count,
        .measure_stages = true,
        .stage_device_seconds = stage_dev_seconds,
        .stage_device_capacity = builder.count,
    };
    sulfur_compute_timing batch_timing;
    status = sulfur_compute_execute_batch(&batch, &batch_timing);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(packed);
        return status;
    }

    if (check_gpu_nan) {
        uint32_t nan_flag = 0U;
        status = sulfur_buffer_read(context->sort_flag_buffer, 0U, &nan_flag, sizeof(nan_flag));
        if (status != SULFUR_STATUS_SUCCESS) {
            free(packed);
            return status;
        }
        if (nan_flag != 0U) {
            free(packed);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }

    double hist_dev = 0.0;
    double pref_dev = 0.0;
    double scat_dev = 0.0;
    const bool has_dev_time = batch_timing.device_time_available;
    if (has_dev_time && batch_timing.stage_count == builder.count) {
        for (uint32_t i = 0U; i < builder.count; ++i) {
            if (builder.kinds[i] == 0U) {
                hist_dev += stage_dev_seconds[i];
            } else if (builder.kinds[i] == 1U) {
                pref_dev += stage_dev_seconds[i];
            } else {
                scat_dev += stage_dev_seconds[i];
            }
        }
    }
    const double compute_host = batch_timing.complete_host_seconds;
    const double dev_sum = hist_dev + pref_dev + scat_dev;
    double hist_host = 0.0;
    double pref_host = 0.0;
    double scat_host = 0.0;
    if (has_dev_time && dev_sum > 0.0) {
        hist_host = compute_host * (hist_dev / dev_sum);
        pref_host = compute_host * (pref_dev / dev_sum);
        scat_host = compute_host * (scat_dev / dev_sum);
    } else if (builder.count > 0U) {
        uint32_t kc[3] = {0U, 0U, 0U};
        for (uint32_t i = 0U; i < builder.count; ++i) {
            ++kc[builder.kinds[i]];
        }
        hist_host = compute_host * ((double)kc[0] / (double)builder.count);
        pref_host = compute_host * ((double)kc[1] / (double)builder.count);
        scat_host = compute_host * ((double)kc[2] / (double)builder.count);
    }
    const uint32_t dispatches = builder.count;

    const double readback_started = sulfur_math_now();
    if (context->sort_readback_staging != NULL) {
        uint64_t off = 0U;
        while (off < data_bytes && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (data_bytes - off) < context->sort_staging_capacity
                ? (data_bytes - off) : context->sort_staging_capacity;
            status = sulfur_buffer_read_staged(source, off,
                                               (char *)transfer_ptr + (size_t)off,
                                               chunk, context->sort_readback_staging);
            off += chunk;
        }
    } else {
        status = sulfur_buffer_read(source, 0U, transfer_ptr, data_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(packed);
        return status;
    }
    const double readback_seconds = sulfur_math_now() - readback_started;

#if !SULFUR_SORT_LITTLE_ENDIAN
    if (packed != NULL) {
        const double rec_t0 = sulfur_math_now();
        uint64_t *dst64 = values;
        for (uint64_t i = 0U; i < count; ++i) {
            dst64[i] = ((uint64_t)packed[i].high << 32U) | packed[i].low;
        }
        reconstruct_seconds = sulfur_math_now() - rec_t0;
        free(packed);
    }
#endif

    sulfur_memory_stats memory = {0};
    (void)sulfur_device_memory_stats(device, &memory);
    const double recurring_elapsed = pre_host_seconds + (sulfur_math_now() - op_started);
    const double compute_device = has_dev_time ? batch_timing.device_seconds : 0.0;
    const uint64_t staging_bytes = context->sort_upload_staging != NULL
        ? context->sort_staging_capacity * 2U : 0U;

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = recurring_elapsed + setup_seconds,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = compute_host,
        .compute_device_seconds = compute_device,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = 1U,
        .participating_devices = 1U,
        .partitions = 1U,
        .scheduled_stages = dispatches,
        .buffer_allocations = buffer_allocations,
        .buffer_reuses = buffer_reuses,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = total_device_bytes,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = 1U,
        .dispatches = dispatches,
        .memory_barriers = batch_timing.barrier_count,
        .upload_bytes = data_bytes,
        .readback_bytes = data_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "%s-%ubit", use_sg ? "batched-subgroup-radix" : "batched-gpu-radix", radix_bits);
    if (!use_sg) {
        snprintf(context->last_diagnostics.exclusion_reason,
                 sizeof(context->last_diagnostics.exclusion_reason),
                 "%s", force_subgroup == 0
                     ? "ordinary radix selected by measured recurring cost"
                     : "device lacks subgroup arithmetic/compute");
    }
    context->last_sort_diagnostics = (sulfur_sort_diagnostics){
        .radix_bits = radix_bits,
        .radix_passes = pass_count,
        .dispatches = dispatches,
        .submissions = 1U,
        .histogram_host_seconds = hist_host,
        .histogram_device_seconds = hist_dev,
        .prefix_host_seconds = pref_host,
        .prefix_device_seconds = pref_dev,
        .scatter_host_seconds = scat_host,
        .scatter_device_seconds = scat_dev,
        .convert_seconds = convert_seconds + pre_host_seconds,
        .reconstruct_seconds = reconstruct_seconds,
        .temp_host_bytes = temp_host_bytes,
        .temp_device_bytes = total_device_bytes + staging_bytes,
        .has_device_time = has_dev_time,
        .has_histogram_time = true,
        .has_prefix_time = true,
        .has_scatter_time = true,
    };
    snprintf(context->last_sort_diagnostics.algorithm,
             sizeof(context->last_sort_diagnostics.algorithm),
             "gpu-radix-%ubit", radix_bits);

    sulfur_scheduler_resident_observe(context->scheduler, device_index, program,
                                      sort_profile_key ^ (uint64_t)use_sg, count,
                                      upload_seconds, compute_host, compute_device,
                                      readback_seconds, has_dev_time);
    /* Record COMPLETE recurring caller-visible cost decomposed into fixed, transfer, and compute */
    const double work_ops = count > 1U ? (double)count * log2((double)count) : 0.0;
    const double xfer_bytes = (double)(data_bytes * 2U);
    if (record_profile && work_ops > 0.0 && xfer_bytes > 0.0 && isfinite(recurring_elapsed)) {
        sulfur_math_class_profile *profile =
            &context->profiles[SULFUR_MATH_CLASS_SORT][wide ? 1U : 0U];
        const double xfer_s = upload_seconds + readback_seconds;
        const double fixed_s = (has_dev_time && compute_host > compute_device)
            ? (compute_host - compute_device) : 0.0;
        const double comp_s = recurring_elapsed > (xfer_s + fixed_s)
            ? (recurring_elapsed - xfer_s - fixed_s) : 0.0;
        const double obs_op = comp_s / work_ops;
        const double obs_byte = xfer_s / xfer_bytes;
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
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sort_device_radix(sulfur_math_context *context, void *values,
                                       uint64_t count, bool wide, bool is_float,
                                       uint32_t radix_bits)
{
    if (context == NULL || values == NULL || count == 0U ||
        (radix_bits != 4U && radix_bits != 8U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return radix_sort_device_impl(context, values, count, wide, is_float, radix_bits, -1, 0.0, false);
}

static sulfur_status sort_select_radix_device(sulfur_math_context *context, void *values,
                                              uint64_t count, bool wide, bool is_float,
                                              double pre_host_seconds)
{
    const uint64_t size_bucket = count < 65536U ? 0U :
                                 count < 524288U ? 1U :
                                 count < 4194304U ? 2U : 3U;
    const uint64_t variant_key = (0xA00ULL << 32U) | ((uint64_t)wide << 16U) | size_bucket;
    /* 0 = 8-bit subgroup, 1 = 8-bit ordinary, 2 = 4-bit subgroup, 3 = 4-bit ordinary */
    const uint32_t cands[4] = {0U, 1U, 2U, 3U};
    for (uint32_t attempt = 0U; attempt < 4U; ++attempt) {
        const uint32_t chosen = sulfur_math_variant_choose(context, variant_key, cands, 4U);
        const uint32_t bits = chosen < 2U ? 8U : 4U;
        const int force_sg = (chosen & 1U) == 0U ? 1 : 0;
        const sulfur_status st = radix_sort_device_impl(context, values, count, wide, is_float,
                                                        bits, force_sg, pre_host_seconds, true);
        if (st == SULFUR_STATUS_SUCCESS) {
            const double rec = context->last_diagnostics.elapsed_seconds -
                               context->last_diagnostics.initialization_seconds;
            const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                              context->last_diagnostics.initialization_seconds > 0.01;
            sulfur_math_variant_observe_ex(
                context, variant_key, chosen,
                rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
            return SULFUR_STATUS_SUCCESS;
        }
        if (st == SULFUR_STATUS_UNSUPPORTED) {
            sulfur_math_variant_mark_unavailable(context, variant_key, chosen);
            continue;
        }
        return st;
    }
    return SULFUR_STATUS_UNSUPPORTED;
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

static void record_native_sort_diag(sulfur_math_context *context, uint32_t passes,
                                    double convert_s, double reconstruct_s,
                                    uint64_t temp_host_bytes)
{
    if (context == NULL) {
        return;
    }
    context->last_sort_diagnostics = (sulfur_sort_diagnostics){
        .radix_bits = 8U,
        .radix_passes = passes,
        .convert_seconds = convert_s,
        .reconstruct_seconds = reconstruct_s,
        .temp_host_bytes = temp_host_bytes,
    };
    snprintf(context->last_sort_diagnostics.algorithm,
             sizeof(context->last_sort_diagnostics.algorithm), "native-radix-8bit");
}

static sulfur_status sort_u32_core(sulfur_math_context *context, void *values,
                                   uint64_t count, bool is_float, double pre_host_seconds)
{
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double operation_started = sulfur_math_now();
    const double work_ops = (double)count * log2((double)count);
    const uint64_t xfer = bytes * 2U;

    if (context != NULL &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_SORT, false, work_ops, xfer)) {
        const sulfur_status accelerated = sort_select_radix_device(
            context, values, count, false, is_float, pre_host_seconds);
        if (accelerated == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (accelerated != SULFUR_STATUS_UNSUPPORTED) {
            return accelerated;
        }
    }

    if (!is_float && count <= UINT32_MAX && context != NULL &&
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
                const double merge_t0 = sulfur_math_now();
                const sulfur_status merged = merge_natural_runs_u32(values, count);
                const double merge_s = sulfur_math_now() - merge_t0;
                sulfur_math_end_operation(context, operation_started);
                context->last_sort_diagnostics = (sulfur_sort_diagnostics){
                    .dispatches = (uint32_t)context->last_diagnostics.partitions,
                    .submissions = (uint32_t)context->last_diagnostics.partitions,
                    .merge_seconds = merge_s,
                    .temp_host_bytes = bytes,
                    .has_device_time = context->last_diagnostics.compute_device_seconds > 0.0,
                };
                snprintf(context->last_sort_diagnostics.algorithm,
                         sizeof(context->last_sort_diagnostics.algorithm),
                         "gpu-bitonic-block+merge");
                return merged;
            }
            sulfur_math_end_operation(context, operation_started);
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    double conv_s = 0.0;
    double rec_s = 0.0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (is_float) {
        const double ct0 = sulfur_math_now();
        if (array_has_nan_f32(values, count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        float *fvals = values;
        uint32_t *uvals = values;
        for (uint64_t i = 0U; i < count; ++i) {
            uvals[i] = f32_to_sortable_u32(fvals[i]);
        }
        conv_s = sulfur_math_now() - ct0;
        status = radix_sort_u32(uvals, count);
        const double rt0 = sulfur_math_now();
        for (uint64_t i = 0U; i < count; ++i) {
            fvals[i] = sortable_u32_to_f32(uvals[i]);
        }
        rec_s = sulfur_math_now() - rt0;
    } else {
        status = radix_sort_u32(values, count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double total_elapsed = pre_host_seconds + (sulfur_math_now() - started);
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, false,
                                  work_ops, xfer, total_elapsed);
        record_native_sort_diag(context, 4U, conv_s + pre_host_seconds, rec_s, bytes);
    }
    return status;
}

static sulfur_status sort_u64_core(sulfur_math_context *context, void *values,
                                   uint64_t count, bool is_float, double pre_host_seconds)
{
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, sizeof(uint64_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double work_ops = (double)count * log2((double)count);
    const uint64_t xfer = bytes <= UINT64_MAX / 2U ? bytes * 2U : UINT64_MAX;

    if (context != NULL &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_SORT, true, work_ops, xfer)) {
        const sulfur_status accelerated = sort_select_radix_device(
            context, values, count, true, is_float, pre_host_seconds);
        if (accelerated == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (accelerated != SULFUR_STATUS_UNSUPPORTED) {
            return accelerated;
        }
    }

    const double started = sulfur_math_now();
    double conv_s = 0.0;
    double rec_s = 0.0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (is_float) {
        const double ct0 = sulfur_math_now();
        if (array_has_nan_f64(values, count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        double *dvals = values;
        uint64_t *uvals = values;
        for (uint64_t i = 0U; i < count; ++i) {
            uvals[i] = f64_to_sortable_u64(dvals[i]);
        }
        conv_s = sulfur_math_now() - ct0;
        status = radix_sort_u64(uvals, count);
        const double rt0 = sulfur_math_now();
        for (uint64_t i = 0U; i < count; ++i) {
            dvals[i] = sortable_u64_to_f64(uvals[i]);
        }
        rec_s = sulfur_math_now() - rt0;
    } else {
        status = radix_sort_u64(values, count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double total_elapsed = pre_host_seconds + (sulfur_math_now() - started);
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_SORT, true,
                                  work_ops, xfer, total_elapsed);
        record_native_sort_diag(context, 8U, conv_s + pre_host_seconds, rec_s, bytes);
    }
    return status;
}

sulfur_status sulfur_sort_u32(sulfur_math_context *context, uint32_t *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        record_native_sort_diag(context, 0U, 0.0, 0.0, 0U);
        return SULFUR_STATUS_SUCCESS;
    }
    return sort_u32_core(context, values, count, false, 0.0);
}

sulfur_status sulfur_sort_u64(sulfur_math_context *context, uint64_t *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        record_native_sort_diag(context, 0U, 0.0, 0.0, 0U);
        return SULFUR_STATUS_SUCCESS;
    }
    return sort_u64_core(context, values, count, false, 0.0);
}

sulfur_status sulfur_sort_f32(sulfur_math_context *context, float *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        if (isnan(values[0])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        record_native_sort_diag(context, 0U, 0.0, 0.0, 0U);
        return SULFUR_STATUS_SUCCESS;
    }
    return sort_u32_core(context, values, count, true, 0.0);
}

sulfur_status sulfur_sort_f64(sulfur_math_context *context, double *values, uint64_t count)
{
    if (values == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 1U) {
        if (isnan(values[0])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        record_native_sort_diag(context, 0U, 0.0, 0.0, 0U);
        return SULFUR_STATUS_SUCCESS;
    }
    return sort_u64_core(context, values, count, true, 0.0);
}
