#ifdef SULFUR_CURVES_ONLY
#include <sulfur/math/arithmetic.h>
#include <limits.h>
#include <math.h>
#else
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "src/math/arithmetic/array_binary_fp32.inc"
#include "src/math/arithmetic/array_binary_fp64.inc"
#include "src/math/arithmetic/array_unary_fp32.inc"
#include "src/math/arithmetic/array_unary_fp64.inc"
#endif

#ifndef SULFUR_CURVES_ONLY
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
#endif

#ifdef SULFUR_CURVES_ONLY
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
#endif

#ifndef SULFUR_CURVES_ONLY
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

typedef struct array_unary_native_ctx {
    const void *in;
    void *out;
    uint32_t opcode;
    bool fp64;
    double p0;
    double p1;
} array_unary_native_ctx;

static void array_unary_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const array_unary_native_ctx *c = user;
    if (c->fp64) {
        const double *src = c->in;
        double *dst = c->out;
        const double p0 = c->p0;
        const double p1 = c->p1;
        switch (c->opcode) {
            case ARRAY_UNARY_NEG:
                for (uint64_t i = begin; i < end; ++i) dst[i] = -src[i];
                break;
            case ARRAY_UNARY_ABS:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fabs(src[i]);
                break;
            case ARRAY_UNARY_SCALE:
                for (uint64_t i = begin; i < end; ++i) dst[i] = src[i] * p0;
                break;
            case ARRAY_UNARY_ADD_SCALAR:
                for (uint64_t i = begin; i < end; ++i) dst[i] = src[i] + p0;
                break;
            case ARRAY_UNARY_SCALAR_DIV:
                for (uint64_t i = begin; i < end; ++i) dst[i] = p0 / src[i];
                break;
            case ARRAY_UNARY_CLAMP:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sulfur_math_clamp_f64(src[i], p0, p1);
                break;
            default: break;
        }
    } else {
        const float *src = c->in;
        float *dst = c->out;
        const float fp0 = (float)c->p0;
        const float fp1 = (float)c->p1;
        switch (c->opcode) {
            case ARRAY_UNARY_NEG:
                for (uint64_t i = begin; i < end; ++i) dst[i] = -src[i];
                break;
            case ARRAY_UNARY_ABS:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fabsf(src[i]);
                break;
            case ARRAY_UNARY_SCALE:
                for (uint64_t i = begin; i < end; ++i) dst[i] = src[i] * fp0;
                break;
            case ARRAY_UNARY_ADD_SCALAR:
                for (uint64_t i = begin; i < end; ++i) dst[i] = src[i] + fp0;
                break;
            case ARRAY_UNARY_SCALAR_DIV:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fp0 / src[i];
                break;
            case ARRAY_UNARY_CLAMP:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sulfur_math_clamp_f32(src[i], fp0, fp1);
                break;
            default: break;
        }
    }
}

typedef struct array_binary_native_ctx {
    const void *a;
    const void *b;
    void *out;
    uint32_t opcode;
    bool fp64;
    double p0;
} array_binary_native_ctx;

static void array_binary_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const array_binary_native_ctx *c = user;
    if (c->fp64) {
        const double *sa = c->a;
        const double *sb = c->b;
        double *dst = c->out;
        const double t = c->p0;
        switch (c->opcode) {
            case ARRAY_BINARY_ADD:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] + sb[i];
                break;
            case ARRAY_BINARY_SUB:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] - sb[i];
                break;
            case ARRAY_BINARY_MUL:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] * sb[i];
                break;
            case ARRAY_BINARY_DIV:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] / sb[i];
                break;
            case ARRAY_BINARY_MIN:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fmin(sa[i], sb[i]);
                break;
            case ARRAY_BINARY_MAX:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fmax(sa[i], sb[i]);
                break;
            case ARRAY_BINARY_LERP:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] + (sb[i] - sa[i]) * t;
                break;
            default: break;
        }
    } else {
        const float *sa = c->a;
        const float *sb = c->b;
        float *dst = c->out;
        const float t = (float)c->p0;
        switch (c->opcode) {
            case ARRAY_BINARY_ADD:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] + sb[i];
                break;
            case ARRAY_BINARY_SUB:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] - sb[i];
                break;
            case ARRAY_BINARY_MUL:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] * sb[i];
                break;
            case ARRAY_BINARY_DIV:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] / sb[i];
                break;
            case ARRAY_BINARY_MIN:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fminf(sa[i], sb[i]);
                break;
            case ARRAY_BINARY_MAX:
                for (uint64_t i = begin; i < end; ++i) dst[i] = fmaxf(sa[i], sb[i]);
                break;
            case ARRAY_BINARY_LERP:
                for (uint64_t i = begin; i < end; ++i) dst[i] = sa[i] + (sb[i] - sa[i]) * t;
                break;
            default: break;
        }
    }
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
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_ARRAY_UNARY, opcode, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32, count, 1U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, bytes * 2U, count >= 32768U, true, reason, sizeof(reason));
    const char *excl = NULL;
    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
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
                const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                      context->last_diagnostics.initialization_seconds > 0.005 ||
                                      context->last_diagnostics.partitions >
                                          context->last_diagnostics.participating_devices;
                const double rec = context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                sulfur_math_observe_strategy(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                             rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds,
                                             was_cold);
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled execution unsupported";
    }
    const double started = sulfur_math_now();
    array_unary_native_ctx nctx = {in, out, opcode, fp64, p0, p1};
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && count >= 32768U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, array_unary_native_slice, &nctx);
    } else {
        array_unary_native_slice(&nctx, 0U, count, 0U);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_ARRAY_UNARY, fp64, work_ops,
                                 bytes * 2U, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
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
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_ARRAY_BINARY, opcode, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32, count, 1U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, bytes * 3U, count >= 32768U, true, reason, sizeof(reason));
    const char *excl = NULL;
    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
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
                const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                      context->last_diagnostics.initialization_seconds > 0.005 ||
                                      context->last_diagnostics.partitions >
                                          context->last_diagnostics.participating_devices;
                const double rec = context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                sulfur_math_observe_strategy(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                                             rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds,
                                             was_cold);
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled execution unsupported";
    }
    const double started = sulfur_math_now();
    array_binary_native_ctx nctx = {a, b, out, opcode, fp64, p0};
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && count >= 32768U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, array_binary_native_slice, &nctx);
    } else {
        array_binary_native_slice(&nctx, 0U, count, 0U);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_ARRAY_BINARY, fp64, work_ops,
                                 bytes * 3U, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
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

enum {
    ARRAY_INT_ADD = 0U,
    ARRAY_INT_SUB = 1U,
    ARRAY_INT_MUL = 2U,
    ARRAY_INT_DIV = 3U,
};

typedef struct array_int_native_ctx {
    const void *a;
    const void *b;
    void *out;
    sulfur_math_type type;
    uint32_t opcode;
    atomic_int overflow;
} array_int_native_ctx;

static void array_int_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    array_int_native_ctx *c = user;
    if (atomic_load_explicit(&c->overflow, memory_order_relaxed) != 0) {
        return;
    }
    switch (c->type) {
        case SULFUR_MATH_I32: {
            const int32_t *sa = c->a;
            const int32_t *sb = c->b;
            int32_t *dst = c->out;
            if (c->opcode == ARRAY_INT_ADD) {
                for (uint64_t i = begin; i < end; ++i) {
                    int32_t v = 0;
                    if (__builtin_add_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else if (c->opcode == ARRAY_INT_SUB) {
                for (uint64_t i = begin; i < end; ++i) {
                    int32_t v = 0;
                    if (__builtin_sub_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else if (c->opcode == ARRAY_INT_MUL) {
                for (uint64_t i = begin; i < end; ++i) {
                    int32_t v = 0;
                    if (__builtin_mul_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sb[i] == 0 || (sa[i] == INT32_MIN && sb[i] == -1)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] / sb[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U32: {
            const uint32_t *sa = c->a;
            const uint32_t *sb = c->b;
            uint32_t *dst = c->out;
            if (c->opcode == ARRAY_INT_ADD) {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sa[i] > UINT32_MAX - sb[i]) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] + sb[i];
                }
            } else if (c->opcode == ARRAY_INT_SUB) {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sa[i] < sb[i]) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] - sb[i];
                }
            } else if (c->opcode == ARRAY_INT_MUL) {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sb[i] != 0U && sa[i] > UINT32_MAX / sb[i]) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] * sb[i];
                }
            } else {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sb[i] == 0U) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] / sb[i];
                }
            }
            break;
        }
        case SULFUR_MATH_I64: {
            const int64_t *sa = c->a;
            const int64_t *sb = c->b;
            int64_t *dst = c->out;
            if (c->opcode == ARRAY_INT_ADD) {
                for (uint64_t i = begin; i < end; ++i) {
                    int64_t v = 0;
                    if (__builtin_add_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else if (c->opcode == ARRAY_INT_SUB) {
                for (uint64_t i = begin; i < end; ++i) {
                    int64_t v = 0;
                    if (__builtin_sub_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else if (c->opcode == ARRAY_INT_MUL) {
                for (uint64_t i = begin; i < end; ++i) {
                    int64_t v = 0;
                    if (__builtin_mul_overflow(sa[i], sb[i], &v)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = v;
                }
            } else {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sb[i] == 0 || (sa[i] == INT64_MIN && sb[i] == -1)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] / sb[i];
                }
            }
            break;
        }
        case SULFUR_MATH_U64: {
            const uint64_t *sa = c->a;
            const uint64_t *sb = c->b;
            uint64_t *dst = c->out;
            if (c->opcode == ARRAY_INT_ADD) {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sa[i] > UINT64_MAX - sb[i]) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] + sb[i];
                }
            } else if (c->opcode == ARRAY_INT_SUB) {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sa[i] < sb[i]) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] - sb[i];
                }
            } else if (c->opcode == ARRAY_INT_MUL) {
                for (uint64_t i = begin; i < end; ++i) {
                    uint64_t prod = 0U;
                    if (!sulfur_math_mul_u64(sa[i], sb[i], &prod)) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = prod;
                }
            } else {
                for (uint64_t i = begin; i < end; ++i) {
                    if (sb[i] == 0U) {
                        atomic_store_explicit(&c->overflow, 1, memory_order_relaxed);
                        return;
                    }
                    dst[i] = sa[i] / sb[i];
                }
            }
            break;
        }
        default: break;
    }
}

static sulfur_status array_run_int_binary(sulfur_math_context *context, sulfur_math_type type,
                                          uint32_t opcode, const void *a, const void *b,
                                          void *out, uint64_t count)
{
    const uint64_t elem_size = (type == SULFUR_MATH_I64 || type == SULFUR_MATH_U64) ? 8U : 4U;
    const sulfur_status valid = validate_int_arrays(a, b, out, count, elem_size);
    if (valid != SULFUR_STATUS_SUCCESS) {
        return valid;
    }
    const bool wide = elem_size == 8U;
    const uint64_t transfer = count * elem_size * 3U;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_ARRAY_BINARY, 32U + opcode, type, count, 1U);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, (double)count, transfer, count >= 32768U, false,
        reason, sizeof(reason));
    const double started = sulfur_math_now();
    array_int_native_ctx nctx = {
        .a = a, .b = b, .out = out, .type = type, .opcode = opcode,
    };
    atomic_init(&nctx.overflow, 0);
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), count, 16384U, array_int_native_slice, &nctx);
    } else {
        array_int_native_slice(&nctx, 0U, count, 0U);
    }
    if (atomic_load_explicit(&nctx.overflow, memory_order_relaxed) != 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_ARRAY_BINARY, wide, (double)count,
                                 transfer, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason,
                                 "checked integer overflow semantics handled natively");
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_array_add_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I32, ARRAY_INT_ADD, a, b, out, count);
}

sulfur_status sulfur_array_sub_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I32, ARRAY_INT_SUB, a, b, out, count);
}

sulfur_status sulfur_array_mul_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I32, ARRAY_INT_MUL, a, b, out, count);
}

sulfur_status sulfur_array_div_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I32, ARRAY_INT_DIV, a, b, out, count);
}

sulfur_status sulfur_array_add_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U32, ARRAY_INT_ADD, a, b, out, count);
}

sulfur_status sulfur_array_sub_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U32, ARRAY_INT_SUB, a, b, out, count);
}

sulfur_status sulfur_array_mul_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U32, ARRAY_INT_MUL, a, b, out, count);
}

sulfur_status sulfur_array_div_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U32, ARRAY_INT_DIV, a, b, out, count);
}

sulfur_status sulfur_array_add_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I64, ARRAY_INT_ADD, a, b, out, count);
}

sulfur_status sulfur_array_sub_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I64, ARRAY_INT_SUB, a, b, out, count);
}

sulfur_status sulfur_array_mul_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I64, ARRAY_INT_MUL, a, b, out, count);
}

sulfur_status sulfur_array_div_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_I64, ARRAY_INT_DIV, a, b, out, count);
}

sulfur_status sulfur_array_add_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U64, ARRAY_INT_ADD, a, b, out, count);
}

sulfur_status sulfur_array_sub_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U64, ARRAY_INT_SUB, a, b, out, count);
}

sulfur_status sulfur_array_mul_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U64, ARRAY_INT_MUL, a, b, out, count);
}

sulfur_status sulfur_array_div_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count)
{
    return array_run_int_binary(context, SULFUR_MATH_U64, ARRAY_INT_DIV, a, b, out, count);
}
#endif
