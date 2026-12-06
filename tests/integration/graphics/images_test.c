#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/images.h"

#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cmocka.h>

static void card_inner_bounds(size_t index, float gap_x, float pad_x,
    uint32_t *x0, uint32_t *y0, uint32_t *x1, uint32_t *y1)
{
    const float top = (float)IMAGES_HEADER_HEIGHT;
    const float avail_w = (float)IMAGES_DEFAULT_WIDTH - 40.f;
    const float avail_h = (float)IMAGES_DEFAULT_HEIGHT - top - 16.f;
    const float card_w = (avail_w - 2.f * gap_x) / 3.f;
    const float card_h = (avail_h - 20.f) / 3.f;
    const float x = 20.f + (float)(index % 3U) * (card_w + gap_x) + pad_x;
    const float y = top + (float)(index / 3U) * (card_h + 10.f) + 32.f;
    const float w = card_w - 2.f * pad_x;
    const float h = card_h - 42.f;
    *x0 = (uint32_t)(x + 0.5f);
    *y0 = (uint32_t)(y + 0.5f);
    *x1 = (uint32_t)(x + w);
    *y1 = (uint32_t)(y + h);
}

static const uint8_t *pixel_at(const uint8_t *rgba, uint32_t x, uint32_t y)
{
    return rgba + 4U * ((size_t)y * (size_t)IMAGES_DEFAULT_WIDTH + (size_t)x);
}

static void dispatch_all(images_gallery *gallery)
{
    size_t pending = 0U;
    do {
        assert_int_equal(sulfur_event_loop_dispatch(gallery->loop, 0U, NULL),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(gallery->pending_status, SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_event_pending(gallery->events, &pending, NULL),
            SULFUR_STATUS_SUCCESS);
    } while (pending != 0U);
}

static uint8_t *read_offscreen(const images_gallery *gallery)
{
    const size_t bytes = (size_t)IMAGES_DEFAULT_WIDTH * (size_t)IMAGES_DEFAULT_HEIGHT * 4U;
    uint8_t *pixels = malloc(bytes);
    assert_non_null(pixels);
    assert_int_equal(sulfur_graphics_target_read_rgba8(gallery->offscreen, pixels, bytes),
        SULFUR_STATUS_SUCCESS);
    return pixels;
}

static size_t count_distinct_from_card_bg(const uint8_t *pixels,
    uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    const uint8_t *bg = pixel_at(pixels, x0 + 1U, y0 - 4U);
    size_t count = 0U;
    for (uint32_t y = y0; y < y1; y += 2U) {
        for (uint32_t x = x0; x < x1; x += 2U) {
            const uint8_t *p = pixel_at(pixels, x, y);
            if (abs((int)p[0] - (int)bg[0]) > 6 ||
                abs((int)p[1] - (int)bg[1]) > 6 ||
                abs((int)p[2] - (int)bg[2]) > 6) {
                ++count;
            }
        }
    }
    return count;
}

static int run_binary(char *const argv[], bool clear_wayland)
{
    pid_t pid = fork();
    assert_true(pid >= 0);
    if (pid == 0) {
        if (clear_wayland) {
            (void)setenv("WAYLAND_DISPLAY", "/nonexistent/sulfur-wayland.sock", 1);
            (void)unsetenv("WAYLAND_SOCKET");
            (void)unsetenv("DISPLAY");
        }
        execv(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        assert_int_equal(errno, EINTR);
    }
    assert_true(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void test_cli_options_and_no_silent_fallback(void **state)
{
    (void)state;
    char binary[4096];
    images_resolve_bundled_asset("examples/graphics/images", binary, sizeof(binary));
    assert_int_equal(access(binary, X_OK), 0);

    char *help_args[] = {binary, "--help", NULL};
    assert_int_equal(run_binary(help_args, true), 0);

    char *list_args[] = {binary, "--list", NULL};
    assert_int_equal(run_binary(list_args, true), 0);

    char *bad_demo[] = {binary, "--demo", "nonexistent", "--headless", NULL};
    assert_int_equal(run_binary(bad_demo, true), 2);

    char *bad_frames[] = {binary, "--headless", "--frames", "0", NULL};
    assert_int_equal(run_binary(bad_frames, true), 2);

    char *conflict[] = {binary, "--window", "--headless", NULL};
    assert_int_equal(run_binary(conflict, true), 2);

    char *no_wayland[] = {binary, "--frames", "1", NULL};
    assert_int_not_equal(run_binary(no_wayland, true), 0);

    static const char *const demos[] = {"png", "jpeg", "svg", "webp"};
    for (size_t i = 0U; i < sizeof(demos) / sizeof(*demos); ++i) {
        char *headless_demo[] = {
            binary, "--demo", (char *)demos[i], "--headless", "--frames", "2", NULL,
        };
        assert_int_equal(run_binary(headless_demo, true), 0);
    }
}

static void test_png_transparency_and_sprites(void **state)
{
    (void)state;
    const images_options opts = {
        .initial_demo = IMAGES_DEMO_PNG,
        .demo_specified = true,
        .headless = true,
        .max_frames = 1U,
    };
    images_gallery gallery;
    assert_int_equal(images_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
    assert_true(gallery.png.active);
    assert_true(gallery.png.has_png_info);
    assert_true(gallery.png.png.alpha_channel || gallery.png.png.transparency_chunk);

    uint32_t coarse_tris = 0U;
    uint32_t fine_tris = 0U;
    for (size_t i = 0U; i < IMAGES_PNG_SPRITES; ++i) {
        assert_non_null(gallery.png.sprites[i]);
        sulfur_graphics_sprite_mesh_view mesh = {0};
        assert_int_equal(sulfur_graphics_sprite_geometry_get_mesh(gallery.png.sprites[i], &mesh),
            SULFUR_STATUS_SUCCESS);
        assert_true(mesh.vertex_count >= 3U);
        assert_true(mesh.index_count >= 3U);
        if (i == 0U) {
            coarse_tris = mesh.index_count / 3U;
        }
        if (i == IMAGES_PNG_SPRITES - 1U) {
            fine_tris = mesh.index_count / 3U;
        }
    }
    assert_true(fine_tris >= coarse_tris);

    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *without_edges = read_offscreen(&gallery);

    uint32_t cx0, cy0, cx1, cy1;
    card_inner_bounds(4U, 14.f, 12.f, &cx0, &cy0, &cx1, &cy1);
    size_t neutral_tiles = 0U;
    size_t colored_pixels = 0U;
    for (uint32_t y = cy0 + 2U; y < cy1 - 2U; y += 2U) {
        for (uint32_t x = cx0 + 2U; x < cx1 - 2U; x += 2U) {
            const uint8_t *p = pixel_at(without_edges, x, y);
            const int spread = abs((int)p[0] - (int)p[1]) + abs((int)p[1] - (int)p[2]);
            if (spread <= 3 && p[0] >= 150U && p[0] <= 215U) {
                ++neutral_tiles;
            } else if (spread > 20) {
                ++colored_pixels;
            }
        }
    }
    assert_true(neutral_tiles > 20U);
    assert_true(colored_pixels > 20U);

    assert_int_equal(sulfur_ui_checkbox_toggle(gallery.edges_checkbox), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_true(gallery.view.edges);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *with_edges = read_offscreen(&gallery);

    uint32_t sx0, sy0, sx1, sy1;
    card_inner_bounds(8U, 14.f, 12.f, &sx0, &sy0, &sx1, &sy1);
    size_t edge_diffs = 0U;
    for (uint32_t y = sy0; y < sy1; ++y) {
        for (uint32_t x = sx0; x < sx1; ++x) {
            if (memcmp(pixel_at(without_edges, x, y), pixel_at(with_edges, x, y), 3U) != 0) {
                ++edge_diffs;
            }
        }
    }
    assert_true(edge_diffs > 50U);

    free(without_edges);
    free(with_edges);
    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_jpeg_variants_and_grayscale(void **state)
{
    (void)state;
    const images_options opts = {
        .initial_demo = IMAGES_DEMO_JPEG,
        .demo_specified = true,
        .headless = true,
        .max_frames = 1U,
    };
    images_gallery gallery;
    assert_int_equal(images_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
    assert_true(gallery.jpeg.active);
    assert_true(gallery.jpeg.bundled);
    assert_true(gallery.jpeg.samples[0].has_jpeg_info);
    assert_false(gallery.jpeg.samples[0].jpeg.progressive);
    assert_true(gallery.jpeg.samples[1].has_jpeg_info);
    assert_true(gallery.jpeg.samples[1].jpeg.progressive);
    assert_true(gallery.jpeg.samples[1].jpeg.scans > 1U);
    assert_true(gallery.jpeg.samples[2].has_jpeg_info);
    assert_int_equal(gallery.jpeg.samples[2].jpeg.color, SULFUR_IMAGE_JPEG_GRAYSCALE);
    assert_int_equal(gallery.jpeg.samples[2].jpeg.component_count, 1U);

    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *pixels = read_offscreen(&gallery);

    for (size_t card = 0U; card < 9U; ++card) {
        uint32_t x0, y0, x1, y1;
        card_inner_bounds(card, 12.f, 10.f, &x0, &y0, &x1, &y1);
        assert_true(count_distinct_from_card_bg(pixels, x0, y0, x1, y1) > 80U);
    }

    uint32_t gx0, gy0, gx1, gy1;
    card_inner_bounds(4U, 12.f, 10.f, &gx0, &gy0, &gx1, &gy1);
    const uint32_t mid_x = (gx0 + gx1) / 2U;
    const uint8_t *card_bg = pixel_at(pixels, gx0 + 1U, gy0 - 4U);
    size_t pure_gray = 0U;
    size_t tinted_green = 0U;
    for (uint32_t y = gy0 + 8U; y < gy1 - 8U; y += 2U) {
        for (uint32_t x = gx0 + 6U; x < mid_x - 6U; x += 2U) {
            const uint8_t *p = pixel_at(pixels, x, y);
            if (abs((int)p[0] - (int)card_bg[0]) > 12 || abs((int)p[2] - (int)card_bg[2]) > 12) {
                assert_in_range(abs((int)p[0] - (int)p[1]), 0, 2);
                assert_in_range(abs((int)p[1] - (int)p[2]), 0, 2);
                ++pure_gray;
            }
        }
        for (uint32_t x = mid_x + 6U; x < gx1 - 6U; x += 2U) {
            const uint8_t *p = pixel_at(pixels, x, y);
            if ((int)p[1] > (int)p[2] + 20) {
                ++tinted_green;
            }
        }
    }
    assert_true(pure_gray > 40U);
    assert_true(tinted_green > 40U);

    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *next = read_offscreen(&gallery);
    for (size_t card = 0; card < 9; ++card) {
        uint32_t x0, y0, x1, y1;
        card_inner_bounds(card, 12.f, 10.f, &x0, &y0, &x1, &y1);
        assert_true(count_distinct_from_card_bg(next, x0, y0, x1, y1) > 80);
        if (card != 7) {
            for (uint32_t y = y0; y < y1; ++y)
                assert_memory_equal(pixel_at(pixels, x0, y), pixel_at(next, x0, y), (x1 - x0) * 4);
        }
    }
    free(next);

    free(pixels);
    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_svg_scaling_stylesheets_and_sprites(void **state)
{
    (void)state;
    const images_options opts = {
        .initial_demo = IMAGES_DEMO_SVG,
        .demo_specified = true,
        .headless = true,
        .max_frames = 1U,
    };
    images_gallery gallery;
    assert_int_equal(images_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
    assert_true(gallery.svg.active);
    assert_true(gallery.svg.scale_widths[0] < gallery.svg.scale_widths[1]);
    assert_true(gallery.svg.scale_widths[1] < gallery.svg.scale_widths[2]);

    for (size_t i = 0U; i < IMAGES_SVG_SPRITES; ++i) {
        assert_non_null(gallery.svg.sprites[i]);
        sulfur_graphics_sprite_mesh_view mesh = {0};
        assert_int_equal(sulfur_graphics_sprite_geometry_get_mesh(gallery.svg.sprites[i], &mesh),
            SULFUR_STATUS_SUCCESS);
        assert_true(mesh.index_count >= 18U);
    }

    const uint32_t base_tex_w = gallery.svg.artwork_width;
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *themed_pixels = read_offscreen(&gallery);

    uint32_t tx0, ty0, tx1, ty1;
    card_inner_bounds(3U, 14.f, 12.f, &tx0, &ty0, &tx1, &ty1);
    size_t teal_count = 0U;
    for (uint32_t y = ty0 + 8U; y < ty1 - 20U; y += 2U) {
        for (uint32_t x = tx0 + 8U; x < tx1 - 8U; x += 2U) {
            const uint8_t *p = pixel_at(themed_pixels, x, y);
            if ((int)p[1] > (int)p[0] + 40 && (int)p[2] > (int)p[0] + 20) {
                ++teal_count;
            }
        }
    }
    assert_true(teal_count > 40U);

    assert_int_equal(sulfur_ui_checkbox_toggle(gallery.theme_checkbox), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_slider_set_value(gallery.scale_slider, 1.5, true),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_activate(gallery.filter_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);

    assert_false(gallery.view.svg_stylesheet);
    assert_int_equal(gallery.view.filter, SULFUR_GRAPHICS_FILTER_NEAREST);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_true(gallery.svg.artwork_width > base_tex_w);

    uint8_t *authored_pixels = read_offscreen(&gallery);
    size_t amber_count = 0U;
    for (uint32_t y = ty0 + 8U; y < ty1 - 20U; y += 2U) {
        for (uint32_t x = tx0 + 8U; x < tx1 - 8U; x += 2U) {
            const uint8_t *p = pixel_at(authored_pixels, x, y);
            if ((int)p[0] > (int)p[2] + 80 && (int)p[1] > 120) {
                ++amber_count;
            }
        }
    }
    assert_true(amber_count > 40U);

    free(themed_pixels);
    free(authored_pixels);
    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_gallery_navigation_and_switch_cleanup(void **state)
{
    (void)state;
    const images_options opts = {
        .initial_demo = IMAGES_DEMO_PNG,
        .headless = true,
        .max_frames = 1U,
    };
    images_gallery gallery;
    assert_int_equal(images_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
    assert_int_equal(gallery.selected, IMAGES_DEMO_PNG);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, IMAGES_DEMO_JPEG);
    assert_false(gallery.png.active);
    assert_true(gallery.jpeg.active);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, IMAGES_DEMO_SVG);
    assert_false(gallery.jpeg.active);
    assert_true(gallery.svg.active);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, IMAGES_DEMO_WEBP);
    assert_true(gallery.png.active);
    assert_false(gallery.svg.active);
    assert_string_equal(gallery.png.format_label, "WebP");
    assert_non_null(gallery.png.sprites[0]);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint8_t *webp = read_offscreen(&gallery);
    uint32_t x0, y0, x1, y1;
    card_inner_bounds(4U, 14.f, 12.f, &x0, &y0, &x1, &y1);
    size_t orange = 0U, checker = 0U;
    for (uint32_t y = y0; y < y1; y += 2U) {
        for (uint32_t x = x0; x < x1; x += 2U) {
            const uint8_t *pixel = pixel_at(webp, x, y);
            orange += (int)pixel[0] > (int)pixel[2] + 60 && pixel[1] > 90;
            checker += pixel[0] == pixel[1] && pixel[0] == pixel[2] && pixel[0] > 150;
        }
    }
    assert_true(orange > 20U && checker > 20U);
    free(webp);

    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, IMAGES_DEMO_PNG);
    assert_true(gallery.png.active);
    assert_false(gallery.svg.active);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_ui_button_activate(gallery.prev_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, IMAGES_DEMO_WEBP);
    assert_true(gallery.png.active);
    assert_int_equal(gallery.switch_count, 5U);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_external_image_files(void **state)
{
    (void)state;
    char binary[4096];
    images_resolve_bundled_asset("examples/graphics/images", binary, sizeof(binary));

    static const struct {
        const char *asset;
        images_demo_kind expected_demo;
        const char *expected_format;
    } cases[] = {
        {"examples/graphics/png_sample.png", IMAGES_DEMO_PNG, "PNG"},
        {"examples/graphics/jpeg_baseline.jpg", IMAGES_DEMO_JPEG, "JPEG"},
        {"examples/graphics/jpeg_progressive.jpeg", IMAGES_DEMO_JPEG, "JPEG"},
        {"examples/graphics/jpeg_grayscale.jpg", IMAGES_DEMO_JPEG, "JPEG"},
        {"examples/format/sample.svg", IMAGES_DEMO_SVG, "SVG"},
        {"examples/graphics/webp_sample.webp", IMAGES_DEMO_WEBP, "WebP"},
    };

    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char path[4096];
        images_resolve_bundled_asset(cases[i].asset, path, sizeof(path));

        const images_options opts = {
            .external_path = path,
            .headless = true,
            .max_frames = 1U,
        };
        images_gallery gallery;
        assert_int_equal(images_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
        assert_true(gallery.external.loaded);
        assert_int_equal(gallery.selected, cases[i].expected_demo);
        assert_string_equal(gallery.external.format_name, cases[i].expected_format);
        assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
        assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);

        char *cli[] = {binary, path, "--headless", NULL};
        assert_int_equal(run_binary(cli, true), 0);
    }

    const char *tmpdir = getenv("TEST_TMPDIR");
    if (tmpdir == NULL || tmpdir[0] == '\0') {
        tmpdir = "/tmp";
    }
    char ppm_path[4096];
    snprintf(ppm_path, sizeof(ppm_path), "%s/images_external_test.ppm", tmpdir);
    FILE *ppm = fopen(ppm_path, "wb");
    assert_non_null(ppm);
    static const uint8_t ppm_bytes[] = {
        'P', '6', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n',
        255U, 40U, 40U,   40U, 255U, 40U,
        40U, 40U, 255U,   255U, 220U, 40U,
    };
    assert_int_equal(fwrite(ppm_bytes, 1U, sizeof(ppm_bytes), ppm), sizeof(ppm_bytes));
    assert_int_equal(fclose(ppm), 0);

    const images_options ppm_opts = {
        .external_path = ppm_path,
        .headless = true,
        .max_frames = 1U,
    };
    images_gallery ppm_gallery;
    assert_int_equal(images_gallery_init(&ppm_gallery, &ppm_opts, stderr), SULFUR_STATUS_SUCCESS);
    assert_int_equal(ppm_gallery.selected, IMAGES_DEMO_PNG);
    assert_string_equal(ppm_gallery.external.format_name, "PPM");
    assert_int_equal(images_gallery_render_frame(&ppm_gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(images_gallery_destroy(&ppm_gallery), SULFUR_STATUS_SUCCESS);
    (void)unlink(ppm_path);
}

static void test_native_window_if_available(void **state)
{
    (void)state;
    const char *test_compositor = getenv("SULFUR_TEST_WAYLAND_DISPLAY");
    if (test_compositor != NULL && test_compositor[0] != '\0') {
        assert_int_equal(setenv("WAYLAND_DISPLAY", test_compositor, 1), 0);
    }

    const images_options opts = {
        .initial_demo = IMAGES_DEMO_PNG,
        .headless = false,
        .max_frames = 3U,
    };
    images_gallery gallery;
    const sulfur_status init_status = images_gallery_init(&gallery, &opts, NULL);
    if (init_status == SULFUR_STATUS_UNSUPPORTED) {
        return;
    }
    assert_int_equal(init_status, SULFUR_STATUS_SUCCESS);
    assert_non_null(gallery.window);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_window_request_close(gallery.window), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_window_should_close(gallery.window));
    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_animated_webp_texture(void **state)
{
    (void)state;
    const char uri[] = "data:image/webp;base64,"
        "UklGRrQAAABXRUJQVlA4WAoAAAASAAAAAwAAAQAAQU5JTQYAAAAAAAAAAgBBTk1GKAAAAAAAAAAAAAEAAAEAACgAAAJWUDhMDwAA"
        "AC8BQAAABxD9j/4HIqL/AQBBTk1GKAAAAAAAAAAAAAEAAAEAAFoAAAFWUDhMDwAAAC8BQAAQBxDR/wIGIqL/AQBBTk1GKAAAAAEA"
        "AAAAAAEAAAEAAAAAAAJWUDhMDwAAAC8BQAAAB9D/iP4HIqL/AQA=";
    const images_options options = {.initial_demo = IMAGES_DEMO_WEBP, .headless = true, .max_frames = 1U};
    images_gallery gallery;
    assert_int_equal(images_gallery_init(&gallery, &options, stderr), SULFUR_STATUS_SUCCESS);
    gallery.external = (images_external_asset){
        .preferred_demo = IMAGES_DEMO_WEBP, .format_name = "WebP",
        .display_name = "Animated WebP", .loaded = true,
    };
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uri, NULL, &image),
        SULFUR_STATUS_SUCCESS);
    gallery.external.image = image;
    assert_int_equal(images_gallery_select(&gallery, IMAGES_DEMO_WEBP), SULFUR_STATUS_SUCCESS);
    assert_non_null(gallery.png.animation);
    const sulfur_graphics_texture *texture = gallery.png.texture;
    VkImageViewType view_type;
    VkDescriptorImageInfo before, after;
    assert_int_equal(sulfur_graphics_texture_get_native(texture, &view_type, &before), SULFUR_STATUS_SUCCESS);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    uint32_t x0, y0, x1, y1;
    card_inner_bounds(8U, 14.f, 12.f, &x0, &y0, &x1, &y1);
    const uint32_t middle_y = (y0 + y1) / 2U;
    const uint32_t left = x0 + (x1 - x0) / 4U, right = x1 - (x1 - x0) / 4U;
    uint8_t *pixels = read_offscreen(&gallery);
    const uint8_t *pixel = pixel_at(pixels, left, middle_y);
    assert_true(pixel[0] > 230 && pixel[1] < 20 && pixel[2] < 20);
    free(pixels);

    assert_int_equal(images_png_sync(&gallery.png, 50000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(gallery.png.frame_index, 1);
    pixels = read_offscreen(&gallery);
    pixel = pixel_at(pixels, left, middle_y);
    assert_true(pixel[0] > 100 && pixel[1] < 20 && pixel[2] > 100);
    free(pixels);

    assert_int_equal(images_png_sync(&gallery.png, 280000000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(images_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(gallery.png.frame_index, 2);
    pixels = read_offscreen(&gallery);
    pixel = pixel_at(pixels, right, middle_y);
    assert_true(pixel[0] < 20 && pixel[1] > 230 && pixel[2] < 20);
    free(pixels);
    assert_ptr_equal(gallery.png.texture, texture);
    assert_int_equal(sulfur_graphics_texture_get_native(texture, &view_type, &after), SULFUR_STATUS_SUCCESS);
    assert_true(before.imageView == after.imageView);
    assert_int_equal(images_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_cli_options_and_no_silent_fallback),
        cmocka_unit_test(test_png_transparency_and_sprites),
        cmocka_unit_test(test_jpeg_variants_and_grayscale),
        cmocka_unit_test(test_svg_scaling_stylesheets_and_sprites),
        cmocka_unit_test(test_gallery_navigation_and_switch_cleanup),
        cmocka_unit_test(test_external_image_files),
        cmocka_unit_test(test_animated_webp_texture),
        cmocka_unit_test(test_native_window_if_available),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
