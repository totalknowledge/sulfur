#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <sulfur/math.h>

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

    const uint32_t w = 256U;
    const uint32_t h = 256U;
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
    ok &= sulfur_convolve_gaussian_2d_f32(ctx, img, b_s, w, h, 7U, 2.5f, 1U) ==
          SULFUR_STATUS_SUCCESS &&
          sulfur_convolve_gaussian_2d_f32(NULL, img, b_n, w, h, 7U, 2.5f, 1U) ==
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

int main(void)
{
    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    bool ok = test_scheduled_arrays(ctx) &&
              test_scheduled_vectors_quats_transforms(ctx) &&
              test_scheduled_gemm_and_reduction(ctx) &&
              test_scheduled_scientific_modules(ctx);
    sulfur_math_context_destroy(ctx);
    if (!ok) {
        fputs("Math integration test failed\n", stderr);
        return 1;
    }
    return 0;
}
