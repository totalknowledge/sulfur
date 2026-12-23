#include <sulfur/math/geometry.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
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
    int64_t i64_a[2] = {INT64_MAX, INT64_MIN};
    int64_t i64_b[2] = {1, -1};
    int64_t i64_out[2] = {0};
    assert_int_equal(sulfur_array_add_i64(NULL, i64_a, i64_b, i64_out, 2U),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_array_div_i64(NULL, i64_a, i64_b, i64_out, 2U),
                     SULFUR_STATUS_INVALID_RANGE);
    uint32_t u32_a[2] = {UINT32_MAX, 20U};
    uint32_t u32_b[2] = {1U, 0U};
    uint32_t u32_out[2] = {0};
    assert_int_equal(sulfur_array_add_u32(NULL, u32_a, u32_b, u32_out, 2U),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_array_div_u32(NULL, u32_a, u32_b, u32_out, 2U),
                     SULFUR_STATUS_INVALID_RANGE);
    uint32_t overlap_u32[3] = {1U, 2U, 3U};
    assert_int_equal(sulfur_array_add_u32(NULL, overlap_u32, u32_b,
                                          overlap_u32 + 1U, 2U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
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
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_multiply(m, id), m, 1.0e-12, 0.0));
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_transpose(sulfur_mat3d_transpose(m)),
                                          m, 1.0e-12, 0.0));
    sulfur_mat3d inv = {0};
    assert_int_equal(sulfur_mat3d_inverse(m, &inv), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_mat3d_approx_equal(sulfur_mat3d_multiply(m, inv), id, 1.0e-12, 1.0e-12));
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

static void test_spatial_projections(void **state)
{
    (void)state;
    sulfur_mat4f projection;
    sulfur_vec3f point;
    assert_int_equal(sulfur_transform_perspective_f32(1.5707963f, 1.0f,
        1.0f, 11.0f, &projection), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f32(projection,
        (sulfur_vec3f){0.0f, 0.0f, -1.0f}, &point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(point.z, 0.0f, 0.0001f);
    assert_int_equal(sulfur_transform_point_f32(projection,
        (sulfur_vec3f){0.0f, 1.0f, -1.0f}, &point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(point.y, -1.0f, 0.0001f);
    assert_int_equal(sulfur_transform_point_f32(projection,
        (sulfur_vec3f){0.0f, 0.0f, -11.0f}, &point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(point.z, 1.0f, 0.0001f);
    assert_int_equal(sulfur_transform_orthographic_f32(-2.0f, 2.0f,
        -2.0f, 2.0f, 1.0f, 11.0f, &projection), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f32(projection,
        (sulfur_vec3f){2.0f, 2.0f, -11.0f}, &point), SULFUR_STATUS_SUCCESS);
    assert_float_equal(point.x, 1.0f, 0.0001f);
    assert_float_equal(point.y, -1.0f, 0.0001f);
    assert_float_equal(point.z, 1.0f, 0.0001f);
    assert_int_equal(sulfur_transform_perspective_f32(0.0f, 1.0f,
        1.0f, 11.0f, &projection), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_transform_orthographic_f32(-2.0f, 2.0f,
        -2.0f, 2.0f, 11.0f, 1.0f, &projection), SULFUR_STATUS_INVALID_ARGUMENT);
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

static void test_convolution_aliasing_and_edge_cases(void **state)
{
    (void)state;
    const uint32_t radii[] = {0U, 1U, 15U, 16U, 17U, 20U};
    const uint32_t w = 5U;
    const uint32_t h = 7U;
    const size_t n = (size_t)w * (size_t)h;
    float in_f[35];
    float out_f[35];
    float ip_f[35];
    double in_d[35];
    double out_d[35];
    double ip_d[35];
    for (size_t i = 0U; i < n; ++i) {
        in_f[i] = (i == n / 2U) ? 10.0f : ((i & 1U) ? 1.0f : -1.0f);
        in_d[i] = (double)in_f[i];
    }
    for (size_t ri = 0U; ri < sizeof(radii) / sizeof(radii[0]); ++ri) {
        const uint32_t r = radii[ri];
        const float sf = r == 0U ? 1.0f : (float)r / 3.0f;
        const double sd = r == 0U ? 1.0 : (double)r / 3.0;
        for (uint32_t passes = 1U; passes <= 3U; ++passes) {
            memcpy(ip_f, in_f, sizeof(in_f));
            memcpy(ip_d, in_d, sizeof(in_d));
            assert_int_equal(sulfur_convolve_gaussian_2d_f32(NULL, in_f, out_f, w, h, r, sf, passes),
                             SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_convolve_gaussian_2d_f32(NULL, ip_f, ip_f, w, h, r, sf, passes),
                             SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_convolve_gaussian_2d_f64(NULL, in_d, out_d, w, h, r, sd, passes),
                             SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_convolve_gaussian_2d_f64(NULL, ip_d, ip_d, w, h, r, sd, passes),
                             SULFUR_STATUS_SUCCESS);
            for (size_t i = 0U; i < n; ++i) {
                assert_true(sulfur_math_approx_equal_f32(out_f[i], ip_f[i], 1.0e-6f, 1.0e-6f));
                assert_true(sulfur_math_approx_equal_f64(out_d[i], ip_d[i], 1.0e-13, 1.0e-13));
                if (r == 0U) {
                    assert_true(sulfur_math_approx_equal_f32(out_f[i], in_f[i], 1.0e-6f, 1.0e-6f));
                    assert_true(sulfur_math_approx_equal_f64(out_d[i], in_d[i], 1.0e-13, 1.0e-13));
                }
            }
        }
    }
    float overlap_buf[64] = {0};
    double overlap_buf_d[64] = {0};
    assert_int_equal(sulfur_convolve_gaussian_2d_f32(
        NULL, overlap_buf, overlap_buf + 3, w, h, 3U, 1.0f, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_convolve_gaussian_2d_f64(
        NULL, overlap_buf_d, overlap_buf_d + 5, w, h, 3U, 1.0, 2U), SULFUR_STATUS_INVALID_ARGUMENT);
}

static uint32_t test_f32_key(float v)
{
    uint32_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U);
}

static uint64_t test_f64_key(double v)
{
    uint64_t b = 0U;
    memcpy(&b, &v, sizeof(b));
    return b ^ ((b & 0x8000000000000000ULL) != 0U ? 0xFFFFFFFFFFFFFFFFULL : 0x8000000000000000ULL);
}

static int cmp_u32_ref(const void *a, const void *b)
{
    const uint32_t va = *(const uint32_t *)a, vb = *(const uint32_t *)b;
    return (va > vb) - (va < vb);
}

static int cmp_u64_ref(const void *a, const void *b)
{
    const uint64_t va = *(const uint64_t *)a, vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static int cmp_f32_total_ref(const void *a, const void *b)
{
    const uint32_t ka = test_f32_key(*(const float *)a);
    const uint32_t kb = test_f32_key(*(const float *)b);
    return (ka > kb) - (ka < kb);
}

static int cmp_f64_total_ref(const void *a, const void *b)
{
    const uint64_t ka = test_f64_key(*(const double *)a);
    const uint64_t kb = test_f64_key(*(const double *)b);
    return (ka > kb) - (ka < kb);
}

static void test_sorting_comprehensive(void **state)
{
    (void)state;
    uint32_t dummy32 = 1U;
    uint64_t dummy64 = 1U;
    float dummyf = 1.0f;
    double dummyd = 1.0;
    assert_int_equal(sulfur_sort_u32(NULL, NULL, 4U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_u32(NULL, &dummy32, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_u64(NULL, NULL, 4U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_u64(NULL, &dummy64, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_f32(NULL, NULL, 4U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_f32(NULL, &dummyf, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_f64(NULL, NULL, 4U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sort_f64(NULL, &dummyd, 0U), SULFUR_STATUS_INVALID_ARGUMENT);

    float f_nan[5] = {5.0f, -1.0f, 3.0f, -NAN, 2.0f};
    float f_nan_copy[5];
    memcpy(f_nan_copy, f_nan, sizeof(f_nan));
    assert_int_equal(sulfur_sort_f32(NULL, f_nan, 5U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_memory_equal(f_nan, f_nan_copy, sizeof(f_nan));
    float single_nan = NAN;
    assert_int_equal(sulfur_sort_f32(NULL, &single_nan, 1U), SULFUR_STATUS_INVALID_ARGUMENT);

    double d_nan[5] = {5.0, -1.0, 3.0, NAN, 2.0};
    double d_nan_copy[5];
    memcpy(d_nan_copy, d_nan, sizeof(d_nan));
    assert_int_equal(sulfur_sort_f64(NULL, d_nan, 5U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_memory_equal(d_nan, d_nan_copy, sizeof(d_nan));
    double single_dnan = -NAN;
    assert_int_equal(sulfur_sort_f64(NULL, &single_dnan, 1U), SULFUR_STATUS_INVALID_ARGUMENT);

    float f_special[] = {
        INFINITY, 0.0f, -0.0f, -INFINITY, FLT_TRUE_MIN, -FLT_TRUE_MIN,
        FLT_MAX, -FLT_MAX, 1.0f, -1.0f, 0.0f, -0.0f,
    };
    const size_t f_sp_n = sizeof(f_special) / sizeof(f_special[0]);
    float f_special_ref[12];
    memcpy(f_special_ref, f_special, sizeof(f_special));
    qsort(f_special_ref, f_sp_n, sizeof(float), cmp_f32_total_ref);
    assert_int_equal(sulfur_sort_f32(NULL, f_special, f_sp_n), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(f_special, f_special_ref, sizeof(f_special));

    double d_special[] = {
        INFINITY, 0.0, -0.0, -INFINITY, DBL_TRUE_MIN, -DBL_TRUE_MIN,
        DBL_MAX, -DBL_MAX, 1.0, -1.0, 0.0, -0.0,
    };
    const size_t d_sp_n = sizeof(d_special) / sizeof(d_special[0]);
    double d_special_ref[12];
    memcpy(d_special_ref, d_special, sizeof(d_special));
    qsort(d_special_ref, d_sp_n, sizeof(double), cmp_f64_total_ref);
    assert_int_equal(sulfur_sort_f64(NULL, d_special, d_sp_n), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(d_special, d_special_ref, sizeof(d_special));

    uint64_t u64_edges[] = {
        UINT64_MAX, 0ULL, 0x0000000200000000ULL, 0x00000001FFFFFFFFULL,
        0x0000000100000000ULL, 0x00000000FFFFFFFFULL, 0xFFFFFFFF00000000ULL,
        0x8000000000000000ULL, 0x7FFFFFFFFFFFFFFFULL, 1ULL,
    };
    const size_t u64_en = sizeof(u64_edges) / sizeof(u64_edges[0]);
    uint64_t u64_edges_ref[10];
    memcpy(u64_edges_ref, u64_edges, sizeof(u64_edges));
    qsort(u64_edges_ref, u64_en, sizeof(uint64_t), cmp_u64_ref);
    assert_int_equal(sulfur_sort_u64(NULL, u64_edges, u64_en), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(u64_edges, u64_edges_ref, sizeof(u64_edges));

    const uint64_t sizes[] = {1U, 2U, 17U, 256U, 1024U, 1025U, 4097U};
    for (size_t si = 0U; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
        const uint64_t n = sizes[si];
        uint32_t *u32_a = malloc((size_t)n * sizeof(*u32_a));
        uint32_t *u32_r = malloc((size_t)n * sizeof(*u32_r));
        uint64_t *u64_a = malloc((size_t)n * sizeof(*u64_a));
        uint64_t *u64_r = malloc((size_t)n * sizeof(*u64_r));
        float *f32_a = malloc((size_t)n * sizeof(*f32_a));
        float *f32_r = malloc((size_t)n * sizeof(*f32_r));
        double *f64_a = malloc((size_t)n * sizeof(*f64_a));
        double *f64_r = malloc((size_t)n * sizeof(*f64_r));
        assert_non_null(u32_a); assert_non_null(u32_r);
        assert_non_null(u64_a); assert_non_null(u64_r);
        assert_non_null(f32_a); assert_non_null(f32_r);
        assert_non_null(f64_a); assert_non_null(f64_r);

        for (uint32_t dist = 0U; dist < 8U; ++dist) {
            uint64_t rng = 0x123456789ABCDEF0ULL ^ ((uint64_t)si << 8U) ^ dist;
            for (uint64_t i = 0U; i < n; ++i) {
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                uint64_t v = rng;
                if (dist == 1U) v = i;
                else if (dist == 2U) v = n - 1U - i;
                else if (dist == 3U) v = (i % 64U == 0U) ? (rng % n) : i;
                else if (dist == 4U) v = 0x4242424242424242ULL;
                else if (dist == 5U) v = rng % 7U;
                else if (dist == 6U) v = 0xAABBCC0000000000ULL | (rng & 0xFFU);
                else if (dist == 7U) v = (i & 1U) ? UINT64_MAX : 0ULL;

                u32_a[i] = u32_r[i] = (uint32_t)v;
                u64_a[i] = u64_r[i] = v;
                float fv = (float)((int32_t)(v & 0xFFFFU) - 32768) * 0.125f;
                double dv = (double)((int64_t)(v & 0xFFFFFU) - 524288) * 0.0625;
                if (dist == 7U) {
                    fv = (i & 1U) ? INFINITY : -INFINITY;
                    dv = (i & 1U) ? 0.0 : -0.0;
                }
                f32_a[i] = f32_r[i] = fv;
                f64_a[i] = f64_r[i] = dv;
            }
            qsort(u32_r, (size_t)n, sizeof(uint32_t), cmp_u32_ref);
            qsort(u64_r, (size_t)n, sizeof(uint64_t), cmp_u64_ref);
            qsort(f32_r, (size_t)n, sizeof(float), cmp_f32_total_ref);
            qsort(f64_r, (size_t)n, sizeof(double), cmp_f64_total_ref);

            assert_int_equal(sulfur_sort_u32(NULL, u32_a, n), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_sort_u64(NULL, u64_a, n), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_sort_f32(NULL, f32_a, n), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_sort_f64(NULL, f64_a, n), SULFUR_STATUS_SUCCESS);

            assert_memory_equal(u32_a, u32_r, (size_t)n * sizeof(uint32_t));
            assert_memory_equal(u64_a, u64_r, (size_t)n * sizeof(uint64_t));
            assert_memory_equal(f32_a, f32_r, (size_t)n * sizeof(float));
            assert_memory_equal(f64_a, f64_r, (size_t)n * sizeof(double));
        }
        free(u32_a); free(u32_r); free(u64_a); free(u64_r);
        free(f32_a); free(f32_r); free(f64_a); free(f64_r);
    }
}

static void test_ray_sphere_intersection(void **state)
{
    (void)state;
    const sulfur_sphered spheres[2] = {
        {.center = {0.0, 0.0, 0.0}, .radius = 1.0},
        {.center = {0.0, 0.0, 5.0}, .radius = 1.0},
    };
    const sulfur_rayd rays[4] = {
        {.origin = {0.0, 0.0, -3.0}, .direction = {0.0, 0.0, 1.0}},
        {.origin = {0.0, 0.0, 0.0}, .direction = {0.0, 0.0, 1.0}},
        {.origin = {1.0, 0.0, -3.0}, .direction = {0.0, 0.0, 1.0}},
        {.origin = {2.0, 0.0, -3.0}, .direction = {0.0, 0.0, 1.0}},
    };
    double distance = 0.0;
    assert_true(sulfur_ray_intersect_sphere_f64(rays[0], spheres[0], &distance));
    assert_true(sulfur_math_approx_equal_f64(distance, 2.0, 1.0e-12, 0.0));
    assert_true(sulfur_ray_intersect_sphere_f64(rays[1], spheres[0], &distance));
    assert_true(sulfur_math_approx_equal_f64(distance, 1.0, 1.0e-12, 0.0));
    assert_true(sulfur_ray_intersect_sphere_f64(rays[2], spheres[0], &distance));
    assert_true(sulfur_math_approx_equal_f64(distance, 3.0, 1.0e-12, 0.0));
    assert_false(sulfur_ray_intersect_sphere_f64(rays[3], spheres[0], NULL));
    sulfur_sphere_hitd hits[4] = {0};
    assert_int_equal(sulfur_ray_intersect_spheres_f64(NULL, rays, 4U, spheres, 2U, hits),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(hits[0].hit_count, 2U);
    assert_int_equal(hits[0].closest_sphere, 0U);
    assert_true(sulfur_math_approx_equal_f64(hits[0].t, 2.0, 1.0e-12, 0.0));
    assert_int_equal(hits[3].hit_count, 0U);
    assert_int_equal(hits[3].closest_sphere, UINT32_MAX);
    assert_int_equal(sulfur_ray_intersect_spheres_f64(NULL, rays, 4U, NULL, 0U, hits),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(hits[0].hit_count, 0U);
    assert_int_equal(sulfur_ray_intersect_spheres_f64(NULL, NULL, 4U, spheres, 2U, hits),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_rayf rayf = {.origin = {0.0f, 0.0f, -3.0f},
                             .direction = {0.0f, 0.0f, 1.0f}};
    const sulfur_spheref spheref = {.center = {0.0f, 0.0f, 0.0f}, .radius = 1.0f};
    float tf = 0.0f;
    assert_true(sulfur_ray_intersect_sphere_f32(rayf, spheref, &tf));
    assert_true(sulfur_math_approx_equal_f32(tf, 2.0f, 1.0e-6f, 0.0f));
}

static void test_nearest_neighbors(void **state)
{
    (void)state;
    const sulfur_vec3f points_f[3] = {{-1.0f, 0.0f, 0.0f},
                                      {1.0f, 0.0f, 0.0f},
                                      {1.0f, 0.0f, 0.0f}};
    const sulfur_vec3f queries_f[3] = {{0.0f, 0.0f, 0.0f},
                                       {2.0f, 0.0f, 0.0f},
                                       {-2.0f, 0.0f, 0.0f}};
    sulfur_nearest_hitf hits_f[3] = {0};
    assert_int_equal(sulfur_nearest_neighbors_f32(NULL, points_f, 3U, queries_f, 3U,
                                                   hits_f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(hits_f[0].point_index, 0U);
    assert_int_equal(hits_f[1].point_index, 1U);
    assert_int_equal(hits_f[2].point_index, 0U);
    for (uint32_t i = 0U; i < 3U; ++i) {
        assert_float_equal(hits_f[i].distance, 1.0f, 1.0e-6f);
    }
    const sulfur_vec3d points_d[3] = {{-1.0, 0.0, 0.0}, {1.0, 0.0, 0.0},
                                      {1.0, 0.0, 0.0}};
    const sulfur_vec3d queries_d[3] = {{0.0, 0.0, 0.0}, {2.0, 0.0, 0.0},
                                       {-2.0, 0.0, 0.0}};
    sulfur_nearest_hitd hits_d[3] = {0};
    assert_int_equal(sulfur_nearest_neighbors_f64(NULL, points_d, 3U, queries_d, 3U,
                                                   hits_d), SULFUR_STATUS_SUCCESS);
    assert_int_equal(hits_d[0].point_index, 0U);
    assert_true(sulfur_math_approx_equal_f64(hits_d[1].distance, 1.0, 1.0e-12, 0.0));
    assert_int_equal(sulfur_nearest_neighbors_f32(NULL, points_f, 0U, queries_f, 3U,
                                                   hits_f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_nearest_neighbors_f32(NULL, points_f, 3U, NULL, 3U,
                                                   hits_f), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_mandelbrot(void **state)
{
    (void)state;
    uint32_t iterations[2] = {0U, 0U};
    assert_int_equal(sulfur_mandelbrot_f32(NULL, 2U, 1U, -2.0f, 2.0f,
                                           -1.0f, 1.0f, 32U, iterations),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(iterations[0], 32U);
    assert_int_equal(iterations[1], 3U);
    assert_int_equal(sulfur_mandelbrot_f64(NULL, 2U, 1U, -2.0, 2.0,
                                           -1.0, 1.0, 32U, iterations),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(iterations[0], 32U);
    assert_int_equal(iterations[1], 3U);
    assert_int_equal(sulfur_mandelbrot_f32(NULL, 0U, 1U, -2.0f, 2.0f,
                                           -1.0f, 1.0f, 32U, iterations),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_mandelbrot_f64(NULL, 2U, 1U, 2.0, -2.0,
                                           -1.0, 1.0, 32U, iterations),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_parallel_integer_and_strategy_regressions(void **state)
{
    (void)state;
    sulfur_math_context *ctx = NULL;
    assert_int_equal(sulfur_math_context_create(&ctx), SULFUR_STATUS_SUCCESS);

    const uint64_t n = 131072U;
    int32_t *a32 = calloc(n, sizeof(int32_t));
    int32_t *b32 = calloc(n, sizeof(int32_t));
    int32_t *o32 = calloc(n, sizeof(int32_t));
    assert_non_null(a32);
    assert_non_null(b32);
    assert_non_null(o32);

    for (uint64_t i = 0U; i < n; ++i) {
        a32[i] = (int32_t)((i % 100U) + 1U);
        b32[i] = (int32_t)((i % 50U) + 1U);
    }
    for (uint32_t r = 0U; r < 4U; ++r) {
        assert_int_equal(sulfur_array_add_i32(ctx, a32, b32, o32, n), SULFUR_STATUS_SUCCESS);
    }
    for (uint64_t i = 0U; i < n; ++i) {
        assert_int_equal(o32[i], a32[i] + b32[i]);
    }

    a32[n - 17U] = INT32_MAX;
    b32[n - 17U] = 1;
    assert_int_equal(sulfur_array_add_i32(ctx, a32, b32, o32, n), SULFUR_STATUS_INVALID_RANGE);
    a32[n - 17U] = 10;
    b32[n - 17U] = 0;
    assert_int_equal(sulfur_array_div_i32(ctx, a32, b32, o32, n), SULFUR_STATUS_INVALID_RANGE);

    memset(a32, 0, n * sizeof(int32_t));
    a32[n - 100U] = INT32_MAX;
    a32[n - 99U] = 1;
    a32[n - 98U] = -1;
    int32_t sum32 = 0;
    for (uint32_t r = 0U; r < 3U; ++r) {
        assert_int_equal(sulfur_reduce_sum_i32(ctx, a32, n, &sum32), SULFUR_STATUS_INVALID_RANGE);
    }
    a32[n - 100U] = 100;
    a32[n - 99U] = 200;
    a32[n - 98U] = -50;
    for (uint32_t r = 0U; r < 4U; ++r) {
        assert_int_equal(sulfur_reduce_sum_i32(ctx, a32, n, &sum32), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sum32, 250);
    }

    sulfur_math_diagnostics diag = {0};
    assert_int_equal(sulfur_math_last_diagnostics(ctx, &diag), SULFUR_STATUS_SUCCESS);
    assert_true(diag.native_workers >= 1U);
    assert_true(diag.selection_reason[0] != '\0');

    free(a32);
    free(b32);
    free(o32);
    sulfur_math_context_destroy(ctx);
}

static void test_circle_motion_and_contacts(void **state)
{
    (void)state;
    sulfur_circle_step_configuration_f32 config = {
        .min = {0.0f, 0.0f}, .max = {20.0f, 20.0f},
        .acceleration = {0.0f, 0.0f}, .dt = 0.5f,
        .restitution = 1.0f, .substeps = 1U, .solver_iterations = 2U,
    };
    sulfur_vec2f positions[2] = {{5.0f, 5.0f}, {15.0f, 5.0f}};
    sulfur_vec2f velocities[2] = {{-10.0f, 0.0f}, {0.0f, 0.0f}};
    float radii[2] = {1.0f, 1.0f};
    float inverse_masses[2] = {1.0f, 0.0f};
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 2U, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].x, 1.0f, 0.001f);
    assert_float_equal(velocities[0].x, 10.0f, 0.001f);
    assert_float_equal(positions[1].x, 15.0f, 0.001f);
    config.dt = 1.0f;
    config.acceleration.y = 2.0f;
    positions[0] = (sulfur_vec2f){2.0f, 2.0f};
    velocities[0] = (sulfur_vec2f){0.0f, 0.0f};
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 1U, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].y, 3.0f, 0.001f);
    assert_float_equal(velocities[0].y, 2.0f, 0.001f);
    config.dt = 0.5f;
    config.acceleration.y = 0.0f;
    positions[0] = (sulfur_vec2f){5.0f, 5.0f};
    positions[1] = (sulfur_vec2f){7.0f, 5.0f};
    velocities[0] = (sulfur_vec2f){0.0f, 0.0f};
    velocities[1] = (sulfur_vec2f){-2.0f, 0.0f};
    inverse_masses[0] = 0.0f;
    inverse_masses[1] = 1.0f;
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 2U, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].x, 5.0f, 0.001f);
    assert_float_equal(positions[1].x, 7.0f, 0.001f);
    assert_float_equal(velocities[1].x, 2.0f, 0.001f);
    positions[0] = (sulfur_vec2f){5.0f, 5.0f};
    positions[1] = positions[0];
    inverse_masses[1] = 0.0f;
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 2U, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].x, 5.0f, 0.001f);
    assert_float_equal(positions[1].x, 5.0f, 0.001f);
    inverse_masses[0] = 1.0f;
    positions[0] = (sulfur_vec2f){1.5f, 5.0f};
    velocities[0] = (sulfur_vec2f){-1.0f, 0.0f};
    config.restitution_velocity_threshold = 2.0f;
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 1U, &config), SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].x, 1.0f, 0.001f);
    assert_float_equal(velocities[0].x, 0.0f, 0.001f);
    config.substeps = 0U;
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 2U, &config), SULFUR_STATUS_INVALID_ARGUMENT);
    config.substeps = 1U;
    config.dt = 2.0f;
    velocities[0].x = FLT_MAX;
    assert_int_equal(sulfur_circles_step_f32(positions, velocities, radii,
                     inverse_masses, 1U, &config), SULFUR_STATUS_INVALID_RANGE);

    sulfur_circle_step_configuration_f64 precise = {
        .min = {0.0, 0.0}, .max = {20.0, 20.0},
        .dt = 0.1, .restitution = 1.0,
        .substeps = 1U, .solver_iterations = 2U,
    };
    sulfur_vec2d points[2] = {{4.0, 5.0}, {6.0, 5.0}};
    sulfur_vec2d speeds[2] = {{1.0, 0.0}, {-1.0, 0.0}};
    double sizes[2] = {1.0, 1.0};
    double masses[2] = {1.0, 1.0};
    assert_int_equal(sulfur_circles_step_f64(points, speeds, sizes,
                     masses, 2U, &precise), SULFUR_STATUS_SUCCESS);
    assert_float_equal(speeds[0].x, -1.0, 1.0e-12);
    assert_float_equal(speeds[1].x, 1.0, 1.0e-12);
    assert_float_equal(points[0].x, 4.0, 1.0e-12);
    assert_float_equal(points[1].x, 6.0, 1.0e-12);
}

static void test_mesh_triangulation_and_bounds(void **state)
{
    (void)state;
    const sulfur_vec3f points[] = {{0, 2, 5}, {1, 1, 5}, {2, 2, 5}, {2, 0, 5}, {0, 0, 5}};
    uint32_t indices[9];
    sulfur_vec3d area;
    assert_int_equal(sulfur_polygon_triangulate_3d_f32(points, 5, indices, &area), SULFUR_STATUS_SUCCESS);
    assert_float_equal(area.z, -6.0, 1e-6);
    double generated_area = 0;
    for (size_t i = 0; i < 9; i += 3) {
        const sulfur_vec3f triangle[] = {points[indices[i]], points[indices[i + 1]], points[indices[i + 2]]};
        sulfur_vec3d part;
        assert_int_equal(sulfur_face_area_f32(triangle, 3, &part), SULFUR_STATUS_SUCCESS);
        assert_true(part.z < 0);
        generated_area += part.z;
    }
    assert_float_equal(generated_area, area.z, 1e-6);
    const sulfur_vec3f crossed[] = {{0, 0, 0}, {3, 2, 0}, {0, 3, 0}, {2, 0, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_f32(crossed, 4, indices, &area),
        SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_mesh_bounds bounds;
    assert_int_equal(sulfur_mesh_bounds_f32(points, 5, &bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.center.z, 5.0, 1e-6);
    assert_float_equal(bounds.dimensions.x, 2.0, 1e-6);
    assert_float_equal(bounds.radius, sqrt(2.0), 1e-6);
}

static void test_surface_normals(void **state)
{
    (void)state;
    const sulfur_vec3f quad[] = {{0, 0, 0}, {3, 0, 0}, {3, 2, 0}, {0, 2, 0}};
    const sulfur_vec3f reverse[] = {{0, 0, 0}, {0, 2, 0}, {3, 2, 0}, {3, 0, 0}};
    sulfur_vec3f normal;
    assert_int_equal(sulfur_face_normal_f32(quad, 4U, &normal), SULFUR_STATUS_SUCCESS);
    assert_float_equal(normal.z, 1.0f, 1.0e-6f);
    assert_int_equal(sulfur_face_normal_f32(reverse, 4U, &normal), SULFUR_STATUS_SUCCESS);
    assert_float_equal(normal.z, -1.0f, 1.0e-6f);

    const sulfur_vec3f points[] = {{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, 0, 1}};
    const uint32_t indices[] = {0U, 1U, 2U, 1U, 0U, 3U};
    sulfur_surface_normal_description desc = {
        .positions = points, .vertex_count = 4U, .indices = indices, .index_count = 6U,
    };
    sulfur_surface_normals mesh = {0};
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 6U);
    assert_int_not_equal(mesh.indices[0], mesh.indices[4]);
    assert_float_equal(mesh.normals[mesh.indices[0]].z, 1.0f, 1.0e-6f);
    assert_float_equal(mesh.normals[mesh.indices[4]].y, 1.0f, 1.0e-6f);
    sulfur_surface_normals_destroy(&mesh);
    desc.smooth = true;
    for (size_t i = 0U; i < 2U; ++i) {
        desc.crease_radians = i == 0U ? 0.0 : SULFUR_MATH_PI_F64 / 2.0;
        assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
        assert_int_equal(mesh.vertex_count, i == 0U ? 6U : 4U);
        if (i != 0U) {
            assert_int_equal(mesh.indices[0], mesh.indices[4]);
            normal = mesh.normals[mesh.indices[0]];
            assert_float_equal(normal.y, 1.0f / sqrtf(5.0f), 1.0e-6f);
            assert_float_equal(normal.z, 2.0f / sqrtf(5.0f), 1.0e-6f);
            assert_float_equal(sulfur_vec3f_length(normal), 1.0f, 1.0e-6f);
        }
        sulfur_surface_normals_destroy(&mesh);
    }

    const sulfur_vec3f unindexed[] = {points[0], points[1], points[2], points[1], points[0], points[3]};
    const uint32_t seams[] = {0U, 1U, 2U, 1U, 0U, 3U};
    desc.positions = unindexed;
    desc.vertex_count = 6U;
    desc.indices = NULL;
    desc.index_count = 0U;
    desc.position_ids = seams;
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(mesh.indices[0], mesh.indices[4]);
    assert_int_equal(mesh.source_vertices[mesh.indices[0]], 0U);
    assert_int_equal(mesh.source_vertices[mesh.indices[4]], 4U);
    assert_float_equal(mesh.normals[mesh.indices[0]].y, mesh.normals[mesh.indices[4]].y, 1.0e-6f);
    sulfur_surface_normals_destroy(&mesh);
    desc.position_ids = NULL;
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
    assert_float_equal(mesh.normals[mesh.indices[0]].y, 0.0f, 1.0e-6f);
    sulfur_surface_normals_destroy(&mesh);

    const uint32_t planar_triangles[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const uint32_t faces[] = {17U, 17U};
    desc = (sulfur_surface_normal_description){
        .positions = quad, .vertex_count = 4U, .indices = planar_triangles, .index_count = 6U, .face_ids = faces,
    };
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 4U);
    sulfur_surface_normals_destroy(&mesh);
    const uint32_t inconsistent[] = {0U, 1U, 2U, 0U, 1U, 3U};
    desc = (sulfur_surface_normal_description){
        .positions = points, .vertex_count = 4U, .indices = inconsistent, .index_count = 6U,
        .smooth = true, .crease_radians = SULFUR_MATH_PI_F64,
    };
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh.vertex_count, 6U);
    sulfur_surface_normals_destroy(&mesh);
    const uint32_t degenerate[] = {0U, 0U, 2U};
    desc.indices = degenerate;
    desc.index_count = 3U;
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh.normals);
    const uint32_t invalid[] = {0U, 1U, 4U};
    desc.indices = invalid;
    assert_int_equal(sulfur_surface_normals_generate(&desc, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_triangle_volume_clip(void **state)
{
    (void)state;
    sulfur_clip_vertex polygon[SULFUR_GEOMETRY_CLIP_MAX_VERTICES];
    uint32_t count = 99;
    const sulfur_vec4d inside[3] = {{-.5, -.5, .5, 1}, {.5, -.5, .5, 1}, {0, .5, .5, 1}};
    assert_int_equal(sulfur_geometry_clip_triangle_volume(inside, polygon, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 3);
    assert_double_equal(polygon[1].barycentric.y, 1, 1e-12);
    const sulfur_vec4d outside[3] = {{2, 0, .5, 1}, {3, 0, .5, 1}, {2, 1, .5, 1}};
    assert_int_equal(sulfur_geometry_clip_triangle_volume(outside, polygon, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0);
    /* A triangle larger than the volume is cut to the square |x|, |y| <= w. */
    const sulfur_vec4d large[3] = {{-4, -4, .5, 1}, {4, -4, .5, 1}, {0, 8, .5, 1}};
    assert_int_equal(sulfur_geometry_clip_triangle_volume(large, polygon, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 4);
    double area = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_clip_vertex *a = &polygon[i], *b = &polygon[(i + 1) % count];
        area += a->position.x * b->position.y - b->position.x * a->position.y;
        assert_true(fabs(a->position.x) <= 1 + 1e-12 && fabs(a->position.y) <= 1 + 1e-12);
        const sulfur_vec3d w = a->barycentric;
        assert_double_equal(w.x + w.y + w.z, 1, 1e-12);
        assert_double_equal(w.x * large[0].x + w.y * large[1].x + w.z * large[2].x, a->position.x, 1e-12);
        assert_double_equal(w.x * large[0].y + w.y * large[1].y + w.z * large[2].y, a->position.y, 1e-12);
    }
    assert_double_equal(fabs(area) / 2, 4, 1e-12);
    /* Depth planes 0 <= z <= w in homogeneous coordinates. */
    const sulfur_vec4d deep[3] = {{0, 0, -1, 1}, {0, .5, 2, 2}, {.5, 0, 2, 2}};
    assert_int_equal(sulfur_geometry_clip_triangle_volume(deep, polygon, &count), SULFUR_STATUS_SUCCESS);
    assert_true(count >= 3);
    for (uint32_t i = 0; i < count; ++i) {
        assert_true(polygon[i].position.z >= -1e-12 && polygon[i].position.z <= polygon[i].position.w + 1e-12);
    }
    assert_int_equal(sulfur_geometry_clip_triangle_volume(NULL, polygon, &count), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_normal_matrix(void **state)
{
    (void)state;
    const sulfur_mat4f model = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){40, 50, 60}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_z_f32(SULFUR_MATH_PI_F32 / 2.0f),
            sulfur_transform_scale_f32((sulfur_vec3f){-2, 4, 1})));
    sulfur_mat3f normal_matrix;
    assert_int_equal(sulfur_transform_normal_matrix_f32(model, &normal_matrix), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f plane_normal = {1.0f, 1.0f, 0.0f};
    const sulfur_vec3f transformed = sulfur_mat3f_mul_vec(normal_matrix, plane_normal);
    const sulfur_vec3f transformed_tangent = sulfur_transform_direction_f32(model, (sulfur_vec3f){1, -1, 0});
    assert_float_equal(sulfur_vec3f_dot(transformed, transformed_tangent), 0.0f, 1.0e-6f);
    assert_float_equal(transformed.x, -0.25f, 1.0e-6f);
    assert_float_equal(transformed.y, -0.5f, 1.0e-6f);
    assert_int_equal(sulfur_transform_normal_matrix_f32(
        sulfur_transform_scale_f32((sulfur_vec3f){1, 0, 1}), &normal_matrix), SULFUR_STATUS_INVALID_RANGE);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_scalar_utilities),
        cmocka_unit_test(test_array_arithmetic_and_aliasing),
        cmocka_unit_test(test_vector_operations),
        cmocka_unit_test(test_matrix_algebra_and_solvers),
        cmocka_unit_test(test_quaternion_and_transform_conventions),
        cmocka_unit_test(test_spatial_projections),
        cmocka_unit_test(test_surface_normals),
        cmocka_unit_test(test_mesh_triangulation_and_bounds),
        cmocka_unit_test(test_normal_matrix),
        cmocka_unit_test(test_triangle_volume_clip),
        cmocka_unit_test(test_reductions_and_lazy_context),
        cmocka_unit_test(test_scientific_math_modules),
        cmocka_unit_test(test_convolution_aliasing_and_edge_cases),
        cmocka_unit_test(test_sorting_comprehensive),
        cmocka_unit_test(test_ray_sphere_intersection),
        cmocka_unit_test(test_nearest_neighbors),
        cmocka_unit_test(test_mandelbrot),
        cmocka_unit_test(test_parallel_integer_and_strategy_regressions),
        cmocka_unit_test(test_circle_motion_and_contacts),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
