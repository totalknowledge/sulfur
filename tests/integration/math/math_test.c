#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sulfur/math.h>

/* Internal GPU radix entry point linked from //:sulfur for direct GPU stage testing */
sulfur_status sulfur_sort_device_radix(sulfur_math_context *context, void *values,
                                       uint64_t count, bool wide, bool is_float,
                                       uint32_t radix_bits);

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
        ok &= diagnostics.scheduled_stages == 2U && diagnostics.partitions >= 2U &&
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
        ok &= h_s[i].hit_count == h_n[i].hit_count &&
              h_s[i].closest_triangle == h_n[i].closest_triangle &&
              sulfur_math_approx_equal_f32(h_s[i].t, h_n[i].t, 1.0e-4f, 1.0e-4f);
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
        ok &= diagnostics.scheduled_stages == 2U && diagnostics.partitions >= 2U &&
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
            diag.partitions < (uint64_t)passes * 2U) {
            fprintf(stderr, "mp conv not multi-partition r=%u p=%u path=%d parts=%llu\n",
                    r, passes, (int)diag.path, (unsigned long long)diag.partitions);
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
            diag.partitions < (uint64_t)passes * 2U) {
            fprintf(stderr, "inplace conv not multi-partition p=%u path=%d parts=%llu\n",
                    passes, (int)diag.path, (unsigned long long)diag.partitions);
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
            diag.partitions < (uint64_t)passes * 2U) {
            fprintf(stderr, "fp64 conv not multi-partition p=%u path=%d parts=%llu\n",
                    passes, (int)diag.path, (unsigned long long)diag.partitions);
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
              test_scheduled_convolution_comprehensive(ctx) &&
              test_gpu_sorting_comprehensive(ctx);
    sulfur_math_context_destroy(ctx);
    if (!ok) {
        fputs("Math integration test failed\n", stderr);
        return 1;
    }
    return 0;
}
