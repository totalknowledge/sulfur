#include <sulfur/math/arithmetic.h>
#include <sulfur/format/obj.h>
#include <sulfur/graphics_mesh.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <stdint.h>
#include <string.h>
#include <math.h>

enum { WIDTH = 96, HEIGHT = 96 };

typedef struct graphics_fixture {
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *target;
    sulfur_graphics_target *hdr;
    sulfur_graphics_target *atlas;
    sulfur_graphics_geometry *geometry;
    sulfur_graphics_geometry *caster;
    sulfur_graphics_texture *maps[2];
    sulfur_graphics_mesh *mesh;
} graphics_fixture;

static int setup(void **state)
{
    static graphics_fixture fixture;
    fixture = (graphics_fixture){0};
    assert_int_equal(sulfur_graphics_context_create(&fixture.graphics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(fixture.graphics, WIDTH, HEIGHT, &fixture.target),
        SULFUR_STATUS_SUCCESS);
    *state = &fixture;
    return 0;
}

static int teardown(void **state)
{
    graphics_fixture *fixture = *state;
    sulfur_graphics_target_destroy(fixture->target);
    sulfur_graphics_target_destroy(fixture->hdr);
    sulfur_graphics_target_destroy(fixture->atlas);
    for (size_t i = 0; i < sizeof(fixture->maps) / sizeof(fixture->maps[0]); ++i) {
        if (fixture->maps[i] != NULL) {
            assert_int_equal(sulfur_graphics_texture_destroy(fixture->maps[i]), SULFUR_STATUS_SUCCESS);
        }
    }
    if (fixture->geometry != NULL) {
        assert_int_equal(sulfur_graphics_geometry_destroy(fixture->geometry), SULFUR_STATUS_SUCCESS);
    }
    if (fixture->caster != NULL) {
        assert_int_equal(sulfur_graphics_geometry_destroy(fixture->caster), SULFUR_STATUS_SUCCESS);
    }
    if (fixture->mesh != NULL) {
        assert_int_equal(sulfur_graphics_mesh_destroy(fixture->mesh), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_context_destroy(fixture->graphics), SULFUR_STATUS_SUCCESS);
    return 0;
}

static sulfur_status resolve(const char *path, size_t max_size, void *user, sulfur_obj_resource *resource)
{
    (void)user;
    static const char mtl[] =
        "newmtl Base\nKd 0 0 1\nillum 0\n"
        "newmtl Texture\nillum 0\nmap_Kd -clamp on color.bmp\n"
        "newmtl Backface\nKd 1 1 0\nillum 0\n"
        "newmtl Overlay\nKd 0 1 0\nillum 0\nd .8\nmap_d -imfchan r -clamp on mask.bmp\n";
    static const uint8_t color[] = {
        'B','M', 62,0,0,0, 0,0,0,0, 54,0,0,0, 40,0,0,0,
        1,0,0,0, 2,0,0,0, 1,0,24,0, 0,0,0,0, 8,0,0,0,
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        255,0,0,0, 0,0,255,0,
    };
    static const uint8_t opacity[] = {
        'B','M', 62,0,0,0, 0,0,0,0, 54,0,0,0, 40,0,0,0,
        1,0,0,0, 2,0,0,0, 1,0,24,0, 0,0,0,0, 8,0,0,0,
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,0,0, 0,0,255,0,
    };
    if (strcmp(path, "model.mtl") == 0) {
        *resource = (sulfur_obj_resource){.data = mtl, .size = sizeof(mtl) - 1};
    } else if (strcmp(path, "color.bmp") == 0) {
        *resource = (sulfur_obj_resource){.data = color, .size = sizeof(color)};
    } else if (strcmp(path, "mask.bmp") == 0) {
        *resource = (sulfur_obj_resource){.data = opacity, .size = sizeof(opacity)};
    } else {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return resource->size <= max_size ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_graphics_mesh *upload(graphics_fixture *fixture, const char *source)
{
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.resolve = resolve;
    sulfur_obj *obj = NULL;
    assert_int_equal(sulfur_obj_load_string(source, "model.obj", &config, NULL, &obj), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->graphics, sulfur_obj_get_mesh(obj), &mesh),
        SULFUR_STATUS_SUCCESS);
    sulfur_obj_destroy(obj);
    fixture->mesh = mesh;
    return mesh;
}

static sulfur_graphics_mesh_draw draw_parameters(void)
{
    sulfur_graphics_mesh_draw draw = {
        .model = sulfur_mat4f_identity(), .view = sulfur_mat4f_identity(),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
    };
    assert_int_equal(sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10.f, &draw.projection),
        SULFUR_STATUS_SUCCESS);
    return draw;
}

static void render(graphics_fixture *fixture, sulfur_graphics_mesh *mesh,
    const sulfur_graphics_mesh_draw *draw, uint8_t *pixels)
{
    assert_int_equal(sulfur_graphics_begin(fixture->target, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0, 0, 0, 1}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(fixture->target, mesh, draw), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(fixture->target, pixels, WIDTH * HEIGHT * 4),
        SULFUR_STATUS_SUCCESS);
}

static const uint8_t *pixel(const uint8_t *pixels, size_t x, size_t y)
{
    return pixels + (y * WIDTH + x) * 4;
}

static void test_texture_depth_culling_and_opacity(void **state)
{
    graphics_fixture *fixture = *state;
    const char source[] = "mtllib model.mtl\n"
        "v -.85 -.85 -2\nv -.05 -.85 -2\nv -.05 .85 -2\nv -.85 .85 -2\n"
        "v -.9 -.9 -3\nv .9 -.9 -3\nv .9 .9 -3\nv -.9 .9 -3\n"
        "v -.9 -.9 -1\nv .9 -.9 -1\nv .9 .9 -1\nv -.9 .9 -1\n"
        "v .05 -.85 -2\nv .85 -.85 -2\nv .85 .85 -2\nv .05 .85 -2\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
        "usemtl Overlay\nf 13/1 14/2 15/3 16/4\n"
        "usemtl Texture\nf 1/1 2/2 3/3 4/4\n"
        "usemtl Backface\nf 12 11 10 9\n"
        "usemtl Base\nf 5 6 7 8\n";
    sulfur_graphics_mesh *mesh = upload(fixture, source);
    uint64_t bytes = 0;
    assert_int_equal(sulfur_graphics_mesh_get_allocation(mesh, &bytes), SULFUR_STATUS_SUCCESS);
    assert_true(bytes >= 16U * SULFUR_GRAPHICS_VERTEX_STRIDE + 24U * sizeof(uint32_t));
    const sulfur_graphics_mesh_draw draw = draw_parameters();
    uint8_t pixels[WIDTH * HEIGHT * 4], second[sizeof(pixels)];
    render(fixture, mesh, &draw, pixels);
    render(fixture, mesh, &draw, second);
    assert_memory_equal(pixels, second, sizeof(pixels));
    const uint8_t *top = pixel(pixels, 26, 18), *bottom = pixel(pixels, 26, 78);
    assert_true(top[0] > 245 && top[1] < 10 && top[2] < 10);
    assert_true(bottom[0] < 10 && bottom[1] < 10 && bottom[2] > 245);
    const uint8_t *blend = pixel(pixels, 66, 48);
    assert_true(blend[0] < 10 && blend[1] > 155 && blend[1] < 190 && blend[2] > 185 && blend[2] < 222);
    assert_int_equal(blend[3], 255);
    const uint8_t *base = pixel(pixels, 48, 50);
    assert_true(base[0] < 10 && base[1] < 10 && base[2] > 245);
}

static void test_lighting_and_normal_transform(void **state)
{
    graphics_fixture *fixture = *state;
    const char source[] = "v -.4 -.8 -2\nv .4 -.8 -2\nv .4 .8 -2\nv -.4 .8 -2\n"
        "vn 1 0 1\nf 1//1 2//1 3//1 4//1\n";
    sulfur_graphics_mesh *mesh = upload(fixture, source);
    sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
        .color = {1, 1, 1}, .intensity = 1, .direction = {-1, 0, 0}, .enabled = true};
    sulfur_graphics_mesh_draw draw = draw_parameters();
    draw.lights = &light;
    draw.light_count = 1;
    uint8_t pixels[WIDTH * HEIGHT * 4];
    render(fixture, mesh, &draw, pixels);
    uint8_t original = pixel(pixels, 48, 48)[0];
    assert_true(original >= 210 && original <= 225);
    draw.model = sulfur_transform_scale_f32((sulfur_vec3f){2, 1, 1});
    render(fixture, mesh, &draw, pixels);
    const uint8_t scaled = pixel(pixels, 48, 48)[0];
    assert_true(scaled >= 171 && scaled <= 183);
    light = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_POINT,
        .color = {1, 0, 0}, .intensity = .65f, .position = {.2f, 0, -1}, .enabled = true};
    render(fixture, mesh, &draw, pixels);
    const uint8_t *center = pixel(pixels, 48, 48), *edge = pixel(pixels, 18, 69);
    assert_true(center[0] > 135 && center[0] > edge[0] + 15);
    assert_true(center[1] < 5 && center[2] < 5);
    draw.unlit = true;
    render(fixture, mesh, &draw, pixels);
    assert_true(pixel(pixels, 48, 48)[0] > 245 && pixel(pixels, 48, 48)[2] > 245);
}

static void test_flat_and_smooth_shading(void **state)
{
    graphics_fixture *fixture = *state;
    const char source[] =
        "v -.9 -.8 -2\nv -.12 -.8 -2\nv -.12 .8 -2\nv -.9 .8 -2\nv -.12 1 -1\nv -.9 1 -1\n"
        "v .12 -.8 -2\nv .9 -.8 -2\nv .9 .8 -2\nv .12 .8 -2\nv .9 1 -1\nv .12 1 -1\n"
        "s 3\nf 1 2 3 4\nf 4 3 5 6\ns off\nf 7 8 9 10\nf 10 9 11 12\n";
    sulfur_graphics_mesh *mesh = upload(fixture, source);
    sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
        .color = {1, 1, 1}, .intensity = 1, .direction = {0, .96f, -.14f}, .enabled = true};
    sulfur_graphics_mesh_draw draw = draw_parameters();
    draw.lights = &light;
    draw.light_count = 1;
    uint8_t pixels[WIDTH * HEIGHT * 4];
    render(fixture, mesh, &draw, pixels);
    uint8_t smooth_high = pixel(pixels, 22, 15)[0], smooth_low = pixel(pixels, 22, 77)[0];
    uint8_t flat_high = pixel(pixels, 73, 15)[0], flat_low = pixel(pixels, 73, 77)[0];
    assert_true(smooth_high > smooth_low + 20);
    assert_true(flat_low > 95 && flat_high == flat_low);
}

static void test_procedural_mesh_sections(void **state)
{
    graphics_fixture *fixture = *state;
    const sulfur_vec3f positions[] = {
        {-.7f, -.7f, -2}, {.7f, -.7f, -2}, {0, .5f, -2}, {.3f, .8f, -2}, {.8f, .8f, -2},
    };
    const sulfur_vec3f normals[] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    const uint32_t indices[] = {2, 3, 4, 0, 1, 2};
    sulfur_mesh_section sections[] = {
        {.topology = SULFUR_MESH_POINTS, .first_index = 0, .index_count = 1, .material = UINT32_MAX},
        {.topology = SULFUR_MESH_LINES, .first_index = 1, .index_count = 2, .material = UINT32_MAX},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 3, .index_count = 4, .material = UINT32_MAX},
    };
    const sulfur_mesh_asset asset = {
        .positions = positions, .normals = normals, .vertex_count = 5, .indices = indices,
        .index_count = 6, .sections = sections, .section_count = 3,
    };
    assert_int_equal(sulfur_graphics_mesh_create(fixture->graphics, &asset, &fixture->mesh),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(fixture->mesh);
    sections[2].index_count = 3;
    assert_int_equal(sulfur_graphics_mesh_create(fixture->graphics, &asset, &fixture->mesh),
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh_draw draw = draw_parameters();
    draw.model = sulfur_transform_scale_f32((sulfur_vec3f){1, 1, 0});
    assert_int_equal(sulfur_graphics_begin(fixture->target, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(fixture->target, fixture->mesh, &draw), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_graphics_mesh_destroy(fixture->mesh), SULFUR_STATUS_SUCCESS);
    fixture->mesh = NULL;
    assert_int_equal(sulfur_graphics_clear(fixture->target, (sulfur_graphics_color){0, 0, 0, 1}),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create(fixture->graphics, &asset, &fixture->mesh),
        SULFUR_STATUS_SUCCESS);
    draw = draw_parameters();
    draw.unlit = true;
    uint8_t pixels[WIDTH * HEIGHT * 4];
    render(fixture, fixture->mesh, &draw, pixels);
    assert_true(pixel(pixels, 48, 48)[0] > 245);
    unsigned line_pixels = 0, point_pixels = 0;
    for (size_t y = 8; y <= 11; ++y) {
        for (size_t x = 64; x < 85; ++x) {
            line_pixels += pixel(pixels, x, y)[0] > 245;
        }
    }
    for (size_t y = 22; y <= 25; ++y) {
        for (size_t x = 46; x <= 49; ++x) {
            point_pixels += pixel(pixels, x, y)[0] > 245;
        }
    }
    assert_true(line_pixels > 10);
    assert_true(point_pixels >= 1);
}

static void pbr_setup(graphics_fixture *fixture)
{
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(fixture->graphics, WIDTH, HEIGHT, &fixture->hdr),
        SULFUR_STATUS_SUCCESS);
    const float positions[] = {-1, -1, 1, -1, 1, 1, -1, 1};
    const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2, .vertex_count = 4,
        .normals = normals, .texcoords = uv, .indices = indices, .index_count = 6,
    };
    assert_int_equal(sulfur_graphics_geometry_create(fixture->graphics, &desc, &fixture->geometry),
        SULFUR_STATUS_SUCCESS);
}

static void pbr_draw(graphics_fixture *fixture, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f view, sulfur_mat4f projection)
{
    assert_int_equal(sulfur_graphics_draw_spatial_lit(fixture->hdr, fixture->geometry, material, lighting,
        sulfur_mat4f_identity(), view, projection, (sulfur_graphics_depth_state){0}), SULFUR_STATUS_SUCCESS);
}

static void pbr_read(graphics_fixture *fixture, float result[4])
{
    float pixels[WIDTH * HEIGHT * 4];
    assert_int_equal(sulfur_graphics_end(fixture->hdr), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->hdr, pixels, WIDTH * HEIGHT * 4),
        SULFUR_STATUS_SUCCESS);
    memcpy(result, &pixels[(48 * WIDTH + 47) * 4], 4 * sizeof(float));
}

static void pbr_sample(graphics_fixture *fixture, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f view, sulfur_mat4f projection, float result[4])
{
    assert_int_equal(sulfur_graphics_begin(fixture->hdr, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    pbr_draw(fixture, material, lighting, view, projection);
    pbr_read(fixture, result);
}

static float linear_byte(uint8_t byte)
{
    float value = (float)byte / 255.f;
    return value <= .04045f ? value / 12.92f : powf((value + .055f) / 1.055f, 2.4f);
}

static void test_pbr_brdf_and_maps(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR),
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1, 1, 1},
         .direction = {0, 0, -1}, .intensity = 4.f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1, 1, 1},
         .direction = {0, 0, -1}, .intensity = 2.f},
    };
    sulfur_graphics_lighting lighting = {.lights = lights, .light_count = 2};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const float inv_pi = 1.f / SULFUR_MATH_PI_F32;
    float sample[4];
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_float_equal(sample[0], 6.f * inv_pi * (.96f + .04f / 4.f), .0001f);
    assert_true(sample[0] > 1.f);
    material.metallic = 1.f;
    material.surface.diffuse = (sulfur_vec3f){1, 0, 0};
    material.roughness = .5f;
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_float_equal(sample[0], 6.f * inv_pi * 4.f, .0001f);
    assert_float_equal(sample[1], 0.f, .0001f);
    material.roughness = 0.f;
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_true(isfinite(sample[0]) && sample[0] > 100.f);

    const uint8_t packed[] = {64, 128, 192, 255};
    assert_int_equal(sulfur_graphics_texture_create(fixture->graphics, 1, 1, packed, &fixture->maps[0]),
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_material_map map = {fixture->maps[0], SULFUR_GRAPHICS_FILTER_LINEAR};
    material.surface.diffuse = (sulfur_vec3f){1, 1, 1};
    material.surface.diffuse_map = map;
    material.metallic_map = map;
    material.roughness_map = map;
    material.occlusion_map = map;
    material.roughness = 1.f;
    material.metallic_channel = SULFUR_GRAPHICS_OPACITY_BLUE;
    material.roughness_channel = SULFUR_GRAPHICS_OPACITY_GREEN;
    lights[0].intensity = 1.f;
    lights[1].type = SULFUR_GRAPHICS_LIGHT_AMBIENT;
    lights[1].intensity = .5f;
    const float metal = 192.f / 255.f, roughness = 128.f / 255.f, ao = 64.f / 255.f;
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    for (size_t channel = 0; channel < 3; ++channel) {
        float base = linear_byte(packed[channel]);
        float f0 = .04f * (1.f - metal) + base * metal;
        float diffuse = .96f * (1.f - metal) * base;
        float reference = inv_pi * (diffuse + f0 / (4.f * powf(roughness, 4.f))) + .5f * ao * diffuse;
        assert_float_equal(sample[channel], reference, .002f);
    }
    const uint8_t normal[] = {255, 128, 128, 255};
    assert_int_equal(sulfur_graphics_texture_create(fixture->graphics, 1, 1, normal, &fixture->maps[1]),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR),
        SULFUR_STATUS_SUCCESS);
    material.normal_map = (sulfur_graphics_material_map){fixture->maps[1], SULFUR_GRAPHICS_FILTER_LINEAR};
    lighting.light_count = 1;
    lights[0].direction = (sulfur_vec3f){-.71f, 0, -.71f};
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_true(sample[0] > .15f);
    material.normal_sampling = (sulfur_graphics_map_sampling){.transform = true, .scale = {-1, 1}, .offset = {1, 0}};
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_float_equal(sample[0], 0.f, .0001f);
    material.normal_sampling.scale.x = 0.f;
    pbr_sample(fixture, &material, &lighting, identity, identity, sample);
    assert_true(sample[0] > .15f);
}

static void test_pbr_hdr_transparency(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR),
        SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    assert_int_equal(sulfur_graphics_begin(fixture->hdr, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    material.surface.emissive = (sulfur_vec3f){1, 0, 0};
    material.emissive_intensity = 8.f;
    pbr_draw(fixture, &material, NULL, identity, identity);
    material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    material.surface.emissive = (sulfur_vec3f){0, 1, 0};
    material.surface.opacity = .25f;
    pbr_draw(fixture, &material, NULL, identity, identity);
    material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    material.surface.opacity = .5f;
    material.surface.emissive = (sulfur_vec3f){0, 0, 1};
    material.emissive_intensity = 2.f;
    pbr_draw(fixture, &material, NULL, identity, identity);
    float sample[4];
    pbr_read(fixture, sample);
    assert_float_equal(sample[0], 4.f, .0001f);
    assert_float_equal(sample[1], 0.f, .0001f);
    assert_float_equal(sample[2], 1.f, .0001f);
    assert_float_equal(sample[3], 1.f, .0001f);
    sulfur_graphics_texture *hdr = NULL;
    assert_int_equal(sulfur_graphics_target_get_texture(fixture->hdr, &hdr), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_tone_map modes[] = {SULFUR_GRAPHICS_TONE_MAP_REINHARD, SULFUR_GRAPHICS_TONE_MAP_ACES};
    const float reference[] = {2.f / 3.f, (2.f * (2.51f * 2.f + .03f)) / (2.f * (2.43f * 2.f + .59f) + .14f)};
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_graphics_begin(fixture->target, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_tone_mapped(fixture->target, 0, 0, WIDTH, HEIGHT,
            hdr, SULFUR_GRAPHICS_FILTER_NEAREST, -1.f, modes[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        uint8_t pixels[WIDTH * HEIGHT * 4];
        assert_int_equal(sulfur_graphics_target_read_rgba8(fixture->target, pixels, sizeof(pixels)),
            SULFUR_STATUS_SUCCESS);
        assert_float_equal(linear_byte(pixel(pixels, 47, 48)[0]), reference[i], .005f);
        assert_int_equal(pixel(pixels, 47, 48)[1], 0);
    }
    material.surface.emissive = (sulfur_vec3f){1, 0, 0};
    material.surface.opacity = .25f;
    material.emissive_intensity = 8.f;
    pbr_sample(fixture, &material, NULL, identity, identity, sample);
    assert_float_equal(sample[0], 2.f, .0001f);
    assert_float_equal(sample[3], .25f, .0001f);
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_graphics_begin(fixture->target, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
        sulfur_status status = i == 0 ? sulfur_graphics_draw_spatial_lit(fixture->target, fixture->geometry,
            &material, NULL, identity, identity, identity, (sulfur_graphics_depth_state){0})
            : sulfur_graphics_draw_tone_mapped(fixture->target, 0, 0, WIDTH, HEIGHT, hdr,
                SULFUR_GRAPHICS_FILTER_NEAREST, 0.f, SULFUR_GRAPHICS_TONE_MAP_NONE);
        assert_int_equal(status, SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
        uint8_t pixels[WIDTH * HEIGHT * 4];
        assert_int_equal(sulfur_graphics_target_read_rgba8(fixture->target, pixels, sizeof(pixels)),
            SULFUR_STATUS_SUCCESS);
        const uint8_t *result = pixel(pixels, 47, 48);
        assert_in_range(result[0], 253, 255);
        assert_in_range(result[3], 63, 65);
    }
}

static void test_pbr_fresnel_and_roughness(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR),
        SULFUR_STATUS_SUCCESS);
    material.surface.diffuse = (sulfur_vec3f){0, 0, 0};
    sulfur_graphics_light light = {
        .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .color = {1, 1, 1}, .intensity = 1.f, .enabled = true,
    };
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1};
    const float angles[] = {0.f, .8f, 1.37f};
    float recovered_fresnel[3];
    for (size_t i = 0; i < 3; ++i) {
        const float angle = angles[i];
        sulfur_mat4f view = sulfur_transform_rotate_y_f32(angle);
        sulfur_mat4f projection = sulfur_transform_rotate_y_f32(-angle);
        light.direction = (sulfur_vec3f){-sinf(angle), 0.f, -cosf(angle)};
        float sample[4];
        pbr_sample(fixture, &material, &lighting, view, projection, sample);
        const float cosine = cosf(angle);
        const float expected = .04f + .96f * powf(1.f - cosine, 5.f);
        recovered_fresnel[i] = sample[0] * 4.f * SULFUR_MATH_PI_F32;
        assert_float_equal(recovered_fresnel[i], expected, .0002f);
    }
    assert_true(recovered_fresnel[2] > 5.f * recovered_fresnel[0]);

    float integral = 0.f;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    material.surface.diffuse = (sulfur_vec3f){1, 1, 1};
    material.metallic = 1.f;
    for (unsigned i = 0; i < 12; ++i) {
        const float cosine = ((float)i + .5f) / 12.f;
        light.direction = (sulfur_vec3f){-sqrtf(1.f - cosine * cosine), 0.f, -cosine};
        float rough[4], smooth[4];
        material.roughness = 1.f;
        pbr_sample(fixture, &material, &lighting, identity, identity, rough);
        integral += rough[0] * (2.f * SULFUR_MATH_PI_F32 / 12.f);
        material.roughness = .35f;
        pbr_sample(fixture, &material, &lighting, identity, identity, smooth);
        if (i == 0U) {
            assert_true(rough[0] > smooth[0]);
        }
        if (i == 11U) {
            assert_true(smooth[0] > 5.f * rough[0]);
        }
    }
    assert_float_equal(integral, 1.f - logf(2.f), .001f);
    assert_true(integral < 1.f);
}

static void test_pbr_mesh_material(void **state)
{
    graphics_fixture *fixture = *state;
    const sulfur_vec3f positions[] = {
        {-.95f, -.9f, -2}, {-.05f, -.9f, -2}, {-.05f, .9f, -2}, {-.95f, .9f, -2},
        {.05f, -.9f, -2}, {.95f, -.9f, -2}, {.95f, .9f, -2}, {.05f, .9f, -2},
    };
    const sulfur_vec3f normals[] = {
        {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1},
        {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1},
    };
    const sulfur_vec2f uv[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    const sulfur_mesh_section sections[] = {
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 0, .index_count = 6, .material = 0},
        {.topology = SULFUR_MESH_TRIANGLES, .first_index = 6, .index_count = 6, .material = 1},
    };
    const sulfur_mesh_map absent = {.image = UINT32_MAX};
    const sulfur_mesh_map shared = {.image = 0, .scale = {1, 1}, .clamp = true, .channel = SULFUR_MESH_MAP_BLUE};
    sulfur_mesh_material materials[] = {
        {.diffuse = {1, 1, 1}, .emissive = {1, 1, 1}, .opacity = 1,
         .shading = SULFUR_MESH_SHADING_PBR, .diffuse_map = shared, .opacity_map = absent,
         .pbr = {.metallic = 1.f, .roughness = 1.f, .specular_reflectance = .04f,
             .emissive_intensity = 1.f, .occlusion = 1.f, .normal_strength = 1.f,
             .metallic_map = shared, .roughness_map = shared, .occlusion_map = shared,
             .emissive_map = shared, .normal_map = absent}},
        {.diffuse = {0, 1, 0}, .opacity = 1, .shading = SULFUR_MESH_SHADING_UNLIT,
         .diffuse_map = absent, .opacity_map = absent},
    };
    sulfur_obj_resource resource;
    assert_int_equal(resolve("color.bmp", 1024, NULL, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(resource.data, resource.size, 16, 16, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_image images[] = {{.image = image}};
    const sulfur_mesh_asset asset = {
        .positions = positions, .normals = normals, .texcoords = uv, .vertex_count = 8,
        .indices = indices, .index_count = 12, .sections = sections, .section_count = 2,
        .materials = materials, .material_count = 2, .images = images, .image_count = 1,
    };
    sulfur_status status = sulfur_graphics_mesh_create(fixture->graphics, &asset, &fixture->mesh);
    sulfur_image_destroy(image);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    uint8_t pixels[WIDTH * HEIGHT * 4];
    sulfur_graphics_mesh_draw draw = draw_parameters();
    draw.tone_map = SULFUR_GRAPHICS_TONE_MAP_REINHARD;
    render(fixture, fixture->mesh, &draw, pixels);
    assert_float_equal(linear_byte(pixel(pixels, 24, 18)[2]), .5f, .005f);
    assert_float_equal(linear_byte(pixel(pixels, 24, 78)[0]), .5f, .005f);
    assert_int_equal(pixel(pixels, 72, 48)[1], 255);
    sulfur_graphics_shadow_caster casters[2];
    size_t count;
    assert_int_equal(sulfur_graphics_mesh_shadow_casters(fixture->mesh, draw.model, draw.depth, casters, 2, &count),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 2);
    assert_ptr_equal(casters[0].geometry, casters[1].geometry);
    assert_int_equal(casters[1].first_index, 6);
}

static void shadow_pixels(graphics_fixture *fixture, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f view, sulfur_mat4f projection, float *pixels)
{
    assert_int_equal(sulfur_graphics_begin(fixture->hdr, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    pbr_draw(fixture, material, lighting, view, projection);
    assert_int_equal(sulfur_graphics_end(fixture->hdr), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba32f(fixture->hdr, pixels, WIDTH * HEIGHT * 4),
        SULFUR_STATUS_SUCCESS);
}

static void test_shadow_views_and_cache(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    assert_int_equal(sulfur_graphics_shadow_atlas_create(fixture->graphics, 256, 256, 1, &fixture->atlas),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(fixture->atlas);
    assert_int_equal(sulfur_graphics_shadow_atlas_create(fixture->graphics, 256, 256, 256U * 256U * 4U, &fixture->atlas),
        SULFUR_STATUS_SUCCESS);
    uint64_t bytes;
    assert_int_equal(sulfur_graphics_shadow_atlas_memory(fixture->atlas, &bytes), SULFUR_STATUS_SUCCESS);
    assert_true(bytes > 0U && bytes <= 256U * 256U * 4U);
    assert_int_equal(sulfur_graphics_target_resize(fixture->atlas, 1024, 1024), SULFUR_STATUS_INVALID_RANGE);
    const uint8_t mask[] = {255, 255, 255, 255, 255, 255, 255, 0};
    assert_int_equal(sulfur_graphics_texture_create(fixture->graphics, 2, 1, mask, &fixture->maps[0]), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_material cutout;
    assert_int_equal(sulfur_graphics_material_init(&cutout, SULFUR_GRAPHICS_SHADING_UNLIT), SULFUR_STATUS_SUCCESS);
    cutout.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    cutout.double_sided = true;
    cutout.diffuse_map = (sulfur_graphics_material_map){fixture->maps[0], SULFUR_GRAPHICS_FILTER_NEAREST};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_shadow_caster caster = {.geometry = fixture->geometry, .material = &cutout,
        .model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0, 0, .5f}),
            sulfur_transform_scale_uniform_f32(.5f)), .cull = SULFUR_GRAPHICS_CULL_FRONT};
    sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .intensity = .65f, .color = {1, 0, 0},
         .direction = {0, 0, -1}, .shadow_view_count = 1, .shadow_intensity = 1.f, .shadow_resolution = 128,
         .shadow_depth_bias = .001f, .shadow_update = SULFUR_GRAPHICS_SHADOW_MANUAL},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .intensity = .45f, .color = {0, 1, 0},
         .direction = {0, 0, -1}},
    };
    sulfur_graphics_shadow_view views[1] = {0};
    const sulfur_graphics_shadow_bounds bounds = {{-1, -1, -1}, {1, 1, 1}};
    assert_int_equal(sulfur_graphics_shadow_views(&lights[0], NULL, &bounds, views, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_pack(256, 256, views, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 1, &caster, 1), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_target_get_texture(fixture->atlas, &texture), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lighting lighting = {.lights = lights, .light_count = 2,
        .shadow_atlas = texture, .shadow_views = views, .shadow_view_count = 1};
    assert_int_equal(sulfur_graphics_begin(fixture->target, WIDTH, HEIGHT, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_shadow_atlas(fixture->target, 0, 0, WIDTH, HEIGHT, texture), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(fixture->target), SULFUR_STATUS_SUCCESS);
    uint8_t atlas_pixels[WIDTH * HEIGHT * 4U];
    assert_int_equal(sulfur_graphics_target_read_rgba8(fixture->target, atlas_pixels, sizeof(atlas_pixels)), SULFUR_STATUS_SUCCESS);
    assert_true(pixel(atlas_pixels, 21, 23)[0] > 100U);
    assert_int_equal(pixel(atlas_pixels, 80, 80)[0], 0);
    sulfur_graphics_lit_material material;
    const sulfur_graphics_shading_model models[] = {SULFUR_GRAPHICS_SHADING_TRADITIONAL,
        SULFUR_GRAPHICS_SHADING_LAMBERT, SULFUR_GRAPHICS_SHADING_PBR};
    const size_t left = (48U * WIDTH + 36U) * 4U, right = (48U * WIDTH + 60U) * 4U;
    float pixels[WIDTH * HEIGHT * 4];
    for (size_t i = 0U; i < sizeof(models) / sizeof(models[0]); ++i) {
        assert_int_equal(sulfur_graphics_lit_material_init(&material, models[i]), SULFUR_STATUS_SUCCESS);
        material.surface.emissive = (sulfur_vec3f){0, 0, 1};
        shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
        assert_float_equal(pixels[left], 0.f, .002f);
        assert_true(pixels[right] > .15f);
        assert_float_equal(pixels[left + 1U], pixels[right + 1U], .002f);
        assert_float_equal(pixels[left + 2U], 1.f, .002f);
    }
    caster.skip = true;
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 1, &caster, 1), SULFUR_STATUS_SUCCESS);
    shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
    assert_float_equal(pixels[left], 0.f, .002f);
    material.receive_shadows = false;
    shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
    assert_true(pixels[left] > .15f);
    material.receive_shadows = true;
    assert_int_equal(sulfur_graphics_shadow_invalidate(fixture->atlas, &views[0].region), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 1, &caster, 1), SULFUR_STATUS_SUCCESS);
    shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
    assert_true(pixels[left] > .15f);
    caster.skip = false;
    views[0].update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED;
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 1, &caster, 1), SULFUR_STATUS_SUCCESS);
    shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
    assert_float_equal(pixels[left], 0.f, .002f);
    caster.model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){.5f, 0, 0}), caster.model);
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 1, &caster, 1), SULFUR_STATUS_SUCCESS);
    shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
    assert_true(pixels[left] > .15f);
    assert_float_equal(pixels[right], 0.f, .002f);
    assert_int_equal(sulfur_graphics_target_resize(fixture->atlas, 128, 128), SULFUR_STATUS_SUCCESS);
}

static void test_point_and_spot_shadows(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    assert_int_equal(sulfur_graphics_shadow_atlas_create(fixture->graphics, 192, 128, 0, &fixture->atlas), SULFUR_STATUS_SUCCESS);
    const float positions[] = {-.35f, -.35f, .5f, .35f, -.35f, .5f, .35f, .35f, .5f,
        -.35f, -.35f, .5f, .35f, .35f, .5f, -.35f, .35f, .5f};
    const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 3, .vertex_count = 6};
    assert_int_equal(sulfur_graphics_geometry_create(fixture->graphics, &desc, &fixture->caster), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_shadow_caster caster = {.geometry = fixture->caster, .model = identity};
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = true, .intensity = 6.f,
        .color = {1, 1, 1}, .position = {0, 0, 2}, .direction = {0, 0, -1}, .range = 5,
        .inner_cone = .5f, .outer_cone = .6f, .shadow_resolution = 64, .shadow_view_count = 6,
        .shadow_intensity = 1.f, .shadow_filter = SULFUR_GRAPHICS_SHADOW_PCF, .shadow_filter_radius = 2U,
        .shadow_depth_bias = .0003f};
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_graphics_shadow_view views[6] = {0};
        assert_int_equal(sulfur_graphics_shadow_views(&light, NULL, NULL, views, light.shadow_view_count), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_shadow_pack(192, 128, views, light.shadow_view_count), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, light.shadow_view_count, &caster, 1),
            SULFUR_STATUS_SUCCESS);
        sulfur_graphics_texture *texture;
        assert_int_equal(sulfur_graphics_target_get_texture(fixture->atlas, &texture), SULFUR_STATUS_SUCCESS);
        sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1,
            .shadow_atlas = texture, .shadow_views = views, .shadow_view_count = light.shadow_view_count};
        float pixels[WIDTH * HEIGHT * 4];
        shadow_pixels(fixture, &material, &lighting, identity, identity, pixels);
        assert_float_equal(pixels[(48U * WIDTH + 47U) * 4U], 0.f, .002f);
        assert_true(pixels[(48U * WIDTH + 85U) * 4U] > .15f);
        light.type = SULFUR_GRAPHICS_LIGHT_SPOT;
        light.shadow_view_count = 1;
    }
    light.type = SULFUR_GRAPHICS_LIGHT_POINT;
    light.position = (sulfur_vec3f){-1.5f, 0, 1.5f};
    light.shadow_view_count = 6U;
    sulfur_graphics_shadow_view faces[6] = {0};
    assert_int_equal(sulfur_graphics_shadow_views(&light, NULL, NULL, faces, 6), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_pack(192, 128, faces, 6), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_shadow_caster seam_caster = {.geometry = fixture->caster,
        .model = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, 0, 0})};
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, faces, 6, &seam_caster, 1), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_target_get_texture(fixture->atlas, &texture), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_lighting seam = {.lights = &light, .light_count = 1U,
        .shadow_atlas = texture, .shadow_views = faces, .shadow_view_count = 6U};
    float pixels[WIDTH * HEIGHT * 4U];
    shadow_pixels(fixture, &material, &seam, identity, identity, pixels);
    assert_float_equal(pixels[(48U * WIDTH + 47U) * 4U], 0.f, .002f);
    assert_float_equal(pixels[(48U * WIDTH + 48U) * 4U], 0.f, .002f);
    assert_true(pixels[(48U * WIDTH + 87U) * 4U] > .12f);
}

static void test_shadow_cascade_blend(void **state)
{
    graphics_fixture *fixture = *state;
    pbr_setup(fixture);
    assert_int_equal(sulfur_graphics_shadow_atlas_create(fixture->graphics, 192, 64, 0, &fixture->atlas), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_shadow_caster caster = {.geometry = fixture->geometry,
        .model = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, .5f})};
    sulfur_mat4f light_projection;
    assert_int_equal(sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 4.f, &light_projection), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_shadow_view views[] = {
        {.view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -2.f}), .projection = light_projection,
         .region = {0, 0, 64, 64}, .split_far = 2.f, .transition = 1.f,
         .update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED},
        {.view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -.4f}), .projection = light_projection,
         .region = {64, 0, 64, 64}, .split_near = 2.f, .split_far = 4.f,
         .update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED},
        {.view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -.4f}), .projection = light_projection,
         .region = {128, 0, 64, 64}, .update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED},
    };
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 3, &caster, 1), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *texture;
    assert_int_equal(sulfur_graphics_target_get_texture(fixture->atlas, &texture), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1, 0, 0}, .intensity = .6f,
         .direction = {0, 0, -1}, .shadow_view_count = 2, .shadow_intensity = 1.f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {0, 0, 1}, .intensity = .4f,
         .direction = {0, 0, -1}, .first_shadow_view = 2, .shadow_view_count = 1, .shadow_intensity = 1.f},
    };
    const sulfur_graphics_lighting lighting = {.lights = lights, .light_count = 2,
        .shadow_atlas = texture, .shadow_views = views, .shadow_view_count = 3};
    sulfur_graphics_lit_material material;
    assert_int_equal(sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL), SULFUR_STATUS_SUCCESS);
    const float depths[] = {.5f, 1.5f, 2.5f};
    for (size_t i = 0U; i < 3U; ++i) {
        sulfur_mat4f projection = identity;
        projection.m[11] = depths[i] + .5f;
        const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -depths[i]});
        float pixels[WIDTH * HEIGHT * 4];
        shadow_pixels(fixture, &material, &lighting, view, projection, pixels);
        const size_t center = (48U * WIDTH + 47U) * 4U;
        assert_float_equal(pixels[center], .3f * (float)i, .002f);
        assert_float_equal(pixels[center + 2U], .4f, .002f);
    }
    assert_int_equal(sulfur_graphics_shadow_invalidate(fixture->atlas, &views[0].region), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas, views, 3, &caster, 1), SULFUR_STATUS_SUCCESS);
}

static sulfur_status material_map_resource(const char *path, size_t max_size, void *user, sulfur_obj_resource *resource)
{
    (void)user;
    static const unsigned char channels[] = "P6\n1 1\n255\n\x80\xff\x00";
    static const unsigned char tilted[] = "P6\n1 1\n255\n\xda\x80\xda";
    static const unsigned char gradient[] = "P5\n8 1\n255\n\x00\x20\x40\x60\x80\xa0\xc0\xe0";
    const void *data = NULL;
    size_t size = 0U;
    if (strcmp(path,"channels.ppm") == 0) {
        data = channels; size = sizeof(channels)-1U;
    } else if (strcmp(path,"tilted.ppm") == 0) {
        data = tilted; size = sizeof(tilted)-1U;
    } else if (strcmp(path,"height.pgm") == 0) {
        data = gradient; size = sizeof(gradient)-1U;
    } else return SULFUR_STATUS_TRANSFER_FAILED;
    if (size > max_size) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_obj_resource){.data=data,.size=size};
    return SULFUR_STATUS_SUCCESS;
}

static void test_shared_builder_mtl_maps(void **state)
{
    graphics_fixture *fixture = *state;
    const char mtl[] =
        "newmtl Ambient\nKa 1 1 1\nKd 0 0 0\nmap_Ka channels.ppm\n"
        "newmtl Emission\nKd 0 0 0\nKe .5 .5 .5\nmap_Ke channels.ppm\n"
        "newmtl Gloss\nillum 2\nKd 0 0 0\nKs 1 1 1\nNs 100\nmap_Ks channels.ppm\nmap_Ns -imfchan r channels.ppm\n"
        "newmtl Height\nKd 1 1 1\nbump -bm 2 -clamp on height.pgm\n"
        "newmtl Normal\nKd 1 1 1\nnorm tilted.ppm\nbump -bm 4 -clamp on height.pgm\n"
        "newmtl PBR\nKd 1 0 0\nPr .9\nPm .8\nmap_Pm -imfchan r channels.ppm\nmap_Pr -imfchan b channels.ppm\n"
        "newmtl Reflection\nillum 2\nKd 0 0 0\nKs 1 1 1\nNs 100\nrefl -type sphere channels.ppm\n"
        "newmtl Cube\nillum 2\nKd 0 0 0\nKs 1 1 1\nNs 100\n"
        "refl -type cube_right channels.ppm\nrefl -type cube_left channels.ppm\n"
        "refl -type cube_top channels.ppm\nrefl -type cube_bottom channels.ppm\n"
        "refl -type cube_front -mm .1 .9 channels.ppm\nrefl -type cube_back channels.ppm\n";
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.resolve = material_map_resource;
    sulfur_obj *library = NULL;
    assert_int_equal(sulfur_mtl_load_memory(mtl,sizeof(mtl)-1U,"materials.mtl",&config,NULL,&library),SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *materials = sulfur_obj_get_mesh(library);
    assert_int_equal(materials->image_count,3U);
    const sulfur_vec3f positions[] = {{-1,-1,-2},{1,-1,-2},{1,1,-2},{-1,1,-2}};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{1,1},{0,1}};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_mesh_build_options options = {.normals=SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH};
    const sulfur_mesh_batch batch = {.positions={.data=positions,.byte_count=sizeof(positions),.count=4U},
        .texcoords={.data=uv,.byte_count=sizeof(uv),.count=4U},.vertices=indices,.corner_count=6U,.material=0U};
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_build(&batch,&options,materials->materials,materials->material_count,
        materials->images,materials->image_count,&mesh),SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(sulfur_graphics_mesh_create(fixture->graphics,asset,&fixture->mesh),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *variants[7] = {0};
    for (uint32_t i = 0U; i < 7U; ++i) {
        const uint32_t entry = i + 1U;
        assert_int_equal(sulfur_graphics_mesh_create_material_variant(fixture->mesh,asset,&entry,1U,&variants[i]),
            SULFUR_STATUS_SUCCESS);
    }
    sulfur_mesh_material native = sulfur_mesh_material_default(SULFUR_SHADING_LAMBERT);
    native.ambient = (sulfur_vec3f){1,1,1};
    native.diffuse = (sulfur_vec3f){0};
    native.ambient_map.enabled = true;
    native.ambient_map.image = materials->materials[0].ambient_map.image;
    sulfur_mesh_asset native_mesh = *asset;
    native_mesh.materials = &native;
    native_mesh.material_count = 1U;
    sulfur_graphics_mesh *native_graphics;
    assert_int_equal(sulfur_graphics_mesh_create_with_shared_images(fixture->mesh,&native_mesh,&native_graphics),
        SULFUR_STATUS_SUCCESS);
    sulfur_mesh_destroy(mesh);
    sulfur_obj_destroy(library);
    sulfur_graphics_shadow_caster caster;
    size_t casters;
    assert_int_equal(sulfur_graphics_mesh_shadow_casters(fixture->mesh,sulfur_mat4f_identity(),
        (sulfur_graphics_depth_state){0},&caster,1U,&casters),SULFUR_STATUS_SUCCESS);
    assert_int_equal(casters,1U);
    assert_int_equal(caster.index_count,6U);

    sulfur_graphics_mesh_draw draw = draw_parameters();
    draw.depth.cull = SULFUR_GRAPHICS_CULL_NONE;
    sulfur_graphics_light light = {.type=SULFUR_GRAPHICS_LIGHT_AMBIENT,.color={1,1,1},.intensity=.6f,.enabled=true};
    draw.lights = &light;
    draw.light_count = 1;
    uint8_t pixels[WIDTH*HEIGHT*4];
    const size_t offset = 4U*((HEIGHT/2U)*WIDTH+WIDTH/2U);
    render(fixture,fixture->mesh,&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]),.6f*.21586f,.005f);
    assert_float_equal(linear_byte(pixels[offset+1U]),.6f,.005f);
    assert_int_equal(pixels[offset+2U],0U);
    uint8_t native_pixels[WIDTH*HEIGHT*4U];
    render(fixture,native_graphics,&draw,native_pixels);
    assert_memory_equal(pixels,native_pixels,sizeof(pixels));
    assert_int_equal(sulfur_graphics_mesh_destroy(native_graphics),SULFUR_STATUS_SUCCESS);


    draw.light_count = 0U;
    render(fixture,variants[0],&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]),.21404f*.21586f,.005f);
    assert_float_equal(linear_byte(pixels[offset+1U]),.21404f,.005f);

    light.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL;
    light.direction = (sulfur_vec3f){-.6f,0,-.8f};
    light.intensity = 1.f;
    draw.light_count = 1U;
    render(fixture,variants[1],&draw,pixels);
    const float shininess = linear_byte(pixels[offset+1U]);
    assert_true(shininess > .04f && shininess < .10f);
    assert_float_equal(linear_byte(pixels[offset]),shininess*.21586f,.005f);
    draw.disabled_maps = SULFUR_GRAPHICS_MESH_MAP_SURFACE;
    render(fixture,variants[1],&draw,pixels);
    assert_true(linear_byte(pixels[offset+1U]) < shininess*.2f);
    draw.disabled_maps = 0U;

    light.direction = (sulfur_vec3f){1,0,0};
    render(fixture,variants[2],&draw,pixels);
    assert_true(linear_byte(pixels[offset]) > .35f);
    draw.disabled_maps = SULFUR_GRAPHICS_MESH_MAP_NORMALS;
    render(fixture,variants[2],&draw,pixels);
    assert_int_equal(pixels[offset],0U);
    draw.disabled_maps = 0U;
    render(fixture,variants[3],&draw,pixels);
    assert_int_equal(pixels[offset],0U);
    light.direction = (sulfur_vec3f){-1,0,0};
    render(fixture,variants[3],&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]),.7071f,.015f);

    light.type = SULFUR_GRAPHICS_LIGHT_AMBIENT;
    render(fixture,variants[4],&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]), .96f * (1.f - .8f * (128.f / 255.f)), .006f);
    draw.disabled_maps = SULFUR_GRAPHICS_MESH_MAP_SURFACE;
    render(fixture,variants[4],&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]), .96f * (1.f - .8f), .006f);

    draw.light_count = 0u;
    draw.disabled_maps = 0U;
    render(fixture,variants[5],&draw,pixels);
    assert_float_equal(linear_byte(pixels[offset]),.21586f,.006f);
    assert_float_equal(linear_byte(pixels[offset+1U]),1.f,.006f);
    render(fixture,variants[6],&draw,pixels);
    assert_true(linear_byte(pixels[offset]) > .21586f);
    draw.disabled_maps = SULFUR_GRAPHICS_MESH_MAP_REFLECTION;
    render(fixture,variants[6],&draw,pixels);
    assert_int_equal(pixels[offset],0U);
    const sulfur_mat4f caster_model = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0,0,2.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){.55f,.55f,1.f}));
    assert_int_equal(sulfur_graphics_mesh_shadow_casters(variants[2],caster_model,
        (sulfur_graphics_depth_state){0},&caster,1U,&casters),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light spot = {.type=SULFUR_GRAPHICS_LIGHT_SPOT,.enabled=true,.color={1,1,1},.intensity=3,
        .position={0,0,2},.direction={0,0,-1},.inner_cone=.5f,.outer_cone=.6f,.range=5.f,
        .shadow_view_count=1U,.shadow_resolution=64U,.shadow_intensity=1.f,.shadow_depth_bias=.0003f};
    sulfur_graphics_shadow_view shadow = {0};
    assert_int_equal(sulfur_graphics_shadow_views(&spot,NULL,NULL,&shadow,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_pack(64U,64U,&shadow,1U),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_atlas_create(fixture->graphics,64U,64U,0U,&fixture->atlas),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shadow_render(fixture->atlas,&shadow,1U,&caster,1U),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lighting lit = {.lights=&spot,.light_count=1U,.shadow_views=&shadow,.shadow_view_count=1U};
    assert_int_equal(sulfur_graphics_target_get_texture(fixture->atlas,&lit.shadow_atlas),SULFUR_STATUS_SUCCESS);
    draw.lighting = &lit;
    draw.model = sulfur_transform_translation_f32((sulfur_vec3f){0,0,2});
    draw.projection = sulfur_mat4f_identity();
    draw.disabled_maps = SULFUR_GRAPHICS_MESH_MAP_NORMALS;
    draw.ignore_shadows = true;
    render(fixture,variants[2],&draw,pixels);
    assert_true(linear_byte(pixels[offset]) > .65f);
    draw.ignore_shadows = false;
    render(fixture,variants[2],&draw,pixels);
    assert_int_equal(pixels[offset],0U);
    for (unsigned i = 0U; i < 7U; ++i) assert_int_equal(sulfur_graphics_mesh_destroy(variants[i]),SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_texture_depth_culling_and_opacity, setup, teardown),
        cmocka_unit_test_setup_teardown(test_lighting_and_normal_transform, setup, teardown),
        cmocka_unit_test_setup_teardown(test_flat_and_smooth_shading, setup, teardown),
        cmocka_unit_test_setup_teardown(test_procedural_mesh_sections, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pbr_brdf_and_maps, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pbr_hdr_transparency, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pbr_fresnel_and_roughness, setup, teardown),
        cmocka_unit_test_setup_teardown(test_pbr_mesh_material, setup, teardown),
        cmocka_unit_test_setup_teardown(test_shared_builder_mtl_maps, setup, teardown),
        cmocka_unit_test_setup_teardown(test_shadow_views_and_cache, setup, teardown),
        cmocka_unit_test_setup_teardown(test_point_and_spot_shadows, setup, teardown),
        cmocka_unit_test_setup_teardown(test_shadow_cascade_blend, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
