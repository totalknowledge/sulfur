#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/intersection/distance_field_fp32.inc"
#include "benchmarks/intersection/distance_field_fp64.inc"

typedef struct bench_sdf_prim_f32 {
    float p0x;
    float p0y;
    float p0z;
    float radius;
    float p1x;
    float p1y;
    float p1z;
    uint32_t type;
} bench_sdf_prim_f32;

typedef struct bench_sdf_prim_f64 {
    double p0x;
    double p0y;
    double p0z;
    double radius;
    double p1x;
    double p1y;
    double p1z;
    uint32_t type;
    uint32_t pad;
} bench_sdf_prim_f64;

typedef struct bench_sdf_push_f32 {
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
} bench_sdf_push_f32;

typedef struct bench_sdf_push_f64 {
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
} bench_sdf_push_f64;

typedef struct sdf_bench {
    bench_config cfg;
    uint32_t nx;
    uint32_t ny;
    uint32_t nz;
    uint32_t primitive_count;
    bool wide;
    double origin[3];
    double spacing[3];
    void *primitives;
    void *gpu_primitives;
    uint64_t prim_bytes;
    uint64_t gpu_prim_bytes;
    uint64_t voxel_count;
    uint64_t out_bytes;
} sdf_bench;

typedef struct sdf_backend {
    const sdf_bench *bench;
    void *grid;
    bench_thread_pool *pool;
    raw_vk_context *raw;
    raw_vk_buffer *raw_prims;
    raw_vk_buffer *raw_grid;
    raw_vk_pipeline *raw_pipeline;
    sulfur_bench_compute *compute;
    sulfur_buffer *compute_prims;
    sulfur_buffer *compute_grid;
    sulfur_bench_pipeline compute_pipeline;
    sulfur_math_context *math;
} sdf_backend;

static void sdf_native_z_slices(void *argument, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    sdf_backend *backend = argument;
    const sdf_bench *bench = backend->bench;
    if (bench->wide) {
        const sulfur_sdf_primitived *prims = bench->primitives;
        double *out = backend->grid;
        for (uint64_t z = first; z < end; ++z) {
            const double pz = bench->origin[2] + (double)z * bench->spacing[2];
            for (uint32_t y = 0U; y < bench->ny; ++y) {
                const double py = bench->origin[1] + (double)y * bench->spacing[1];
                const uint64_t row_base = (z * bench->ny + y) * bench->nx;
                for (uint32_t x = 0U; x < bench->nx; ++x) {
                    const sulfur_vec3d p = {
                        bench->origin[0] + (double)x * bench->spacing[0],
                        py,
                        pz,
                    };
                    out[row_base + x] = sulfur_sdf_eval_point_f64(p, prims,
                                                                  bench->primitive_count);
                }
            }
        }
    } else {
        const sulfur_sdf_primitivef *prims = bench->primitives;
        float *out = backend->grid;
        const float ox = (float)bench->origin[0];
        const float oy = (float)bench->origin[1];
        const float oz = (float)bench->origin[2];
        const float sx = (float)bench->spacing[0];
        const float sy = (float)bench->spacing[1];
        const float sz = (float)bench->spacing[2];
        for (uint64_t z = first; z < end; ++z) {
            const float pz = oz + (float)z * sz;
            for (uint32_t y = 0U; y < bench->ny; ++y) {
                const float py = oy + (float)y * sy;
                const uint64_t row_base = (z * bench->ny + y) * bench->nx;
                for (uint32_t x = 0U; x < bench->nx; ++x) {
                    const sulfur_vec3f p = {ox + (float)x * sx, py, pz};
                    out[row_base + x] = sulfur_sdf_eval_point_f32(p, prims,
                                                                  bench->primitive_count);
                }
            }
        }
    }
}

static bool sdf_prepare(const bench_config *cfg, void **raw, bench_workload_info *info,
                        char *error, size_t error_size)
{
    static const uint32_t dims[4] = {32U, 128U, 256U, 512U};
    const uint32_t dim = cfg->sdf_dim != 0U ? cfg->sdf_dim : dims[cfg->size];
    const uint32_t prim_count = cfg->sdf_primitives != 0U ? cfg->sdf_primitives : 64U;
    const bool wide = cfg->precision == BENCH_PREC_FP64;
    const uint64_t scalar_size = wide ? sizeof(double) : sizeof(float);
    const uint64_t prim_size = wide ? sizeof(sulfur_sdf_primitived)
                                    : sizeof(sulfur_sdf_primitivef);
    const uint64_t gpu_prim_size = wide ? sizeof(bench_sdf_prim_f64)
                                        : sizeof(bench_sdf_prim_f32);
    uint64_t slice_voxels = 0U;
    uint64_t voxel_count = 0U;
    uint64_t out_bytes = 0U;
    uint64_t prim_bytes = 0U;
    uint64_t gpu_prim_bytes = 0U;
    if (dim == 0U || prim_count == 0U ||
        !bench_mul_u64(dim, dim, &slice_voxels) ||
        !bench_mul_u64(slice_voxels, dim, &voxel_count) ||
        !bench_mul_u64(voxel_count, scalar_size, &out_bytes) ||
        !bench_mul_u64(prim_count, prim_size, &prim_bytes) ||
        !bench_mul_u64(prim_count, gpu_prim_size, &gpu_prim_bytes) ||
        out_bytes > SIZE_MAX || prim_bytes > SIZE_MAX || gpu_prim_bytes > SIZE_MAX) {
        snprintf(error, error_size, "distance-field size invalid or overflow");
        return false;
    }

    sdf_bench *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        return false;
    }
    const double step = 20.0 / (double)dim;
    *bench = (sdf_bench){
        .cfg = *cfg,
        .nx = dim,
        .ny = dim,
        .nz = dim,
        .primitive_count = prim_count,
        .wide = wide,
        .origin = {-10.0, -10.0, -10.0},
        .spacing = {step, step, step},
        .prim_bytes = prim_bytes,
        .gpu_prim_bytes = gpu_prim_bytes,
        .voxel_count = voxel_count,
        .out_bytes = out_bytes,
    };
    bench->primitives = malloc((size_t)prim_bytes);
    bench->gpu_primitives = malloc((size_t)gpu_prim_bytes);
    if (bench->primitives == NULL || bench->gpu_primitives == NULL) {
        free(bench->primitives);
        free(bench->gpu_primitives);
        free(bench);
        snprintf(error, error_size, "distance-field host allocation failed");
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x5344464649454C44ULL;
    for (uint32_t i = 0U; i < prim_count; ++i) {
        const uint32_t type = i % 3U;
        const double x0 = (bench_rand_unit(&rng) * 2.0 - 1.0) * 6.5;
        const double y0 = (bench_rand_unit(&rng) * 2.0 - 1.0) * 6.5;
        const double z0 = (bench_rand_unit(&rng) * 2.0 - 1.0) * 6.5;
        double r = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        double z1 = 0.0;
        if (type == SULFUR_SDF_SPHERE) {
            r = 1.0 + bench_rand_unit(&rng) * 2.0;
        } else if (type == SULFUR_SDF_BOX) {
            x1 = 0.8 + bench_rand_unit(&rng) * 1.8;
            y1 = 0.8 + bench_rand_unit(&rng) * 1.8;
            z1 = 0.8 + bench_rand_unit(&rng) * 1.8;
        } else {
            r = 0.5 + bench_rand_unit(&rng) * 1.2;
            x1 = x0 + (bench_rand_unit(&rng) * 2.0 - 1.0) * 3.0;
            y1 = y0 + (bench_rand_unit(&rng) * 2.0 - 1.0) * 3.0;
            z1 = z0 + (bench_rand_unit(&rng) * 2.0 - 1.0) * 3.0;
        }
        if (wide) {
            ((sulfur_sdf_primitived *)bench->primitives)[i] = (sulfur_sdf_primitived){
                .type = type,
                .radius = r,
                .p0 = {x0, y0, z0},
                .p1 = {x1, y1, z1},
            };
            ((bench_sdf_prim_f64 *)bench->gpu_primitives)[i] = (bench_sdf_prim_f64){
                .p0x = x0, .p0y = y0, .p0z = z0, .radius = r,
                .p1x = x1, .p1y = y1, .p1z = z1, .type = type, .pad = 0U,
            };
        } else {
            const float fx0 = (float)x0;
            const float fy0 = (float)y0;
            const float fz0 = (float)z0;
            const float fr = (float)r;
            const float fx1 = (float)x1;
            const float fy1 = (float)y1;
            const float fz1 = (float)z1;
            ((sulfur_sdf_primitivef *)bench->primitives)[i] = (sulfur_sdf_primitivef){
                .type = type,
                .radius = fr,
                .p0 = {fx0, fy0, fz0},
                .p1 = {fx1, fy1, fz1},
            };
            ((bench_sdf_prim_f32 *)bench->gpu_primitives)[i] = (bench_sdf_prim_f32){
                .p0x = fx0, .p0y = fy0, .p0z = fz0, .radius = fr,
                .p1x = fx1, .p1y = fy1, .p1z = fz1, .type = type,
            };
        }
    }

    snprintf(info->description, sizeof(info->description), "%ux%ux%u grid x %u primitives",
             dim, dim, dim, prim_count);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", wide ? "FP64" : "FP32");
    info->primary_work = (double)voxel_count * (double)prim_count / 1.0e9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GEval/s");
    info->secondary_work = (double)voxel_count / 1.0e6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MVoxel/s");
    info->input_host_bytes = prim_bytes;
    info->output_host_bytes = out_bytes;
    *raw = bench;
    return true;
}

static void sdf_cleanup_backend(void *raw, bench_backend_id kind, void *pointer)
{
    (void)raw;
    (void)kind;
    sdf_backend *backend = pointer;
    if (backend == NULL) {
        return;
    }
    if (backend->raw != NULL) {
        raw_vk_pipeline_destroy(backend->raw, backend->raw_pipeline);
        raw_vk_buffer_destroy(backend->raw, backend->raw_prims);
        raw_vk_buffer_destroy(backend->raw, backend->raw_grid);
        raw_vk_destroy(backend->raw);
    }
    if (backend->compute != NULL) {
        sulfur_bench_pipeline_destroy(&backend->compute_pipeline);
        sulfur_buffer_destroy(backend->compute_prims);
        sulfur_buffer_destroy(backend->compute_grid);
        sulfur_bench_compute_destroy(backend->compute);
    }
    bench_pool_destroy(backend->pool);
    sulfur_math_context_destroy(backend->math);
    free(backend->grid);
    free(backend);
}

static bool sdf_init_backend(void *raw, bench_backend_id kind, void **pointer,
                             bench_init_info *init, char *reason, size_t reason_size)
{
    const sdf_bench *bench = raw;
    sdf_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) {
        return false;
    }
    backend->bench = bench;
    backend->grid = malloc((size_t)bench->out_bytes);
    if (backend->grid == NULL) {
        sdf_cleanup_backend(raw, kind, backend);
        snprintf(reason, reason_size, "output grid allocation failed");
        return false;
    }
    init->host_bytes = bench->out_bytes;

    if (kind == BENCH_BACKEND_NATIVE_MULTI) {
        backend->pool = bench_pool_create(bench->cfg.threads);
        if (backend->pool == NULL) {
            sdf_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "thread pool failed");
            return false;
        }
    } else if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (bench->voxel_count > UINT32_MAX) {
            sdf_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "voxel count exceeds shader 32-bit index limit");
            return false;
        }
        const uint32_t wg_x = (bench->nx - 1U) / 16U + 1U;
        const uint32_t wg_y = (bench->ny - 1U) / 16U + 1U;
        const uint32_t wg_z = bench->nz;
        const uint32_t push_size = bench->wide ? sizeof(bench_sdf_push_f64)
                                               : sizeof(bench_sdf_push_f32);
        const void *spirv = bench->wide ? (const void *)bench_distance_field_fp64_spirv
                                        : (const void *)bench_distance_field_fp32_spirv;
        const size_t spirv_size = bench->wide ? sizeof(bench_distance_field_fp64_spirv)
                                              : sizeof(bench_distance_field_fp32_spirv);
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info dinfo;
            if (!raw_vk_create(bench->cfg.gpu_index, bench->wide, &backend->raw,
                               &dinfo, reason, reason_size)) {
                sdf_cleanup_backend(raw, kind, backend);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.*s",
                     (int)(sizeof(init->device_label) - 1U), dinfo.name);
            if (wg_x > dinfo.max_workgroups[0] || wg_y > dinfo.max_workgroups[1] ||
                wg_z > dinfo.max_workgroups[2] ||
                bench->gpu_prim_bytes > dinfo.max_storage_range ||
                bench->out_bytes > dinfo.max_storage_range ||
                !raw_vk_buffer_create(backend->raw, bench->gpu_prim_bytes, true,
                                      &backend->raw_prims) ||
                !raw_vk_buffer_create(backend->raw, bench->out_bytes, true,
                                      &backend->raw_grid) ||
                !raw_vk_pipeline_create(backend->raw, spirv, spirv_size, 2U,
                                        push_size, &backend->raw_pipeline)) {
                sdf_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "raw Vulkan setup or buffer range unsupported");
                return false;
            }
        } else {
            sulfur_device_information dinfo;
            if (!sulfur_bench_compute_create(bench->cfg.gpu_index, bench->wide,
                                             &backend->compute, &dinfo, reason, reason_size)) {
                sdf_cleanup_backend(raw, kind, backend);
                return false;
            }
            snprintf(init->device_label, sizeof(init->device_label), "%.*s",
                     (int)(sizeof(init->device_label) - 1U), dinfo.name);
            const sulfur_compute_binding_description bindings[2] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
            };
            const uint32_t local[3] = {16U, 16U, 1U};
            const uint32_t shared_bytes = bench->wide ? (64U * sizeof(bench_sdf_prim_f64))
                                                      : (64U * sizeof(bench_sdf_prim_f32));
            if (wg_x > dinfo.limits.max_workgroup_count[0] ||
                wg_y > dinfo.limits.max_workgroup_count[1] ||
                wg_z > dinfo.limits.max_workgroup_count[2] ||
                bench->gpu_prim_bytes > dinfo.limits.max_storage_buffer_range ||
                bench->out_bytes > dinfo.limits.max_storage_buffer_range ||
                !sulfur_bench_buffer_create(backend->compute, bench->gpu_prim_bytes,
                                            &backend->compute_prims) ||
                !sulfur_bench_buffer_create(backend->compute, bench->out_bytes,
                                            &backend->compute_grid) ||
                !sulfur_bench_pipeline_create(backend->compute, spirv, spirv_size,
                                              bindings, 2U, push_size, local, shared_bytes,
                                              bench->wide, &backend->compute_pipeline)) {
                sdf_cleanup_backend(raw, kind, backend);
                snprintf(reason, reason_size, "Sulfur Compute setup or buffer range unsupported");
                return false;
            }
        }
        init->device_bytes = bench->gpu_prim_bytes + bench->out_bytes;
    } else if (kind == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&backend->math) != SULFUR_STATUS_SUCCESS) {
            sdf_cleanup_backend(raw, kind, backend);
            snprintf(reason, reason_size, "Math context creation failed");
            return false;
        }
    }
    *pointer = backend;
    return true;
}

static bool sdf_run_once(void *raw, bench_backend_id kind, void *pointer,
                         bench_run_timing *timing, char *error, size_t error_size)
{
    const sdf_bench *bench = raw;
    sdf_backend *backend = pointer;
    const double started = bench_now_seconds();

    if (kind == BENCH_BACKEND_NATIVE_SINGLE || kind == BENCH_BACKEND_NATIVE_MULTI) {
        if (kind == BENCH_BACKEND_NATIVE_MULTI) {
            bench_pool_parallel_for(backend->pool, bench->nz, sdf_native_z_slices, backend);
        } else {
            sdf_native_z_slices(backend, 0U, bench->nz, 0U);
        }
        timing->total_s = bench_now_seconds() - started;
        timing->compute_host_s = timing->total_s;
        return true;
    }

    if (kind == BENCH_BACKEND_RAW_VULKAN || kind == BENCH_BACKEND_SULFUR_COMPUTE) {
        const uint32_t wg_x = (bench->nx - 1U) / 16U + 1U;
        const uint32_t wg_y = (bench->ny - 1U) / 16U + 1U;
        const uint32_t wg_z = bench->nz;
        const bench_sdf_push_f32 push_f32 = {
            .origin_x = (float)bench->origin[0],
            .origin_y = (float)bench->origin[1],
            .origin_z = (float)bench->origin[2],
            .spacing_x = (float)bench->spacing[0],
            .spacing_y = (float)bench->spacing[1],
            .spacing_z = (float)bench->spacing[2],
            .nx = bench->nx,
            .ny = bench->ny,
            .nz_slice = bench->nz,
            .z_offset = 0U,
            .primitive_count = bench->primitive_count,
            .pad = 0U,
        };
        const bench_sdf_push_f64 push_f64 = {
            .origin_x = bench->origin[0],
            .origin_y = bench->origin[1],
            .origin_z = bench->origin[2],
            .spacing_x = bench->spacing[0],
            .spacing_y = bench->spacing[1],
            .spacing_z = bench->spacing[2],
            .nx = bench->nx,
            .ny = bench->ny,
            .nz_slice = bench->nz,
            .z_offset = 0U,
            .primitive_count = bench->primitive_count,
            .pad = 0U,
        };
        const void *push = bench->wide ? (const void *)&push_f64 : (const void *)&push_f32;
        const uint32_t push_size = bench->wide ? sizeof(push_f64) : sizeof(push_f32);
        bool ok = false;
        if (kind == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_buffer *bufs[2] = {backend->raw_prims, backend->raw_grid};
            const raw_vk_dispatch_step step = {
                backend->raw_pipeline, bufs, 2U, push, push_size, {wg_x, wg_y, wg_z},
            };
            ok = raw_vk_upload(backend->raw, backend->raw_prims, bench->gpu_primitives,
                               bench->gpu_prim_bytes, &timing->upload_s) &&
                 raw_vk_execute_steps(backend->raw, &step, 1U,
                                      &timing->compute_host_s, &timing->compute_device_s) &&
                 raw_vk_readback(backend->raw, backend->raw_grid, backend->grid,
                                 bench->out_bytes, &timing->readback_s);
            timing->has_device_time = raw_vk_info(backend->raw)->supports_timestamps;
        } else {
            sulfur_buffer *bufs[2] = {backend->compute_prims, backend->compute_grid};
            const uint64_t sizes[2] = {bench->gpu_prim_bytes, bench->out_bytes};
            const sulfur_bench_step step = {
                &backend->compute_pipeline, bufs, sizes, 2U, push, push_size, {wg_x, wg_y, wg_z},
            };
            ok = sulfur_bench_upload(backend->compute, backend->compute_prims,
                                     bench->gpu_primitives, bench->gpu_prim_bytes,
                                     &timing->upload_s) &&
                 sulfur_bench_execute_steps(&step, 1U, &timing->compute_host_s,
                                            &timing->compute_device_s,
                                            &timing->has_device_time) &&
                 sulfur_bench_readback(backend->compute, backend->compute_grid,
                                       backend->grid, bench->out_bytes, &timing->readback_s);
        }
        if (!ok) {
            snprintf(error, error_size, "distance-field GPU execution failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - started;
        return true;
    }

    sulfur_status status;
    if (bench->wide) {
        const sulfur_vec3d origin = {bench->origin[0], bench->origin[1], bench->origin[2]};
        const sulfur_vec3d spacing = {bench->spacing[0], bench->spacing[1], bench->spacing[2]};
        status = sulfur_sdf_grid_f64(backend->math, bench->primitives, bench->primitive_count,
                                     origin, spacing, bench->nx, bench->ny, bench->nz,
                                     backend->grid);
    } else {
        const sulfur_vec3f origin = {
            (float)bench->origin[0], (float)bench->origin[1], (float)bench->origin[2],
        };
        const sulfur_vec3f spacing = {
            (float)bench->spacing[0], (float)bench->spacing[1], (float)bench->spacing[2],
        };
        status = sulfur_sdf_grid_f32(backend->math, bench->primitives, bench->primitive_count,
                                     origin, spacing, bench->nx, bench->ny, bench->nz,
                                     backend->grid);
    }
    timing->total_s = bench_now_seconds() - started;
    timing->compute_host_s = timing->total_s;
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "Sulfur SDF grid: %s", sulfur_status_string(status));
        return false;
    }
    bench_apply_sulfur_diag(backend->math, timing);
    return true;
}

static void sdf_verify(void *raw, bench_backend_id kind, void *pointer,
                       bench_verify_info *result)
{
    (void)kind;
    const sdf_bench *bench = raw;
    const sdf_backend *backend = pointer;
    const uint64_t checked = bench->voxel_count <= 4096U ? bench->voxel_count : 4096U;
    const uint64_t slice_voxels = (uint64_t)bench->nx * bench->ny;
    bool ok = true;
    double max_abs = 0.0;
    double max_rel = 0.0;
    const double tol = bench->wide ? 1.0e-10 : 1.0e-4;

    for (uint64_t s = 0U; s < checked; ++s) {
        const uint64_t idx = checked == bench->voxel_count ? s
                                                           : s * bench->voxel_count / checked;
        const uint32_t z = (uint32_t)(idx / slice_voxels);
        const uint64_t rem = idx % slice_voxels;
        const uint32_t y = (uint32_t)(rem / bench->nx);
        const uint32_t x = (uint32_t)(rem % bench->nx);
        double actual = 0.0;
        double expected = 0.0;
        if (bench->wide) {
            const sulfur_vec3d p = {
                bench->origin[0] + (double)x * bench->spacing[0],
                bench->origin[1] + (double)y * bench->spacing[1],
                bench->origin[2] + (double)z * bench->spacing[2],
            };
            expected = sulfur_sdf_eval_point_f64(p, bench->primitives, bench->primitive_count);
            actual = ((const double *)backend->grid)[idx];
        } else {
            const sulfur_vec3f p = {
                (float)bench->origin[0] + (float)x * (float)bench->spacing[0],
                (float)bench->origin[1] + (float)y * (float)bench->spacing[1],
                (float)bench->origin[2] + (float)z * (float)bench->spacing[2],
            };
            expected = (double)sulfur_sdf_eval_point_f32(p, bench->primitives,
                                                         bench->primitive_count);
            actual = (double)((const float *)backend->grid)[idx];
        }
        if (!isfinite(actual) || !isfinite(expected)) {
            ok = false;
            max_abs = INFINITY;
            break;
        }
        const double abs_err = fabs(actual - expected);
        const double denom = fmax(1.0, fabs(expected));
        const double rel_err = abs_err / denom;
        if (abs_err > max_abs) {
            max_abs = abs_err;
        }
        if (rel_err > max_rel) {
            max_rel = rel_err;
        }
        if (abs_err > tol && rel_err > tol) {
            ok = false;
        }
    }
    result->passed = ok;
    result->max_abs_err = max_abs;
    result->max_rel_err = max_rel;
    snprintf(result->summary, sizeof(result->summary), "checked=%llu max_abs=%.2e max_rel=%.2e",
             (unsigned long long)checked, max_abs, max_rel);
}

static void sdf_destroy(void *raw)
{
    sdf_bench *bench = raw;
    if (bench == NULL) {
        return;
    }
    free(bench->primitives);
    free(bench->gpu_primitives);
    free(bench);
}

const bench_descriptor *bench_distance_field_descriptor(void)
{
    static const bench_descriptor descriptor = {
        .name = "distance-field",
        .title = "3D Signed Distance Field Evaluation",
        .discipline = "Computational Geometry",
        .size_summary = "small=32^3, medium=128^3, large=256^3, extreme=512^3 voxels",
        .prepare = sdf_prepare,
        .init_backend = sdf_init_backend,
        .run_once = sdf_run_once,
        .verify = sdf_verify,
        .cleanup_backend = sdf_cleanup_backend,
        .destroy = sdf_destroy,
    };
    return &descriptor;
}
