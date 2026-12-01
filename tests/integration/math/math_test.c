#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sulfur/math.h>
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

/* Internal entry points linked from //:sulfur for direct stage/path testing */
sulfur_status sulfur_sort_device_radix(sulfur_math_context *context, void *values,
                                       uint64_t count, bool wide, bool is_float,
                                       uint32_t radix_bits);
sulfur_status sulfur_nbody_step_heterogeneous(sulfur_math_context *context, bool fp64,
                                              uint64_t count, void *positions, void *velocities,
                                              const void *masses, double g, double softening,
                                              double dt, uint32_t steps);
sulfur_status sulfur_matrix_multiply_tiled_resident(sulfur_math_context *context,
                                                    const sulfur_matrix *a,
                                                    const sulfur_matrix *b,
                                                    sulfur_matrix *out,
                                                    uint64_t tile_dim);
sulfur_status sulfur_ray_intersect_triangles_f32_ray_query(sulfur_math_context *context,
                                                           const sulfur_rayf *rays,
                                                           uint64_t ray_count,
                                                           const sulfur_trianglef *triangles,
                                                           uint32_t triangle_count,
                                                           sulfur_ray_hitf *hits);
void sulfur_ray_query_cache_destroy(sulfur_math_context *context);
void sulfur_math_test_set_memory_budget(sulfur_math_context *context, uint64_t bytes);

static bool test_scheduled_arrays(sulfur_math_context *ctx)
{
    const uint64_t count = 1048576U;
    float *af = malloc((size_t)count * sizeof(*af));
    float *bf = malloc((size_t)count * sizeof(*bf));
    float *of = malloc((size_t)count * sizeof(*of));
    double *ad = malloc((size_t)count * sizeof(*ad));
    double *bd = malloc((size_t)count * sizeof(*bd));
    double *od = malloc((size_t)count * sizeof(*od));
    if (af == NULL || bf == NULL || of == NULL || ad == NULL || bd == NULL || od == NULL) {
        free(af); free(bf); free(of); free(ad); free(bd); free(od);
        return false;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        const double x = (double)((i % 127U) + 1U) * 0.25;
        const double y = (double)((i % 89U) + 1U) * 0.5;
        af[i] = (float)x;
        bf[i] = (float)y;
        ad[i] = x;
        bd[i] = y;
    }
    bool ok = sulfur_array_add_f32(ctx, af, bf, of, count) == SULFUR_STATUS_SUCCESS &&
              sulfur_array_lerp_f64(ctx, ad, bd, 0.3, od, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_math_approx_equal_f32(of[i], af[i] + bf[i], 1.0e-5f, 1.0e-5f) &&
              sulfur_math_approx_equal_f64(od[i], ad[i] + (bd[i] - ad[i]) * 0.3, 1.0e-12, 1.0e-12);
    }
    ok &= sulfur_array_scale_f32(ctx, of, 0.5f, of, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_math_approx_equal_f32(of[i], (af[i] + bf[i]) * 0.5f, 1.0e-5f, 1.0e-5f);
    }
    free(af); free(bf); free(of); free(ad); free(bd); free(od);
    return ok;
}

static bool test_scheduled_vectors_quats_transforms(sulfur_math_context *ctx)
{
    const uint64_t count = 262144U;
    sulfur_vec3f *va = malloc((size_t)count * sizeof(*va));
    sulfur_vec3f *vb = malloc((size_t)count * sizeof(*vb));
    sulfur_vec3f *vo = malloc((size_t)count * sizeof(*vo));
    sulfur_quatf *qs = malloc((size_t)count * sizeof(*qs));
    if (va == NULL || vb == NULL || vo == NULL || qs == NULL) {
        free(va); free(vb); free(vo); free(qs);
        return false;
    }
    sulfur_quatf q = {0};
    (void)sulfur_quatf_from_axis_angle(sulfur_vec3f_make(0.0f, 0.0f, 1.0f), 0.6f, &q);
    for (uint64_t i = 0U; i < count; ++i) {
        va[i] = sulfur_vec3f_make((float)((i % 37U) + 1U), 2.0f, -1.0f);
        vb[i] = sulfur_vec3f_make(-0.5f, (float)((i % 23U) + 1U), 3.0f);
        qs[i] = q;
    }
    bool ok = sulfur_vec3f_array_cross(ctx, va, vb, vo, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_vec3f_approx_equal(vo[i], sulfur_vec3f_cross(va[i], vb[i]), 1.0e-4f, 1.0e-4f);
    }
    ok &= sulfur_quatf_batch_rotate_vec3(ctx, qs, va, vo, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        sulfur_vec3f ref = {0};
        (void)sulfur_quatf_rotate_vec3(qs[i], va[i], &ref);
        ok &= sulfur_vec3f_approx_equal(vo[i], ref, 1.0e-4f, 1.0e-4f);
    }
    const sulfur_mat4f m = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32(sulfur_vec3f_make(1.0f, 2.0f, 3.0f)),
        sulfur_transform_rotate_x_f32(0.5f));
    ok &= sulfur_transform_points_f32(ctx, m, va, vo, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        sulfur_vec3f ref = {0};
        (void)sulfur_transform_point_f32(m, va[i], &ref);
        ok &= sulfur_vec3f_approx_equal(vo[i], ref, 1.0e-4f, 1.0e-4f);
    }
    ok &= sulfur_transform_directions_f32(ctx, m, va, vo, count) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_vec3f_approx_equal(vo[i], sulfur_transform_direction_f32(m, va[i]),
                                        1.0e-4f, 1.0e-4f);
    }
    free(va); free(vb); free(vo); free(qs);
    return ok;
}

static bool test_scheduled_gemm_and_reduction(sulfur_math_context *ctx)
{
    sulfur_matrix a = {0};
    sulfur_matrix b = {0};
    sulfur_matrix c = {0};
    sulfur_matrix ref = {0};
    if (sulfur_matrix_create(192U, 160U, SULFUR_MATH_F64, &a) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(160U, 144U, SULFUR_MATH_F64, &b) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(192U, 144U, SULFUR_MATH_F64, &c) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(192U, 144U, SULFUR_MATH_F64, &ref) != SULFUR_STATUS_SUCCESS) {
        sulfur_matrix_destroy(&a); sulfur_matrix_destroy(&b);
        sulfur_matrix_destroy(&c); sulfur_matrix_destroy(&ref);
        return false;
    }
    for (uint64_t i = 0U; i < a.rows * a.cols; ++i) {
        ((double *)a.data)[i] = (double)((i * 7U) % 19U) * 0.1 - 0.5;
    }
    for (uint64_t i = 0U; i < b.rows * b.cols; ++i) {
        ((double *)b.data)[i] = (double)((i * 11U) % 17U) * 0.1 - 0.4;
    }
    bool ok = sulfur_matrix_multiply(ctx, &a, &b, &c) == SULFUR_STATUS_SUCCESS &&
              sulfur_matrix_multiply(NULL, &a, &b, &ref) == SULFUR_STATUS_SUCCESS &&
              sulfur_matrix_approx_equal(&c, &ref, 1.0e-9, 1.0e-9);
    sulfur_matrix_destroy(&a); sulfur_matrix_destroy(&b);
    sulfur_matrix_destroy(&c); sulfur_matrix_destroy(&ref);

    const uint64_t rcount = 4500000U;
    double *rd = malloc((size_t)rcount * sizeof(*rd));
    double *rd2 = malloc((size_t)rcount * sizeof(*rd2));
    if (rd == NULL || rd2 == NULL) {
        free(rd); free(rd2);
        return false;
    }
    for (uint64_t i = 0U; i < rcount; ++i) {
        rd[i] = (double)((i % 101U) + 1U) / 101.0;
        rd2[i] = 1.0 + (double)(i % 7U) * 0.1;
    }
    double sum_s = 0.0;
    double sum_n = 0.0;
    double dot_s = 0.0;
    double dot_n = 0.0;
    double mn = 0.0;
    double mx = 0.0;
    ok &= sulfur_reduce_sum_f64(ctx, rd, rcount, &sum_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_sum_f64(NULL, rd, rcount, &sum_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_dot_f64(ctx, rd, rd2, rcount, &dot_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_dot_f64(NULL, rd, rd2, rcount, &dot_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_min_f64(ctx, rd, rcount, &mn) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_max_f64(ctx, rd, rcount, &mx) == SULFUR_STATUS_SUCCESS &&
          sulfur_math_approx_equal_f64(sum_s, sum_n, 1.0e-6, 1.0e-11) &&
          sulfur_math_approx_equal_f64(dot_s, dot_n, 1.0e-6, 1.0e-11) &&
          sulfur_math_approx_equal_f64(mn, 1.0 / 101.0, 1.0e-12, 1.0e-12) &&
          sulfur_math_approx_equal_f64(mx, 1.0, 1.0e-12, 1.0e-12);
    free(rd); free(rd2);
    return ok;
}

static bool test_scheduled_scientific_modules(sulfur_math_context *ctx)
{
    double pi_s = 0.0;
    double pi_n = 0.0;
    bool ok = sulfur_reduce_integrate_midpoint_f64(
                  ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0, 1.0, 2000000U, &pi_s) ==
                  SULFUR_STATUS_SUCCESS &&
              sulfur_reduce_integrate_midpoint_f64(
                  NULL, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0, 1.0, 2000000U, &pi_n) ==
                  SULFUR_STATUS_SUCCESS &&
              sulfur_math_approx_equal_f64(pi_s, pi_n, 1.0e-11, 1.0e-11) &&
              fabs(pi_s - SULFUR_MATH_PI_F64) < 1.0e-10;

    const uint64_t bodies = 512U;
    sulfur_vec3f *p_s = malloc((size_t)bodies * sizeof(*p_s));
    sulfur_vec3f *v_s = malloc((size_t)bodies * sizeof(*v_s));
    sulfur_vec3f *p_n = malloc((size_t)bodies * sizeof(*p_n));
    sulfur_vec3f *v_n = malloc((size_t)bodies * sizeof(*v_n));
    float *masses = malloc((size_t)bodies * sizeof(*masses));
    if (p_s == NULL || v_s == NULL || p_n == NULL || v_n == NULL || masses == NULL) {
        free(p_s); free(v_s); free(p_n); free(v_n); free(masses);
        return false;
    }
    for (uint64_t i = 0U; i < bodies; ++i) {
        p_s[i] = p_n[i] = sulfur_vec3f_make((float)(i % 17U) * 0.2f - 1.5f,
                                            (float)((i * 3U) % 19U) * 0.2f - 1.8f,
                                            (float)((i * 7U) % 13U) * 0.2f - 1.2f);
        v_s[i] = v_n[i] = sulfur_vec3f_make(0.01f, -0.02f, 0.005f);
        masses[i] = 1.0f + (float)(i % 5U) * 0.25f;
    }
    ok &= sulfur_nbody_step_f32(ctx, bodies, p_s, v_s, masses, 1.0f, 0.1f, 0.01f, 2U) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_nbody_step_f32(NULL, bodies, p_n, v_n, masses, 1.0f, 0.1f, 0.01f, 2U) ==
          SULFUR_STATUS_SUCCESS;
    sulfur_math_diagnostics diagnostics = {0};
    ok &= sulfur_math_last_diagnostics(ctx, &diagnostics) == SULFUR_STATUS_SUCCESS;
    if (diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= diagnostics.scheduled_stages == 2U &&
              (diagnostics.partitions >= 2U ||
               (diagnostics.device_resident && diagnostics.dispatches == 2U &&
                diagnostics.queue_submissions == 1U)) &&
              diagnostics.elapsed_seconds >= diagnostics.compute_host_seconds;
    }
    for (uint64_t i = 0U; ok && i < bodies; ++i) {
        ok &= sulfur_vec3f_approx_equal(p_s[i], p_n[i], 1.0e-3f, 1.0e-3f) &&
              sulfur_vec3f_approx_equal(v_s[i], v_n[i], 1.0e-3f, 1.0e-3f);
    }
    free(p_s); free(v_s); free(p_n); free(v_n); free(masses);

    const uint64_t ray_count = 4096U;
    const uint32_t tri_count = 256U;
    sulfur_rayf *rays = malloc((size_t)ray_count * sizeof(*rays));
    sulfur_trianglef *tris = malloc((size_t)tri_count * sizeof(*tris));
    sulfur_ray_hitf *h_s = malloc((size_t)ray_count * sizeof(*h_s));
    sulfur_ray_hitf *h_n = malloc((size_t)ray_count * sizeof(*h_n));
    if (rays == NULL || tris == NULL || h_s == NULL || h_n == NULL) {
        free(rays); free(tris); free(h_s); free(h_n);
        return false;
    }
    sulfur_vec3f ray_dir = {0};
    ok &= sulfur_vec3f_normalize(sulfur_vec3f_make(0.02f, -0.01f, 1.0f), &ray_dir) ==
          SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; i < ray_count; ++i) {
        rays[i] = (sulfur_rayf){
            .origin = {(float)(i % 32U) * 0.1f - 1.5f, (float)((i / 32U) % 32U) * 0.1f - 1.5f, -3.0f},
            .direction = ray_dir,
        };
    }
    for (uint32_t i = 0U; i < tri_count; ++i) {
        const float z = 1.0f + (float)i * 0.05f;
        const float cx = (float)(i % 16U) * 0.2f - 1.5f;
        const float cy = (float)(i / 16U) * 0.2f - 1.5f;
        tris[i] = (sulfur_trianglef){
            .v0 = {cx - 0.15f, cy - 0.15f, z},
            .v1 = {cx + 0.15f, cy - 0.15f, z},
            .v2 = {cx, cy + 0.15f, z},
        };
    }
    ok &= sulfur_ray_intersect_triangles_f32(ctx, rays, ray_count, tris, tri_count, h_s) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_ray_intersect_triangles_f32(NULL, rays, ray_count, tris, tri_count, h_n) ==
          SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < ray_count; ++i) {
        if (h_s[i].hit_count != h_n[i].hit_count ||
            h_s[i].closest_triangle != h_n[i].closest_triangle ||
            !sulfur_math_approx_equal_f32(h_s[i].t, h_n[i].t, 1.0e-4f, 1.0e-4f)) {
            fprintf(stderr, "ray mismatch i=%llu got(cnt=%u tri=%u t=%g) ref(cnt=%u tri=%u t=%g)\n",
                    (unsigned long long)i, h_s[i].hit_count, h_s[i].closest_triangle, h_s[i].t,
                    h_n[i].hit_count, h_n[i].closest_triangle, h_n[i].t);
            ok = false;
        }
    }
    free(rays); free(tris); free(h_s); free(h_n);

    sulfur_random_walk_stats ws_s = {0};
    sulfur_random_walk_stats ws_n = {0};
    ok &= sulfur_random_walk_2d_f64(ctx, 2000U, 256U, 1337ULL, &ws_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_random_walk_2d_f64(NULL, 2000U, 256U, 1337ULL, &ws_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_math_approx_equal_f64(ws_s.mean_displacement, ws_n.mean_displacement,
                                       1.0e-9, 1.0e-9) &&
          sulfur_math_approx_equal_f64(ws_s.mean_squared_displacement,
                                       ws_n.mean_squared_displacement, 1.0e-9, 1.0e-9) &&
          sulfur_math_approx_equal_f64(ws_s.max_displacement, ws_n.max_displacement,
                                       1.0e-9, 1.0e-9);

    const uint32_t w = 513U;
    const uint32_t h = 509U;
    float *img = malloc((size_t)w * (size_t)h * sizeof(*img));
    float *b_s = malloc((size_t)w * (size_t)h * sizeof(*b_s));
    float *b_n = malloc((size_t)w * (size_t)h * sizeof(*b_n));
    if (img == NULL || b_s == NULL || b_n == NULL) {
        free(img); free(b_s); free(b_n);
        return false;
    }
    for (uint32_t y = 0U; y < h; ++y) {
        for (uint32_t x = 0U; x < w; ++x) {
            img[(size_t)y * w + x] = (float)(((x * 13U + y * 29U) % 97U)) / 97.0f;
        }
    }
    ok &= sulfur_convolve_gaussian_2d_f32(ctx, img, b_s, w, h, 7U, 2.5f, 2U) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_convolve_gaussian_2d_f32(NULL, img, b_n, w, h, 7U, 2.5f, 2U) ==
          SULFUR_STATUS_SUCCESS;
    diagnostics = (sulfur_math_diagnostics){0};
    ok &= sulfur_math_last_diagnostics(ctx, &diagnostics) == SULFUR_STATUS_SUCCESS;
    if (diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= diagnostics.scheduled_stages >= 2U &&
              (diagnostics.partitions >= 2U ||
               (diagnostics.device_resident && diagnostics.queue_submissions == 1U &&
                diagnostics.dispatches >= 2U)) &&
              diagnostics.retained_allocated_bytes > 0U &&
              diagnostics.elapsed_seconds >= diagnostics.compute_host_seconds;
    }
    for (size_t i = 0U; ok && i < (size_t)w * (size_t)h; ++i) {
        ok &= sulfur_math_approx_equal_f32(b_s[i], b_n[i], 1.0e-4f, 1.0e-4f);
    }
    free(img); free(b_s); free(b_n);

    const uint64_t scount = 65536U;
    uint32_t *s_s = malloc((size_t)scount * sizeof(*s_s));
    uint32_t *s_n = malloc((size_t)scount * sizeof(*s_n));
    if (s_s == NULL || s_n == NULL) {
        free(s_s); free(s_n);
        return false;
    }
    for (uint64_t i = 0U; i < scount; ++i) {
        const uint32_t v = (uint32_t)((i * 2654435761ULL) ^ (i >> 3U));
        s_s[i] = v;
        s_n[i] = v;
    }
    ok &= sulfur_sort_u32(ctx, s_s, scount) == SULFUR_STATUS_SUCCESS &&
          sulfur_sort_u32(NULL, s_n, scount) == SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < scount; ++i) {
        ok &= s_s[i] == s_n[i];
    }
    free(s_s); free(s_n);
    return ok;
}

static bool test_scheduled_convolution_comprehensive(sulfur_math_context *ctx)
{
    bool ok = true;
    /* Small/irregular/radii-boundary scheduled checks (0, 1, 15, 16, 17) on 515 x 511 */
    const uint32_t sw = 515U;
    const uint32_t sh = 511U;
    const size_t sn = (size_t)sw * (size_t)sh;
    float *s_in = malloc(sn * sizeof(*s_in));
    float *s_out = malloc(sn * sizeof(*s_out));
    float *s_ref = malloc(sn * sizeof(*s_ref));
    if (s_in == NULL || s_out == NULL || s_ref == NULL) {
        free(s_in); free(s_out); free(s_ref);
        return false;
    }
    for (uint32_t y = 0U; y < sh; ++y) {
        for (uint32_t x = 0U; x < sw; ++x) {
            float val = (y < sh / 2U) ? 1.0f : -1.0f;
            if ((y % 64U) < 2U) {
                val = ((x + y) & 1U) ? 8.0f : -8.0f;
            }
            if (x == sw / 2U && y == sh / 2U) {
                val = 50.0f;
            }
            s_in[(size_t)y * sw + x] = val;
        }
    }
    const uint32_t small_radii[] = {0U, 1U, 15U, 16U, 17U};
    const bool device_unavailable = ctx->scheduler_unavailable;
    for (size_t ri = 0U; ok && ri < sizeof(small_radii) / sizeof(small_radii[0]); ++ri) {
        const uint32_t r = small_radii[ri];
        const float sigma = r == 0U ? 1.0f : (float)r / 3.0f;
        for (uint32_t passes = 1U; ok && passes <= 2U; ++passes) {
            if (sulfur_convolve_gaussian_2d_f32(ctx, s_in, s_out, sw, sh, r, sigma, passes) !=
                    SULFUR_STATUS_SUCCESS ||
                sulfur_convolve_gaussian_2d_f32(NULL, s_in, s_ref, sw, sh, r, sigma, passes) !=
                    SULFUR_STATUS_SUCCESS) {
                fprintf(stderr, "small conv status failed r=%u p=%u\n", r, passes);
                ok = false;
                break;
            }
            for (size_t i = 0U; i < sn; ++i) {
                if (!sulfur_math_approx_equal_f32(s_out[i], s_ref[i], 2.0e-4f, 2.0e-4f)) {
                    fprintf(stderr, "small conv mismatch r=%u p=%u idx=%zu got=%g ref=%g\n",
                            r, passes, i, s_out[i], s_ref[i]);
                    ok = false;
                    break;
                }
            }
            if (!ok) break;
            ctx->scheduler_unavailable = true;
            ok = sulfur_convolve_gaussian_2d_f32(ctx, s_in, s_out, sw, sh, r, sigma, passes) ==
                SULFUR_STATUS_SUCCESS;
            ctx->scheduler_unavailable = device_unavailable;
            sulfur_math_diagnostics native = {0};
            ok = ok && sulfur_math_last_diagnostics(ctx, &native) == SULFUR_STATUS_SUCCESS &&
                native.path == SULFUR_MATH_EXECUTION_NATIVE && memcmp(s_out, s_ref, sn * sizeof(*s_out)) == 0;
            if (!ok) fprintf(stderr, "native conv mismatch r=%u p=%u\n", r, passes);
        }
    }
    free(s_in); free(s_out); free(s_ref);
    if (!ok) {
        return false;
    }

    /*
     * 3001 x 3005 FP32 = ~36.1 MiB (> 32 MiB per-binding scheduler buffer cap),
     * forcing >= 2 scheduled partitions per pass on irregular non-square dims.
     */
    const uint32_t wf = 3001U;
    const uint32_t hf = 3005U;
    const size_t nf = (size_t)wf * (size_t)hf;
    float *in_f = malloc(nf * sizeof(*in_f));
    float *in_orig = malloc(nf * sizeof(*in_orig));
    float *out_f = malloc(nf * sizeof(*out_f));
    float *ref_f = malloc(nf * sizeof(*ref_f));
    if (in_f == NULL || in_orig == NULL || out_f == NULL || ref_f == NULL) {
        free(in_f); free(in_orig); free(out_f); free(ref_f);
        return false;
    }
    for (uint32_t y = 0U; y < hf; ++y) {
        for (uint32_t x = 0U; x < wf; ++x) {
            float val = (y < hf / 2U) ? 1.0f : -1.0f;
            if ((y % 256U) < 4U) {
                val = ((x + y) & 1U) ? 8.0f : -8.0f;
            } else {
                val += 0.25f * ((float)x / (float)wf);
            }
            if (x == wf / 2U && (y == hf / 2U || y == hf / 2U - 1U)) {
                val = 50.0f;
            }
            in_f[(size_t)y * wf + x] = val;
        }
    }
    memcpy(in_orig, in_f, nf * sizeof(*in_f));

    /* Test fused r=15 for 1, 2, 3 passes (distinct + in-place) and non-fused r=17 (2 passes) */
    const uint32_t mp_cases[][2] = {{15U, 1U}, {15U, 2U}, {15U, 3U}, {16U, 2U}, {17U, 2U}};
    for (size_t ci = 0U; ok && ci < sizeof(mp_cases) / sizeof(mp_cases[0]); ++ci) {
        const uint32_t r = mp_cases[ci][0];
        const uint32_t passes = mp_cases[ci][1];
        const float sigma = (float)r / 3.0f;
        if (sulfur_convolve_gaussian_2d_f32(ctx, in_f, out_f, wf, hf, r, sigma, passes) !=
            SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "mp conv failed r=%u p=%u\n", r, passes);
            ok = false;
            break;
        }
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (diag.path != SULFUR_MATH_EXECUTION_SCHEDULED ||
            (!diag.device_resident && diag.partitions < (uint64_t)passes * 2U) ||
            (diag.device_resident && (diag.queue_submissions != 1U || diag.dispatches < passes))) {
            fprintf(stderr, "mp conv unexpected path r=%u p=%u path=%d parts=%llu res=%d subs=%llu\n",
                    r, passes, (int)diag.path, (unsigned long long)diag.partitions,
                    diag.device_resident, (unsigned long long)diag.queue_submissions);
            ok = false;
            break;
        }
        ok &= sulfur_convolve_gaussian_2d_f32(NULL, in_f, ref_f, wf, hf, r, sigma, passes) ==
              SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; ok && i < nf; ++i) {
            if (!sulfur_math_approx_equal_f32(out_f[i], ref_f[i], 2.0e-4f, 2.0e-4f)) {
                fprintf(stderr, "mp conv mismatch r=%u p=%u idx=%zu got=%g ref=%g\n",
                        r, passes, i, out_f[i], ref_f[i]);
                ok = false;
                break;
            }
        }
        ok &= memcmp(in_f, in_orig, nf * sizeof(*in_f)) == 0;
    }

    /* Scheduled in-place (in == out) for 1, 2, and 3 passes with multi-partition fused radius=15 */
    for (uint32_t passes = 1U; ok && passes <= 3U; ++passes) {
        memcpy(out_f, in_orig, nf * sizeof(*out_f));
        ok &= sulfur_convolve_gaussian_2d_f32(ctx, out_f, out_f, wf, hf, 15U, 5.0f, passes) ==
              SULFUR_STATUS_SUCCESS;
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (diag.path != SULFUR_MATH_EXECUTION_SCHEDULED ||
            (!diag.device_resident && diag.partitions < (uint64_t)passes * 2U) ||
            (diag.device_resident && (diag.queue_submissions != 1U || diag.dispatches < passes))) {
            fprintf(stderr, "inplace conv unexpected path p=%u path=%d parts=%llu res=%d\n",
                    passes, (int)diag.path, (unsigned long long)diag.partitions,
                    diag.device_resident);
            ok = false;
            break;
        }
        ok &= sulfur_convolve_gaussian_2d_f32(NULL, in_orig, ref_f, wf, hf, 15U, 5.0f, passes) ==
              SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; ok && i < nf; ++i) {
            if (!sulfur_math_approx_equal_f32(out_f[i], ref_f[i], 2.0e-4f, 2.0e-4f)) {
                fprintf(stderr, "inplace conv mismatch p=%u idx=%zu got=%g ref=%g\n",
                        passes, i, out_f[i], ref_f[i]);
                ok = false;
                break;
            }
        }
    }

    /* Partial overlap must be rejected even on scheduled path */
    ok &= sulfur_convolve_gaussian_2d_f32(ctx, in_f, in_f + wf, wf, hf - 1U, 15U, 5.0f, 1U) ==
          SULFUR_STATUS_INVALID_ARGUMENT;

    free(in_f); free(in_orig); free(out_f); free(ref_f);

    /* Multi-partition FP64 (2101 x 2103 * 8 = ~35.3 MiB -> >= 2 partitions per pass) */
    const uint32_t wd = 2101U;
    const uint32_t hd = 2103U;
    const size_t nd = (size_t)wd * (size_t)hd;
    double *in_d = malloc(nd * sizeof(*in_d));
    double *out_d = malloc(nd * sizeof(*out_d));
    double *ref_d = malloc(nd * sizeof(*ref_d));
    if (in_d == NULL || out_d == NULL || ref_d == NULL) {
        free(in_d); free(out_d); free(ref_d);
        return false;
    }
    for (uint32_t y = 0U; y < hd; ++y) {
        for (uint32_t x = 0U; x < wd; ++x) {
            in_d[(size_t)y * wd + x] = (y < hd / 2U) ? 2.5 : -2.5;
        }
    }
    for (uint32_t passes = 1U; ok && passes <= 2U; ++passes) {
        ok &= sulfur_convolve_gaussian_2d_f64(ctx, in_d, out_d, wd, hd, 16U, 5.0, passes) ==
              SULFUR_STATUS_SUCCESS;
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (diag.path != SULFUR_MATH_EXECUTION_SCHEDULED ||
            (!diag.device_resident && diag.partitions < (uint64_t)passes * 2U) ||
            (diag.device_resident && (diag.queue_submissions != 1U || diag.dispatches < passes))) {
            fprintf(stderr, "fp64 conv unexpected path p=%u path=%d parts=%llu res=%d\n",
                    passes, (int)diag.path, (unsigned long long)diag.partitions,
                    diag.device_resident);
            ok = false;
            break;
        }
        ok &= sulfur_convolve_gaussian_2d_f64(NULL, in_d, ref_d, wd, hd, 16U, 5.0, passes) ==
              SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; ok && i < nd; ++i) {
            if (!sulfur_math_approx_equal_f64(out_d[i], ref_d[i], 1.0e-11, 1.0e-11)) {
                fprintf(stderr, "fp64 conv mismatch p=%u idx=%zu got=%.15g ref=%.15g\n",
                        passes, i, out_d[i], ref_d[i]);
                ok = false;
                break;
            }
        }
    }
    free(in_d); free(out_d); free(ref_d);
    return ok;
}

static bool test_convolution_device_paths(void)
{
    sulfur_math_context *context = NULL;
    if (sulfur_math_context_create(&context) != SULFUR_STATUS_SUCCESS) return false;
    sulfur_scheduler_observe_native(context->policy, SULFUR_MATH_CLASS_CONVOLUTION, false, 1e6, .125, 1);
    sulfur_scheduler_observe_native(context->policy, SULFUR_MATH_CLASS_CONVOLUTION, true, 1e6, .125, 1);
    const bool ok = test_scheduled_convolution_comprehensive(context);
    sulfur_math_context_destroy(context);
    return ok;
}

static uint32_t integ_f32_key(float v)
{
    uint32_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U);
}

static uint64_t integ_f64_key(double v)
{
    uint64_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x8000000000000000ULL) != 0U ? 0xFFFFFFFFFFFFFFFFULL : 0x8000000000000000ULL);
}

static int integ_cmp_u32(const void *a, const void *b)
{
    const uint32_t va = *(const uint32_t *)a, vb = *(const uint32_t *)b;
    return (va > vb) - (va < vb);
}

static int integ_cmp_u64(const void *a, const void *b)
{
    const uint64_t va = *(const uint64_t *)a, vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static int integ_cmp_f32(const void *a, const void *b)
{
    const uint32_t ka = integ_f32_key(*(const float *)a);
    const uint32_t kb = integ_f32_key(*(const float *)b);
    return (ka > kb) - (ka < kb);
}

static int integ_cmp_f64(const void *a, const void *b)
{
    const uint64_t ka = integ_f64_key(*(const double *)a);
    const uint64_t kb = integ_f64_key(*(const double *)b);
    return (ka > kb) - (ka < kb);
}

static bool test_gpu_sorting_comprehensive(sulfur_math_context *ctx)
{
    /* Direct GPU radix tests (both 8-bit and 4-bit) so native fallback cannot hide GPU bugs */
    const uint32_t widths[2] = {8U, 4U};
    const uint64_t edge_sizes[] = {1U, 2U, 17U, 256U, 1024U, 1025U, 4097U, 65537U};

    for (size_t wi = 0U; wi < 2U; ++wi) {
        const uint32_t bits = widths[wi];
        for (size_t si = 0U; si < sizeof(edge_sizes) / sizeof(edge_sizes[0]); ++si) {
            const uint64_t n = edge_sizes[si];
            uint32_t *u32_a = malloc((size_t)n * sizeof(*u32_a));
            uint32_t *u32_r = malloc((size_t)n * sizeof(*u32_r));
            uint64_t *u64_a = malloc((size_t)n * sizeof(*u64_a));
            uint64_t *u64_r = malloc((size_t)n * sizeof(*u64_r));
            float *f32_a = malloc((size_t)n * sizeof(*f32_a));
            float *f32_r = malloc((size_t)n * sizeof(*f32_r));
            double *f64_a = malloc((size_t)n * sizeof(*f64_a));
            double *f64_r = malloc((size_t)n * sizeof(*f64_r));
            if (u32_a == NULL || u32_r == NULL || u64_a == NULL || u64_r == NULL ||
                f32_a == NULL || f32_r == NULL || f64_a == NULL || f64_r == NULL) {
                free(u32_a); free(u32_r); free(u64_a); free(u64_r);
                free(f32_a); free(f32_r); free(f64_a); free(f64_r);
                return false;
            }
            const uint32_t dist_count = (n <= 4097U) ? 8U : 3U;
            for (uint32_t dist = 0U; dist < dist_count; ++dist) {
                uint64_t rng = 0xDEADBEEFCAFEBABEULL ^ ((uint64_t)bits << 16U) ^
                               ((uint64_t)si << 8U) ^ dist;
                for (uint64_t i = 0U; i < n; ++i) {
                    rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                    uint64_t v = rng;
                    if (dist == 1U) v = i;
                    else if (dist == 2U) v = n - 1U - i;
                    else if (dist == 3U) v = (i % 128U == 0U) ? rng : i;
                    else if (dist == 4U) v = 0x5555555555555555ULL;
                    else if (dist == 5U) v = rng % 13U;
                    else if (dist == 6U) v = 0x0000000100000000ULL | (rng & 0x000000FFU);
                    else if (dist == 7U) v = (i & 1U) ? UINT64_MAX : 0ULL;

                    u32_a[i] = u32_r[i] = (uint32_t)v;
                    u64_a[i] = u64_r[i] = v;
                    float fv = (float)((int32_t)(v & 0xFFFFU) - 32768) * 0.25f;
                    double dv = (double)((int64_t)(v & 0xFFFFFU) - 524288) * 0.125;
                    if (dist == 7U && n >= 8U) {
                        const float spf[8] = {-INFINITY, -FLT_MAX, -FLT_TRUE_MIN, -0.0f,
                                              0.0f, FLT_TRUE_MIN, FLT_MAX, INFINITY};
                        const double spd[8] = {-INFINITY, -DBL_MAX, -DBL_TRUE_MIN, -0.0,
                                               0.0, DBL_TRUE_MIN, DBL_MAX, INFINITY};
                        fv = spf[(i * 3U + 1U) & 7U];
                        dv = spd[(i * 5U + 2U) & 7U];
                    }
                    f32_a[i] = f32_r[i] = fv;
                    f64_a[i] = f64_r[i] = dv;
                }
                qsort(u32_r, (size_t)n, sizeof(uint32_t), integ_cmp_u32);
                qsort(u64_r, (size_t)n, sizeof(uint64_t), integ_cmp_u64);
                qsort(f32_r, (size_t)n, sizeof(float), integ_cmp_f32);
                qsort(f64_r, (size_t)n, sizeof(double), integ_cmp_f64);

                const sulfur_status s1 = sulfur_sort_device_radix(ctx, u32_a, n, false, false, bits);
                const sulfur_status s2 = sulfur_sort_device_radix(ctx, u64_a, n, true, false, bits);
                const sulfur_status s3 = sulfur_sort_device_radix(ctx, f32_a, n, false, true, bits);
                const sulfur_status s4 = sulfur_sort_device_radix(ctx, f64_a, n, true, true, bits);
                if (s1 != SULFUR_STATUS_SUCCESS || s2 != SULFUR_STATUS_SUCCESS ||
                    s3 != SULFUR_STATUS_SUCCESS || s4 != SULFUR_STATUS_SUCCESS ||
                    memcmp(u32_a, u32_r, (size_t)n * sizeof(uint32_t)) != 0 ||
                    memcmp(u64_a, u64_r, (size_t)n * sizeof(uint64_t)) != 0 ||
                    memcmp(f32_a, f32_r, (size_t)n * sizeof(float)) != 0 ||
                    memcmp(f64_a, f64_r, (size_t)n * sizeof(double)) != 0) {
                    fprintf(stderr, "gpu radix%u mismatch n=%llu dist=%u statuses=%d,%d,%d,%d\n",
                            bits, (unsigned long long)n, dist, s1, s2, s3, s4);
                    free(u32_a); free(u32_r); free(u64_a); free(u64_r);
                    free(f32_a); free(f32_r); free(f64_a); free(f64_r);
                    return false;
                }
            }
            free(u32_a); free(u32_r); free(u64_a); free(u64_r);
            free(f32_a); free(f32_r); free(f64_a); free(f64_r);
        }

        /* GPU NaN rejection test: must return INVALID_ARGUMENT and leave caller array unmodified */
        const uint64_t nan_n = 2051U;
        float *fn = malloc((size_t)nan_n * sizeof(*fn));
        float *fn_orig = malloc((size_t)nan_n * sizeof(*fn_orig));
        double *dn = malloc((size_t)nan_n * sizeof(*dn));
        double *dn_orig = malloc((size_t)nan_n * sizeof(*dn_orig));
        if (fn == NULL || fn_orig == NULL || dn == NULL || dn_orig == NULL) {
            free(fn); free(fn_orig); free(dn); free(dn_orig);
            return false;
        }
        for (uint64_t i = 0U; i < nan_n; ++i) {
            fn[i] = (float)(nan_n - i);
            dn[i] = (double)(nan_n - i);
        }
        fn[nan_n - 2U] = NAN;
        dn[nan_n / 2U] = -NAN;
        memcpy(fn_orig, fn, (size_t)nan_n * sizeof(*fn));
        memcpy(dn_orig, dn, (size_t)nan_n * sizeof(*dn));
        const bool nan_ok =
            sulfur_sort_device_radix(ctx, fn, nan_n, false, true, bits) ==
                SULFUR_STATUS_INVALID_ARGUMENT &&
            memcmp(fn, fn_orig, (size_t)nan_n * sizeof(*fn)) == 0 &&
            sulfur_sort_device_radix(ctx, dn, nan_n, true, true, bits) ==
                SULFUR_STATUS_INVALID_ARGUMENT &&
            memcmp(dn, dn_orig, (size_t)nan_n * sizeof(*dn)) == 0;
        free(fn); free(fn_orig); free(dn); free(dn_orig);
        if (!nan_ok) {
            fprintf(stderr, "gpu radix%u NaN rejection failed\n", bits);
            return false;
        }
    }

    /* Deep 3-level hierarchical prefix scan test (> 1,048,576 histogram entries -> g0 > 1024) */
    const uint64_t big_n = 1050003U;
    uint32_t *big_u32 = malloc((size_t)big_n * sizeof(*big_u32));
    uint32_t *big_ref = malloc((size_t)big_n * sizeof(*big_ref));
    double *big_f64 = malloc((size_t)big_n * sizeof(*big_f64));
    double *big_f64_ref = malloc((size_t)big_n * sizeof(*big_f64_ref));
    if (big_u32 == NULL || big_ref == NULL || big_f64 == NULL || big_f64_ref == NULL) {
        free(big_u32); free(big_ref); free(big_f64); free(big_f64_ref);
        return false;
    }
    uint64_t rng = 0xABCDEF0123456789ULL;
    for (uint64_t i = 0U; i < big_n; ++i) {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        big_u32[i] = big_ref[i] = (uint32_t)(rng >> 16U);
        const double dv = (i == 100U) ? -0.0 : ((i == 101U) ? 0.0 :
            ((double)((int64_t)(rng >> 32U)) * 1.0e-5));
        big_f64[i] = big_f64_ref[i] = dv;
    }
    const sulfur_status st_u32 = sulfur_sort_u32(ctx, big_u32, big_n);
    sulfur_math_diagnostics mdiag = {0};
    sulfur_sort_diagnostics sdiag = {0};
    const bool u32_diag_ok =
        st_u32 == SULFUR_STATUS_SUCCESS &&
        sulfur_math_last_diagnostics(ctx, &mdiag) == SULFUR_STATUS_SUCCESS &&
        sulfur_math_last_sort_diagnostics(ctx, &sdiag) == SULFUR_STATUS_SUCCESS &&
        mdiag.path == SULFUR_MATH_EXECUTION_SCHEDULED &&
        mdiag.queue_submissions == 1U &&
        mdiag.device_resident &&
        sdiag.submissions == 1U &&
        strncmp(sdiag.algorithm, "gpu-radix", 9U) == 0 &&
        sdiag.has_histogram_time && sdiag.has_prefix_time && sdiag.has_scatter_time &&
        sdiag.dispatches >= 20U;

    const sulfur_status st_f64 = sulfur_sort_f64(ctx, big_f64, big_n);
    sulfur_sort_diagnostics sdiag64 = {0};
    const bool f64_diag_ok =
        st_f64 == SULFUR_STATUS_SUCCESS &&
        sulfur_math_last_sort_diagnostics(ctx, &sdiag64) == SULFUR_STATUS_SUCCESS &&
        strncmp(sdiag64.algorithm, "gpu-radix", 9U) == 0 &&
        sdiag64.radix_passes >= 8U;

    const bool ref_ok =
        sulfur_sort_u32(NULL, big_ref, big_n) == SULFUR_STATUS_SUCCESS &&
        sulfur_sort_f64(NULL, big_f64_ref, big_n) == SULFUR_STATUS_SUCCESS &&
        memcmp(big_u32, big_ref, (size_t)big_n * sizeof(uint32_t)) == 0 &&
        memcmp(big_f64, big_f64_ref, (size_t)big_n * sizeof(double)) == 0;

    free(big_u32); free(big_ref); free(big_f64); free(big_f64_ref);
    if (!u32_diag_ok || !f64_diag_ok || !ref_ok) {
        fprintf(stderr, "large scheduled sort failed u32_diag=%d f64_diag=%d ref=%d\n",
                u32_diag_ok, f64_diag_ok, ref_ok);
        return false;
    }
    return true;
}

static bool test_assignment_c_residency_and_acceleration(sulfur_math_context *ctx)
{
    bool ok = true;

    /* 1. Multi-step resident batched gravity + heterogeneous multi-device gravity */
    const uint64_t bodies = 256U;
    sulfur_vec3f *p_res = malloc((size_t)bodies * sizeof(*p_res));
    sulfur_vec3f *v_res = malloc((size_t)bodies * sizeof(*v_res));
    sulfur_vec3f *p_het = malloc((size_t)bodies * sizeof(*p_het));
    sulfur_vec3f *v_het = malloc((size_t)bodies * sizeof(*v_het));
    sulfur_vec3f *p_ref = malloc((size_t)bodies * sizeof(*p_ref));
    sulfur_vec3f *v_ref = malloc((size_t)bodies * sizeof(*v_ref));
    float *masses = malloc((size_t)bodies * sizeof(*masses));
    if (p_res == NULL || v_res == NULL || p_het == NULL || v_het == NULL ||
        p_ref == NULL || v_ref == NULL || masses == NULL) {
        free(p_res); free(v_res); free(p_het); free(v_het);
        free(p_ref); free(v_ref); free(masses);
        return false;
    }
    for (uint64_t i = 0U; i < bodies; ++i) {
        const sulfur_vec3f pos = sulfur_vec3f_make((float)(i % 16U) * 0.25f - 2.0f,
                                                   (float)((i / 16U) % 16U) * 0.25f - 2.0f,
                                                   (float)(i % 7U) * 0.3f - 1.0f);
        const sulfur_vec3f vel = sulfur_vec3f_make(0.02f, -0.01f, 0.015f);
        p_res[i] = p_het[i] = p_ref[i] = pos;
        v_res[i] = v_het[i] = v_ref[i] = vel;
        masses[i] = 1.0f + (float)(i % 5U) * 0.5f;
    }
    ok &= sulfur_nbody_step_f32(ctx, bodies, p_res, v_res, masses, 1.0f, 0.1f, 0.01f, 5U) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_nbody_step_f32(NULL, bodies, p_ref, v_ref, masses, 1.0f, 0.1f, 0.01f, 5U) ==
          SULFUR_STATUS_SUCCESS;
    sulfur_math_diagnostics diag = {0};
    ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
    if (diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= diag.device_resident && diag.queue_submissions == 1U && diag.dispatches == 5U &&
              diag.memory_barriers >= 4U;
    }
    for (uint64_t i = 0U; ok && i < bodies; ++i) {
        ok &= sulfur_vec3f_approx_equal(p_res[i], p_ref[i], 1.0e-3f, 1.0e-3f) &&
              sulfur_vec3f_approx_equal(v_res[i], v_ref[i], 1.0e-3f, 1.0e-3f);
    }
    if (!ok) {
        fprintf(stderr, "resident batched gravity failed\n");
    }
    /* Explicit multi-device heterogeneous execution */
    const sulfur_status het_stat = sulfur_nbody_step_heterogeneous(
        ctx, false, bodies, p_het, v_het, masses, 1.0, 0.1, 0.01, 5U);
    ok &= het_stat == SULFUR_STATUS_SUCCESS;
    diag = (sulfur_math_diagnostics){0};
    ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
    if (ok && diag.discovered_devices >= 2U) {
        ok &= diag.participating_devices >= 2U && diag.cross_device_bytes > 0U;
    }
    for (uint64_t i = 0U; ok && i < bodies; ++i) {
        ok &= sulfur_vec3f_approx_equal(p_het[i], p_ref[i], 1.0e-3f, 1.0e-3f) &&
              sulfur_vec3f_approx_equal(v_het[i], v_ref[i], 1.0e-3f, 1.0e-3f);
    }
    free(p_res); free(v_res); free(p_het); free(v_het);
    free(p_ref); free(v_ref); free(masses);
    if (!ok) {
        fprintf(stderr, "heterogeneous gravity failed\n");
        return false;
    }

    /* 2. Multi-K-tile device-resident GEMM accumulation (FP32 and FP64) */
    for (int prec = 0; prec < 2 && ok; ++prec) {
        const sulfur_math_type mt = prec == 0 ? SULFUR_MATH_F32 : SULFUR_MATH_F64;
        sulfur_matrix a = {0}, b = {0}, c_tile = {0}, c_ref = {0};
        ok &= sulfur_matrix_create(144U, 192U, mt, &a) == SULFUR_STATUS_SUCCESS &&
              sulfur_matrix_create(192U, 160U, mt, &b) == SULFUR_STATUS_SUCCESS &&
              sulfur_matrix_create(144U, 160U, mt, &c_tile) == SULFUR_STATUS_SUCCESS &&
              sulfur_matrix_create(144U, 160U, mt, &c_ref) == SULFUR_STATUS_SUCCESS;
        if (ok) {
            if (prec == 0) {
                float *fa = a.data, *fb = b.data;
                for (uint64_t i = 0U; i < a.rows * a.cols; ++i) fa[i] = (float)((int)(i % 17U) - 8) * 0.125f;
                for (uint64_t i = 0U; i < b.rows * b.cols; ++i) fb[i] = (float)((int)((i * 3U) % 19U) - 9) * 0.125f;
            } else {
                double *da = a.data, *db = b.data;
                for (uint64_t i = 0U; i < a.rows * a.cols; ++i) da[i] = (double)((int)(i % 17U) - 8) * 0.125;
                for (uint64_t i = 0U; i < b.rows * b.cols; ++i) db[i] = (double)((int)((i * 3U) % 19U) - 9) * 0.125;
            }
            ok &= sulfur_matrix_multiply_tiled_resident(ctx, &a, &b, &c_tile, 64U) ==
                  SULFUR_STATUS_SUCCESS &&
                  sulfur_matrix_multiply(NULL, &a, &b, &c_ref) == SULFUR_STATUS_SUCCESS;
            diag = (sulfur_math_diagnostics){0};
            ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS &&
                  diag.device_resident && strcmp(diag.variant, "tiled-resident-gemm") == 0 &&
                  diag.dispatches >= 27U;
            if (prec == 0) {
                const float *got = c_tile.data, *ref = c_ref.data;
                for (uint64_t i = 0U; ok && i < c_tile.rows * c_tile.cols; ++i) {
                    ok &= sulfur_math_approx_equal_f32(got[i], ref[i], 1.0e-3f, 1.0e-3f);
                }
            } else {
                const double *got = c_tile.data, *ref = c_ref.data;
                for (uint64_t i = 0U; ok && i < c_tile.rows * c_tile.cols; ++i) {
                    ok &= sulfur_math_approx_equal_f64(got[i], ref[i], 1.0e-10, 1.0e-10);
                }
            }
        }
        sulfur_matrix_destroy(&a); sulfur_matrix_destroy(&b);
        sulfur_matrix_destroy(&c_tile); sulfur_matrix_destroy(&c_ref);
    }
    if (!ok) {
        fprintf(stderr, "tiled resident GEMM failed\n");
        return false;
    }

    /* 3. Subgroup-accelerated reduction, dot product, and integration verification */
    const uint64_t rn = 1048576U;
    double *rx = malloc((size_t)rn * sizeof(*rx));
    double *ry = malloc((size_t)rn * sizeof(*ry));
    if (rx == NULL || ry == NULL) {
        free(rx); free(ry);
        return false;
    }
    for (uint64_t i = 0U; i < rn; ++i) {
        rx[i] = 1.0 + (double)(i % 97U) * 1.0e-3;
        ry[i] = 0.5 - (double)(i % 53U) * 1.0e-3;
    }
    double sum_s = 0.0, sum_n = 0.0, dot_s = 0.0, dot_n = 0.0, pi_s = 0.0, pi_n = 0.0;
    ok &= sulfur_reduce_sum_f64(ctx, rx, rn, &sum_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_sum_f64(NULL, rx, rn, &sum_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_math_approx_equal_f64(sum_s, sum_n, 1.0e-9, 1.0e-9);
    diag = (sulfur_math_diagnostics){0};
    ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
    if (ok && diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= strncmp(diag.variant, "subgroup-", 9U) == 0;
    }
    ok &= sulfur_reduce_dot_f64(ctx, rx, ry, rn, &dot_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_dot_f64(NULL, rx, ry, rn, &dot_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_math_approx_equal_f64(dot_s, dot_n, 1.0e-9, 1.0e-9);
    ok &= sulfur_reduce_integrate_midpoint_f64(ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL,
                                               0.0, 1.0, 4000000U, &pi_s) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_integrate_midpoint_f64(NULL, SULFUR_MATH_INTEGRAND_PI_RATIONAL,
                                               0.0, 1.0, 4000000U, &pi_n) == SULFUR_STATUS_SUCCESS &&
          sulfur_math_approx_equal_f64(pi_s, pi_n, 1.0e-11, 1.0e-11);
    free(rx); free(ry);
    if (!ok) {
        fprintf(stderr, "subgroup reduction/dot/integrate failed\n");
        return false;
    }

    /* 4. Hardware VK_KHR_ray_query FP32 all-hits equivalence + FP64 exclusion */
    const uint64_t rq_rays = 1024U;
    const uint32_t rq_tris = 256U;
    sulfur_rayf *rf = malloc((size_t)rq_rays * sizeof(*rf));
    sulfur_trianglef *tf = malloc((size_t)rq_tris * sizeof(*tf));
    sulfur_ray_hitf *hf_rq = malloc((size_t)rq_rays * sizeof(*hf_rq));
    sulfur_ray_hitf *hf_ref = malloc((size_t)rq_rays * sizeof(*hf_ref));
    sulfur_rayd *rd = malloc((size_t)rq_rays * sizeof(*rd));
    sulfur_triangled *td = malloc((size_t)rq_tris * sizeof(*td));
    sulfur_ray_hitd *hd_s = malloc((size_t)rq_rays * sizeof(*hd_s));
    sulfur_ray_hitd *hd_ref = malloc((size_t)rq_rays * sizeof(*hd_ref));
    if (rf == NULL || tf == NULL || hf_rq == NULL || hf_ref == NULL ||
        rd == NULL || td == NULL || hd_s == NULL || hd_ref == NULL) {
        free(rf); free(tf); free(hf_rq); free(hf_ref);
        free(rd); free(td); free(hd_s); free(hd_ref);
        return false;
    }
    uint64_t rng = 0x517CC1B727220A95ULL;
    for (uint64_t i = 0U; i < rq_rays; ++i) {
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        const double ox = ((double)(rng >> 32U) / 4294967296.0) * 2.0 - 1.0;
        rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
        const double oy = ((double)(rng >> 32U) / 4294967296.0) * 2.0 - 1.0;
        sulfur_vec3f dirf = {0};
        sulfur_vec3d dird = {0};
        (void)sulfur_vec3f_normalize(sulfur_vec3f_make(0.031f, -0.017f, 1.0f), &dirf);
        (void)sulfur_vec3d_normalize(sulfur_vec3d_make(0.031, -0.017, 1.0), &dird);
        rf[i] = (sulfur_rayf){.origin = {(float)ox, (float)oy, -3.0f}, .direction = dirf};
        rd[i] = (sulfur_rayd){.origin = {ox, oy, -3.0}, .direction = dird};
    }
    for (uint32_t i = 0U; i < rq_tris; ++i) {
        const double z = 1.0 + (double)i * 0.03;
        const double cx = ((double)(i % 8U) - 3.5) * 0.25 + 0.013;
        const double cy = ((double)((i / 8U) % 8U) - 3.5) * 0.25 - 0.011;
        tf[i] = (sulfur_trianglef){
            .v0 = {(float)(cx - 0.35), (float)(cy - 0.30), (float)z},
            .v1 = {(float)(cx + 0.35), (float)(cy - 0.30), (float)z},
            .v2 = {(float)cx, (float)(cy + 0.35), (float)z},
        };
        td[i] = (sulfur_triangled){
            .v0 = {cx - 0.35, cy - 0.30, z},
            .v1 = {cx + 0.35, cy - 0.30, z},
            .v2 = {cx, cy + 0.35, z},
        };
    }
    const sulfur_status rq_stat =
        sulfur_ray_intersect_triangles_f32_ray_query(ctx, rf, rq_rays, tf, rq_tris, hf_rq);
    ok &= sulfur_ray_intersect_triangles_f32(NULL, rf, rq_rays, tf, rq_tris, hf_ref) ==
          SULFUR_STATUS_SUCCESS;
    if (rq_stat == SULFUR_STATUS_SUCCESS) {
        diag = (sulfur_math_diagnostics){0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS &&
              strcmp(diag.variant, "ray-query-bvh-fp32") == 0 &&
              diag.queue_submissions == 1U && diag.memory_barriers == 3U;
        uint32_t multi_hit_rays = 0U;
        for (uint64_t i = 0U; ok && i < rq_rays; ++i) {
            if (hf_ref[i].hit_count >= 2U) {
                ++multi_hit_rays;
            }
            if (hf_rq[i].hit_count != hf_ref[i].hit_count ||
                hf_rq[i].closest_triangle != hf_ref[i].closest_triangle ||
                !sulfur_math_approx_equal_f32(hf_rq[i].t, hf_ref[i].t, 1.0e-4f, 1.0e-4f) ||
                !sulfur_math_approx_equal_f32(hf_rq[i].u, hf_ref[i].u, 1.0e-4f, 1.0e-4f) ||
                !sulfur_math_approx_equal_f32(hf_rq[i].v, hf_ref[i].v, 1.0e-4f, 1.0e-4f)) {
                fprintf(stderr, "ray_query mismatch i=%llu got(c=%u tri=%u t=%g u=%g v=%g) ref(c=%u tri=%u t=%g u=%g v=%g)\n",
                        (unsigned long long)i, hf_rq[i].hit_count, hf_rq[i].closest_triangle,
                        hf_rq[i].t, hf_rq[i].u, hf_rq[i].v,
                        hf_ref[i].hit_count, hf_ref[i].closest_triangle,
                        hf_ref[i].t, hf_ref[i].u, hf_ref[i].v);
                ok = false;
            }
        }
        ok &= multi_hit_rays > 50U;
    } else if (rq_stat != SULFUR_STATUS_UNSUPPORTED) {
        ok = false;
    }
    /* FP64 must never use ray_query */
    ok &= sulfur_ray_intersect_triangles_f64(ctx, rd, rq_rays, td, rq_tris, hd_s) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_ray_intersect_triangles_f64(NULL, rd, rq_rays, td, rq_tris, hd_ref) ==
          SULFUR_STATUS_SUCCESS;
    diag = (sulfur_math_diagnostics){0};
    ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
    if (ok && diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= strcmp(diag.variant, "compute-ray-tri-fp64") == 0 &&
              diag.exclusion_reason[0] != '\0';
    }
    for (uint64_t i = 0U; ok && i < rq_rays; ++i) {
        ok &= hd_s[i].hit_count == hd_ref[i].hit_count &&
              hd_s[i].closest_triangle == hd_ref[i].closest_triangle &&
              sulfur_math_approx_equal_f64(hd_s[i].t, hd_ref[i].t, 1.0e-9, 1.0e-9);
    }
    free(rf); free(tf); free(hf_rq); free(hf_ref);
    free(rd); free(td); free(hd_s); free(hd_ref);
    if (!ok) {
        fprintf(stderr, "ray_query equivalence or FP64 exclusion failed\n");
        return false;
    }
    return true;
}

static bool test_stabilization_regressions(sulfur_math_context *ctx)
{
    bool ok = true;

    /* 1. Adversarial ray-query Moller-Trumbore equivalence:
     *    shared edges, exact vertices, coincident triangles, near-parallel rays,
     *    degenerate triangles, and extreme distances (t > 1e30). */
    const sulfur_trianglef adv_tris[6] = {
        /* 0 & 1: share diagonal edge from (1,0,1) to (0,1,1) */
        {.v0 = {0.0f, 0.0f, 1.0f}, .v1 = {1.0f, 0.0f, 1.0f}, .v2 = {0.0f, 1.0f, 1.0f}},
        {.v0 = {1.0f, 0.0f, 1.0f}, .v1 = {1.0f, 1.0f, 1.0f}, .v2 = {0.0f, 1.0f, 1.0f}},
        /* 2 & 3: coincident identical triangles at z=2 (lower index 2 must win deterministically) */
        {.v0 = {2.0f, 0.0f, 2.0f}, .v1 = {3.0f, 0.0f, 2.0f}, .v2 = {2.0f, 1.0f, 2.0f}},
        {.v0 = {2.0f, 0.0f, 2.0f}, .v1 = {3.0f, 0.0f, 2.0f}, .v2 = {2.0f, 1.0f, 2.0f}},
        /* 4: degenerate collinear triangle */
        {.v0 = {5.0f, 5.0f, 1.0f}, .v1 = {6.0f, 5.0f, 1.0f}, .v2 = {7.0f, 5.0f, 1.0f}},
        /* 5: zero-area collapsed triangle */
        {.v0 = {-2.0f, -2.0f, 1.0f}, .v1 = {-2.0f, -2.0f, 1.0f}, .v2 = {-2.0f, -2.0f, 1.0f}},
    };
    const sulfur_rayf adv_rays[8] = {
        /* 0: exact shared diagonal midpoint (0.5, 0.5, 1.0) -> hits tris 0 & 1 */
        {.origin = {0.5f, 0.5f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
        /* 1: exact vertex v0 = (0, 0, 1) -> hits tri 0 */
        {.origin = {0.0f, 0.0f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
        /* 2: exact shared vertex (1, 0, 1) -> hits tris 0 & 1 */
        {.origin = {1.0f, 0.0f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
        /* 3: exact shared vertex (0, 1, 1) -> hits tris 0 & 1 */
        {.origin = {0.0f, 1.0f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
        /* 4: coincident triangles interior -> hit_count == 2, closest == 2 */
        {.origin = {2.25f, 0.25f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
        /* 5: near-parallel ray with |det| = 5e-7 <= 1e-6 -> MUST miss */
        {.origin = {0.25f, 0.25f, 0.9999995f}, .direction = {1.0f, 0.0f, 5.0e-7f}},
        /* 6: grazing ray with |det| = 2e-5 > 1e-6 -> hits tri 0 */
        {.origin = {0.25f, 0.25f, 0.99999f}, .direction = {0.0f, 0.0f, 2.0e-5f}},
        /* 7: ray aimed directly at degenerate collinear triangle -> MUST miss */
        {.origin = {6.0f, 5.0f, 0.0f}, .direction = {0.0f, 0.0f, 1.0f}},
    };
    sulfur_ray_hitf adv_rq[8] = {0};
    sulfur_ray_hitf adv_ref[8] = {0};
    ok &= sulfur_ray_intersect_triangles_f32(NULL, adv_rays, 8U, adv_tris, 6U, adv_ref) ==
          SULFUR_STATUS_SUCCESS;
    const sulfur_status adv_rq_st =
        sulfur_ray_intersect_triangles_f32_ray_query(ctx, adv_rays, 8U, adv_tris, 6U, adv_rq);
    if (adv_rq_st == SULFUR_STATUS_SUCCESS) {
        sulfur_math_diagnostics rq_diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &rq_diag) == SULFUR_STATUS_SUCCESS &&
              rq_diag.retained_allocated_bytes > 0U && rq_diag.peak_allocated_bytes > 0U;
        for (size_t i = 0U; ok && i < 8U; ++i) {
            if (adv_rq[i].hit_count != adv_ref[i].hit_count ||
                adv_rq[i].closest_triangle != adv_ref[i].closest_triangle ||
                !sulfur_math_approx_equal_f32(adv_rq[i].t, adv_ref[i].t, 1.0e-4f, 1.0e-4f) ||
                !sulfur_math_approx_equal_f32(adv_rq[i].u, adv_ref[i].u, 1.0e-4f, 1.0e-4f) ||
                !sulfur_math_approx_equal_f32(adv_rq[i].v, adv_ref[i].v, 1.0e-4f, 1.0e-4f)) {
                fprintf(stderr, "adversarial ray_query mismatch ray=%zu got(c=%u tri=%u t=%g) ref(c=%u tri=%u t=%g)\n",
                        i, adv_rq[i].hit_count, adv_rq[i].closest_triangle, adv_rq[i].t,
                        adv_ref[i].hit_count, adv_ref[i].closest_triangle, adv_ref[i].t);
                ok = false;
            }
        }
        /* Confirm shared edge (ray 0) & coincident (ray 4) both report hit_count == 2, closest == 0/2 */
        ok &= adv_rq[0].hit_count == 2U && adv_rq[0].closest_triangle == 0U &&
              adv_rq[4].hit_count == 2U && adv_rq[4].closest_triangle == 2U &&
              adv_rq[5].hit_count == 0U && adv_rq[7].hit_count == 0U;
        sulfur_ray_query_cache_destroy(ctx);
    } else if (adv_rq_st != SULFUR_STATUS_UNSUPPORTED) {
        ok = false;
    }

    /* Extreme distance (t = 1e34 > 1e30): public API must retain ordinary compute & match CPU */
    const uint64_t ext_n = 2048U;
    sulfur_rayf *ext_rays = malloc((size_t)ext_n * sizeof(*ext_rays));
    sulfur_ray_hitf *ext_got = malloc((size_t)ext_n * sizeof(*ext_got));
    sulfur_ray_hitf *ext_ref = malloc((size_t)ext_n * sizeof(*ext_ref));
    if (ext_rays == NULL || ext_got == NULL || ext_ref == NULL) {
        free(ext_rays); free(ext_got); free(ext_ref);
        return false;
    }
    for (uint64_t i = 0U; i < ext_n; ++i) {
        ext_rays[i] = (sulfur_rayf){
            .origin = {0.25f, 0.25f, -1.0e34f},
            .direction = {0.0f, 0.0f, 1.0f},
        };
    }
    ok &= sulfur_ray_intersect_triangles_f32(ctx, ext_rays, ext_n, adv_tris, 6U, ext_got) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_ray_intersect_triangles_f32(NULL, ext_rays, ext_n, adv_tris, 6U, ext_ref) ==
          SULFUR_STATUS_SUCCESS;
    for (uint64_t i = 0U; ok && i < ext_n; ++i) {
        ok &= ext_got[i].hit_count == ext_ref[i].hit_count &&
              ext_got[i].hit_count == 1U &&
              ext_got[i].closest_triangle == ext_ref[i].closest_triangle &&
              sulfur_math_approx_equal_f32(ext_got[i].t, ext_ref[i].t, 1.0e29f, 1.0e-5f);
    }
    free(ext_rays); free(ext_got); free(ext_ref);
    if (!ok) {
        fprintf(stderr, "adversarial or extreme-distance ray intersection failed\n");
        return false;
    }

    /* 2. Constrained-capacity matrix multiplication: direct residency budget exceeded ->
     *    must automatically fall back to tiled resident GEMM instead of failing or CPU fallback. */
    sulfur_math_context *mat_ctx = NULL;
    if (sulfur_math_context_create(&mat_ctx) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    const uint64_t gm = 256U, gn = 256U, gk = 256U;
    float *ga = malloc((size_t)(gm * gk * sizeof(float)));
    float *gb = malloc((size_t)(gk * gn * sizeof(float)));
    float *gc = malloc((size_t)(gm * gn * sizeof(float)));
    float *gc_ref = malloc((size_t)(gm * gn * sizeof(float)));
    if (ga == NULL || gb == NULL || gc == NULL || gc_ref == NULL) {
        free(ga); free(gb); free(gc); free(gc_ref);
        sulfur_math_context_destroy(mat_ctx);
        return false;
    }
    for (uint64_t i = 0U; i < gm * gk; ++i) {
        ga[i] = (float)((int)(i % 13U) - 6) * 0.125f;
    }
    for (uint64_t i = 0U; i < gk * gn; ++i) {
        gb[i] = (float)((int)(i % 11U) - 5) * 0.125f;
    }
    const sulfur_matrix ma = {.rows = gm, .cols = gk, .type = SULFUR_MATH_F32, .data = ga};
    const sulfur_matrix mb = {.rows = gk, .cols = gn, .type = SULFUR_MATH_F32, .data = gb};
    sulfur_matrix mc = {.rows = gm, .cols = gn, .type = SULFUR_MATH_F32, .data = gc};
    sulfur_matrix mc_ref = {.rows = gm, .cols = gn, .type = SULFUR_MATH_F32, .data = gc_ref};
    ok &= sulfur_matrix_multiply(NULL, &ma, &mb, &mc_ref) == SULFUR_STATUS_SUCCESS;
    /* Direct 256x256 FP32 needs 768 KiB (3 * 256 KiB); cap budget to 512 KiB -> forces tiled! */
    sulfur_math_test_set_memory_budget(mat_ctx, 512ULL * 1024ULL);
    ok &= sulfur_matrix_multiply(mat_ctx, &ma, &mb, &mc) == SULFUR_STATUS_SUCCESS;
    sulfur_math_diagnostics mdiag = {0};
    ok &= sulfur_math_last_diagnostics(mat_ctx, &mdiag) == SULFUR_STATUS_SUCCESS;
    if (ok && mdiag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        ok &= strstr(mdiag.variant, "tiled-resident-gemm") != NULL && mdiag.partitions > 1U;
    }
    for (uint64_t i = 0U; ok && i < gm * gn; ++i) {
        ok &= sulfur_math_approx_equal_f32(gc[i], gc_ref[i], 1.0e-3f, 1.0e-4f);
    }
    sulfur_math_test_set_memory_budget(mat_ctx, 0U);
    sulfur_math_context_destroy(mat_ctx);
    free(ga); free(gb); free(gc); free(gc_ref);
    if (!ok) {
        fprintf(stderr, "constrained-capacity direct->tiled GEMM fallback failed\n");
        return false;
    }

    /* 3. Alternating workloads on ONE sulfur_math_context + automatic variant exploration */
    sulfur_math_context *alt_ctx = NULL;
    if (sulfur_math_context_create(&alt_ctx) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    const uint32_t cw = 256U, ch = 256U;
    float *c_in = malloc((size_t)(cw * ch * sizeof(float)));
    float *c_out = malloc((size_t)(cw * ch * sizeof(float)));
    float *c_ref = malloc((size_t)(cw * ch * sizeof(float)));
    const uint64_t sn = 131072U;
    uint32_t *s_orig = malloc((size_t)(sn * sizeof(uint32_t)));
    uint32_t *s_buf = malloc((size_t)(sn * sizeof(uint32_t)));
    if (c_in == NULL || c_out == NULL || c_ref == NULL || s_orig == NULL || s_buf == NULL) {
        free(c_in); free(c_out); free(c_ref); free(s_orig); free(s_buf);
        sulfur_math_context_destroy(alt_ctx);
        return false;
    }
    for (uint32_t i = 0U; i < cw * ch; ++i) {
        c_in[i] = (float)((i * 37U) % 251U) / 251.0f;
    }
    for (uint64_t i = 0U; i < sn; ++i) {
        s_orig[i] = (uint32_t)((i * 2654435761U) ^ (i >> 3U));
    }
    ok &= sulfur_convolve_gaussian_2d_f32(NULL, c_in, c_ref, cw, ch, 7U, 2.5f, 1U) ==
          SULFUR_STATUS_SUCCESS;
    for (uint32_t round = 0U; ok && round < 5U; ++round) {
        float pi_val = 0.0f;
        ok &= sulfur_reduce_integrate_midpoint_f32(alt_ctx, SULFUR_MATH_INTEGRAND_PI_RATIONAL,
                                                   0.0f, 1.0f, 4000000U, &pi_val) ==
              SULFUR_STATUS_SUCCESS &&
              fabsf(pi_val - 3.14159265f) < 1.0e-5f;
        ok &= sulfur_convolve_gaussian_2d_f32(alt_ctx, c_in, c_out, cw, ch, 7U, 2.5f, 1U) ==
              SULFUR_STATUS_SUCCESS;
        for (uint32_t i = 0U; ok && i < cw * ch; ++i) {
            ok &= sulfur_math_approx_equal_f32(c_out[i], c_ref[i], 1.0e-4f, 1.0e-4f);
        }
        memcpy(s_buf, s_orig, (size_t)(sn * sizeof(uint32_t)));
        ok &= sulfur_sort_u32(alt_ctx, s_buf, sn) == SULFUR_STATUS_SUCCESS;
        for (uint64_t i = 1U; ok && i < sn; ++i) {
            ok &= s_buf[i] >= s_buf[i - 1U];
        }
    }
    free(c_in); free(c_out); free(c_ref); free(s_orig); free(s_buf);
    sulfur_math_context_destroy(alt_ctx);
    if (!ok) {
        fprintf(stderr, "alternating workload variant selection regression failed\n");
        return false;
    }
    return true;
}

static bool test_ray_spheres(void)
{
    const uint64_t count = 65536U;
    sulfur_math_context *context = NULL;
    if (sulfur_math_context_create(&context) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    sulfur_rayf *rays_f = malloc((size_t)count * sizeof(*rays_f));
    sulfur_rayd *rays_d = malloc((size_t)count * sizeof(*rays_d));
    sulfur_sphere_hitf *hits_f = malloc((size_t)count * sizeof(*hits_f));
    sulfur_sphere_hitf *reference_f = malloc((size_t)count * sizeof(*reference_f));
    sulfur_sphere_hitd *hits_d = malloc((size_t)count * sizeof(*hits_d));
    sulfur_sphere_hitd *reference_d = malloc((size_t)count * sizeof(*reference_d));
    sulfur_spheref spheres_f[16] = {0};
    sulfur_sphered spheres_d[16] = {0};
    bool ok = rays_f != NULL && rays_d != NULL && hits_f != NULL &&
              reference_f != NULL && hits_d != NULL && reference_d != NULL;
    if (ok) {
        for (uint32_t j = 0U; j < 16U; ++j) {
            const float x = (float)(j % 4U) * 4.0f - 6.0f;
            const float y = (float)(j / 4U) * 4.0f - 6.0f;
            spheres_f[j] = (sulfur_spheref){.center = {x, y, 10.0f}, .radius = 1.0f};
            spheres_d[j] = (sulfur_sphered){.center = {x, y, 10.0}, .radius = 1.0};
        }
        for (uint64_t i = 0U; i < count; ++i) {
            const uint32_t j = (uint32_t)(i % 16U);
            const float x = i % 3U == 0U ? spheres_f[j].center.x :
                            i % 3U == 1U ? 100.0f : spheres_f[j].center.x + 0.5f;
            const float y = spheres_f[j].center.y;
            rays_f[i] = (sulfur_rayf){.origin = {x, y, -5.0f},
                                     .direction = {0.0f, 0.0f, 1.0f}};
            rays_d[i] = (sulfur_rayd){.origin = {x, y, -5.0},
                                     .direction = {0.0, 0.0, 1.0}};
        }
        ok = sulfur_ray_intersect_spheres_f32(context, rays_f, count, spheres_f, 16U,
                                              hits_f) == SULFUR_STATUS_SUCCESS &&
             sulfur_ray_intersect_spheres_f32(NULL, rays_f, count, spheres_f, 16U,
                                              reference_f) == SULFUR_STATUS_SUCCESS &&
             sulfur_ray_intersect_spheres_f64(context, rays_d, count, spheres_d, 16U,
                                              hits_d) == SULFUR_STATUS_SUCCESS &&
             sulfur_ray_intersect_spheres_f64(NULL, rays_d, count, spheres_d, 16U,
                                              reference_d) == SULFUR_STATUS_SUCCESS;
        for (uint64_t i = 0U; ok && i < count; ++i) {
            ok = hits_f[i].hit_count == reference_f[i].hit_count &&
                 hits_f[i].closest_sphere == reference_f[i].closest_sphere &&
                 hits_d[i].hit_count == reference_d[i].hit_count &&
                 hits_d[i].closest_sphere == reference_d[i].closest_sphere &&
                 sulfur_math_approx_equal_f32(hits_f[i].t, reference_f[i].t,
                                               1.0e-4f, 1.0e-5f) &&
                 sulfur_math_approx_equal_f64(hits_d[i].t, reference_d[i].t,
                                               1.0e-9, 1.0e-9);
        }
    }
    free(rays_f); free(rays_d); free(hits_f); free(reference_f);
    free(hits_d); free(reference_d);
    sulfur_math_context_destroy(context);
    return ok;
}

static bool test_nearest_neighbors(void)
{
    const uint32_t point_count = 512U;
    const uint64_t query_count = 4097U;
    sulfur_math_context *context = NULL;
    if (sulfur_math_context_create(&context) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    sulfur_vec3f *points_f = malloc(point_count * sizeof(*points_f));
    sulfur_vec3d *points_d = malloc(point_count * sizeof(*points_d));
    sulfur_vec3f *queries_f = malloc((size_t)query_count * sizeof(*queries_f));
    sulfur_vec3d *queries_d = malloc((size_t)query_count * sizeof(*queries_d));
    sulfur_nearest_hitf *hits_f = malloc((size_t)query_count * sizeof(*hits_f));
    sulfur_nearest_hitf *reference_f = malloc((size_t)query_count * sizeof(*reference_f));
    sulfur_nearest_hitd *hits_d = malloc((size_t)query_count * sizeof(*hits_d));
    sulfur_nearest_hitd *reference_d = malloc((size_t)query_count * sizeof(*reference_d));
    bool ok = points_f != NULL && points_d != NULL && queries_f != NULL &&
              queries_d != NULL && hits_f != NULL && reference_f != NULL &&
              hits_d != NULL && reference_d != NULL;
    if (ok) {
        for (uint32_t i = 0U; i < point_count; ++i) {
            const float x = (float)(i % 32U) * 2.0f;
            const float y = (float)(i / 32U) * 2.0f;
            points_f[i] = (sulfur_vec3f){x, y, 0.0f};
            points_d[i] = (sulfur_vec3d){x, y, 0.0};
        }
        for (uint64_t i = 0U; i < query_count; ++i) {
            const float x = (float)(i % 64U) + 0.25f;
            const float y = (float)((i / 64U) % 64U) + 0.125f;
            queries_f[i] = (sulfur_vec3f){x, y, 0.0f};
            queries_d[i] = (sulfur_vec3d){x, y, 0.0};
        }
        ok = sulfur_nearest_neighbors_f32(context, points_f, point_count, queries_f,
                                           query_count, hits_f) == SULFUR_STATUS_SUCCESS &&
             sulfur_nearest_neighbors_f32(NULL, points_f, point_count, queries_f,
                                           query_count, reference_f) == SULFUR_STATUS_SUCCESS &&
             sulfur_nearest_neighbors_f64(context, points_d, point_count, queries_d,
                                           query_count, hits_d) == SULFUR_STATUS_SUCCESS &&
             sulfur_nearest_neighbors_f64(NULL, points_d, point_count, queries_d,
                                           query_count, reference_d) == SULFUR_STATUS_SUCCESS;
        for (uint64_t i = 0U; ok && i < query_count; ++i) {
            ok = hits_f[i].point_index == reference_f[i].point_index &&
                 hits_d[i].point_index == reference_d[i].point_index &&
                 sulfur_math_approx_equal_f32(hits_f[i].distance, reference_f[i].distance,
                                               1.0e-4f, 1.0e-5f) &&
                 sulfur_math_approx_equal_f64(hits_d[i].distance, reference_d[i].distance,
                                               1.0e-9, 1.0e-9);
        }
    }
    free(points_f); free(points_d); free(queries_f); free(queries_d);
    free(hits_f); free(reference_f); free(hits_d); free(reference_d);
    sulfur_math_context_destroy(context);
    return ok;
}

static bool test_mandelbrot(void)
{
    const uint32_t width = 512U, height = 512U;
    const size_t bytes = (size_t)width * height * sizeof(uint32_t);
    sulfur_math_context *context = NULL;
    if (sulfur_math_context_create(&context) != SULFUR_STATUS_SUCCESS) return false;
    uint32_t *actual = malloc(bytes);
    uint32_t *reference = malloc(bytes);
    bool ok = actual != NULL && reference != NULL;
    if (ok) {
        ok = sulfur_mandelbrot_f32(context, width, height, -2.0f, 1.0f,
                                   -1.5f, 1.5f, 128U, actual) == SULFUR_STATUS_SUCCESS &&
             sulfur_mandelbrot_f32(NULL, width, height, -2.0f, 1.0f,
                                   -1.5f, 1.5f, 128U, reference) == SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; ok && i < (size_t)width * height; ++i) {
            ok = actual[i] == reference[i];
        }
        sulfur_math_diagnostics diagnostics = {0};
        ok &= sulfur_math_last_diagnostics(context, &diagnostics) == SULFUR_STATUS_SUCCESS;
        if (ok) ok &= diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED;
        ok &= sulfur_mandelbrot_f64(context, width, height, -2.0, 1.0,
                                    -1.5, 1.5, 128U, actual) == SULFUR_STATUS_SUCCESS &&
              sulfur_mandelbrot_f64(NULL, width, height, -2.0, 1.0,
                                    -1.5, 1.5, 128U, reference) == SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; ok && i < (size_t)width * height; ++i) {
            ok = actual[i] == reference[i];
        }
    }
    free(actual);
    free(reference);
    sulfur_math_context_destroy(context);
    return ok;
}

static bool test_execution_optimization_regressions(void)
{
    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    bool ok = true;

    /* 1. Runge-Kutta must not be poisoned by exploratory cold GPU runs. */
    const uint64_t ntraj = 16384U;
    sulfur_ode_statef *rk_in = calloc(ntraj, sizeof(*rk_in));
    sulfur_ode_statef *rk_out = calloc(ntraj, sizeof(*rk_out));
    sulfur_ode_statef *rk_ref = calloc(ntraj, sizeof(*rk_ref));
    if (rk_in == NULL || rk_out == NULL || rk_ref == NULL) {
        ok = false;
    } else {
        for (uint64_t i = 0U; i < ntraj; ++i) {
            rk_in[i] = (sulfur_ode_statef){{1.0f + (float)(i % 17U) * 0.05f, 0.5f, 0.25f, 0.0f}};
        }
        const sulfur_ode_paramsf params = {{2.0f, 0.0f, 0.0f, 0.0f}};
        ok &= sulfur_ode_rk4_f32(NULL, SULFUR_ODE_HARMONIC, rk_in, &params, rk_ref,
                                 ntraj, 0.005f, 200U) == SULFUR_STATUS_SUCCESS;
        for (uint32_t r = 0U; ok && r < 6U; ++r) {
            ok &= sulfur_ode_rk4_f32(ctx, SULFUR_ODE_HARMONIC, rk_in, &params, rk_out,
                                     ntraj, 0.005f, 200U) == SULFUR_STATUS_SUCCESS;
        }
        for (uint64_t i = 0U; ok && i < 64U; ++i) {
            for (uint32_t c = 0U; c < 2U; ++c) {
                ok &= fabsf(rk_out[i].y[c] - rk_ref[i].y[c]) < 1.0e-4f;
            }
        }
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (!ok || diag.path != SULFUR_MATH_EXECUTION_SCHEDULED) {
            fprintf(stderr, "RK4 regression failed: ok=%d path=%d var=%s reason=%s\n",
                    (int)ok, (int)diag.path, diag.variant, diag.selection_reason);
            ok = false;
        }
    }
    free(rk_in);
    free(rk_out);
    free(rk_ref);

    /* 2. Multi-step solar N-body (100 bodies x 200 steps) must consider total steps. */
    const uint64_t nb = 100U;
    sulfur_vec3f *pos = calloc(nb, sizeof(*pos));
    sulfur_vec3f *vel = calloc(nb, sizeof(*vel));
    float *mass = calloc(nb, sizeof(*mass));
    if (pos == NULL || vel == NULL || mass == NULL) {
        ok = false;
    } else {
        for (uint64_t i = 0U; i < nb; ++i) {
            pos[i] = (sulfur_vec3f){(float)i * 0.1f, (float)(i % 7U) * 0.2f, 0.0f};
            vel[i] = (sulfur_vec3f){0.0f, 0.01f, 0.0f};
            mass[i] = 1.0f;
        }
        for (uint32_t r = 0U; ok && r < 5U; ++r) {
            ok &= sulfur_nbody_step_f32(ctx, nb, pos, vel, mass, 1.0f, 0.1f, 0.001f, 200U) ==
                  SULFUR_STATUS_SUCCESS;
        }
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (!ok || diag.selection_reason[0] == '\0') {
            fprintf(stderr, "Solar regression failed: ok=%d path=%d var=%s\n",
                    (int)ok, (int)diag.path, diag.variant);
            ok = false;
        }
    }
    free(pos);
    free(vel);
    free(mass);

    /* 3. Gaussian convolution (1024x1024, radius=7) selects faster separable variant once warm. */
    const uint32_t gw = 1024U, gh = 1024U;
    float *gin = calloc((size_t)gw * gh, sizeof(float));
    float *gout = calloc((size_t)gw * gh, sizeof(float));
    if (gin == NULL || gout == NULL) {
        ok = false;
    } else {
        for (size_t i = 0U; i < (size_t)gw * gh; ++i) {
            gin[i] = (float)(i & 255U) * 0.01f;
        }
        for (uint32_t r = 0U; ok && r < 4U; ++r) {
            ok &= sulfur_convolve_gaussian_2d_f32(ctx, gin, gout, gw, gh, 7U, 2.5f, 2U) ==
                  SULFUR_STATUS_SUCCESS;
        }
        sulfur_math_diagnostics diag = {0};
        ok &= sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS;
        if (!ok || diag.path != SULFUR_MATH_EXECUTION_SCHEDULED || !diag.device_resident ||
            strncmp(diag.variant, "batched-resident-conv-", 22U) != 0) {
            fprintf(stderr, "Conv regression failed: ok=%d path=%d var=%s\n",
                    (int)ok, (int)diag.path, diag.variant);
            ok = false;
        }
    }
    free(gin);
    free(gout);

    sulfur_math_context_destroy(ctx);
    return ok;
}

int main(void)
{
    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    bool ok = test_scheduled_arrays(ctx) &&
              test_scheduled_vectors_quats_transforms(ctx) &&
              test_scheduled_gemm_and_reduction(ctx) &&
              test_scheduled_scientific_modules(ctx) &&
              test_convolution_device_paths() &&
              test_gpu_sorting_comprehensive(ctx) &&
              test_assignment_c_residency_and_acceleration(ctx) &&
              test_stabilization_regressions(ctx) &&
              test_ray_spheres() &&
              test_nearest_neighbors() &&
              test_mandelbrot() &&
              test_execution_optimization_regressions();
    sulfur_math_context_destroy(ctx);
    if (!ok) {
        fputs("Math integration test failed\n", stderr);
        return 1;
    }
    return 0;
}
