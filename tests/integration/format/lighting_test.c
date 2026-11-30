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
        cmocka_unit_test(test_pregenerated_environment),
        cmocka_unit_test_setup_teardown(test_primitive_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_relative_scene_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_area, setup, teardown),
        cmocka_unit_test_setup_teardown(test_environment, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
