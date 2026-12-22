#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include "graphics/graphics_internal.h"

#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>

#include <stdio.h>
#include <string.h>

enum { WIDTH = 65, HEIGHT = 48 };

typedef struct image_fixture {
    sulfur_graphics_context *graphics;
    sulfur_pane *pane;
    sulfur_graphics_geometry *quad;
    sulfur_graphics_texture *texture;
    sulfur_graphics_sprite_geometry *sprite;
} image_fixture;

static const sulfur_graphics_color white = {1, 1, 1, 1};

static int setup(void **state)
{
    static image_fixture fixture;
    fixture = (image_fixture){0};
    *state = &fixture;
    assert_int_equal(sulfur_graphics_context_create(&fixture.graphics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_pane_create_virtual(fixture.graphics, WIDTH, HEIGHT, &fixture.pane), SULFUR_STATUS_SUCCESS);
    const float vertices[] = {0,0, 1,0, 1,1, 0,1};
    const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_graphics_geometry_description quad = {.positions = vertices, .position_components = 2U, .vertex_count = 4U,
        .texcoords = vertices, .normals = normals, .indices = indices, .index_count = 6U};
    assert_int_equal(sulfur_graphics_geometry_create(fixture.graphics, &quad, &fixture.quad), SULFUR_STATUS_SUCCESS);
    return 0;
}

static int teardown(void **state)
{
    image_fixture *fixture = *state;
    sulfur_pane_destroy(fixture->pane);
    if (fixture->sprite != NULL) {
        assert_int_equal(sulfur_graphics_sprite_geometry_destroy(fixture->sprite), SULFUR_STATUS_SUCCESS);
    }
    if (fixture->texture != NULL) {
        assert_int_equal(sulfur_graphics_texture_destroy(fixture->texture), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_geometry_destroy(fixture->quad), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(fixture->graphics), SULFUR_STATUS_SUCCESS);
    return 0;
}

static const uint8_t *pixel(const uint8_t *pixels, unsigned x, unsigned y)
{
    return pixels + 4U * ((size_t)y * WIDTH + x);
}

static sulfur_graphics_target *begin(image_fixture *fixture, sulfur_graphics_color clear)
{
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_pane_frame_begin(fixture->pane, &target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, clear), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_mapping(target, sulfur_transform_scale_f32((sulfur_vec3f){WIDTH, HEIGHT, 1})),
        SULFUR_STATUS_SUCCESS);
    return target;
}

static void read_frame(image_fixture *fixture, sulfur_graphics_target *target, uint8_t *pixels)
{
    assert_int_equal(sulfur_pane_frame_end(fixture->pane), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, WIDTH * HEIGHT * 4U), SULFUR_STATUS_SUCCESS);
}

static void test_decoded_texture_sampling(void **state)
{
    image_fixture *fixture = *state;
    sulfur_image *image = NULL;
    const char mixed[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAYAAAAb4BS0AAAAEklEQVR4nGP4z8DQwPAfCIEIAB5zBH0WaUEaAAAAAElFTkSuQmCC";
    assert_int_equal(sulfur_image_decode_data_uri(mixed, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);

    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 1, 1});
    assert_int_equal(sulfur_graphics_set_clip(target, 6, 0, WIDTH - 6, HEIGHT), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[WIDTH * HEIGHT * 4U];
    read_frame(fixture, target, pixels);
    const uint8_t *blended = pixel(pixels, 10, 24);
    assert_in_range(blended[0], 186, 189);
    assert_int_equal(blended[1], 0);
    assert_in_range(blended[2], 186, 189);
    assert_int_equal(blended[3], 255);
    assert_memory_equal(pixel(pixels, 3, 24), ((const uint8_t[]){0,0,255,255}), 4);
    assert_memory_equal(pixel(pixels, 30, 24), ((const uint8_t[]){0,255,0,255}), 4);
    assert_memory_equal(pixel(pixels, 60, 24), ((const uint8_t[]){0,0,255,255}), 4);

    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    const sulfur_graphics_image_region subregion = {1, 0, 2, 1};
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, &subregion,
        SULFUR_GRAPHICS_FILTER_LINEAR, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, pixels);
    const uint8_t *edge = pixel(pixels, 32, 24);
    assert_int_equal(edge[0], 0);
    assert_in_range(edge[1], 186, 189);
    assert_int_equal(edge[2], 0);

    const char gamma[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAABGdBTUEAAYagMeiWXwAAAA1JREFUeJxjaHBg+A8AA8QBwEAwXbUAAAAASUVORK5CYII=";
    assert_int_equal(sulfur_image_decode_data_uri(gamma, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture, subregion, image), SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_graphics_image_region updated = {1, 0, 1, 1};
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture, updated, image), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){-1,-1,.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2,2,1}));
    assert_int_equal(sulfur_graphics_draw_spatial_textured(target, fixture->quad, fixture->texture, &updated,
        SULFUR_GRAPHICS_FILTER_LINEAR, white, model, identity, identity,
        (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, pixels);
    const uint8_t *normalized = pixel(pixels, 32, 24);
    assert_in_range(normalized[0], 187, 189);
    assert_in_range(normalized[1], 136, 138);
    assert_int_equal(normalized[2], 0);
    assert_int_equal(normalized[3], 255);
}

static void test_jpeg_texture_and_material(void **state)
{
    image_fixture *fixture = *state;
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_load_file("tests/unit/format/jpeg_fixtures/rgb_scans.jpg", NULL, &image),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);

    uint8_t pixels[WIDTH * HEIGHT * 4U];
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    const sulfur_graphics_image_region edge = {7, 0, 2, 1};
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, &edge,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, pixels);
    assert_memory_equal(pixel(pixels, 10, 24), ((const uint8_t[]){20,80,130,255}), 4U);
    assert_memory_equal(pixel(pixels, 54, 24), ((const uint8_t[]){45,105,155,255}), 4U);

    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, &edge,
        SULFUR_GRAPHICS_FILTER_LINEAR, (sulfur_graphics_color){1, 1, 1, .5f}), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, pixels);
    const uint8_t *blend = pixel(pixels, 32, 24);
    assert_in_range(blend[0], 21, 25);
    assert_in_range(blend[1], 65, 68);
    assert_in_range(blend[2], 102, 106);
    assert_int_equal(blend[3], 255);

    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    sulfur_graphics_material material;
    assert_int_equal(sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL), SULFUR_STATUS_SUCCESS);
    material.diffuse_map = (sulfur_graphics_material_map){fixture->texture, SULFUR_GRAPHICS_FILTER_NEAREST};
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true,
        .color = {1, 1, 1}, .direction = {0, 0, -1}, .intensity = 1.f};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){-1,-1,.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2,2,1}));
    assert_int_equal(sulfur_graphics_draw_spatial_material_lights(target, fixture->quad, &material, &light, 1U,
        model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, pixels);
    assert_memory_equal(pixel(pixels, 4, 4), ((const uint8_t[]){20,80,130,255}), 4U);
}

static void test_sprite_silhouette(void **state)
{
    image_fixture *fixture = *state;
    const char encoded[] = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAwAAAAKCAYAAACALL/6AAAANElEQVR4nGP4z8DAQAoGE3LxHxqA+D82TJaGrwEi/0EYQwOySfTVgNMPJGugWihhaCAFAwCWpbpjCKNK1QAAAABJRU5ErkJggg==";
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_data_uri(encoded, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_sprite_settings settings = {.alpha_threshold = 32, .max_error = .1f,
        .max_vertices = 512U, .edge_padding = .5f};
    uint32_t vertices;
    assert_int_equal(sulfur_graphics_sprite_geometry_create_from_image(fixture->graphics, image, &settings,
        &vertices, &fixture->sprite), SULFUR_STATUS_SUCCESS);
    assert_true(vertices >= 12U);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    sulfur_graphics_geometry *geometry;
    assert_int_equal(sulfur_graphics_sprite_geometry_get_geometry(fixture->sprite, &geometry), SULFUR_STATUS_SUCCESS);
    assert_non_null(geometry);
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 0});
    assert_int_equal(sulfur_graphics_set_mapping(target, sulfur_transform_scale_uniform_f32(4.f)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_textured(target, geometry, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[WIDTH * HEIGHT * 4U];
    read_frame(fixture, target, pixels);
    assert_int_equal(pixel(pixels, 18, 18)[3], 0);
    assert_int_equal(pixel(pixels, 34, 14)[3], 0);
    assert_memory_equal(pixel(pixels, 10, 18), ((const uint8_t[]){30,95,240,255}), 4);
    assert_memory_equal(pixel(pixels, 38, 14), ((const uint8_t[]){245,80,20,255}), 4);
    assert_in_range(pixel(pixels, 6, 18)[3], 126, 129);
}

static void test_ktx2_authored_bc_mips(void **state)
{
    image_fixture *fixture = *state;
    const char encoded[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKhAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAIAAAAAAAAAgAAAACwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAC4AAAAAAAA"
        "AAgAAAAAAAAACAAAAAAAAACwAAAAAAAAAAgAAAAAAAAACAAAAAAAAAAsAAAAAAAAAAIAKACAAQIAAwMAAAgAAAAAAAAAAAA/AAAAAAAAAAAA/////wAAAADgBwAAAAAAAAD4AAAAAAAA";
    sulfur_image *image;
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(encoded, NULL, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_information info;
    const void *bytes;
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_BC1_RGB);
    assert_int_equal(info.width, 2);
    assert_int_equal(info.height, 2);
    assert_int_equal(info.byte_count, 8);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_UNSUPPORTED);
    const sulfur_status status = sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        sulfur_image_destroy(image);
        puts("BC1 texture sampling is unavailable on this Vulkan device.");
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture,
        (sulfur_graphics_image_region){0, 0, 4, 4}, image), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);

    uint8_t rendered[WIDTH * HEIGHT * 4U];
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    assert_memory_equal(pixel(rendered, 32, 24), ((const uint8_t[]){255,0,0,255}), 4);
    assert_int_equal(sulfur_graphics_texture_copy_from_target(fixture->texture,
        (sulfur_graphics_image_region){0, 0, 4, 4}, target), SULFUR_STATUS_UNSUPPORTED);

    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    sulfur_graphics_material material;
    assert_int_equal(sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT), SULFUR_STATUS_SUCCESS);
    material.diffuse_map = (sulfur_graphics_material_map){fixture->texture, SULFUR_GRAPHICS_FILTER_NEAREST};
    material.diffuse_sampling.sampler = (sulfur_texture_sampler){.mipmapped = true, .lod_limits = true,
        .min_lod = 1, .max_lod = 1};
    material.opacity_map = material.diffuse_map;
    material.opacity_sampling = material.diffuse_sampling;
    material.opacity_channel = SULFUR_GRAPHICS_OPACITY_GREEN;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){-1,-1,.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2,2,1}));
    assert_int_equal(sulfur_graphics_draw_spatial_material_lights(target, fixture->quad, &material, NULL, 0,
        model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    assert_memory_equal(pixel(rendered, 32, 24), ((const uint8_t[]){0,255,0,255}), 4);
}

static void test_ktx2_compressed_mapping(void **state)
{
    image_fixture *fixture = *state;
    uint8_t ktx[216] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 132, [16] = 1, [20] = 5, [24] = 3, [36] = 1, [40] = 1,
        [48] = 104, [52] = 44, [56] = 148, [60] = 44,
        [80] = 192, [88] = 16, [96] = 16,
        [104] = 44, [112] = 2, [114] = 40, [116] = 128, 1, 2, [120] = 3, 3, [124] = 8,
        [134] = 63, [144] = 255, 255, 255, 255,
        [148] = 18, [172] = 16,
        [192] = 0x00, 0xf8, [200] = 0x1f, 0x00,
    };
    memcpy(ktx + 152, "KTXorientation\0ld", 18);
    memcpy(ktx + 176, "KTXswizzle\0b0r1", 16);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(ktx, 208, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_layout layout;
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_true(layout.flip_x);
    assert_int_equal(layout.swizzle[0], SULFUR_IMAGE_SWIZZLE_B);
    const sulfur_status status = sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture);
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        puts("Mapped BC1 texture sampling is unavailable on this Vulkan device.");
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);

    uint8_t rendered[WIDTH * HEIGHT * 4U];
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    assert_memory_equal(pixel(rendered, 4, 24), ((const uint8_t[]){255,0,0,255}), 4);
    assert_memory_equal(pixel(rendered, 15, 24), ((const uint8_t[]){0,0,255,255}), 4);
    assert_memory_equal(pixel(rendered, 60, 24), ((const uint8_t[]){0,0,255,255}), 4);

    assert_int_equal(sulfur_graphics_texture_destroy(fixture->texture), SULFUR_STATUS_SUCCESS);
    fixture->texture = NULL;
    ktx[167] = 'r';
    assert_int_equal(sulfur_image_decode_memory(ktx, 208, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    assert_memory_equal(pixel(rendered, 4, 24), ((const uint8_t[]){0,0,255,255}), 4);
    assert_memory_equal(pixel(rendered, 60, 24), ((const uint8_t[]){255,0,0,255}), 4);
}

static void test_ktx2_native_views(void **state)
{
    image_fixture *fixture = *state;
    uint8_t ktx[244] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 37, [16] = 1, [20] = 1, [24] = 1, [32] = 2, [36] = 6, [40] = 1,
        [48] = 104, [52] = 92, [80] = 196, [88] = 48, [96] = 48,
        [104] = 92, [112] = 2, [114] = 88, [116] = 1, 1, 1, [124] = 4,
        [134] = 7, [144] = 255, [148] = 8, [150] = 7, 1, [160] = 255,
        [164] = 16, [166] = 7, 2, [176] = 255, [180] = 24, [182] = 7, 31, [192] = 255,
    };
    const struct {
        uint8_t height, depth, layers, faces, bytes;
        VkImageViewType type;
    } cases[] = {
        {0, 0, 3, 1, 12, VK_IMAGE_VIEW_TYPE_1D_ARRAY},
        {1, 0, 1, 1, 4, VK_IMAGE_VIEW_TYPE_2D_ARRAY},
        {1, 0, 2, 6, 48, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY},
        {1, 3, 0, 1, 12, VK_IMAGE_VIEW_TYPE_3D},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        ktx[24] = cases[i].height;
        ktx[28] = cases[i].depth;
        ktx[32] = cases[i].layers;
        ktx[36] = cases[i].faces;
        ktx[88] = ktx[96] = cases[i].bytes;
        sulfur_image *image = NULL;
        assert_int_equal(sulfur_image_decode_memory(ktx, 196 + cases[i].bytes, 0, 0, &image), SULFUR_STATUS_SUCCESS);
        const sulfur_status status = sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture);
        sulfur_image_destroy(image);
        if (cases[i].type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY && status == SULFUR_STATUS_UNSUPPORTED) {
            continue;
        }
        assert_int_equal(status, SULFUR_STATUS_SUCCESS);
        VkImageViewType type;
        VkDescriptorImageInfo descriptor;
        assert_int_equal(sulfur_graphics_texture_get_native(fixture->texture, &type, &descriptor), SULFUR_STATUS_SUCCESS);
        assert_int_equal(type, cases[i].type);
        assert_true(descriptor.imageView != VK_NULL_HANDLE);
        sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
        assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_int_equal(sulfur_pane_frame_end(fixture->pane), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_texture_destroy(fixture->texture), SULFUR_STATUS_SUCCESS);
        fixture->texture = NULL;
    }
}

static void test_basis_native_views(void **state)
{
    image_fixture *fixture = *state;
    const char cube[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAABgAAAAIAAAACAAAAgAAAACwAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAADyAAAAAAAAADsAAAAAAAAAYAAAAAAAAACsAAAAAAAAAEYAAAAAAAAAYAAAAAAAAAAsAAAAAAAAAAIAKACmAQEAAwMAABAA"
        "AAAAAAAAAAB/AwAAAAAAAAAA/////yi1L/0gYO0BAMQCFwAA4j8AQAAXAADkPwCAABcAAOY/AMAAFwAA6D8AAAEAFwAA6j8AQOw/"
        "AIAGAKAgM7kB+QDCAeEE4AIotS/9IGCVAQCkAhcEAOA/IAAXCADgP0AAFwwA4D9gABcQAOA/gAAXFADgP6AAFxgA4D/AAAZUBwAG"
        "AQ==";
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(cube, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    assert_int_equal(fixture->texture->view_type, VK_IMAGE_VIEW_TYPE_CUBE);
    assert_int_equal(fixture->texture->mip_levels, 2);
    VkFormat expected = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat choices[] = {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK};
    sulfur_graphics_native native;
    assert_int_equal(sulfur_graphics_get_native(fixture->graphics, &native), SULFUR_STATUS_SUCCESS);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    for (size_t i = 0; i < sizeof(choices)/sizeof(*choices); ++i) {
        VkFormatProperties format;
        VkImageFormatProperties shape;
        vkGetPhysicalDeviceFormatProperties(native.physical_device, choices[i], &format);
        if ((format.optimalTilingFeatures & required) == required &&
            vkGetPhysicalDeviceImageFormatProperties(native.physical_device, choices[i], VK_IMAGE_TYPE_2D,
                VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &shape) == VK_SUCCESS &&
            shape.maxArrayLayers >= 6 && shape.maxMipLevels >= 2) {
            expected = choices[i];
            break;
        }
    }
    assert_int_equal(fixture->texture->upload_format, expected);
    assert_int_equal(fixture->texture->compressed_variant, expected != VK_FORMAT_R8G8B8A8_UNORM);
    sulfur_graphics_environment *environment = NULL;
    const sulfur_graphics_environment_source source = {.type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
        .texture = fixture->texture};
    const sulfur_graphics_environment_quality quality = {.face_size = 4, .diffuse_size = 2,
        .diffuse_samples = 16, .specular_samples = 16};
    assert_int_equal(sulfur_graphics_environment_create(fixture->graphics, &source, &quality, &environment),
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    settings.background_visible = true;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0,0,0,1});
    assert_int_equal(sulfur_graphics_draw_environment(target, environment, &settings, identity, identity,
        0, SULFUR_GRAPHICS_TONE_MAP_NONE), SULFUR_STATUS_SUCCESS);
    uint8_t rendered[WIDTH * HEIGHT * 4U];
    read_frame(fixture, target, rendered);
    const uint8_t *center = pixel(rendered, WIDTH / 2U, HEIGHT / 2U);
    assert_in_range(center[0], 217, 234);
    assert_in_range(center[2], 0, 8);
    assert_int_equal(sulfur_graphics_environment_destroy(environment), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(fixture->texture), SULFUR_STATUS_SUCCESS);
    fixture->texture = NULL;

    const uint8_t array[192] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [16] = 1, [20] = 4, [24] = 4, [32] = 2, [36] = 1, [40] = 1,
        [48] = 104, [52] = 44, [80] = 160, [88] = 32, [96] = 32,
        [104] = 44, [112] = 2, [114] = 40, [116] = 166,1,1, [120] = 3,3, [124] = 16,
        [134] = 127,3, [144] = 255,255,255,255,
        [160] = 0x17,0xe0,0x1f,0xe0,0x3f, [176] = 0x17,0,0xe0,0xff,0x3f,
    };
    assert_int_equal(sulfur_image_decode_memory(array, sizeof(array), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    assert_int_equal(fixture->texture->view_type, VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    assert_int_equal(fixture->texture->array_layers, 2);
    if (expected != VK_FORMAT_R8G8B8A8_UNORM) {
        assert_true(fixture->texture->compressed_variant);
    }
}

static void test_compressed_texture_regions(void **state)
{
    image_fixture *fixture = *state;
    uint8_t red_blocks[48] = {0};
    for (size_t i = 0; i < sizeof(red_blocks); i += 8) {
        red_blocks[i + 1] = 0xf8;
    }
    const sulfur_image_information base = {.width = 9, .height = 7, .stride = 24, .byte_count = sizeof(red_blocks),
        .pixel_format = SULFUR_IMAGE_BC1_RGB, .color_encoding = SULFUR_IMAGE_COLOR_SRGB};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&base, red_blocks, NULL, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_graphics_texture_create_from_image(fixture->graphics, image, &fixture->texture);
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        skip();
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);

    const uint8_t green_blocks[16] = {0xe0,0x07,0,0,0,0,0,0, 0xe0,0x07,0,0,0,0,0,0};
    sulfur_image_information tile = base;
    tile.width = 5;
    tile.height = 3;
    tile.stride = sizeof(green_blocks);
    tile.byte_count = sizeof(green_blocks);
    assert_int_equal(sulfur_image_create(&tile, green_blocks, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture,
        (sulfur_graphics_image_region){2, 4, 5, 3}, image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture,
        (sulfur_graphics_image_region){0, 4, 5, 3}, image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture,
        (sulfur_graphics_image_region){4, 0, 5, 3}, image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_texture_update_from_image(fixture->texture,
        (sulfur_graphics_image_region){4, 4, 5, 3}, image), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);

    uint8_t rendered[WIDTH * HEIGHT * 4U];
    sulfur_graphics_target *target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    assert_int_equal(sulfur_graphics_draw_textured(target, fixture->quad, fixture->texture, NULL,
        SULFUR_GRAPHICS_FILTER_NEAREST, white), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    assert_memory_equal(pixel(rendered, 53, 42), ((const uint8_t[]){0,255,0,255}), 4);
    assert_memory_equal(pixel(rendered, 17, 42), ((const uint8_t[]){255,0,0,255}), 4);
    assert_memory_equal(pixel(rendered, 53, 12), ((const uint8_t[]){255,0,0,255}), 4);

    target = begin(fixture, (sulfur_graphics_color){0, 0, 0, 1});
    sulfur_graphics_material material;
    assert_int_equal(sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT), SULFUR_STATUS_SUCCESS);
    material.diffuse_map = (sulfur_graphics_material_map){fixture->texture, SULFUR_GRAPHICS_FILTER_LINEAR};
    material.diffuse_sampling.sampler = (sulfur_texture_sampler){.mipmapped = true};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){-1,-1,.5f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2,2,1}));
    assert_int_equal(sulfur_graphics_draw_spatial_material_lights(target, fixture->quad, &material, NULL, 0,
        model, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    read_frame(fixture, target, rendered);
    const uint8_t *edge = pixel(rendered, 28, 42);
    assert_in_range(edge[0], 145, 228);
    assert_in_range(edge[1], 145, 228);
    assert_int_equal(edge[2], 0);
    assert_int_equal(edge[3], 255);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_decoded_texture_sampling, setup, teardown),
        cmocka_unit_test_setup_teardown(test_jpeg_texture_and_material, setup, teardown),
        cmocka_unit_test_setup_teardown(test_sprite_silhouette, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ktx2_authored_bc_mips, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ktx2_compressed_mapping, setup, teardown),
        cmocka_unit_test_setup_teardown(test_ktx2_native_views, setup, teardown),
        cmocka_unit_test_setup_teardown(test_basis_native_views, setup, teardown),
        cmocka_unit_test_setup_teardown(test_compressed_texture_regions, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
