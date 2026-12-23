#include <sulfur/math.h>

#include <float.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <cmocka.h>

static void test_scalar_vector_quaternion(void **state)
{
    (void)state;
    assert_true(sulfur_math_approx_equal_f64(INFINITY, INFINITY, 0, 0));
    assert_false(sulfur_math_approx_equal_f64(INFINITY, -INFINITY, 0, 0));
    assert_false(sulfur_math_approx_equal_f32(NAN, NAN, 1.f, 1.f));
    assert_float_equal(sulfur_math_wrap_angle_f32(SULFUR_MATH_PI_F32), -SULFUR_MATH_PI_F32, FLT_EPSILON);
    int32_t magnitude;
    assert_int_equal(sulfur_math_abs_i32(INT32_MIN, &magnitude), SULFUR_STATUS_INVALID_RANGE);

    const sulfur_vec3d x = {1, 0, 0}, y = {0, 1, 0};
    const sulfur_vec3d axis = sulfur_vec3d_cross(x, y);
    assert_true(sulfur_vec3d_approx_equal(axis, (sulfur_vec3d){0,0,1}, 0, 0));
    sulfur_vec3d vector;
    assert_int_equal(sulfur_vec3d_normalize((sulfur_vec3d){INFINITY,0,0}, &vector), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_quatd half, end;
    assert_int_equal(sulfur_quatd_from_axis_angle(axis, SULFUR_MATH_PI_F64 / 2, &end), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_quatd_slerp(sulfur_quatd_identity(), end, .5, &half), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_quatd_rotate_vec3(half, x, &vector), SULFUR_STATUS_SUCCESS);
    const double diagonal = sqrt(.5);
    assert_true(sulfur_vec3d_approx_equal(vector, (sulfur_vec3d){diagonal,diagonal,0}, 1e-13, 1e-13));
}

static void test_matrix_policies(void **state)
{
    (void)state;
    const sulfur_mat3f small = {{1.e-9f,0,0, 0,1,0, 0,0,1}};
    sulfur_mat3f inverse32;
    assert_int_equal(sulfur_mat3f_inverse(small, &inverse32), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_mat3f_approx_equal(sulfur_mat3f_multiply(small, inverse32), sulfur_mat3f_identity(), 1e-6f, 1e-6f));
    float dynamic_small[] = {1.e-9f,0,0, 0,1,0, 0,0,1};
    sulfur_matrix a, b;
    assert_int_equal(sulfur_matrix_view(3, 3, SULFUR_MATH_F32, dynamic_small, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_create(3, 3, SULFUR_MATH_F32, &b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_inverse(&a, &b), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_matrix_destroy(&b);
    sulfur_matrix_destroy(&a);
    assert_null(a.data);
    assert_null(b.data);

    sulfur_mat4d original = {{0,2,0,0, 1,0,0,0, 0,0,4,0, 0,0,0,1}};
    sulfur_mat4d fixed, variable;
    assert_int_equal(sulfur_mat4d_inverse(original, &fixed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_view(4, 4, SULFUR_MATH_F64, original.m, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_view(4, 4, SULFUR_MATH_F64, variable.m, &b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_inverse(&a, &b), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_mat4d_approx_equal(fixed, variable, 1e-13, 1e-13));
    double det = 0;
    assert_int_equal(sulfur_matrix_determinant(&a, &det), SULFUR_STATUS_SUCCESS);
    assert_true(det == -8 && sulfur_mat4d_determinant(original) == det);
    original.m[0] = NAN;
    assert_int_equal(sulfur_matrix_determinant(&a, &det), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(isnan(det));
    const uint64_t edge = UINT64_C(3) << (sizeof(size_t) * 4U - 3U);
    float sentinel = 0;
    assert_int_equal(sulfur_matrix_view(edge, edge, SULFUR_MATH_F32, &sentinel, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_matrix_determinant(&a, &det), SULFUR_STATUS_INVALID_RANGE);
}

static void test_projection_and_geometry(void **state)
{
    (void)state;
    sulfur_mat4f projection;
    assert_int_equal(sulfur_transform_perspective_f32(SULFUR_MATH_PI_F32 / 2, 1, 1, 8, &projection), SULFUR_STATUS_SUCCESS);
    sulfur_vec3f near, far;
    assert_int_equal(sulfur_transform_point_f32(projection, (sulfur_vec3f){0,0,-1}, &near), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f32(projection, (sulfur_vec3f){0,0,-8}, &far), SULFUR_STATUS_SUCCESS);
    assert_float_equal(near.z, 0, 1e-6f);
    assert_float_equal(far.z, 1, 1e-6f);

    const sulfur_vec3f square[] = {{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0}};
    uint32_t indices[6];
    sulfur_vec3d area;
    assert_int_equal(sulfur_polygon_triangulate_3d_f32(square, 4, indices, &area), SULFUR_STATUS_SUCCESS);
    const sulfur_surface_normal_description desc = {.positions = square, .vertex_count = 4, .indices = indices, .index_count = 6,
        .smooth = true, .crease_radians = SULFUR_MATH_PI_F64};
    sulfur_surface_normals normals = {0};
    assert_int_equal(sulfur_surface_normals_generate(&desc, &normals), SULFUR_STATUS_SUCCESS);
    assert_int_equal(normals.vertex_count, 4);
    assert_float_equal(normals.normals[0].z, 1, FLT_EPSILON);
    sulfur_surface_normals_destroy(&normals);
    assert_null(normals.normals);
    sulfur_mesh_bounds bounds;
    assert_int_equal(sulfur_mesh_bounds_f32(square, 4, &bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.box.max.y, 1, FLT_EPSILON);

    const sulfur_trianglef triangle = {square[0], square[1], square[2]};
    sulfur_rayf ray = {{.75f,.25f,1}, {0,0,-1}};
    float t;
    assert_true(sulfur_ray_intersect_triangle_f32(ray, triangle, &t, NULL, NULL));
    assert_float_equal(t, 1, FLT_EPSILON);
    ray.origin.x = NAN;
    assert_false(sulfur_ray_intersect_triangle_f32(ray, triangle, &t, NULL, NULL));
    assert_float_equal(t, 1, FLT_EPSILON);
    const sulfur_rayd ray64 = {{NAN,.25,1}, {0,0,-1}};
    const sulfur_triangled triangle64 = {{0,0,0}, {1,0,0}, {1,1,0}};
    assert_false(sulfur_ray_intersect_triangle_f64(ray64, triangle64, NULL, NULL, NULL));
}

static void test_polygon_policies(void **state)
{
    (void)state;
    const sulfur_vec3d quad[] = {{0, 0, 0}, {2, 0, 0}, {2, 2, .4}, {0, 2, 0}};
    sulfur_polygon_result result;
    uint32_t indices[12], again[12];
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(quad, 4, NULL, indices, 12, &result),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(result.failure, SULFUR_POLYGON_NONPLANAR_BOUNDARY);
    assert_true(result.planarity_deviation > .15);
    sulfur_polygon_options options = {.policy = SULFUR_POLYGON_NONPLANAR, .relative_planarity = 1e-5};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(quad, 4, &options, indices, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_true(result.nonplanar);
    assert_int_equal(result.index_count, 6);
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(quad, 4, &options, again, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_memory_equal(indices, again, 6 * sizeof(*indices));

    const sulfur_vec3d concave[] = {{0, 0, 0}, {4, 0, 0}, {1, 1, .3}, {0, 4, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(concave, 4, &options, indices, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_memory_equal(indices, ((const uint32_t[]){0, 1, 2, 0, 2, 3}), 6 * sizeof(*indices));

    const sulfur_vec3d alternate[] = {{0, 0, 0}, {0, -3, 3}, {1, 2, -4}, {5, 2, -1}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(alternate, 4, &options, indices, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_true(result.projection_attempts > 1);
    options.max_work = result.work - 1U;
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(alternate, 4, &options, indices, 12, &result),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(result.failure, SULFUR_POLYGON_WORK_LIMIT);
    options.max_work = 0;

    const sulfur_vec3d pentagon[] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {2, 2, .25}, {0, 2, 0}, {0, 0, 0}};
    options.remove_closing_vertex = true;
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(pentagon, 6, &options, indices, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.index_count, 9);
    assert_true(result.nonplanar && result.removed_closing_vertex);
    unsigned corners = 0;
    for (uint32_t i = 0; i < result.index_count; ++i) {
        assert_true(indices[i] < 5);
        corners |= 1U << indices[i];
    }
    assert_int_equal(corners, 31);
    const sulfur_vec3d closed_twice[] = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {0, 0, 0}, {0, 0, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(closed_twice, 5, &options, indices, 12, &result),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.index_count, 3);
    assert_true(result.removed_closing_vertex);

    for (int exponent = -450; exponent <= 450; exponent += 900) {
        const double unit = ldexp(1.0, exponent);
        const double local = unit * 1024;
        const sulfur_vec3d thin[] = {{local, 0, 0}, {local + unit, 0, 0},
            {local + unit, unit / 1048576, 0}, {local, unit / 1048576, 0}};
        assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(thin, 4, NULL, indices, 12, &result),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(result.index_count, 6);
    }
    const sulfur_vec3d crossed[] = {{0, 0, 0}, {2, 2, 0}, {0, 2, 0}, {2, 0, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(crossed, 4, &options, indices, 12, &result),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(result.failure, SULFUR_POLYGON_INTERSECTING_BOUNDARY);
    const sulfur_vec3d crossed_3d[] = {{0,0,0},{2,2,0},{0,2,0},{2,0,0},{3,-1,1}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(crossed_3d, 5, &options, indices, 12, &result),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(result.failure, SULFUR_POLYGON_INTERSECTING_BOUNDARY);
    const sulfur_vec3d collinear[] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(collinear, 3, NULL, indices, 12, &result),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(result.failure, SULFUR_POLYGON_ZERO_AREA);
    const sulfur_vec3d invalid[] = {{0, 0, 0}, {1, 0, 0}, {0, NAN, 0}};
    assert_int_equal(sulfur_polygon_triangulate_3d_ex_f64(invalid, 3, NULL, indices, 12, &result),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(result.failure, SULFUR_POLYGON_NONFINITE);

    const float closed[] = {0, 0, 1, 0, 2, 0, 2, 1, 0, 1, 0, 0};
    const uint32_t count = 6;
    const sulfur_polygon_description desc = {closed, &count, 1};
    uint32_t *planar = NULL, written;
    assert_int_equal(sulfur_polygon_triangulate_f32(&desc, &planar, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 9);
    free(planar);
}

static void test_native_fft(void **state)
{
    (void)state;
    sulfur_complexf signal[8] = {{1, 0}, {2, 0}, {3, 0}, {4, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}};
    sulfur_complexf spectrum[8];
    assert_int_equal(sulfur_fft_1d_native_f32(signal, spectrum, 8, SULFUR_FFT_FORWARD), SULFUR_STATUS_SUCCESS);
    assert_float_equal(spectrum[0].re, 10.f, 1e-5f);
    assert_float_equal(spectrum[4].re, -2.f, 1e-5f);
    assert_float_equal(spectrum[2].re, -2.f, 1e-5f);
    assert_float_equal(spectrum[2].im, 2.f, 1e-5f);
    assert_int_equal(sulfur_fft_1d_native_f32(spectrum, spectrum, 8, SULFUR_FFT_INVERSE), SULFUR_STATUS_SUCCESS);
    for (int i = 0; i < 8; ++i) {
        assert_float_equal(spectrum[i].re, signal[i].re, 1e-5f);
        assert_float_equal(spectrum[i].im, 0.f, 1e-5f);
    }

    sulfur_complexd wide[4] = {{0, 1}, {0, 0}, {0, 0}, {0, 0}};
    assert_int_equal(sulfur_fft_1d_native_f64(wide, wide, 4, SULFUR_FFT_FORWARD), SULFUR_STATUS_SUCCESS);
    for (int i = 0; i < 4; ++i) {
        assert_float_equal(wide[i].re, 0.0, 1e-12);
        assert_float_equal(wide[i].im, 1.0, 1e-12);
    }
    assert_int_equal(sulfur_fft_1d_native_f64(wide, wide + 1, 2, SULFUR_FFT_FORWARD), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_fft_1d_native_f64(wide, wide, 3, SULFUR_FFT_FORWARD), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_fft_1d_native_f32(NULL, spectrum, 8, SULFUR_FFT_FORWARD), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_fft_1d_native_f32(signal, spectrum, 8, (sulfur_fft_direction)7), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_native_mdct(void **state)
{
    (void)state;
    enum { N = 64, LONG = 2048 };
    float coefficients[N / 2];
    float samples[N];
    float transformed[N / 2];
    for (uint32_t k = 0; k < N / 2; k++) {
        coefficients[k] = (float)sin(0.37 * k + 0.1) * (float)(k % 5 + 1);
    }
    assert_int_equal(sulfur_imdct_native_f32(coefficients, samples, N), SULFUR_STATUS_SUCCESS);
    for (uint32_t n = 0; n < N; n++) {
        double expected = 0.0;
        for (uint32_t k = 0; k < N / 2; k++) {
            expected += coefficients[k] * cos(2.0 * SULFUR_MATH_PI_F64 / N * (n + 0.5 + N / 4.0) * (k + 0.5));
        }
        assert_float_equal(samples[n], expected, 1e-4);
    }
    assert_int_equal(sulfur_mdct_native_f32(samples, transformed, N), SULFUR_STATUS_SUCCESS);
    for (uint32_t k = 0; k < N / 2; k++) {
        double expected = 0.0;
        for (uint32_t n = 0; n < N; n++) {
            expected += samples[n] * cos(2.0 * SULFUR_MATH_PI_F64 / N * (n + 0.5 + N / 4.0) * (k + 0.5));
        }
        assert_float_equal(transformed[k], expected, 1e-3);
    }

    static float window[LONG], signal[LONG * 2], output[LONG * 2], block[LONG], spectrum[LONG / 2];
    assert_int_equal(sulfur_kbd_window_f32(LONG, 4.0f, window), SULFUR_STATUS_SUCCESS);
    for (uint32_t n = 0; n < LONG / 2; n++) {
        assert_float_equal(window[n] * window[n] + window[n + LONG / 2] * window[n + LONG / 2], 1.0f, 1e-5);
        assert_float_equal(window[n], window[LONG - 1 - n], 0.0f);
    }
    for (uint32_t n = 0; n < LONG * 2; n++) {
        signal[n] = (float)sin(0.05 * n) + 0.25f * (float)cos(0.31 * n);
    }
    for (uint32_t start = 0; start + LONG <= LONG * 2; start += LONG / 2) {
        for (uint32_t n = 0; n < LONG; n++) {
            block[n] = signal[start + n] * window[n];
        }
        assert_int_equal(sulfur_mdct_native_f32(block, spectrum, LONG), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_imdct_native_f32(spectrum, block, LONG), SULFUR_STATUS_SUCCESS);
        for (uint32_t n = 0; n < LONG; n++) {
            output[start + n] += block[n] * window[n] * (4.0f / LONG);
        }
    }
    for (uint32_t n = LONG / 2; n < LONG * 3 / 2; n++) {
        assert_float_equal(output[n], signal[n], 1e-4);
    }

    float sine[8];
    assert_int_equal(sulfur_sine_window_f32(8, sine), SULFUR_STATUS_SUCCESS);
    assert_float_equal(sine[0] * sine[0] + sine[4] * sine[4], 1.0f, 1e-6);
    assert_int_equal(sulfur_imdct_native_f32(coefficients, samples, 48), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_imdct_native_f32(coefficients, samples, 4), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_mdct_native_f32(samples, samples, N), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_kbd_window_f32(7, 4.0f, window), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_kbd_window_f32(8, NAN, window), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_sine_window_f32(0, sine), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void assert_close(double actual, double expected, double tolerance)
{
    assert_true(fabs(actual - expected) <= tolerance);
}

static void test_spherical_harmonics(void **state)
{
    (void)state;
    double value = 0.0;
    assert_int_equal(sulfur_legendre_polynomial_f64(3U, 0.4, &value), SULFUR_STATUS_SUCCESS);
    assert_close(value, 0.5 * (5.0 * 0.064 - 3.0 * 0.4), 1e-15);
    assert_int_equal(sulfur_legendre_polynomial_f64(1U, NAN, &value), SULFUR_STATUS_INVALID_ARGUMENT);

    double legendre[10];
    assert_int_equal(sulfur_associated_legendre_f64(3U, 0.5, legendre), SULFUR_STATUS_SUCCESS);
    double sine = sqrt(0.75);
    assert_close(legendre[3], 0.5 * (3.0 * 0.25 - 1.0), 1e-15);
    assert_close(legendre[4], 3.0 * 0.5 * sine, 1e-15);
    assert_close(legendre[9], 15.0 * sine * sine * sine, 1e-13);
    assert_int_equal(sulfur_associated_legendre_f64(2U, 1.5, legendre), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_associated_legendre_f64(SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE + 1U, 0.0, legendre),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    double azimuth = 0.7;
    double elevation = -0.3;
    double harmonics[16];
    assert_int_equal(sulfur_real_spherical_harmonics_f64(3U, azimuth, elevation, harmonics), SULFUR_STATUS_SUCCESS);
    assert_close(harmonics[0], 1.0, 0.0);
    assert_close(harmonics[1], cos(elevation) * sin(azimuth), 1e-15);
    assert_close(harmonics[2], sin(elevation), 1e-15);
    assert_close(harmonics[3], cos(elevation) * cos(azimuth), 1e-15);
    assert_close(harmonics[15], sqrt(5.0 / 8.0) * pow(cos(elevation), 3.0) * cos(3.0 * azimuth), 1e-14);

    double turn = 0.4;
    const double rotation[9] = {cos(turn), -sin(turn), 0.0, sin(turn), cos(turn), 0.0, 0.0, 0.0, 1.0};
    double blocks[1 + 9 + 25 + 49];
    assert_int_equal(sulfur_real_spherical_harmonics_rotation_f64(3U, rotation, blocks), SULFUR_STATUS_SUCCESS);
    double turned[16];
    assert_int_equal(sulfur_real_spherical_harmonics_f64(3U, azimuth + turn, elevation, turned), SULFUR_STATUS_SUCCESS);
    size_t offset = 0U;
    for (uint32_t degree = 0U; degree <= 3U; degree++) {
        uint32_t width = 2U * degree + 1U;
        for (uint32_t row = 0U; row < width; row++) {
            double sum = 0.0;
            for (uint32_t column = 0U; column < width; column++) {
                sum += blocks[offset + row * width + column] * harmonics[degree * degree + column];
            }
            assert_close(sum, turned[degree * degree + row], 1e-12);
        }
        offset += (size_t)width * width;
    }
    const double broken[9] = {NAN, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    assert_int_equal(sulfur_real_spherical_harmonics_rotation_f64(3U, broken, blocks), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_elastic_vibration(void **state)
{
    (void)state;
    sulfur_elastic_material steel;
    assert_int_equal(sulfur_elastic_material_get_preset(SULFUR_ELASTIC_STEEL, &steel), SULFUR_STATUS_SUCCESS);
    sulfur_vibration_mode bar[4];
    assert_int_equal(sulfur_vibration_modes_bar(&steel, 0.5, 0.01, 4U, bar), SULFUR_STATUS_SUCCESS);
    double stiffness = sqrt(200e9 * 1e-4 / (12.0 * 7850.0));
    double root = 4.730040744862704;
    assert_close(bar[0].frequency, root * root / (2.0 * SULFUR_MATH_PI_F64 * 0.25) * stiffness, 1e-9);
    assert_close(bar[1].frequency / bar[0].frequency, pow(2.5 * SULFUR_MATH_PI_F64 / root, 2.0), 1e-9);
    assert_close(bar[0].decay_seconds, log(1000.0) / (SULFUR_MATH_PI_F64 * bar[0].frequency * steel.loss_factor),
                 1e-9);
    double total = 0.0;
    for (uint32_t index = 0U; index < 4U; index++) {
        total += bar[index].amplitude;
    }
    assert_close(total, 1.0, 1e-12);
    assert_true(bar[0].amplitude > bar[3].amplitude);

    sulfur_vibration_mode plate[4];
    assert_int_equal(sulfur_vibration_modes_plate(&steel, 1.0, 1.0, 0.002, 4U, plate), SULFUR_STATUS_SUCCESS);
    assert_close(plate[1].frequency / plate[0].frequency, 2.5, 1e-9);
    assert_close(plate[2].frequency / plate[0].frequency, 2.5, 1e-9);
    assert_close(plate[3].frequency / plate[0].frequency, 4.0, 1e-9);

    double slow = 0.0;
    double fast = 0.0;
    assert_int_equal(sulfur_elastic_contact_seconds(&steel, &steel, 0.01, 0.01, 1.0, &slow), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_elastic_contact_seconds(&steel, &steel, 0.01, 0.01, 32.0, &fast), SULFUR_STATUS_SUCCESS);
    assert_true(slow > 1e-6 && slow < 1e-3);
    assert_close(slow / fast, 2.0, 1e-9);
    assert_close(sulfur_elastic_contact_spectrum(1000.0, 0.0), 1.0, 0.0);
    assert_close(sulfur_elastic_contact_spectrum(500.0, 0.001), SULFUR_MATH_PI_F64 / 4.0, 1e-12);
    assert_close(sulfur_elastic_contact_spectrum(1500.0, 0.001), 0.0, 1e-12);

    sulfur_elastic_material broken = steel;
    broken.poisson_ratio = 0.5;
    assert_int_equal(sulfur_vibration_modes_bar(&broken, 0.5, 0.01, 4U, bar), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_vibration_modes_plate(&steel, 1.0, 1.0, 0.002, 0U, plate), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_elastic_material_get_preset((sulfur_elastic_preset)0, &broken),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_native_crypto(void **state)
{
    (void)state;
    const unsigned char expected[] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad,
    };
    sulfur_sha256_stream stream;
    sulfur_sha256_digest digest, reference;
    assert_int_equal(sulfur_sha256_init(&stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sha256_update(&stream, "ab", 2), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sha256_update(&stream, NULL, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sha256_update(&stream, "c", 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sha256_finish(&stream, &digest), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(digest.bytes, expected, sizeof(expected));
    unsigned char data[313];
    for (size_t i = 0; i < sizeof(data); ++i) data[i] = (unsigned char)i;
    assert_int_equal(sulfur_sha256_single(data, sizeof(data), &reference), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_sha256_init(&stream), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < sizeof(data); ++i) {
        assert_int_equal(sulfur_sha256_update(&stream, data + i, 1), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_sha256_finish(&stream, &digest), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(digest.bytes, reference.bytes, sizeof(digest.bytes));
    stream.length = UINT64_MAX / 8U;
    assert_int_equal(sulfur_sha256_update(&stream, data, 1), SULFUR_STATUS_INVALID_RANGE);

    const uint8_t key[32] = {
        0xd7,0x5a,0x98,0x01,0x82,0xb1,0x0a,0xb7,0xd5,0x4b,0xfe,0xd3,0xc9,0x64,0x07,0x3a,
        0x0e,0xe1,0x72,0xf3,0xda,0xa6,0x23,0x25,0xaf,0x02,0x1a,0x68,0xf7,0x07,0x51,0x1a,
    };
    uint8_t signature[64] = {
        0xe5,0x56,0x43,0x00,0xc3,0x60,0xac,0x72,0x90,0x86,0xe2,0xcc,0x80,0x6e,0x82,0x8a,
        0x84,0x87,0x7f,0x1e,0xb8,0xe5,0xd9,0x74,0xd8,0x73,0xe0,0x65,0x22,0x49,0x01,0x55,
        0x5f,0xb8,0x82,0x15,0x90,0xa3,0x3b,0xac,0xc6,0x1e,0x39,0x70,0x1c,0xf9,0xb4,0x6b,
        0xd2,0x5b,0xf5,0xf0,0x59,0x5b,0xbe,0x24,0x65,0x51,0x41,0x43,0x8e,0x7a,0x10,0x0b,
    };
    bool valid = false;
    assert_int_equal(sulfur_ed25519_verify(key, signature, NULL, 0, &valid), SULFUR_STATUS_SUCCESS);
    assert_true(valid);
    assert_int_equal(sulfur_ed25519_verify(key, signature, "x", 1, &valid), SULFUR_STATUS_SUCCESS);
    assert_false(valid);
    signature[5] ^= 1;
    assert_int_equal(sulfur_ed25519_verify(key, signature, NULL, 0, &valid), SULFUR_STATUS_SUCCESS);
    assert_false(valid);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_scalar_vector_quaternion),
        cmocka_unit_test(test_matrix_policies),
        cmocka_unit_test(test_projection_and_geometry),
        cmocka_unit_test(test_polygon_policies),
        cmocka_unit_test(test_native_fft),
        cmocka_unit_test(test_native_mdct),
        cmocka_unit_test(test_spherical_harmonics),
        cmocka_unit_test(test_elastic_vibration),
        cmocka_unit_test(test_native_crypto),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
