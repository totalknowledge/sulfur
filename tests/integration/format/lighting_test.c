#define _POSIX_C_SOURCE 200809L

#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/graphics.h>
#include <sulfur/math.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/scene.h>

#include "graphics/graphics_internal.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#include <time.h>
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
    const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 2U,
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

static sulfur_vec4f render_optics(const struct fixture *fixture, const sulfur_graphics_lit_material *material,
    sulfur_mat4f model, bool split_background)
{
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    const float background = split_background ? 0.f : 1.f;
    assert_int_equal(sulfur_graphics_clear(fixture->target,
        (sulfur_graphics_color){background, background, background, 1.f}), SULFUR_STATUS_SUCCESS);
    if (split_background) {
        const float edge = SIDE * .45f;
        assert_int_equal(sulfur_graphics_fill_rect(fixture->target, edge, 0.f, SIDE - edge, SIDE,
            (sulfur_graphics_color){1,1,1,1}), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, material, NULL,
        model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    return read_center(fixture);
}

static void test_optical_material_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    material.roughness = 0.f;
    sulfur_pbr_optics *optics = &material.layers.optics;
    optics->transmission = 1.f;
    sulfur_vec4f pixel = render_optics(fixture, &material, identity, false);
    assert_float_equal(pixel.x, .96f, .001f);
    assert_float_equal(pixel.w, 1.f, .001f);
    optics->thickness = .5f;
    optics->attenuation_distance = 1.f;
    optics->attenuation_color = (sulfur_vec3f){.25f, .5f, 1.f};
    const sulfur_mat4f scaled = sulfur_transform_scale_f32((sulfur_vec3f){2,2,2});
    pixel = render_optics(fixture, &material, scaled, false);
    assert_float_equal(pixel.x, .24f, .001f);
    assert_float_equal(pixel.y, .48f, .001f);
    assert_float_equal(pixel.z, .96f, .001f);

    const uint8_t mask[] = {255, 128, 0, 255};
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_texture_create(fixture->context, 1, 1, mask, &texture), SULFUR_STATUS_SUCCESS);
    material.layer_maps[SULFUR_PBR_TRANSMISSION] = (sulfur_graphics_material_map){texture, SULFUR_GRAPHICS_FILTER_NEAREST};
    material.transmission_channel = SULFUR_TEXTURE_GREEN;
    pixel = render_optics(fixture, &material, scaled, false);
    assert_float_equal(pixel.x, .24f * (128.f / 255.f), .001f);
    assert_float_equal(pixel.z, .96f * (128.f / 255.f), .001f);
    material.layer_maps[SULFUR_PBR_TRANSMISSION] = (sulfur_graphics_material_map){0};
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);

    optics->thickness = .75f;
    optics->attenuation_distance = 0.f;
    sulfur_mat4f tilted = sulfur_transform_rotate_y_f32(.6f);
    tilted.m[11] = .5f;
    const sulfur_vec4f achromatic = render_optics(fixture, &material, tilted, true);
    assert_float_equal(achromatic.x, achromatic.z, .001f);
    optics->dispersion = 40.f;
    pixel = render_optics(fixture, &material, tilted, true);
    assert_true(pixel.x > pixel.z + .5f);

    *optics = (sulfur_pbr_optics){0};
    material.surface.diffuse = (sulfur_vec3f){0,0,0};
    material.roughness = .45f;
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true,
        .color = {1,1,1}, .direction = {0,0,-1}, .intensity = 1.f};
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1};
    const sulfur_vec4f plain = shade(fixture, &material, &lighting);
    optics->iridescence = 1.f;
    assert_float_equal(shade(fixture, &material, &lighting).x, plain.x, .001f);
    optics->iridescence_thickness_max_nm = 325.f;
    pixel = shade(fixture, &material, &lighting);
    assert_true(fabsf(pixel.x - pixel.y) > .01f);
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

static void test_basic_material_pixels(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {1,1,1}, .intensity = .1f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1,.8f,.6f}, .direction = {-.6f,0,-.8f},
            .intensity = .5f},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = true, .color = {.4f,.6f,1}, .position = {.5f,.5f,1},
            .intensity = .5f},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {1,1,1}, .position = {0,-.5f,1},
            .direction = {0,.4f,-.9f}, .inner_cone = .4f, .outer_cone = .8f, .intensity = .5f},
        {.type = SULFUR_GRAPHICS_LIGHT_AREA},
    };
    sulfur_graphics_lighting lighting = {.lights = lights};
    const sulfur_graphics_shading_model models[] = {SULFUR_GRAPHICS_SHADING_PBR, SULFUR_GRAPHICS_SHADING_TRADITIONAL,
        SULFUR_GRAPHICS_SHADING_LAMBERT};
    for (size_t i = 0U; i < sizeof(models) / sizeof(models[0]); ++i) {
        sulfur_graphics_lit_material material;
        assert_int_equal(sulfur_graphics_lit_material_init(&material, models[i]), SULFUR_STATUS_SUCCESS);
        material.surface.diffuse = (sulfur_vec3f){.8f,.5f,.3f};
        material.surface.emissive = (sulfur_vec3f){.1f,.2f,.1f};
        material.metallic = .3f;
        material.roughness = .4f;
        lighting.light_count = 4U;
        const sulfur_vec4f basic = shade(fixture, &material, &lighting);
        assert_true(fixture->target->draws[0].basic_material);
        lighting.light_count = 5U;
        const sulfur_vec4f advanced = shade(fixture, &material, &lighting);
        assert_false(fixture->target->draws[0].basic_material);
        assert_true(basic.x > .1f);
        assert_float_equal(basic.x, advanced.x, .00001f);
        assert_float_equal(basic.y, advanced.y, .00001f);
        assert_float_equal(basic.z, advanced.z, .00001f);
        assert_float_equal(basic.w, advanced.w, .00001f);
    }
}

static void test_sheen_albedo(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true,
        .color = {1,1,1}, .direction = {0,0,-1}, .intensity = 1.f};
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1U};
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    const float plain = shade(fixture, &material, &lighting).x;
    material.layers.sheen_color = (sulfur_vec3f){1,1,1};
    const float roughness[] = {1.f, .5f}, albedo[] = {.163764f, .5f * (.012747f + .045686f)};
    for (size_t i = 0U; i < 2U; ++i) {
        material.layers.sheen_roughness = roughness[i];
        assert_float_equal(shade(fixture, &material, &lighting).x, plain * (1.f - albedo[i]), .0001f);
    }
}

static void test_primitive_render(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_primitive_plane_description plane = {.width=2,.height=2,.x_segments=3,.y_segments=2,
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
    sulfur_graphics_scene_light_cache cache = {.lights=&light,.capacity=1U};
    assert_int_equal(sulfur_graphics_scene_lights_update(instance,2U,(sulfur_vec3d){0},&cache),SULFUR_STATUS_SUCCESS);
    assert_int_equal(cache.count,0U);
    const uint64_t previous = cache.revision;
    assert_int_equal(sulfur_scene_instance_set_parent(instance,1U,UINT32_MAX),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_lights_update(instance,2U,(sulfur_vec3d){0},&cache),SULFUR_STATUS_SUCCESS);
    assert_int_equal(cache.count,1U);
    assert_int_not_equal(cache.revision,previous);
    sulfur_scene_instance_destroy(instance);
}

static void test_unsupported_scene_light(void **state)
{
    (void)state;
    sulfur_scene_light sources[] = {sulfur_scene_light_default(SULFUR_LIGHT_UNSUPPORTED),
        sulfur_scene_light_default(SULFUR_LIGHT_AREA),sulfur_scene_light_default(SULFUR_LIGHT_POINT),
        sulfur_scene_light_default(SULFUR_LIGHT_SPOT),sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL)};
    sources[1].shadow.requested = true;
    sources[2].profile.intensity_unit = SULFUR_LIGHT_INTENSITY_LUMEN;
    sources[3].enabled = false;
    sources[4].scope = SULFUR_SCENE_LIGHT_OBJECT;
    sources[4].scope_occurrence = 4U;
    sulfur_scene_node nodes[5];
    for (uint32_t i = 0U; i < 5U; ++i) {
        nodes[i] = sulfur_scene_node_default();
        nodes[i].light = i;
    }
    const sulfur_scene_asset asset = {.nodes=nodes,.node_count=5U,.lights=sources,.light_count=5U,.unit_meters=1.};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset,&instance),SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d origin = {0};
    const sulfur_status expected[] = {SULFUR_STATUS_UNSUPPORTED,SULFUR_STATUS_UNSUPPORTED,SULFUR_STATUS_UNSUPPORTED,
        SULFUR_STATUS_SUCCESS,SULFUR_STATUS_SUCCESS};
    for (uint32_t i = 0U; i < 5U; ++i) {
        sulfur_graphics_light light = {.enabled=true};
        assert_int_equal(sulfur_graphics_scene_light_prepare(instance,i,UINT32_MAX,origin,&light),expected[i]);
        assert_int_equal(light.enabled,i == 1U);
    }
    sulfur_graphics_light lights[2];
    size_t count, unsupported;
    assert_int_equal(sulfur_graphics_scene_lights(instance,UINT32_MAX,origin,lights,2U,&count,&unsupported),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,1U);
    assert_int_equal(unsupported,3U);
    assert_int_equal(lights[0].type,SULFUR_LIGHT_AREA);
    assert_true(lights[0].shadow_requested);
    assert_int_equal(lights[0].shadow_view_count,0U);
    sources[2].profile.intensity_unit = SULFUR_LIGHT_INTENSITY_LEGACY;
    sources[2].profile.attenuation = SULFUR_LIGHT_POLYNOMIAL;
    sources[2].profile.coefficients.z = -1.f;
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance,2U,UINT32_MAX,origin,&lights[0]),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_false(lights[0].enabled);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance,0U,UINT32_MAX,(sulfur_vec3d){NAN,0,0},&lights[0]),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_false(lights[0].enabled);
    sulfur_scene_instance_destroy(instance);
}

static void test_punctual_light_space(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_SHADING_TRADITIONAL), SULFUR_STATUS_SUCCESS);
    material.surface.color_encoding = SULFUR_COLOR_LINEAR;
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    material.surface.properties.traditional.ambient_intensity = 1;
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[1].parent = 0;
    nodes[1].light = 0;
    sulfur_scene_light source = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    source.profile = (sulfur_light_profile){.attenuation = SULFUR_LIGHT_POLYNOMIAL, .color_encoding = SULFUR_COLOR_LINEAR,
        .coefficients = {1,.5f,.25f}, .ambient = 1, .ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT};
    source.intensity = 0;
    source.range = 4;
    source.range_limited = true;
    const sulfur_scene_asset asset = {.nodes = nodes,.node_count = 2,.lights = &source,.light_count = 1,.unit_meters = 1};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d origin = {1e12,-1e12,1e12};
    sulfur_graphics_light light;
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1};
    const sulfur_vec3d scales[] = {{1,1,1},{2,2,2},{4,1,2}};
    const float distances[] = {0,2,4,4.25f};
    const float factors[] = {1.f,1.f/3.f,1.f/7.f,0.f};
    for (size_t transform = 0; transform < sizeof(scales) / sizeof(*scales); ++transform) {
        sulfur_mat4d root = sulfur_transform_scale_f64(scales[transform]);
        root.m[3] = origin.x; root.m[7] = origin.y; root.m[11] = origin.z;
        assert_int_equal(sulfur_scene_instance_set_root_f64(instance, root), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
        for (size_t i = 0; i < sizeof(distances) / sizeof(*distances); ++i) {
            source.position.z = distances[i];
            assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &source), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1, 0, origin, &light), SULFUR_STATUS_SUCCESS);
            assert_float_equal(light.position.z, distances[i] * scales[transform].z, 1e-6f);
            assert_float_equal(light.range, 4.f * scales[transform].x, 1e-6f);
            assert_float_equal(light.profile.distance_scale, transform == 1 ? .5f : 1.f, 1e-6f);
            assert_int_equal(light.has_light_space, transform == 2);
            assert_float_equal(shade(fixture, &material, &lighting).x, factors[i], 2e-4f);
        }
    }
    source.position.z = 2;
    source.range = 0;
    assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1, 0, origin, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(shade(fixture, &material, &lighting).x, 0, 1e-6f);
    source.range_limited = false;
    assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1, 0, origin, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(shade(fixture, &material, &lighting).x, 1.f/3.f, 2e-4f);

    source.type = SULFUR_LIGHT_SPOT;
    source.range = 6;
    source.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    source.profile.falloff = SULFUR_SPOT_LINEAR_ANGLE;
    source.inner_cone = SULFUR_MATH_PI_F32 / 6.f;
    source.outer_cone = SULFUR_MATH_PI_F32 / 3.f;
    const float angles[] = {15,30,45,60};
    const float angular[] = {1,1,.5f,0};
    for (size_t i = 0; i < sizeof(angles) / sizeof(*angles); ++i) {
        const float radians = SULFUR_MATH_PI_F32 / 180.f * angles[i];
        source.direction = (sulfur_vec3f){sinf(radians),0,-cosf(radians)};
        assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &source), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1, 0, origin, &light), SULFUR_STATUS_SUCCESS);
        assert_float_equal(shade(fixture, &material, &lighting).x, angular[i], 3e-4f);
    }
    source.inner_cone = source.outer_cone;
    source.direction = (sulfur_vec3f){1,0,-1};
    assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_light_prepare(instance, 1, 0, origin, &light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(shade(fixture, &material, &lighting).x, 1, 1e-6f);
    sulfur_scene_instance_destroy(instance);
}

static void test_ambient_semantics(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material,SULFUR_SHADING_TRADITIONAL),SULFUR_STATUS_SUCCESS);
    material.surface.color_encoding = SULFUR_COLOR_LINEAR;
    material.surface.diffuse = (sulfur_vec3f){.8f,.8f,.8f};
    material.surface.properties.traditional.ambient_intensity = .25f;
    sulfur_graphics_light light = {.enabled=true,.color={1,1,1},.direction={0,0,-1},.position={0,0,2},
        .profile={.ambient=.5f,.ambient_mode=SULFUR_LIGHT_AMBIENT_INDEPENDENT,.attenuation=SULFUR_LIGHT_CONSTANT}};
    const sulfur_graphics_lighting lighting = {.lights=&light,.light_count=1U};
    const sulfur_light_type types[] = {SULFUR_LIGHT_DIRECTIONAL,SULFUR_LIGHT_POINT,SULFUR_LIGHT_SPOT};
    for (unsigned i = 0U; i < 3U; ++i) {
        light.type = types[i];
        light.profile.attenuation = i == 0U ? SULFUR_LIGHT_CONSTANT : SULFUR_LIGHT_POLYNOMIAL;
        light.profile.coefficients = (sulfur_vec3f){1,1,1};
        light.inner_cone = .2f;
        light.outer_cone = .6f;
        light.profile.falloff = SULFUR_SPOT_LINEAR_ANGLE;
        if (i == 2U) light.direction = (sulfur_vec3f){sinf(.4f),0,-cosf(.4f)};
        const float falloff = i == 0U ? 1.f : i == 1U ? 1.f/7.f : .5f/7.f;
        light.intensity = 0.f;
        light.profile.ambient = .5f;
        assert_float_equal(shade(fixture,&material,&lighting).x,.1f*falloff,2e-5f);
        light.intensity = .3f;
        assert_float_equal(shade(fixture,&material,&lighting).x,.34f*falloff,2e-5f);
        light.profile.ambient = 0.f;
        assert_float_equal(shade(fixture,&material,&lighting).x,.24f*falloff,2e-5f);
    }
    light.intensity = 0.f;
    light.profile.ambient = .5f;
    light.type = SULFUR_LIGHT_POINT;
    light.position.z = .5f;
    light.profile.coefficients = (sulfur_vec3f){0,0,1};
    assert_float_equal(shade(fixture,&material,&lighting).x,.1f,1e-6f);
    light.position.z = 2.f;
    light.profile.coefficients.z = 0.f;
    assert_float_equal(shade(fixture,&material,&lighting).x,.1f,1e-6f);
    light.profile.attenuation = SULFUR_LIGHT_INVERSE_SQUARE;
    light.minimum_distance = 4.f;
    assert_float_equal(shade(fixture,&material,&lighting).x,.1f/16.f,1e-6f);
    light.range = 2.f;
    assert_float_equal(shade(fixture,&material,&lighting).x,0.f,1e-6f);
    light.range = 0.f;
    light.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    light.type = SULFUR_LIGHT_SPOT;
    light.direction = (sulfur_vec3f){0,0,-1};
    light.inner_cone = light.outer_cone = 0.f;
    assert_float_equal(shade(fixture,&material,&lighting).x,.1f,1e-6f);
    light.inner_cone = light.outer_cone = .25f;
    light.direction = (sulfur_vec3f){sinf(.3f),0,-cosf(.3f)};
    assert_float_equal(shade(fixture,&material,&lighting).x,0.f,1e-6f);
}

static void test_scene_texture_transform(void **state)
{
    const struct fixture *fixture = *state;
    const uint8_t pixels[] = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_texture_create(fixture->context,2U,2U,pixels,&texture),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material,SULFUR_SHADING_UNLIT),SULFUR_STATUS_SUCCESS);
    material.surface.diffuse_map = (sulfur_graphics_material_map){texture,SULFUR_GRAPHICS_FILTER_NEAREST};
    const sulfur_texture_transform transform = {.scale={1,1},.offset={.25f,.25f},.center={.25f,.75f},
        .rotation=.5f*SULFUR_MATH_PI_F32};
    const sulfur_vec3f uv = sulfur_mat3f_mul_vec(sulfur_texture_transform_matrix(transform),(sulfur_vec3f){.5f,.5f,1});
    assert_float_equal(uv.x,.75f,1e-6f);
    assert_float_equal(uv.y,1.25f,1e-6f);
    material.surface.diffuse_sampling = (sulfur_graphics_map_sampling){.uv_transform=transform,.transform=true,.repeat=true};
    sulfur_vec4f color = shade(fixture,&material,NULL);
    assert_float_equal(color.x,0.f,1e-6f);
    assert_float_equal(color.y,1.f,1e-6f);
    assert_float_equal(color.z,0.f,1e-6f);
    material.surface.diffuse_sampling.flip_v = true;
    color = shade(fixture,&material,NULL);
    assert_float_equal(color.x,1.f,1e-6f);
    assert_float_equal(color.y,1.f,1e-6f);
    assert_float_equal(color.z,1.f,1e-6f);
    assert_int_equal(sulfur_graphics_texture_destroy(texture),SULFUR_STATUS_SUCCESS);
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
    const sulfur_environment_source replacement = {.color={.1f,2.f,.7f}};
    environment.source = &replacement;
    environment.quality.face_size = 8U;
    environment.exposure_ev = 1.f;
    environment.settings.orientation = (sulfur_mat3f){{0,0,-1,0,1,0,1,0,0}};
    environment.settings.specular_intensity = .5f;
    assert_int_equal(sulfur_scene_instance_set_environment(instance,&environment),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_environment_replace(instance,map),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_environment_lighting(instance,map,&lighting),SULFUR_STATUS_SUCCESS);
    assert_float_equal(lighting.exposure_ev,1.f,0.f);
    assert_float_equal(lighting.environment_settings->orientation.m[2],-1.f,0.f);
    assert_float_equal(lighting.environment_settings->specular_intensity,.5f,0.f);
    assert_int_equal(sulfur_graphics_environment_get_stats(map,&after),SULFUR_STATUS_SUCCESS);
    assert_true(after.image_bytes > before.image_bytes);
    const sulfur_environment_source prepared_source = {.type=SULFUR_ENVIRONMENT_PREPARED};
    environment.source = &prepared_source;
    assert_int_equal(sulfur_scene_instance_set_environment(instance,&environment),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment *unavailable = map;
    assert_int_equal(sulfur_graphics_scene_environment_create(fixture->context,instance,&unavailable),SULFUR_STATUS_UNSUPPORTED);
    assert_null(unavailable);
    assert_int_equal(sulfur_graphics_scene_environment_lighting(instance,NULL,&lighting),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_scene_environment_lighting(instance,map,&lighting),SULFUR_STATUS_SUCCESS);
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
    sulfur_device *device;
    assert_int_equal(sulfur_graphics_get_device(context, &device), SULFUR_STATUS_SUCCESS);
    sulfur_memory_stats first_memory, second_memory;
    assert_int_equal(sulfur_device_memory_stats(device, &first_memory), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_create(context,&source,&quality,&second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_device_memory_stats(device, &second_memory), SULFUR_STATUS_SUCCESS);
    assert_int_equal(first_memory.allocated_bytes, second_memory.allocated_bytes);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_graphics_environment_stats stats;
    assert_int_equal(sulfur_graphics_environment_get_stats(second,&stats), SULFUR_STATUS_SUCCESS);
    assert_float_equal(stats.brdf_ms,0.f,.0001f);
    assert_int_equal(sulfur_graphics_environment_destroy(second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_destroy(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

#ifdef __linux__
static thread_local unsigned queue_waits;
VkResult __real_vkQueueWaitIdle(VkQueue queue);

VkResult __wrap_vkQueueWaitIdle(VkQueue queue)
{
    ++queue_waits;
    return __real_vkQueueWaitIdle(queue);
}
#endif

static void test_scene_mesh_teardown(void **state)
{
    (void)state;
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIDE, SIDE, &target), SULFUR_STATUS_SUCCESS);
    enum { mesh_count = 50 };
    const sulfur_vec3f positions[] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.index_count = 3, .material = UINT32_MAX};
    sulfur_scene_mesh meshes[mesh_count];
    sulfur_scene_node nodes[mesh_count];
    for (uint32_t i = 0; i < mesh_count; ++i) {
        meshes[i] = (sulfur_scene_mesh){.geometry = {.positions = positions, .vertex_count = 3,
            .indices = indices, .index_count = 3, .sections = &section, .section_count = 1,
            .bounds.box = {{-1, -1, 0}, {1, 1, 0}}}};
        nodes[i] = sulfur_scene_node_default();
        nodes[i].mesh = i;
    }
    const sulfur_scene_asset asset = {.meshes = meshes, .mesh_count = mesh_count,
        .nodes = nodes, .node_count = mesh_count};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    sulfur_device *device = context->device;
    sulfur_memory_stats before, loaded, after;
    assert_int_equal(sulfur_device_memory_stats(device, &before), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_device_memory_stats(device, &loaded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(loaded.active_buffers - before.active_buffers, 2 * mesh_count);
#ifdef __linux__
    queue_waits = 0;
#endif
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    assert_int_equal(sulfur_device_memory_stats(device, &after), SULFUR_STATUS_SUCCESS);
    assert_int_equal(after.active_buffers, before.active_buffers);
    assert_int_equal(after.active_allocations, before.active_allocations);
    assert_int_equal(after.allocated_bytes, before.allocated_bytes);
#ifdef __linux__
    print_message("Mesh teardown: queue waits = %u, allocations = %u\n", queue_waits,
        loaded.active_allocations - before.active_allocations);
    assert_int_equal(queue_waits, 1);
#endif
    assert_true(loaded.active_allocations - before.active_allocations < mesh_count);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_scene_resident_resources(void **state)
{
    const struct fixture *fixture = *state;
    const uint8_t pixel[] = {255, 255, 255, 255};
    const sulfur_image_information info = {.width = 1, .height = 1, .stride = 4, .byte_count = sizeof(pixel)};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&info, pixel, NULL, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_image images[] = {{.image = image}};
    const sulfur_vec3f positions[] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.index_count = 3, .material = UINT32_MAX};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions, .vertex_count = 3, .indices = indices,
        .index_count = 3, .sections = &section, .section_count = 1, .images = images, .image_count = 1,
        .bounds.box = {{-1, -1, 0}, {1, 1, 0}}}};
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &node.mesh), SULFUR_STATUS_SUCCESS);
    uint32_t occurrence;
    assert_int_equal(sulfur_scene_add_node(scene, &node, &occurrence), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instances[2];
    sulfur_graphics_scene_renderer *renderers[2];
    sulfur_device *device;
    sulfur_memory_stats memory[2];
    assert_int_equal(sulfur_graphics_get_device(fixture->context, &device), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    for (size_t i = 0; i < 2U; ++i) {
        assert_int_equal(sulfur_scene_instance_create(asset, &instances[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instances[i], &renderers[i]),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderers[i], SULFUR_DEFORMATION_AUTO),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_device_memory_stats(device, &memory[i]), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(memory[0].allocated_bytes, memory[1].allocated_bytes);
    assert_int_equal(fixture->context->cached_geometry_count, 1U);
    assert_int_equal(fixture->context->cached_texture_count, 1U);
    for (size_t i = 0; i < 2U; ++i) {
        assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderers[i]), SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instances[i]);
    }
    sulfur_scene_destroy(scene);
    sulfur_image_destroy(image);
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

    uint8_t ktx[580] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 37, [16] = 1, [20] = 4, [24] = 4, [36] = 6, [40] = 1,
        [48] = 104, [52] = 92, [80] = 196, [88] = 128, 1, [96] = 128, 1,
        [104] = 92, [112] = 2, [114] = 88, [116] = 1, 1, 1, [124] = 4,
        [134] = 7, [144] = 255, [148] = 8, [150] = 7, 1, [160] = 255,
        [164] = 16, [166] = 7, 2, [176] = 255, [180] = 24, [182] = 7, 31, [192] = 255,
    };
    for (size_t i = 0; i < 6U * 16U; ++i) {
        ktx[196U + 4U * i] = (uint8_t)(32U * (i / 16U + 1U));
        ktx[199U + 4U * i] = 255;
    }
    sulfur_image *cubemap = NULL;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &cubemap), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_environment_source cube_image = {.type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
        .image = cubemap};
    assert_int_equal(sulfur_graphics_environment_replace(environment, &cube_image, &quality), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0U; i < 6U; ++i) {
        settings.orientation = rotations[i];
        const sulfur_vec4f color = background(fixture, environment, &settings, identity, identity);
        assert_float_equal(color.x, (float)(32U * (i + 1U)) / 255.f, .02f);
        assert_float_equal(color.y, 0.f, .001f);
    }
    sulfur_graphics_texture *cube_texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->context, cubemap, &cube_texture),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(cubemap);
    const sulfur_graphics_environment_source cube_resource = {.type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
        .texture = cube_texture};
    assert_int_equal(sulfur_graphics_environment_replace(environment, &cube_resource, &quality), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(cube_texture), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material diffuse;
    assert_int_equal(sulfur_graphics_lit_material_init(&diffuse, SULFUR_GRAPHICS_SHADING_LAMBERT), SULFUR_STATUS_SUCCESS);
    diffuse.surface.diffuse = (sulfur_vec3f){1,1,1};
    lighting.light_count = 0U;
    const sulfur_vec4f indirect = shade(fixture, &diffuse, &lighting);
    assert_true(indirect.x > .2f);
    assert_float_equal(indirect.y, 0.f, .001f);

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

static void test_optical_scene_order(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f positions[] = {
        {-1,-1,.2f}, {1,-1,.2f}, {1,1,.2f}, {-1,1,.2f},
        {-1,-1,.8f}, {1,-1,.8f}, {1,1,.8f}, {-1,1,.8f},
        {-1,-1,.4f}, {1,-1,.4f}, {1,1,.4f}, {-1,1,.4f},
        {-1,-1,.6f}, {1,-1,.6f}, {1,1,.6f}, {-1,1,.6f},
        {-1,-1,.1f}, {1,-1,.1f}, {1,1,.1f}, {-1,1,.1f},
    };
    const sulfur_vec3f normals[] = {
        {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1},
        {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1},
        {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1},
    };
    const uint32_t indices[] = {0,1,2,0,2,3,4,5,6,4,6,7,8,9,10,8,10,11,12,13,14,12,14,15,16,17,18,16,18,19};
    const sulfur_mesh_section sections[] = {
        {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6, .material = 0},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 6, .index_count = 6, .material = 1},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 12, .index_count = 6, .material = 2},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 18, .index_count = 6, .material = 0},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 24, .index_count = 6, .material = 3},
    };
    sulfur_mesh_material materials[] = {
        sulfur_mesh_material_default(SULFUR_SHADING_PBR), sulfur_mesh_material_default(SULFUR_SHADING_UNLIT),
        sulfur_mesh_material_default(SULFUR_SHADING_UNLIT), sulfur_mesh_material_default(SULFUR_SHADING_UNLIT),
    };
    materials[0].diffuse = (sulfur_vec3f){1,1,1};
    materials[0].pbr.roughness = 0.f;
    materials[0].pbr.layers.optics.transmission = 1.f;
    materials[1].diffuse = (sulfur_vec3f){1,0,0};
    materials[2].diffuse = (sulfur_vec3f){0,1,0};
    materials[2].coverage = SULFUR_COVERAGE_BLENDED;
    materials[2].opacity = .5f;
    materials[3].diffuse = (sulfur_vec3f){0,0,1};
    materials[3].coverage = SULFUR_COVERAGE_BLENDED;
    materials[3].opacity = .25f;
    const sulfur_scene_mesh source = {.geometry = {
        .positions = positions, .normals = normals, .indices = indices, .vertex_count = 20, .index_count = 30,
        .sections = sections, .section_count = 5, .materials = materials, .material_count = 4,
        .bounds.box = {{-1,-1,.1f},{1,1,.8f}},
    }};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_graphics_mesh *mesh;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context, &source.geometry, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_mesh_draw mesh_draw = {.model = identity, .view = identity, .projection = identity, .depth = depth};
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(fixture->target, mesh, &mesh_draw), SULFUR_STATUS_SUCCESS);
    sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x, .3456f, .001f);
    assert_float_equal(pixel.y, .36f, .001f);
    assert_float_equal(pixel.z, .25f, .001f);
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);

    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_mesh(scene, &source, &node.mesh), SULFUR_STATUS_SUCCESS);
    uint32_t occurrence;
    assert_int_equal(sulfur_scene_add_node(scene, &node, &occurrence), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_scene_draw draw = {.camera = {.view = identity, .projection = identity}, .depth = depth};
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
    pixel = read_center(fixture);
    assert_float_equal(pixel.x, .3456f, .001f);
    assert_float_equal(pixel.y, .36f, .001f);
    assert_float_equal(pixel.z, .25f, .001f);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_optical_outside_viewport(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_mat4f outside = sulfur_transform_scale_f32((sulfur_vec3f){.12f, 1.f, 1.f});
    outside.m[3] = -1.28f;
    outside.m[11] = .8f;
    sulfur_mat4f glass = sulfur_transform_rotate_y_f32(.6f);
    glass.m[11] = .5f;
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){1,1,1};
    material.layers.optics.transmission = 1.f;
    material.roughness = 0.f;
    for (unsigned i = 0U; i < 3U; ++i) {
        outside.m[3] = i == 2U ? -2.45f : -1.28f;
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_spatial(fixture->target, fixture->quad, (sulfur_graphics_color){1,0,0,1},
            outside, identity, identity, depth), SULFUR_STATUS_SUCCESS);
        const float thickness[] = {0.f, 6.f, 11.55f};
        material.layers.optics.thickness = thickness[i];
        assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &material, NULL,
            glass, identity, identity, depth), SULFUR_STATUS_SUCCESS);
        const sulfur_vec4f pixel = read_center(fixture);
        assert_float_equal(pixel.x, i == 0U ? 0.f : .96f, .002f);
        assert_float_equal(pixel.y, 0.f, .001f);
    }
}

static void test_optical_pane_background(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.roughness = 0.f;
    const int pane = 0;
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){1,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_begin(fixture->target, &pane, 4, 4, SIDE - 8, SIDE - 8, 0, 0, true),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &glass, NULL,
        identity, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_pane_end(fixture->target, &pane), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x, .96f, .001f);
    assert_float_equal(pixel.y, 0.f, .001f);
}

static void test_optical_sky_fallback(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_environment_color_stop blue[] = {{{0,0,1},0}};
    const sulfur_environment_backdrop backdrop = {.sky = blue, .sky_count = 1U, .ground = blue, .ground_count = 1U};
    const sulfur_graphics_environment_source source = {.type = SULFUR_ENVIRONMENT_BACKDROP, .backdrop = &backdrop};
    const sulfur_graphics_environment_quality quality = {.face_size = 8U};
    sulfur_graphics_environment *environment;
    assert_int_equal(sulfur_graphics_environment_create(fixture->context, &source, &quality, &environment), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    settings.background_visible = true;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_mat4f model = sulfur_transform_rotate_y_f32(.6f);
    model.m[11] = .5f;
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.layers.optics.thickness = 20.f;
    glass.roughness = 0.f;
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_environment(fixture->target, environment, &settings, identity,
        identity, 0.f, SULFUR_GRAPHICS_TONE_MAP_NONE), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &glass, NULL,
        model, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x, 0.f, .001f);
    assert_float_equal(pixel.z, .96f, .002f);
    assert_int_equal(sulfur_graphics_environment_destroy(environment), SULFUR_STATUS_SUCCESS);
}

static void test_optical_intersection(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_mat4f models[] = {sulfur_transform_rotate_y_f32(.5f), sulfur_transform_rotate_y_f32(-.5f)};
    sulfur_graphics_lit_material glass[2];
    const sulfur_vec3f colors[] = {{1,0,0}, {0,0,1}};
    for (unsigned i = 0U; i < 2U; ++i) {
        models[i].m[11] = .5f;
        assert_int_equal(sulfur_graphics_lit_material_init(&glass[i], SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
        glass[i].layers.optics.transmission = 1.f;
        glass[i].roughness = 0.f;
        glass[i].surface.diffuse = colors[i];
        glass[i].surface.emissive = colors[i];
    }
    for (unsigned order = 0U; order < 2U; ++order) {
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        for (unsigned i = 0U; i < 2U; ++i) {
            const unsigned slot = i ^ order;
            assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &glass[slot], NULL,
                models[slot], identity, identity, depth), SULFUR_STATUS_SUCCESS);
        }
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        float pixels[SIDE * SIDE * 4U];
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4U), SULFUR_STATUS_SUCCESS);
        const float *left = pixels + 4U * ((SIDE / 2U) * SIDE + SIDE / 4U);
        const float *right = pixels + 4U * ((SIDE / 2U) * SIDE + 3U * SIDE / 4U);
        assert_float_equal(left[0], 0.f, .001f);
        assert_float_equal(left[2], 1.f, .001f);
        assert_float_equal(right[0], 1.f, .001f);
        assert_float_equal(right[2], 0.f, .001f);
    }
}

static void test_optical_single_section_intersection(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f joined[] = {
        {-1,-1,.2f}, {1,-1,.8f}, {1,1,.8f}, {-1,1,.2f},
        {-1,-1,.8f}, {1,-1,.2f}, {1,1,.2f}, {-1,1,.8f},
    };
    const sulfur_vec3f normals[] = {
        {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1},
    };
    const sulfur_vec4f colors[] = {
        {1,.5f,1,1}, {1,.5f,1,1}, {1,.5f,1,1}, {1,.5f,1,1},
        {.5f,1,1,1}, {.5f,1,1,1}, {.5f,1,1,1}, {.5f,1,1,1},
    };
    const uint32_t indices[][12] = {
        {0,1,2,0,2,3,4,5,6,4,6,7}, {4,5,6,4,6,7,0,1,2,0,2,3},
    };
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 12U, .material = 0U,
        .vertex_color_linear = true};
    sulfur_mesh_material glass = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    glass.color_encoding = SULFUR_COLOR_LINEAR;
    glass.diffuse = (sulfur_vec3f){1,1,1};
    glass.emissive = (sulfur_vec3f){.25f,.25f,0};
    glass.pbr.roughness = 0.f;
    glass.pbr.layers.optics.transmission = 1.f;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_mesh_draw draw = {.model = identity, .view = identity, .projection = identity,
        .depth = {.test = true, .write = true, .clockwise_front = true}};
    for (size_t frame = 0U; frame < 4U; ++frame) {
        sulfur_vec3f positions[sizeof(joined) / sizeof(joined[0])];
        memcpy(positions, joined, sizeof(positions));
        if (frame >= 2U) {
            for (size_t i = 0U; i < sizeof(positions) / sizeof(positions[0]); ++i) {
                positions[i].z = .4f + (positions[i].z - .5f) * .00001f;
            }
        }
        const size_t order = frame % 2U;
        const sulfur_mesh_asset source = {.positions = positions, .normals = normals, .colors = colors,
            .indices = indices[order], .vertex_count = 8U, .index_count = 12U,
            .sections = &section, .section_count = 1U, .materials = &glass, .material_count = 1U,
            .bounds.box = {{-1,-1,.2f},{1,1,.8f}}};
        sulfur_graphics_mesh *mesh;
        assert_int_equal(sulfur_graphics_mesh_create(fixture->context, &source, &mesh), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,1,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_mesh(fixture->target, mesh, &draw), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        float pixels[SIDE * SIDE * 4U];
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4U), SULFUR_STATUS_SUCCESS);
        const float *left = pixels + 4U * ((SIDE / 2U) * SIDE + SIDE / 4U);
        const float *right = pixels + 4U * ((SIDE / 2U) * SIDE + 3U * SIDE / 4U);
        assert_float_equal(left[0], .49f, .002f);
        assert_float_equal(left[1], .37f, .002f);
        assert_float_equal(right[0], .37f, .002f);
        assert_float_equal(right[1], .49f, .002f);
        assert_float_equal(left[2], .96f * .96f, .002f);
        assert_float_equal(right[2], .96f * .96f, .002f);
        assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);
    }
}

static void test_optical_double_sided_shell(void **state)
{
    const struct fixture *fixture = *state;
    const float positions[] = {
        -1,-1,.3f, 1,-1,.3f, 1,1,.3f, -1,1,.3f,
        -1,-1,.65f, 1,-1,.65f, 1,1,.65f, -1,1,.65f,
    };
    const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1, 0,0,-1, 0,0,-1, 0,0,-1, 0,0,-1};
    const uint32_t indices[] = {0,1,2,0,2,3, 4,6,5,4,7,6};
    const sulfur_graphics_geometry_description geometry_desc = {.positions = positions, .position_components = 3U,
        .vertex_count = 8U, .normals = normals, .indices = indices, .index_count = 12U};
    sulfur_graphics_geometry *geometry;
    assert_int_equal(sulfur_graphics_geometry_create(fixture->context, &geometry_desc, &geometry), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true, .clockwise_front = true};
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.surface.double_sided = true;
    glass.layers.optics.transmission = 1.f;
    glass.roughness = 0.f;
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){1,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, geometry, &glass, NULL,
        identity, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x, .96f * .96f, .002f);
    assert_float_equal(pixel.y, 0.f, .001f);
    assert_int_equal(sulfur_graphics_geometry_destroy(geometry), SULFUR_STATUS_SUCCESS);
}

static void test_optical_layered_refraction(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_mat4f near = sulfur_transform_rotate_y_f32(.6f);
    near.m[11] = .25f;
    sulfur_mat4f far = near;
    far.m[11] = .65f;
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.layers.optics.thickness = 1.3f;
    glass.roughness = 0.f;
    for (unsigned layers = 1U; layers <= 2U; ++layers) {
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_fill_rect(fixture->target, 0, 0, 9, SIDE,
            (sulfur_graphics_color){1,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &glass, NULL,
            far, identity, identity, depth), SULFUR_STATUS_SUCCESS);
        if (layers == 2U) {
            assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, fixture->quad, &glass, NULL,
                near, identity, identity, depth), SULFUR_STATUS_SUCCESS);
        }
        const sulfur_vec4f pixel = read_center(fixture);
        assert_float_equal(pixel.x, layers == 2U ? .96f * .96f : 0.f, .002f);
        assert_float_equal(pixel.y, 0.f, .001f);
    }
}

static void test_optical_environment_maps(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_graphics_environment_source source = {.type = SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM, .color = {0,0,1}};
    const sulfur_graphics_environment_quality quality = {.face_size = 4, .diffuse_size = 2,
        .diffuse_samples = 16, .specular_samples = 16};
    sulfur_graphics_environment *environment;
    assert_int_equal(sulfur_graphics_environment_create(fixture->context, &source, &quality, &environment), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    settings.diffuse_intensity = 0.f;
    settings.specular_intensity = 0.f;
    const sulfur_graphics_lighting lighting = {.environment_map = environment, .environment_settings = &settings};
    const uint8_t mask[] = {0,0,0,255, 128,255,0,255};
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_texture_create(fixture->context, 2, 1, mask, &texture), SULFUR_STATUS_SUCCESS);
    const uint8_t coat_pixel[] = {255,255,255,255};
    sulfur_graphics_texture *coat_texture;
    assert_int_equal(sulfur_graphics_texture_create(fixture->context, 1, 1, coat_pixel, &coat_texture), SULFUR_STATUS_SUCCESS);
    const float positions[] = {-1,-1, 1,-1, 1,1, -1,1};
    const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_vec2f uv[] = {{.75f,.5f},{.75f,.5f},{.75f,.5f},{.75f,.5f}};
    const sulfur_mesh_attribute_set coordinates = {.kind = SULFUR_MESH_TEXCOORD, .set = 1U, .data = uv, .count = 4U};
    const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 2U,
        .vertex_count = 4U, .normals = normals, .indices = indices, .index_count = 6U,
        .attribute_sets = &coordinates, .attribute_set_count = 1U};
    sulfur_graphics_geometry *geometry;
    assert_int_equal(sulfur_graphics_geometry_create(fixture->context, &desc, &geometry), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.layers.optics.thickness = 12.f;
    glass.roughness = 0.f;
    glass.layer_maps[SULFUR_PBR_TRANSMISSION] = (sulfur_graphics_material_map){texture, SULFUR_GRAPHICS_FILTER_NEAREST};
    glass.layer_maps[SULFUR_PBR_THICKNESS] = glass.layer_maps[SULFUR_PBR_TRANSMISSION];
    glass.layer_sampling[SULFUR_PBR_TRANSMISSION].texcoord_set = 1U;
    glass.layer_sampling[SULFUR_PBR_THICKNESS].texcoord_set = 1U;
    glass.transmission_channel = SULFUR_TEXTURE_RED;
    glass.thickness_channel = SULFUR_TEXTURE_GREEN;
    glass.layers.clearcoat = .5f;
    glass.layer_maps[SULFUR_PBR_CLEARCOAT] = (sulfur_graphics_material_map){coat_texture, SULFUR_GRAPHICS_FILTER_NEAREST};
    glass.layer_sampling[SULFUR_PBR_CLEARCOAT].texcoord_set = 1U;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_mat4f model = sulfur_transform_rotate_y_f32(.6f);
    model.m[11] = .5f;
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){1,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, geometry, &glass, &lighting,
        model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x, 0.f, .001f);
    const float coat_weight = .5f * (.04f + .96f * powf(1.f - cosf(.6f), 5.f));
    assert_float_equal(pixel.z, .96f * (128.f / 255.f) * (1.f - coat_weight), .002f);
    sulfur_mat4f background = sulfur_transform_scale_f32((sulfur_vec3f){1.95f, 1.f, 1.f});
    background.m[11] = .8f;
    glass.layers.optics.thickness = 8.95f;
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial(fixture->target, fixture->quad, (sulfur_graphics_color){1,0,0,1},
        background, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->target, geometry, &glass, &lighting,
        model, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f seam = read_center(fixture);
    assert_true(seam.x > .03f);
    assert_true(seam.z > .03f);
    assert_float_equal(seam.x + seam.z, pixel.z, .003f);
    assert_int_equal(sulfur_graphics_texture_destroy(coat_texture), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(geometry), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_environment_destroy(environment), SULFUR_STATUS_SUCCESS);
}

struct optical_native_draw {
    unsigned calls;
    VkFormat format;
};

static void record_optical_native(const sulfur_graphics_recording *recording, void *user)
{
    struct optical_native_draw *state = user;
    ++state->calls;
    state->format = recording->color_format;
    const VkClearAttachment emitter = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .clearValue = {.color = {{4.f, 1.f, 0.f, 1.f}}},
    };
    const VkClearRect bounds = {.rect = recording->scissor, .layerCount = 1U};
    vkCmdClearAttachments(recording->command_buffer, 1U, &emitter, 1U, &bounds);
}

static void test_optical_native_radiance(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create(fixture->context, SIDE, SIDE, &target), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.layers.optics.thickness = 1.f;
    glass.layers.optics.attenuation_color = (sulfur_vec3f){.25f, .25f, .25f};
    glass.layers.optics.attenuation_distance = 1.f;
    glass.roughness = 0.f;
    struct optical_native_draw native = {0};
    assert_int_equal(sulfur_graphics_begin(target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_native(target, record_optical_native, &native), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(target, fixture->quad, &glass, NULL,
        identity, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[SIDE * SIDE * 4U];
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    const uint8_t *pixel = pixels + 4U * ((SIDE / 2U) * SIDE + SIDE / 2U);
    assert_int_equal(native.calls, 1U);
    assert_true(native.format == VK_FORMAT_R16G16B16A16_SFLOAT || native.format == VK_FORMAT_R32G32B32A32_SFLOAT);
    assert_in_range(pixel[0], 249U, 252U);
    assert_in_range(pixel[1], 133U, 135U);
    assert_int_equal(pixel[2], 0U);
    sulfur_graphics_target_destroy(target);
}

static void test_optical_sdr_radiance(void **state)
{
    const struct fixture *fixture = *state;
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create(fixture->context, SIDE, SIDE, &target), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_mat4f far = identity;
    far.m[11] = .8f;
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    sulfur_graphics_lit_material emitter, glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&emitter, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    emitter.surface.emissive = (sulfur_vec3f){4.f, 1.f, 0.f};
    emitter.surface.color_encoding = SULFUR_COLOR_LINEAR;
    glass.surface.diffuse = (sulfur_vec3f){1,1,1};
    glass.layers.optics.transmission = 1.f;
    glass.layers.optics.thickness = 1.f;
    glass.layers.optics.attenuation_color = (sulfur_vec3f){.25f, .25f, .25f};
    glass.layers.optics.attenuation_distance = 1.f;
    glass.roughness = 0.f;
    const sulfur_graphics_lighting output = {.tone_map = SULFUR_GRAPHICS_TONE_MAP_REINHARD};
    assert_int_equal(sulfur_graphics_begin(target, SIDE, SIDE, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(target, fixture->quad, &emitter, &output,
        far, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f middle = identity;
    middle.m[11] = .4f;
    emitter.surface.emissive = (sulfur_vec3f){0.f, 1.f, 4.f};
    emitter.surface.coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    emitter.surface.opacity = .5f;
    assert_int_equal(sulfur_graphics_draw_spatial_lit(target, fixture->quad, &emitter, &output,
        middle, identity, identity, (sulfur_graphics_depth_state){.test = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(target, fixture->quad, &glass, &output,
        identity, identity, identity, depth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[SIDE * SIDE * 4U];
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    const uint8_t *pixel = pixels + 4U * ((SIDE / 2U) * SIDE + SIDE / 2U);
    const float radiance[] = {.48f, .24f, .48f};
    for (size_t i = 0U; i < 3U; ++i) {
        const float linear = radiance[i] / (1.f + radiance[i]);
        const float srgb = linear <= .0031308f ? linear * 12.92f : 1.055f * powf(linear, 1.f / 2.4f) - .055f;
        assert_true(abs(pixel[i] - (int)roundf(srgb * 255.f)) <= 1);
    }
    sulfur_graphics_target_destroy(target);
}

static void test_scene_renderer(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f positions[] = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1}};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{1,1},{0,1}};
    const uint32_t indices[] = {0,1,2,0,2,3};
    sulfur_mesh_material materials[2];
    materials[0] = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    materials[0].color_encoding = SULFUR_COLOR_LINEAR;
    materials[0].diffuse = (sulfur_vec3f){1,0,0};
    materials[0].coverage = SULFUR_COVERAGE_BLENDED;
    materials[0].opacity = .5f;
    materials[1] = materials[0];
    materials[1].diffuse = (sulfur_vec3f){0,0,1};
    const sulfur_mesh_section section = {.topology=SULFUR_MESH_TRIANGLES,.index_count=6,.material=0};
    static const uint8_t ppm[] = "P6\n1 1\n255\n" "\xff\xff\xff";
    sulfur_image *image;
    assert_int_equal(sulfur_image_decode_memory(ppm,sizeof(ppm)-1U,0U,0U,&image),SULFUR_STATUS_SUCCESS);
    static const uint8_t second_ppm[] = "P6\n1 1\n255\n" "\xff\x80\x00";
    sulfur_image *second_image;
    assert_int_equal(sulfur_image_decode_memory(second_ppm,sizeof(second_ppm)-1U,0U,0U,&second_image),SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_image image_bindings[] = {{.image=image},{.image=image},{.image=second_image}};
    materials[0].diffuse_map.image = 0U;
    materials[1].diffuse_map.image = 0U;
    sulfur_scene_mesh mesh = {.geometry={.positions=positions,.normals=normals,.texcoords=uv,.indices=indices,
        .vertex_count=4,.index_count=6,.sections=&section,.section_count=1,.material_count=2,.materials=materials,
        .images=&image_bindings[0],.image_count=1U,.bounds.box={{-1,-1,0},{1,1,0}}}};
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    uint32_t id, definition, near, far, third, camera_id;
    assert_int_equal(sulfur_scene_add_mesh(scene,&mesh,&id),SULFUR_STATUS_SUCCESS);
    mesh.geometry.images = &image_bindings[1];
    mesh.geometry.image_count = 2U;
    assert_int_equal(sulfur_scene_add_mesh(scene,&mesh,&id),SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d origin = {1e12,-1e12,1e12};
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = 0U;
    assert_int_equal(sulfur_scene_add_definition(scene,&node,&definition),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,definition,UINT32_MAX,&near),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,definition,UINT32_MAX,&far),SULFUR_STATUS_SUCCESS);
    node.mesh = 1U;
    node.visible = false;
    assert_int_equal(sulfur_scene_add_node(scene,&node,&third),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_camera camera = {.orthographic=true,.orthographic_size={2,2},.near_plane=.1f,.far_plane=10.f};
    node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_camera(scene,&camera,&node.camera),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene,&node,&camera_id),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_root_f64(instance,sulfur_transform_translation_f64(origin)),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(instance,near,sulfur_transform_translation_f64((sulfur_vec3d){0,0,-2})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(instance,far,sulfur_transform_translation_f64((sulfur_vec3d){0,0,-4})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(instance,third,sulfur_transform_translation_f64((sulfur_vec3d){8,0,-3})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material(instance,far,0U,1U),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context,instance,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth={.test=true,.write=true}};
    assert_int_equal(sulfur_graphics_scene_camera_prepare(instance,camera_id,1.f,&draw.camera),SULFUR_STATUS_SUCCESS);
    assert_true(draw.camera.origin.x == origin.x && draw.camera.origin.z == origin.z);
    sulfur_graphics_scene_stats first,second;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(first.textures,1U);
    assert_int_equal(first.mesh_uploads,1U);
    assert_int_equal(first.material_variants,1U);

    assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,fixture->target,&draw),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_RESOURCE_BUSY);

    sulfur_graphics_target *second_target;
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture->context,SIDE,SIDE,&second_target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_begin(second_target,SIDE,SIDE,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(second_target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,second_target,&draw),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(second_target),SULFUR_STATUS_SUCCESS);
    float other[SIDE*SIDE*4U];
    assert_int_equal(sulfur_graphics_target_read_rgba32f(second_target,other,SIDE*SIDE*4U),SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    const size_t center = 4U*((SIDE/2U)*SIDE+SIDE/2U);
    assert_float_equal(pixel.x,.5f,1e-5f);
    assert_float_equal(pixel.z,.25f,1e-5f);
    assert_float_equal(other[center+2U],pixel.z,1e-7f);

    sulfur_mesh_material edit = materials[0];
    edit.coverage = SULFUR_COVERAGE_OPAQUE;
    edit.diffuse = (sulfur_vec3f){0,1,0};
    assert_int_equal(sulfur_scene_instance_set_occurrence_material(instance,near,0U,&edit),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_visible(instance,far,false),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(second.mesh_uploads,first.mesh_uploads);
    assert_int_equal(second.material_variants,2U);
    assert_int_equal(second.mesh_device_bytes,first.mesh_device_bytes);
    assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,fixture->target,&draw),SULFUR_STATUS_SUCCESS);
    assert_float_equal(read_center(fixture).y,1.f,1e-5f);

    const uint64_t before_shared = second.mesh_device_bytes;
    assert_int_equal(sulfur_scene_instance_set_visible(instance,third,true),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(second.mesh_uploads,2U);
    assert_int_equal(second.textures,2U);
    assert_int_equal(second.texture_upload_bytes,8U);
    sulfur_mesh_material remapped = materials[0];
    remapped.diffuse_map.image = 1U;
    assert_int_equal(sulfur_scene_instance_set_occurrence_material(instance,third,0U,&remapped),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_stats remapped_stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&remapped_stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(remapped_stats.mesh_device_bytes,second.mesh_device_bytes);
    assert_int_equal(remapped_stats.material_updates,second.material_updates+1U);
    remapped.diffuse_map.texcoord_set = 1U;
    assert_int_equal(sulfur_scene_instance_set_occurrence_material(instance,third,0U,&remapped),SULFUR_STATUS_INVALID_RANGE);
    const sulfur_mesh_material *current;
    assert_int_equal(sulfur_scene_instance_resolve_material(instance,third,0U,NULL,&current),SULFUR_STATUS_SUCCESS);
    assert_int_equal(current->diffuse_map.image,1U);
    assert_int_equal(current->diffuse_map.texcoord_set,0U);
    assert_int_equal(sulfur_scene_instance_set_occurrence_material(instance,third,0U,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *unshared;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context,&mesh.geometry,&unshared),SULFUR_STATUS_SUCCESS);
    uint64_t unshared_bytes;
    assert_int_equal(sulfur_graphics_mesh_get_allocation(unshared,&unshared_bytes),SULFUR_STATUS_SUCCESS);
    assert_true(second.mesh_device_bytes-before_shared < unshared_bytes);
    assert_int_equal(sulfur_graphics_mesh_destroy(unshared),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(second_target);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    sulfur_image_destroy(second_image);
    sulfur_image_destroy(image);
}

static void test_scene_renderer_shadows(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f positions[] = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1}};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_mesh_section section = {.topology=SULFUR_MESH_TRIANGLES,.index_count=6,.material=0};
    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_LAMBERT);
    const sulfur_scene_mesh mesh = {.geometry={.positions=positions,.normals=normals,.indices=indices,
        .vertex_count=4,.index_count=6,.sections=&section,.section_count=1,.materials=&material,.material_count=1}};
    sulfur_scene_node nodes[3];
    nodes[0] = sulfur_scene_node_default();
    nodes[0].mesh = 0U;
    nodes[0].local = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-3});
    nodes[1] = nodes[0];
    nodes[1].local = sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){0,0,-1.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){.25f,.25f,1}));
    nodes[2] = sulfur_scene_node_default();
    nodes[2].light = 0U;
    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    light.position = (sulfur_vec3d){0,0,1.5};
    light.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    light.inner_cone = .65f;
    light.outer_cone = .8f;
    light.range = 10.f;
    light.shadow = (sulfur_light_shadow){.requested=true,.resolution=128U,.intensity=1.f,
        .depth_bias=.0005f,.update=SULFUR_SHADOW_WHEN_INVALIDATED};
    const sulfur_scene_asset asset = {.nodes=nodes,.node_count=3,.meshes=&mesh,.mesh_count=1,.lights=&light,.light_count=1};
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_scene_instance_create(&asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context,instance,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera={.view=sulfur_mat4f_identity()},.depth={.test=true,.write=true}};
    assert_int_equal(sulfur_transform_orthographic_f32(-1,1,-1,1,.1f,10.f,&draw.camera.projection),SULFUR_STATUS_SUCCESS);
    float pixels[2][SIDE*SIDE*4U];
    for (unsigned i = 0U; i < 2U; ++i) {
        draw.shadow_atlas_size = i == 0U ? 0U : 128U;
        assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,fixture->target,&draw),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target,pixels[i],SIDE*SIDE*4U),SULFUR_STATUS_SUCCESS);
    }
    size_t shadowed = 0U;
    for (size_t i = 0U; i < SIDE*SIDE*4U; i += 4U) shadowed += pixels[0][i] > .85f && pixels[1][i] < .5f;
    assert_true(shadowed >= 20U);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.shadow_views,1U);
    assert_true(stats.shadow_device_bytes > 0U);
    assert_int_equal(sulfur_graphics_scene_renderer_invalidate_shadows(renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
}

static void test_x3d_scene_renderer(void **state)
{
    const struct fixture *fixture = *state;
    static const char xml[] =
        "<X3D profile='Interchange' version='4.0'><Scene>"
        "<Viewpoint position='0 0 5'/><DirectionalLight intensity='0' ambientIntensity='1'/>"
        "<Shape><Appearance><Material diffuseColor='.4 .2 .1' ambientIntensity='.5'/></Appearance>"
        "<Box size='2 2 1'/></Shape></Scene></X3D>";
    sulfur_x3d *document;
    assert_int_equal(sulfur_x3d_load_memory(xml,sizeof(xml)-1U,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(document),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context,instance,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth={.test=true,.write=true}};
    assert_int_equal(sulfur_graphics_scene_camera_prepare(instance,0U,1.f,&draw.camera),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,fixture->target,&draw),SULFUR_STATUS_SUCCESS);
    const sulfur_vec4f pixel = read_center(fixture);
    assert_float_equal(pixel.x,.2f,1e-5f);
    assert_float_equal(pixel.y,.1f,1e-5f);
    assert_float_equal(pixel.z,.05f,1e-5f);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(document);
}

enum { X3D_RENDER_WIDTH = 220, X3D_RENDER_HEIGHT = 130 };

static void render_x3d_primitive(sulfur_graphics_target *target, const sulfur_x3d *model,
    sulfur_scene_instance *instance, sulfur_graphics_scene_renderer *renderer, uint32_t viewpoint,
    float pixels[X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4])
{
    assert_int_equal(sulfur_x3d_select_viewpoint(model, instance, viewpoint), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    uint32_t occurrence;
    assert_int_equal(sulfur_x3d_get_viewpoint(model, viewpoint, &occurrence), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_int_equal(sulfur_graphics_scene_camera_prepare(instance, occurrence,
        (float)X3D_RENDER_WIDTH / X3D_RENDER_HEIGHT, &draw.camera), SULFUR_STATUS_SUCCESS);
    if (viewpoint == 0 && sulfur_x3d_get_scene_information(model)->viewpoint_count == 2) {
        assert_float_equal(draw.camera.origin.z, 3, 1e-6);
        assert_float_equal(draw.camera.view.m[6], 0, 1e-6);
    } else {
        assert_true(draw.camera.origin.y > 1);
        assert_true(fabsf(draw.camera.view.m[6]) > .25f);
    }

    const sulfur_vec3f bg = sulfur_x3d_get_scene_information(model)->background;
    assert_int_equal(sulfur_graphics_begin(target, X3D_RENDER_WIDTH, X3D_RENDER_HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){bg.x, bg.y, bg.z, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, &draw), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(target, pixels, X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4),
        SULFUR_STATUS_SUCCESS);
}

static void test_x3d_primitive_views(void **state)
{
    const struct fixture *fixture = *state;
    static const char *const primitives[] = {"<Box/>", "<Sphere/>", "<Cone/>", "<Cylinder/>"};
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture->context, X3D_RENDER_WIDTH,
        X3D_RENDER_HEIGHT, &target), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < sizeof(primitives) / sizeof(*primitives); ++i) {
        char xml[768];
        const int size = snprintf(xml, sizeof(xml), "<X3D profile='Interchange' version='4.0'><Scene>"
            "<Viewpoint position='0 0 3'/><Viewpoint position='0 2 3' orientation='1 0 0 -.588'/>"
            "<Shape><Appearance><Material diffuseColor='1 0 0' emissiveColor='.7 0 0'/></Appearance>%s"
            "</Shape></Scene></X3D>", primitives[i]);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, "primitive test", NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        sulfur_scene_instance *instance;
        sulfur_graphics_scene_renderer *renderer;
        assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model), &instance), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instance, &renderer), SULFUR_STATUS_SUCCESS);
        for (uint32_t view = 0; view < 2; ++view) {
            float pixels[X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4];
            render_x3d_primitive(target, model, instance, renderer, view, pixels);
            size_t visible = 0;
            for (size_t p = 0; p < X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT; ++p) {
                visible += pixels[4 * p] > .5f && pixels[4 * p + 1] < .05f && pixels[4 * p + 2] < .05f;
            }
            assert_true(visible > 100);
        }
        assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
    }
    sulfur_graphics_target_destroy(target);
}

static void test_x3d_solid(void **state)
{
    const struct fixture *fixture = *state;
    for (unsigned solid = 0; solid < 2; ++solid) {
        char xml[192];
        const int size = snprintf(xml, sizeof(xml), "<X3D profile='Interchange' version='3.3'><Scene>"
            "<Viewpoint position='0 0 0'/><Shape><Box solid='%s'/></Shape></Scene></X3D>",
            solid ? "true" : "false");
        sulfur_x3d_document *document;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        sulfur_scene_instance *instance;
        sulfur_graphics_scene_renderer *renderer;
        assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model), &instance), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instance, &renderer), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        uint32_t camera;
        assert_int_equal(sulfur_x3d_get_viewpoint(model, 0, &camera), SULFUR_STATUS_SUCCESS);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        assert_int_equal(sulfur_graphics_scene_camera_prepare(instance, camera, 1, &draw.camera), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
        const sulfur_vec4f pixel = read_center(fixture);
        assert_float_equal(pixel.x, solid ? 0 : 1, 1e-6f);
        assert_float_equal(pixel.y, solid ? 0 : 1, 1e-6f);
        assert_float_equal(pixel.z, solid ? 0 : 1, 1e-6f);
        assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
    }
}

static void read_group_pixels(sulfur_graphics_target *target, sulfur_graphics_scene_renderer *renderer,
    const sulfur_graphics_scene_draw *draw, sulfur_vec3f bg,
    float pixels[X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4], bool check_retention)
{
    assert_int_equal(sulfur_graphics_begin(target, X3D_RENDER_WIDTH, X3D_RENDER_HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){bg.x, bg.y, bg.z, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, draw), SULFUR_STATUS_SUCCESS);
    if (check_retention) {
        assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_RESOURCE_BUSY);
    }
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(target, pixels, X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4),
        SULFUR_STATUS_SUCCESS);
}

static void test_x3d_indexed_appearance(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Shape DEF='Panel'><Appearance><Material diffuseColor='0 0 0' transparency='.9'/></Appearance>"
        "<IndexedFaceSet ccw='false' coordIndex='0 3 2 1' colorPerVertex='false'>"
        "<Coordinate point='-3 .5 0  -1 .5 0  -1 2 0  -3 2 0'/><ColorRGBA color='0 1 0 .5'/>"
        "</IndexedFaceSet></Shape>"
        "<Transform scale='-1 1 1'><Shape USE='Panel'/></Transform>"
        "<Shape><Appearance><Material emissiveColor='1 1 0' diffuseColor='0 0 1'/></Appearance>"
        "<IndexedLineSet coordIndex='0 1 -1 2 3'><Coordinate point='-4 -1 0  -2 -1 0  2 -1 0  4 -1 0'/>"
        "</IndexedLineSet></Shape>"
        "<Shape><PointSet><Coordinate point='0 -3 0'/></PointSet></Shape>"
        "<Shape><Appearance><Material emissiveColor='0 1 0' transparency='.99'/></Appearance>"
        "<PointSet><Coordinate point='-2 -3 0'/><ColorRGBA color='1 0 0 .5'/></PointSet></Shape>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml)-1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture->context, X3D_RENDER_WIDTH, X3D_RENDER_HEIGHT,
        &target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_select_viewpoint(model, instance, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    uint32_t camera;
    assert_int_equal(sulfur_x3d_get_viewpoint(model, 0, &camera), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_int_equal(sulfur_graphics_scene_camera_prepare(instance, camera,
        (float)X3D_RENDER_WIDTH / X3D_RENDER_HEIGHT, &draw.camera), SULFUR_STATUS_SUCCESS);
    float pixels[X3D_RENDER_WIDTH * X3D_RENDER_HEIGHT * 4];
    unsigned previous_wires = 0;
    sulfur_graphics_scene_stats stats;
    for (unsigned pass = 0; pass < 2; ++pass) {
        read_group_pixels(target, renderer, &draw, (sulfur_vec3f){0}, pixels, false);
        unsigned left = 0, right = 0, wires = 0, red = 0, white = 0;
        for (unsigned y = 0; y < X3D_RENDER_HEIGHT; ++y) {
            for (unsigned x = 0; x < X3D_RENDER_WIDTH; ++x) {
                const float *p = pixels + 4 * (y * X3D_RENDER_WIDTH + x);
                if (p[1] > .26f && p[1] < .76f && p[0] < .02f && p[2] < .02f) {
                    left += x < X3D_RENDER_WIDTH / 2;
                    right += x >= X3D_RENDER_WIDTH / 2;
                }
                if (p[0] > .9f && p[1] > .9f && p[2] < .01f) {
                    assert_true(x < X3D_RENDER_WIDTH / 2 - 20 || x > X3D_RENDER_WIDTH / 2 + 20);
                    ++wires;
                }
                red += p[0] > .45f && p[0] < .55f && p[1] < .01f && p[2] < .01f;
                white += p[0] > .9f && p[1] > .9f && p[2] > .9f;
            }
        }
        assert_true(wires > 40);
        assert_true(red > 0 && red <= 16);
        assert_int_equal(white,red);
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.mesh_uploads, 4);
        assert_int_equal(stats.visible_occurrences, 5);
        if (pass != 0) {
            assert_int_equal(wires, previous_wires);
            assert_int_equal(left + right, 0);
            break;
        }
        assert_true(left > 400 && right > 400);
        previous_wires = wires;
        sulfur_scene_light headlight = asset->lights[0];
        headlight.enabled = false;
        assert_int_equal(sulfur_scene_instance_set_light(instance, 0, &headlight), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    }
    print_message("X3D sharing: 4 mesh uploads for 5 occurrences, %llu device bytes\n",
        (unsigned long long)stats.mesh_device_bytes);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_graphics_target_destroy(target);
}

struct x3d_material_render {
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
};

static struct x3d_material_render prepare_x3d_materials(const struct fixture *fixture, sulfur_x3d_document *document)
{
    struct x3d_material_render scene;
    sulfur_x3d_document_diagnostic diagnostic;
    const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &scene.model);
    if (status != SULFUR_STATUS_SUCCESS) {
        print_error("%s.%s at %zu: %s\n", diagnostic.node, diagnostic.field, diagnostic.line, diagnostic.reason);
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(scene.model), &scene.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, scene.instance, &scene.renderer),
        SULFUR_STATUS_SUCCESS);
    return scene;
}

static void release_x3d_materials(struct x3d_material_render scene)
{
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(scene.renderer), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(scene.instance);
    sulfur_x3d_destroy(scene.model);
}

static void draw_material_view(const struct x3d_material_render *scene, sulfur_graphics_target *target, uint32_t view,
    sulfur_graphics_scene_draw *draw, uint32_t width, uint32_t height)
{
    uint32_t camera;
    assert_int_equal(sulfur_x3d_select_viewpoint(scene->model, scene->instance, view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_viewpoint(scene->model, view, &camera), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene->renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_camera_prepare(scene->instance, camera, (float)width / height, &draw->camera),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_begin(target, width, height, 1), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f bg = sulfur_x3d_get_scene_information(scene->model)->background;
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){bg.x, bg.y, bg.z, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(scene->renderer, target, draw), SULFUR_STATUS_SUCCESS);
}

static sulfur_vec4f material_center(const struct fixture *fixture, const struct x3d_material_render *scene, uint32_t view,
    sulfur_graphics_scene_draw *draw)
{
    draw_material_view(scene, fixture->target, view, draw, SIDE, SIDE);
    return read_center(fixture);
}

static void assert_material_rgb(sulfur_vec4f pixel, float red, float green, float blue)
{
    assert_float_equal(pixel.x, red, 2e-4f);
    assert_float_equal(pixel.y, green, 2e-4f);
    assert_float_equal(pixel.z, blue, 2e-4f);
}

#define MATERIAL_VIEW_START "<X3D profile='Immersive' version='4.0'><Scene>" \
    "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/><Viewpoint position='0 0 -5' orientation='0 1 0 3.14159265'/>"
#define MATERIAL_VIEW_END "</Scene></X3D>"
#define TEST_QUAD "<Coordinate point='-1 -1 0  1 -1 0  1 1 0  -1 1 0'/>"

static sulfur_status resolve_render_inline(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    static const char child[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Transform translation='.25 0 0'><Inline global='true' url='&quot;parts/Panel.x3d&quot;'/></Transform>"
        "</Scene></X3D>";
    static const char panel[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<DirectionalLight global='true' color='1 1 1'/><Shape><Appearance>"
        "<Material ambientIntensity='0' diffuseColor='1 1 1'/>"
        "<ImageTexture url='&quot;../images/Panel.png&quot;'/>"
        "</Appearance><QuadSet>" TEST_QUAD
        "<TextureCoordinate point='.125 .125 .125 .125 .125 .125 .125 .125'/>"
        "</QuadSet></Shape></Scene></X3D>";
    (void)user;
    static const unsigned char image[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x04,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x26, 0x93, 0x09, 0x29, 0x00, 0x00, 0x00,
        0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0x7f, 0x41, 0x01,
        0x8e, 0x18, 0x88, 0xe3, 0x00, 0x00, 0x32, 0xb1, 0x1e, 0xf1, 0xcd, 0x25,
        0x1d, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
        0x60, 0x82,
    };
    if (strcmp(reference, "Child.x3d") == 0 && strcmp(source, "https://example.test/main.x3d") == 0) {
        *resource = (sulfur_asset_resource){.data = child, .size = sizeof(child) - 1};
        *location = (sulfur_asset_location){.resolved = "https://example.test/Child.x3d",.effective = "https://example.test/actual/Child.x3d"};
    } else if (strcmp(reference, "parts/Panel.x3d") == 0 && strcmp(source, "https://example.test/actual/Child.x3d") == 0) {
        *resource = (sulfur_asset_resource){.data = panel, .size = sizeof(panel) - 1};
        *location = (sulfur_asset_location){.resolved = "https://example.test/actual/parts/Panel.x3d",.effective = NULL};
    } else if (strcmp(reference, "../images/Panel.png") == 0 &&
        strcmp(source, "https://example.test/actual/parts/Panel.x3d") == 0) {
        *resource = (sulfur_asset_resource){.data = image, .size = sizeof(image)};
        *location = (sulfur_asset_location){.resolved = "https://example.test/actual/images/Panel.png",.effective = NULL};
    } else {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return resource->size <= limit ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static void test_inline_rendering(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_render_inline};
    for (unsigned global = 0; global < 2; ++global) {
        char xml[1400];
        const int size = snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='4.0'><Scene>"
            "<NavigationInfo headlight='false'/><Background skyColor='0 0 1'/><Viewpoint position='0 0 8'/>"
            "<Shape><Appearance><Material ambientIntensity='0' diffuseColor='1 1 1'/></Appearance>"
            "<QuadSet>" TEST_QUAD "</QuadSet></Shape>"
            "<Transform translation='-2.5 0 0'><Inline DEF='Prototype' global='%s' url='&quot;Child.x3d&quot;'/></Transform>"
            "<Transform translation='2 0 0'><Inline USE='Prototype'/></Transform></Scene></X3D>",
            global ? "true" : "false");
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        sulfur_x3d_document *document;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, "https://example.test/main.x3d",
            &config, NULL, &document), SULFUR_STATUS_SUCCESS);
        struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
        sulfur_x3d_document_destroy(document);
        assert_int_equal(sulfur_x3d_get_scene_information(scene.model)->unsupported_count, 0);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        draw_material_view(&scene, fixture->target, 0, &draw, SIDE, SIDE);
        float pixels[SIDE * SIDE * 4];
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, sizeof(pixels) / sizeof(*pixels)),
            SULFUR_STATUS_SUCCESS);
        const float *row = pixels + (SIDE / 2) * SIDE * 4;
        const float *left = row + 5 * 4, *center = row + (SIDE / 2) * 4, *right = row + 27 * 4;
        assert_true(left[0] > .2f && left[0] >= left[1] && left[1] > left[2]);
        assert_true(right[0] > .2f && right[0] >= right[1] && right[1] > right[2]);
        assert_float_equal(left[0], right[0], 1e-5);
        if (global) {
            assert_true(center[0] > .7f);
        } else {
            assert_float_equal(center[0], 0, 1e-5);
        }
        assert_float_equal(center[0], center[1], 1e-5);
        assert_float_equal(center[0], center[2], 1e-5);
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.mesh_uploads, 2);
        assert_int_equal(stats.textures, 1);
        assert_int_equal(stats.texture_upload_bytes, 64);
        release_x3d_materials(scene);
    }
}

static void grid_pixels(const struct fixture *fixture, const struct x3d_material_render *scene,
    uint32_t camera, sulfur_graphics_scene_draw *draw, float pixels[static SIDE * SIDE * 4])
{
    draw_material_view(scene, fixture->target, camera, draw, SIDE, SIDE);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4), SULFUR_STATUS_SUCCESS);
}

static void assert_grid_pixel(const float pixels[static SIDE * SIDE * 4], uint32_t x, uint32_t y,
    float red, float green, float blue)
{
    const float *pixel = pixels + (y * SIDE + x) * 4;
    if (fabsf(pixel[0] - red) > .05f || fabsf(pixel[1] - green) > .05f || fabsf(pixel[2] - blue) > .05f)
        print_message("Pixel (%u, %u): RGB (%f, %f, %f), expected (%f, %f, %f)\n",
            x, y, pixel[0], pixel[1], pixel[2], red, green, blue);
    assert_material_rgb((sulfur_vec4f){pixel[0], pixel[1], pixel[2], pixel[3]}, red, green, blue);
}

static void test_elevation_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Viewpoint position='0 8 0' orientation='1 0 0 -1.57079632679'/>"
        "<Viewpoint position='0 -8 0' orientation='1 0 0 1.57079632679'/>"
        "<Background skyColor='0 0 1'/><NavigationInfo headlight='false'/>"
        "<Transform translation='-3 0 -1'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/></Appearance>"
        "<ElevationGrid xDimension='3' zDimension='2' zSpacing='2' solid='false' colorPerVertex='false' "
        "height='0 0 0 .4 0 .2'><ColorRGBA color='1 0 0 .5  0 1 0 1'/></ElevationGrid></Shape></Transform>"
        "<Transform translation='1 0 -1'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/>"
        "<PixelTexture DEF='Checks' image='2 2 3 0xff0000 0x00ff00 0xffffff 0x00ffff'/></Appearance>"
        "<ElevationGrid DEF='Tile' xDimension='2' zDimension='2' xSpacing='2' zSpacing='2' "
        "height='0 .3 -.2 0'/></Shape></Transform>"
        "<Transform translation='1 0 1.3'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/>"
        "<PixelTexture USE='Checks'/><TextureTransform scale='1 -1' translation='0 1'/></Appearance>"
        "<ElevationGrid USE='Tile'/></Shape></Transform>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(scene.model)->unsupported_count, 0);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    grid_pixels(fixture, &scene, 0, &draw, pixels);
    assert_grid_pixel(pixels, 3, 13, .5, 0, .5);
    assert_grid_pixel(pixels, 6, 19, .5, 0, .5);
    assert_grid_pixel(pixels, 8, 13, 0, 1, 0);
    assert_grid_pixel(pixels, 10, 19, 0, 1, 0);
    assert_grid_pixel(pixels, 23, 13, 1, 0, 0);
    assert_grid_pixel(pixels, 28, 13, 0, 1, 0);
    assert_grid_pixel(pixels, 23, 19, 1, 1, 1);
    assert_grid_pixel(pixels, 28, 19, 0, 1, 1);
    grid_pixels(fixture, &scene, 1, &draw, pixels);
    assert_grid_pixel(pixels, 3, 13, .5, 0, .5);
    assert_grid_pixel(pixels, 8, 13, 0, 1, 0);
    assert_grid_pixel(pixels, 23, 13, 0, 0, 1);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads, 2);
    assert_int_equal(stats.textures, 1);
    assert_int_equal(stats.texture_upload_bytes, 16);
    release_x3d_materials(scene);
}

static void test_elevation_crease_lighting(void **state)
{
    const struct fixture *fixture = *state;
    float samples[3][SIDE * SIDE * 4];
    for (unsigned i = 0; i < 3; ++i) {
        char xml[850];
        const int size = snprintf(xml, sizeof(xml), "<X3D profile='Full' version='4.0'><Scene>"
            "<Viewpoint position='0 8 0' orientation='1 0 0 -1.57079632679'/>"
            "<NavigationInfo headlight='false'/><DirectionalLight direction='0 -1 0' intensity='.7'/>"
            "<Transform translation='-2 0 -1'><Shape><Appearance><Material diffuseColor='1 1 1' ambientIntensity='0'/>"
            "</Appearance><ElevationGrid xDimension='3' zDimension='2' xSpacing='2' zSpacing='2' "
            "height='0 0 2 0 0 2' creaseAngle='%s'/></Shape></Transform></Scene></X3D>",
            i == 0 ? "0" : i == 1 ? ".5" : "1");
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        sulfur_x3d_document *document;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, NULL, NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
        sulfur_x3d_document_destroy(document);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        grid_pixels(fixture, &scene, 0, &draw, samples[i]);
        release_x3d_materials(scene);
    }
    const size_t near_crease = (16 * SIDE + 15) * 4, slope = (16 * SIDE + 24) * 4;
    assert_true(samples[0][near_crease] > samples[0][slope] + .12f);
    assert_float_equal(samples[0][near_crease], samples[1][near_crease], .001);
    assert_true(samples[2][near_crease] < samples[1][near_crease] - .025f);
    assert_true(samples[2][slope] > samples[1][slope] + .025f);
}

static void test_geometry2d_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<OrthoViewpoint position='0 0 6' fieldOfView='-3 -3 3 3'/>"
        "<OrthoViewpoint position='0 0 -6' orientation='0 1 0 3.14159265358979' fieldOfView='-3 -3 3 3'/>"
        "<Background skyColor='0 0 1'/><NavigationInfo headlight='false'/>"
        "<Transform translation='-1.5 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/>"
        "<PixelTexture image='2 1 3 0xff0000 0x00ff00'/></Appearance><Rectangle2D solid='true'/></Shape></Transform>"
        "<Transform translation='1.5 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 0'/></Appearance>"
        "<Disk2D innerRadius='.5'/></Shape></Transform>"
        "<Transform translation='0 1.75 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 0 1'/></Appearance>"
        "<ArcClose2D closureType='CHORD'/></Shape></Transform>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    const struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    grid_pixels(fixture, &scene, 0, &draw, pixels);
    assert_grid_pixel(pixels, 6, 16, 1, 0, 0);
    assert_grid_pixel(pixels, 10, 16, 0, 1, 0);
    assert_grid_pixel(pixels, 24, 16, 0, 0, 1);
    assert_grid_pixel(pixels, 28, 16, 1, 1, 0);
    assert_grid_pixel(pixels, 19, 3, 1, 0, 1);
    assert_grid_pixel(pixels, 16, 5, 0, 0, 1);
    grid_pixels(fixture, &scene, 1, &draw, pixels);
    assert_grid_pixel(pixels, 26, 16, 0, 0, 1);
    assert_grid_pixel(pixels, 3, 16, 1, 1, 0);
    release_x3d_materials(scene);
}

static void test_nurbs_surface_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<OrthoViewpoint position='0 0 8' fieldOfView='-3 -3 3 3'/>"
        "<OrthoViewpoint position='0 0 -8' orientation='0 1 0 3.14159265358979' fieldOfView='-3 -3 3 3'/>"
        "<Background skyColor='0 0 1'/><NavigationInfo headlight='false'/>"
        "<Transform translation='-1.5 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 1' transparency='.5'/>"
        "<PixelTexture image='2 1 3 0xff0000 0x00ff00'/></Appearance>"
        "<NurbsPatchSurface DEF='Shared' uDimension='3' vDimension='2' vOrder='2' uTessellation='8'>"
        "<Coordinate point='-1 -1 0 0 -1 1 1 -1 0 -1 1 0 0 1 1 1 1 0'/>"
        "<NurbsTextureCoordinate uDimension='2' vDimension='2' uOrder='2' vOrder='2' controlPoint='1 0 0 0 1 1 0 1'/>"
        "</NurbsPatchSurface></Shape></Transform>"
        "<Transform translation='-1.5 -2.25 0' scale='.35 .35 1'><Shape><Appearance><UnlitMaterial emissiveColor='0 1 1'/></Appearance>"
        "<NurbsPatchSurface USE='Shared'/></Shape></Transform>"
        "<Transform translation='1.5 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 1 0'/></Appearance>"
        "<NurbsTrimmedSurface uDimension='2' vDimension='2' uOrder='2' vOrder='2' solid='false'>"
        "<Coordinate point='-1 -1 0 1 -1 0 -1 1 0 1 1 0'/>"
        "<Contour2D><ContourPolyline2D controlPoint='0 0 1 0 1 1 0 1 0 0'/></Contour2D>"
        "<Contour2D><ContourPolyline2D controlPoint='.25 .25 .25 .75 .75 .75 .75 .25 .25 .25'/></Contour2D>"
        "</NurbsTrimmedSurface></Shape></Transform>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    grid_pixels(fixture,&scene,0,&draw,pixels);
    assert_grid_pixel(pixels,6,16,0,.5,.5);
    assert_grid_pixel(pixels,10,16,.5,0,.5);
    assert_grid_pixel(pixels,24,16,0,0,1);
    assert_grid_pixel(pixels,28,16,1,1,0);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,2);
    grid_pixels(fixture,&scene,1,&draw,pixels);
    assert_grid_pixel(pixels,26,16,0,0,1);
    assert_grid_pixel(pixels,3,16,1,1,0);
    release_x3d_materials(scene);
}

static void test_extrusion_caps_and_sharing(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Viewpoint position='0 .5 5'/><Viewpoint position='0 5 0' orientation='1 0 0 -1.57079632679'/>"
        "<Viewpoint position='0 -5 0' orientation='1 0 0 1.57079632679'/>"
        "<Background skyColor='0 0 1'/><NavigationInfo headlight='false'/>"
        "<Shape><Appearance><UnlitMaterial DEF='Red' emissiveColor='1 0 0' transparency='.5'/></Appearance>"
        "<Extrusion DEF='Concave' crossSection='-1 -1 -1 1 0 1 0 0 1 0 1 -1 -1 -1' convex='false'/></Shape>"
        "<Transform translation='2.4 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='0 1 0'/></Appearance>"
        "<Extrusion USE='Concave'/></Shape></Transform></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    grid_pixels(fixture, &scene, 0, &draw, pixels);
    assert_grid_pixel(pixels, 12, 16, .5, 0, .5);
    grid_pixels(fixture, &scene, 1, &draw, pixels);
    assert_grid_pixel(pixels, 11, 21, .5, 0, .5);
    assert_grid_pixel(pixels, 21, 21, 0, 0, 1);
    grid_pixels(fixture, &scene, 2, &draw, pixels);
    assert_grid_pixel(pixels, 11, 13, .5, 0, .5);
    assert_grid_pixel(pixels, 21, 13, 0, 0, 1);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads, 1);
    assert_int_equal(stats.visible_occurrences, 2);
    release_x3d_materials(scene);
}

static void test_extrusion_texture_and_crease(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Viewpoint position='0 .5 4'/><Viewpoint position='0 5 0' orientation='1 0 0 -1.57079632679'/>"
        "<Viewpoint position='0 -5 0' orientation='1 0 0 1.57079632679'/>"
        "<Background skyColor='0 0 1'/><NavigationInfo headlight='false'/>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/>"
        "<UnlitMaterial containerField='backMaterial' emissiveColor='1 0 0'/>"
        "<PixelTexture image='1 2 3 0xff0000 0x00ff00'/></Appearance>"
        "<Extrusion beginCap='false' solid='false'/></Shape></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    grid_pixels(fixture, &scene, 0, &draw, pixels);
    assert_grid_pixel(pixels, 16, 12, 0, 1, 0);
    assert_grid_pixel(pixels, 16, 20, 1, 0, 0);
    grid_pixels(fixture, &scene, 1, &draw, pixels);
    assert_grid_pixel(pixels, 16, 12, 1, 0, 0);
    assert_grid_pixel(pixels, 16, 20, 0, 1, 0);
    grid_pixels(fixture, &scene, 2, &draw, pixels);
    assert_grid_pixel(pixels, 16, 12, 0, 0, 0);
    assert_grid_pixel(pixels, 16, 20, 1, 0, 0);
    release_x3d_materials(scene);

    const char seam[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Viewpoint position='3 .5 3' orientation='0 1 0 .785398163397'/>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='1 1 1'/>"
        "<PixelTexture image='4 1 3 0xff0000 0xffffff 0xffffff 0x00ff00'/></Appearance>"
        "<Extrusion/></Shape></Scene></X3D>";
    assert_int_equal(sulfur_x3d_document_load_memory(seam, sizeof(seam) - 1, NULL, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    grid_pixels(fixture, &scene, 0, &draw, pixels);
    assert_grid_pixel(pixels, 12, 16, 0, 1, 0);
    assert_grid_pixel(pixels, 20, 16, 1, 0, 0);
    release_x3d_materials(scene);

    float red[2];
    for (unsigned i = 0; i < 2; ++i) {
        char lit[600];
        const int size = snprintf(lit, sizeof(lit), "<X3D profile='Full' version='4.0'><Scene>"
            "<Viewpoint position='0 .5 4'/><NavigationInfo headlight='false'/>"
            "<DirectionalLight direction='0 0 -1'/><Shape><Appearance>"
            "<Material diffuseColor='1 1 1' ambientIntensity='0'/></Appearance>"
            "<Extrusion creaseAngle='%u'/></Shape></Scene></X3D>", i * 3);
        assert_true(size > 0 && (size_t)size < sizeof(lit));
        assert_int_equal(sulfur_x3d_document_load_memory(lit, (size_t)size, NULL, NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        scene = prepare_x3d_materials(fixture, document);
        sulfur_x3d_document_destroy(document);
        grid_pixels(fixture, &scene, 0, &draw, pixels);
        red[i] = pixels[(16 * SIDE + 27) * 4];
        release_x3d_materials(scene);
    }
    assert_true(red[0] > .9f);
    assert_true(red[1] < red[0] - .1f && red[1] > .4f);
}

static void test_x3d_declarative_geometry_and_background(void **state)
{
    const struct fixture *fixture = *state;
    static const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<OrthoViewpoint position='0 1 4' fieldOfView='-2 -2 2 2'/>"
        "<Background DEF='Sky' skyColor='0 0 1'/><Background DEF='Other'/>"
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<CoordinateInterpolator DEF='Path' key='0 1' keyValue='0 0 0 0 1 0 0 0 0 0 5 0'/>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='1 0 0'/></Appearance><Extrusion DEF='Sweep'/></Shape>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Path' toField='set_fraction'/>"
        "<ROUTE fromNode='Path' fromField='value_changed' toNode='Sweep' toField='set_spine'/>"
        "<ROUTE fromNode='Sky' fromField='skyColor_changed' toNode='Other' toField='set_skyColor'/>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t sky = sulfur_x3d_find_def(document,"Sky")->id;
    struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.draw_background = true,.depth = {.test = true,.write = true}};
    float pixels[SIDE*SIDE*4];
    grid_pixels(fixture,&scene,0,&draw,pixels);
    assert_grid_pixel(pixels,16,8,0,0,1);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,sky,"set_skyColor",SULFUR_X3D_MFCOLOR,
        (double[]){0,1,0},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    grid_pixels(fixture,&scene,0,&draw,pixels);
    assert_grid_pixel(pixels,16,8,1,0,0);
    assert_grid_pixel(pixels,2,8,0,1,0);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,1);
    assert_int_equal(stats.mesh_attribute_updates,1);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_x3d_face_material_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const struct {
        const char *appearance, *transform, *geometry;
        sulfur_vec3f front, back;
    } cases[] = {
        {"<Appearance><Material diffuseColor='1 0 0'/><Material containerField='backMaterial' "
          "diffuseColor='0 1 0' transparency='.5'/></Appearance>",
         "", "solid='false'", {1,0,0}, {0,.5f,.5f}},
        {"<Appearance><Material diffuseColor='1 0 0' transparency='.75'/><Material containerField='backMaterial' "
          "diffuseColor='0 1 0'/></Appearance>",
         "scale='-1 1 1'", "solid='false'", {.25f,0,.75f}, {0,1,0}},
        {"<Appearance><TwoSidedMaterial diffuseColor='1 0 0' transparency='.25' separateBackColor='true' "
          "backDiffuseColor='0 1 0' backTransparency='.75'/></Appearance>",
         "", "solid='false' ccw='false'", {0,.25f,.75f}, {.75f,0,.25f}},
        {"<Appearance><TwoSidedMaterial diffuseColor='1 0 0' backDiffuseColor='0 1 0'/></Appearance>",
         "", "solid='false'", {1,0,0}, {1,0,0}},
        {"<Appearance><UnlitMaterial emissiveColor='1 0 0'/><UnlitMaterial containerField='backMaterial' "
          "emissiveColor='0 1 0'/></Appearance>",
         "", "", {1,0,0}, {0,0,1}},
        {"<Appearance alphaMode='MASK' alphaCutoff='.6'><UnlitMaterial emissiveColor='1 0 0' transparency='.35'/>"
          "<UnlitMaterial emissiveColor='0 1 0' transparency='.5' containerField='backMaterial'/></Appearance>",
         "", "solid='false'", {1,0,0}, {0,0,1}},
        {"<Appearance alphaMode='OPAQUE'><UnlitMaterial emissiveColor='1 0 0' transparency='1'/>"
          "<UnlitMaterial emissiveColor='0 1 0' transparency='.9' containerField='backMaterial'/></Appearance>",
         "", "solid='false'", {1,0,0}, {0,1,0}},
        {"<Appearance alphaMode='BLEND'><UnlitMaterial emissiveColor='1 0 0' transparency='.5'/>"
          "<UnlitMaterial emissiveColor='0 1 0' transparency='.25' containerField='backMaterial'/></Appearance>",
         "", "solid='false'", {.5f,0,.5f}, {0,.75f,.25f}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1300];
        const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<Transform %s><Shape>%s<QuadSet %s>" TEST_QUAD "</QuadSet></Shape></Transform>" MATERIAL_VIEW_END,
            cases[i].transform, cases[i].appearance, cases[i].geometry);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        sulfur_x3d_document *document;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, NULL, NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
        sulfur_x3d_document_destroy(document);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_NONE}};
        const sulfur_vec3f expected[] = {cases[i].front, cases[i].back};
        for (unsigned side = 0; side < 2; ++side) {
            const sulfur_vec4f pixel = material_center(fixture, &scene, side, &draw);
            if (fabsf(pixel.x - expected[side].x) + fabsf(pixel.y - expected[side].y) + fabsf(pixel.z - expected[side].z) > .002f) {
                print_error("Case %zu, view %u rendered %.4f %.4f %.4f\n", i, side, pixel.x, pixel.y, pixel.z);
            }
            assert_material_rgb(pixel, expected[side].x, expected[side].y, expected[side].z);
        }
        if (i == 0) {
            draw.depth.cull = SULFUR_GRAPHICS_CULL_FRONT;
            assert_material_rgb(material_center(fixture, &scene, 0, &draw), 0, 0, 1);
            assert_material_rgb(material_center(fixture, &scene, 1, &draw), 0, .5f, .5f);
        }
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.mesh_uploads, 1);
        assert_int_equal(stats.draw_sections, i == 3 || i == 4 ? 1 : 2);
        release_x3d_materials(scene);
    }
}

static void test_x3d_back_material_updates(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = MATERIAL_VIEW_START
        "<Shape DEF='Visible'><Appearance><UnlitMaterial DEF='Front' emissiveColor='1 0 0'/></Appearance>"
         "<QuadSet DEF='Quad' solid='false'>" TEST_QUAD "</QuadSet></Shape>"
        "<Transform translation='10 0 0'><Shape><Appearance><UnlitMaterial USE='Front'/>"
         "<UnlitMaterial DEF='Back' containerField='backMaterial' emissiveColor='0 1 0'/></Appearance>"
         "<QuadSet USE='Quad'/></Shape></Transform>" MATERIAL_VIEW_END;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml)-1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(scene.model, sulfur_x3d_find_def(document, "Visible")->id, &binding),
        SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(scene.model);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset, binding.definition, UINT32_MAX);
    assert_int_equal(sulfur_x3d_get_binding(scene.model, sulfur_x3d_find_def(document, "Back")->id, &binding), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), 1, 0, 0);
    const sulfur_mesh_material *inherited;
    assert_int_equal(sulfur_scene_instance_get_shared_material(scene.instance, binding.material, &inherited),
        SULFUR_STATUS_SUCCESS);
    sulfur_mesh_material edit = *inherited;
    assert_int_equal(sulfur_scene_instance_set_occurrence_back_material(scene.instance, occurrence, 0, &edit), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), 0, 1, 0);
    edit.emissive = (sulfur_vec3f){.8f,.4f,.2f};
    edit.opacity = .5f;
    assert_int_equal(sulfur_scene_instance_set_occurrence_back_material(scene.instance, occurrence, 0, &edit), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), .4f, .2f, .6f);
    assert_material_rgb(material_center(fixture, &scene, 0, &draw), 1, 0, 0);
    assert_int_equal(sulfur_scene_instance_set_occurrence_back_material(scene.instance, occurrence, 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), 1, 0, 0);

    assert_int_equal(sulfur_scene_instance_set_local(scene.instance, occurrence, sulfur_transform_translation_f32((sulfur_vec3f){-10,0,0})),
        SULFUR_STATUS_SUCCESS);
    uint32_t shared_shape = UINT32_MAX;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (i != occurrence && asset->nodes[i].mesh != UINT32_MAX) shared_shape = i;
    }
    assert_int_not_equal(shared_shape, UINT32_MAX);
    const sulfur_scene_placement placement = {.enabled = true};
    assert_int_equal(sulfur_scene_instance_set_placement(scene.instance, asset->nodes[shared_shape].parent,
        &placement), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), 0, 1, 0);
    assert_int_equal(sulfur_scene_instance_set_shared_material(scene.instance, binding.material, &edit), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), .4f, .2f, .6f);
    sulfur_scene_instance_reset(scene.instance);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), 1, 0, 0);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads, 1);
    assert_true(stats.material_updates >= 3);
    release_x3d_materials(scene);
}

static void test_x3d_advanced_shading(void **state)
{
    const struct fixture *fixture = *state;
    const char *appearances[] = {
        "<Material diffuseColor='.4 .2 .1' ambientIntensity='.5'/>",
        "<Material diffuseColor='0 0 0' emissiveColor='.25 .5 .75'/>",
        "<Material diffuseColor='0 0 0' specularColor='1 1 1' shininess='.01'/>",
        "<Material diffuseColor='0 0 0' specularColor='1 1 1' shininess='.9'/>",
        "<PhysicalMaterial baseColor='.3 .2 .1' metallic='0' roughness='.6'/>",
        "<PhysicalMaterial baseColor='.3 .2 .1' metallic='1' roughness='.6'/>",
        "<PhysicalMaterial baseColor='.3 .2 .1' metallic='1' roughness='.2' normalScale='0' occlusionStrength='0'/>",
        "<PhysicalMaterial baseColor='.3 .2 .1' metallic='1' roughness='.2'/>",
        "<UnlitMaterial/>",
        "<UnlitMaterial emissiveColor='.25 .5 .75' transparency='.5'/>",
        "<PhysicalMaterial emissiveColor='.25 .5 .75' transparency='.5'/>",
        "<UnlitMaterial emissiveColor='0 1 0' transparency='.99'/>",
        "<UnlitMaterial emissiveColor='0 1 0' transparency='.99'/>",
        "<UnlitMaterial emissiveColor='0 1 0' transparency='.8'/>",
    };
    sulfur_graphics_light light = {.type = SULFUR_LIGHT_DIRECTIONAL, .enabled = true,
        .color = {1,1,1}, .direction = {0,0,-1}, .intensity = .5f,
        .profile = {.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT, .ambient = 0,
            .color_encoding = SULFUR_COLOR_LINEAR}};
    float highlights[2], metals[4];
    for (size_t i = 0; i < sizeof(appearances) / sizeof(*appearances); ++i) {
        const char *geometry = i == 11 || i == 12 ? i == 11 ?
            "<QuadSet>" TEST_QUAD "<ColorRGBA color='1 0 0 1  1 0 0 1  1 0 0 1  1 0 0 1'/></QuadSet>" :
            "<QuadSet>" TEST_QUAD "<ColorRGBA color='1 0 0 .5  1 0 0 .5  1 0 0 .5  1 0 0 .5'/></QuadSet>" :
            i == 13 ? "<QuadSet>" TEST_QUAD "<Color color='1 0 0  1 0 0  1 0 0  1 0 0'/></QuadSet>" :
            "<QuadSet>" TEST_QUAD "</QuadSet>";
        char xml[1300];
        const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<NavigationInfo headlight='false'/><Shape><Appearance>%s</Appearance>%s</Shape>" MATERIAL_VIEW_END,
            appearances[i], geometry);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        sulfur_x3d_document *document;
        assert_int_equal(sulfur_x3d_document_load_memory(xml, (size_t)size, NULL, NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
        sulfur_x3d_document_destroy(document);
        light.intensity = i == 0 ? 0 : .5f;
        light.profile.ambient = i == 0 ? .5f : 0;
        light.direction = i == 2 || i == 3 ? (sulfur_vec3f){.5f, 0, -.8660254f} : (sulfur_vec3f){0,0,-1};
        sulfur_graphics_scene_draw draw = {.additional_lights = &light, .additional_light_count = i != 1 && i != 10,
            .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        const sulfur_vec4f pixel = material_center(fixture, &scene, 0, &draw);
        if (i == 0) assert_material_rgb(pixel, .1f, .05f, .025f);
        if (i == 1) assert_material_rgb(pixel, .25f, .5f, .75f);
        if (i == 2 || i == 3) highlights[i-2] = pixel.x;
        if (i >= 4 && i <= 7) metals[i-4] = pixel.x;
        if (i == 8) assert_material_rgb(pixel, 1, 1, 1);
        if (i == 9 || i == 10) assert_material_rgb(pixel, .125f, .25f, .875f);
        if (i == 11) assert_material_rgb(pixel, 1, 0, 0);
        if (i == 12) assert_material_rgb(pixel, .5f, 0, .5f);
        if (i == 13) assert_material_rgb(pixel, .2f, 0, .8f);
        if (i == 8 || i == 9) {
            draw.additional_light_count = 0;
            const sulfur_vec4f without = material_center(fixture, &scene, 0, &draw);
            assert_material_rgb(without, pixel.x, pixel.y, pixel.z);
        }
        release_x3d_materials(scene);
    }
    assert_true(highlights[0] > highlights[1] + .1f);
    assert_true(fabsf(metals[0] - metals[1]) > .005f);
    assert_true(metals[2] > metals[1] + .1f);
    assert_float_equal(metals[2], metals[3], 1e-5f);
}

static void test_x3d_material_transparency_order(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = MATERIAL_VIEW_START
        "<Transform translation='0 0 1'><Shape><Appearance><UnlitMaterial emissiveColor='1 0 0' transparency='.5'/>"
        "</Appearance><QuadSet DEF='Q' solid='false'>" TEST_QUAD "</QuadSet></Shape></Transform>"
        "<Transform translation='0 0 -1'><Shape><Appearance><UnlitMaterial emissiveColor='0 1 0' transparency='.5'/>"
        "</Appearance><QuadSet USE='Q'/></Shape></Transform>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='0 0 1'/></Appearance>"
        "<QuadSet>" TEST_QUAD "</QuadSet></Shape>" MATERIAL_VIEW_END;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml)-1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture, &scene, 0, &draw), .5f, 0, .5f);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), .25f, .5f, .25f);
    draw.depth.test = draw.depth.write = false;
    assert_material_rgb(material_center(fixture, &scene, 0, &draw), .5f, .25f, .25f);
    release_x3d_materials(scene);
}

static void test_x3d_unlit_lines_points(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = MATERIAL_VIEW_START
        "<Shape><Appearance><UnlitMaterial DEF='Yellow' emissiveColor='1 1 0'/></Appearance>"
        "<LineSet vertexCount='2'><Coordinate point='-1 .5 0 1 .5 0'/></LineSet></Shape>"
        "<Shape><Appearance><UnlitMaterial USE='Yellow'/></Appearance>"
        "<IndexedLineSet coordIndex='0 1'><Coordinate point='-1 0 0 1 0 0'/>"
        "<ColorRGBA color='0 1 0 .5 0 1 0 .5'/></IndexedLineSet></Shape>"
        "<Shape><Appearance><UnlitMaterial USE='Yellow'/></Appearance>"
        "<PointSet><Coordinate point='0 -.5 0'/></PointSet></Shape>"
        "<Shape><Appearance><UnlitMaterial USE='Yellow'/></Appearance>"
        "<PointSet><Coordinate point='0 -1 0'/><Color color='1 0 0'/></PointSet></Shape>"
        MATERIAL_VIEW_END;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml)-1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE * SIDE * 4];
    for (unsigned pass = 0; pass < 2; ++pass) {
        draw_material_view(&scene, fixture->target, 0, &draw, SIDE, SIDE);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4), SULFUR_STATUS_SUCCESS);
        unsigned yellow = 0, green = 0, red = 0;
        for (size_t p = 0; p < SIDE * SIDE; ++p) {
            const float *c = pixels + p * 4;
            yellow += c[0] > .99f && c[1] > .99f && c[2] < .01f;
            green += c[0] < .01f && fabsf(c[1] - .5f) < .01f && fabsf(c[2] - .5f) < .01f;
            red += c[0] > .99f && c[1] < .01f && c[2] < .01f;
        }
        assert_true(yellow > 10 && green > 10);
        assert_true(red > 0 && red <= 16);
        if (pass == 0) {
            sulfur_scene_light headlight = sulfur_x3d_get_scene(scene.model)->lights[0];
            headlight.enabled = false;
            assert_int_equal(sulfur_scene_instance_set_light(scene.instance, 0, &headlight), SULFUR_STATUS_SUCCESS);
        }
    }
    release_x3d_materials(scene);
}

static struct x3d_material_render texture_scene(const struct fixture *fixture, const char *xml, size_t size)
{
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, size, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_document_destroy(document);
    return scene;
}

static void test_x3d_polypoint_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D version='4.0' profile='Immersive'><Scene><Viewpoint position='0 0 4'/>"
        "<Shape><Appearance><Material diffuseColor='1 0 0' emissiveColor='0 0 1'/></Appearance>"
        "<Polypoint2D point='-.75 0 .75 0'/></Shape>"
        "<Shape><Polypoint2D point='0 .75'/></Shape></Scene></X3D>";
    struct x3d_material_render scene = texture_scene(fixture,xml,sizeof(xml)-1);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true,.cull = SULFUR_GRAPHICS_CULL_BACK}};
    float pixels[SIDE*SIDE*4];
    draw_material_view(&scene,fixture->target,0,&draw,SIDE,SIDE);
    assert_int_equal(sulfur_graphics_end(fixture->target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target,pixels,SIDE*SIDE*4),SULFUR_STATUS_SUCCESS);
    uint32_t blue_left = 0, blue_right = 0, white = 0;
    for (uint32_t i = 0; i < SIDE*SIDE; ++i) {
        const float *p = pixels+i*4;
        if (p[2] < .95f) continue;
        if (p[0] > .95f && p[1] > .95f) ++white;
        else {
            assert_true(p[0] < .05f && p[1] < .05f);
            if (i % SIDE < SIDE/2) ++blue_left;
            else ++blue_right;
        }
    }
    assert_true(blue_left > 0 && blue_right > 0 && white > 0);
    assert_true(blue_left+blue_right+white <= 48);
    const float *center = pixels+4*(SIDE*(SIDE/2)+SIDE/2);
    assert_true(center[0] < .05f && center[1] < .05f && center[2] < .05f);
    release_x3d_materials(scene);
}

static void test_x3d_script_geometry_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D version='4.0' profile='Immersive'><Scene><Viewpoint position='0 0 4'/>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='1 .25 0'/></Appearance>"
        "<IndexedFaceSet DEF='Surface' solid='false'><Coordinate DEF='Coordinates'/></IndexedFaceSet></Shape>"
        "<Script DEF='Generator'><field name='point' type='MFVec3f' accessType='outputOnly'/>"
        "<field name='index' type='MFInt32' accessType='outputOnly'/>"
        "<field name='move' type='SFFloat' accessType='inputOnly'/><![CDATA["
        "function initialize(){index=new MFInt32(0,1,2,-1);move(0);}"
        "function move(x){point=new MFVec3f(new SFVec3f(x-1,-1,0),new SFVec3f(x+1,-1,0),new SFVec3f(x,1,0));}"
        "]]></Script><ROUTE fromNode='Generator' fromField='index' toNode='Surface' toField='set_coordIndex'/>"
        "<ROUTE fromNode='Generator' fromField='point' toNode='Coordinates' toField='set_point'/>"
        "</Scene></X3D>";
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    const uint32_t script_id = sulfur_x3d_find_def(document,"Generator")->id;
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    const char *runfiles = getenv("TEST_SRCDIR"), *workspace = getenv("TEST_WORKSPACE");
    assert_non_null(runfiles);
    assert_non_null(workspace);
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",runfiles,workspace, getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true}};
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,0);
    for (unsigned i = 0; i < 1000 && sulfur_x3d_runtime_scripts_pending(runtime); ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
        (void)thrd_sleep(&(const struct timespec){.tv_nsec = 1000000},NULL);
    }
    assert_false(sulfur_x3d_runtime_scripts_pending(runtime));
    assert_null(sulfur_x3d_runtime_script_error(runtime));
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,.25f,0);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,script_id,"move",SULFUR_X3D_SFFLOAT,&(const double){6},1),
        SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 1000 && sulfur_x3d_runtime_scripts_pending(runtime); ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
        (void)thrd_sleep(&(const struct timespec){.tv_nsec = 1000000},NULL);
    }
    assert_false(sulfur_x3d_runtime_scripts_pending(runtime));
    assert_null(sulfur_x3d_runtime_script_error(runtime));
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,0);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_authored_x3d_light_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char traditional[] = "<Shape><Appearance><Material diffuseColor='.5 .5 .5' ambientIntensity='.5'/>"
        "</Appearance><IndexedFaceSet solid='false' coordIndex='0 1 2 3 -1'>" TEST_QUAD "</IndexedFaceSet></Shape>";
    const struct {
        const char *configuration, *lights, *open, *close, *shape;
        sulfur_vec3f expected;
    } cases[] = {
        {"<NavigationInfo headlight='false'/>","", "", "", traditional,{0,0,0}},
        {"","<DirectionalLight color='0 1 0' intensity='.4'/>", "", "", traditional,{.5f,.7f,.5f}},
        {"<NavigationInfo headlight='false'/>","<DirectionalLight color='0 1 0' intensity='.4'/>", "", "", traditional,{0,.2f,0}},
        {"<NavigationInfo headlight='false'/>","<DirectionalLight direction='0 0 1'/>", "", "", traditional,{0,0,0}},
        {"<NavigationInfo headlight='false'/>","<Transform rotation='0 1 0 3.14159265' translation='100 0 0'>"
            "<DirectionalLight direction='0 0 1' global='true'/></Transform>", "", "", traditional,{.5f,.5f,.5f}},
        {"<NavigationInfo headlight='false'/>","<Group><DirectionalLight/></Group>", "", "", traditional,{0,0,0}},
        {"<NavigationInfo headlight='false'/>","<Group><DirectionalLight global='true'/></Group>", "", "", traditional,{.5f,.5f,.5f}},
        {"<NavigationInfo headlight='false'/>","<Group><DirectionalLight color='1 0 0'/><Group>", "", "</Group></Group>",
            traditional,{.5f,0,0}},
        {"<NavigationInfo headlight='false'/>","<DirectionalLight intensity='0' ambientIntensity='.8' color='0 0 1'/>", "", "",
            traditional,{0,0,.2f}},
        {"<NavigationInfo headlight='false'/>","<DirectionalLight on='false' intensity='2' ambientIntensity='1'/>", "", "",
            traditional,{0,0,0}},
        {"<NavigationInfo headlight='false'/>","<DirectionalLight intensity='3' color='1 0 0'/>", "", "", traditional,{1,0,0}},
        {"<NavigationInfo headlight='false'/>","<PointLight color='1 0 0' location='0 0 2' radius='2' attenuation='1 .5 .25'/>"
            "<SpotLight color='0 0 1' location='0 0 4' radius='4'/>", "", "", traditional,{1.f/6.f,0,.5f}},
        {"<NavigationInfo headlight='false'/>","<PointLight location='0 0 2' radius='0' ambientIntensity='1'/>", "", "",
            traditional,{0,0,0}},
        {"<NavigationInfo headlight='false'/>","<PointLight location='0 0 2' radius='1.99' ambientIntensity='1'/>", "", "",
            traditional,{0,0,0}},
        {"<NavigationInfo headlight='false'/>","<Transform scale='1 1 3'><SpotLight location='0 0 2' direction='1 0 -1'"
            " beamWidth='.523598776' cutOffAngle='1.04719755' attenuation='0 0 0'/></Transform>", "", "", traditional,{.25f,.25f,.25f}},
        {"<NavigationInfo headlight='false'/>","<PointLight location='0 0 2' color='1 1 0' intensity='2'/>", "", "",
            "<Shape><Appearance><UnlitMaterial emissiveColor='.4 .2 .1'/></Appearance><Box/></Shape>",{.4f,.2f,.1f}},
        {"<NavigationInfo headlight='false'/>","<PointLight location='0 0 2' color='1 1 0' intensity='2'/>", "", "",
            "<Shape><Box/></Shape>",{1,1,1}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1400];
        const int length = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START "%s%s%s%s%s" MATERIAL_VIEW_END,
            cases[i].configuration, cases[i].open, cases[i].lights, cases[i].shape, cases[i].close);
        assert_true(length > 0 && (size_t)length < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)length);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true}};
        const sulfur_vec4f pixel = material_center(fixture, &scene, 0, &draw);
        if (fabsf(pixel.x - cases[i].expected.x) > .0002f || fabsf(pixel.y - cases[i].expected.y) > .0002f ||
            fabsf(pixel.z - cases[i].expected.z) > .0002f) print_error("Authored lighting case %zu\n", i);
        assert_material_rgb(pixel, cases[i].expected.x, cases[i].expected.y, cases[i].expected.z);
        if (i == 1) {
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(scene.instance);
            assert_int_equal(asset->light_count, 2);
            const uint32_t headlight = asset->node_count - 1;
            assert_int_equal(sulfur_x3d_select_viewpoint(scene.model, scene.instance, 1), SULFUR_STATUS_SUCCESS);
            sulfur_graphics_light resolved;
            assert_int_equal(sulfur_graphics_scene_light_prepare(scene.instance, headlight, UINT32_MAX,
                (sulfur_vec3d){0}, &resolved), SULFUR_STATUS_SUCCESS);
            assert_true(resolved.enabled);
            assert_float_equal(resolved.direction.z, 1, 1e-6f);
        }
        release_x3d_materials(scene);
    }

    const char physical[] = "<Shape><Appearance><PhysicalMaterial metallic='0' roughness='1' baseColor='.5 .5 .5'/>"
        "</Appearance><IndexedFaceSet coordIndex='0 1 2 3 -1'>" TEST_QUAD "</IndexedFaceSet></Shape>";
    sulfur_vec4f results[3];
    const char metric_units[] = "<unit category='length' name='centimeter' conversionFactor='.01'/>"
        "<unit category='angle' name='degree' conversionFactor='.017453292519943295'/>";
    const char *const units[] = {"", metric_units, ""};
    const char *const points[] = {"location='0 0 2' attenuation='1 .5 .25' radius='2'",
        "location='0 0 -200' attenuation='1 .005 .000025' radius='200'", "location='0 0 2' radius='2'"};
    for (size_t i = 0; i < 3; ++i) {
        char xml[900];
        const int length = snprintf(xml, sizeof(xml), "<X3D version='4.0' profile='Full'><head>%s</head><Scene>"
            "<NavigationInfo headlight='false'/><Viewpoint position='0 0 %s' fieldOfView='%s'/>"
            "<Transform rotation='0 1 0 %s'><PointLight intensity='3' color='1 0 0' %s/></Transform>"
            "%s" MATERIAL_VIEW_END, units[i], i == 1 ? "500" : "5", i == 1 ? "45" : ".78539816",
            i == 1 ? "180" : "0", points[i], physical);
        assert_true(length > 0 && (size_t)length < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)length);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true}};
        if (i == 1) {
            assert_int_equal(sulfur_scene_instance_set_root_f64(scene.instance, sulfur_transform_scale_f64(
                (sulfur_vec3d){100,100,1})), SULFUR_STATUS_SUCCESS);
        }
        results[i] = material_center(fixture, &scene, 0, &draw);
        assert_float_equal(results[i].y, 0, 1e-6f);
        assert_float_equal(results[i].z, 0, 1e-6f);
        release_x3d_materials(scene);
    }
    assert_true(results[0].x > .1f);
    assert_float_equal(results[0].x, results[1].x, 2e-4f);
    assert_float_equal(results[2].x, results[0].x * 3, 2e-4f);
}

static void test_authored_x3d_shadow_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const struct { const char *cast, *alpha, *intensity; float expected; size_t views; } cases[] = {
        {"true","ff","0",1.f,0},
        {"true","ff",".5",.5f,8},
        {"true","ff","1",0.f,8},
        {"false","ff","1",1.f,8},
        {"true","00","1",1.f,8},
    };
    sulfur_vec4f baseline = {0};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        const char *strength = cases[i].intensity;
        char xml[1700];
        const int length = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START "<NavigationInfo headlight='false'/><Group>"
            "<PointLight global='false' color='1 0 0' location='1 0 4' radius='8' shadows='true' shadowIntensity='%s'/>"
            "<Transform scale='2 1 1'><SpotLight color='0 1 0' location='.5 0 4' direction='-.125 0 -1' cutOffAngle='.65' "
            "shadows='true' shadowIntensity='%s'/></Transform><DirectionalLight color='0 0 1' direction='-.25 0 -1'"
            " shadows='true' shadowIntensity='%s'/>"
            "<Transform translation='-1 1 0' rotation='1 0 0 1.57079632679'>"
            "<Shape castShadow='false'><Appearance><Material diffuseColor='1 1 1'/></Appearance>"
            "<ElevationGrid xDimension='2' zDimension='2' xSpacing='2' zSpacing='2' height='0 0 0 0'/>"
            "</Shape></Transform></Group>"
            "<Transform translation='.5 0 2' rotation='0 0 1 .25'><Shape DEF='Blocker' castShadow='%s'>"
            "<Appearance alphaMode='MASK'><UnlitMaterial/><PixelTexture image='1 1 2 0xff%s'/></Appearance>"
            "%s</Shape></Transform>" MATERIAL_VIEW_END, strength, strength, strength,
            cases[i].cast, cases[i].alpha, i == 1 ?
            "<NurbsPatchSurface uDimension='2' vDimension='2' uOrder='2' vOrder='2' solid='false'>"
            "<Coordinate point='-.225 -.225 0 .225 -.225 0 -.225 .225 0 .225 .225 0'/></NurbsPatchSurface>" : i == 2 ?
            "<Extrusion crossSection='.225 .06 .225 -.06 -.225 -.06 -.225 .06 .225 .06' spine='0 -.225 0 0 .225 0'/>" :
            "<Box size='.45 .45 .12'/>");
        assert_true(length > 0 && (size_t)length < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)length);
        uint32_t camera;
        assert_int_equal(sulfur_x3d_get_viewpoint(scene.model, 0, &camera), SULFUR_STATUS_SUCCESS);
        sulfur_graphics_scene_draw draw = {.shadow_atlas_size = 1024,.depth = {.test = true,.write = true}};
        assert_int_equal(sulfur_graphics_scene_camera_prepare(scene.instance, camera, 1, &draw.camera), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(scene.renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
        const sulfur_vec4f center = read_center(fixture);
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.shadow_views, cases[i].views);
        if (i == 0) {
            baseline = center;
            assert_true(baseline.x > .9f && baseline.y > .9f && baseline.z > .9f);
            assert_int_equal(stats.shadow_device_bytes, 0);
        }
        assert_float_equal(center.x, baseline.x * cases[i].expected, .03f);
        assert_float_equal(center.y, baseline.y * cases[i].expected, .03f);
        assert_float_equal(center.z, baseline.z * cases[i].expected, .03f);
        if (i == 2) {
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(scene.instance);
            uint32_t blocker = 0;
            while (blocker < asset->node_count &&
                (asset->nodes[blocker].name == NULL || strcmp(asset->nodes[blocker].name, "Blocker") != 0)) ++blocker;
            assert_true(blocker < asset->node_count);
            assert_int_equal(sulfur_scene_instance_set_cast_shadow(scene.instance, blocker, false), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_draw(scene.renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
            const sulfur_vec4f restored = read_center(fixture);
            assert_material_rgb(restored, baseline.x, baseline.y, baseline.z);
            bool visible;
            assert_int_equal(sulfur_scene_instance_get_visible(scene.instance, blocker, &visible), SULFUR_STATUS_SUCCESS);
            assert_true(visible);
        }
        release_x3d_materials(scene);
    }
}

static void test_x3d_texture_wrap_and_orientation(void **state)
{
    const struct fixture *fixture = *state;
    const char *pixels = "2 2 3 0xff0000 0x00ff00 0x0000ff 0xffff00";
    const sulfur_vec3f colors[] = {{1,0,0}, {0,0,1}, {0,1,0}, {1,1,0}};
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    for (unsigned mode = 0; mode < 4; ++mode) {
        char xml[950];
        const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<Shape><Appearance><PixelTexture image='%s' repeatS='%s' repeatT='%s'/></Appearance><IndexedFaceSet "
            "coordIndex='0 1 2 3'>" TEST_QUAD "<TextureCoordinate point='1.25 1.25  1.25 1.25  1.25 1.25  1.25 1.25'/>"
            "</IndexedFaceSet></Shape>" MATERIAL_VIEW_END, pixels, mode < 2 ? "true" : "false",
            (mode & 1U) == 0 ? "true" : "false");
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
        const sulfur_vec4f actual = material_center(fixture, &scene, 0, &draw);
        assert_material_rgb(actual, colors[mode].x, colors[mode].y, colors[mode].z);
        release_x3d_materials(scene);
    }
    char xml[950];
    const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
        "<Shape><Appearance><PixelTexture DEF='Pattern' image='%s' repeatS='false' repeatT='false'/></Appearance>"
        "<Box size='2 2 .001'/></Shape>"
        "<Transform translation='10 0 0'><Shape><Appearance><PixelTexture USE='Pattern'/></Appearance>"
        "<Sphere/></Shape></Transform>" MATERIAL_VIEW_END, pixels);
    assert_true(size > 0 && (size_t)size < sizeof(xml));
    struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
    draw_material_view(&scene, fixture->target, 0, &draw, SIDE, SIDE);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    float rgba[SIDE * SIDE * 4];
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, rgba, SIDE * SIDE * 4), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f corners[] = {{0,0,1}, {1,1,0}, {1,0,0}, {0,1,0}};
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned x = SIDE/2 + (i & 1U ? 4 : -4), y = SIDE/2 + (i >= 2 ? 4 : -4);
        const float *p = rgba + 4 * (y * SIDE + x);
        assert_float_equal(p[0], corners[i].x, .11f);
        assert_float_equal(p[1], corners[i].y, .11f);
        assert_float_equal(p[2], corners[i].z, .11f);
    }
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads, 2);
    assert_int_equal(stats.textures, 1);
    assert_int_equal(stats.texture_upload_bytes, 16);
    release_x3d_materials(scene);
}

static void test_x3d_texture_alpha_and_precedence(void **state)
{
    const struct fixture *fixture = *state;
    const float a = 64.f / 255.f;
    const char *half_red = "<PixelTexture containerField='emissiveTexture' image='1 1 4 0xff000080'/>";
    const char *green = "<PixelTexture image='1 1 3 0x00ff00'/>";
    const char *red = "<PixelTexture image='1 1 4 0xff000080'/>";
    const char *white = "<PixelTexture image='1 1 3 0xffffff'/>";
    const struct {
        const char *alpha, *material, *texture, *colors;
        bool legacy;
        sulfur_vec3f expected;
    } cases[] = {
        {"", "unlit-primary", green, "", false, {a,0,1-a}},
        {"alphaMode='MASK' alphaCutoff='.26'", "unlit-primary", green, "", false, {0,0,1}},
        {"alphaMode='MASK' alphaCutoff='.24'", "unlit-primary", green, "", false, {1,0,0}},
        {"alphaMode='OPAQUE'", "unlit-primary", green, "", false, {1,0,0}},
        {"alphaMode='BLEND'", "unlit-primary", green, "", false, {a,0,1-a}},
        {"", "<UnlitMaterial emissiveColor='.4 .5 .6' transparency='.9'/>", red,
            "<ColorRGBA color='1 1 1 .5 1 1 1 .5 1 1 1 .5 1 1 1 .5'/>", false, {a,0,1-a}},
        {"", "<Material diffuseColor='0 1 0' transparency='.9'/>", red,
            "<ColorRGBA color='0 1 0 .1 0 1 0 .1 0 1 0 .1 0 1 0 .1'/>", true, {2*a,0,1-2*a}},
        {"", "<Material diffuseColor='.25 .5 .75'/>", white, "", false, {.25f,.5f,.75f}},
        {"", "<UnlitMaterial emissiveColor='.25 .5 .75'/>", white, "", false, {.25f,.5f,.75f}},
        {"", "<UnlitMaterial emissiveColor='.25 .5 .75'/><UnlitMaterial containerField='backMaterial' "
            "emissiveColor='1 1 1' transparency='.5'/>", red, "", false, {.5f*a,0,1-2*a}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char material[300], xml[1700];
        const char *desc = cases[i].material;
        if (strcmp(desc, "unlit-primary") == 0) {
            snprintf(material, sizeof(material), "<UnlitMaterial transparency='.5'>%s</UnlitMaterial>", half_red);
            desc = material;
        }
        const int size = snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='%s'><Scene>"
            "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/><Viewpoint position='0 0 -5' "
            "orientation='0 1 0 3.14159265'/><Shape><Appearance %s>%s%s</Appearance>"
            "<IndexedFaceSet solid='false' coordIndex='0 1 2 3'>" TEST_QUAD "%s</IndexedFaceSet></Shape>" MATERIAL_VIEW_END,
            cases[i].legacy ? "3.3" : "4.0", cases[i].alpha, desc, cases[i].texture, cases[i].colors);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        const sulfur_vec4f pixel = material_center(fixture, &scene, 0, &draw);
        const sulfur_vec3f expected = cases[i].expected;
        if (fabsf(pixel.x-expected.x) + fabsf(pixel.y-expected.y) + fabsf(pixel.z-expected.z) > .002f) {
            print_error("Texture alpha case %zu: %.5f %.5f %.5f\n", i, pixel.x, pixel.y, pixel.z);
        }
        assert_material_rgb(pixel, expected.x, expected.y, expected.z);
        if (i + 1 == sizeof(cases) / sizeof(*cases)) {
            assert_material_rgb(material_center(fixture, &scene, 1, &draw), a, 0, 1-a);
        }
        release_x3d_materials(scene);
    }
}

static void test_x3d_packed_texture_data(void **state)
{
    const struct fixture *fixture = *state;
    const char *materials[] = {
        ("<PhysicalMaterial baseColor='.3 .2 .1'><PixelTexture containerField='metallicRoughnessTexture' "
         "image='1 1 3 0x004080'/></PhysicalMaterial>"),
        "<PhysicalMaterial baseColor='.3 .2 .1' roughness='.250980392' metallic='.501960784'/>",
        "<PhysicalMaterial baseColor='.3 .2 .1' roughness='.051269458' metallic='.2158605'/>",
        ("<PhysicalMaterial baseColor='.3 .2 .1'><ImageTexture DEF='DataImage' containerField='metallicRoughnessTexture' "
         "url='\"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAABGdBTUEAAYagMeiWXw"
         "AAAAxJREFUeJxjYHBoAAABBADBmpvizAAAAABJRU5ErkJggg==\"'/></PhysicalMaterial>"),
    };
    sulfur_vec4f pixels[4];
    for (unsigned i = 0; i < sizeof(materials) / sizeof(*materials); ++i) {
        const char *preview = i == 3 ? "<Viewpoint position='6 0 5'/><Transform translation='6 0 0'>"
            "<Shape><Appearance><ImageTexture USE='DataImage'/></Appearance><QuadSet>" TEST_QUAD
            "</QuadSet></Shape></Transform>" : "";
        char xml[1600];
        const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<Shape><Appearance>%s</Appearance><QuadSet>" TEST_QUAD "</QuadSet></Shape>%s" MATERIAL_VIEW_END,
            materials[i], preview);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        pixels[i] = material_center(fixture, &scene, 0, &draw);
        if (i == 3) {
            const sulfur_vec4f color = material_center(fixture, &scene, 2, &draw);
            assert_float_equal(color.x, 0.f, .003f);
            assert_float_equal(color.y, 64.f / 255.f, .003f);
            assert_float_equal(color.z, 128.f / 255.f, .003f);
            sulfur_graphics_scene_stats stats;
            assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
            assert_int_equal(stats.textures, 1);
            assert_int_equal(stats.texture_upload_bytes, 8);
        }
        release_x3d_materials(scene);
    }
    assert_material_rgb(pixels[0], pixels[1].x, pixels[1].y, pixels[1].z);
    assert_true(fabsf(pixels[0].x - pixels[2].x) > .005f);
    assert_material_rgb(pixels[3], pixels[1].x, pixels[1].y, pixels[1].z);
}

static void test_x3d_transformed_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const struct {
        const char *transform, *repeat, *alpha;
        sulfur_vec3f rgb;
    } cases[] = {
        {"", "true", "", {0,1,0}},
        {"translation='.5 0'", "true", "", {1,0,0}},
        {"translation='.5 0'", "false", "", {0,1,0}},
        {"translation='-.5 0'", "false", "", {1,0,0}},
        {"rotation='1.5707963' center='.5 .5'", "true", "", {1,1,0}},
        {"scale='3 3'", "true", "", {0,0,1}},
        {"scale='-1 1' center='.5 .5'", "true", "", {1,0,0}},
        {"scale='2 3' center='.5 .5' rotation='1.5707963' translation='-.2 .1'", "true", "", {0,0,1}},
        {"scale='0 0' center='.75 .75'", "true", "", {1,1,0}},
        {"", "true", "alphaMode='MASK'", {0,1,0}},
        {"translation='-.5 0'", "true", "alphaMode='MASK'", {0,0,1}},
        {"translation='-.5 0'", "true", "alphaMode='BLEND'", {.25f,0,.75f}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1400];
        const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<Shape><Appearance %s><PixelTexture repeatS='%s' repeatT='false' "
            "image='2 2 4 0xff000040 0x00ff00ff 0x0000ffff 0xffff00ff'/><TextureTransform %s/></Appearance>"
            "<QuadSet>" TEST_QUAD "<TextureCoordinate point='.75 .25 .75 .25 .75 .25 .75 .25'/></QuadSet></Shape>"
            MATERIAL_VIEW_END, cases[i].alpha[0] == '\0' ? "alphaMode='OPAQUE'" : cases[i].alpha,
            cases[i].repeat, cases[i].transform);
        assert_true(size > 0 && (size_t)size < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        const sulfur_vec4f actual = material_center(fixture, &scene, 0, &draw);
        const sulfur_vec3f expected = cases[i].rgb;
        assert_float_equal(actual.x, expected.x, .002f);
        assert_float_equal(actual.y, expected.y, .002f);
        assert_float_equal(actual.z, expected.z, .002f);
        release_x3d_materials(scene);
    }
}

static void test_x3d_transformed_image_sharing(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = MATERIAL_VIEW_START "<Viewpoint position='4 0 5'/>"
        "<Shape><Appearance><UnlitMaterial DEF='Shared' emissiveTextureMapping='uv'>"
        "<ImageTexture DEF='Picture' containerField='emissiveTexture' repeatS='false' repeatT='false' "
        "url='\"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAGElEQVR4nAXBAQEAAAjDIG7/zhNQpcsMD0fm"
        "Bf9AzqM2AAAAAElFTkSuQmCC\"'/></UnlitMaterial>"
        "<UnlitMaterial containerField='backMaterial' emissiveColor='.5 .5 .5' emissiveTextureMapping='uv'>"
        "<ImageTexture USE='Picture' containerField='emissiveTexture'/></UnlitMaterial>"
        "<TextureTransform mapping='uv' translation='-.5 0'/></Appearance>"
        "<QuadSet DEF='Panel' solid='false'>" TEST_QUAD
        "<TextureCoordinate mapping='uv' point='.75 .25 .75 .25 .75 .25 .75 .25'/></QuadSet></Shape>"
        "<Transform translation='4 0 0'><Shape><Appearance><UnlitMaterial USE='Shared'/>"
        "<TextureTransform mapping='other'/></Appearance><QuadSet USE='Panel'/></Shape></Transform>" MATERIAL_VIEW_END;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(scene.model, sulfur_x3d_find_def(document, "Shared")->id, &binding),
        SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture, &scene, 0, &draw), 1, 0, 0);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), .5f, 0, 0);
    assert_material_rgb(material_center(fixture, &scene, 2, &draw), 0, 1, 0);
    sulfur_graphics_scene_stats before, after;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &before), SULFUR_STATUS_SUCCESS);
    assert_int_equal(before.mesh_uploads, 1);
    assert_int_equal(before.textures, 1);
    assert_int_equal(before.texture_upload_bytes, 16);

    const sulfur_mesh_material *shared;
    assert_int_equal(sulfur_scene_instance_get_shared_material(scene.instance, binding.material, &shared), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_material edited = *shared;
    edited.emissive = (sulfur_vec3f){.25f,.75f,.5f};
    assert_int_equal(sulfur_scene_instance_set_shared_material(scene.instance, binding.material, &edited), SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture, &scene, 0, &draw), .25f, 0, 0);
    assert_material_rgb(material_center(fixture, &scene, 1, &draw), .5f, 0, 0);
    assert_material_rgb(material_center(fixture, &scene, 2, &draw), 0, .75f, 0);
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &after), SULFUR_STATUS_SUCCESS);
    assert_int_equal(after.mesh_uploads, before.mesh_uploads);
    assert_int_equal(after.mesh_device_bytes, before.mesh_device_bytes);
    assert_int_equal(after.texture_upload_bytes, before.texture_upload_bytes);
    assert_int_equal(after.textures, before.textures);
    assert_true(after.material_updates > before.material_updates);
    release_x3d_materials(scene);
}

static void test_x3d_transformed_normal_maps(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_LIGHT_DIRECTIONAL, .direction = {-1,0,0}, .color = {1,0,0}, .intensity = 1, .enabled = true},
        {.type = SULFUR_LIGHT_DIRECTIONAL, .direction = {0,1,0}, .color = {0,1,0}, .intensity = 1, .enabled = true},
        {.type = SULFUR_LIGHT_DIRECTIONAL, .direction = {1,0,0}, .color = {0,0,1}, .intensity = 1, .enabled = true},
    };
    const char *transforms[] = {"", "rotation='1.57079633' center='.5 .5'", "scale='-1 1' center='.5 .5'", "scale='0 0'"};
    const char *types[] = {"Material", "PhysicalMaterial"};
    for (size_t profile = 0; profile < sizeof(types) / sizeof(*types); ++profile) {
        for (size_t i = 0; i < sizeof(transforms) / sizeof(*transforms); ++i) {
            char xml[1100];
            const int size = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START "<NavigationInfo headlight='false'/>"
                "<Shape><Appearance><%s %s><PixelTexture containerField='normalTexture' image='1 1 3 0xda80da'/>"
                "</%s><TextureTransform %s/></Appearance><QuadSet>" TEST_QUAD
                "<TextureCoordinate point='0 0 1 0 1 1 0 1'/></QuadSet></Shape>" MATERIAL_VIEW_END,
                types[profile], profile == 0 ? "diffuseColor='1 1 1'" : "baseColor='1 1 1' metallic='0'",
                types[profile], transforms[i]);
            assert_true(size > 0 && (size_t)size < sizeof(xml));
            struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)size);
            sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
                .additional_lights = lights, .additional_light_count = sizeof(lights) / sizeof(*lights)};
            const sulfur_vec4f pixel = material_center(fixture, &scene, 0, &draw);
            const float channels[] = {pixel.x, pixel.y, pixel.z};
            for (size_t j = 0; j < 3; ++j) {
                if (i == j) assert_true(channels[j] > (profile == 0 ? .5f : .15f));
                else assert_true(channels[j] < .02f);
            }
            release_x3d_materials(scene);
        }
    }
}

static void test_x3d_transformed_shadow(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Immersive' version='4.0'><Scene><Viewpoint position='0 0 0'/>"
        "<Transform translation='0 0 -3'><Shape><Appearance><Material diffuseColor='1 1 1'/></Appearance>"
        "<QuadSet DEF='Panel'>" TEST_QUAD "<TextureCoordinate point='0 0 1 0 1 1 0 1'/></QuadSet></Shape></Transform>"
        "<Transform translation='0 0 -1.5' scale='.25 .25 1'>"
        "<Shape DEF='Original'><Appearance alphaMode='MASK' alphaCutoff='.75'>"
        "<PixelTexture DEF='Mask' repeatS='false' repeatT='false' image='2 1 4 0x00000000 0xffffffff'/>"
        "</Appearance><QuadSet USE='Panel'/></Shape>"
        "<Shape DEF='Mirrored'><Appearance alphaMode='MASK' alphaCutoff='.75'><PixelTexture USE='Mask'/>"
        "<TextureTransform scale='-1 1' center='.5 .5'/></Appearance><QuadSet USE='Panel'/></Shape>"
        "</Transform>" MATERIAL_VIEW_END;
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, NULL, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture, document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(scene.model);
    const char *names[] = {"Original", "Mirrored"};
    uint32_t occurrences[2] = {UINT32_MAX, UINT32_MAX};
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_x3d_binding binding;
        assert_int_equal(sulfur_x3d_get_binding(scene.model, sulfur_x3d_find_def(document, names[i])->id, &binding),
            SULFUR_STATUS_SUCCESS);
        for (uint32_t occurrence = 0; occurrence < asset->node_count; ++occurrence) {
            uint32_t definition;
            assert_int_equal(sulfur_scene_get_occurrence_definition(asset, occurrence, &definition), SULFUR_STATUS_SUCCESS);
            if (definition != binding.definition) continue;
            occurrences[i] = occurrence;
            break;
        }
        assert_int_not_equal(occurrences[i], UINT32_MAX);
    }
    sulfur_x3d_document_destroy(document);

    sulfur_scene_light spot = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    spot.position = (sulfur_vec3d){0,0,1.5};
    spot.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    spot.inner_cone = .65f;
    spot.outer_cone = .8f;
    spot.range = 10;
    spot.shadow = (sulfur_light_shadow){.requested = true, .resolution = 128, .intensity = 1,
        .depth_bias = .0005f, .update = SULFUR_SHADOW_WHEN_INVALIDATED};
    assert_int_equal(sulfur_scene_instance_set_light(scene.instance, 0, &spot), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera = {.view = sulfur_mat4f_identity()},
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}, .shadow_atlas_size = 128};
    assert_int_equal(sulfur_transform_orthographic_f32(-1,1,-1,1,.1f,10.f,&draw.camera.projection), SULFUR_STATUS_SUCCESS);
    for (unsigned pass = 0; pass < 2; ++pass) {
        assert_int_equal(sulfur_scene_instance_set_visible(scene.instance, occurrences[0], pass == 0), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_set_visible(scene.instance, occurrences[1], pass == 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_update(scene.instance), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(scene.renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        float pixels[SIDE * SIDE * 4U];
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels, SIDE * SIDE * 4U), SULFUR_STATUS_SUCCESS);
        const unsigned center = (SIDE/2) * SIDE + SIDE/2;
        const float left = pixels[4 * (center - 5)];
        const float right = pixels[4 * (center + 5)];
        if ((pass == 0 ? left : right) <= .85f || (pass == 0 ? right : left) >= .5f) {
            print_error("Shadow pass %u measured left %.5f and right %.5f\n", pass, left, right);
        }
        assert_true((pass == 0 ? left : right) > .85f);
        assert_true((pass == 0 ? right : left) < .5f);
    }
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.shadow_views, 1);
    assert_int_equal(stats.mesh_uploads, 1);
    assert_int_equal(stats.textures, 1);
    release_x3d_materials(scene);
}

static void test_raw_texture_upload(void **state)
{
    const struct fixture *fixture = *state;
    const uint8_t raw[] = {128, 64, 255, 255};
    const float hdr[] = {2, .25f, 1.5f, 1};
    const void *pixels[] = {raw, hdr};
    const sulfur_vec3f expected[] = {{.4f*128/255,.4f*64/255,.4f}, {.8f,.1f,.6f}};
    for (unsigned i = 0; i < 2; ++i) {
        const size_t size = i == 0 ? sizeof(raw) : sizeof(hdr);
        const sulfur_image_information info = {.width = 1, .height = 1, .stride = size, .byte_count = size,
            .pixel_format = i == 0 ? SULFUR_IMAGE_RGBA8 : SULFUR_IMAGE_RGBA32F,
            .color_encoding = SULFUR_IMAGE_COLOR_LINEAR};
        sulfur_image *image;
        sulfur_graphics_texture *texture;
        assert_int_equal(sulfur_image_create(&info, pixels[i], NULL, &image), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->context, image, &texture), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_texture_update_from_image(texture, (sulfur_graphics_image_region){0,0,1,1}, image),
            SULFUR_STATUS_SUCCESS);
        sulfur_image_destroy(image);
        sulfur_graphics_lit_material material;
        assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_SHADING_UNLIT), SULFUR_STATUS_SUCCESS);
        material.surface.diffuse = (sulfur_vec3f){.4f,.4f,.4f};
        material.surface.color_encoding = SULFUR_COLOR_LINEAR;
        material.surface.diffuse_map = (sulfur_graphics_material_map){texture, SULFUR_GRAPHICS_FILTER_LINEAR};
        const sulfur_graphics_lighting lighting = {0};
        assert_material_rgb(shade(fixture, &material, &lighting), expected[i].x, expected[i].y, expected[i].z);
        assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);
    }
}

static void test_x3d_spatial_text_pixels(void **state)
{
    const struct fixture *fixture = *state;
    enum { TEXT_EDGE = 129 };
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture->context, TEXT_EDGE, TEXT_EDGE, &target),
        SULFUR_STATUS_SUCCESS);
    const struct {
        const char *appearance, *geometry, *occluder;
        unsigned view;
        unsigned min_pixels;
    } cases[] = {
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "", "", 0, 300},
        {"<Material diffuseColor='1 0 0'/>", "", "", 0, 300},
        {"<UnlitMaterial emissiveColor='1 0 0' transparency='.5'/>", "", "", 0, 300},
        {"<PixelTexture image='1 1 3 0xff0000'/><TextureTransform rotation='.4'/>", "", "", 0, 300},
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "", "", 1, 300},
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "solid='true'", "", 1, 0},
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "", "<Transform translation='0 0 .4'><Shape><Appearance>"
            "<UnlitMaterial emissiveColor='0 1 0'/></Appearance><Box size='4 4 .1'/></Shape></Transform>", 0, 0},
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "", "", 2, 50},
        {"<UnlitMaterial emissiveColor='1 0 0'/>", "", "", 3, 300},
    };
    unsigned near_pixels = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1500];
        const int length = snprintf(xml, sizeof(xml), MATERIAL_VIEW_START
            "<Viewpoint position='0 0 10'/><Viewpoint position='4 0 5'/>"
            "<Transform><Shape><Appearance>%s</Appearance>"
            "<Text DEF='Outline' %s string='\"O\"'><FontStyle size='3' justify='\"MIDDLE\" \"MIDDLE\"'/></Text>"
            "</Shape></Transform><Transform translation='4 0 0'><Shape><Appearance><UnlitMaterial emissiveColor='1 0 0'/>"
            "</Appearance><Text USE='Outline'/></Shape></Transform>%s" MATERIAL_VIEW_END,
            cases[i].appearance, cases[i].geometry, cases[i].occluder);
        assert_true(length > 0 && (size_t)length < sizeof(xml));
        struct x3d_material_render scene = texture_scene(fixture, xml, (size_t)length);
        sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
        draw_material_view(&scene, target, cases[i].view, &draw, TEXT_EDGE, TEXT_EDGE);
        assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
        float pixels[TEXT_EDGE * TEXT_EDGE * 4];
        assert_int_equal(sulfur_graphics_target_read_rgba32f(target, pixels, TEXT_EDGE * TEXT_EDGE * 4), SULFUR_STATUS_SUCCESS);
        unsigned red = 0;
        for (unsigned y = 12; y < TEXT_EDGE - 12; ++y) {
            for (unsigned x = 22; x < TEXT_EDGE - 22; ++x) {
                const float *p = &pixels[4 * (y * TEXT_EDGE + x)];
                red += p[0] > .35f && p[1] < .08f;
            }
        }
        if (i == 0) near_pixels = red;
        if (i == 7) assert_true(red < near_pixels / 2);
        if (cases[i].min_pixels == 0) assert_int_equal(red, 0);
        else assert_true(red >= cases[i].min_pixels);
        const float *center = &pixels[4 * ((TEXT_EDGE/2) * TEXT_EDGE + TEXT_EDGE/2)];
        if (i == 6) assert_float_equal(center[1], 1, 1e-5f);
        else assert_true(center[0] < .05f && center[2] > .99f);
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.mesh_uploads, i == 6 ? 2 : 1);
        release_x3d_materials(scene);
    }
    sulfur_graphics_target_destroy(target);
}

#undef TEST_QUAD
#undef MATERIAL_VIEW_END
#undef MATERIAL_VIEW_START

static void test_independent_material_shadows(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_vec3f positions[] = {{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1}};
    const sulfur_vec2f texcoords[] = {{0,0},{1,0},{1,1},{0,1}};
    const uint32_t indices[] = {0,1,2,0,2,3};
    sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6, .material = 0};
    sulfur_mesh_material materials[] = {sulfur_mesh_material_default(SULFUR_SHADING_LAMBERT),
        sulfur_mesh_material_default(SULFUR_SHADING_LAMBERT), sulfur_mesh_material_default(SULFUR_SHADING_LAMBERT)};
    materials[1].coverage = SULFUR_COVERAGE_MASKED;
    materials[1].alpha_cutoff = .6f;
    materials[1].opacity = .5f;
    materials[1].diffuse_map.image = 0;
    materials[1].diffuse_map.enabled = true;
    materials[1].diffuse_map.wrap_u = SULFUR_TEXTURE_WRAP_REPEAT;
    materials[1].diffuse_map.wrap_v = SULFUR_TEXTURE_WRAP_CLAMP;
    materials[2].coverage = SULFUR_COVERAGE_BLENDED;
    materials[2].opacity = .3f;
    const uint8_t texel[] = {255,255,255,204};
    const sulfur_image_information image_info = {.width = 1, .height = 1, .stride = sizeof(texel), .byte_count = sizeof(texel)};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&image_info, texel, NULL, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_image mesh_image = {.image = image, .has_transparency = true};
    const sulfur_mesh_asset geometry = {.positions = positions, .normals = normals, .texcoords = texcoords, .vertex_count = 4,
        .indices = indices, .index_count = 6, .sections = &section, .section_count = 1,
        .materials = materials, .material_count = 3, .images = &mesh_image, .image_count = 1};
    sulfur_mesh_section split = section;
    split.material = 1;
    split.double_sided = true;
    split.has_back_material = true;
    split.back_material = 2;
    sulfur_scene_mesh meshes[] = {{.geometry = geometry}, {.geometry = geometry}};
    meshes[1].geometry.sections = &split;
    sulfur_graphics_mesh *gpu;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context, &meshes[1].geometry, &gpu), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_shadow_caster casters[2];
    sulfur_graphics_depth_state depth = {.cull = SULFUR_GRAPHICS_CULL_BACK};
    size_t count;
    assert_int_equal(sulfur_graphics_mesh_shadow_casters(gpu, sulfur_mat4f_identity(), depth, casters, 2, &count),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1);
    assert_int_equal(casters[0].cull, SULFUR_GRAPHICS_CULL_BACK);
    assert_true(casters[0].cull_explicit);
    assert_int_equal(casters[0].material->coverage, SULFUR_COVERAGE_MASKED);
    assert_float_equal(casters[0].material->alpha_cutoff, .6f, 1e-6f);
    assert_int_equal(sulfur_graphics_mesh_destroy(gpu), SULFUR_STATUS_SUCCESS);

    const uint32_t slots[] = {0, 1, 2};
    meshes[0].shared_materials = meshes[1].shared_materials = slots;
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].mesh = 0;
    nodes[0].local = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-3});
    nodes[1].mesh = 1;
    nodes[1].local = sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){0,0,-1.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){.25f,.25f,1}));
    nodes[2].light = 0;
    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    light.position = (sulfur_vec3d){0,0,1.5};
    light.profile.attenuation = SULFUR_LIGHT_CONSTANT;
    light.inner_cone = .65f;
    light.outer_cone = .8f;
    light.range = 10.f;
    light.shadow = (sulfur_light_shadow){.requested = true, .resolution = 128U, .intensity = 1.f,
        .depth_bias = .0005f, .update = SULFUR_SHADOW_WHEN_INVALIDATED};
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3, .meshes = meshes, .mesh_count = 2,
        .lights = &light, .light_count = 1, .materials = materials, .material_count = 3,
        .material_images = &mesh_image, .material_image_count = 1};
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera = {.view = sulfur_mat4f_identity()},
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}, .shadow_atlas_size = 128};
    assert_int_equal(sulfur_transform_orthographic_f32(-1,1,-1,1,.1f,10.f,&draw.camera.projection), SULFUR_STATUS_SUCCESS);
    float pixels[3][SIDE*SIDE*4U];
    for (unsigned pass = 0; pass < 3; ++pass) {
        sulfur_mesh_material front = materials[1];
        front.opacity = pass == 1 ? .8f : .5f;
        front.diffuse_map.replaces_alpha = pass == 2;
        assert_int_equal(sulfur_scene_instance_set_shared_material(instance, 1, &front), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(fixture->target, SIDE, SIDE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, fixture->target, &draw), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target, pixels[pass], SIDE*SIDE*4U), SULFUR_STATUS_SUCCESS);
    }
    unsigned shadowed = 0;
    for (unsigned i = 0; i < SIDE*SIDE*4U; i += 4) {
        shadowed += pixels[0][i] > .85f && pixels[1][i] < .5f && pixels[2][i] < .5f;
    }
    assert_true(shadowed >= 20);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads, 2);
    assert_int_equal(stats.shadow_views, 1);
    assert_int_equal(stats.textures, 1);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_image_destroy(image);
}

static void test_asymmetric_camera(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<OrthoViewpoint fieldOfView='-2 -1 4 3' nearDistance='2' farDistance='20'/>"
        "<ViewpointGroup center='0 0 10' size='4 4 4'>"
        "<ViewpointGroup><Viewpoint description='Nearby'/></ViewpointGroup></ViewpointGroup>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_select_viewpoint(model,instance,0),SULFUR_STATUS_SUCCESS);
    uint32_t camera, other;
    assert_int_equal(sulfur_x3d_get_viewpoint(model,0,&camera),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_viewpoint(model,1,&other),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_instance_viewpoint_available(instance,other,(sulfur_vec3d){0,0,10}));
    assert_false(sulfur_scene_instance_viewpoint_available(instance,other,(sulfur_vec3d){3,0,10}));
    for (unsigned i = 1; i <= 2; ++i) {
        sulfur_graphics_scene_camera result;
        assert_int_equal(sulfur_graphics_scene_camera_prepare(instance,camera,1.5f*i,&result),SULFUR_STATUS_SUCCESS);
        const float left = i == 1 ? -2 : -5;
        sulfur_vec3f p;
        assert_int_equal(sulfur_transform_point_f32(result.projection,(sulfur_vec3f){left,-1,-2},&p),SULFUR_STATUS_SUCCESS);
        assert_float_equal(p.x,-1,1e-6);
        assert_float_equal(p.y,1,1e-6);
        assert_float_equal(p.z,0,1e-6);
        assert_int_equal(sulfur_transform_point_f32(result.projection,(sulfur_vec3f){1,1,-20},&p),SULFUR_STATUS_SUCCESS);
        assert_float_equal(p.x,0,1e-6);
        assert_float_equal(p.y,0,1e-6);
        assert_float_equal(p.z,1,1e-6);
    }
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static sulfur_mat4f backdrop_view(sulfur_vec3f direction, sulfur_vec3f up)
{
    sulfur_vec3f forward, right;
    assert_int_equal(sulfur_vec3f_normalize(direction,&forward),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_vec3f_normalize(sulfur_vec3f_cross(forward,up),&right),SULFUR_STATUS_SUCCESS);
    up = sulfur_vec3f_cross(right,forward);
    return (sulfur_mat4f){{right.x,right.y,right.z,0,up.x,up.y,up.z,0,-forward.x,-forward.y,-forward.z,0,0,0,0,1}};
}

static void test_visual_backdrop(void **state)
{
    const struct fixture *fixture = *state;
    const sulfur_environment_color_stop sky[] = {{{1,0,0},0},{{0,0,1},1.5f}};
    const sulfur_environment_color_stop ground[] = {{{0,1,0},0},{{1,1,0},.5f}};
    sulfur_environment_backdrop backdrop = {.sky=sky,.sky_count=2,.ground=ground,.ground_count=2,.transparency=.5f};
    sulfur_graphics_environment *resource;
    const sulfur_graphics_environment_source source = {.type=SULFUR_ENVIRONMENT_BACKDROP,.backdrop=&backdrop};
    const sulfur_graphics_environment_quality quality = {.face_size=64,.max_gpu_bytes=500000};
    assert_int_equal(sulfur_graphics_environment_create(fixture->context,&source,&quality,&resource),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment_stats stats;
    assert_int_equal(sulfur_graphics_environment_get_stats(resource,&stats),SULFUR_STATUS_SUCCESS);
    assert_true(stats.image_bytes >= 6*64*64*16 && stats.image_bytes <= quality.max_gpu_bytes);
    assert_int_equal(stats.shared_brdf_bytes,0);
    sulfur_environment_settings settings = sulfur_environment_default_settings();
    settings.background_visible = true;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_vec3f directions[] = {{0,1,0},{0,-1,0},{0,0,-1},{0,.7316889f,-.68163876f}};
    const sulfur_vec3f colors[] = {{.5f,0,0},{0,.5f,0},{0,0,.5f},{.25f,0,.25f}};
    for (unsigned i = 0; i < 4; ++i) {
        const sulfur_vec3f up = i < 2 ? (sulfur_vec3f){0,0,1} : (sulfur_vec3f){0,1,0};
        const sulfur_mat4f view = backdrop_view(directions[i],up);
        const sulfur_vec4f color = background(fixture,resource,&settings,view,identity);
        assert_float_equal(color.x,colors[i].x,.025f);
        assert_float_equal(color.y,colors[i].y,.025f);
        assert_float_equal(color.z,colors[i].z,.025f);
        assert_float_equal(color.w,1,1e-6);
    }
    sulfur_image *images[6];
    const sulfur_image_information info = {.width=2,.height=2,.stride=8,.byte_count=16};
    for (unsigned i = 0; i < 6; ++i) {
        const uint8_t face[] = {0,255,0,255, (uint8_t)(55+32*i),0,0,128, 0,0,255,255, 255,255,0,255};
        assert_int_equal(sulfur_image_create(&info,face,NULL,&images[i]),SULFUR_STATUS_SUCCESS);
        backdrop.faces[i] = images[i];
    }
    backdrop.nearest_faces = 63;
    backdrop.sky_count = backdrop.ground_count = 0;
    backdrop.transparency = 1;
    assert_int_equal(sulfur_graphics_environment_replace(resource,&source,&quality),SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f forward[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (unsigned i = 0; i < 6; ++i) {
        const sulfur_vec3f up = i == 2 ? (sulfur_vec3f){0,0,1} : i == 3 ? (sulfur_vec3f){0,0,-1} : (sulfur_vec3f){0,1,0};
        const sulfur_vec3f right = sulfur_vec3f_cross(forward[i],up);
        const sulfur_vec3f center = sulfur_vec3f_add(forward[i],sulfur_vec3f_scale(sulfur_vec3f_add(right,up),.4f));
        const sulfur_mat4f view = backdrop_view(center,up);
        const sulfur_vec4f pixel = background(fixture,resource,&settings,view,identity);
        const float value = (55.f+32.f*i)/255.f;
        assert_float_equal(pixel.x,powf((value+.055f)/1.055f,2.4f)*(128.f/255.f),.002f);
        assert_float_equal(pixel.y,0,.001f);
        assert_float_equal(pixel.z,0,.001f);
        sulfur_image_destroy(images[i]);
    }
    assert_int_equal(sulfur_graphics_environment_destroy(resource),SULFUR_STATUS_SUCCESS);
}

static void test_scene_atmosphere(void **state)
{
    const struct fixture *fixture = *state;
    const char *global = "<Fog color='0 0 1' visibilityRange='20'/>";
    const char *const layers[] = {"","<LocalFog color='0 0 1' visibilityRange='10'/>",
        "<LocalFog color='0 0 1' visibilityRange='10' fogType='EXPONENTIAL'/>",
        "<LocalFog color='0 0 1' visibilityRange='0'/>"};
    const float transmission[] = {.5f,.5f,.36787944f,.75f};
    for (unsigned i = 0; i < 4; ++i) {
        char xml[2048];
        snprintf(xml,sizeof(xml),"<X3D profile='Full' version='4.0'><Scene>"
            "<OrthoViewpoint position='0 0 10'/><Background skyColor='0 1 0' transparency='.5'/>"
            "<Background skyColor='1 0 0'/>%s"
            "<Transform scale='%s'>%s<Shape><Appearance><UnlitMaterial emissiveColor='1 0 0'/></Appearance>"
            "<IndexedFaceSet solid='false' coordIndex='0 1 2 3 -1'>"
            "<Coordinate point='-.3 -.3 0 .3 -.3 0 .3 .3 0 -.3 .3 0'/>%s</IndexedFaceSet>"
            "</Shape></Transform></Scene></X3D>",global,i == 0 ? "1 1 1" : "2 2 2",layers[i],
            i == 3 ? "<FogCoordinate depth='.25'/>" : "");
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_load_memory(xml,strlen(xml),NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
        if (i == 3) {
            const sulfur_mesh_asset *geometry = &asset->meshes[0].geometry;
            assert_non_null(geometry->fog_depths);
            for (unsigned j = 0; j < geometry->vertex_count; ++j) assert_float_equal(geometry->fog_depths[j],.25,1e-6);
        }
        sulfur_scene_instance *instance;
        sulfur_graphics_scene_renderer *renderer;
        assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_select_viewpoint(model,instance,0),SULFUR_STATUS_SUCCESS);
        uint32_t occurrence;
        assert_int_equal(sulfur_x3d_get_viewpoint(model,0,&occurrence),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_create(fixture->context,instance,&renderer),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
        sulfur_graphics_scene_draw draw = {.draw_background = true};
        assert_int_equal(sulfur_graphics_scene_camera_prepare(instance,occurrence,1,&draw.camera),SULFUR_STATUS_SUCCESS);
        const sulfur_scene_binding initial = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_BACKGROUND);
        assert_int_not_equal(initial.occurrence,UINT32_MAX);
        for (unsigned pass = 0; pass < 3; ++pass) {
            const uint32_t second = initial.occurrence+1;
            if (pass != 0) assert_int_equal(sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_BACKGROUND,
                second,pass == 1,pass),SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_begin(fixture->target,SIDE,SIDE,1),SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_clear(fixture->target,(sulfur_graphics_color){0,0,1,1}),SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,fixture->target,&draw),SULFUR_STATUS_SUCCESS);
            float pixels[SIDE*SIDE*4];
            assert_int_equal(sulfur_graphics_end(fixture->target),SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->target,pixels,SIDE*SIDE*4),SULFUR_STATUS_SUCCESS);
            assert_float_equal(pixels[0],pass == 1 ? 1 : 0,.001f);
            assert_float_equal(pixels[1],pass == 1 ? 0 : .5f,.001f);
            const float *center = &pixels[4*((SIDE/2)*SIDE+SIDE/2)];
            assert_float_equal(center[0],transmission[i],.001f);
            assert_float_equal(center[2],1-transmission[i],.001f);
        }
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&stats),SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.mesh_uploads,1);
        assert_true(stats.environment_device_bytes >= 2*6*128*128*16);
        assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
    }
}

static void test_x3d_route_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/><TouchSensor/>"
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<ScalarInterpolator DEF='Fade' key='0 1' keyValue='0 1'/>"
        "<CoordinateInterpolator DEF='Move' key='0 1' "
        "keyValue='-1 -1 0 1 -1 0 1 1 0 -1 1 0  2 -1 0 4 -1 0 4 1 0 2 1 0'/>"
        "<Shape><Appearance><UnlitMaterial DEF='Paint' emissiveColor='1 0 0'/></Appearance>"
        "<QuadSet><Coordinate DEF='Points' point='-1 -1 0 1 -1 0 1 1 0 -1 1 0'/></QuadSet></Shape>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Fade' toField='set_fraction'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Fade' fromField='value_changed' toNode='Paint' toField='transparency'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Points' toField='point'/>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true,.cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    bool captured;
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,0,(sulfur_scene_viewport){0,0,SIDE,SIDE},
        (sulfur_vec2d){SIDE*.5,SIDE*.5},SULFUR_X3D_POINTER_MOVE,&captured),SULFUR_STATUS_SUCCESS);
    assert_false(captured);
    assert_true(sulfur_x3d_runtime_sensor(runtime,0)->over);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,.5,1),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),.75,0,.25);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,1);
    assert_int_equal(stats.mesh_attribute_updates,2);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_runtime_hierarchy_renderer(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/>"
        "<Shape DEF='Panel'><Appearance><UnlitMaterial emissiveColor='1 0 0'/></Appearance>"
        "<QuadSet><Coordinate point='-1 -1 0 1 -1 0 1 1 0 -1 1 0'/></QuadSet></Shape></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(scene.model,sulfur_x3d_find_def(document,"Panel")->id,&binding),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true,.cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    uint32_t added;
    const sulfur_scene_asset *source = sulfur_scene_instance_get_source_asset(scene.instance);
    const uint32_t first = sulfur_scene_next_occurrence(source,binding.definition,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_instantiate(scene.instance,binding.definition,UINT32_MAX,&added),SULFUR_STATUS_SUCCESS);
    assert_true(added >= source->node_count);
    assert_int_equal(sulfur_scene_instance_set_local_f64(scene.instance,added,
        sulfur_transform_translation_f64((sulfur_vec3d){10,0,0})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(scene.instance),SULFUR_STATUS_SUCCESS);
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(scene.instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && bounds.max.x == 11);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.visible_occurrences,2);
    assert_int_equal(stats.mesh_uploads,1);
    assert_int_equal(sulfur_scene_instance_remove_occurrence(scene.instance,first),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    assert_int_equal(sulfur_scene_instance_get_bounds(scene.instance,added,&bounds),SULFUR_STATUS_SUCCESS);
    assert_true(bounds.min.x == 9);
    draw_material_view(&scene,fixture->target,0,&draw,SIDE,SIDE);
    assert_int_equal(sulfur_scene_instance_remove_occurrence(scene.instance,added),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(fixture->target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_wait(fixture->target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.visible_occurrences,0);
    assert_int_equal(stats.meshes,0);
    assert_int_equal(stats.mesh_uploads,1);
    uint32_t fresh;
    assert_int_equal(sulfur_scene_instance_instantiate(scene.instance,binding.definition,UINT32_MAX,&fresh),SULFUR_STATUS_SUCCESS);
    assert_true(fresh > added);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    release_x3d_materials(scene);
}

static sulfur_status resolve_inline_render(const char *source,const char *reference,size_t limit,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)user;
    static const char child[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<PositionInterpolator DEF='Move' key='0 1' keyValue='0 0 0 12 0 0'/>"
        "<Transform DEF='Panel'><Shape><Appearance><UnlitMaterial emissiveColor='0 1 0'/></Appearance>"
        "<QuadSet><Coordinate point='-1 -1 0 1 -1 0 1 1 0 -1 1 0'/></QuadSet></Shape></Transform>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Panel' toField='translation'/></Scene></X3D>";
    assert_string_equal(source,"https://example.test/scene.x3d");
    if (strcmp(reference,"child.x3d") != 0 || sizeof(child)-1 > limit) return SULFUR_STATUS_TRANSFER_FAILED;
    *resource = (sulfur_asset_resource){.data = child,.size = sizeof(child)-1};
    *location = (sulfur_asset_location){.resolved = "https://example.test/child.x3d",.effective = "https://example.test/child.x3d"};
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_runtime_inline_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/>"
        "<Inline DEF='Portal' load='false' url='&quot;child.x3d&quot;'/></Scene></X3D>";
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_inline_render};
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/scene.x3d",
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_information info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true,.cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,1,0);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1.5,1),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,1);
    assert_int_equal(stats.meshes,0);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_x3d_runtime_image_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char red[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";
    const char green[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNg+M/wHwAEAQH/cetH5QAAAABJRU5ErkJggg==";
    const char blue[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYPj/HwADAgH/5ncLrgAAAABJRU5ErkJggg==";
    char xml[2500];
    const int length = snprintf(xml,sizeof(xml),"<X3D profile='Full' version='4.0'><Scene>"
        "<Viewpoint position='0 0 5'/><Viewpoint position='5 0 5'/>"
        "<ProtoDeclare name='Panel'><ProtoInterface><field name='urls' type='MFString' accessType='inputOutput' "
        "value='&quot;%s&quot;'/></ProtoInterface><ProtoBody><Shape><Appearance>"
        "<UnlitMaterial emissiveColor='1 1 1'><ImageTexture containerField='emissiveTexture'>"
        "<IS><connect nodeField='url' protoField='urls'/></IS></ImageTexture></UnlitMaterial>"
        "</Appearance><QuadSet><Coordinate point='-1 -1 0 1 -1 0 1 1 0 -1 1 0'/></QuadSet></Shape>"
        "</ProtoBody></ProtoDeclare><ProtoInstance DEF='Live' name='Panel'/>"
        "<Transform translation='5 0 0'><ProtoInstance name='Panel'/></Transform>"
        "<Script DEF='Producer'><field name='image' type='MFString' accessType='outputOnly'/><![CDATA["
        "function initialize(){image=new MFString('%s');}]]></Script>"
        "<ROUTE fromNode='Producer' fromField='image' toNode='Live' toField='set_urls'/></Scene></X3D>",red,green);
    assert_true(length > 0 && (size_t)length < sizeof(xml));
    const sulfur_x3d_configuration config = {.enable_scripts = true};
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,(size_t)length,NULL,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref texture = {0,sulfur_x3d_find_def(document,"Live")->id};
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(scene.model)->unsupported_count,0);
    assert_int_equal(sulfur_x3d_get_scene(scene.model)->material_image_count,1);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",getenv("TEST_SRCDIR"),
        getenv("TEST_WORKSPACE"), getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true}};
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    sulfur_graphics_scene_stats initial;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&initial),SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 1000 && sulfur_x3d_runtime_scripts_pending(runtime); ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
        (void)thrd_sleep(&(const struct timespec){.tv_nsec = 1000000},NULL);
    }
    assert_false(sulfur_x3d_runtime_scripts_pending(runtime));
    assert_null(sulfur_x3d_runtime_script_error(runtime));
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_is_image(job));
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,1,0);
    assert_material_rgb(material_center(fixture,&scene,1,&draw),1,0,0);

    draw_material_view(&scene,fixture->target,0,&draw,SIDE,SIDE);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,texture,"set_urls",SULFUR_X3D_MFSTRING,
        (const char *const[]){blue},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(scene.renderer,SULFUR_DEFORMATION_AUTO),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(read_center(fixture),0,1,0);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    assert_material_rgb(material_center(fixture,&scene,1,&draw),1,0,0);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,initial.mesh_uploads);
    sulfur_scene_instance_reset(scene.instance);
    assert_int_equal(sulfur_scene_instance_update(scene.instance),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_x3d_hanim_gpu_deformation(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<HAnimHumanoid name='figure'>"
        "<Coordinate DEF='Points' containerField='skinCoord' point='0 0 0 1 0 0 0 1 0'/>"
        "<HAnimJoint DEF='Root' containerField='skeleton' skinCoordIndex='0 1 2' skinCoordWeight='0.5 1 1'>"
        "<HAnimJoint DEF='Rotate' skinCoordIndex='0' skinCoordWeight='0.5'>"
        "<HAnimDisplacer DEF='Offset' coordIndex='0' displacements='1 0 0' weight='-0.5'/>"
        "<HAnimDisplacer coordIndex='0' displacements='0 1 0' weight='0.25'/>"
        "</HAnimJoint></HAnimJoint><Shape DEF='Skin' containerField='skin'>"
        "<IndexedFaceSet coordIndex='0 1 2 -1' normalPerVertex='false'>"
        "<Coordinate USE='Points'/><Normal vector='1 0 0'/></IndexedFaceSet>"
        "</Shape></HAnimHumanoid></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(scene.model,sulfur_x3d_find_def(document,"Skin")->id,&binding),SULFUR_STATUS_SUCCESS);
    const uint32_t joint = sulfur_x3d_find_def(document,"Rotate")->id;
    const uint32_t offset = sulfur_x3d_find_def(document,"Offset")->id;
    sulfur_x3d_document_destroy(document);
    const uint32_t occurrence = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(scene.instance),binding.definition,UINT32_MAX);
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(scene.instance,occurrence);
    assert_non_null(mesh);
    assert_int_equal(mesh->geometry.vertex_count,3);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,joint,"set_rotation",SULFUR_X3D_SFROTATION,
        (const double[]){0,0,1,1.5707963267948966},4),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *graphics;
    sulfur_graphics_mesh_deformer *deformer;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->context,&mesh->geometry,&graphics),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_deformer_create(graphics,mesh,0,&deformer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_deformer_update(deformer,scene.instance,occurrence,SULFUR_DEFORMATION_VULKAN,NULL),
        SULFUR_STATUS_SUCCESS);
    sulfur_buffer *vertices;
    uint32_t stride;
    assert_int_equal(sulfur_graphics_mesh_deformer_get_vertices(deformer,&vertices,&stride),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stride,12*sizeof(float));
    float gpu[3][12];
    sulfur_vec3f cpu[3], normals[3];
    assert_int_equal(sulfur_buffer_read(vertices,0,gpu,sizeof(gpu)),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(scene.instance,occurrence,cpu,normals,NULL,3),SULFUR_STATUS_SUCCESS);
    assert_float_equal(cpu[0].x,-.25,1e-5);
    assert_float_equal(cpu[0].y,-.5,1e-5);
    for (unsigned i = 0; i < 3; ++i) {
        assert_float_equal(gpu[i][0],cpu[i].x,1e-5);
        assert_float_equal(gpu[i][1],cpu[i].y,1e-5);
        assert_float_equal(gpu[i][2],cpu[i].z,1e-5);
        assert_float_equal(gpu[i][9],normals[i].x,1e-5);
        assert_float_equal(gpu[i][10],normals[i].y,1e-5);
        assert_float_equal(gpu[i][11],normals[i].z,1e-5);
    }
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,offset,"set_displacements",SULFUR_X3D_MFVEC3F,
        (const double[]){2,0,0},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_deformer_update(deformer,scene.instance,occurrence,SULFUR_DEFORMATION_VULKAN,NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_buffer_read(vertices,0,gpu,sizeof(gpu)),SULFUR_STATUS_SUCCESS);
    assert_float_equal(gpu[0][1],-1,1e-5);
    assert_int_equal(sulfur_graphics_mesh_deformer_destroy(deformer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(graphics),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

static void test_x3d_local_prototype_pixels(void **state)
{
    const struct fixture *fixture = *state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Background skyColor='0 0 1'/><Viewpoint position='0 0 5'/>"
        "<ProtoDeclare name='Tile'><ProtoInterface>"
        "<field name='color' type='SFColor' accessType='inputOutput' value='1 0 0'/>"
        "<field name='position' type='SFVec3f' accessType='inputOutput' value='0 0 0'/>"
        "</ProtoInterface><ProtoBody><Transform><IS><connect nodeField='translation' protoField='position'/></IS>"
        "<Shape><Appearance><UnlitMaterial><IS><connect nodeField='emissiveColor' protoField='color'/></IS>"
        "</UnlitMaterial></Appearance><Box size='2 2 0.1'/></Shape></Transform></ProtoBody></ProtoDeclare>"
        "<ProtoInstance DEF='First' name='Tile'/>"
        "<ProtoInstance name='Tile'><fieldValue name='position' value='5 0 0'/>"
        "<fieldValue name='color' value='1 1 0'/></ProtoInstance></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t node = sulfur_x3d_find_def(document,"First")->id;
    const struct x3d_material_render scene = prepare_x3d_materials(fixture,document);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene(scene.model)->mesh_count,1);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(scene.model,scene.instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true,.write = true,.cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert_material_rgb(material_center(fixture,&scene,0,&draw),1,0,0);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,node,"set_color",SULFUR_X3D_SFCOLOR,
        (const double[]){0,1,0},3),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,1,0);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,node,"set_position",SULFUR_X3D_SFVEC3F,
        (const double[]){8,0,0},3),SULFUR_STATUS_SUCCESS);
    assert_material_rgb(material_center(fixture,&scene,0,&draw),0,0,1);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(scene.renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,1);
    sulfur_x3d_runtime_destroy(runtime);
    release_x3d_materials(scene);
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        cmocka_set_test_filter(argv[1]);
    }
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_asymmetric_camera),
        cmocka_unit_test(test_scene_mesh_teardown),
        cmocka_unit_test_setup_teardown(test_scene_resident_resources,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_material_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_scene_order,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_outside_viewport,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_sdr_radiance,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_native_radiance,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_layered_refraction,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_intersection,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_single_section_intersection,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_double_sided_shell,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_sky_fallback,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_pane_background,setup,teardown),
        cmocka_unit_test_setup_teardown(test_optical_environment_maps,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_route_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_runtime_hierarchy_renderer,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_runtime_inline_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_runtime_image_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_local_prototype_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_hanim_gpu_deformation,setup,teardown),
        cmocka_unit_test_setup_teardown(test_visual_backdrop,setup,teardown),
        cmocka_unit_test_setup_teardown(test_scene_atmosphere,setup,teardown),
        cmocka_unit_test(test_configuration),
        cmocka_unit_test_setup_teardown(test_x3d_scene_renderer,setup,teardown),
        cmocka_unit_test_setup_teardown(test_elevation_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_elevation_crease_lighting,setup,teardown),
        cmocka_unit_test_setup_teardown(test_geometry2d_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_nurbs_surface_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_extrusion_caps_and_sharing,setup,teardown),
        cmocka_unit_test_setup_teardown(test_extrusion_texture_and_crease,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_declarative_geometry_and_background,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_primitive_views,setup,teardown),
        cmocka_unit_test_setup_teardown(test_inline_rendering,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_solid,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_indexed_appearance,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_face_material_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_back_material_updates,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_advanced_shading,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_material_transparency_order,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_unlit_lines_points,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_texture_wrap_and_orientation,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_texture_alpha_and_precedence,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_packed_texture_data,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_polypoint_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_script_geometry_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_transformed_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_transformed_image_sharing,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_transformed_normal_maps,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_transformed_shadow,setup,teardown),
        cmocka_unit_test_setup_teardown(test_x3d_spatial_text_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_authored_x3d_light_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_authored_x3d_shadow_pixels,setup,teardown),
        cmocka_unit_test_setup_teardown(test_raw_texture_upload,setup,teardown),
        cmocka_unit_test_setup_teardown(test_scene_renderer,setup,teardown),
        cmocka_unit_test_setup_teardown(test_scene_renderer_shadows,setup,teardown),
        cmocka_unit_test_setup_teardown(test_independent_material_shadows,setup,teardown),
        cmocka_unit_test(test_unsupported_scene_light),
        cmocka_unit_test_setup_teardown(test_ambient_semantics,setup,teardown),
        cmocka_unit_test_setup_teardown(test_scene_texture_transform,setup,teardown),
        cmocka_unit_test_setup_teardown(test_scene_light_profiles, setup, teardown),
        cmocka_unit_test_setup_teardown(test_punctual_light_space, setup, teardown),
        cmocka_unit_test_setup_teardown(test_scene_material_updates, setup, teardown),
        cmocka_unit_test(test_pregenerated_environment),
        cmocka_unit_test_setup_teardown(test_primitive_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_relative_scene_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_area, setup, teardown),
        cmocka_unit_test_setup_teardown(test_environment, setup, teardown),
        cmocka_unit_test_setup_teardown(test_basic_material_pixels, setup, teardown),
        cmocka_unit_test_setup_teardown(test_sheen_albedo, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
