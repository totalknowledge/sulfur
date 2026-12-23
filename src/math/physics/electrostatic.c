#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "src/math/physics/electrostatic_fp32.inc"
#include "src/math/physics/electrostatic_fp64.inc"

typedef struct electrostatic_push_f32 {
    uint32_t obs_count;
    uint32_t charge_count;
    uint32_t pad0;
    uint32_t pad1;
    float k_e;
    float softening_sq;
} electrostatic_push_f32;

typedef struct electrostatic_push_f64 {
    uint32_t obs_count;
    uint32_t charge_count;
    uint32_t pad0;
    uint32_t pad1;
    double k_e;
    double softening_sq;
} electrostatic_push_f64;

typedef struct electrostatic_state {
    uint32_t charge_count;
    bool fp64;
    double k_e;
    double softening_sq;
} electrostatic_state;

static sulfur_status electrostatic_partition(void *user, uint64_t first, uint32_t count,
                                             void *push, uint32_t size, uint32_t workgroups[3])
{
    (void)first;
    if (user == NULL || push == NULL || count == 0U || count > UINT32_MAX / 3U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const electrostatic_state *state = user;
    if (state->fp64) {
        if (size != sizeof(electrostatic_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        electrostatic_push_f64 *p = push;
        p->obs_count = count;
        p->charge_count = state->charge_count;
        p->pad0 = 0U;
        p->pad1 = 0U;
        p->k_e = state->k_e;
        p->softening_sq = state->softening_sq;
    } else {
        if (size != sizeof(electrostatic_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        electrostatic_push_f32 *p = push;
        p->obs_count = count;
        p->charge_count = state->charge_count;
        p->pad0 = 0U;
        p->pad1 = 0U;
        p->k_e = (float)state->k_e;
        p->softening_sq = (float)state->softening_sq;
    }
    workgroups[0] = (count - 1U) / 128U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct electrostatic_mt_args {
    bool fp64;
    const void *charge_positions;
    const void *charges;
    uint32_t charge_count;
    const void *obs_positions;
    double k_e;
    double softening;
    void *field_out;
    void *potential_out;
} electrostatic_mt_args;

static void electrostatic_native_range(const electrostatic_mt_args *a, uint64_t start, uint64_t end)
{
    if (a->fp64) {
        const sulfur_vec3d *cpos = a->charge_positions;
        const double *q = a->charges;
        const sulfur_vec3d *opos = a->obs_positions;
        sulfur_vec3d *fout = a->field_out;
        double *vout = a->potential_out;
        const double eps2 = a->softening * a->softening;
        const double k_e = a->k_e;
        for (uint64_t i = start; i < end; ++i) {
            const double ox = opos[i].x;
            const double oy = opos[i].y;
            const double oz = opos[i].z;
            double ex = 0.0;
            double ey = 0.0;
            double ez = 0.0;
            double pot = 0.0;
            for (uint32_t j = 0U; j < a->charge_count; ++j) {
                const double dx = ox - cpos[j].x;
                const double dy = oy - cpos[j].y;
                const double dz = oz - cpos[j].z;
                const double dist_sq = dx * dx + dy * dy + dz * dz + eps2;
                const double inv_r = 1.0 / sqrt(dist_sq);
                const double q_inv_r = q[j] * inv_r;
                const double q_inv_r3 = q_inv_r * inv_r * inv_r;
                ex += dx * q_inv_r3;
                ey += dy * q_inv_r3;
                ez += dz * q_inv_r3;
                pot += q_inv_r;
            }
            fout[i] = (sulfur_vec3d){ex * k_e, ey * k_e, ez * k_e};
            vout[i] = pot * k_e;
        }
    } else {
        const sulfur_vec3f *cpos = a->charge_positions;
        const float *q = a->charges;
        const sulfur_vec3f *opos = a->obs_positions;
        sulfur_vec3f *fout = a->field_out;
        float *vout = a->potential_out;
        const float ke = (float)a->k_e;
        const float eps2 = (float)(a->softening * a->softening);
        for (uint64_t i = start; i < end; ++i) {
            const float ox = opos[i].x;
            const float oy = opos[i].y;
            const float oz = opos[i].z;
            float ex = 0.0f;
            float ey = 0.0f;
            float ez = 0.0f;
            float pot = 0.0f;
            for (uint32_t j = 0U; j < a->charge_count; ++j) {
                const float dx = ox - cpos[j].x;
                const float dy = oy - cpos[j].y;
                const float dz = oz - cpos[j].z;
                const float dist_sq = dx * dx + dy * dy + dz * dz + eps2;
                const float inv_r = 1.0f / sqrtf(dist_sq);
                const float q_inv_r = q[j] * inv_r;
                const float q_inv_r3 = q_inv_r * inv_r * inv_r;
                ex += dx * q_inv_r3;
                ey += dy * q_inv_r3;
                ez += dz * q_inv_r3;
                pot += q_inv_r;
            }
            fout[i] = (sulfur_vec3f){ex * ke, ey * ke, ez * ke};
            vout[i] = pot * ke;
        }
    }
}

static void electrostatic_mt_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    electrostatic_native_range((const electrostatic_mt_args *)raw, start, end);
}

static sulfur_status electrostatic_run(sulfur_math_context *context, bool fp64,
                                       const void *charge_positions, const void *charges,
                                       uint32_t charge_count, const void *obs_positions,
                                       uint64_t obs_count, double k_e, double softening,
                                       void *field_out, void *potential_out)
{
    if (charge_positions == NULL || charges == NULL || obs_positions == NULL ||
        field_out == NULL || potential_out == NULL ||
        charge_count == 0U || obs_count == 0U ||
        !isfinite(k_e) || k_e < 0.0 || !isfinite(softening) || softening < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t vec3_sz = fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t elem_sz = fp64 ? sizeof(double) : sizeof(float);
    uint64_t charge_pos_bytes = 0U;
    uint64_t charge_q_bytes = 0U;
    uint64_t obs_bytes = 0U;
    uint64_t field_bytes = 0U;
    uint64_t pot_bytes = 0U;
    if (!sulfur_math_mul_u64(charge_count, vec3_sz, &charge_pos_bytes) ||
        !sulfur_math_mul_u64(charge_count, elem_sz, &charge_q_bytes) ||
        !sulfur_math_mul_u64(obs_count, vec3_sz, &obs_bytes) ||
        !sulfur_math_mul_u64(obs_count, vec3_sz, &field_bytes) ||
        !sulfur_math_mul_u64(obs_count, elem_sz, &pot_bytes) ||
        charge_pos_bytes > SIZE_MAX || charge_q_bytes > SIZE_MAX ||
        obs_bytes > SIZE_MAX || field_bytes > SIZE_MAX || pot_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (sulfur_math_ranges_overlap(field_out, field_bytes, potential_out, pot_bytes) ||
        sulfur_math_ranges_overlap(field_out, field_bytes, charge_positions, charge_pos_bytes) ||
        sulfur_math_ranges_overlap(field_out, field_bytes, charges, charge_q_bytes) ||
        sulfur_math_ranges_overlap(field_out, field_bytes, obs_positions, obs_bytes) ||
        sulfur_math_ranges_overlap(potential_out, pot_bytes, charge_positions, charge_pos_bytes) ||
        sulfur_math_ranges_overlap(potential_out, pot_bytes, charges, charge_q_bytes) ||
        sulfur_math_ranges_overlap(potential_out, pot_bytes, obs_positions, obs_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const double work_ops = (double)obs_count * (double)charge_count * 18.0;
    uint64_t transfer = obs_bytes;
    transfer = transfer <= UINT64_MAX - charge_pos_bytes ? transfer + charge_pos_bytes : UINT64_MAX;
    transfer = transfer <= UINT64_MAX - charge_q_bytes ? transfer + charge_q_bytes : UINT64_MAX;
    transfer = transfer <= UINT64_MAX - field_bytes ? transfer + field_bytes : UINT64_MAX;
    transfer = transfer <= UINT64_MAX - pot_bytes ? transfer + pot_bytes : UINT64_MAX;

    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_ELECTROSTATIC, 0U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        obs_count, charge_count);
    const bool allow_multi = obs_count > 1U;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable &&
                             charge_count <= UINT32_MAX / 3U;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        const sulfur_compute_binding_description descs[5] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_electrostatic_fp64_spirv :
                            (const void *)sulfur_math_electrostatic_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_electrostatic_fp64_spirv) :
                                 sizeof(sulfur_math_electrostatic_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 5U,
            .push_constant_size = fp64 ? (uint32_t)sizeof(electrostatic_push_f64) :
                                         (uint32_t)sizeof(electrostatic_push_f32),
            .local_size = {128U, 1U, 1U},
            .shared_memory_bytes = (uint32_t)(128U * 4U * elem_sz),
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_ELECTROSTATIC_F64 :
                                                 SULFUR_MATH_PROG_ELECTROSTATIC_F32;
        sulfur_status status = sulfur_math_get_program(context, id, &prog_desc, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[5] = {
                {.binding = 0U, .input = obs_positions, .bytes_per_element = vec3_sz},
                {.binding = 1U, .input = charge_positions, .shared_bytes = charge_pos_bytes},
                {.binding = 2U, .input = charges, .shared_bytes = charge_q_bytes},
                {.binding = 3U, .output = field_out, .bytes_per_element = vec3_sz},
                {.binding = 4U, .output = potential_out, .bytes_per_element = elem_sz},
            };
            electrostatic_state state = {
                .charge_count = charge_count,
                .fp64 = fp64,
                .k_e = k_e,
                .softening_sq = softening * softening,
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = obs_count,
                .bindings = bindings,
                .binding_count = 5U,
                .partition = electrostatic_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 48U) ^ (710ULL << 32U) ^ charge_count,
            };
            sulfur_math_begin_operation(context);
            status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_ELECTROSTATIC,
                                                   fp64, work_ops, transfer, &workload);
            sulfur_math_end_operation(context, operation_started);
            if (status == SULFUR_STATUS_SUCCESS) {
                snprintf(context->last_diagnostics.variant,
                         sizeof(context->last_diagnostics.variant), "tiled-electrostatic");
                snprintf(context->last_diagnostics.selection_reason,
                         sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                const double rec = context->last_diagnostics.upload_seconds +
                                   context->last_diagnostics.compute_host_seconds +
                                   context->last_diagnostics.readback_seconds;
                const bool cold = context->last_diagnostics.initialization_seconds > 0.0005 ||
                                  context->last_diagnostics.buffer_allocations > 0U ||
                                  context->last_diagnostics.participating_devices > 1U;
                sulfur_math_observe_strategy(
                    context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                return SULFUR_STATUS_SUCCESS;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-electrostatic-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    electrostatic_mt_args args = {
        .fp64 = fp64,
        .charge_positions = charge_positions,
        .charges = charges,
        .charge_count = charge_count,
        .obs_positions = obs_positions,
        .k_e = k_e,
        .softening = softening,
        .field_out = field_out,
        .potential_out = potential_out,
    };
    uint32_t workers_used = 0U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            workers_used = sulfur_scheduler_native_for(
                pool, obs_count, work_ops, electrostatic_mt_fn, &args);
        }
    }
    if (workers_used == 0U) {
        workers_used = 1U;
        electrostatic_native_range(&args, 0U, obs_count);
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_ELECTROSTATIC, fp64, work_ops,
                                 transfer, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-electrostatic"
                                                   : "native-single-electrostatic",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_electrostatic_field_f32(sulfur_math_context *context,
                                             const sulfur_vec3f *charge_positions,
                                             const float *charges,
                                             uint32_t charge_count,
                                             const sulfur_vec3f *obs_positions,
                                             uint64_t obs_count,
                                             float k_e,
                                             float softening,
                                             sulfur_vec3f *field_out,
                                             float *potential_out)
{
    return electrostatic_run(context, false, charge_positions, charges, charge_count,
                             obs_positions, obs_count, (double)k_e, (double)softening,
                             field_out, potential_out);
}

sulfur_status sulfur_electrostatic_field_f64(sulfur_math_context *context,
                                             const sulfur_vec3d *charge_positions,
                                             const double *charges,
                                             uint32_t charge_count,
                                             const sulfur_vec3d *obs_positions,
                                             uint64_t obs_count,
                                             double k_e,
                                             double softening,
                                             sulfur_vec3d *field_out,
                                             double *potential_out)
{
    return electrostatic_run(context, true, charge_positions, charges, charge_count,
                             obs_positions, obs_count, k_e, softening,
                             field_out, potential_out);
}
