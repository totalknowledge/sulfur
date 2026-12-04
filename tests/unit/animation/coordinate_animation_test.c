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

static void test_shared_interpolator(void **state)
{
    (void)state;
    sulfur_animation_interpolator *sampler;
    float value[4], left[4], right[4];
    sulfur_animation_interpolator_desc description = {
        .mode = SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 1,
        .key_count = 4, .keys = (double[]){-2,1,1,5}, .value_count = 4, .values = (double[]){-3,6,9,17},
    };
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    const double fractions[] = {-3,0,1-1e-6,1,1+1e-6,3,6};
    const float expected[] = {-3,3,6,9,9,13,17};
    for (unsigned i = 0; i < sizeof(fractions)/sizeof(fractions[0]); ++i) {
        assert_int_equal(sulfur_animation_interpolator_sample(sampler, fractions[i], value, 1), SULFUR_STATUS_SUCCESS);
        assert_float_equal(value[0], expected[i], .00001f);
    }
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, 1, value, 0), SULFUR_STATUS_INVALID_RANGE);
    sulfur_animation_interpolator_destroy(sampler);

    description.mode = SULFUR_ANIMATION_INTERPOLATE_SPLINE;
    description.key_count = description.value_count = 3;
    description.keys = (double[]){0,1,3};
    description.values = (double[]){0,1,4};
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 1), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], 1.f/6.f, .00001f);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .999, left, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, 1.001, right, 1), SULFUR_STATUS_SUCCESS);
    assert_float_equal(left[0], .997335f, .00001f);
    assert_float_equal(right[0], 1.000668f, .00001f);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, 1, value, 1), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], 1, 0);
    sulfur_animation_interpolator_destroy(sampler);
    description.velocity_count = 2;
    description.velocities = (double[]){1,-1};
    description.normalize_velocity = true;
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 1), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], 2.f/3.f, .00001f);
    sulfur_animation_interpolator_destroy(sampler);

    description.closed = true;
    description.velocity_count = 0;
    description.normalize_velocity = false;
    description.key_count = description.value_count = 4;
    description.keys = (double[]){0,1,3,6};
    description.values = (double[]){0,1,-2,0};
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .001, right, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, 5.999, left, 1), SULFUR_STATUS_SUCCESS);
    assert_float_equal(right[0], .002248f, .00001f);
    assert_float_equal(left[0], -.000251f, .00001f);
    sulfur_animation_interpolator_destroy(sampler);

    const double pi = SULFUR_MATH_PI_F64;
    description = (sulfur_animation_interpolator_desc){.mode = SULFUR_ANIMATION_INTERPOLATE_SQUAD,
        .components = 4, .keys = (double[]){0,1,3}, .key_count = 3,
        .values = (double[]){0,0,0,1,0,0,sin(pi/12),cos(pi/12),0,0,-sin(pi/3),-cos(pi/3)}, .value_count = 3};
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 4), SULFUR_STATUS_SUCCESS);
    assert_float_equal(atan2(value[2],value[3]), 11*pi/288, .00001f);
    sulfur_animation_interpolator_destroy(sampler);
    description.normalize_velocity = true;
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 4), SULFUR_STATUS_SUCCESS);
    assert_float_equal(atan2(value[2],value[3]), pi/24, .00001f);
    sulfur_animation_interpolator_destroy(sampler);

    sulfur_vec3d hsv, rgb, direction;
    assert_int_equal(sulfur_animation_rgb_to_hsv((sulfur_vec3d){.2,.4,.8}, &hsv), SULFUR_STATUS_SUCCESS);
    assert_float_equal(hsv.x, 11./18, .00001);
    assert_float_equal(hsv.y, .75, .00001);
    assert_int_equal(sulfur_animation_hsv_to_rgb(hsv, &rgb), SULFUR_STATUS_SUCCESS);
    assert_float_equal(rgb.x, .2, .00001);
    assert_float_equal(rgb.y, .4, .00001);
    assert_float_equal(rgb.z, .8, .00001);
    assert_int_equal(sulfur_animation_direction_slerp((sulfur_vec3d){1,0,0},(sulfur_vec3d){0,1,0},.25,&direction),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(direction.x, cos(pi/8), .00001);
    assert_float_equal(direction.y, sin(pi/8), .00001);

    description = (sulfur_animation_interpolator_desc){.mode = SULFUR_ANIMATION_INTERPOLATE_COLOR,
        .components = 3, .keys = (double[]){0,1,2,3}, .key_count = 4, .value_count = 4,
        .values = (double[]){1,0,.4, 1,.4,0, .5,.5,.5, 0,1,1}};
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 3), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], 1, .00001);
    assert_float_equal(value[1], 0, .00001);
    assert_float_equal(value[2], 0, .00001);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, 2.5, value, 3), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], .375, .00001);
    assert_float_equal(value[1], .75, .00001);
    assert_float_equal(value[2], .75, .00001);
    sulfur_animation_interpolator_destroy(sampler);

    const double wrap = 85*pi/180;
    description = (sulfur_animation_interpolator_desc){.mode = SULFUR_ANIMATION_INTERPOLATE_ROTATION,
        .components = 4, .keys = (double[]){0,1}, .key_count = 2, .value_count = 2,
        .values = (double[]){0,sin(wrap),0,cos(wrap),0,-sin(wrap),0,cos(wrap)}};
    assert_int_equal(sulfur_animation_interpolator_create(&description, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample(sampler, .5, value, 4), SULFUR_STATUS_SUCCESS);
    assert_float_equal(fabs(value[1]), 1, .00001);
    assert_float_equal(value[3], 0, .00001);
    sulfur_animation_interpolator_destroy(sampler);
}

static void test_frame_player(void **state)
{
    (void)state;
    sulfur_animation_frame_player player = {.first = 0, .last = 2, .duration = .5, .increment = 1, .loop = true};
    assert_int_equal(sulfur_animation_frame_player_step(&player, 3, 4), SULFUR_ANIMATION_FRAME_STARTED);
    assert_int_equal(sulfur_animation_frame_player_step(&player, 3, 4.25), SULFUR_ANIMATION_FRAME_IDLE);
    assert_false(sulfur_animation_frame_player_seek(&player, 2, 3));
    assert_int_equal(sulfur_animation_frame_player_step(&player, 3, 4.5), SULFUR_ANIMATION_FRAME_SAMPLED);
    assert_int_equal(player.frame, 2);
    assert_int_equal(sulfur_animation_frame_player_step(&player, 3, 5), SULFUR_ANIMATION_FRAME_LOOPED);
    assert_int_equal(player.frame, 0);
    assert_true(player.elapsed == 1);

    const sulfur_animation_frames frames = {(double[]){3, SULFUR_MATH_PI_F64 / 2, 42}, 1, 3};
    const uint8_t components[] = {SULFUR_ANIMATION_TRANSLATE_X, SULFUR_ANIMATION_ROTATE_Z, SULFUR_ANIMATION_SCALE_Y};
    const bool enabled[] = {true, true, false};
    sulfur_spatial_transform transform = {.translation = {1, 2, 3}, .scale = {1, 1, 1}, .rotation = {0, 0, 0, 1}};
    bool changed;
    assert_int_equal(sulfur_animation_frame_transform(frames, 0, 0, components, 3, enabled, 3,
        2 * SULFUR_MATH_PI_F64, sulfur_quatd_identity(), &transform, &changed), SULFUR_STATUS_SUCCESS);
    assert_true(changed);
    assert_true(transform.translation.x == 3 && transform.translation.y == 2 && transform.scale.y == 1);
    assert_true(fabs(transform.rotation.z - sqrt(.5)) < 1e-10);
}

static void test_skin_weight_tables(void **state)
{
    (void)state;
    const sulfur_skin_joint_weights groups[] = {
        {(int32_t[]){1,0,1},(double[]){.25,0,.25},3},
        {(int32_t[]){0,1},(double[]){1,.5},2},
    };
    sulfur_skin_weights source, remapped;
    uint32_t invalid;
    assert_int_equal(sulfur_skin_weights_from_joints(groups,2,2,3,&source,&invalid),SULFUR_STATUS_INVALID_RANGE);
    assert_null(source.offsets);
    assert_int_equal(sulfur_skin_weights_from_joints(groups,2,2,4,&source,&invalid),SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_vertex_origin origins[] = {{.position=1},{.position=0},{.position=1}};
    const sulfur_mesh_mappings mappings = {.vertex_count=3,.attribute_origins=origins};
    assert_int_equal(sulfur_skin_weights_remap(&source,&mappings,6,128,&remapped),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_skin_weights_remap(&source,&mappings,7,128,&remapped),SULFUR_STATUS_SUCCESS);
    assert_memory_equal(remapped.offsets,((uint32_t[]){0,3,4,7}),4*sizeof(uint32_t));
    assert_int_equal(remapped.influences[0].joint,0);
    assert_float_equal(remapped.influences[2].weight,.5f,0.00001f);
    assert_int_equal(remapped.influences[3].joint,1);
    assert_memory_equal(remapped.influences,remapped.influences+4,3*sizeof(sulfur_skin_influence));
    sulfur_skin_weights_destroy(&remapped);
    sulfur_skin_weights_destroy(&source);
}

static void test_discrete_sequence(void **state)
{
    (void)state;
    const double keys[] = {0,.25,.25,1};
    const size_t count = sizeof(keys)/sizeof(*keys);
    size_t index = 0;
    bool sampled = false;
    assert_int_equal(sulfur_animation_validate_integer_sequence(keys,count,true),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_validate_integer_sequence((double[]){0,2,1},3,true),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_validate_integer_sequence((double[]){1.25},1,false),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_SEEK,.25,&index,&sampled));
    assert_int_equal(index,1);
    assert_false(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_SEEK,.5,&index,&sampled));
    assert_true(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_NEXT,0,&index,&sampled));
    assert_int_equal(index,2);
    assert_true(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_SEEK,5,&index,&sampled));
    assert_int_equal(index,3);
    assert_true(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_NEXT,0,&index,&sampled));
    assert_int_equal(index,0);
    assert_true(sulfur_animation_step_sequence(keys,count,SULFUR_ANIMATION_SEQUENCE_PREVIOUS,0,&index,&sampled));
    assert_int_equal(index,3);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_policy), cmocka_unit_test(test_shared_animation),
        cmocka_unit_test(test_shared_interpolator), cmocka_unit_test(test_frame_player),
        cmocka_unit_test(test_skin_weight_tables), cmocka_unit_test(test_discrete_sequence)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
