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
    sulfur_animation_interpolator_description description = {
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
    description = (sulfur_animation_interpolator_description){.mode = SULFUR_ANIMATION_INTERPOLATE_ROTATION,
        .components = 4, .keys = (double[]){0, 1}, .key_count = 2,
        .values = (double[]){0, 0, 0, 0, 0, 0, 2, 90}, .value_count = 2};
    assert_int_equal(sulfur_animation_interpolator_create_axis_angle(&description, pi / 180, &sampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_interpolator_sample_axis_angle(sampler, .5, pi / 180, value), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[2], 1, .00001f);
    assert_float_equal(value[3], 45, .00001f);
    sulfur_animation_interpolator_destroy(sampler);

    const sulfur_nurbs_curve curve = {.axis = {(double[]){0, 0, 1, 1}, 2, 2, 4},
        .control_points = (sulfur_vec3d[]){{0, 0, 0}, {1, 0, 0}}};
    sulfur_vec3d position;
    sulfur_quatd orientation;
    assert_int_equal(sulfur_animation_sample_curve(&curve, (sulfur_vec2d){0, 1}, 2, &(const sulfur_vec3d){0, 0, 1},
        &position, &orientation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(position.x, 1, 0);
    assert_int_equal(sulfur_animation_rotation_axis_angle(orientation, pi / 180, value), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[3], 90, .00001f);

    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL);
    assert_int_equal(sulfur_animation_apply_material_value(&material, SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS,
        (sulfur_vec4f){.x = .25f}), SULFUR_STATUS_SUCCESS);
    assert_true(material.normalized_shininess_explicit);
    assert_float_equal(material.shininess, 32, 0);
    assert_int_equal(sulfur_animation_apply_material_value(&material, SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS,
        (sulfur_vec4f){.x = 2}), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_float_equal(material.shininess, 32, 0);

    description = (sulfur_animation_interpolator_description){.mode = SULFUR_ANIMATION_INTERPOLATE_SQUAD,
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

    description = (sulfur_animation_interpolator_description){.mode = SULFUR_ANIMATION_INTERPOLATE_COLOR,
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
    description = (sulfur_animation_interpolator_description){.mode = SULFUR_ANIMATION_INTERPOLATE_ROTATION,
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
    assert_int_equal(sulfur_animation_validate_transform_frames(frames, 0, components, 3, 50, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_validate_transform_frames(frames, 0, components, 3, 20, true), SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_animation_frames mirrored = {(double[]){-1}, 1, 1};
    assert_int_equal(sulfur_animation_validate_transform_frames(mirrored, 0, &components[2], 1, 50, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_validate_transform_frames(mirrored, 0, &components[2], 1, 50, true), SULFUR_STATUS_INVALID_ARGUMENT);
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

static sulfur_animation_track scalar_track(sulfur_animation_key keys[2], sulfur_vec4f a, sulfur_vec4f b)
{
    keys[0] = (sulfur_animation_key){.time = 0.0, .value = a};
    keys[1] = (sulfur_animation_key){.time = 1.0, .value = b};
    return (sulfur_animation_track){.target = SULFUR_ANIMATION_SCALAR, .keys = keys, .key_count = 2U};
}

static void test_camera_property_animation(void **state)
{
    (void)state;
    const sulfur_scene_camera cameras[] = {
        {.vertical_fov = .5f, .near_plane = .1f, .far_plane = 100.f, .forward = {0, 0, -1}, .up = {0, 1, 0},
            .automatic_near = true, .automatic_far = true},
        {.orthographic = true, .orthographic_size = {2.f, 4.f}, .near_plane = 0.f, .far_plane = 20.f,
            .forward = {0, 0, -1}, .up = {0, 1, 0}},
    };
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].camera = 0U;
    nodes[1].camera = 0U;
    nodes[2].camera = 1U;
    const sulfur_scene_asset asset = {
        .nodes = nodes, .node_count = 3U, .cameras = cameras, .camera_count = 2U,
    };
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);

    sulfur_animation_key keys[2];
    sulfur_animation_track track = scalar_track(keys, (sulfur_vec4f){.5f, 0, 0, 0}, (sulfur_vec4f){1.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_CAMERA, 0U, 0U,
        SULFUR_ANIMATION_CAMERA_FOV, &track, .5), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_camera *cam = NULL;
    assert_int_equal(sulfur_scene_instance_get_camera(instance, 0U, &cam), SULFUR_STATUS_SUCCESS);
    assert_float_equal(cam->vertical_fov, 1.f, 1e-6f);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_CAMERA, 1U, 0U,
        SULFUR_ANIMATION_CAMERA_FOV, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);

    track = scalar_track(keys, (sulfur_vec4f){.2f, 0, 0, 0}, (sulfur_vec4f){.6f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 1U, 0U,
        SULFUR_ANIMATION_CAMERA_NEAR_PLANE, &track, .5), SULFUR_STATUS_SUCCESS);
    track = scalar_track(keys, (sulfur_vec4f){50.f, 0, 0, 0}, (sulfur_vec4f){150.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 1U, 0U,
        SULFUR_ANIMATION_CAMERA_FAR_PLANE, &track, .5), SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, 1U, 1.f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.vertical_fov, 1.f, 1e-6f);
    assert_float_equal(pose.near_plane, .4f, 1e-6f);
    assert_float_equal(pose.far_plane, 100.f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_camera(instance, 1U, &cam), SULFUR_STATUS_SUCCESS);
    assert_false(cam->automatic_near || cam->automatic_far);

    track = scalar_track(keys, (sulfur_vec4f){1.f, 10.f, 0, 0}, (sulfur_vec4f){3.f, 30.f, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_CAMERA, 0U, 0U,
        SULFUR_ANIMATION_CAMERA_CLIP_PLANES, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, 0U, 1.f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.near_plane, 2.f, 1e-6f);
    assert_float_equal(pose.far_plane, 20.f, 1e-6f);

    track = scalar_track(keys, (sulfur_vec4f){1.f, 2.f, 0, 0}, (sulfur_vec4f){3.f, 6.f, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 2U, 0U,
        SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, 2U, 1.f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.orthographic_size.x, 4.f, 1e-6f);
    assert_float_equal(pose.orthographic_size.y, 8.f, 1e-6f);
    assert_false(pose.orthographic_flip_x || pose.orthographic_flip_y);

    track = scalar_track(keys, (sulfur_vec4f){-2.f, 0, 0, 0}, (sulfur_vec4f){-4.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 2U, 0U,
        SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X, &track, .5), SULFUR_STATUS_SUCCESS);
    track = scalar_track(keys, (sulfur_vec4f){-1.f, 0, 0, 0}, (sulfur_vec4f){-3.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 2U, 0U,
        SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, 2U, 1.f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.orthographic_size.x, 6.f, 1e-6f);
    assert_float_equal(pose.orthographic_size.y, 4.f, 1e-6f);
    assert_true(pose.orthographic_flip_x && pose.orthographic_flip_y);

    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_CAMERA, 0U, 0U,
        SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);
    track = scalar_track(keys, (sulfur_vec4f){0.f, 0, 0, 0}, (sulfur_vec4f){0.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_CAMERA, 2U, 0U,
        SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
}

static void test_light_property_animation(void **state)
{
    (void)state;
    sulfur_scene_light point = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    point.profile.attenuation = SULFUR_LIGHT_POLYNOMIAL;
    point.profile.coefficients = (sulfur_vec3f){1.f, 0.f, 0.f};
    sulfur_scene_light directional = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
    sulfur_scene_light spot = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    const sulfur_scene_light lights[] = {point, directional, spot};
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].light = 0U;
    nodes[1].light = 1U;
    nodes[2].light = 2U;
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3U, .lights = lights, .light_count = 3U};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);

    sulfur_animation_key keys[2];
    sulfur_animation_track track = scalar_track(keys, (sulfur_vec4f){4.f, 0, 0, 0}, (sulfur_vec4f){12.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_LIGHT_RANGE, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 1U, 0U,
        SULFUR_ANIMATION_LIGHT_RANGE, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);

    track = scalar_track(keys, (sulfur_vec4f){1.f, .2f, .02f, 0}, (sulfur_vec4f){1.f, .6f, .06f, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_LIGHT_ATTENUATION, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 2U, 0U,
        SULFUR_ANIMATION_LIGHT_ATTENUATION, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);

    track = scalar_track(keys, (sulfur_vec4f){.5f, 0, 0, 0}, (sulfur_vec4f){1.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_LIGHT_DISTANCE_SCALE, &track, .5), SULFUR_STATUS_SUCCESS);
    track = scalar_track(keys, (sulfur_vec4f){.1f, 0, 0, 0}, (sulfur_vec4f){.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_LIGHT_MINIMUM_DISTANCE, &track, .5), SULFUR_STATUS_SUCCESS);

    const sulfur_scene_light *light = NULL;
    assert_int_equal(sulfur_scene_instance_get_occurrence_light_description(instance, 0U, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(light->range, 8.f, 1e-6f);
    assert_float_equal(light->profile.coefficients.x, 1.f, 1e-6f);
    assert_float_equal(light->profile.coefficients.y, .4f, 1e-6f);
    assert_float_equal(light->profile.coefficients.z, .04f, 1e-6f);
    assert_float_equal(light->profile.distance_scale, 1.f, 1e-6f);
    assert_float_equal(light->minimum_distance, .3f, 1e-6f);

    track = scalar_track(keys, (sulfur_vec4f){-1.f, 0, 0, 0}, (sulfur_vec4f){-2.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_LIGHT_RANGE, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_LIGHT, 1U, 0U,
        SULFUR_ANIMATION_LIGHT_DISTANCE_SCALE, &track, .5), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
}

static void test_material_and_texture_animation(void **state)
{
    (void)state;
    const sulfur_vec3f positions[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const sulfur_vec3f normals[] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    const sulfur_vec2f texcoords[] = {{0, 0}, {1, 0}, {0, 1}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 3U, .material = 0U};
    sulfur_mesh_material materials[] = {
        sulfur_mesh_material_default(SULFUR_SHADING_PBR),
        sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL),
        sulfur_mesh_material_default(SULFUR_SHADING_UNLIT),
    };
    const uint32_t shared_map[] = {0U};
    const sulfur_scene_mesh mesh = {
        .geometry = {.positions = positions, .normals = normals, .texcoords = texcoords, .indices = indices,
            .vertex_count = 3U, .index_count = 3U, .sections = &section, .section_count = 1U,
            .materials = &materials[0], .material_count = 1U},
        .shared_materials = shared_map,
    };
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = 0U;
    const sulfur_scene_asset asset = {
        .nodes = &node, .node_count = 1U, .meshes = &mesh, .mesh_count = 1U,
        .materials = materials, .material_count = 3U,
    };
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);

    sulfur_animation_key keys[2];
    const struct {
        sulfur_animation_appearance_property property;
        sulfur_vec4f a, b;
    } pbr_updates[] = {
        {SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR, {.1f, .2f, .3f, 0}, {.5f, .6f, .7f, 0}},
        {SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR, {.2f, .4f, .6f, 0}, {.6f, .8f, 1.f, 0}},
        {SULFUR_ANIMATION_MATERIAL_IOR, {1.5f, 0, 0, 0}, {2.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_CLEARCOAT, {.2f, 0, 0, 0}, {.6f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS, {.1f, 0, 0, 0}, {.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH, {.5f, 0, 0, 0}, {1.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR, {.2f, .1f, .4f, 0}, {.6f, .5f, .8f, 0}},
        {SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS, {.3f, 0, 0, 0}, {.7f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_ANISOTROPY, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION, {.5f, 0, 0, 0}, {1.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_TRANSMISSION, {.1f, 0, 0, 0}, {.9f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_THICKNESS, {.5f, 0, 0, 0}, {2.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE, {2.f, 0, 0, 0}, {6.f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR, {.2f, .4f, .6f, 0}, {.8f, .6f, .4f, 0}},
        {SULFUR_ANIMATION_MATERIAL_IRIDESCENCE, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR, {1.2f, 0, 0, 0}, {1.8f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN, {100.f, 0, 0, 0}, {200.f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX, {400.f, 0, 0, 0}, {600.f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_DISPERSION, {.1f, 0, 0, 0}, {.5f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH, {.4f, 0, 0, 0}, {1.2f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH, {.2f, 0, 0, 0}, {.6f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_OCCLUSION, {.3f, 0, 0, 0}, {.9f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF, {.25f, 0, 0, 0}, {.75f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_ROTATION, {.25f, 0, 0, 0}, {.75f, 0, 0, 0}},
        {SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_CENTER, {.2f, .3f, 0, 0}, {.8f, .7f, 0, 0}},
    };
    for (size_t i = 0U; i < sizeof(pbr_updates) / sizeof(pbr_updates[0]); ++i) {
        const sulfur_animation_track track = scalar_track(keys, pbr_updates[i].a, pbr_updates[i].b);
        assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 0U, 0U,
            pbr_updates[i].property, &track, .5), SULFUR_STATUS_SUCCESS);
    }

    const sulfur_mesh_material *m = NULL;
    assert_int_equal(sulfur_scene_instance_get_shared_material(instance, 0U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->emissive.x, .3f, 1e-6f);
    assert_float_equal(m->emissive.y, .4f, 1e-6f);
    assert_float_equal(m->emissive.z, .5f, 1e-6f);
    assert_true(m->pbr.layers.specular_enabled);
    assert_float_equal(m->pbr.layers.specular_strength, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.specular_color.x, .4f, 1e-6f);
    assert_float_equal(m->pbr.layers.specular_color.y, .6f, 1e-6f);
    assert_float_equal(m->pbr.layers.specular_color.z, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.ior, 2.f, 1e-6f);
    assert_float_equal(m->pbr.specular_reflectance, 1.f / 9.f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat, .4f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat_roughness, .3f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat_normal_strength, 1.f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_color.x, .4f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_color.y, .3f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_color.z, .6f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_roughness, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.anisotropy, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.anisotropy_rotation, 1.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.transmission, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.thickness, 1.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_distance, 4.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_color.x, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_color.y, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_color.z, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_ior, 1.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_thickness_min_nm, 150.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_thickness_max_nm, 500.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.dispersion, .3f, 1e-6f);
    assert_float_equal(m->pbr.normal_strength, .8f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.strength, .4f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.value_base, .6f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.value_gain, .4f, 1e-6f);
    assert_true((m->pbr.occlusion_map.options & (SULFUR_MESH_MAP_STRENGTH | SULFUR_MESH_MAP_VALUE_RANGE)) ==
        (SULFUR_MESH_MAP_STRENGTH | SULFUR_MESH_MAP_VALUE_RANGE));
    assert_float_equal(m->pbr.occlusion, .6f, 1e-6f);
    assert_float_equal(m->alpha_cutoff, .5f, 1e-6f);
    assert_float_equal(m->pbr.alpha_cutoff, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.center.x, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.center.y, .5f, 1e-6f);

    sulfur_animation_track track = scalar_track(keys, (sulfur_vec4f){0.f, 0, 0, 0}, (sulfur_vec4f){0.f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL, 0U, 0U,
        SULFUR_ANIMATION_MATERIAL_IOR, &track, 0.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_material(instance, 0U, 0U, NULL, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->pbr.layers.optics.ior, 0.f, 1e-6f);
    assert_float_equal(m->pbr.specular_reflectance, 1.f, 1e-6f);

    track = scalar_track(keys, (sulfur_vec4f){.5f, 0, 0, 0}, (sulfur_vec4f){.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 0U, 0U,
        SULFUR_ANIMATION_MATERIAL_IOR, &track, 0.0), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 1U, 0U,
        SULFUR_ANIMATION_MATERIAL_CLEARCOAT, &track, 0.0), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 2U, 0U,
        SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH, &track, 0.0), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 2U, 0U,
        SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH, &track, 0.0), SULFUR_STATUS_INVALID_ARGUMENT);

    track = scalar_track(keys, (sulfur_vec4f){.2f, .4f, .6f, 0}, (sulfur_vec4f){.6f, .8f, 1.f, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 1U, 0U,
        SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR, &track, .5), SULFUR_STATUS_SUCCESS);
    track = scalar_track(keys, (sulfur_vec4f){.5f, 0, 0, 0}, (sulfur_vec4f){1.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 1U, 0U,
        SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_shared_material(instance, 1U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->specular.x, .4f, 1e-6f);
    assert_float_equal(m->normal_map.strength, 1.f, 1e-6f);

    for (unsigned b = SULFUR_ANIMATION_TEXTURE_DIFFUSE; b <= SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BACK; ++b) {
        const float tag = (float)(b + 1U);
        const sulfur_animation_track offset_t = scalar_track(keys, (sulfur_vec4f){tag, tag + .5f, 0, 0},
            (sulfur_vec4f){tag, tag + .5f, 0, 0});
        assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL,
            0U, 0U, (sulfur_animation_texture_binding)b, SULFUR_ANIMATION_TEXTURE_OFFSET, &offset_t, 0.0),
            SULFUR_STATUS_SUCCESS);
        const sulfur_animation_track scale_t = scalar_track(keys, (sulfur_vec4f){2.f, 3.f, 0, 0},
            (sulfur_vec4f){4.f, 5.f, 0, 0});
        assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL,
            0U, 0U, (sulfur_animation_texture_binding)b, SULFUR_ANIMATION_TEXTURE_SCALE, &scale_t, .5),
            SULFUR_STATUS_SUCCESS);
        const sulfur_animation_track rot_t = scalar_track(keys, (sulfur_vec4f){.1f * tag, 0, 0, 0},
            (sulfur_vec4f){.3f * tag, 0, 0, 0});
        assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL,
            0U, 0U, (sulfur_animation_texture_binding)b, SULFUR_ANIMATION_TEXTURE_ROTATION, &rot_t, .5),
            SULFUR_STATUS_SUCCESS);
        const sulfur_animation_track center_t = scalar_track(keys, (sulfur_vec4f){.25f, .75f, 0, 0},
            (sulfur_vec4f){.25f, .75f, 0, 0});
        assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL,
            0U, 0U, (sulfur_animation_texture_binding)b, SULFUR_ANIMATION_TEXTURE_CENTER, &center_t, 0.0),
            SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_instance_resolve_material(instance, 0U, 0U, NULL, &m), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_map *checked_maps[] = {
        &m->diffuse_map, &m->opacity_map, &m->bump_map, &m->ambient_map, &m->specular_map, &m->shininess_map,
        &m->pbr.emissive_map, &m->pbr.normal_map, &m->displacement_map, &m->pbr.metallic_map, &m->pbr.roughness_map,
        &m->pbr.occlusion_map,
    };
    for (size_t i = 0U; i < sizeof(checked_maps) / sizeof(checked_maps[0]); ++i) {
        const float tag = (float)(i + 1U);
        assert_float_equal(checked_maps[i]->offset.x, tag, 1e-6f);
        assert_float_equal(checked_maps[i]->offset.y, tag + .5f, 1e-6f);
        assert_float_equal(checked_maps[i]->scale.x, 3.f, 1e-6f);
        assert_float_equal(checked_maps[i]->scale.y, 4.f, 1e-6f);
        assert_float_equal(checked_maps[i]->rotation, .2f * tag, 1e-5f);
        assert_float_equal(checked_maps[i]->center.x, .25f, 1e-6f);
        assert_float_equal(checked_maps[i]->center.y, .75f, 1e-6f);
    }
    for (size_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        const float tag = (float)(SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH + i + 1U);
        assert_float_equal(m->pbr.layer_maps[i].offset.x, tag, 1e-6f);
        assert_float_equal(m->pbr.layer_maps[i].scale.x, 3.f, 1e-6f);
        assert_float_equal(m->pbr.layer_maps[i].rotation, .2f * tag, 1e-5f);
        assert_float_equal(m->pbr.layer_maps[i].center.y, .75f, 1e-6f);
    }
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        const float tag = (float)(SULFUR_ANIMATION_TEXTURE_REFLECTION_SPHERE + i + 1U);
        assert_float_equal(m->reflection_maps[i].offset.x, tag, 1e-6f);
        assert_float_equal(m->reflection_maps[i].scale.y, 4.f, 1e-6f);
        assert_float_equal(m->reflection_maps[i].rotation, .2f * tag, 1e-5f);
    }

    const sulfur_animation_track rot_track = scalar_track(keys, (sulfur_vec4f){.5f, 0, 0, 0}, (sulfur_vec4f){.5f, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_SHARED_LIGHT, 0U, 0U,
        SULFUR_ANIMATION_TEXTURE_DIFFUSE, SULFUR_ANIMATION_TEXTURE_ROTATION, &rot_track, 0.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 1U, 0U,
        SULFUR_ANIMATION_TEXTURE_METALLIC, SULFUR_ANIMATION_TEXTURE_ROTATION, &rot_track, 0.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 2U, 0U,
        SULFUR_ANIMATION_TEXTURE_NORMAL, SULFUR_ANIMATION_TEXTURE_ROTATION, &rot_track, 0.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_animation_track nan_track = scalar_track(keys, (sulfur_vec4f){NAN, 0, 0, 0}, (sulfur_vec4f){NAN, 0, 0, 0});
    assert_int_equal(sulfur_animation_apply_texture_transform(instance, SULFUR_ANIMATION_SHARED_MATERIAL, 0U, 0U,
        SULFUR_ANIMATION_TEXTURE_DIFFUSE, SULFUR_ANIMATION_TEXTURE_ROTATION, &nan_track, 0.0),
        SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
}

static void test_clip_property_animation(void **state)
{
    (void)state;
    const sulfur_scene_camera camera = {
        .vertical_fov = .6f, .near_plane = .1f, .far_plane = 1.f, .aspect = 1.f,
        .forward = {0, 0, -1}, .up = {0, 1, 0},
    };
    sulfur_scene_light spot = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    spot.inner_cone = .1f;
    spot.outer_cone = .2f;
    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    material.pbr.roughness = .2f;
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].camera = 0U;
    nodes[1].light = 0U;
    const sulfur_scene_asset asset = {
        .nodes = nodes, .node_count = 2U, .cameras = &camera, .camera_count = 1U,
        .lights = &spot, .light_count = 1U, .materials = &material, .material_count = 1U,
    };
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(&asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(&asset, &second), SULFUR_STATUS_SUCCESS);

    sulfur_animation_key near_keys[2], far_keys[2], aspect_keys[2];
    sulfur_animation_key inner_keys[2], outer_keys[2], base_keys[2], rough_keys[2], rot_keys[2];
    const sulfur_animation_track clip_a_tracks[] = {
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = near_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_CAMERA, .appearance_property = SULFUR_ANIMATION_CAMERA_NEAR_PLANE},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = far_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_CAMERA, .appearance_property = SULFUR_ANIMATION_CAMERA_FAR_PLANE},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = aspect_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_CAMERA, .appearance_property = SULFUR_ANIMATION_CAMERA_ASPECT},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = inner_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_LIGHT, .appearance_property = SULFUR_ANIMATION_LIGHT_INNER_CONE},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = outer_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_LIGHT, .appearance_property = SULFUR_ANIMATION_LIGHT_OUTER_CONE},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = base_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL, .appearance_property = SULFUR_ANIMATION_MATERIAL_BASE_COLOR},
        {.target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = rough_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL, .appearance_property = SULFUR_ANIMATION_MATERIAL_ROUGHNESS},
        {.target = SULFUR_ANIMATION_TEXTURE_TRANSFORM, .index = 0U, .keys = rot_keys, .key_count = 2U,
            .appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL,
            .texture_binding = SULFUR_ANIMATION_TEXTURE_DIFFUSE, .texture_property = SULFUR_ANIMATION_TEXTURE_ROTATION},
    };
    scalar_track(near_keys, (sulfur_vec4f){.1f, 0, 0, 0}, (sulfur_vec4f){2.f, 0, 0, 0});
    scalar_track(far_keys, (sulfur_vec4f){1.f, 0, 0, 0}, (sulfur_vec4f){10.f, 0, 0, 0});
    scalar_track(aspect_keys, (sulfur_vec4f){1.f, 0, 0, 0}, (sulfur_vec4f){2.f, 0, 0, 0});
    scalar_track(inner_keys, (sulfur_vec4f){.1f, 0, 0, 0}, (sulfur_vec4f){.5f, 0, 0, 0});
    scalar_track(outer_keys, (sulfur_vec4f){.2f, 0, 0, 0}, (sulfur_vec4f){.7f, 0, 0, 0});
    scalar_track(base_keys, (sulfur_vec4f){.2f, .4f, .6f, .8f}, (sulfur_vec4f){.6f, .8f, 1.f, .4f});
    scalar_track(rough_keys, (sulfur_vec4f){.2f, 0, 0, 0}, (sulfur_vec4f){.8f, 0, 0, 0});
    scalar_track(rot_keys, (sulfur_vec4f){0.f, 0, 0, 0}, (sulfur_vec4f){1.f, 0, 0, 0});
    const sulfur_animation_clip clip_a = {.tracks = clip_a_tracks, .track_count = 8U, .end = 1.0};

    sulfur_animation_key rough_b_keys[2];
    scalar_track(rough_b_keys, (sulfur_vec4f){.6f, 0, 0, 0}, (sulfur_vec4f){.6f, 0, 0, 0});
    const sulfur_animation_track clip_b_track = {
        .target = SULFUR_ANIMATION_APPEARANCE, .index = 0U, .keys = rough_b_keys, .key_count = 2U,
        .appearance_target = SULFUR_ANIMATION_SHARED_MATERIAL, .appearance_property = SULFUR_ANIMATION_MATERIAL_ROUGHNESS,
    };
    const sulfur_animation_clip clip_b = {.tracks = &clip_b_track, .track_count = 1U, .end = 1.0};

    const sulfur_animation_sample s_end = {.clip = &clip_a, .time = 1.0};
    const sulfur_animation_sample s_mid = {.clip = &clip_a, .time = .5};
    const sulfur_animation_sample s_b = {.clip = &clip_b, .time = 0.0};
    assert_int_equal(sulfur_animation_apply(first, &s_end, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_animation_apply(second, &s_mid, NULL, 0.f), SULFUR_STATUS_SUCCESS);

    const sulfur_scene_camera *c = NULL;
    const sulfur_scene_light *l = NULL;
    const sulfur_mesh_material *m = NULL;
    assert_int_equal(sulfur_scene_instance_get_camera(first, 0U, &c), SULFUR_STATUS_SUCCESS);
    assert_float_equal(c->near_plane, 2.f, 1e-6f);
    assert_float_equal(c->far_plane, 10.f, 1e-6f);
    assert_float_equal(c->aspect, 2.f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_light(first, 0U, &l), SULFUR_STATUS_SUCCESS);
    assert_float_equal(l->inner_cone, .5f, 1e-6f);
    assert_float_equal(l->outer_cone, .7f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_shared_material(first, 0U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->diffuse.x, .6f, 1e-6f);
    assert_float_equal(m->opacity, .4f, 1e-6f);
    assert_float_equal(m->pbr.roughness, .8f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, 1.f, 1e-6f);

    assert_int_equal(sulfur_scene_instance_get_camera(second, 0U, &c), SULFUR_STATUS_SUCCESS);
    assert_float_equal(c->near_plane, 1.05f, 1e-5f);
    assert_float_equal(c->far_plane, 5.5f, 1e-5f);
    assert_int_equal(sulfur_scene_instance_get_shared_material(second, 0U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->pbr.roughness, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, .5f, 1e-6f);

    assert_int_equal(sulfur_animation_apply(first, &s_end, &s_b, .5f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_shared_material(first, 0U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->pbr.roughness, .7f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, .5f, 1e-6f);

    const sulfur_animation_layer layers[] = {{s_mid, 1.f}, {s_b, 3.f}};
    assert_int_equal(sulfur_animation_apply_layers(second, layers, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_shared_material(second, 0U, &m), SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->pbr.roughness, .575f, 1e-6f);

    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_policy), cmocka_unit_test(test_shared_animation),
        cmocka_unit_test(test_shared_interpolator), cmocka_unit_test(test_frame_player),
        cmocka_unit_test(test_skin_weight_tables), cmocka_unit_test(test_discrete_sequence),
        cmocka_unit_test(test_camera_property_animation), cmocka_unit_test(test_light_property_animation),
        cmocka_unit_test(test_material_and_texture_animation), cmocka_unit_test(test_clip_property_animation)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
