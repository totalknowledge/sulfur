#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "src/math/geometry/distance_field_fp32.inc"
#include "src/math/geometry/distance_field_fp64.inc"

typedef struct sdf_gpu_prim_f32 {
    float p0x;
    float p0y;
    float p0z;
    float radius;
    float p1x;
    float p1y;
    float p1z;
    uint32_t type;
} sdf_gpu_prim_f32;

typedef struct sdf_gpu_prim_f64 {
    double p0x;
    double p0y;
    double p0z;
    double radius;
    double p1x;
    double p1y;
    double p1z;
    uint32_t type;
    uint32_t pad;
} sdf_gpu_prim_f64;

typedef struct sdf_push_f32 {
    float origin_x;
    float origin_y;
    float origin_z;
    float spacing_x;
    float spacing_y;
    float spacing_z;
    uint32_t nx;
    uint32_t ny;
    uint32_t nz_slice;
    uint32_t z_offset;
    uint32_t primitive_count;
    uint32_t pad;
} sdf_push_f32;

typedef struct sdf_push_f64 {
    double origin_x;
    double origin_y;
    double origin_z;
    double spacing_x;
    double spacing_y;
    double spacing_z;
    uint32_t nx;
    uint32_t ny;
    uint32_t nz_slice;
    uint32_t z_offset;
    uint32_t primitive_count;
    uint32_t pad;
} sdf_push_f64;

typedef struct sdf_partition_state {
    bool wide;
    double origin[3];
    double spacing[3];
    uint32_t nx;
    uint32_t ny;
    uint32_t primitive_count;
} sdf_partition_state;

_Static_assert(sizeof(sdf_gpu_prim_f32) == 32U, "FP32 SDF primitive layout mismatch");
_Static_assert(sizeof(sdf_gpu_prim_f64) == 64U, "FP64 SDF primitive layout mismatch");
_Static_assert(sizeof(sdf_push_f32) == 48U, "FP32 SDF push constant layout mismatch");
_Static_assert(sizeof(sdf_push_f64) == 72U, "FP64 SDF push constant layout mismatch");

static bool sdf_prim_valid_f32(const sulfur_sdf_primitivef *prim)
{
    if (!isfinite(prim->p0.x) || !isfinite(prim->p0.y) || !isfinite(prim->p0.z)) {
        return false;
    }
    if (prim->type == SULFUR_SDF_SPHERE) {
        return isfinite(prim->radius) && prim->radius >= 0.0f;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               prim->p1.x >= 0.0f && prim->p1.y >= 0.0f && prim->p1.z >= 0.0f;
    }
    if (prim->type == SULFUR_SDF_CAPSULE) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               isfinite(prim->radius) && prim->radius >= 0.0f;
    }
    return false;
}

static bool sdf_prim_valid_f64(const sulfur_sdf_primitived *prim)
{
    if (!isfinite(prim->p0.x) || !isfinite(prim->p0.y) || !isfinite(prim->p0.z)) {
        return false;
    }
    if (prim->type == SULFUR_SDF_SPHERE) {
        return isfinite(prim->radius) && prim->radius >= 0.0;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               prim->p1.x >= 0.0 && prim->p1.y >= 0.0 && prim->p1.z >= 0.0;
    }
    if (prim->type == SULFUR_SDF_CAPSULE) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               isfinite(prim->radius) && prim->radius >= 0.0;
    }
    return false;
}

static float sdf_eval_one_f32(sulfur_vec3f p, const sulfur_sdf_primitivef *prim)
{
    if (prim->type == SULFUR_SDF_SPHERE) {
        const float dx = p.x - prim->p0.x;
        const float dy = p.y - prim->p0.y;
        const float dz = p.z - prim->p0.z;
        return sqrtf(dx * dx + dy * dy + dz * dz) - prim->radius;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        const float qx = fabsf(p.x - prim->p0.x) - prim->p1.x;
        const float qy = fabsf(p.y - prim->p0.y) - prim->p1.y;
        const float qz = fabsf(p.z - prim->p0.z) - prim->p1.z;
        const float ox = qx > 0.0f ? qx : 0.0f;
        const float oy = qy > 0.0f ? qy : 0.0f;
        const float oz = qz > 0.0f ? qz : 0.0f;
        const float outside = sqrtf(ox * ox + oy * oy + oz * oz);
        const float mxy = qx > qy ? qx : qy;
        const float mxyz = mxy > qz ? mxy : qz;
        const float inside = mxyz < 0.0f ? mxyz : 0.0f;
        return outside + inside;
    }
    const float pax = p.x - prim->p0.x;
    const float pay = p.y - prim->p0.y;
    const float paz = p.z - prim->p0.z;
    const float bax = prim->p1.x - prim->p0.x;
    const float bay = prim->p1.y - prim->p0.y;
    const float baz = prim->p1.z - prim->p0.z;
    const float denom = bax * bax + bay * bay + baz * baz;
    float h = 0.0f;
    if (denom > 0.0f) {
        h = (pax * bax + pay * bay + paz * baz) / denom;
        if (h < 0.0f) {
            h = 0.0f;
        } else if (h > 1.0f) {
            h = 1.0f;
        }
    }
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    const float dz = paz - baz * h;
    return sqrtf(dx * dx + dy * dy + dz * dz) - prim->radius;
}

static double sdf_eval_one_f64(sulfur_vec3d p, const sulfur_sdf_primitived *prim)
{
    if (prim->type == SULFUR_SDF_SPHERE) {
        const double dx = p.x - prim->p0.x;
        const double dy = p.y - prim->p0.y;
        const double dz = p.z - prim->p0.z;
        return sqrt(dx * dx + dy * dy + dz * dz) - prim->radius;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        const double qx = fabs(p.x - prim->p0.x) - prim->p1.x;
        const double qy = fabs(p.y - prim->p0.y) - prim->p1.y;
        const double qz = fabs(p.z - prim->p0.z) - prim->p1.z;
        const double ox = qx > 0.0 ? qx : 0.0;
        const double oy = qy > 0.0 ? qy : 0.0;
        const double oz = qz > 0.0 ? qz : 0.0;
        const double outside = sqrt(ox * ox + oy * oy + oz * oz);
        const double mxy = qx > qy ? qx : qy;
        const double mxyz = mxy > qz ? mxy : qz;
        const double inside = mxyz < 0.0 ? mxyz : 0.0;
        return outside + inside;
    }
    const double pax = p.x - prim->p0.x;
    const double pay = p.y - prim->p0.y;
    const double paz = p.z - prim->p0.z;
    const double bax = prim->p1.x - prim->p0.x;
    const double bay = prim->p1.y - prim->p0.y;
    const double baz = prim->p1.z - prim->p0.z;
    const double denom = bax * bax + bay * bay + baz * baz;
    double h = 0.0;
    if (denom > 0.0) {
        h = (pax * bax + pay * bay + paz * baz) / denom;
        if (h < 0.0) {
            h = 0.0;
        } else if (h > 1.0) {
            h = 1.0;
        }
    }
    const double dx = pax - bax * h;
    const double dy = pay - bay * h;
    const double dz = paz - baz * h;
    return sqrt(dx * dx + dy * dy + dz * dz) - prim->radius;
}

float sulfur_sdf_eval_point_f32(sulfur_vec3f point,
                                const sulfur_sdf_primitivef *primitives,
                                uint32_t primitive_count)
{
    if (primitives == NULL || primitive_count == 0U ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
        return NAN;
    }
    for (uint32_t i = 0U; i < primitive_count; ++i) {
        if (!sdf_prim_valid_f32(&primitives[i])) {
            return NAN;
        }
    }
    float best = sdf_eval_one_f32(point, &primitives[0]);
    for (uint32_t i = 1U; i < primitive_count; ++i) {
        const float d = sdf_eval_one_f32(point, &primitives[i]);
        if (d < best) {
            best = d;
        }
    }
    return best;
}

double sulfur_sdf_eval_point_f64(sulfur_vec3d point,
                                 const sulfur_sdf_primitived *primitives,
                                 uint32_t primitive_count)
{
    if (primitives == NULL || primitive_count == 0U ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
        return NAN;
    }
    for (uint32_t i = 0U; i < primitive_count; ++i) {
        if (!sdf_prim_valid_f64(&primitives[i])) {
            return NAN;
        }
    }
    double best = sdf_eval_one_f64(point, &primitives[0]);
    for (uint32_t i = 1U; i < primitive_count; ++i) {
        const double d = sdf_eval_one_f64(point, &primitives[i]);
        if (d < best) {
            best = d;
        }
    }
    return best;
}

static sulfur_status sdf_partition(void *user, uint64_t first, uint32_t count,
                                   void *push, uint32_t size, uint32_t workgroups[3])
{
    if (user == NULL || push == NULL || first > UINT32_MAX || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sdf_partition_state *state = user;
    const uint64_t slice_voxels = (uint64_t)state->nx * (uint64_t)state->ny * (uint64_t)count;
    if (slice_voxels > UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (state->wide) {
        if (size != sizeof(sdf_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *(sdf_push_f64 *)push = (sdf_push_f64){
            .origin_x = state->origin[0],
            .origin_y = state->origin[1],
            .origin_z = state->origin[2],
            .spacing_x = state->spacing[0],
            .spacing_y = state->spacing[1],
            .spacing_z = state->spacing[2],
            .nx = state->nx,
            .ny = state->ny,
            .nz_slice = count,
            .z_offset = (uint32_t)first,
            .primitive_count = state->primitive_count,
            .pad = 0U,
        };
    } else {
        if (size != sizeof(sdf_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *(sdf_push_f32 *)push = (sdf_push_f32){
            .origin_x = (float)state->origin[0],
            .origin_y = (float)state->origin[1],
            .origin_z = (float)state->origin[2],
            .spacing_x = (float)state->spacing[0],
            .spacing_y = (float)state->spacing[1],
            .spacing_z = (float)state->spacing[2],
            .nx = state->nx,
            .ny = state->ny,
            .nz_slice = count,
            .z_offset = (uint32_t)first,
            .primitive_count = state->primitive_count,
            .pad = 0U,
        };
    }
    workgroups[0] = (state->nx - 1U) / 16U + 1U;
    workgroups[1] = (state->ny - 1U) / 16U + 1U;
    workgroups[2] = count;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct sdf_mt_args {
    bool wide;
    const void *primitives;
    uint32_t primitive_count;
    double origin[3];
    double spacing[3];
    uint32_t nx;
    uint32_t ny;
    void *out;
} sdf_mt_args;

static void sdf_native_rows(const sdf_mt_args *a, uint64_t row_start, uint64_t row_end)
{
    if (a->wide) {
        const sulfur_sdf_primitived *prims = a->primitives;
        double *dst = a->out;
        for (uint64_t r = row_start; r < row_end; ++r) {
            const uint32_t z = (uint32_t)(r / a->ny);
            const uint32_t y = (uint32_t)(r % a->ny);
            const double pz = a->origin[2] + (double)z * a->spacing[2];
            const double py = a->origin[1] + (double)y * a->spacing[1];
            const uint64_t row_base = r * a->nx;
            for (uint32_t x = 0U; x < a->nx; ++x) {
                const sulfur_vec3d p = {a->origin[0] + (double)x * a->spacing[0], py, pz};
                double best = sdf_eval_one_f64(p, &prims[0]);
                for (uint32_t k = 1U; k < a->primitive_count; ++k) {
                    const double d = sdf_eval_one_f64(p, &prims[k]);
                    if (d < best) {
                        best = d;
                    }
                }
                dst[row_base + x] = best;
            }
        }
    } else {
        const sulfur_sdf_primitivef *prims = a->primitives;
        float *dst = a->out;
        const float ox = (float)a->origin[0];
        const float oy = (float)a->origin[1];
        const float oz = (float)a->origin[2];
        const float sx = (float)a->spacing[0];
        const float sy = (float)a->spacing[1];
        const float sz = (float)a->spacing[2];
        for (uint64_t r = row_start; r < row_end; ++r) {
            const uint32_t z = (uint32_t)(r / a->ny);
            const uint32_t y = (uint32_t)(r % a->ny);
            const float pz = oz + (float)z * sz;
            const float py = oy + (float)y * sy;
            const uint64_t row_base = r * a->nx;
            for (uint32_t x = 0U; x < a->nx; ++x) {
                const sulfur_vec3f p = {ox + (float)x * sx, py, pz};
                float best = sdf_eval_one_f32(p, &prims[0]);
                for (uint32_t k = 1U; k < a->primitive_count; ++k) {
                    const float d = sdf_eval_one_f32(p, &prims[k]);
                    if (d < best) {
                        best = d;
                    }
                }
                dst[row_base + x] = best;
            }
        }
    }
}

static void sdf_mt_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    sdf_native_rows((const sdf_mt_args *)raw, start, end);
}

static sulfur_status sdf_grid_batch(sulfur_math_context *context, bool wide,
                                    const void *primitives, uint32_t primitive_count,
                                    const double origin[3], const double spacing[3],
                                    uint32_t nx, uint32_t ny, uint32_t nz, void *out)
{
    if (primitives == NULL || primitive_count == 0U || out == NULL ||
        nx == 0U || ny == 0U || nz == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t a = 0U; a < 3U; ++a) {
        if (!isfinite(origin[a]) || !isfinite(spacing[a]) || !(spacing[a] > 0.0)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (wide) {
        const sulfur_sdf_primitived *src = primitives;
        for (uint32_t i = 0U; i < primitive_count; ++i) {
            if (!sdf_prim_valid_f64(&src[i])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    } else {
        const sulfur_sdf_primitivef *src = primitives;
        for (uint32_t i = 0U; i < primitive_count; ++i) {
            if (!sdf_prim_valid_f32(&src[i])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }

    const uint64_t scalar_size = wide ? sizeof(double) : sizeof(float);
    const uint64_t prim_size = wide ? sizeof(sulfur_sdf_primitived)
                                    : sizeof(sulfur_sdf_primitivef);
    const uint64_t gpu_prim_size = wide ? sizeof(sdf_gpu_prim_f64)
                                        : sizeof(sdf_gpu_prim_f32);
    uint64_t slice_voxels = 0U;
    uint64_t total_voxels = 0U;
    uint64_t slice_bytes = 0U;
    uint64_t out_bytes = 0U;
    uint64_t prim_bytes = 0U;
    uint64_t gpu_prim_bytes = 0U;
    if (!sulfur_math_mul_u64(nx, ny, &slice_voxels) ||
        !sulfur_math_mul_u64(slice_voxels, nz, &total_voxels) ||
        !sulfur_math_mul_u64(slice_voxels, scalar_size, &slice_bytes) ||
        !sulfur_math_mul_u64(total_voxels, scalar_size, &out_bytes) ||
        !sulfur_math_mul_u64(primitive_count, prim_size, &prim_bytes) ||
        !sulfur_math_mul_u64(primitive_count, gpu_prim_size, &gpu_prim_bytes) ||
        out_bytes > SIZE_MAX || prim_bytes > SIZE_MAX || gpu_prim_bytes > SIZE_MAX ||
        sulfur_math_ranges_overlap(primitives, prim_bytes, out, out_bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    const double operation_started = sulfur_math_now();
    const double work_ops = (double)total_voxels * (double)primitive_count * 12.0;
    const uint64_t transfer = prim_bytes <= UINT64_MAX - out_bytes
        ? prim_bytes + out_bytes : UINT64_MAX;
    const uint32_t wg_x = (nx - 1U) / 16U + 1U;
    const uint32_t wg_y = (ny - 1U) / 16U + 1U;
    const uint64_t total_rows = (uint64_t)ny * (uint64_t)nz;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_DISTANCE_FIELD, 0U, wide ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        total_voxels, primitive_count);
    const bool allow_multi = total_rows > 1U;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable &&
                             wg_x <= 65535U && wg_y <= 65535U;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        void *packed = malloc((size_t)gpu_prim_bytes);
        if (packed == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (wide) {
            const sulfur_sdf_primitived *src = primitives;
            sdf_gpu_prim_f64 *dst = packed;
            for (uint32_t i = 0U; i < primitive_count; ++i) {
                dst[i] = (sdf_gpu_prim_f64){
                    .p0x = src[i].p0.x, .p0y = src[i].p0.y, .p0z = src[i].p0.z,
                    .radius = src[i].radius,
                    .p1x = src[i].p1.x, .p1y = src[i].p1.y, .p1z = src[i].p1.z,
                    .type = src[i].type,
                    .pad = 0U,
                };
            }
        } else {
            const sulfur_sdf_primitivef *src = primitives;
            sdf_gpu_prim_f32 *dst = packed;
            for (uint32_t i = 0U; i < primitive_count; ++i) {
                dst[i] = (sdf_gpu_prim_f32){
                    .p0x = src[i].p0.x, .p0y = src[i].p0.y, .p0z = src[i].p0.z,
                    .radius = src[i].radius,
                    .p1x = src[i].p1.x, .p1y = src[i].p1.y, .p1z = src[i].p1.z,
                    .type = src[i].type,
                };
            }
        }
        const sulfur_compute_binding_desc descriptions[2] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc program_desc = {
            .spirv = wide ? (const void *)sulfur_math_distance_field_fp64_spirv
                          : (const void *)sulfur_math_distance_field_fp32_spirv,
            .spirv_size = wide ? sizeof(sulfur_math_distance_field_fp64_spirv)
                               : sizeof(sulfur_math_distance_field_fp32_spirv),
            .entry_point = "main",
            .bindings = descriptions,
            .binding_count = 2U,
            .push_constant_size = wide ? sizeof(sdf_push_f64) : sizeof(sdf_push_f32),
            .local_size = {16U, 16U, 1U},
            .shared_memory_bytes = (uint32_t)(64U * gpu_prim_size),
            .required_features = {.float_64 = wide},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = wide ? SULFUR_MATH_PROG_SDF_F64
                                               : SULFUR_MATH_PROG_SDF_F32;
        sulfur_status status = sulfur_math_get_program(context, id, &program_desc, &program);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[2] = {
                {.binding = 0U, .input = packed, .shared_bytes = gpu_prim_bytes},
                {.binding = 1U, .output = out, .bytes_per_element = slice_bytes},
            };
            sdf_partition_state state = {
                .wide = wide,
                .origin = {origin[0], origin[1], origin[2]},
                .spacing = {spacing[0], spacing[1], spacing[2]},
                .nx = nx,
                .ny = ny,
                .primitive_count = primitive_count,
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = nz,
                .bindings = bindings,
                .binding_count = 2U,
                .partition = sdf_partition,
                .user = &state,
                .profile_key = ((uint64_t)wide << 48U) ^ ((uint64_t)primitive_count << 24U) ^
                               ((uint64_t)nx << 12U) ^ (uint64_t)ny ^ 0x53444633ULL,
            };
            sulfur_math_begin_operation(context);
            status = sulfur_math_execute_scheduled(context, SULFUR_MATH_CLASS_DISTANCE_FIELD,
                                                   wide, work_ops, transfer, &workload);
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_math_end_operation(context, operation_started);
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
            }
        }
        free(packed);
        if (status == SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (status != SULFUR_STATUS_UNSUPPORTED) {
            return status;
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-sdf-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    sdf_mt_args args = {
        .wide = wide,
        .primitives = primitives,
        .primitive_count = primitive_count,
        .origin = {origin[0], origin[1], origin[2]},
        .spacing = {spacing[0], spacing[1], spacing[2]},
        .nx = nx,
        .ny = ny,
        .out = out,
    };
    uint32_t workers_used = 0U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            workers_used = sulfur_scheduler_native_for(
                pool, total_rows, work_ops, sdf_mt_fn, &args);
        }
    }
    if (workers_used == 0U) {
        workers_used = 1U;
        sdf_native_rows(&args, 0U, total_rows);
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_DISTANCE_FIELD, wide, work_ops,
                                 transfer, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-sdf"
                                                   : "native-single-sdf",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sdf_grid_f32(sulfur_math_context *context,
                                  const sulfur_sdf_primitivef *primitives,
                                  uint32_t primitive_count,
                                  sulfur_vec3f origin, sulfur_vec3f spacing,
                                  uint32_t nx, uint32_t ny, uint32_t nz,
                                  float *out)
{
    const double o[3] = {origin.x, origin.y, origin.z};
    const double s[3] = {spacing.x, spacing.y, spacing.z};
    return sdf_grid_batch(context, false, primitives, primitive_count, o, s, nx, ny, nz, out);
}

sulfur_status sulfur_sdf_grid_f64(sulfur_math_context *context,
                                  const sulfur_sdf_primitived *primitives,
                                  uint32_t primitive_count,
                                  sulfur_vec3d origin, sulfur_vec3d spacing,
                                  uint32_t nx, uint32_t ny, uint32_t nz,
                                  double *out)
{
    const double o[3] = {origin.x, origin.y, origin.z};
    const double s[3] = {spacing.x, spacing.y, spacing.z};
    return sdf_grid_batch(context, true, primitives, primitive_count, o, s, nx, ny, nz, out);
}
