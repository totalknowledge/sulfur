#include <sulfur/format/obj.h>
#include <sulfur/graphics_mesh.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <stdint.h>
#include <string.h>

enum { WIDTH = 96, HEIGHT = 96 };

typedef struct graphics_fixture {
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *target;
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
    sulfur_obj_config config;
    sulfur_obj_config_default(&config);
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

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_texture_depth_culling_and_opacity, setup, teardown),
        cmocka_unit_test_setup_teardown(test_lighting_and_normal_transform, setup, teardown),
        cmocka_unit_test_setup_teardown(test_flat_and_smooth_shading, setup, teardown),
        cmocka_unit_test_setup_teardown(test_procedural_mesh_sections, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
