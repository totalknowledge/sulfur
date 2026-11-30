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

static void test_shared_animation(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_node group = sulfur_scene_node_default();
    uint32_t assembly, joint, shape, mesh_id, unused, edge;
    assert_int_equal(sulfur_scene_add_definition(scene, &group, &assembly), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene, &group, &joint), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &unused), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_remove_occurrence(scene, unused), SULFUR_STATUS_SUCCESS);
    const sulfur_skin_joint bone = {.node = joint, .geometry_to_joint = sulfur_mat4f_identity()};
    const sulfur_scene_skin skin = {.joints = &bone, .joint_count = 1U, .joints_are_definitions = true};
    const sulfur_scene_morph morph = {.min_weight = 0.f, .max_weight = 1.f};
    const sulfur_scene_mesh mesh = {.skin = &skin, .morphs = &morph, .morph_count = 1U};
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &mesh_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = group;
    node.mesh = mesh_id;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &shape), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, assembly, shape, &edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, assembly, joint, &edge), SULFUR_STATUS_SUCCESS);
    uint32_t a, b;
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &b), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    const uint32_t shape_a = sulfur_scene_next_child(asset, a, UINT32_MAX);
    const uint32_t shape_b = sulfur_scene_next_child(asset, b, UINT32_MAX);
    const uint32_t bone_b = sulfur_scene_next_child(asset, b, shape_b);
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(first, b,
        sulfur_transform_translation_f32((sulfur_vec3f){10, 0, 0})), SULFUR_STATUS_SUCCESS);
    const sulfur_animation_key translation[] = {{.time = 0}, {.time = 1, .value = {2, 0, 0, 0}}};
    const sulfur_animation_key weight[] = {{.time = 0}, {.time = 1, .value = {1, 0, 0, 0}}};
    const sulfur_animation_track tracks[] = {
        {.target = SULFUR_ANIMATION_TRANSLATION, .scope = SULFUR_ANIMATION_DEFINITION,
            .index = joint, .keys = translation, .key_count = 2U},
        {.target = SULFUR_ANIMATION_MORPH, .scope = SULFUR_ANIMATION_DEFINITION,
            .index = shape, .keys = weight, .key_count = 2U},
    };
    const sulfur_animation_clip shared = {.tracks = tracks, .track_count = 2U, .end = 1.0};
    const sulfur_animation_sample shared_a = {.clip = &shared, .time = .5};
    const sulfur_animation_sample shared_b = {.clip = &shared, .time = 1.0};
    assert_int_equal(sulfur_animation_apply(first, &shared_a, &shared_b, .5f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply(second, &shared_a, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f palette;
    assert_int_equal(sulfur_scene_skin_palette(first, shape_a, &palette, NULL, 1U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(palette.m[3], 1.5f, 0.f);
    assert_int_equal(sulfur_scene_skin_palette(first, shape_b, &palette, NULL, 1U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(palette.m[3], 1.5f, 0.f);
    const sulfur_animation_track independent = {.target = SULFUR_ANIMATION_TRANSLATION,
        .index = bone_b, .keys = translation, .key_count = 2U};
    const sulfur_animation_clip one_joint = {.tracks = &independent, .track_count = 1U, .end = 1.0};
    const sulfur_animation_sample one_sample = {.clip = &one_joint, .time = .25};
    assert_int_equal(sulfur_animation_apply(first, &one_sample, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_skin_palette(first, shape_b, &palette, NULL, 1U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(palette.m[3], .5f, 0.f);
    assert_int_equal(sulfur_scene_skin_palette(first, shape_a, &palette, NULL, 1U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(palette.m[3], 1.5f, 0.f);
    assert_int_equal(sulfur_scene_skin_palette(second, shape_b, &palette, NULL, 1U), SULFUR_STATUS_SUCCESS);
    assert_float_equal(palette.m[3], 1.f, 0.f);
    float measured;
    assert_int_equal(sulfur_scene_instance_get_morph(first, shape_b, 0U, &measured), SULFUR_STATUS_SUCCESS);
    assert_float_equal(measured, .75f, 0.f);
    assert_int_equal(sulfur_scene_instance_set_morph(first, shape_b, 0U, .25f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply(first, &shared_b, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_morph(first, shape_b, 0U, &measured), SULFUR_STATUS_SUCCESS);
    assert_float_equal(measured, .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_get_morph(first, shape_a, 0U, &measured), SULFUR_STATUS_SUCCESS);
    assert_float_equal(measured, 1.f, 0.f);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_destroy(scene);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_policy), cmocka_unit_test(test_shared_animation)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
