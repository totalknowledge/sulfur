#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
#include <string.h>

#include "src/math/arithmetic/array_binary_fp32.inc"
#include "src/math/arithmetic/array_binary_fp64.inc"
#include "src/math/arithmetic/array_unary_fp32.inc"
#include "src/math/arithmetic/array_unary_fp64.inc"

enum {
    ARRAY_UNARY_NEG = 0U,
    ARRAY_UNARY_ABS = 1U,
    ARRAY_UNARY_SCALE = 2U,
    ARRAY_UNARY_ADD_SCALAR = 3U,
    ARRAY_UNARY_SCALAR_DIV = 4U,
    ARRAY_UNARY_CLAMP = 5U,
};

enum {
    ARRAY_BINARY_ADD = 0U,
    ARRAY_BINARY_SUB = 1U,
    ARRAY_BINARY_MUL = 2U,
    ARRAY_BINARY_DIV = 3U,
    ARRAY_BINARY_MIN = 4U,
    ARRAY_BINARY_MAX = 5U,
    ARRAY_BINARY_LERP = 6U,
};

typedef struct array_push_f32 {
    uint32_t count;
    uint32_t opcode;
    float p0;
    float p1;
} array_push_f32;

typedef struct array_push_f64 {
    uint32_t count;
    uint32_t opcode;
    double p0;
    double p1;
} array_push_f64;

typedef struct array_dispatch_state {
    uint32_t opcode;
    bool fp64;
    double p0;
    double p1;
} array_dispatch_state;

float sulfur_math_abs_f32(float value)
{
    return fabsf(value);
}

double sulfur_math_abs_f64(double value)
{
    return fabs(value);
}

float sulfur_math_min_f32(float a, float b)
{
    return fminf(a, b);
}

double sulfur_math_min_f64(double a, double b)
{
    return fmin(a, b);
}

float sulfur_math_max_f32(float a, float b)
{
    return fmaxf(a, b);
}

double sulfur_math_max_f64(double a, double b)
{
    return fmax(a, b);
}

float sulfur_math_clamp_f32(float value, float low, float high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

double sulfur_math_clamp_f64(double value, double low, double high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

float sulfur_math_lerp_f32(float a, float b, float t)
{
    return a + (b - a) * t;
}

double sulfur_math_lerp_f64(double a, double b, double t)
{
    return a + (b - a) * t;
}

bool sulfur_math_approx_equal_f32(float a, float b, float abs_tol, float rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0f || rel_tol < 0.0f) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const float diff = fabsf(a - b);
    const float scale = fmaxf(fabsf(a), fabsf(b));
    return diff <= abs_tol + rel_tol * scale;
}

bool sulfur_math_approx_equal_f64(double a, double b, double abs_tol, double rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0 || rel_tol < 0.0) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const double diff = fabs(a - b);
    const double scale = fmax(fabs(a), fabs(b));
    return diff <= abs_tol + rel_tol * scale;
}

float sulfur_math_deg_to_rad_f32(float degrees)
{
    return degrees * (SULFUR_MATH_PI_F32 / 180.0f);
}

double sulfur_math_deg_to_rad_f64(double degrees)
{
    return degrees * (SULFUR_MATH_PI_F64 / 180.0);
}

float sulfur_math_rad_to_deg_f32(float radians)
{
    return radians * (180.0f / SULFUR_MATH_PI_F32);
}

double sulfur_math_rad_to_deg_f64(double radians)
{
    return radians * (180.0 / SULFUR_MATH_PI_F64);
}

float sulfur_math_wrap_angle_f32(float radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const float two_pi = 2.0f * SULFUR_MATH_PI_F32;
    float wrapped = fmodf(radians + SULFUR_MATH_PI_F32, two_pi);
    if (wrapped < 0.0f) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F32;
}

double sulfur_math_wrap_angle_f64(double radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const double two_pi = 2.0 * SULFUR_MATH_PI_F64;
    double wrapped = fmod(radians + SULFUR_MATH_PI_F64, two_pi);
    if (wrapped < 0.0) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F64;
}

int32_t sulfur_math_min_i32(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

int32_t sulfur_math_max_i32(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

int32_t sulfur_math_clamp_i32(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i32(int32_t value, int32_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT32_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_math_min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

uint32_t sulfur_math_max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

uint32_t sulfur_math_clamp_u32(uint32_t value, uint32_t low, uint32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

int64_t sulfur_math_min_i64(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

int64_t sulfur_math_max_i64(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

int64_t sulfur_math_clamp_i64(int64_t value, int64_t low, int64_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i64(int64_t value, int64_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT64_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_math_min_u64(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

uint64_t sulfur_math_max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

uint64_t sulfur_math_clamp_u64(uint64_t value, uint64_t low, uint64_t high)
{
    return value < low ? low : (value > high ? high : value);
}

static sulfur_status array_partition(void *user, uint64_t first, uint32_t count,
                                     void *push, uint32_t size, uint32_t workgroups[3])
{
    const array_dispatch_state *state = user;
    (void)first;
    if (state->fp64) {
        if (size != sizeof(array_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        array_push_f64 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->p0 = state->p0;
        params->p1 = state->p1;
    } else {
        if (size != sizeof(array_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        array_push_f32 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->p0 = (float)state->p0;
        params->p1 = (float)state->p1;
    }
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status array_run_unary(sulfur_math_context *context, uint32_t opcode,
                                     bool fp64, const void *in, void *out, uint64_t count,
                                     double p0, double p1)
{
    if (in == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (opcode == ARRAY_UNARY_CLAMP && (isnan(p0) || isnan(p1) || p0 > p1)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem_size = fp64 ? sizeof(double) : sizeof(float);
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem_size, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)count * (opcode == ARRAY_UNARY_CLAMP ? 2.0 : 1.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_ARRAY_UNARY, fp64,
                                    work_ops, bytes * 2U)) {
        const sulfur_compute_binding_desc descs[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_array_unary_fp64_spirv :
                            (const void *)sulfur_math_array_unary_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_array_unary_fp64_spirv) :
                                 sizeof(sulfur_math_array_unary_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 2U,
            .push_constant_size = fp64 ? sizeof(array_push_f64) : sizeof(array_push_f32),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_ARRAY_UNARY_F64 :
                                                 SULFUR_MATH_PROG_ARRAY_UNARY_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[2] = {
                {.binding = 0U, .input = in, .bytes_per_element = elem_size},
                {.binding = 1U, .output = out, .bytes_per_element = elem_size},
            };
            array_dispatch_state state = {.opcode = opcode, .fp64 = fp64, .p0 = p0, .p1 = p1};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 2U,
                .partition = array_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 32U) | opcode,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_ARRAY_UNARY, fp64, work_ops, bytes * 2U, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (fp64) {
        const double *src = in;
        double *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            const double x = src[i];
            switch (opcode) {
                case ARRAY_UNARY_NEG: dst[i] = -x; break;
                case ARRAY_UNARY_ABS: dst[i] = fabs(x); break;
                case ARRAY_UNARY_SCALE: dst[i] = x * p0; break;
                case ARRAY_UNARY_ADD_SCALAR: dst[i] = x + p0; break;
                case ARRAY_UNARY_SCALAR_DIV: dst[i] = p0 / x; break;
                case ARRAY_UNARY_CLAMP: dst[i] = sulfur_math_clamp_f64(x, p0, p1); break;
                default: break;
            }
        }
    } else {
        const float *src = in;
        float *dst = out;
        const float fp0 = (float)p0;
        const float fp1 = (float)p1;
        for (uint64_t i = 0U; i < count; ++i) {
            const float x = src[i];
            switch (opcode) {
                case ARRAY_UNARY_NEG: dst[i] = -x; break;
                case ARRAY_UNARY_ABS: dst[i] = fabsf(x); break;
                case ARRAY_UNARY_SCALE: dst[i] = x * fp0; break;
                case ARRAY_UNARY_ADD_SCALAR: dst[i] = x + fp0; break;
                case ARRAY_UNARY_SCALAR_DIV: dst[i] = fp0 / x; break;
                case ARRAY_UNARY_CLAMP: dst[i] = sulfur_math_clamp_f32(x, fp0, fp1); break;
                default: break;
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_UNARY, fp64,
                              work_ops, bytes * 2U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status array_run_binary(sulfur_math_context *context, uint32_t opcode,
                                      bool fp64, const void *a, const void *b, void *out,
                                      uint64_t count, double p0)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem_size = fp64 ? sizeof(double) : sizeof(float);
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem_size, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(a, out, bytes) ||
        sulfur_math_ranges_partial_overlap(b, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)count * (opcode == ARRAY_BINARY_LERP ? 3.0 : 1.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_ARRAY_BINARY, fp64,
                                    work_ops, bytes * 3U)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_array_binary_fp64_spirv :
                            (const void *)sulfur_math_array_binary_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_array_binary_fp64_spirv) :
                                 sizeof(sulfur_math_array_binary_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = fp64 ? sizeof(array_push_f64) : sizeof(array_push_f32),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_ARRAY_BINARY_F64 :
                                                 SULFUR_MATH_PROG_ARRAY_BINARY_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = elem_size},
                {.binding = 1U, .input = b, .bytes_per_element = elem_size},
                {.binding = 2U, .output = out, .bytes_per_element = elem_size},
            };
            array_dispatch_state state = {.opcode = opcode, .fp64 = fp64, .p0 = p0};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = array_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 32U) | (16U + opcode),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_ARRAY_BINARY, fp64, work_ops, bytes * 3U, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (fp64) {
        const double *sa = a;
        const double *sb = b;
        double *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            switch (opcode) {
                case ARRAY_BINARY_ADD: dst[i] = sa[i] + sb[i]; break;
                case ARRAY_BINARY_SUB: dst[i] = sa[i] - sb[i]; break;
                case ARRAY_BINARY_MUL: dst[i] = sa[i] * sb[i]; break;
                case ARRAY_BINARY_DIV: dst[i] = sa[i] / sb[i]; break;
                case ARRAY_BINARY_MIN: dst[i] = fmin(sa[i], sb[i]); break;
                case ARRAY_BINARY_MAX: dst[i] = fmax(sa[i], sb[i]); break;
                case ARRAY_BINARY_LERP: dst[i] = sa[i] + (sb[i] - sa[i]) * p0; break;
                default: break;
            }
        }
    } else {
        const float *sa = a;
        const float *sb = b;
        float *dst = out;
        const float t = (float)p0;
        for (uint64_t i = 0U; i < count; ++i) {
            switch (opcode) {
                case ARRAY_BINARY_ADD: dst[i] = sa[i] + sb[i]; break;
                case ARRAY_BINARY_SUB: dst[i] = sa[i] - sb[i]; break;
                case ARRAY_BINARY_MUL: dst[i] = sa[i] * sb[i]; break;
                case ARRAY_BINARY_DIV: dst[i] = sa[i] / sb[i]; break;
                case ARRAY_BINARY_MIN: dst[i] = fminf(sa[i], sb[i]); break;
                case ARRAY_BINARY_MAX: dst[i] = fmaxf(sa[i], sb[i]); break;
                case ARRAY_BINARY_LERP: dst[i] = sa[i] + (sb[i] - sa[i]) * t; break;
                default: break;
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, fp64,
                              work_ops, bytes * 3U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_ADD, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_add_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_ADD, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_sub_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_SUB, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_sub_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_SUB, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_mul_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MUL, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_mul_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MUL, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_div_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_DIV, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_div_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_DIV, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_neg_f32(sulfur_math_context *context, const float *in, float *out,
                                   uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_NEG, false, in, out, count, 0.0, 0.0);
}

sulfur_status sulfur_array_neg_f64(sulfur_math_context *context, const double *in, double *out,
                                   uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_NEG, true, in, out, count, 0.0, 0.0);
}

sulfur_status sulfur_array_abs_f32(sulfur_math_context *context, const float *in, float *out,
                                   uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_ABS, false, in, out, count, 0.0, 0.0);
}

sulfur_status sulfur_array_abs_f64(sulfur_math_context *context, const double *in, double *out,
                                   uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_ABS, true, in, out, count, 0.0, 0.0);
}

sulfur_status sulfur_array_min_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MIN, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_min_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MIN, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_max_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MAX, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_max_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_MAX, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_array_scale_f32(sulfur_math_context *context, const float *in, float scalar,
                                     float *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_SCALE, false, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_scale_f64(sulfur_math_context *context, const double *in, double scalar,
                                     double *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_SCALE, true, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_add_scalar_f32(sulfur_math_context *context, const float *in,
                                          float scalar, float *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_ADD_SCALAR, false, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_add_scalar_f64(sulfur_math_context *context, const double *in,
                                          double scalar, double *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_ADD_SCALAR, true, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_scalar_div_f32(sulfur_math_context *context, float scalar,
                                          const float *in, float *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_SCALAR_DIV, false, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_scalar_div_f64(sulfur_math_context *context, double scalar,
                                          const double *in, double *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_SCALAR_DIV, true, in, out, count, scalar, 0.0);
}

sulfur_status sulfur_array_clamp_f32(sulfur_math_context *context, const float *in, float low,
                                     float high, float *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_CLAMP, false, in, out, count, low, high);
}

sulfur_status sulfur_array_clamp_f64(sulfur_math_context *context, const double *in, double low,
                                     double high, double *out, uint64_t count)
{
    return array_run_unary(context, ARRAY_UNARY_CLAMP, true, in, out, count, low, high);
}

sulfur_status sulfur_array_lerp_f32(sulfur_math_context *context, const float *a, const float *b,
                                    float t, float *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_LERP, false, a, b, out, count, t);
}

sulfur_status sulfur_array_lerp_f64(sulfur_math_context *context, const double *a, const double *b,
                                    double t, double *out, uint64_t count)
{
    return array_run_binary(context, ARRAY_BINARY_LERP, true, a, b, out, count, t);
}

static sulfur_status validate_int_arrays(const void *a, const void *b, void *out,
                                         uint64_t count, uint64_t elem_size)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, elem_size, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(a, out, bytes) ||
        sulfur_math_ranges_partial_overlap(b, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int32_t sum = 0;
        if (__builtin_add_overflow(a[i], b[i], &sum)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = sum;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_sub_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int32_t diff = 0;
        if (__builtin_sub_overflow(a[i], b[i], &diff)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = diff;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_mul_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int32_t prod = 0;
        if (__builtin_mul_overflow(a[i], b[i], &prod)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = prod;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_div_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (b[i] == 0 || (a[i] == INT32_MIN && b[i] == -1)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] / b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (a[i] > UINT32_MAX - b[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] + b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_sub_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (a[i] < b[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] - b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_mul_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (b[i] != 0U && a[i] > UINT32_MAX / b[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] * b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_div_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (b[i] == 0U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] / b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, false,
                              (double)count, count * 12U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int64_t sum = 0;
        if (__builtin_add_overflow(a[i], b[i], &sum)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = sum;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_sub_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int64_t diff = 0;
        if (__builtin_sub_overflow(a[i], b[i], &diff)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = diff;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_mul_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        int64_t prod = 0;
        if (__builtin_mul_overflow(a[i], b[i], &prod)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = prod;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_div_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (b[i] == 0 || (a[i] == INT64_MIN && b[i] == -1)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] / b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (a[i] > UINT64_MAX - b[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] + b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_sub_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (a[i] < b[i]) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] - b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_mul_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        uint64_t prod = 0U;
        if (!sulfur_math_mul_u64(a[i], b[i], &prod)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = prod;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_div_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    const sulfur_status valid = validate_int_arrays(a, b, out, count, sizeof(*out));
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const double started = sulfur_math_now();
    for (uint64_t i = 0U; i < count; ++i) {
        if (b[i] == 0U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        out[i] = a[i] / b[i];
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_ARRAY_BINARY, true,
                              (double)count, count * 24U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}
