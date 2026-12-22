#include "math/math_internal.h"

#include <math.h>

#include "src/math/statistics/random_walk_fp32.inc"
#include "src/math/statistics/random_walk_fp64.inc"

#define SULFUR_WALK_MAX_WORKGROUPS 1024U

typedef struct walk_push {
    uint32_t first_lo;
    uint32_t first_hi;
    uint32_t count;
    uint32_t steps;
    uint32_t seed_lo;
    uint32_t seed_hi;
    uint32_t workgroups;
    uint32_t pad;
} walk_push;

typedef struct walk_state {
    uint32_t steps;
    uint64_t seed;
    bool fp64;
    double sum_r;
    double comp_r;
    double sum_r2;
    double comp_r2;
    double max_r;
} walk_state;

static uint32_t walk_workgroup_count(uint32_t count)
{
    const uint32_t groups = (count - 1U) / 256U + 1U;
    return groups > SULFUR_WALK_MAX_WORKGROUPS ? SULFUR_WALK_MAX_WORKGROUPS : groups;
}

static uint32_t walk_hash(uint32_t s0, uint32_t s1, uint32_t t_lo, uint32_t t_hi, uint32_t step)
{
    uint32_t x = t_lo ^ (step * 0x9E3779B9U) ^ s0;
    uint32_t y = t_hi ^ (step * 0x85EBCA6BU) ^ s1;
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= y;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

static void walk_unit_dir_f64(uint32_t h, double *dx, double *dy)
{
    const uint32_t q = h >> 30U;
    const double u = ((double)(h & 0x3FFFFFFFU) + 0.5) * 1.46291807926715968105e-9 -
                     0.78539816339744830962;
    const double u2 = u * u;
    const double s = u * (1.0 + u2 * (-1.0 / 6.0 + u2 * (1.0 / 120.0 +
        u2 * (-1.0 / 5040.0 + u2 * (1.0 / 362880.0 +
        u2 * (-1.0 / 39916800.0 + u2 * (1.0 / 6227020800.0 -
        u2 * (1.0 / 1307674368000.0))))))));
    const double c = 1.0 + u2 * (-0.5 + u2 * (1.0 / 24.0 +
        u2 * (-1.0 / 720.0 + u2 * (1.0 / 40320.0 +
        u2 * (-1.0 / 3628800.0 + u2 * (1.0 / 479001600.0 -
        u2 * (1.0 / 87178291200.0)))))));
    if (q == 0U) {
        *dx = c;
        *dy = s;
    } else if (q == 1U) {
        *dx = -s;
        *dy = c;
    } else if (q == 2U) {
        *dx = -c;
        *dy = -s;
    } else {
        *dx = s;
        *dy = -c;
    }
}

static void walk_unit_dir_f32(uint32_t h, float *dx, float *dy)
{
    const uint32_t q = h >> 30U;
    const float u = ((float)(h & 0x3FFFFFFFU) + 0.5f) * 1.4629180792671597e-9f -
                    0.7853981633974483f;
    const float u2 = u * u;
    const float s = u * (1.0f + u2 * (-1.0f / 6.0f + u2 * (1.0f / 120.0f - u2 * (1.0f / 5040.0f))));
    const float c = 1.0f + u2 * (-0.5f + u2 * (1.0f / 24.0f - u2 * (1.0f / 720.0f)));
    if (q == 0U) {
        *dx = c;
        *dy = s;
    } else if (q == 1U) {
        *dx = -s;
        *dy = c;
    } else if (q == 2U) {
        *dx = -c;
        *dy = -s;
    } else {
        *dx = s;
        *dy = -c;
    }
}

static sulfur_status walk_partition(void *user, uint64_t first, uint32_t count,
                                    void *push, uint32_t size, uint32_t workgroups[3])
{
    const walk_state *state = user;
    if (size != sizeof(walk_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t groups = walk_workgroup_count(count);
    walk_push *p = push;
    p->first_lo = (uint32_t)(first & 0xFFFFFFFFULL);
    p->first_hi = (uint32_t)(first >> 32U);
    p->count = count;
    p->steps = state->steps;
    p->seed_lo = (uint32_t)(state->seed & 0xFFFFFFFFULL);
    p->seed_hi = (uint32_t)(state->seed >> 32U);
    p->workgroups = groups;
    p->pad = 0U;
    workgroups[0] = groups;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status walk_collect(void *user, uint64_t first, uint32_t count,
                                  const void *data, uint64_t size)
{
    walk_state *state = user;
    (void)first;
    const uint32_t groups = walk_workgroup_count(count);
    const uint64_t vec4_bytes = state->fp64 ? (4U * sizeof(double)) : (4U * sizeof(float));
    if (size < (uint64_t)groups * vec4_bytes) {
        return SULFUR_STATUS_COMPUTE_FAILED;
    }
    for (uint32_t i = 0U; i < groups; ++i) {
        double sr = 0.0;
        double sr2 = 0.0;
        double mr = 0.0;
        if (state->fp64) {
            const double *v = (const double *)data + (size_t)i * 4U;
            sr = v[0];
            sr2 = v[1];
            mr = v[2];
        } else {
            const float *v = (const float *)data + (size_t)i * 4U;
            sr = (double)v[0];
            sr2 = (double)v[1];
            mr = (double)v[2];
        }
        const double tr = state->sum_r + sr;
        if (fabs(state->sum_r) >= fabs(sr)) {
            state->comp_r += (state->sum_r - tr) + sr;
        } else {
            state->comp_r += (sr - tr) + state->sum_r;
        }
        state->sum_r = tr;

        const double tr2 = state->sum_r2 + sr2;
        if (fabs(state->sum_r2) >= fabs(sr2)) {
            state->comp_r2 += (state->sum_r2 - tr2) + sr2;
        } else {
            state->comp_r2 += (sr2 - tr2) + state->sum_r2;
        }
        state->sum_r2 = tr2;

        if (mr > state->max_r) {
            state->max_r = mr;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status random_walk_run(sulfur_math_context *context, bool fp64, uint64_t trials,
                                     uint32_t steps, uint64_t seed,
                                     sulfur_random_walk_stats *stats)
{
    if (stats == NULL || trials == 0U || steps == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)trials * (double)steps * 24.0;
    const uint64_t vec4_bytes = fp64 ? (4U * sizeof(double)) : (4U * sizeof(float));
    const uint64_t partial_bytes = SULFUR_WALK_MAX_WORKGROUPS * vec4_bytes;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_STATISTICS, fp64,
                                    work_ops, partial_bytes)) {
        const sulfur_compute_binding_description descs[1] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
        const sulfur_compute_program_description prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_random_walk_fp64_spirv :
                            (const void *)sulfur_math_random_walk_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_random_walk_fp64_spirv) :
                                 sizeof(sulfur_math_random_walk_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 1U,
            .push_constant_size = sizeof(walk_push),
            .local_size = {256U, 1U, 1U},
            .shared_memory_bytes = (uint32_t)(3U * 256U * elem),
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_RANDOM_WALK_F64 :
                                                 SULFUR_MATH_PROG_RANDOM_WALK_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[1] = {
                {.binding = 0U, .partial_bytes = partial_bytes, .collect = walk_collect},
            };
            walk_state state = {
                .steps = steps,
                .seed = seed,
                .fp64 = fp64,
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = trials,
                .bindings = bindings,
                .binding_count = 1U,
                .partition = walk_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 48U) ^ (900ULL << 32U) ^ steps,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_STATISTICS, fp64, work_ops, partial_bytes, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                const double mean_r = (state.sum_r + state.comp_r) / (double)trials;
                const double mean_r2 = (state.sum_r2 + state.comp_r2) / (double)trials;
                stats->mean_displacement = mean_r;
                stats->mean_squared_displacement = mean_r2;
                stats->variance = fmax(0.0, mean_r2 - mean_r * mean_r);
                stats->max_displacement = state.max_r;
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    const uint32_t s0 = (uint32_t)(seed & 0xFFFFFFFFULL);
    const uint32_t s1 = (uint32_t)(seed >> 32U);
    double sum_r = 0.0;
    double comp_r = 0.0;
    double sum_r2 = 0.0;
    double comp_r2 = 0.0;
    double max_r = 0.0;
    for (uint64_t t = 0U; t < trials; ++t) {
        const uint32_t t_lo = (uint32_t)(t & 0xFFFFFFFFULL);
        const uint32_t t_hi = (uint32_t)(t >> 32U);
        double r = 0.0;
        double r2 = 0.0;
        if (fp64) {
            double px = 0.0;
            double py = 0.0;
            for (uint32_t step = 0U; step < steps; ++step) {
                double dx = 0.0;
                double dy = 0.0;
                walk_unit_dir_f64(walk_hash(s0, s1, t_lo, t_hi, step), &dx, &dy);
                px += dx;
                py += dy;
            }
            r2 = px * px + py * py;
            r = sqrt(r2);
        } else {
            float px = 0.0f;
            float py = 0.0f;
            for (uint32_t step = 0U; step < steps; ++step) {
                float dx = 0.0f;
                float dy = 0.0f;
                walk_unit_dir_f32(walk_hash(s0, s1, t_lo, t_hi, step), &dx, &dy);
                px += dx;
                py += dy;
            }
            const float rf2 = px * px + py * py;
            r2 = (double)rf2;
            r = (double)sqrtf(rf2);
        }
        const double tr = sum_r + r;
        if (fabs(sum_r) >= fabs(r)) {
            comp_r += (sum_r - tr) + r;
        } else {
            comp_r += (r - tr) + sum_r;
        }
        sum_r = tr;

        const double tr2 = sum_r2 + r2;
        if (fabs(sum_r2) >= fabs(r2)) {
            comp_r2 += (sum_r2 - tr2) + r2;
        } else {
            comp_r2 += (r2 - tr2) + sum_r2;
        }
        sum_r2 = tr2;

        if (r > max_r) {
            max_r = r;
        }
    }
    const double mean_r = (sum_r + comp_r) / (double)trials;
    const double mean_r2 = (sum_r2 + comp_r2) / (double)trials;
    stats->mean_displacement = mean_r;
    stats->mean_squared_displacement = mean_r2;
    stats->variance = fmax(0.0, mean_r2 - mean_r * mean_r);
    stats->max_displacement = max_r;
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_STATISTICS, fp64,
                              work_ops, 0U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_random_walk_2d_f32(sulfur_math_context *context, uint64_t trials,
                                        uint32_t steps, uint64_t seed,
                                        sulfur_random_walk_stats *stats)
{
    return random_walk_run(context, false, trials, steps, seed, stats);
}

sulfur_status sulfur_random_walk_2d_f64(sulfur_math_context *context, uint64_t trials,
                                        uint32_t steps, uint64_t seed,
                                        sulfur_random_walk_stats *stats)
{
    return random_walk_run(context, true, trials, steps, seed, stats);
}
