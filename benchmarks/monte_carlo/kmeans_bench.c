#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"
#include "benchmarks/sulfur_compute_helper.h"
#include "benchmarks/thread_pool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "benchmarks/monte_carlo/kmeans_fp32.inc"
#include "benchmarks/monte_carlo/kmeans_fp64.inc"

#define BENCH_KMEANS_LOCAL_SIZE 128U
#define BENCH_KMEANS_MAX_WG 512U
#define BENCH_KMEANS_PARTIAL_BUDGET (16ULL * 1024ULL * 1024ULL)

typedef struct kmeans_push {
    uint32_t count;
    uint32_t dims;
    uint32_t k;
    uint32_t workgroups;
    uint32_t mode;
    uint32_t iter;
    uint32_t tol_lo;
    uint32_t tol_hi;
} kmeans_push;

typedef struct kmeans_ctx {
    bench_config cfg;
    uint64_t points_count;
    uint32_t dims;
    uint32_t k;
    uint32_t max_iter;
    double tolerance;
    bool fp64;
    uint64_t elem_size;
    uint64_t point_bytes;
    uint64_t cent_bytes;
    uint64_t assign_bytes;
    uint32_t workgroups;
    uint64_t psums_bytes;
    uint64_t pcnts_bytes;
    uint64_t meta_s_bytes;
    uint64_t meta_u_bytes;
    void *points;
    void *init_centroids;
    bool has_ref;
    void *ref_centroids;
    uint32_t *ref_assignments;
    sulfur_kmeans_result ref_result;
} kmeans_ctx;

typedef struct kmeans_be {
    void *centroids;
    uint32_t *assignments;
    sulfur_kmeans_result result;
    double *sums;
    uint64_t *counts;
    double *thread_sums;
    uint64_t *thread_counts;
    double *thread_inertia;
    uint64_t *thread_changed;
    bench_thread_pool *pool;
    raw_vk_context *vk;
    raw_vk_buffer *vk_bufs[7];
    raw_vk_pipeline *vk_pipe;
    sulfur_bench_compute *sc;
    sulfur_buffer *sc_bufs[7];
    sulfur_bench_pipeline sc_pipe;
    sulfur_math_context *math_ctx;
} kmeans_be;

typedef struct kmeans_mt_arg {
    const kmeans_ctx *ctx;
    const void *centroids;
    uint32_t *assignments;
    double *thread_sums;
    uint64_t *thread_counts;
    double *thread_inertia;
    uint64_t *thread_changed;
    uint32_t iter;
} kmeans_mt_arg;

static double bench_rand_normal(uint64_t *state)
{
    double u1 = bench_rand_unit(state);
    if (u1 < 1.0e-12) {
        u1 = 1.0e-12;
    }
    const double u2 = bench_rand_unit(state);
    return sqrt(-2.0 * log(u1)) * cos(6.28318530717958647692 * u2);
}

static void kmeans_pack_tol(bool fp64, double tol, uint32_t *lo, uint32_t *hi)
{
    if (fp64) {
        uint64_t bits = 0U;
        memcpy(&bits, &tol, sizeof(bits));
        *lo = (uint32_t)(bits & 0xFFFFFFFFULL);
        *hi = (uint32_t)(bits >> 32U);
    } else {
        const float tf = (float)tol;
        uint32_t bits = 0U;
        memcpy(&bits, &tf, sizeof(bits));
        *lo = bits;
        *hi = 0U;
    }
}

static void kmeans_native_slice(void *raw, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    const kmeans_mt_arg *arg = raw;
    const kmeans_ctx *ctx = arg->ctx;
    const uint32_t dims = ctx->dims;
    const uint32_t k = ctx->k;
    const uint64_t kd = (uint64_t)k * (uint64_t)dims;
    double *sums = arg->thread_sums + (size_t)worker_idx * (size_t)kd;
    uint64_t *counts = arg->thread_counts + (size_t)worker_idx * (size_t)k;
    memset(sums, 0, (size_t)kd * sizeof(double));
    memset(counts, 0, (size_t)k * sizeof(uint64_t));

    double inertia = 0.0;
    uint64_t changed = 0U;

    if (ctx->fp64) {
        const double *pts = ctx->points;
        const double *cents = arg->centroids;
        for (uint64_t i = begin; i < end; ++i) {
            const double *p = pts + (size_t)(i * (uint64_t)dims);
            uint32_t best_c = 0U;
            double best_dist = 0.0;
            for (uint32_t d = 0U; d < dims; ++d) {
                const double diff = p[d] - cents[d];
                best_dist += diff * diff;
            }
            for (uint32_t c = 1U; c < k; ++c) {
                const double *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                double dist = 0.0;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const double diff = p[d] - cc[d];
                    dist += diff * diff;
                }
                if (dist < best_dist) {
                    best_dist = dist;
                    best_c = c;
                }
            }
            if (arg->iter > 0U && arg->assignments[i] != best_c) {
                ++changed;
            }
            arg->assignments[i] = best_c;
            inertia += best_dist;
            counts[best_c] += 1U;
            double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
            for (uint32_t d = 0U; d < dims; ++d) {
                sc[d] += p[d];
            }
        }
    } else {
        const float *pts = ctx->points;
        const float *cents = arg->centroids;
        for (uint64_t i = begin; i < end; ++i) {
            const float *p = pts + (size_t)(i * (uint64_t)dims);
            uint32_t best_c = 0U;
            float best_dist = 0.0f;
            for (uint32_t d = 0U; d < dims; ++d) {
                const float diff = p[d] - cents[d];
                best_dist += diff * diff;
            }
            for (uint32_t c = 1U; c < k; ++c) {
                const float *cc = cents + (size_t)((uint64_t)c * (uint64_t)dims);
                float dist = 0.0f;
                for (uint32_t d = 0U; d < dims; ++d) {
                    const float diff = p[d] - cc[d];
                    dist += diff * diff;
                }
                if (dist < best_dist) {
                    best_dist = dist;
                    best_c = c;
                }
            }
            if (arg->iter > 0U && arg->assignments[i] != best_c) {
                ++changed;
            }
            arg->assignments[i] = best_c;
            inertia += (double)best_dist;
            counts[best_c] += 1U;
            double *sc = sums + (size_t)((uint64_t)best_c * (uint64_t)dims);
            for (uint32_t d = 0U; d < dims; ++d) {
                sc[d] += (double)p[d];
            }
        }
    }

    arg->thread_inertia[worker_idx] = inertia;
    arg->thread_changed[worker_idx] = changed;
}

static sulfur_kmeans_result kmeans_run_cpu(const kmeans_ctx *ctx, bench_thread_pool *pool,
                                           void *centroids, uint32_t *assignments,
                                           double *sums, uint64_t *counts,
                                           double *t_sums, uint64_t *t_counts,
                                           double *t_inertia, uint64_t *t_changed)
{
    const uint32_t dims = ctx->dims;
    const uint32_t k = ctx->k;
    const uint64_t kd = (uint64_t)k * (uint64_t)dims;
    const uint32_t workers = pool != NULL ? bench_pool_size(pool) : 1U;
    sulfur_kmeans_result res = {0};

    for (uint32_t iter = 0U; iter < ctx->max_iter; ++iter) {
        kmeans_mt_arg arg = {
            .ctx = ctx,
            .centroids = centroids,
            .assignments = assignments,
            .thread_sums = t_sums,
            .thread_counts = t_counts,
            .thread_inertia = t_inertia,
            .thread_changed = t_changed,
            .iter = iter,
        };
        if (pool != NULL) {
            bench_pool_parallel_for(pool, ctx->points_count, kmeans_native_slice, &arg);
        } else {
            kmeans_native_slice(&arg, 0U, ctx->points_count, 0U);
        }

        memset(sums, 0, (size_t)kd * sizeof(double));
        memset(counts, 0, (size_t)k * sizeof(uint64_t));
        double total_inertia = 0.0;
        uint64_t total_changed = 0U;
        for (uint32_t w = 0U; w < workers; ++w) {
            const double *ws = t_sums + (size_t)w * (size_t)kd;
            const uint64_t *wc = t_counts + (size_t)w * (size_t)k;
            for (uint64_t j = 0U; j < kd; ++j) {
                sums[j] += ws[j];
            }
            for (uint32_t c = 0U; c < k; ++c) {
                counts[c] += wc[c];
            }
            total_inertia += t_inertia[w];
            total_changed += t_changed[w];
        }

        double max_shift_sq = 0.0;
        for (uint32_t c = 0U; c < k; ++c) {
            if (counts[c] == 0U) {
                continue;
            }
            const double inv_cnt = 1.0 / (double)counts[c];
            double shift_sq = 0.0;
            for (uint32_t d = 0U; d < dims; ++d) {
                const uint64_t idx = (uint64_t)c * (uint64_t)dims + (uint64_t)d;
                if (ctx->fp64) {
                    double *cd = centroids;
                    const double new_v = sums[idx] * inv_cnt;
                    const double diff = new_v - cd[idx];
                    shift_sq += diff * diff;
                    cd[idx] = new_v;
                } else {
                    float *cf = centroids;
                    const float new_v = (float)(sums[idx] * inv_cnt);
                    const double diff = (double)new_v - (double)cf[idx];
                    shift_sq += diff * diff;
                    cf[idx] = new_v;
                }
            }
            if (shift_sq > max_shift_sq) {
                max_shift_sq = shift_sq;
            }
        }

        res.inertia = total_inertia;
        res.iterations_run = iter + 1U;
        if ((iter > 0U && total_changed == 0U) || sqrt(max_shift_sq) <= ctx->tolerance) {
            res.converged = true;
            break;
        }
    }
    return res;
}

static bool kmeans_prepare(const bench_config *cfg, void **bench_ctx,
                           bench_workload_info *info, char *err, size_t err_size)
{
    static const uint64_t presets[4] = {10000ULL, 100000ULL, 1000000ULL, 10000000ULL};
    const uint64_t n = cfg->kmeans_points != 0U ? cfg->kmeans_points : presets[cfg->size];
    const uint32_t dims = cfg->kmeans_dim != 0U ? cfg->kmeans_dim : 8U;
    const uint32_t k = cfg->kmeans_clusters != 0U ? cfg->kmeans_clusters : 16U;
    const uint32_t max_iter = cfg->kmeans_max_iter != 0U ? cfg->kmeans_max_iter : 20U;
    if (n == 0U || dims == 0U || k == 0U || max_iter == 0U) {
        snprintf(err, err_size, "points, dims, clusters, and max_iter must be > 0");
        return false;
    }

    const bool fp64 = cfg->precision == BENCH_PREC_FP64;
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t pt_elems = 0U;
    uint64_t pt_bytes = 0U;
    uint64_t kd = 0U;
    uint64_t cent_bytes = 0U;
    uint64_t assign_bytes = 0U;
    if (!bench_mul_u64(n, dims, &pt_elems) || !bench_mul_u64(pt_elems, elem, &pt_bytes) ||
        !bench_mul_u64(k, dims, &kd) || !bench_mul_u64(kd, elem, &cent_bytes) ||
        !bench_mul_u64(n, sizeof(uint32_t), &assign_bytes) ||
        pt_bytes > SIZE_MAX || cent_bytes > SIZE_MAX || assign_bytes > SIZE_MAX) {
        snprintf(err, err_size, "k-means buffer size overflow");
        return false;
    }

    kmeans_ctx *ctx = calloc(1U, sizeof(*ctx));
    if (ctx == NULL) {
        snprintf(err, err_size, "host allocation failed");
        return false;
    }
    ctx->cfg = *cfg;
    ctx->points_count = n;
    ctx->dims = dims;
    ctx->k = k;
    ctx->max_iter = max_iter;
    ctx->tolerance = fp64 ? 1.0e-7 : 1.0e-4;
    ctx->fp64 = fp64;
    ctx->elem_size = elem;
    ctx->point_bytes = pt_bytes;
    ctx->cent_bytes = cent_bytes;
    ctx->assign_bytes = assign_bytes;

    uint64_t wg = (n - 1U) / BENCH_KMEANS_LOCAL_SIZE + 1U;
    if (wg > BENCH_KMEANS_MAX_WG) {
        wg = BENCH_KMEANS_MAX_WG;
    }
    uint64_t max_wg_mem = BENCH_KMEANS_PARTIAL_BUDGET / (cent_bytes > 0U ? cent_bytes : 1U);
    if (max_wg_mem == 0U) {
        max_wg_mem = 1U;
    }
    if (wg > max_wg_mem) {
        wg = max_wg_mem;
    }
    ctx->workgroups = (uint32_t)(wg == 0U ? 1U : wg);
    ctx->psums_bytes = (uint64_t)ctx->workgroups * cent_bytes;
    ctx->pcnts_bytes = (uint64_t)ctx->workgroups * (uint64_t)k * sizeof(uint32_t);
    const uint64_t meta_n = ctx->workgroups < 2U ? 2U : (uint64_t)ctx->workgroups;
    ctx->meta_s_bytes = meta_n * elem;
    ctx->meta_u_bytes = meta_n * sizeof(uint32_t);

    ctx->points = malloc((size_t)pt_bytes);
    ctx->init_centroids = malloc((size_t)cent_bytes);
    double *true_centers = malloc((size_t)kd * sizeof(double));
    if (ctx->points == NULL || ctx->init_centroids == NULL || true_centers == NULL) {
        free(true_centers);
        free(ctx->points);
        free(ctx->init_centroids);
        free(ctx);
        snprintf(err, err_size, "failed to allocate %llu MiB dataset",
                 (unsigned long long)(pt_bytes / (1024ULL * 1024ULL)));
        return false;
    }

    uint64_t rng = cfg->seed ^ 0x4B4D45414E53ULL;
    for (uint32_t c = 0U; c < k; ++c) {
        for (uint32_t d = 0U; d < dims; ++d) {
            true_centers[(size_t)c * dims + d] = (bench_rand_unit(&rng) - 0.5) * 16.0;
        }
    }
    for (uint32_t c = 0U; c < k; ++c) {
        const uint32_t next_c = (c + 1U) % k;
        for (uint32_t d = 0U; d < dims; ++d) {
            const double val = 0.65 * true_centers[(size_t)c * dims + d] +
                               0.35 * true_centers[(size_t)next_c * dims + d] +
                               0.5 * bench_rand_normal(&rng);
            const size_t idx = (size_t)c * dims + d;
            if (fp64) {
                ((double *)ctx->init_centroids)[idx] = val;
            } else {
                ((float *)ctx->init_centroids)[idx] = (float)val;
            }
        }
    }
    for (uint64_t i = 0U; i < n; ++i) {
        const uint32_t c = (uint32_t)(i % k);
        for (uint32_t d = 0U; d < dims; ++d) {
            const double val = true_centers[(size_t)c * dims + d] +
                               0.9 * bench_rand_normal(&rng);
            const size_t idx = (size_t)(i * (uint64_t)dims + d);
            if (fp64) {
                ((double *)ctx->points)[idx] = val;
            } else {
                ((float *)ctx->points)[idx] = (float)val;
            }
        }
    }
    free(true_centers);

    uint32_t work_iters = max_iter;
    if (n <= 100000ULL) {
        ctx->ref_centroids = malloc((size_t)cent_bytes);
        ctx->ref_assignments = malloc((size_t)assign_bytes);
        double *sums = malloc((size_t)kd * sizeof(double));
        uint64_t *counts = malloc((size_t)k * sizeof(uint64_t));
        bench_thread_pool *pool = bench_pool_create(cfg->threads);
        const uint32_t nw = pool != NULL ? bench_pool_size(pool) : 1U;
        double *ts = malloc((size_t)nw * (size_t)kd * sizeof(double));
        uint64_t *tc = malloc((size_t)nw * (size_t)k * sizeof(uint64_t));
        double *ti = malloc((size_t)nw * sizeof(double));
        uint64_t *tg = malloc((size_t)nw * sizeof(uint64_t));
        if (ctx->ref_centroids != NULL && ctx->ref_assignments != NULL &&
            sums != NULL && counts != NULL && ts != NULL && tc != NULL &&
            ti != NULL && tg != NULL) {
            memcpy(ctx->ref_centroids, ctx->init_centroids, (size_t)cent_bytes);
            ctx->ref_result = kmeans_run_cpu(ctx, pool, ctx->ref_centroids, ctx->ref_assignments,
                                             sums, counts, ts, tc, ti, tg);
            ctx->has_ref = true;
            if (ctx->ref_result.iterations_run > 0U) {
                work_iters = ctx->ref_result.iterations_run;
            }
        }
        free(sums);
        free(counts);
        free(ts);
        free(tc);
        free(ti);
        free(tg);
        bench_pool_destroy(pool);
    }

    snprintf(info->description, sizeof(info->description),
             "%llu points x %u dims, k=%u clusters, max_iter=%u (Lloyd's)",
             (unsigned long long)n, dims, k, max_iter);
    snprintf(info->precision_label, sizeof(info->precision_label), "%s", fp64 ? "FP64" : "FP32");
    info->primary_work = (double)n * (double)k * (double)dims * (double)work_iters * 1.0e-9;
    snprintf(info->primary_unit, sizeof(info->primary_unit), "GOp/s");
    info->secondary_work = (double)n * 1.0e-6;
    snprintf(info->secondary_unit, sizeof(info->secondary_unit), "MPts/s");
    info->input_host_bytes = pt_bytes + cent_bytes;
    info->output_host_bytes = cent_bytes + assign_bytes;
    *bench_ctx = ctx;
    return true;
}

static void kmeans_cleanup_backend(void *raw_ctx, bench_backend_id backend, void *raw_be)
{
    (void)raw_ctx;
    (void)backend;
    kmeans_be *be = raw_be;
    if (be == NULL) {
        return;
    }
    free(be->centroids);
    free(be->assignments);
    free(be->sums);
    free(be->counts);
    free(be->thread_sums);
    free(be->thread_counts);
    free(be->thread_inertia);
    free(be->thread_changed);
    bench_pool_destroy(be->pool);
    if (be->vk != NULL) {
        raw_vk_pipeline_destroy(be->vk, be->vk_pipe);
        for (uint32_t i = 0U; i < 7U; ++i) {
            raw_vk_buffer_destroy(be->vk, be->vk_bufs[i]);
        }
        raw_vk_destroy(be->vk);
    }
    if (be->sc != NULL) {
        sulfur_bench_pipeline_destroy(&be->sc_pipe);
        for (uint32_t i = 0U; i < 7U; ++i) {
            sulfur_buffer_destroy(be->sc_bufs[i]);
        }
        sulfur_bench_compute_destroy(be->sc);
    }
    sulfur_math_context_destroy(be->math_ctx);
    free(be);
}

static bool kmeans_init_backend(void *raw_ctx, bench_backend_id backend, void **be_ctx,
                                bench_init_info *init_info, char *skip_reason, size_t skip_size)
{
    const kmeans_ctx *ctx = raw_ctx;
    kmeans_be *be = calloc(1U, sizeof(*be));
    if (be == NULL) {
        return false;
    }
    be->centroids = malloc((size_t)ctx->cent_bytes);
    be->assignments = malloc((size_t)ctx->assign_bytes);
    if (be->centroids == NULL || be->assignments == NULL) {
        kmeans_cleanup_backend(raw_ctx, backend, be);
        snprintf(skip_reason, skip_size, "output host allocation failed");
        return false;
    }
    init_info->host_bytes = ctx->cent_bytes + ctx->assign_bytes;

    const uint64_t kd = (uint64_t)ctx->k * (uint64_t)ctx->dims;
    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        if (backend == BENCH_BACKEND_NATIVE_MULTI) {
            be->pool = bench_pool_create(ctx->cfg.threads);
            if (be->pool == NULL) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "thread pool setup failed");
                return false;
            }
        }
        const uint32_t nw = be->pool != NULL ? bench_pool_size(be->pool) : 1U;
        be->sums = malloc((size_t)kd * sizeof(double));
        be->counts = malloc((size_t)ctx->k * sizeof(uint64_t));
        be->thread_sums = malloc((size_t)nw * (size_t)kd * sizeof(double));
        be->thread_counts = malloc((size_t)nw * (size_t)ctx->k * sizeof(uint64_t));
        be->thread_inertia = malloc((size_t)nw * sizeof(double));
        be->thread_changed = malloc((size_t)nw * sizeof(uint64_t));
        if (be->sums == NULL || be->counts == NULL || be->thread_sums == NULL ||
            be->thread_counts == NULL || be->thread_inertia == NULL || be->thread_changed == NULL) {
            kmeans_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "native scratch allocation failed");
            return false;
        }
    } else if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        if (ctx->points_count > UINT32_MAX ||
            ctx->points_count * (uint64_t)ctx->dims > UINT32_MAX ||
            kd > UINT32_MAX) {
            kmeans_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "dataset exceeds 32-bit shader indexing");
            return false;
        }
        const uint64_t sizes[7] = {
            ctx->point_bytes, ctx->cent_bytes, ctx->assign_bytes,
            ctx->psums_bytes, ctx->pcnts_bytes, ctx->meta_s_bytes, ctx->meta_u_bytes,
        };
        uint64_t total_dev = 0U;
        uint64_t max_buf = 0U;
        for (uint32_t i = 0U; i < 7U; ++i) {
            total_dev += sizes[i];
            if (sizes[i] > max_buf) {
                max_buf = sizes[i];
            }
        }
        const void *spv = ctx->fp64 ? (const void *)bench_kmeans_fp64_spirv
                                    : (const void *)bench_kmeans_fp32_spirv;
        const size_t spv_sz = ctx->fp64 ? sizeof(bench_kmeans_fp64_spirv)
                                        : sizeof(bench_kmeans_fp32_spirv);
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            raw_vk_device_info vinfo;
            if (!raw_vk_create(ctx->cfg.gpu_index, ctx->fp64, &be->vk, &vinfo,
                               skip_reason, skip_size)) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (max_buf > vinfo.max_storage_range) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer exceeds maxStorageBufferRange");
                return false;
            }
            bool ok = true;
            for (uint32_t i = 0U; i < 7U && ok; ++i) {
                ok = raw_vk_buffer_create(be->vk, sizes[i], true, &be->vk_bufs[i]);
            }
            if (!ok || !raw_vk_pipeline_create(be->vk, spv, spv_sz, 7U,
                                               sizeof(kmeans_push), &be->vk_pipe)) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "raw Vulkan setup failed");
                return false;
            }
        } else {
            sulfur_device_information sinfo;
            if (!sulfur_bench_compute_create(ctx->cfg.gpu_index, ctx->fp64, &be->sc, &sinfo,
                                             skip_reason, skip_size)) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                return false;
            }
            if (max_buf > sinfo.limits.max_storage_buffer_range) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "buffer exceeds max_storage_buffer_range");
                return false;
            }
            const sulfur_compute_binding_description descs[7] = {
                {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
                {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 4U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 5U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
                {.binding = 6U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
            };
            const uint32_t local[3] = {BENCH_KMEANS_LOCAL_SIZE, 1U, 1U};
            const uint32_t smem = ctx->fp64 ? 14336U : 7680U;
            bool ok = true;
            for (uint32_t i = 0U; i < 7U && ok; ++i) {
                ok = sulfur_bench_buffer_create(be->sc, sizes[i], &be->sc_bufs[i]);
            }
            if (!ok || !sulfur_bench_pipeline_create(be->sc, spv, spv_sz, descs, 7U,
                                                     sizeof(kmeans_push), local, smem,
                                                     ctx->fp64, &be->sc_pipe)) {
                kmeans_cleanup_backend(raw_ctx, backend, be);
                snprintf(skip_reason, skip_size, "Sulfur Compute setup failed");
                return false;
            }
        }
        init_info->device_bytes = total_dev;
    } else if (backend == BENCH_BACKEND_SULFUR_MATH) {
        if (sulfur_math_context_create(&be->math_ctx) != SULFUR_STATUS_SUCCESS) {
            kmeans_cleanup_backend(raw_ctx, backend, be);
            snprintf(skip_reason, skip_size, "sulfur_math_context_create failed");
            return false;
        }
    }

    *be_ctx = be;
    return true;
}

static bool kmeans_run_once(void *raw_ctx, bench_backend_id backend, void *raw_be,
                            bench_run_timing *timing, char *err, size_t err_size)
{
    kmeans_ctx *ctx = raw_ctx;
    kmeans_be *be = raw_be;
    memcpy(be->centroids, ctx->init_centroids, (size_t)ctx->cent_bytes);
    const double t0 = bench_now_seconds();

    if (backend == BENCH_BACKEND_NATIVE_SINGLE || backend == BENCH_BACKEND_NATIVE_MULTI) {
        be->result = kmeans_run_cpu(ctx, backend == BENCH_BACKEND_NATIVE_MULTI ? be->pool : NULL,
                                    be->centroids, be->assignments, be->sums, be->counts,
                                    be->thread_sums, be->thread_counts,
                                    be->thread_inertia, be->thread_changed);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (backend == BENCH_BACKEND_NATIVE_SINGLE && !ctx->has_ref) {
            ctx->ref_centroids = malloc((size_t)ctx->cent_bytes);
            ctx->ref_assignments = malloc((size_t)ctx->assign_bytes);
            if (ctx->ref_centroids != NULL && ctx->ref_assignments != NULL) {
                memcpy(ctx->ref_centroids, be->centroids, (size_t)ctx->cent_bytes);
                memcpy(ctx->ref_assignments, be->assignments, (size_t)ctx->assign_bytes);
                ctx->ref_result = be->result;
                ctx->has_ref = true;
            }
        }
        return true;
    }

    if (backend == BENCH_BACKEND_RAW_VULKAN || backend == BENCH_BACKEND_SULFUR_COMPUTE) {
        uint32_t tol_lo = 0U;
        uint32_t tol_hi = 0U;
        kmeans_pack_tol(ctx->fp64, ctx->tolerance, &tol_lo, &tol_hi);
        const uint64_t sizes[7] = {
            ctx->point_bytes, ctx->cent_bytes, ctx->assign_bytes,
            ctx->psums_bytes, ctx->pcnts_bytes, ctx->meta_s_bytes, ctx->meta_u_bytes,
        };
        bool ok = false;
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            ok = raw_vk_upload(be->vk, be->vk_bufs[0], ctx->points, ctx->point_bytes,
                               &timing->upload_s) &&
                 raw_vk_upload(be->vk, be->vk_bufs[1], be->centroids, ctx->cent_bytes,
                               &timing->upload_s);
        } else {
            ok = sulfur_bench_upload(be->sc, be->sc_bufs[0], ctx->points, ctx->point_bytes,
                                     &timing->upload_s) &&
                 sulfur_bench_upload(be->sc, be->sc_bufs[1], be->centroids, ctx->cent_bytes,
                                     &timing->upload_s);
        }
        if (!ok) {
            snprintf(err, err_size, "upload failed");
            return false;
        }

        be->result = (sulfur_kmeans_result){0};
        for (uint32_t iter = 0U; iter < ctx->max_iter; ++iter) {
            const kmeans_push p0 = {
                (uint32_t)ctx->points_count, ctx->dims, ctx->k, ctx->workgroups,
                0U, iter, tol_lo, tol_hi,
            };
            const kmeans_push p1 = {
                (uint32_t)ctx->points_count, ctx->dims, ctx->k, ctx->workgroups,
                1U, iter, tol_lo, tol_hi,
            };
            if (backend == BENCH_BACKEND_RAW_VULKAN) {
                const raw_vk_dispatch_step steps[2] = {
                    {be->vk_pipe, be->vk_bufs, 7U, &p0, sizeof(p0), {ctx->workgroups, 1U, 1U}},
                    {be->vk_pipe, be->vk_bufs, 7U, &p1, sizeof(p1), {1U, 1U, 1U}},
                };
                if (!raw_vk_execute_steps(be->vk, steps, 2U, &timing->compute_host_s,
                                          &timing->compute_device_s)) {
                    snprintf(err, err_size, "dispatch failed");
                    return false;
                }
                timing->has_device_time = raw_vk_info(be->vk)->supports_timestamps;
            } else {
                const sulfur_bench_step steps[2] = {
                    {&be->sc_pipe, be->sc_bufs, sizes, 7U, &p0, sizeof(p0), {ctx->workgroups, 1U, 1U}},
                    {&be->sc_pipe, be->sc_bufs, sizes, 7U, &p1, sizeof(p1), {1U, 1U, 1U}},
                };
                if (!sulfur_bench_execute_steps(steps, 2U, &timing->compute_host_s,
                                                &timing->compute_device_s,
                                                &timing->has_device_time)) {
                    snprintf(err, err_size, "dispatch failed");
                    return false;
                }
            }
            double meta_d[2] = {0.0, 0.0};
            float meta_f[2] = {0.0f, 0.0f};
            uint32_t meta_u[2] = {0U, 0U};
            if (backend == BENCH_BACKEND_RAW_VULKAN) {
                ok = raw_vk_readback(be->vk, be->vk_bufs[5],
                                     ctx->fp64 ? (void *)meta_d : (void *)meta_f,
                                     2U * ctx->elem_size, &timing->readback_s) &&
                     raw_vk_readback(be->vk, be->vk_bufs[6], meta_u,
                                     2U * sizeof(uint32_t), &timing->readback_s);
            } else {
                ok = sulfur_bench_readback(be->sc, be->sc_bufs[5],
                                           ctx->fp64 ? (void *)meta_d : (void *)meta_f,
                                           2U * ctx->elem_size, &timing->readback_s) &&
                     sulfur_bench_readback(be->sc, be->sc_bufs[6], meta_u,
                                           2U * sizeof(uint32_t), &timing->readback_s);
            }
            if (!ok) {
                snprintf(err, err_size, "meta readback failed");
                return false;
            }
            be->result.inertia = ctx->fp64 ? meta_d[0] : (double)meta_f[0];
            be->result.iterations_run = iter + 1U;
            if (meta_u[1] != 0U) {
                be->result.converged = true;
                break;
            }
        }
        if (backend == BENCH_BACKEND_RAW_VULKAN) {
            ok = raw_vk_readback(be->vk, be->vk_bufs[1], be->centroids, ctx->cent_bytes,
                                 &timing->readback_s) &&
                 raw_vk_readback(be->vk, be->vk_bufs[2], be->assignments, ctx->assign_bytes,
                                 &timing->readback_s);
        } else {
            ok = sulfur_bench_readback(be->sc, be->sc_bufs[1], be->centroids, ctx->cent_bytes,
                                       &timing->readback_s) &&
                 sulfur_bench_readback(be->sc, be->sc_bufs[2], be->assignments, ctx->assign_bytes,
                                       &timing->readback_s);
        }
        if (!ok) {
            snprintf(err, err_size, "final readback failed");
            return false;
        }
        timing->total_s = bench_now_seconds() - t0;
        return true;
    }

    if (backend == BENCH_BACKEND_SULFUR_MATH) {
        const sulfur_status st = ctx->fp64
            ? sulfur_kmeans_f64(be->math_ctx, (const double *)ctx->points, ctx->points_count,
                                ctx->dims, ctx->k, ctx->max_iter, ctx->tolerance,
                                (double *)be->centroids, be->assignments, &be->result)
            : sulfur_kmeans_f32(be->math_ctx, (const float *)ctx->points, ctx->points_count,
                                ctx->dims, ctx->k, ctx->max_iter, (float)ctx->tolerance,
                                (float *)be->centroids, be->assignments, &be->result);
        timing->total_s = bench_now_seconds() - t0;
        timing->compute_host_s = timing->total_s;
        if (st != SULFUR_STATUS_SUCCESS) {
            snprintf(err, err_size, "sulfur_kmeans: %s", sulfur_status_string(st));
            return false;
        }
        bench_apply_sulfur_diag(be->math_ctx, timing);
        return true;
    }

    return false;
}

static void kmeans_verify(void *raw_ctx, bench_backend_id backend, void *raw_be,
                          bench_verify_info *out)
{
    (void)backend;
    const kmeans_ctx *ctx = raw_ctx;
    const kmeans_be *be = raw_be;
    const uint64_t kd = (uint64_t)ctx->k * (uint64_t)ctx->dims;

    bool ok = be->result.iterations_run >= 1U && be->result.iterations_run <= ctx->max_iter &&
              isfinite(be->result.inertia) && be->result.inertia >= 0.0;
    for (uint64_t i = 0U; ok && i < kd; ++i) {
        const double v = ctx->fp64 ? ((const double *)be->centroids)[i]
                                   : (double)((const float *)be->centroids)[i];
        if (!isfinite(v)) {
            ok = false;
        }
    }
    for (uint64_t i = 0U; ok && i < ctx->points_count; ++i) {
        if (be->assignments[i] >= ctx->k) {
            ok = false;
        }
    }

    double max_abs = 0.0;
    double max_rel = 0.0;
    uint64_t mismatches = 0U;
    if (ok && ctx->has_ref) {
        for (uint64_t i = 0U; i < kd; ++i) {
            const double a = ctx->fp64 ? ((const double *)be->centroids)[i]
                                       : (double)((const float *)be->centroids)[i];
            const double b = ctx->fp64 ? ((const double *)ctx->ref_centroids)[i]
                                       : (double)((const float *)ctx->ref_centroids)[i];
            const double ae = fabs(a - b);
            const double re = ae / fmax(1.0, fabs(b));
            if (ae > max_abs) {
                max_abs = ae;
            }
            if (re > max_rel) {
                max_rel = re;
            }
        }
        const double in_rel = fabs(be->result.inertia - ctx->ref_result.inertia) /
                              fmax(1.0, fabs(ctx->ref_result.inertia));
        if (in_rel > max_rel) {
            max_rel = in_rel;
        }
        for (uint64_t i = 0U; i < ctx->points_count; ++i) {
            if (be->assignments[i] != ctx->ref_assignments[i]) {
                ++mismatches;
            }
        }
        const double mis_rate = (double)mismatches / (double)ctx->points_count;
        const double cent_tol = ctx->fp64 ? 1.0e-6 : 1.0e-2;
        const double in_tol = ctx->fp64 ? 1.0e-7 : 1.0e-3;
        const double mis_tol = ctx->fp64 ? 1.0e-4 : 2.0e-3;
        if (max_abs > cent_tol || in_rel > in_tol || mis_rate > mis_tol) {
            ok = false;
        }
    }

    out->passed = ok;
    out->max_abs_err = max_abs;
    out->max_rel_err = max_rel;
    snprintf(out->summary, sizeof(out->summary),
             "iters=%u conv=%s inertia=%.2f max_err=%.2e mismatch=%llu",
             be->result.iterations_run, be->result.converged ? "yes" : "no",
             be->result.inertia, max_rel, (unsigned long long)mismatches);
}

static void kmeans_destroy(void *raw_ctx)
{
    kmeans_ctx *ctx = raw_ctx;
    if (ctx == NULL) {
        return;
    }
    free(ctx->points);
    free(ctx->init_centroids);
    free(ctx->ref_centroids);
    free(ctx->ref_assignments);
    free(ctx);
}

const bench_descriptor *bench_kmeans_descriptor(void)
{
    static const bench_descriptor desc = {
        .name = "k-means",
        .title = "K-Means Clustering (Lloyd's Algorithm)",
        .discipline = "Statistics",
        .size_summary = "small=10k, medium=100k, large=1M, extreme=10M points (dim=8, k=16, max_iter=20)",
        .prepare = kmeans_prepare,
        .init_backend = kmeans_init_backend,
        .run_once = kmeans_run_once,
        .verify = kmeans_verify,
        .cleanup_backend = kmeans_cleanup_backend,
        .destroy = kmeans_destroy,
    };
    return &desc;
}
