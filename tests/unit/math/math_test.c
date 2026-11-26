#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <cmocka.h>

#include <sulfur/math.h>

static void test_scalar_utilities(void **state)
{
    (void)state;
    assert_true(sulfur_math_approx_equal_f64(sulfur_math_abs_f64(-3.5), 3.5, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f32(sulfur_math_clamp_f32(15.0f, 0.0f, 10.0f),
                                             10.0f, 1.0e-6f, 0.0f));
    assert_true(isnan(sulfur_math_clamp_f64(5.0, 10.0, 0.0)));
    assert_true(sulfur_math_approx_equal_f64(sulfur_math_lerp_f64(2.0, 10.0, 0.25),
                                             4.0, 1.0e-12, 0.0));
    assert_false(sulfur_math_approx_equal_f64(NAN, NAN, 1.0, 1.0));
    assert_true(sulfur_math_approx_equal_f64(INFINITY, INFINITY, 0.0, 0.0));
    assert_false(sulfur_math_approx_equal_f64(INFINITY, -INFINITY, 0.0, 0.0));
    assert_true(sulfur_math_approx_equal_f64(sulfur_math_deg_to_rad_f64(180.0),
                                             SULFUR_MATH_PI_F64, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(sulfur_math_rad_to_deg_f64(SULFUR_MATH_PI_F64),
                                             180.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(
        sulfur_math_wrap_angle_f64(1.5 * SULFUR_MATH_PI_F64),
        -0.5 * SULFUR_MATH_PI_F64, 1.0e-12, 0.0));

    int32_t a32 = 0;
    assert_int_equal(sulfur_math_abs_i32(-42, &a32), SULFUR_STATUS_SUCCESS);
    assert_int_equal(a32, 42);
    assert_int_equal(sulfur_math_abs_i32(INT32_MIN, &a32), SULFUR_STATUS_INVALID_RANGE);
    int64_t a64 = 0;
    assert_int_equal(sulfur_math_abs_i64(INT64_MIN, &a64), SULFUR_STATUS_INVALID_RANGE);
}

static void test_array_arithmetic_and_aliasing(void **state)
{
    (void)state;
    double a[4] = {1.0, -2.0, 3.0, -4.0};
    double b[4] = {5.0, 6.0, -7.0, 8.0};
    double out[4] = {0};
    assert_int_equal(sulfur_array_add_f64(NULL, a, b, out, 4U), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(out[0], 6.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(out[2], -4.0, 1.0e-12, 0.0));

    assert_int_equal(sulfur_array_abs_f64(NULL, a, a, 4U), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(a[1], 2.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(a[3], 4.0, 1.0e-12, 0.0));

    assert_int_equal(sulfur_array_add_f64(NULL, a, b, a + 1, 3U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_array_clamp_f64(NULL, a, 5.0, 1.0, out, 4U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_array_add_f64(NULL, a, b, out, 0U), SULFUR_STATUS_INVALID_ARGUMENT);

    int32_t ia[2] = {INT32_MAX, 10};
    int32_t ib[2] = {1, 0};
    int32_t io[2] = {0};
    assert_int_equal(sulfur_array_add_i32(NULL, ia, ib, io, 2U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_array_div_i32(NULL, ia, ib, io, 2U), SULFUR_STATUS_INVALID_RANGE);

    uint64_t ua[2] = {10U, 20U};
    uint64_t ub[2] = {15U, 5U};
    uint64_t uo[2] = {0};
    assert_int_equal(sulfur_array_sub_u64(NULL, ua, ub, uo, 2U), SULFUR_STATUS_INVALID_RANGE);
}

static void test_vector_operations(void **state)
{
    (void)state;
    const sulfur_vec3d a = sulfur_vec3d_make(1.0, 2.0, 3.0);
    const sulfur_vec3d b = sulfur_vec3d_make(-4.0, 5.0, -6.0);
    const sulfur_vec3d c = sulfur_vec3d_cross(a, b);
    assert_true(sulfur_math_approx_equal_f64(sulfur_vec3d_dot(c, a), 0.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(sulfur_vec3d_dot(c, b), 0.0, 1.0e-12, 0.0));

    sulfur_vec3d unit = {0};
    assert_int_equal(sulfur_vec3d_normalize(a, &unit), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(sulfur_vec3d_length(unit), 1.0, 1.0e-12, 0.0));
    assert_int_equal(sulfur_vec3d_normalize(sulfur_vec3d_make(0.0, 0.0, 0.0), &unit),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_vec3d proj = {0};
    sulfur_vec3d rej = {0};
    assert_int_equal(sulfur_vec3d_project(a, b, &proj), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_vec3d_reject(a, b, &rej), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(sulfur_vec3d_add(proj, rej), a, 1.0e-12, 1.0e-12));
    assert_true(sulfur_math_approx_equal_f64(sulfur_vec3d_dot(proj, rej), 0.0, 1.0e-12, 0.0));

    double angle = 0.0;
    assert_int_equal(sulfur_vec3d_angle(sulfur_vec3d_make(1.0, 0.0, 0.0),
                                        sulfur_vec3d_make(0.0, 1.0, 0.0), &angle),
                     SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(angle, SULFUR_MATH_PI_F64 * 0.5, 1.0e-12, 0.0));
    assert_int_equal(sulfur_vec3d_angle(sulfur_vec3d_make(0.0, 0.0, 0.0), b, &angle),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_matrix_algebra_and_solvers(void **state)
{
    (void)state;
    const sulfur_mat3d id = sulfur_mat3d_identity();
    const sulfur_mat3d m = {{
        2.0, 1.0, 0.0,
        1.0, 3.0, 1.0,
        0.0, 1.0, 4.0,
    }};
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_mul(m, id), m, 1.0e-12, 0.0));
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_transpose(sulfur_mat3d_transpose(m)),
                                          m, 1.0e-12, 0.0));
    sulfur_mat3d inv = {0};
    assert_int_equal(sulfur_mat3d_inverse(m, &inv), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_mul(m, inv), id, 1.0e-12, 1.0e-12));
    assert_true(sulfur_math_approx_equal_f64(sulfur_mat3d_determinant(m), 18.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(sulfur_mat3d_trace(m), 9.0, 1.0e-12, 0.0));

    const sulfur_mat3d singular = {{
        1.0, 2.0, 3.0,
        2.0, 4.0, 6.0,
        1.0, 1.0, 1.0,
    }};
    assert_int_equal(sulfur_mat3d_inverse(singular, &inv), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_matrix a = {0};
    sulfur_matrix b = {0};
    sulfur_matrix c = {0};
    assert_int_equal(sulfur_matrix_create(2U, 3U, SULFUR_MATH_F64, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_create(3U, 2U, SULFUR_MATH_F64, &b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_create(2U, 2U, SULFUR_MATH_F64, &c), SULFUR_STATUS_SUCCESS);
    const double av[6] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    const double bv[6] = {7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
    for (size_t i = 0U; i < 6U; ++i) {
        ((double *)a.data)[i] = av[i];
        ((double *)b.data)[i] = bv[i];
    }
    assert_int_equal(sulfur_matrix_multiply(NULL, &a, &b, &c), SULFUR_STATUS_SUCCESS);
    const double *cd = c.data;
    assert_true(sulfur_math_approx_equal_f64(cd[0], 58.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(cd[1], 64.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(cd[2], 139.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(cd[3], 154.0, 1.0e-12, 0.0));
    assert_int_equal(sulfur_matrix_multiply(NULL, &a, &c, &b), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_matrix cinv = {0};
    sulfur_matrix prod = {0};
    sulfur_matrix eye = {0};
    assert_int_equal(sulfur_matrix_create(2U, 2U, SULFUR_MATH_F64, &cinv), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_create(2U, 2U, SULFUR_MATH_F64, &prod), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_create(2U, 2U, SULFUR_MATH_F64, &eye), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_set_identity(&eye), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_inverse(&c, &cinv), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_multiply(NULL, &c, &cinv, &prod), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_matrix_approx_equal(&prod, &eye, 1.0e-10, 1.0e-10));
    double det = 0.0;
    assert_int_equal(sulfur_matrix_determinant(&c, &det), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(det, 58.0 * 154.0 - 64.0 * 139.0, 1.0e-9, 1.0e-9));
    assert_int_equal(sulfur_matrix_determinant(&a, &det), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_matrix_destroy(&a);
    sulfur_matrix_destroy(&b);
    sulfur_matrix_destroy(&c);
    sulfur_matrix_destroy(&cinv);
    sulfur_matrix_destroy(&prod);
    sulfur_matrix_destroy(&eye);
}

static void test_quaternion_and_transform_conventions(void **state)
{
    (void)state;
    sulfur_quatd q = {0};
    assert_int_equal(sulfur_quatd_from_axis_angle(sulfur_vec3d_make(0.0, 0.0, 1.0),
                                                  SULFUR_MATH_PI_F64 * 0.5, &q),
                     SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d v = sulfur_vec3d_make(2.0, 3.0, -1.5);
    sulfur_vec3d rv_q = {0};
    assert_int_equal(sulfur_quatd_rotate_vec3(q, v, &rv_q), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(sulfur_vec3d_length(rv_q), sulfur_vec3d_length(v),
                                             1.0e-12, 1.0e-12));
    sulfur_mat3d rm = {0};
    assert_int_equal(sulfur_quatd_to_mat3(q, &rm), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(rv_q, sulfur_mat3d_mul_vec(rm, v), 1.0e-12, 1.0e-12));

    sulfur_quatd scaled = sulfur_quatd_scale(q, 5.0);
    sulfur_vec3d rv_scaled = {0};
    assert_int_equal(sulfur_quatd_rotate_vec3(scaled, v, &rv_scaled), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(rv_scaled, rv_q, 1.0e-12, 1.0e-12));
    assert_int_equal(sulfur_quatd_rotate_vec3(sulfur_quatd_make(0.0, 0.0, 0.0, 0.0), v, &rv_scaled),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_quatd neg_q = sulfur_quatd_scale(q, -1.0);
    sulfur_quatd sl = {0};
    assert_int_equal(sulfur_quatd_slerp(q, neg_q, 0.5, &sl), SULFUR_STATUS_SUCCESS);
    sulfur_vec3d rv_sl = {0};
    assert_int_equal(sulfur_quatd_rotate_vec3(sl, v, &rv_sl), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(rv_sl, rv_q, 1.0e-12, 1.0e-12));

    const sulfur_mat4d t = sulfur_transform_translation_f64(sulfur_vec3d_make(5.0, -3.0, 2.0));
    const sulfur_mat4d r = sulfur_transform_rotate_z_f64(SULFUR_MATH_PI_F64 * 0.5);
    const sulfur_mat4d tr = sulfur_transform_compose_f64(t, r);
    sulfur_vec3d pt = {0};
    assert_int_equal(sulfur_transform_point_f64(tr, sulfur_vec3d_make(1.0, 0.0, 0.0), &pt),
                     SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(pt, sulfur_vec3d_make(5.0, -2.0, 2.0), 1.0e-12, 1.0e-12));
    const sulfur_vec3d dir = sulfur_transform_direction_f64(tr, sulfur_vec3d_make(1.0, 0.0, 0.0));
    assert_true(sulfur_vec3d_approx_equal(dir, sulfur_vec3d_make(0.0, 1.0, 0.0), 1.0e-12, 1.0e-12));

    sulfur_mat4d tr_inv = {0};
    assert_int_equal(sulfur_transform_inverse_f64(tr, &tr_inv), SULFUR_STATUS_SUCCESS);
    sulfur_vec3d back = {0};
    assert_int_equal(sulfur_transform_point_f64(tr_inv, pt, &back), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(back, sulfur_vec3d_make(1.0, 0.0, 0.0), 1.0e-12, 1.0e-12));
}

static void test_reductions_and_lazy_context(void **state)
{
    (void)state;
    const double vals[5] = {1.0e16, 1.0, -1.0e16, 2.0, 3.0};
    double sum = 0.0;
    assert_int_equal(sulfur_reduce_sum_f64(NULL, vals, 5U, &sum), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(sum, 6.0, 1.0e-12, 0.0));

    const double pvals[4] = {2.0, 3.0, -4.0, 0.5};
    double prod = 0.0;
    double mn = 0.0;
    double mx = 0.0;
    double mean = 0.0;
    assert_int_equal(sulfur_reduce_product_f64(NULL, pvals, 4U, &prod), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_reduce_min_f64(NULL, pvals, 4U, &mn), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_reduce_max_f64(NULL, pvals, 4U, &mx), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_reduce_mean_f64(NULL, pvals, 4U, &mean), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(prod, -12.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(mn, -4.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(mx, 3.0, 1.0e-12, 0.0));
    assert_true(sulfur_math_approx_equal_f64(mean, 0.375, 1.0e-12, 0.0));
    assert_int_equal(sulfur_reduce_sum_f64(NULL, pvals, 0U, &sum), SULFUR_STATUS_INVALID_ARGUMENT);

    const int32_t ov[2] = {INT32_MAX, 1};
    int32_t isum = 0;
    assert_int_equal(sulfur_reduce_sum_i32(NULL, ov, 2U, &isum), SULFUR_STATUS_INVALID_RANGE);

    sulfur_math_context *ctx = NULL;
    assert_int_equal(sulfur_math_context_create(&ctx), SULFUR_STATUS_SUCCESS);
    float small_a[8] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};
    float small_o[8] = {0};
    assert_int_equal(sulfur_array_scale_f32(ctx, small_a, 2.0f, small_o, 8U),
                     SULFUR_STATUS_SUCCESS);
    sulfur_math_diagnostics diag = {0};
    assert_int_equal(sulfur_math_last_diagnostics(ctx, &diag), SULFUR_STATUS_SUCCESS);
    assert_int_equal(diag.path, SULFUR_MATH_EXECUTION_NATIVE);
    assert_int_equal(diag.discovered_devices, 0U);
    sulfur_math_context_destroy(ctx);
}

static void test_scientific_math_modules(void **state)
{
    (void)state;
    double pi_d = 0.0;
    float pi_f = 0.0f;
    assert_int_equal(sulfur_reduce_integrate_midpoint_f64(
        NULL, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0, 1.0, 10000U, &pi_d), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_reduce_integrate_midpoint_f32(
        NULL, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0f, 1.0f, 10000U, &pi_f), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pi_d - SULFUR_MATH_PI_F64) < 1.0e-8);
    assert_true(fabsf(pi_f - SULFUR_MATH_PI_F32) < 1.0e-5f);
    assert_int_equal(sulfur_reduce_integrate_midpoint_f64(
        NULL, SULFUR_MATH_INTEGRAND_PI_RATIONAL, 0.0, 1.0, 0U, &pi_d),
        SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_vec3d pos[2] = {{-1.0, 0.0, 0.0}, {1.0, 0.0, 0.0}};
    sulfur_vec3d vel[2] = {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    const double mass[2] = {2.0, 2.0};
    assert_int_equal(sulfur_nbody_step_f64(NULL, 2U, pos, vel, mass, 1.0, 0.1, 0.01, 4U),
                     SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(pos[0].x + pos[1].x, 0.0, 1.0e-12, 1.0e-12));
    assert_true(sulfur_math_approx_equal_f64(vel[0].x + vel[1].x, 0.0, 1.0e-12, 1.0e-12));
    assert_true(pos[0].x > -1.0 && pos[1].x < 1.0);

    const sulfur_rayd ray = {.origin = {0.0, 0.0, -2.0}, .direction = {0.0, 0.0, 1.0}};
    const sulfur_triangled tris[2] = {
        {.v0 = {-1.0, -1.0, 3.0}, .v1 = {1.0, -1.0, 3.0}, .v2 = {0.0, 1.0, 3.0}},
        {.v0 = {-1.0, -1.0, 1.0}, .v1 = {1.0, -1.0, 1.0}, .v2 = {0.0, 1.0, 1.0}},
    };
    sulfur_ray_hitd hit = {0};
    assert_int_equal(sulfur_ray_intersect_triangles_f64(NULL, &ray, 1U, tris, 2U, &hit),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(hit.hit_count, 2U);
    assert_int_equal(hit.closest_triangle, 1U);
    assert_true(sulfur_math_approx_equal_f64(hit.t, 3.0, 1.0e-12, 1.0e-12));

    sulfur_random_walk_stats ws1 = {0};
    sulfur_random_walk_stats ws2 = {0};
    assert_int_equal(sulfur_random_walk_2d_f64(NULL, 256U, 64U, 42ULL, &ws1),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_random_walk_2d_f64(NULL, 256U, 64U, 42ULL, &ws2),
                     SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_math_approx_equal_f64(ws1.mean_squared_displacement,
                                             ws2.mean_squared_displacement, 1.0e-12, 1.0e-12));
    assert_true(ws1.mean_squared_displacement > 20.0 && ws1.mean_squared_displacement < 150.0);

    uint32_t u32_arr[6] = {9U, 1U, 5U, 1U, 0U, UINT32_MAX};
    assert_int_equal(sulfur_sort_u32(NULL, u32_arr, 6U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(u32_arr[0], 0U);
    assert_int_equal(u32_arr[1], 1U);
    assert_int_equal(u32_arr[2], 1U);
    assert_int_equal(u32_arr[5], UINT32_MAX);

    float f32_arr[5] = {3.5f, -2.0f, 0.0f, -0.0f, -100.0f};
    assert_int_equal(sulfur_sort_f32(NULL, f32_arr, 5U), SULFUR_STATUS_SUCCESS);
    assert_true(f32_arr[0] == -100.0f && f32_arr[1] == -2.0f && f32_arr[4] == 3.5f);
    float nan_arr[2] = {1.0f, NAN};
    assert_int_equal(sulfur_sort_f32(NULL, nan_arr, 2U), SULFUR_STATUS_INVALID_ARGUMENT);

    double img[16];
    double blurred[16];
    for (size_t i = 0U; i < 16U; ++i) {
        img[i] = 7.25;
    }
    assert_int_equal(sulfur_convolve_gaussian_2d_f64(NULL, img, blurred, 4U, 4U, 2U, 1.0, 1U),
                     SULFUR_STATUS_SUCCESS);
    for (size_t i = 0U; i < 16U; ++i) {
        assert_true(sulfur_math_approx_equal_f64(blurred[i], 7.25, 1.0e-12, 1.0e-12));
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_scalar_utilities),
        cmocka_unit_test(test_array_arithmetic_and_aliasing),
        cmocka_unit_test(test_vector_operations),
        cmocka_unit_test(test_matrix_algebra_and_solvers),
        cmocka_unit_test(test_quaternion_and_transform_conventions),
        cmocka_unit_test(test_reductions_and_lazy_context),
        cmocka_unit_test(test_scientific_math_modules),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
