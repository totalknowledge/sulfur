#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/convolution/gaussian_h_fp32.inc"
#include "src/math/convolution/gaussian_h_fp64.inc"
#include "src/math/convolution/gaussian_v_fp32.inc"
#include "src/math/convolution/gaussian_v_fp64.inc"
#include "src/math/convolution/gaussian_fused_fp32.inc"
#include "src/math/convolution/gaussian_fused_fp64.inc"

typedef struct gauss_h_push {
    uint32_t width;
    uint32_t rows;
    uint32_t radius;
    uint32_t pad;
} gauss_h_push;

typedef struct gauss_v_push {
    uint32_t width;
    uint32_t rows;
    uint32_t radius;
    uint32_t row_offset;
    uint32_t avail_rows;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} gauss_v_push;

typedef struct gauss_state {
    uint32_t width;
    uint32_t height;
    uint32_t radius;
} gauss_state;

static sulfur_status gauss_h_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const gauss_state *state = user;
    (void)first;
    if (size != sizeof(gauss_h_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gauss_h_push *p = push;
    p->width = state->width;
    p->rows = count;
    p->radius = state->radius;
    p->pad = 0U;
    workgroups[0] = (state->width - 1U) / 16U + 1U;
    workgroups[1] = (count - 1U) / 16U + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status gauss_v_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const gauss_state *state = user;
    if (size != sizeof(gauss_v_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t first_halo = first > state->radius ? first - state->radius : 0U;
    const uint64_t tail = state->height - (first + count);
    const uint64_t end_halo = state->radius < tail
        ? first + count + state->radius : state->height;
    gauss_v_push *p = push;
    p->width = state->width;
    p->rows = count;
    p->radius = state->radius;
    p->row_offset = (uint32_t)(first - first_halo);
    p->avail_rows = (uint32_t)(end_halo - first_halo);
    p->pad0 = 0U;
    p->pad1 = 0U;
    p->pad2 = 0U;
    workgroups[0] = (state->width - 1U) / 16U + 1U;
    workgroups[1] = (count - 1U) / 16U + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gaussian_kernel_f64(uint32_t radius, double sigma, double *weights)
{
    if (weights == NULL || !isfinite(sigma) || sigma <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t taps = 2U * radius + 1U;
    const double inv_2s2 = 1.0 / (2.0 * sigma * sigma);
    double sum = 0.0;
    for (uint32_t k = 0U; k < taps; ++k) {
        const double d = (double)k - (double)radius;
        const double w = exp(-(d * d) * inv_2s2);
        weights[k] = w;
        sum += w;
    }
    if (!(sum > 0.0) || !isfinite(sum)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t k = 0U; k < taps; ++k) {
        weights[k] /= sum;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gaussian_kernel_f32(uint32_t radius, float sigma, float *weights)
{
    if (weights == NULL || !isfinite(sigma) || sigma <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t taps = 2U * radius + 1U;
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_gaussian_kernel_f64(radius, (double)sigma, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            weights[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}

static sulfur_status convolve_gaussian_run(sulfur_math_context *context, bool fp64,
                                           const void *in, void *out,
                                           uint32_t width, uint32_t height,
                                           uint32_t radius, double sigma, uint32_t passes)
{
    if (in == NULL || out == NULL || width == 0U || height == 0U || passes == 0U ||
        !isfinite(sigma) || sigma <= 0.0 || radius > 1024U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t pixels = 0U;
    uint64_t image_bytes = 0U;
    if (!sulfur_math_mul_u64(width, height, &pixels) ||
        !sulfur_math_mul_u64(pixels, elem, &image_bytes) || image_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, image_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool in_place = in == out;
    const uint32_t taps = 2U * radius + 1U;
    const uint64_t kernel_bytes = (uint64_t)taps * elem;
    void *weights = malloc((size_t)kernel_bytes);
    const bool fused = radius <= 16U;
    const bool need_temp = !fused || passes > 1U || in_place;
    void *temp = need_temp ? malloc((size_t)image_bytes) : NULL;
    if (weights == NULL || (need_temp && temp == NULL)) {
        free(weights);
        free(temp);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status kstat = fp64
        ? sulfur_gaussian_kernel_f64(radius, sigma, weights)
        : sulfur_gaussian_kernel_f32(radius, (float)sigma, weights);
    if (kstat != SULFUR_STATUS_SUCCESS) {
        free(weights);
        free(temp);
        return kstat;
    }

    const double pass_ops = (double)pixels * (double)taps * 2.0;
    const uint64_t pass_xfer = image_bytes * 2U + kernel_bytes;
    const uint64_t row_bytes = (uint64_t)width * elem;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_CONVOLUTION, fp64,
                                    pass_ops * 2.0, pass_xfer * 2U)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc h_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_gaussian_h_fp64_spirv :
                            (const void *)sulfur_math_gaussian_h_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_h_fp64_spirv) :
                                 sizeof(sulfur_math_gaussian_h_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gauss_h_push),
            .local_size = {16U, 16U, 1U},
            .required_features = {.float_64 = fp64},
        };
        const sulfur_compute_program_desc v_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_gaussian_v_fp64_spirv :
                            (const void *)sulfur_math_gaussian_v_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_v_fp64_spirv) :
                                 sizeof(sulfur_math_gaussian_v_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gauss_v_push),
            .local_size = {16U, 16U, 1U},
            .required_features = {.float_64 = fp64},
        };
        if (fused) {
            const sulfur_compute_program_desc fused_desc = {
                .spirv = fp64 ? (const void *)sulfur_math_gaussian_fused_fp64_spirv :
                                (const void *)sulfur_math_gaussian_fused_fp32_spirv,
                .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_fused_fp64_spirv) :
                                     sizeof(sulfur_math_gaussian_fused_fp32_spirv),
                .entry_point = "main",
                .bindings = descs,
                .binding_count = 3U,
                .push_constant_size = sizeof(gauss_v_push),
                .local_size = {16U, 16U, 1U},
                .shared_memory_bytes = 48U * 16U * (uint32_t)elem,
                .required_features = {.float_64 = fp64},
            };
            sulfur_compute_program *program = NULL;
            const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_GAUSS_FUSED_F64 :
                                                  SULFUR_MATH_PROG_GAUSS_FUSED_F32;
            if (sulfur_math_get_program(context, id, &fused_desc, &program) ==
                SULFUR_STATUS_SUCCESS) {
                sulfur_math_begin_operation(context);
                gauss_state state = {.width = width, .height = height, .radius = radius};
                sulfur_status sched = SULFUR_STATUS_SUCCESS;
                const void *src_buf = in;
                void *dst_buf = in_place ? temp : (((passes & 1U) != 0U) ? out : temp);
                for (uint32_t p = 0U; p < passes; ++p) {
                    const sulfur_scheduler_binding bindings[3] = {
                        {.binding = 0U, .input = src_buf,
                         .bytes_per_element = row_bytes, .halo_elements = radius},
                        {.binding = 1U, .input = weights, .shared_bytes = kernel_bytes},
                        {.binding = 2U, .output = dst_buf, .bytes_per_element = row_bytes},
                    };
                    const sulfur_scheduler_workload workload = {
                        .program = program,
                        .element_count = height,
                        .bindings = bindings,
                        .binding_count = 3U,
                        .partition = gauss_v_partition,
                        .user = &state,
                        .profile_key = ((uint64_t)fp64 << 48U) ^ (1102ULL << 32U) ^
                                       ((uint64_t)width << 12U) ^ radius,
                    };
                    sched = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_CONVOLUTION,
                                                          fp64, pass_ops * 2.0, pass_xfer,
                                                          &workload);
                    if (sched != SULFUR_STATUS_SUCCESS) {
                        break;
                    }
                    if (p + 1U < passes) {
                        src_buf = dst_buf;
                        dst_buf = (dst_buf == out) ? temp : out;
                    }
                }
                if (sched == SULFUR_STATUS_SUCCESS && dst_buf != out) {
                    memcpy(out, dst_buf, (size_t)image_bytes);
                }
                sulfur_math_end_operation(context, operation_started);
                if (sched == SULFUR_STATUS_SUCCESS) {
                    free(weights);
                    free(temp);
                    return SULFUR_STATUS_SUCCESS;
                }
                if (sched != SULFUR_STATUS_UNSUPPORTED) {
                    free(weights);
                    free(temp);
                    return sched;
                }
            }
        }
        sulfur_compute_program *prog_h = NULL;
        sulfur_compute_program *prog_v = NULL;
        const sulfur_math_program_id id_h = fp64 ? SULFUR_MATH_PROG_GAUSS_H_F64 :
                                                   SULFUR_MATH_PROG_GAUSS_H_F32;
        const sulfur_math_program_id id_v = fp64 ? SULFUR_MATH_PROG_GAUSS_V_F64 :
                                                   SULFUR_MATH_PROG_GAUSS_V_F32;
        if (!fused &&
            sulfur_math_get_program(context, id_h, &h_desc, &prog_h) == SULFUR_STATUS_SUCCESS &&
            sulfur_math_get_program(context, id_v, &v_desc, &prog_v) == SULFUR_STATUS_SUCCESS) {
            sulfur_math_begin_operation(context);
            gauss_state state = {.width = width, .height = height, .radius = radius};
            sulfur_status sched = SULFUR_STATUS_SUCCESS;
            for (uint32_t p = 0U; p < passes; ++p) {
                const void *src_img = (p == 0U) ? in : out;
                const sulfur_scheduler_binding h_bindings[3] = {
                    {.binding = 0U, .input = src_img, .bytes_per_element = row_bytes},
                    {.binding = 1U, .input = weights, .shared_bytes = kernel_bytes},
                    {.binding = 2U, .output = temp, .bytes_per_element = row_bytes},
                };
                const sulfur_scheduler_workload h_work = {
                    .program = prog_h,
                    .element_count = height,
                    .bindings = h_bindings,
                    .binding_count = 3U,
                    .partition = gauss_h_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 48U) ^ (1100ULL << 32U) ^
                                   ((uint64_t)width << 12U) ^ radius,
                };
                sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_CONVOLUTION, fp64, pass_ops, pass_xfer, &h_work);
                if (sched != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                const sulfur_scheduler_binding v_bindings[3] = {
                    {.binding = 0U, .input = temp, .bytes_per_element = row_bytes,
                     .halo_elements = radius},
                    {.binding = 1U, .input = weights, .shared_bytes = kernel_bytes},
                    {.binding = 2U, .output = out, .bytes_per_element = row_bytes},
                };
                const sulfur_scheduler_workload v_work = {
                    .program = prog_v,
                    .element_count = height,
                    .bindings = v_bindings,
                    .binding_count = 3U,
                    .partition = gauss_v_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 48U) ^ (1101ULL << 32U) ^
                                   ((uint64_t)width << 12U) ^ radius,
                };
                sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_CONVOLUTION, fp64, pass_ops, pass_xfer, &v_work);
                if (sched != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
            sulfur_math_end_operation(context, operation_started);
            if (sched == SULFUR_STATUS_SUCCESS) {
                free(weights);
                free(temp);
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                free(weights);
                free(temp);
                return sched;
            }
        }
    }

    if (temp == NULL) {
        temp = malloc((size_t)image_bytes);
        if (temp == NULL) {
            free(weights);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    const double started = sulfur_math_now();
    const int r = (int)radius;
    const int w = (int)width;
    const int h = (int)height;
    for (uint32_t p = 0U; p < passes; ++p) {
        if (fp64) {
            const double *src = (p == 0U) ? (const double *)in : (const double *)out;
            const double *kw = weights;
            double *tmp = temp;
            double *dst = out;
            for (int y = 0; y < h; ++y) {
                const size_t row = (size_t)y * (size_t)width;
                for (int x = 0; x < w; ++x) {
                    double acc = 0.0;
                    for (int k = -r; k <= r; ++k) {
                        int sx = x + k;
                        if (sx < 0) {
                            sx = 0;
                        } else if (sx >= w) {
                            sx = w - 1;
                        }
                        acc += src[row + (size_t)sx] * kw[k + r];
                    }
                    tmp[row + (size_t)x] = acc;
                }
            }
            for (int y = 0; y < h; ++y) {
                const size_t dst_row = (size_t)y * (size_t)width;
                memset(&dst[dst_row], 0, (size_t)row_bytes);
                for (int k = -r; k <= r; ++k) {
                    int sy = y + k;
                    if (sy < 0) {
                        sy = 0;
                    } else if (sy >= h) {
                        sy = h - 1;
                    }
                    const double wk = kw[k + r];
                    const double *src_row = &tmp[(size_t)sy * (size_t)width];
                    double *out_row = &dst[dst_row];
                    for (uint32_t x = 0U; x < width; ++x) {
                        out_row[x] += src_row[x] * wk;
                    }
                }
            }
        } else {
            const float *src = (p == 0U) ? (const float *)in : (const float *)out;
            const float *kw = weights;
            float *tmp = temp;
            float *dst = out;
            for (int y = 0; y < h; ++y) {
                const size_t row = (size_t)y * (size_t)width;
                for (int x = 0; x < w; ++x) {
                    float acc = 0.0f;
                    for (int k = -r; k <= r; ++k) {
                        int sx = x + k;
                        if (sx < 0) {
                            sx = 0;
                        } else if (sx >= w) {
                            sx = w - 1;
                        }
                        acc += src[row + (size_t)sx] * kw[k + r];
                    }
                    tmp[row + (size_t)x] = acc;
                }
            }
            for (int y = 0; y < h; ++y) {
                const size_t dst_row = (size_t)y * (size_t)width;
                memset(&dst[dst_row], 0, (size_t)row_bytes);
                for (int k = -r; k <= r; ++k) {
                    int sy = y + k;
                    if (sy < 0) {
                        sy = 0;
                    } else if (sy >= h) {
                        sy = h - 1;
                    }
                    const float wk = kw[k + r];
                    const float *src_row = &tmp[(size_t)sy * (size_t)width];
                    float *out_row = &dst[dst_row];
                    for (uint32_t x = 0U; x < width; ++x) {
                        out_row[x] += src_row[x] * wk;
                    }
                }
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_CONVOLUTION, fp64,
                              pass_ops * 2.0 * (double)passes, pass_xfer * 2U * passes,
                              sulfur_math_now() - started);
    free(weights);
    free(temp);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_convolve_gaussian_2d_f32(sulfur_math_context *context,
                                              const float *in, float *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, float sigma, uint32_t passes)
{
    return convolve_gaussian_run(context, false, in, out, width, height,
                                 radius, (double)sigma, passes);
}

sulfur_status sulfur_convolve_gaussian_2d_f64(sulfur_math_context *context,
                                              const double *in, double *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, double sigma, uint32_t passes)
{
    return convolve_gaussian_run(context, true, in, out, width, height,
                                 radius, sigma, passes);
}
