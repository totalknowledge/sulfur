#include <sulfur/math/arithmetic.h>
#include <sulfur/animation.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <cmocka.h>

static sulfur_status interpolation(sulfur_vec3d a, sulfur_vec3d b, double t, sulfur_vec3d *out, void *user)
{
    *out = sulfur_vec3d_lerp(a, b, t * t * *(const double *)user);
    return SULFUR_STATUS_SUCCESS;
}

static void test_policy(void **state)
{
    (void)state;
    const sulfur_coordinate_system s = {.kind = SULFUR_COORDINATE_SPHERICAL};
    const double pi = SULFUR_MATH_PI_F64;
    const sulfur_vec3d a = {1, pi / 2, 7 * pi / 8}, b = {1, pi / 2, -7 * pi / 8};
    sulfur_vec3d p;
    assert_int_equal(sulfur_animation_interpolate_position(&s, SULFUR_ANIMATION_COORDINATES_NATIVE,
        a, b, .5, NULL, NULL, &p), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(p.z) < 1e-13);
    assert_int_equal(sulfur_animation_interpolate_position(&s, SULFUR_ANIMATION_COORDINATES_PERIODIC,
        a, b, .5, NULL, NULL, &p), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(fabs(p.z) - pi) < 1e-13);
    assert_int_equal(sulfur_animation_interpolate_position(&s, SULFUR_ANIMATION_COORDINATES_CARTESIAN,
        a, b, .5, NULL, NULL, &p), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(p.x - cos(pi / 8)) < 1e-13);
    assert_int_equal(sulfur_animation_interpolate_position(&s, SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION,
        a, b, .5, NULL, NULL, &p), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(p.x - 1) < 1e-13 && fabs(fabs(p.z) - pi) < 1e-13);
    double user = 1;
    assert_int_equal(sulfur_animation_interpolate_position(NULL, SULFUR_ANIMATION_COORDINATES_CUSTOM,
        (sulfur_vec3d){0}, (sulfur_vec3d){4, 8, 0}, .5, interpolation, &user, &p), SULFUR_STATUS_SUCCESS);
    assert_true(p.x == 1 && p.y == 2);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.placement = (sulfur_scene_placement){.enabled = true, .coordinates = &s};
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1};
    sulfur_scene_instance *scene;
    assert_int_equal(sulfur_scene_instance_create(&asset, &scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply_position(scene, 0, SULFUR_ANIMATION_COORDINATES_PERIODIC,
        a, b, .5, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(scene), SULFUR_STATUS_SUCCESS);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(scene, 0, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(world.m[3] + 1) < 1e-13);
    sulfur_scene_instance_destroy(scene);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_policy)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
