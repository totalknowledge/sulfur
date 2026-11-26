#include "math/math_internal.h"

#include <limits.h>
#include <math.h>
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

static sulfur_status nbody_run(sulfur_math_context *context, bool fp64, uint64_t count,
                               void *positions, void *velocities, const void *masses,
                               double g, double softening, double dt, uint32_t steps)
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
    const double work_ops = (double)count * (double)count * 20.0;
    const uint64_t xfer = buf_bytes * 4U;

    if (count <= UINT32_MAX &&
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_NBODY, fp64, work_ops, xfer)) {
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
            void *pos_a = malloc((size_t)buf_bytes);
            void *vel_a = malloc((size_t)buf_bytes);
            void *pos_b = malloc((size_t)buf_bytes);
            void *vel_b = malloc((size_t)buf_bytes);
            if (pos_a == NULL || vel_a == NULL || pos_b == NULL || vel_b == NULL) {
                free(pos_a);
                free(vel_a);
                free(pos_b);
                free(vel_b);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (fp64) {
                const sulfur_vec3d *p = positions;
                const sulfur_vec3d *v = velocities;
                const double *m = masses;
                double *pa = pos_a;
                double *va = vel_a;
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
                float *pa = pos_a;
                float *va = vel_a;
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
            nbody_state state = {
                .total = (uint32_t)count,
                .fp64 = fp64,
                .g = g,
                .softening_sq = softening * softening,
                .dt = dt,
            };
            sulfur_status sched = SULFUR_STATUS_SUCCESS;
            void *cur_p = pos_a;
            void *cur_v = vel_a;
            void *nxt_p = pos_b;
            void *nxt_v = vel_b;
            sulfur_math_begin_operation(context);
            for (uint32_t s = 0U; s < steps; ++s) {
                const sulfur_scheduler_binding bindings[4] = {
                    {.binding = 0U, .input = cur_p, .shared_bytes = buf_bytes},
                    {.binding = 1U, .input = cur_v, .bytes_per_element = vec4_bytes},
                    {.binding = 2U, .output = nxt_p, .bytes_per_element = vec4_bytes},
                    {.binding = 3U, .output = nxt_v, .bytes_per_element = vec4_bytes},
                };
                const sulfur_scheduler_workload workload = {
                    .program = program,
                    .element_count = count,
                    .bindings = bindings,
                    .binding_count = 4U,
                    .partition = nbody_partition,
                    .user = &state,
                    .profile_key = ((uint64_t)fp64 << 48U) ^ (700ULL << 32U) ^ count,
                };
                sched = sulfur_math_execute_scheduled(
                    context, SULFUR_MATH_CLASS_NBODY, fp64, work_ops, xfer, &workload);
                if (sched != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                void *tp = cur_p;
                cur_p = nxt_p;
                nxt_p = tp;
                void *tv = cur_v;
                cur_v = nxt_v;
                nxt_v = tv;
            }
            if (sched == SULFUR_STATUS_SUCCESS) {
                if (fp64) {
                    sulfur_vec3d *p = positions;
                    sulfur_vec3d *v = velocities;
                    const double *pa = cur_p;
                    const double *va = cur_v;
                    for (uint64_t i = 0U; i < count; ++i) {
                        p[i] = (sulfur_vec3d){pa[i * 4U + 0U], pa[i * 4U + 1U], pa[i * 4U + 2U]};
                        v[i] = (sulfur_vec3d){va[i * 4U + 0U], va[i * 4U + 1U], va[i * 4U + 2U]};
                    }
                } else {
                    sulfur_vec3f *p = positions;
                    sulfur_vec3f *v = velocities;
                    const float *pa = cur_p;
                    const float *va = cur_v;
                    for (uint64_t i = 0U; i < count; ++i) {
                        p[i] = (sulfur_vec3f){pa[i * 4U + 0U], pa[i * 4U + 1U], pa[i * 4U + 2U]};
                        v[i] = (sulfur_vec3f){va[i * 4U + 0U], va[i * 4U + 1U], va[i * 4U + 2U]};
                    }
                }
                free(pos_a);
                free(vel_a);
                free(pos_b);
                free(vel_b);
                sulfur_math_end_operation(context, operation_started);
                return SULFUR_STATUS_SUCCESS;
            }
            sulfur_math_end_operation(context, operation_started);
            free(pos_a);
            free(vel_a);
            free(pos_b);
            free(vel_b);
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }

    const double started = sulfur_math_now();
    if (fp64) {
        sulfur_vec3d *p = positions;
        sulfur_vec3d *v = velocities;
        const double *m = masses;
        sulfur_vec3d *next_p = malloc((size_t)(count * sizeof(*next_p)));
        if (next_p == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const double eps2 = softening * softening;
        for (uint32_t s = 0U; s < steps; ++s) {
            for (uint64_t i = 0U; i < count; ++i) {
                double ax = 0.0;
                double ay = 0.0;
                double az = 0.0;
                const double px = p[i].x;
                const double py = p[i].y;
                const double pz = p[i].z;
                for (uint64_t j = 0U; j < count; ++j) {
                    const double dx = p[j].x - px;
                    const double dy = p[j].y - py;
                    const double dz = p[j].z - pz;
                    const double dist2 = dx * dx + dy * dy + dz * dz + eps2;
                    const double inv = 1.0 / sqrt(dist2);
                    const double inv3 = inv * inv * inv * m[j];
                    ax += dx * inv3;
                    ay += dy * inv3;
                    az += dz * inv3;
                }
                v[i].x += ax * g * dt;
                v[i].y += ay * g * dt;
                v[i].z += az * g * dt;
                next_p[i].x = px + v[i].x * dt;
                next_p[i].y = py + v[i].y * dt;
                next_p[i].z = pz + v[i].z * dt;
            }
            memcpy(p, next_p, (size_t)(count * sizeof(*next_p)));
        }
        free(next_p);
    } else {
        sulfur_vec3f *p = positions;
        sulfur_vec3f *v = velocities;
        const float *m = masses;
        sulfur_vec3f *next_p = malloc((size_t)(count * sizeof(*next_p)));
        if (next_p == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const float gf = (float)g;
        const float dtf = (float)dt;
        const float eps2 = (float)(softening * softening);
        for (uint32_t s = 0U; s < steps; ++s) {
            for (uint64_t i = 0U; i < count; ++i) {
                float ax = 0.0f;
                float ay = 0.0f;
                float az = 0.0f;
                const float px = p[i].x;
                const float py = p[i].y;
                const float pz = p[i].z;
                for (uint64_t j = 0U; j < count; ++j) {
                    const float dx = p[j].x - px;
                    const float dy = p[j].y - py;
                    const float dz = p[j].z - pz;
                    const float dist2 = dx * dx + dy * dy + dz * dz + eps2;
                    const float inv = 1.0f / sqrtf(dist2);
                    const float inv3 = inv * inv * inv * m[j];
                    ax += dx * inv3;
                    ay += dy * inv3;
                    az += dz * inv3;
                }
                v[i].x += ax * gf * dtf;
                v[i].y += ay * gf * dtf;
                v[i].z += az * gf * dtf;
                next_p[i].x = px + v[i].x * dtf;
                next_p[i].y = py + v[i].y * dtf;
                next_p[i].z = pz + v[i].z * dtf;
            }
            memcpy(p, next_p, (size_t)(count * sizeof(*next_p)));
        }
        free(next_p);
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_NBODY, fp64,
                              work_ops * (double)steps, xfer * steps,
                              sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nbody_step_f32(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3f *positions, sulfur_vec3f *velocities,
                                    const float *masses, float g, float softening,
                                    float dt, uint32_t steps)
{
    return nbody_run(context, false, count, positions, velocities, masses,
                     (double)g, (double)softening, (double)dt, steps);
}

sulfur_status sulfur_nbody_step_f64(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3d *positions, sulfur_vec3d *velocities,
                                    const double *masses, double g, double softening,
                                    double dt, uint32_t steps)
{
    return nbody_run(context, true, count, positions, velocities, masses, g, softening, dt, steps);
}
