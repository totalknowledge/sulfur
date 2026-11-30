#include <sulfur/graphics.h>
#include <sulfur/math.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/scene.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>

enum { SIDE = 33 };

struct fixture {
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_geometry *quad;
};

static int setup(void **state)
{
    static struct fixture fixture;
    fixture = (struct fixture){0};
    *state = &fixture;
    assert_int_equal(sulfur_graphics_context_create(&fixture.context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture.context, SIDE, SIDE, &fixture.target),
        SULFUR_STATUS_SUCCESS);
    const float positions[] = {-1,-1, 1,-1, 1,1, -1,1};
    const float uv[] = {0,0, 1,0, 1,1, 0,1};
    const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_graphics_geometry_desc desc = {.positions = positions, .position_components = 2U,
        .vertex_count = 4U, .indices = indices, .index_count = 6U, .normals = normals, .texcoords = uv};
    assert_int_equal(sulfur_graphics_geometry_create(fixture.context, &desc, &fixture.quad), SULFUR_STATUS_SUCCESS);
    return 0;
}

static int teardown(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_target_destroy(fixture->target);
    assert_int_equal(sulfur_graphics_geometry_destroy(fixture->quad), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(fixture->context), SULFUR_STATUS_SUCCESS);
    return 0;
}

static sulfur_vec4f read_center(const struct fixture *fixture)
{
    float pixels[SIDE * SIDE * 4U];
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4U), SULFUR_STATUS_SUCCESS);
    const float *p = pixels + 4U * ((SIDE / 2U) * SIDE + SIDE / 2U);
    return (sulfur_vec4f){p[0],p[1],p[2],p[3]};
}

static sulfur_vec4f shade(const struct fixture *fixture, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting)
{
    const sulfur_mat4f transform = sulfur_mat4f_identity();
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, material, lighting,
        transform, transform, transform, (sulfur_graphics_depth_state){0}), SULFUR_STATUS_SUCCESS);
    return read_center(fixture);
}

static sulfur_vec4f background(const struct fixture *fixture, sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_settings *settings, sulfur_mat4f view, sulfur_mat4f projection)
{
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_environment(fixture->target, environment, settings, view, projection, 0,
        SULFUR_GRAPHICS_TONE_MAP_NONE), SULFUR_STATUS_SUCCESS);
    if (settings->background_visible) assert_int_equal(sulfur_graphics_environment_destroy(environment), SULFUR_STATUS_RESOURCE_BUSY);
    return read_center(fixture);
}

static float rectangle_reference(float distance)
{
    double integral = 0.0;
    for (unsigned y = 0; y < 512U; ++y) {
        for (unsigned x = 0; x < 512U; ++x) {
            const double px = (x + 0.5) / 512.0 - 0.5;
            const double py = (y + 0.5) / 512.0 - 0.5;
            const double r2 = distance * distance + px * px + py * py;
            integral += distance * distance / (r2 * r2);
        }
    }
    return (float)(integral / (512.0 * 512.0));
}

static void test_configuration(void **state)
{
    (void)state;
    sulfur_graphics_light area = {.type = SULFUR_GRAPHICS_LIGHT_AREA, .color = {1,1,1}, .intensity = 1.f,
        .direction = {0,0,-1}, .up = {0,100,0}, .width = 2.f, .height = 3.f, .radius = 1.f};
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_SUCCESS);
    area.up = area.direction;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_INVALID_ARGUMENT);
    area.area_shape = SULFUR_GRAPHICS_AREA_SPHERE;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_SUCCESS);
    area.radius = -1.f;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_INVALID_ARGUMENT);
    area.radius = 1.f;
    area.area_samples = 25U;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_INVALID_ARGUMENT);
    area.area_samples = 64U;
    area.intensity = NAN;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_INVALID_ARGUMENT);
    area.intensity = 1.f;
    area.shadow_view_count = 1U;
    assert_int_equal(sulfur_graphics_light_validate(&area), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_graphics_shadow_views(&area, NULL, NULL, NULL, 1U), SULFUR_STATUS_UNSUPPORTED);
    sulfur_graphics_environment_source source = {.color = {2,1,.5f}};
    sulfur_graphics_environment_quality quality = {.face_size = 32U, .diffuse_size = 8U};
    assert_int_equal(sulfur_graphics_environment_validate(&source,&quality), SULFUR_STATUS_SUCCESS);
    quality.face_size = 31U;
    assert_int_equal(sulfur_graphics_environment_validate(&source,&quality), SULFUR_STATUS_INVALID_RANGE);
    quality.face_size = 32U;
    quality.max_gpu_bytes = 1U;
    assert_int_equal(sulfur_graphics_environment_validate(&source,&quality), SULFUR_STATUS_INVALID_RANGE);
    quality.max_gpu_bytes = 0U;
    quality.max_sample_evaluations = 1U;
    assert_int_equal(sulfur_graphics_environment_validate(&source,&quality), SULFUR_STATUS_INVALID_RANGE);
    source.color.x = NAN;
    assert_int_equal(sulfur_graphics_environment_validate(&source,NULL), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_area(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_LAMBERT), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    sulfur_graphics_light lights[] = {{.type = SULFUR_GRAPHICS_LIGHT_AREA, .enabled = true,
        .color = {1,1,1}, .intensity = .25f, .position = {0,0,2}, .direction = {0,0,-1}, .up = {0,1,0},
        .width = 1.f, .height = 1.f, .radius = .5f, .area_samples = 256U}, {0}};
    sulfur_graphics_lighting lighting = {.lights = lights, .light_count = 1U};
    const float pi = 3.14159265f;
    const float reference[] = {rectangle_reference(2.f), pi * .25f / 4.25f, pi * .25f / 4.f};
    for (unsigned shape = 0U; shape < 3U; ++shape) {
        lights[0].area_shape = (sulfur_graphics_area_shape)shape;
        assert_float_equal(shade(fixture, &material, &lighting).x, .25f * reference[shape], .0003f);
    }
    lights[0].area_shape = SULFUR_GRAPHICS_AREA_DISK;
    lights[0].radius = 1.f;
    assert_float_equal(shade(fixture,&material,&lighting).x, .25f*pi/5.f, .0007f);
    lights[0].position.z = 4.f;
    assert_float_equal(shade(fixture,&material,&lighting).x, .25f*pi/17.f, .0003f);
    lights[0].radius = .5f;
    lights[0].position.z = 2.f;
    lights[0].area_shape = SULFUR_GRAPHICS_AREA_RECTANGLE;
    lights[0].area_samples = 4U;
    const float coarse = shade(fixture, &material, &lighting).x;
    lights[0].area_samples = 256U;
    assert_true(fabsf(shade(fixture, &material, &lighting).x - .25f * reference[0]) < fabsf(coarse - .25f * reference[0]));
    lights[0].direction.z = 1.f;
    assert_float_equal(shade(fixture, &material, &lighting).x, 0.f, .00001f);
    lights[0].area_double_sided = true;
    assert_float_equal(shade(fixture, &material, &lighting).x, .25f * reference[0], .0003f);
    lights[0].range = 1.f;
    assert_float_equal(shade(fixture, &material, &lighting).x, 0.f, .00001f);
    lights[0].range = 0.f;
    lights[0].area_shape = SULFUR_GRAPHICS_AREA_DISK;
    lights[0].position.z = .0001f;
    assert_float_equal(shade(fixture, &material, &lighting).x, .25f * pi, .002f);
    lights[0].position.z = 2.f;
    lights[0].color = (sulfur_vec3f){1,0,0};
    lights[1] = lights[0];
    lights[1].color = (sulfur_vec3f){0,1,0};
    lighting.light_count = 2U;
    const sulfur_vec4f both = shade(fixture, &material, &lighting);
    assert_float_equal(both.x, .25f * reference[1], .0003f);
    assert_float_equal(both.y, both.x, .00001f);
    assert_float_equal(both.z, 0.f, .00001f);
    assert_int_equal(sulfur_graphics_lit_material_init(&material,SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){0};
    material.specular_reflectance = .5f;
    lighting.light_count = 1U;
    material.roughness = .28f;
    const float narrow = shade(fixture,&material,&lighting).x;
    material.roughness = .9f;
    const float broad = shade(fixture,&material,&lighting).x;
    assert_true(isfinite(narrow) && narrow > 3.f * broad && broad > 0.f);
    assert_int_equal(sulfur_graphics_lit_material_init(&material,SULFUR_GRAPHICS_SHADING_LAMBERT), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    lights[0].radius = 1e12f;
    lights[0].position.z = 1e-12f;
    assert_float_equal(shade(fixture,&material,&lighting).x,.25f*pi,.002f);
    lights[0].radius = 1e-12f;
    lights[0].position.z = 1e12f;
    assert_float_equal(shade(fixture,&material,&lighting).x,0.f,.0001f);

}

static void test_primitive_render(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_primitive_plane_desc plane = {.width=2,.height=2,.x_segments=3,.y_segments=2,
        .normal={0,0,1},.up={0,1,0}};
    const sulfur_primitive_options options = {.vertex_colors=true,.color={1,0,0,1}};
    sulfur_primitive_mesh *primitive = NULL;
    assert_int_equal(sulfur_primitive_plane(&plane,&options,&primitive), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_section section;
    sulfur_mesh_asset asset;
    assert_int_equal(sulfur_mesh_asset_from_primitive(primitive, &section, 1U, &asset), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context, &asset, &mesh), SULFUR_STATUS_SUCCESS);
    sulfur_primitive_mesh_destroy(primitive);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_mesh_draw draw = {.model=identity,.view=identity,.projection=identity,.unlit=true};
    assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(fixture->target,mesh,&draw), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x,1.f,.0001f);
    assert_float_equal(pixel.y,0.f,.0001f);
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);
}

static void test_relative_scene_render(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3d origin = {1e12, -1e12, 0};
    const sulfur_reference_frame frame = {.origin = origin, .orientation = {0,0,0,1}, .units = 1};
    const sulfur_coordinate_system spherical = {.kind = SULFUR_COORDINATE_SPHERICAL};
    sulfur_scene_node node = sulfur_scene_node_default();
    node.local = sulfur_transform_scale_f32((sulfur_vec3f){.2f,.2f,1.f});
    node.placement = (sulfur_scene_placement){.enabled = true, .position = {.5, SULFUR_MATH_PI_F64 / 2, 0},
        .coordinates = &spherical, .frame = &frame};
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1.f,.25f,.1f};
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .intensity = 1.f,
        .color = {1,1,1}, .enabled = true};
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1};
    for (unsigned i = 0U; i < 2U; ++i) {
        sulfur_mat4f model;
        assert_int_equal(sulfur_scene_instance_get_render_transform(instance, 0, origin, &model), SULFUR_STATUS_SUCCESS);
        assert_float_equal(model.m[3], i == 0U ? .5f : 0.f, 1e-7f);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &material, &lighting,
            model, identity, identity, (sulfur_graphics_depth_state){0}), SULFUR_STATUS_SUCCESS);
        const sulfur_vec4f pixel = read_center(fixture);
        if (i == 0U) {
            assert_float_equal(pixel.x, 0.f, 1e-7f);
            node.placement.position.x = 0.0;
            assert_int_equal(sulfur_scene_instance_set_placement(instance, 0, &node.placement), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
        } else {
            assert_true(pixel.x > .05f && pixel.x > pixel.y);
        }
    }
    sulfur_scene_instance_destroy(instance);
}

static void test_scene_light_profiles(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[1].parent = 0U;
    nodes[1].light = 0U;
    const sulfur_vec3d origin = {1e12, -1e12, 1e12};
    sulfur_scene_light source = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    source.color = (sulfur_vec3f){.5f, .5f, .5f};
    source.profile.color_encoding = SULFUR_COLOR_LINEAR;
    source.position.z = 2.;
    source.position.x = .00001;
    source.scope = SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3U, .lights = &source, .light_count = 1U, .unit_meters = 1.};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_root_f64(instance, sulfur_transform_translation_f64(origin)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light light;
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 2U, origin, &light), SULFUR_STATUS_SUCCESS);
    assert_false(light.enabled);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 0U, origin, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(light.position.x, .00001f, 1e-9f);
    assert_float_equal(light.position.z, 2.f, 1e-7f);

    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_SHADING_LAMBERT), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1U};
    const sulfur_light_attenuation models[] = {SULFUR_LIGHT_INVERSE_SQUARE, SULFUR_LIGHT_CONSTANT,
        SULFUR_LIGHT_INVERSE_LINEAR, SULFUR_LIGHT_INVERSE_CUBIC, SULFUR_LIGHT_POLYNOMIAL,
        SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE};
    const float factors[] = {.25f, 1.f, .5f, .125f, 1.f / 7.f, .25f * 15.f / 16.f};
    for (size_t i = 0U; i < sizeof(models) / sizeof(models[0]); ++i) {
        source.profile.attenuation = models[i];
        source.profile.coefficients = (sulfur_vec3f){1,1,1};
        source.range = 4.f;
        assert_int_equal(sulfur_scene_instance_set_light(instance, 0U, &source), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 0U, origin, &light), SULFUR_STATUS_SUCCESS);
        assert_float_equal(shade(fixture, &material, &lighting).x, .5f * factors[i], 1e-4f);
    }

    source.type = SULFUR_LIGHT_SPOT;
    source.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    source.position = (sulfur_vec3d){0,0,2};
    source.inner_cone = .2f;
    source.outer_cone = .6f;
    source.direction = (sulfur_vec3f){sinf(.4f), 0, -cosf(.4f)};
    for (unsigned i = 0U; i < 3U; ++i) {
        source.profile.falloff = (sulfur_spot_falloff)i;
        assert_int_equal(sulfur_scene_instance_set_light(instance, 0U, &source), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 0U, origin, &light), SULFUR_STATUS_SUCCESS);
        const float ramp = (cosf(.4f) - cosf(.6f)) / (cosf(.2f) - cosf(.6f));
        const float falloff = i == 0U ? ramp*ramp*(3.f - 2.f*ramp) : i == 1U ? .5f : ramp*ramp;
        assert_float_equal(shade(fixture, &material, &lighting).x, .5f * falloff, 2e-4f);
    }

    source.type = SULFUR_LIGHT_POINT;
    source.range = 0.f;
    source.profile.attenuation = SULFUR_LIGHT_INVERSE_SQUARE;
    source.profile.intensity_unit = SULFUR_LIGHT_INTENSITY_CANDELA;
    assert_int_equal(sulfur_scene_instance_set_light(instance, 0U, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 0U, origin, &light), SULFUR_STATUS_SUCCESS);
    const float meters = shade(fixture, &material, &lighting).x;
    sulfur_scene_instance_destroy(instance);
    asset.unit_meters = .01;
    source.position.z = 200.;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1U, 0U, (sulfur_vec3d){0}, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(shade(fixture, &material, &lighting).x, meters, 1e-5f);
    sulfur_scene_instance_destroy(instance);
}

static void test_scene_material_updates(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f positions[] = {{-1,-1,0}, {1,-1,0}, {1,1,0}, {-1,1,0}};
    const sulfur_vec3f normals[] = {{0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6U, .material = 0U};
    sulfur_mesh_material authored = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    authored.color_encoding = SULFUR_COLOR_LINEAR;
    authored.diffuse = (sulfur_vec3f){.5f, .15f, .05f};
    sulfur_scene_mesh mesh = {.geometry = {.positions = positions, .normals = normals, .indices = indices,
        .vertex_count = 4U, .index_count = 6U, .sections = &section, .section_count = 1U,
        .materials = &authored, .material_count = 1U}};
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = 0U;
    const sulfur_environment_source source = {.color = {2.f,1.f,1.f}};
    sulfur_scene_environment environment = sulfur_scene_environment_default(&source);
    environment.quality = (sulfur_environment_quality){.face_size=4U,.diffuse_size=2U,.diffuse_samples=16U,.specular_samples=16U};
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1U, .meshes = &mesh, .mesh_count = 1U,
        .materials = &authored, .material_count = 1U, .environment = &environment};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *graphics, *variant;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context, &mesh.geometry, &graphics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create_occurrence_variant(graphics, instance, 0U, &variant), SULFUR_STATUS_SUCCESS);
    assert_null(variant);

    sulfur_mesh_material edited = authored;
    edited.opacity = .3f;
    edited.coverage = SULFUR_COVERAGE_MASKED;
    assert_int_equal(sulfur_scene_instance_set_shared_material(instance, 0U, &edited), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create_occurrence_variant(graphics, instance, 0U, &variant), SULFUR_STATUS_SUCCESS);
    assert_non_null(variant);
    uint64_t bytes;
    assert_int_equal(sulfur_graphics_mesh_get_allocation(variant, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(bytes, 0U);
    assert_int_equal(sulfur_graphics_mesh_destroy(graphics), SULFUR_STATUS_RESOURCE_BUSY);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_mesh_draw draw = {.model = identity, .view = identity, .projection = identity};
    for (unsigned i = 0U; i < 3U; ++i) {
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_mesh(fixture->target, variant, &draw), SULFUR_STATUS_SUCCESS);
        const float expected[] = {0.f, .5f, .15f};
        assert_float_equal(read_center(fixture).x, expected[i], 1e-5f);
        edited.coverage = i == 0U ? SULFUR_COVERAGE_OPAQUE : SULFUR_COVERAGE_BLENDED;
        assert_int_equal(sulfur_scene_instance_set_occurrence_material(instance, 0U, 0U, &edited), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_mesh_update_occurrence_variant(variant, instance, 0U), SULFUR_STATUS_SUCCESS);
    }
    const sulfur_animation_key keys[] = {{.time = 0., .value = {.2f, 0, 0, 0}}, {.time = 1., .value = {.6f, 0, 0, 0}}};
    const sulfur_animation_track track = {.target = SULFUR_ANIMATION_SCALAR, .keys = keys, .key_count = 2U};
    assert_int_equal(sulfur_animation_apply_appearance(instance, SULFUR_ANIMATION_OCCURRENCE_MATERIAL, 0U, 0U,
        SULFUR_ANIMATION_MATERIAL_OPACITY, &track, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_update_occurrence_variant(variant, instance, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material prepared;
    assert_int_equal(sulfur_graphics_mesh_get_material(variant, 0U, &prepared), SULFUR_STATUS_SUCCESS);
    assert_float_equal(prepared.surface.opacity, .4f, 1e-6f);

    sulfur_graphics_environment *map;
    assert_int_equal(sulfur_graphics_scene_environment_create(fixture->context, instance, &map), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lighting lighting = {0};
    assert_int_equal(sulfur_graphics_scene_environment_lighting(instance, map, &lighting), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(lighting.environment_map, map);
    sulfur_graphics_environment_stats before, after;
    assert_int_equal(sulfur_graphics_environment_get_stats(map, &before), SULFUR_STATUS_SUCCESS);
    environment.settings.background_visible = true;
    environment.settings.diffuse_intensity = 0.f;
    assert_int_equal(sulfur_scene_instance_set_environment(instance, &environment), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_environment_lighting(instance, map, &lighting), SULFUR_STATUS_SUCCESS);
    assert_true(lighting.environment_settings->background_visible);
    assert_float_equal(lighting.environment_settings->diffuse_intensity, 0.f, 0.f);
    assert_int_equal(sulfur_graphics_environment_get_stats(map, &after), SULFUR_STATUS_SUCCESS);
    assert_int_equal(before.image_bytes, after.image_bytes);
    assert_true(before.diffuse_ms == after.diffuse_ms);
    assert_int_equal(sulfur_graphics_environment_destroy(map), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(variant), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(graphics), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
}

static void test_pregenerated_environment(void **state)
{
    (void)state;
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_environment *first = NULL, *second = NULL;
    const sulfur_graphics_environment_source source = {.color = {1,1,1}};
    const sulfur_graphics_environment_quality quality = {.face_size=4,.diffuse_size=2,.diffuse_samples=16,.specular_samples=16};
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_create(context,&source,&quality,&first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_create(context,&source,&quality,&second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_graphics_environment_stats stats;
    assert_int_equal(sulfur_graphics_environment_get_stats(second,&stats), SULFUR_STATUS_SUCCESS);
    assert_float_equal(stats.brdf_ms,0.f,.0001f);
    assert_int_equal(sulfur_graphics_environment_destroy(second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_destroy(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_environment(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_graphics_environment_quality quality = {.face_size = 16U, .diffuse_size = 8U,
        .diffuse_samples = 128U, .specular_samples = 128U};
    sulfur_graphics_environment *environment = NULL;
    sulfur_graphics_environment_source source = {.type = SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM, .color = {4,1,.25f}};
    assert_int_equal(sulfur_graphics_environment_create(fixture->context, &source, &quality, &environment), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment_stats stats;
    assert_int_equal(sulfur_graphics_environment_get_stats(environment, &stats), SULFUR_STATUS_SUCCESS);
    assert_true(stats.image_bytes > 0 && stats.shared_brdf_bytes > 0);
    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    settings.background_visible = true;
    const sulfur_vec4f sky = background(fixture, environment, &settings, identity, identity);
    assert_float_equal(sky.x, 4.f, .0001f);
    assert_float_equal(sky.y, 1.f, .0001f);
    assert_float_equal(sky.z, .25f, .0001f);
    settings.background_visible = false;
    assert_float_equal(background(fixture, environment, &settings, identity, identity).x, 0.f, .0001f);
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_LAMBERT), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    sulfur_graphics_lighting lighting = {.environment_map = environment, .environment_settings = &settings};
    assert_float_equal(shade(fixture, &material, &lighting).x, 4.f, .0001f);
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    material.roughness = .045f;
    material.metallic = 1.f;
    assert_float_equal(shade(fixture, &material, &lighting).x, 4.f, .02f);
    material.occlusion = 0.f;
    const sulfur_graphics_light sun = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .direction = {0,0,-1},
        .color = {0,1,0}, .intensity = .003f, .enabled = true};
    lighting.lights = &sun;
    lighting.light_count = 1U;
    const sulfur_vec4f shadowed = shade(fixture, &material, &lighting);
    assert_float_equal(shadowed.x, 0.f, .0001f);
    assert_true(shadowed.y > 0.1f);

    float cube[6][4] = {{1,0,0,1},{2,0,0,1},{3,0,0,1},{4,0,0,1},{5,0,0,1},{6,0,0,1}};
    source = (sulfur_graphics_environment_source){.type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
        .encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR, .width = 1, .height = 1,
        .pixels = cube, .byte_count = sizeof(cube)};
    assert_int_equal(sulfur_graphics_environment_replace(environment, &source, &quality), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_get_stats(environment, &stats), SULFUR_STATUS_SUCCESS);
    assert_float_equal(stats.brdf_ms, 0.f, .0001f);
    settings.background_visible = true;
    assert_float_equal(background(fixture, environment, &settings, identity, identity).x, 6.f, .0001f);
    settings.orientation = (sulfur_mat3f){{0,0,-1, 0,1,0, 1,0,0}};
    assert_float_equal(background(fixture, environment, &settings, identity, identity).x, 1.f, .0001f);
    sulfur_mat4f perspective;
    assert_int_equal(sulfur_transform_perspective_f32(1.f, 1.f, .1f, 20.f, &perspective), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f translated = sulfur_transform_translation_f32((sulfur_vec3f){7,2,-9});
    assert_float_equal(background(fixture, environment, &settings, translated, perspective).x, 1.f, .0001f);

    const sulfur_mat3f rotations[] = {
        {{0,0,-1, 0,1,0, 1,0,0}}, {{0,0,1, 0,1,0, -1,0,0}},
        {{1,0,0, 0,0,-1, 0,1,0}}, {{1,0,0, 0,0,1, 0,-1,0}},
        {{-1,0,0, 0,1,0, 0,0,-1}}, {{1,0,0, 0,1,0, 0,0,1}},
    };
    for (unsigned i = 0U; i < 6U; ++i) {
        settings.orientation = rotations[i];
        assert_float_equal(background(fixture,environment,&settings,identity,identity).x, (float)(i+1U), .0001f);
    }
    const float d = .70710678f;
    settings.orientation = (sulfur_mat3f){{d,0,-d, 0,1,0, d,0,d}};
    const float seam = background(fixture,environment,&settings,identity,identity).x;
    assert_float_equal(seam, 3.5f, .025f);

    for (unsigned i = 0; i < 6; ++i) cube[i][0] = 0.f;
    cube[4][0] = 6.f;
    cube[0][1] = 10.f;
    assert_int_equal(sulfur_graphics_environment_replace(environment, &source, &quality), SULFUR_STATUS_SUCCESS);
    settings = sulfur_graphics_environment_default_settings();
    lighting.light_count = 0U;
    material.occlusion = 1.f;
    material.metallic = 1.f;
    material.roughness = .045f;
    const sulfur_vec4f polished = shade(fixture,&material,&lighting);
    assert_true(polished.x > 5.9f && polished.y < .02f);
    material.roughness = 1.f;
    assert_true(shade(fixture,&material,&lighting).x < polished.x * .65f);
    sulfur_graphics_texture *normal = NULL;
    const uint8_t normal_bytes[] = {218,128,218,255};
    assert_int_equal(sulfur_graphics_texture_create(fixture->context,1,1,normal_bytes,&normal), SULFUR_STATUS_SUCCESS);
    material.roughness = .045f;
    material.normal_map.texture = normal;
    const sulfur_vec4f perturbed = shade(fixture,&material,&lighting);
    assert_true(perturbed.x < .1f && perturbed.y > 8.f);
    assert_int_equal(sulfur_graphics_texture_destroy(normal), SULFUR_STATUS_SUCCESS);
    material.normal_map.texture = NULL;
    settings.specular_intensity = 0.f;
    assert_float_equal(shade(fixture,&material,&lighting).x, 0.f, .0001f);
    material.metallic = 0.f;
    assert_true(shade(fixture,&material,&lighting).x > .5f);
    settings.background_visible = true;

    const uint8_t rgba[] = {128, 255, 0, 255};
    source = (sulfur_graphics_environment_source){.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA,
        .width = 1U, .height = 1U, .pixels = rgba, .byte_count = sizeof(rgba)};
    assert_int_equal(sulfur_graphics_environment_replace(environment, &source, &quality), SULFUR_STATUS_SUCCESS);
    assert_float_equal(background(fixture, environment, &settings, identity, identity).x, .21586f, .0001f);
    sulfur_graphics_texture *texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create(fixture->context, 1, 1, rgba, &texture), SULFUR_STATUS_SUCCESS);
    source = (sulfur_graphics_environment_source){.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA, .texture = texture};
    assert_int_equal(sulfur_graphics_environment_replace(environment, &source, &quality), SULFUR_STATUS_SUCCESS);
    assert_float_equal(background(fixture, environment, &settings, identity, identity).x, .21586f, .001f);
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);
    enum { PANO_W = 64, PANO_H = 32 };
    float panorama[PANO_H][PANO_W][4];
    for (unsigned y = 0U; y < PANO_H; ++y) {
        const float polar = SULFUR_MATH_PI_F32 * ((float)y + .5f) / PANO_H;
        for (unsigned x = 0U; x < PANO_W; ++x) {
            const float azimuth = 2.f * SULFUR_MATH_PI_F32 * (((float)x + .5f) / PANO_W - .5f);
            panorama[y][x][0] = 2.f + sinf(polar)*cosf(azimuth);
            panorama[y][x][1] = 2.f + cosf(polar);
            panorama[y][x][2] = 2.f + sinf(polar)*sinf(azimuth);
            panorama[y][x][3] = 1.f;
        }
    }
    source = (sulfur_graphics_environment_source){.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA,
        .encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR, .width = PANO_W, .height = PANO_H,
        .pixels = panorama, .byte_count = sizeof(panorama)};
    assert_int_equal(sulfur_graphics_environment_replace(environment,&source,&quality), SULFUR_STATUS_SUCCESS);
    const float directions[][3] = {{3,2,2},{1,2,2},{2,3,2},{2,1,2},{2,2,3},{2,2,1}};
    for (unsigned i = 0U; i < 6U; ++i) {
        settings.orientation = rotations[i];
        const sulfur_vec4f measured = background(fixture,environment,&settings,identity,identity);
        assert_float_equal(measured.x,directions[i][0],.02f);
        assert_float_equal(measured.y,directions[i][1],.02f);
        assert_float_equal(measured.z,directions[i][2],.02f);
    }
    settings.orientation = (sulfur_mat3f){0};
    assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target,(sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_environment(fixture->target,environment,&settings,identity,identity,0.f,
        SULFUR_GRAPHICS_TONE_MAP_NONE), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_destroy(environment), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_configuration),
        cmocka_unit_test_setup_teardown(test_scene_light_profiles, setup, teardown),
        cmocka_unit_test_setup_teardown(test_scene_material_updates, setup, teardown),
        cmocka_unit_test(test_pregenerated_environment),
        cmocka_unit_test_setup_teardown(test_primitive_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_relative_scene_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_area, setup, teardown),
        cmocka_unit_test_setup_teardown(test_environment, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
