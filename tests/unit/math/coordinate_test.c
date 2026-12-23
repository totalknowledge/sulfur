#include <sulfur/math.h>

#include <float.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <cmocka.h>

static void close_to(double actual, double expected, double tolerance)
{
    assert_true(isfinite(actual));
    assert_true(fabs(actual - expected) <= tolerance);
}

static void test_builtins(void **state)
{
    (void)state;
    const double pi = SULFUR_MATH_PI_F64;
    const sulfur_coordinate_system polar = {.kind = SULFUR_COORDINATE_POLAR};
    const sulfur_coordinate_system cart2 = {.kind = SULFUR_COORDINATE_CARTESIAN_2D};
    const double p[] = {2, pi / 2 + 4 * pi, 3, -pi / 2};
    double out[4];
    assert_int_equal(sulfur_coordinate_convert_bulk_f64(&polar, &cart2, p, out, 2), SULFUR_STATUS_SUCCESS);
    close_to(out[0], 0, 1e-14); close_to(out[1], 2, 1e-14);
    close_to(out[2], 0, 1e-14); close_to(out[3], -3, 1e-14);
    assert_int_equal(sulfur_coordinate_convert_f64(&cart2, &polar, out, out), SULFUR_STATUS_SUCCESS);
    close_to(out[0], 2, 1e-14); close_to(out[1], pi / 2, 1e-14);
    assert_int_equal(sulfur_coordinate_convert_f64(&polar, NULL, p, out), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_coordinate_evaluate_f64(&polar, SULFUR_COORDINATE_NORMALIZE, p, out), SULFUR_STATUS_SUCCESS);
    close_to(out[1], pi / 2, 1e-14);
    assert_int_equal(sulfur_coordinate_convert_f64(&polar, &cart2, (double[]){-1, 0}, out), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_coordinate_convert_f64(&polar, &cart2, (double[]){NAN, 0}, out), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_coordinate_convert_bulk_f64(&cart2, &polar, out, out + 1, 1), SULFUR_STATUS_INVALID_ARGUMENT);

    const sulfur_coordinate_system cylinder = {.kind = SULFUR_COORDINATE_CYLINDRICAL};
    const sulfur_coordinate_system sphere = {.kind = SULFUR_COORDINATE_SPHERICAL};
    assert_int_equal(sulfur_coordinate_convert_f64(&cylinder, &sphere, (double[]){3, .25, 4}, out), SULFUR_STATUS_SUCCESS);
    close_to(out[0], 5, 1e-14);
    close_to(out[1], atan2(3, 4), 1e-14);
    close_to(out[2], .25, 1e-14);
    bool singular;
    assert_int_equal(sulfur_coordinate_is_singular(&sphere, (double[]){2, pi, .2}, &singular), SULFUR_STATUS_SUCCESS);
    assert_true(singular);
    const float southern[] = {1, SULFUR_MATH_PI_F32, .5f};
    float output32[3];
    assert_int_equal(sulfur_coordinate_convert_f32(&sphere, NULL, southern, output32), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output32[0], 0, FLT_EPSILON);
    assert_float_equal(output32[2], -1, FLT_EPSILON);
}

static void test_adm_polar(void **state)
{
    (void)state;
    const double points[][3] = {{0, 0, 0}, {0, 1, 0}, {-1, 1, 1}, {1, -1, -1}, {0, -1, 0}, {0, 0, 0.5}};
    const double expected[][3] = {{0, 0, 0}, {0, 0, 1}, {30, 30, 1}, {-110, -30, 1}, {180, 0, 1}, {0, 90, 0.5}};
    double position[3];
    for (size_t index = 0U; index < sizeof(points) / sizeof(points[0]); ++index) {
        assert_int_equal(sulfur_coordinate_adm_to_polar_f64(points[index], position), SULFUR_STATUS_SUCCESS);
        for (unsigned axis = 0U; axis < 3U; ++axis) {
            close_to(position[axis], expected[index][axis], 1e-12);
        }
    }
    assert_int_equal(sulfur_coordinate_adm_to_polar_f64((double[]){1.1, 0, 0}, position), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_coordinate_adm_to_polar_f64((double[]){0, NAN, 0}, position), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_geodetic(void **state)
{
    (void)state;
    const sulfur_coordinate_system mars = {SULFUR_COORDINATE_GEODETIC, 3396200, 3376200, NULL};
    const double pi = SULFUR_MATH_PI_F64;
    double result[3];
    const double pole[] = {0, 0, 3376200.25};
    assert_int_equal(sulfur_coordinate_convert_f64(NULL, &mars, pole, result), SULFUR_STATUS_SUCCESS);
    close_to(result[0], pi / 2, 1e-15);
    close_to(result[1], 0, 0);
    close_to(result[2], .25, 5e-10);
    const double equator[] = {0, pi / 2, 1.25};
    assert_int_equal(sulfur_coordinate_convert_f64(&mars, NULL, equator, result), SULFUR_STATUS_SUCCESS);
    close_to(result[0], 0, 1e-8);
    close_to(result[1], 3396201.25, 1e-8);
    close_to(result[2], 0, 1e-8);
    const sulfur_coordinate_system small = {SULFUR_COORDINATE_GEODETIC, 4, 3, NULL};
    const double expected[] = {18.0 / sqrt(50.0), 0, 11.0 / sqrt(50.0)};
    assert_int_equal(sulfur_coordinate_convert_f64(&small, NULL, (double[]){pi/4, 0, .4 * sqrt(2)}, result),
                     SULFUR_STATUS_SUCCESS);
    const double w = sqrt(25.0 / 32.0);
    close_to(result[0], (4/w) / sqrt(2) + .4, 1e-14);
    close_to(result[2], (2.25/w) / sqrt(2) + .4, 1e-14);
    assert_int_equal(sulfur_coordinate_convert_f64(NULL, &small, expected, result), SULFUR_STATUS_SUCCESS);
    double back[3];
    assert_int_equal(sulfur_coordinate_convert_f64(&small, NULL, result, back), SULFUR_STATUS_SUCCESS);
    close_to(back[0], expected[0], 1e-14);
    close_to(back[2], expected[2], 1e-14);
    assert_int_equal(sulfur_coordinate_convert_f64(NULL, &small, (double[]){0, 0, 0}, result), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_coordinate_convert_f64(&small, NULL, (double[]){pi, 0, 0}, result), SULFUR_STATUS_INVALID_RANGE);
}

static sulfur_status scale4(const double *input, double *out, void *user)
{
    for (size_t i = 0U; i < 4U; ++i) {
        out[i] = *(const double *)user * input[i];
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status negate_x(const double *input, double *out, void *user)
{
    (void)user;
    out[0] = -input[0]; out[1] = input[1] + input[0] * input[0]; out[2] = input[2];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status jacobian(const double *input, double *out, void *user)
{
    (void)user;
    const double values[] = {-1, 0, 0, 2 * input[0], 1, 0, 0, 0, 1};
    memcpy(out, values, sizeof(values));
    return SULFUR_STATUS_SUCCESS;
}

static void test_custom_and_geometry(void **state)
{
    (void)state;
    double factor = 2;
    const sulfur_coordinate_custom four = {.dimensions = 4, .embedding_dimensions = 4, .forward = scale4, .user = &factor};
    const sulfur_coordinate_system custom4 = {.kind = SULFUR_COORDINATE_CUSTOM, .custom = &four};
    double out[4] = {1, 2, 3, 4};
    assert_true(sulfur_coordinate_supports(&custom4, SULFUR_COORDINATE_FORWARD));
    assert_false(sulfur_coordinate_supports(&custom4, SULFUR_COORDINATE_INVERSE));
    assert_int_equal(sulfur_coordinate_evaluate_f64(&custom4, SULFUR_COORDINATE_FORWARD, out, out), SULFUR_STATUS_SUCCESS);
    close_to(out[3], 8, 0);
    assert_int_equal(sulfur_coordinate_evaluate_f64(&custom4, SULFUR_COORDINATE_METRIC, out, out), SULFUR_STATUS_UNSUPPORTED);

    const sulfur_coordinate_custom shear = {.dimensions = 3, .embedding_dimensions = 3, .forward = negate_x,
        .jacobian = jacobian, .inverse_jacobian = jacobian};
    const sulfur_coordinate_system custom3 = {.kind = SULFUR_COORDINATE_CUSTOM, .custom = &shear};
    const sulfur_vec3d native[] = {{1, 0, 0}, {1, 0, 1}, {2, 0, 0}};
    const sulfur_vec3f normals[] = {{0, 1, 0}, {0, 1, 0}, {0, 1, 0}};
    const sulfur_vec4f tangents[] = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};
    const uint32_t triangles[] = {0, 1, 2};
    sulfur_vec3f p[3], n[3];
    sulfur_vec4f tangent[3];
    sulfur_mesh_bounds bounds;
    uint32_t index[3];
    const sulfur_geometry_coordinate_map map = {.coordinates = &custom3, .positions = native,
        .normals = normals, .tangents = tangents, .vertex_count = 3, .triangles = triangles, .index_count = 3};
    const sulfur_geometry_vertices output = {.positions = p, .normals = n, .tangents = tangent};
    assert_int_equal(sulfur_geometry_map_coordinates(&map, output, index, &bounds), SULFUR_STATUS_SUCCESS);
    assert_int_equal(index[1], 2);
    assert_float_equal(bounds.box.max.y, 4, FLT_EPSILON);
    assert_float_equal(n[0].x, 2 / sqrtf(5), FLT_EPSILON);
    assert_float_equal(n[0].y, 1 / sqrtf(5), FLT_EPSILON);
    assert_float_equal(tangent[0].w, -1, FLT_EPSILON);
    assert_float_equal(tangent[0].x * n[0].x + tangent[0].y * n[0].y, 0, 1e-6f);
}

static sulfur_status motion(double time, sulfur_mat4d *offset, void *user)
{
    (void)user;
    *offset = sulfur_transform_translation_f64((sulfur_vec3d){time, 1, 0});
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status motion_derivatives(double time, sulfur_mat4d *first, sulfur_mat4d *second, void *user)
{
    (void)time;
    (void)user;
    *first = (sulfur_mat4d){{0}};
    first->m[3] = 1.0;
    if (second != NULL) {
        *second = (sulfur_mat4d){{0}};
    }
    return SULFUR_STATUS_SUCCESS;
}

static void test_frame_and_differentials(void **state)
{
    (void)state;
    const sulfur_quatd identity = {0, 0, 0, 1};
    sulfur_reference_frame root = {.origin = {1e12, 0, 0}, .orientation = identity, .units = 2, .revision = 5};
    sulfur_reference_frame moving = {.parent = &root, .origin = {2, 0, 0}, .orientation = identity, .units = 1, .motion = motion};
    sulfur_vec3d point;
    assert_int_equal(sulfur_reference_frame_convert(&moving, &root, 3, (sulfur_vec3d){1, 2, 0}, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.x, 6, 1e-9); close_to(point.y, 3, 1e-9);
    sulfur_mat4d material;
    assert_int_equal(sulfur_reference_frame_resolve(&moving, 3, &material), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f relative;
    assert_int_equal(sulfur_transform_relative_f32(material, (sulfur_vec3d){1e12, 0, 0}, &relative), SULFUR_STATUS_SUCCESS);
    assert_float_equal(relative.m[3], 10, FLT_EPSILON);
    sulfur_spatial_kinematics state_local = {.position = {1, 1, 0}, .velocity = {2, 3, 0},
        .acceleration = {4, 0, 0}}, state_world;
    assert_int_equal(sulfur_reference_frame_kinematics(&moving, 3, &state_local, true, &state_world),
        SULFUR_STATUS_UNSUPPORTED);
    moving.derivatives = motion_derivatives;
    assert_int_equal(sulfur_reference_frame_kinematics(&moving, 3, &state_local, true, &state_world), SULFUR_STATUS_SUCCESS);
    close_to(state_world.position.x, 1e12 + 12, 0);
    close_to(state_world.velocity.x, 6, 0);
    close_to(state_world.velocity.y, 6, 0);
    close_to(state_world.acceleration.x, 8, 0);
    root.origin.x = 1e25;
    assert_int_equal(sulfur_reference_frame_convert(&moving, &root, 3, (sulfur_vec3d){1, 2, 0}, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.x, 6, 0);
    const sulfur_coordinate_system polar = {.kind = SULFUR_COORDINATE_POLAR};
    const sulfur_reference_frame planar = {.coordinates = &polar, .origin = {10, 11, 12}, .orientation = identity, .units = 1};
    assert_int_equal(sulfur_reference_frame_convert(&planar, NULL, 0, (sulfur_vec3d){2, 0, 0}, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.x, 12, 0); close_to(point.y, 11, 0); close_to(point.z, 12, 0);
    assert_int_equal(sulfur_reference_frame_convert(NULL, &planar, 0, (sulfur_vec3d){12, 11, 13}, &point),
        SULFUR_STATUS_UNSUPPORTED);
    root.parent = &moving;
    assert_int_equal(sulfur_reference_frame_resolve(&moving, 3, &material), SULFUR_STATUS_INVALID_ARGUMENT);

    const sulfur_coordinate_system cylinder = {.kind = SULFUR_COORDINATE_CYLINDRICAL};
    const sulfur_vec3d p = {2, 0, 0}, v = {0, 1, 0};
    assert_int_equal(sulfur_coordinate_vector_f64(&cylinder, p, SULFUR_COORDINATE_VELOCITY, v, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.y, 2, 0);
    assert_int_equal(sulfur_coordinate_vector_f64(&cylinder, p, SULFUR_COORDINATE_ACCELERATION, v, &point),
                     SULFUR_STATUS_UNSUPPORTED);
    const sulfur_vec3d directions[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (unsigned i = 1; i <= 3; ++i) {
        double measure;
        assert_int_equal(sulfur_coordinate_measure_f64(&cylinder, p, i, directions, &measure), SULFUR_STATUS_SUCCESS);
        close_to(measure, i == 1 ? 1 : 2, 0);
    }
    sulfur_spatial_transform pivot = {.center = {1, 0, 0}, .scale = {2, 1, 1},
        .rotation = identity, .scale_orientation = identity};
    assert_int_equal(sulfur_quatd_from_axis_angle((sulfur_vec3d){0, 0, 1}, SULFUR_MATH_PI_F64 / 2,
        &pivot.scale_orientation), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_spatial_f64(&pivot, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f64(material, (sulfur_vec3d){1, 1, 0}, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.x, 1, 1e-14); close_to(point.y, 2, 1e-14);
}

static void test_axis_conversion_and_double_trs(void **state)
{
    (void)state;
    sulfur_mat4d basis;
    assert_int_equal(sulfur_coordinate_axes_transform_f64((const int[]){3, 2, 1}, (const int[]){1, 2, 3},
        .01, &basis), SULFUR_STATUS_SUCCESS);
    sulfur_vec3d point;
    assert_int_equal(sulfur_transform_point_f64(basis, (sulfur_vec3d){200, 100, 300}, &point), SULFUR_STATUS_SUCCESS);
    close_to(point.x, 3, 1e-15);
    close_to(point.y, 1, 1e-15);
    close_to(point.z, 2, 1e-15);
    assert_int_equal(sulfur_coordinate_axes_transform_f64((const int[]){1, -1, 3}, (const int[]){1, 2, 3},
        1., &basis), SULFUR_STATUS_INVALID_ARGUMENT);

    basis.m[3] = 100000000000.125;
    basis.m[7] = -3.75;
    basis.m[11] = 0.00000003;
    sulfur_vec3d translation, scale;
    sulfur_quatd rotation;
    assert_int_equal(sulfur_transform_decompose_trs_f64(basis, &translation, &rotation, &scale), SULFUR_STATUS_SUCCESS);
    assert_true(scale.x < 0.);
    close_to(translation.x, basis.m[3], 0.);
    sulfur_mat4d spin;
    assert_int_equal(sulfur_transform_from_quat_f64(rotation, &spin), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4d result = sulfur_mat4d_multiply(sulfur_transform_translation_f64(translation),
        sulfur_mat4d_multiply(spin, sulfur_transform_scale_f64(scale)));
    for (unsigned i = 0; i < 16; ++i) {
        close_to(result.m[i], basis.m[i], 1e-16);
    }
    basis.m[0] = .002;
    assert_int_equal(sulfur_transform_decompose_trs_f64(basis, &translation, &rotation, &scale),
        SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_vector_quantities(void **state)
{
    (void)state;
    /* A reflection of X with a 2x change of units: polar vectors follow the basis, normals its inverse
       transpose and axial vectors its cofactor, so a reflection reverses their sense. */
    sulfur_mat4d basis;
    assert_int_equal(sulfur_coordinate_axes_transform_f64((const int[]){-1, 2, 3}, (const int[]){1, 2, 3},
        2., &basis), SULFUR_STATUS_SUCCESS);
    basis.m[3] = 7;
    sulfur_vec3d out;
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_VELOCITY,
        (sulfur_vec3d){1, 2, 3}, &out), SULFUR_STATUS_SUCCESS);
    close_to(out.x, -2, 1e-15);
    close_to(out.y, 4, 1e-15);
    close_to(out.z, 6, 1e-15);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_DIRECTION,
        (sulfur_vec3d){0, 0, 5}, &out), SULFUR_STATUS_SUCCESS);
    close_to(out.z, 1, 1e-15);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_ANGULAR_VELOCITY,
        (sulfur_vec3d){1, 2, 3}, &out), SULFUR_STATUS_SUCCESS);
    close_to(out.x, 1, 1e-14);
    close_to(out.y, -2, 1e-14);
    close_to(out.z, -3, 1e-14);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_TORQUE,
        (sulfur_vec3d){1, 0, 0}, &out), SULFUR_STATUS_SUCCESS);
    close_to(out.x, 4, 1e-14);
    /* The angular velocity agrees with the transformed velocity field v = w x r. */
    const sulfur_vec3d w = {0.3, -1.1, 0.7}, r = {2, 1, -1};
    sulfur_vec3d tw, tr, tv;
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_ANGULAR_VELOCITY, w, &tw),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_DISPLACEMENT, r, &tr),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_VELOCITY,
        sulfur_vec3d_cross(w, r), &tv), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d expected = sulfur_vec3d_cross(tw, tr);
    close_to(tv.x, expected.x, 1e-13);
    close_to(tv.y, expected.y, 1e-13);
    close_to(tv.z, expected.z, 1e-13);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_NORMAL,
        (sulfur_vec3d){1, 1, 0}, &out), SULFUR_STATUS_SUCCESS);
    close_to(out.x, -sqrt(0.5), 1e-15);
    close_to(out.y, sqrt(0.5), 1e-15);
    basis.m[0] = 0;
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, SULFUR_COORDINATE_FORCE,
        (sulfur_vec3d){1, 0, 0}, &out), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_coordinate_transform_vector_f64(basis, (sulfur_coordinate_quantity)99,
        (sulfur_vec3d){1, 0, 0}, &out), SULFUR_STATUS_INVALID_ARGUMENT);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_builtins), cmocka_unit_test(test_adm_polar), cmocka_unit_test(test_geodetic),
        cmocka_unit_test(test_custom_and_geometry), cmocka_unit_test(test_frame_and_differentials),
        cmocka_unit_test(test_axis_conversion_and_double_trs), cmocka_unit_test(test_vector_quantities),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
