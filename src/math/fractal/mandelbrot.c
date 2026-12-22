#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>

#include "src/math/fractal/mandelbrot_fp32.inc"
#include "src/math/fractal/mandelbrot_fp64.inc"

typedef struct mandelbrot_push_f32 {
    uint32_t width, rows, max_iterations, base_row;
    float min_x, step_x, min_y, step_y;
} mandelbrot_push_f32;

typedef struct mandelbrot_push_f64 {
    uint32_t width, rows, max_iterations, base_row;
    double min_x, step_x, min_y, step_y;
} mandelbrot_push_f64;

typedef struct mandelbrot_state {
    uint32_t width;
    uint32_t max_iterations;
    bool wide;
    uint32_t *output;
    double min_x, step_x, min_y, step_y;
} mandelbrot_state;

static sulfur_status mandelbrot_partition(void *user, uint64_t first, uint32_t count,
                                          void *push, uint32_t size, uint32_t workgroups[3])
{
    const mandelbrot_state *state = user;
    if (state == NULL || first > UINT32_MAX ||
        (uint64_t)count * state->width > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (state->wide) {
        if (size != sizeof(mandelbrot_push_f64)) return SULFUR_STATUS_INVALID_ARGUMENT;
        *(mandelbrot_push_f64 *)push = (mandelbrot_push_f64){
            state->width, count, state->max_iterations, (uint32_t)first,
            state->min_x, state->step_x, state->min_y, state->step_y};
    } else {
        if (size != sizeof(mandelbrot_push_f32)) return SULFUR_STATUS_INVALID_ARGUMENT;
        *(mandelbrot_push_f32 *)push = (mandelbrot_push_f32){
            state->width, count, state->max_iterations, (uint32_t)first,
            (float)state->min_x, (float)state->step_x,
            (float)state->min_y, (float)state->step_y};
    }
    const uint32_t groups = (uint32_t)(((uint64_t)count * state->width - 1U) / 256U + 1U);
    workgroups[0] = groups > 65535U ? 65535U : groups;
    workgroups[1] = (groups - 1U) / workgroups[0] + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static void mandelbrot_native(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const mandelbrot_state *state = user;
    const uint32_t width = state->width, max_iterations = state->max_iterations;
    const double min_x = state->min_x, min_y = state->min_y, step_x = state->step_x, step_y = state->step_y;
    const bool wide = state->wide;
    uint32_t *iterations = state->output;
    for (uint64_t y = first; y < end; ++y) {
        for (uint32_t x = 0U; x < width; ++x) {
            uint32_t iteration = 0U;
            if (wide) {
                const double cx = min_x + ((double)x + 0.5) * step_x;
                const double cy = min_y + ((double)y + 0.5) * step_y;
                double zx = 0.0, zy = 0.0;
                while (iteration < max_iterations && zx * zx + zy * zy <= 4.0) {
                    const double next_x = zx * zx - zy * zy + cx;
                    zy = 2.0 * zx * zy + cy;
                    zx = next_x;
                    ++iteration;
                }
            } else {
                const float cx = (float)min_x + ((float)x + 0.5f) * (float)step_x;
                const float cy = (float)min_y + ((float)y + 0.5f) * (float)step_y;
                float zx = 0.0f, zy = 0.0f;
                while (iteration < max_iterations && zx * zx + zy * zy <= 4.0f) {
                    const float next_x = zx * zx - zy * zy + cx;
                    zy = 2.0f * zx * zy + cy;
                    zx = next_x;
                    ++iteration;
                }
            }
            iterations[y * width + x] = iteration;
        }
    }
}

static sulfur_status mandelbrot_run(sulfur_math_context *context, bool wide,
                                    uint32_t width, uint32_t height,
                                    double min_x, double max_x, double min_y, double max_y,
                                    uint32_t max_iterations, uint32_t *iterations)
{
    if (width == 0U || height == 0U || max_iterations == 0U || iterations == NULL ||
        !isfinite(min_x) || !isfinite(max_x) || !isfinite(min_y) || !isfinite(max_y) ||
        !(max_x > min_x) || !(max_y > min_y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t count = 0U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(width, height, &count) ||
        !sulfur_math_mul_u64(count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double step_x = (max_x - min_x) / width;
    const double step_y = (max_y - min_y) / height;
    if (!isfinite(step_x) || !isfinite(step_y)) return SULFUR_STATUS_INVALID_RANGE;
    const double work_ops = (double)count * max_iterations * 12.0;
    mandelbrot_state state = {.width = width, .max_iterations = max_iterations, .wide = wide,
        .output = iterations, .min_x = min_x, .step_x = step_x, .min_y = min_y, .step_y = step_y};
    const double started = sulfur_math_now();
    if (context != NULL && count <= UINT32_MAX &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_FRACTAL, wide,
                                    work_ops, bytes)) {
        const sulfur_compute_binding_description binding = {
            .binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
            .access = SULFUR_COMPUTE_WRITE};
        const sulfur_compute_program_description description = {
            .spirv = wide ? (const void *)sulfur_math_mandelbrot_fp64_spirv :
                            (const void *)sulfur_math_mandelbrot_fp32_spirv,
            .spirv_size = wide ? sizeof(sulfur_math_mandelbrot_fp64_spirv) :
                                 sizeof(sulfur_math_mandelbrot_fp32_spirv),
            .entry_point = "main", .bindings = &binding, .binding_count = 1U,
            .push_constant_size = wide ? sizeof(mandelbrot_push_f64) :
                                         sizeof(mandelbrot_push_f32),
            .local_size = {256U, 1U, 1U}, .required_features = {.float_64 = wide},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = wide ? SULFUR_MATH_PROG_MANDELBROT_F64 :
                                               SULFUR_MATH_PROG_MANDELBROT_F32;
        sulfur_status status = sulfur_math_get_program(context, id, &description, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding output = {
                .binding = 0U, .output = iterations,
                .bytes_per_element = (uint64_t)width * sizeof(uint32_t)};
            const sulfur_scheduler_workload workload = {
                .program = program, .element_count = height,
                .bindings = &output, .binding_count = 1U,
                .partition = mandelbrot_partition, .user = &state,
                .native_partition = mandelbrot_native, .native_user = &state,
                .profile_key = ((uint64_t)wide << 48U) ^ max_iterations ^ 0x4D414E44ULL};
            sulfur_math_begin_operation(context);
            status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_FRACTAL,
                                                   wide, work_ops, bytes, &workload);
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_math_end_operation(context, started);
                return status;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) return status;
        }
    }
    const double native_started = sulfur_math_now();
    const uint32_t workers = context != NULL ? sulfur_scheduler_run_native(height, work_ops, mandelbrot_native, &state) :
        sulfur_scheduler_native_for(NULL, height, work_ops, mandelbrot_native, &state);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_FRACTAL, wide, work_ops,
        bytes, sulfur_math_now() - native_started, workers, workers > 1U ? "native-multi" : "native-single", NULL, NULL);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mandelbrot_f32(sulfur_math_context *context, uint32_t width,
                                    uint32_t height, float min_x, float max_x,
                                    float min_y, float max_y, uint32_t max_iterations,
                                    uint32_t *iterations)
{
    return mandelbrot_run(context, false, width, height, min_x, max_x, min_y,
                          max_y, max_iterations, iterations);
}

sulfur_status sulfur_mandelbrot_f64(sulfur_math_context *context, uint32_t width,
                                    uint32_t height, double min_x, double max_x,
                                    double min_y, double max_y, uint32_t max_iterations,
                                    uint32_t *iterations)
{
    return mandelbrot_run(context, true, width, height, min_x, max_x, min_y,
                          max_y, max_iterations, iterations);
}
