#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"
#include "examples/graphics/showcase.h"
#include "examples/window/managed_vert_spirv.h"
#include "examples/window/managed_frag_spirv.h"
#include "examples/window/vulkan_interop_frag_spirv.h"

#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/format/image.h>
#include <sulfur/graphics_scene.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

#include "tests/support/posix.h"

static void resolve_test_binary(char *out, size_t capacity)
{
    static const char rel[] = "examples/graphics/geometry" EXECUTABLE;
    if (access(rel, X_OK) == 0) {
        snprintf(out, capacity, "%s", rel);
        return;
    }
    const char *srcdir = getenv("TEST_SRCDIR");
    if (srcdir != NULL && srcdir[0] != '\0') {
        snprintf(out, capacity, "%s/_main/%s", srcdir, rel);
        if (access(out, X_OK) == 0) {
            return;
        }
    }
    const char *runfiles = getenv("RUNFILES_DIR");
    if (runfiles != NULL && runfiles[0] != '\0') {
        snprintf(out, capacity, "%s/_main/%s", runfiles, rel);
        if (access(out, X_OK) == 0) {
            return;
        }
    }
    snprintf(out, capacity, "%s", rel);
}

static void dispatch_all(geom_gallery *gallery)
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

static uint8_t *read_offscreen(const geom_gallery *gallery)
{
    const size_t bytes = (size_t)GEOM_DEFAULT_WIDTH * (size_t)GEOM_DEFAULT_HEIGHT * 4U;
    uint8_t *pixels = malloc(bytes);
    assert_non_null(pixels);
    assert_int_equal(sulfur_graphics_target_read_rgba8(gallery->offscreen, pixels, bytes),
        SULFUR_STATUS_SUCCESS);
    return pixels;
}

static size_t count_content_pixels(const uint8_t *pixels)
{
    const size_t total = (size_t)GEOM_DEFAULT_WIDTH * (size_t)GEOM_DEFAULT_HEIGHT * 4U;
    const size_t start = (size_t)GEOM_DEFAULT_WIDTH * ((size_t)GEOM_HEADER_HEIGHT + 6U) * 4U;
    const uint8_t *ref = pixels + ((size_t)GEOM_DEFAULT_WIDTH * ((size_t)GEOM_DEFAULT_HEIGHT - 2U)) * 4U;
    size_t non_bg = 0U;
    for (size_t i = start; i < total; i += 8U) {
        if (abs((int)pixels[i] - (int)ref[0]) > 4 ||
            abs((int)pixels[i + 1U] - (int)ref[1]) > 4 ||
            abs((int)pixels[i + 2U] - (int)ref[2]) > 4) {
            ++non_bg;
        }
    }
    return non_bg;
}

static size_t count_pixel_diffs(const uint8_t *a, const uint8_t *b)
{
    const size_t total = (size_t)GEOM_DEFAULT_WIDTH * (size_t)GEOM_DEFAULT_HEIGHT * 4U;
    const size_t start = (size_t)GEOM_DEFAULT_WIDTH * ((size_t)GEOM_HEADER_HEIGHT + 6U) * 4U;
    size_t diffs = 0U;
    for (size_t i = start; i < total; i += 4U) {
        if (memcmp(a + i, b + i, 3U) != 0) {
            ++diffs;
        }
    }
    return diffs;
}

static void test_cli_and_no_silent_fallback(void **state)
{
    (void)state;
    char binary[4096];
    resolve_test_binary(binary, sizeof(binary));
    assert_int_equal(access(binary, X_OK), 0);

    char *help_args[] = {binary, "--help", NULL};
    assert_int_equal(run_binary(help_args, true), 0);

    char *list_args[] = {binary, "--list", NULL};
    assert_int_equal(run_binary(list_args, true), 0);

    char *bad_demo[] = {binary, "--demo", "unknown-demo", "--headless", NULL};
    assert_int_equal(run_binary(bad_demo, true), 2);

    char *bad_frames[] = {binary, "--headless", "--frames", "0", NULL};
    assert_int_equal(run_binary(bad_frames, true), 2);

    char *conflict[] = {binary, "--window", "--headless", NULL};
    assert_int_equal(run_binary(conflict, true), 2);

    char *no_wayland[] = {binary, "--frames", "1", NULL};
#ifdef _WIN32
    assert_int_equal(run_binary(no_wayland, true), 0);
#else
    assert_int_not_equal(run_binary(no_wayland, true), 0);
#endif

    char *trad_shortcut[] = {binary, "--traditional", "--headless", "--frames", "1", NULL};
    assert_int_equal(run_binary(trad_shortcut, true), 0);

    char *scene_shortcut[] = {binary, "--scene", "--headless", "--frames", "3", NULL};
    assert_int_equal(run_binary(scene_shortcut, true), 0);

    const char *tmpdir = getenv("TEST_TMPDIR");
    if (tmpdir == NULL || tmpdir[0] == '\0') {
        tmpdir = "/tmp";
    }
    char hdr_path[4096];
    snprintf(hdr_path, sizeof(hdr_path), "%s/test_env_pano.hdr", tmpdir);
    FILE *hdr = fopen(hdr_path, "wb");
    assert_non_null(hdr);
    static const char header[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n";
    unsigned char rgbe[sizeof(header) - 1U + 4U * 8U];
    memcpy(rgbe, header, sizeof(header) - 1U);
    for (unsigned i = 0U; i < 8U; ++i) {
        unsigned char *p = rgbe + sizeof(header) - 1U + 4U * i;
        p[0] = (unsigned char)(110U + 12U * i);
        p[1] = 140U;
        p[2] = 210U;
        p[3] = 128U;
    }
    assert_int_equal(fwrite(rgbe, 1U, sizeof(rgbe), hdr), sizeof(rgbe));
    assert_int_equal(fclose(hdr), 0);

    char *pano_args[] = {binary, "--panorama", hdr_path, "--headless", "--frames", "1", NULL};
    assert_int_equal(run_binary(pano_args, true), 0);
    (void)unlink(hdr_path);
}

static void test_all_nine_demonstrations_and_controls(void **state)
{
    (void)state;
    size_t count = 0U;
    const geom_demo_entry *entries = geom_manifest(&count);
    assert_int_equal(count, GEOM_DEMO_COUNT);

    for (size_t i = 0U; i < count; ++i) {
        const geom_cli_options opts = {
            .initial_demo = entries[i].id,
            .demo_specified = true,
            .headless = true,
            .max_frames = 1U,
        };
        geom_gallery gallery;
        assert_int_equal(geom_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);
        assert_int_equal(gallery.selected, entries[i].id);

        sulfur_ui_accessibility acc_b = {0};
        assert_int_equal(sulfur_ui_control_get_accessibility(
            sulfur_ui_button_control(gallery.option_b_button), &acc_b), SULFUR_STATUS_SUCCESS);
        if (entries[i].id == GEOM_DEMO_PRIMITIVES || entries[i].id == GEOM_DEMO_NORMALS ||
            entries[i].id == GEOM_DEMO_MATERIALS_TRADITIONAL) {
            assert_false(acc_b.visible);
        } else {
            assert_true(acc_b.visible);
        }

        assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
        uint8_t *before = read_offscreen(&gallery);
        assert_true(count_content_pixels(before) > 600U);

        gallery.paused = true;
        assert_int_equal(sulfur_ui_button_activate(gallery.option_a_button),
            SULFUR_STATUS_SUCCESS);
        dispatch_all(&gallery);
        assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
        uint8_t *after = read_offscreen(&gallery);
        assert_true(count_pixel_diffs(before, after) > 50U);

        free(before);
        free(after);
        assert_int_equal(geom_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
    }
}

static void test_navigation_resource_reuse_and_switching(void **state)
{
    (void)state;
    const geom_cli_options opts = {
        .initial_demo = GEOM_DEMO_PRIMITIVES,
        .headless = true,
        .max_frames = 1U,
    };
    geom_gallery gallery;
    assert_int_equal(geom_gallery_init(&gallery, &opts, stderr), SULFUR_STATUS_SUCCESS);

    const sulfur_graphics_geometry *shared_sphere = gallery.shared.shapes[0];
    const sulfur_graphics_geometry *shared_torus = gallery.shared.shapes[1];
    const sulfur_graphics_geometry *shared_box = gallery.shared.shapes[2];
    const sulfur_graphics_texture *shared_map0 = gallery.shared.maps[0];
    const sulfur_graphics_texture *shared_checker = gallery.shared.checker;
    assert_non_null(shared_sphere);
    assert_non_null(shared_torus);
    assert_non_null(shared_box);
    assert_non_null(shared_map0);
    assert_non_null(shared_checker);

    for (size_t c = 0U; c < GEOM_CATEGORY_COUNT; ++c) {
        assert_int_equal(sulfur_ui_button_activate(gallery.category_buttons[c]),
            SULFUR_STATUS_SUCCESS);
        dispatch_all(&gallery);
        assert_int_equal(gallery.selected, geom_first_demo_in_category((geom_category)c));

        sulfur_ui_button_state btn_state = {0};
        assert_int_equal(sulfur_ui_button_get_state(gallery.category_buttons[c], &btn_state),
            SULFUR_STATUS_SUCCESS);
        assert_true(btn_state.selected);
        assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    }

    assert_int_equal(geom_gallery_select(&gallery, GEOM_DEMO_PRIMITIVES), SULFUR_STATUS_SUCCESS);
    for (size_t step = 0U; step < 2U * GEOM_DEMO_COUNT; ++step) {
        assert_int_equal(sulfur_ui_button_activate(gallery.next_button), SULFUR_STATUS_SUCCESS);
        dispatch_all(&gallery);
        assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

        assert_ptr_equal(gallery.shared.shapes[0], shared_sphere);
        assert_ptr_equal(gallery.shared.shapes[1], shared_torus);
        assert_ptr_equal(gallery.shared.shapes[2], shared_box);
        assert_ptr_equal(gallery.shared.maps[0], shared_map0);
        assert_ptr_equal(gallery.shared.checker, shared_checker);

        if (gallery.selected != GEOM_DEMO_NORMALS) {
            assert_false(gallery.normals.active);
            assert_null(gallery.normals.virtual_buffered);
        }
        if (gallery.selected != GEOM_DEMO_MATERIALS_PBR) {
            assert_null(gallery.materials.hdr_target);
        }
        if (gallery.selected != GEOM_DEMO_SHADOWS) {
            assert_false(gallery.shadows.active);
            assert_null(gallery.shadows.atlas);
        }
        if (gallery.selected != GEOM_DEMO_LIGHTING_ENVIRONMENT) {
            assert_false(gallery.env.active);
            assert_null(gallery.env.environments[0]);
        }
        if (gallery.selected != GEOM_DEMO_LIGHTING_SCENE) {
            assert_false(gallery.scene_lighting.active);
            assert_null(gallery.scene_lighting.scene);
        }
    }

    assert_int_equal(sulfur_ui_button_activate(gallery.prev_button), SULFUR_STATUS_SUCCESS);
    dispatch_all(&gallery);
    assert_int_equal(gallery.selected, GEOM_DEMO_SHADOWS);
    assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    uint64_t atlas_bytes = 0U;
    assert_int_equal(sulfur_graphics_shadow_atlas_memory(gallery.shadows.atlas, &atlas_bytes),
        SULFUR_STATUS_SUCCESS);
    assert_true(atlas_bytes > 0U);

    assert_int_equal(geom_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_native_window_if_available(void **state)
{
    (void)state;
#ifndef _WIN32
    const char *test_compositor = getenv("SULFUR_TEST_WAYLAND_DISPLAY");
    if (test_compositor != NULL && test_compositor[0] != '\0') {
        assert_int_equal(setenv("WAYLAND_DISPLAY", test_compositor, 1), 0);
    }
#endif

    const geom_cli_options opts = {
        .initial_demo = GEOM_DEMO_PRIMITIVES,
        .headless = false,
        .max_frames = 3U,
    };
    geom_gallery gallery;
    const sulfur_status init_status = geom_gallery_init(&gallery, &opts, NULL);
    if (init_status == SULFUR_STATUS_UNSUPPORTED) {
        return;
    }
    assert_int_equal(init_status, SULFUR_STATUS_SUCCESS);
    assert_non_null(gallery.window);

    sulfur_window_information info = {0};
    assert_int_equal(sulfur_window_get_requested_information(gallery.window, &info),
        SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.title, "Sulfur Geometry and Materials");

    assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(geom_gallery_select(&gallery, GEOM_DEMO_NORMALS), SULFUR_STATUS_SUCCESS);
    assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);

    sulfur_window_render_stats stats = {0};
    assert_int_equal(sulfur_window_get_render_stats(gallery.window, &stats),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.buffered_panes, 1U);

    assert_int_equal(geom_gallery_select(&gallery, GEOM_DEMO_SHADOWS), SULFUR_STATUS_SUCCESS);
    assert_int_equal(geom_gallery_render_frame(&gallery), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_window_get_render_stats(gallery.window, &stats),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.buffered_panes, 0U);

    assert_int_equal(sulfur_window_request_close(gallery.window), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_window_should_close(gallery.window));
    assert_int_equal(geom_gallery_destroy(&gallery), SULFUR_STATUS_SUCCESS);
}

static void test_runtime_extrusion_render(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Immersive' version='4.0'><Scene>"
        "<Shape><Appearance><UnlitMaterial emissiveColor='1 .5 0'/></Appearance>"
        "<Extrusion DEF='Sweep' solid='false'/></Shape></Scene></X3D>";
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    enum { SIZE = 64 };
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_context_create(&context),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context,SIZE,SIZE,&target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_create(context,instance,&renderer),SULFUR_STATUS_SUCCESS);
    sulfur_post_process post = sulfur_post_process_default();
    post.color.enabled = true;
    post.ambient_occlusion.enabled = true;
    sulfur_graphics_scene_draw draw = {.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-4}),
        .depth = {.test = true,.write = true}, .post_process = &post};
    assert_int_equal(sulfur_transform_orthographic_f32(-3,3,-1,3,.1f,10,&draw.camera.projection),SULFUR_STATUS_SUCCESS);
    const uint32_t node = sulfur_x3d_find_def(document,"Sweep")->id;
    unsigned rendered[4] = {0};
    const double spines[][6] = {{0},{0,0,0,0,0,0},{0,0,0,0,2,0},{0,0,0,0,2,0}};
    const double scale[] = {2,1};
    for (unsigned frame = 0; frame < 4; ++frame) {
        if (frame == 1 || frame == 2) {
            assert_int_equal(sulfur_x3d_runtime_send(runtime,0,node,"set_spine",SULFUR_X3D_MFVEC3F,spines[frame],6),
                SULFUR_STATUS_SUCCESS);
        } else if (frame == 3) {
            assert_int_equal(sulfur_x3d_runtime_send(runtime,0,node,"set_scale",SULFUR_X3D_MFVEC2F,scale,2),
                SULFUR_STATUS_SUCCESS);
        }
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_CPU),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(target,SIZE,SIZE,1),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,target,&draw),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(target),SULFUR_STATUS_SUCCESS);
        uint8_t pixels[SIZE*SIZE*4];
        assert_int_equal(sulfur_graphics_target_read_rgba8(target,pixels,sizeof(pixels)),SULFUR_STATUS_SUCCESS);
        for (size_t i = 0; i < sizeof(pixels); i += 4) rendered[frame] += pixels[i] > 64;
    }
    assert_true(rendered[0] > 0);
    assert_int_equal(rendered[1],0);
    assert_true(rendered[2] > rendered[0]);
    assert_true(rendered[3] > rendered[2]);
    sulfur_post_process applied = {0};
    assert_int_equal(sulfur_graphics_target_get_post_process(target,&applied,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(applied.color.enabled && applied.ambient_occlusion.enabled);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_scene_particle_rendering(void **state)
{
    (void)state;
    enum { SIZE = 64 };
    const uint8_t atlas_pixels[2][4][4] = {
        {{255,0,0,255},{255,0,0,255},{0,255,0,255},{0,255,0,255}},
        {{255,0,0,255},{255,0,0,255},{0,255,0,255},{0,255,0,255}},
    };
    const sulfur_image_information image_info = {.width = 4, .height = 2, .stride = sizeof(atlas_pixels[0]),
        .byte_count = sizeof(atlas_pixels), .pixel_format = SULFUR_IMAGE_RGBA8};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&image_info, atlas_pixels, NULL, &image), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_image mesh_image = {.image = image};

    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_primitive_plane_description plane = {1, 1, 1, 1, {0,0,1}, {0,1,0}, false};
    sulfur_primitive_mesh *quad;
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &quad), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_section sections[2];
    sulfur_mesh_material sprite = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    sprite.diffuse_map.image = 0;
    sprite.diffuse_map.enabled = true;
    sprite.diffuse_map.clamp = true;
    sulfur_scene_mesh mesh = {0};
    assert_int_equal(sulfur_mesh_asset_from_primitive(quad, &sections[0], 1, &mesh.geometry), SULFUR_STATUS_SUCCESS);
    sections[0].material = 0;
    mesh.geometry.materials = &sprite;
    mesh.geometry.material_count = 1;
    mesh.geometry.images = &mesh_image;
    mesh.geometry.image_count = 1;
    uint32_t sprite_mesh, occluder_mesh;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &sprite_mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_asset_from_primitive(quad, &sections[1], 1, &mesh.geometry), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_material occluder = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    occluder.diffuse = (sulfur_vec3f){0,0,1};
    sections[1].material = 0;
    mesh.geometry.materials = &occluder;
    mesh.geometry.material_count = 1;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &occluder_mesh), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){-.875f,0,0});
    uint32_t mount, cover;
    assert_int_equal(sulfur_scene_add_node(scene, &node, &mount), SULFUR_STATUS_SUCCESS);
    node.mesh = occluder_mesh;
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){.875f,0,1});
    assert_int_equal(sulfur_scene_add_node(scene, &node, &cover), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_particle_key key = {0,1,{1,1,1,.5f}};
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.space = SULFUR_SCENE_PARTICLE_WORLD;
    description.lifetime = 2;
    description.keys = &key;
    description.key_count = 1;
    description.presentation.mode = SULFUR_SCENE_PARTICLE_AXIS_BILLBOARD;
    description.presentation.mesh = sprite_mesh;
    description.presentation.atlas_columns = 2;
    description.presentation.atlas_rows = 1;
    description.presentation.atlas_frames_per_second = 2;
    sulfur_scene_particle_emitter *emitter;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, mount, &description, &emitter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(emitter, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(instance, mount,
        sulfur_transform_translation_f32((sulfur_vec3f){.875f,0,0})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(emitter, 1, NULL), SULFUR_STATUS_SUCCESS);

    sulfur_graphics_context *context;
    sulfur_graphics_target *targets[2];
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &targets[i]), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_scene_renderer_create(context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera = {.near_plane = .1f, .far_plane = 10}, .depth = {.test = true, .write = true}};
    assert_int_equal(sulfur_transform_orthographic_f32(-2, 2, -2, 2, .1f, 10, &draw.camera.projection), SULFUR_STATUS_SUCCESS);
    for (unsigned frame = 0; frame < 2; ++frame) {
        if (frame == 1) {
            assert_int_equal(sulfur_scene_instance_remove_occurrence(instance, mount), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_scene_instance_advance_particles(instance, .5), SULFUR_STATUS_SUCCESS);
        }
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        for (unsigned camera = 0; camera < 2; ++camera) {
            draw.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){camera * -.5f,0,-4});
            sulfur_graphics_target *target = targets[camera];
            assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, &draw), SULFUR_STATUS_SUCCESS);
            size_t calls;
            assert_int_equal(sulfur_graphics_scene_renderer_get_mesh_draw_calls(renderer, &calls), SULFUR_STATUS_SUCCESS);
            assert_int_equal(calls, 2);
            assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_RESOURCE_BUSY);
            assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
            uint8_t pixels[SIZE][SIZE][4];
            assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)), SULFUR_STATUS_SUCCESS);
            const uint8_t *particle = pixels[32][18 - camera * 8];
            const uint8_t *blue = pixels[32][46 - camera * 8];
            assert_true(particle[frame] > 110 && particle[frame] < 220 && particle[1 - frame] < 30 && particle[2] < 30);
            assert_true(blue[0] < 30 && blue[1] < 30 && blue[2] > 230);
            sulfur_scene_particle_sample sample;
            assert_int_equal(sulfur_scene_particle_emitter_sample(emitter, 0, &sample), SULFUR_STATUS_SUCCESS);
            assert_true(sample.age == frame * .5);
        }
    }
    sulfur_scene_particle_emitter_destroy(emitter);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.meshes, 1);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(targets[1]);
    sulfur_graphics_target_destroy(targets[0]);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    sulfur_primitive_mesh_destroy(quad);
    sulfur_image_destroy(image);
}

static void test_soft_particles(void **state)
{
    (void)state;
    enum { SIZE = 64 };
    sulfur_graphics_context *context;
    sulfur_status status = sulfur_graphics_context_create(&context);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_primitive_plane_description plane = {1, 1, 1, 1, {0,0,1}, {0,1,0}, false};
    sulfur_primitive_mesh *quad;
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &quad), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_section section;
    sulfur_mesh_material backdrop = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    backdrop.diffuse = (sulfur_vec3f){0,0,1};
    sulfur_scene_mesh mesh = {0};
    assert_int_equal(sulfur_mesh_asset_from_primitive(quad, &section, 1, &mesh.geometry), SULFUR_STATUS_SUCCESS);
    section.material = 0;
    mesh.geometry.materials = &backdrop;
    mesh.geometry.material_count = 1;
    uint32_t backdrop_mesh, wall;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &backdrop_mesh), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = backdrop_mesh;
    node.local = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0,0,1}),
        sulfur_transform_scale_f32((sulfur_vec3f){2,2,1}));
    assert_int_equal(sulfur_scene_add_node(scene, &node, &wall), SULFUR_STATUS_SUCCESS);
    uint32_t mounts[2];
    for (int i = 0; i < 2; ++i) {
        sulfur_scene_node mount = sulfur_scene_node_default();
        mount.local = sulfur_transform_translation_f32((sulfur_vec3f){i == 0 ? -.6f : .6f,0,1});
        assert_int_equal(sulfur_scene_add_node(scene, &mount, &mounts[i]), SULFUR_STATUS_SUCCESS);
    }
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_particle_key key = {0,1,{1,1,1,1}};
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.space = SULFUR_SCENE_PARTICLE_WORLD;
    description.lifetime = 10;
    description.keys = &key;
    description.key_count = 1;
    description.speed = 0;
    description.velocity = (sulfur_vec3d){0,0,.05};
    description.presentation.mode = SULFUR_SCENE_PARTICLE_BILLBOARD;
    description.presentation.soft_max_distance = .5;
    sulfur_scene_particle_emitter *soft, *hard;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, mounts[0], &description, &soft), SULFUR_STATUS_SUCCESS);
    description.presentation.soft_max_distance = 0;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, mounts[1], &description, &hard), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(soft, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(hard, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera = {.near_plane = .1f, .far_plane = 10},
        .depth = {.test = true, .write = true}};
    draw.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-4});
    for (int kind = 0; kind < 2; ++kind) {
        assert_int_equal(kind == 0 ? sulfur_transform_orthographic_f32(-2, 2, -2, 2, .1f, 10, &draw.camera.projection) :
            sulfur_transform_perspective_f32(.9f, 1, .1f, 10, &draw.camera.projection), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, &draw), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
        uint8_t pixels[SIZE][SIZE][4];
        assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)), SULFUR_STATUS_SUCCESS);
        const int offset = kind == 0 ? 10 : 14;
        const uint8_t *faded = pixels[32][32 - offset], *opaque = pixels[32][32 + offset];
        const double red = pow(((double)faded[0] / 255.0 + 0.055) / 1.055, 2.4);
        assert_true(opaque[0] > 250 && opaque[2] > 250);
        assert_true(red > .06 && red < .14 && faded[2] > 240);
    }
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_destroy(hard);
    sulfur_scene_particle_emitter_destroy(soft);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    sulfur_primitive_mesh_destroy(quad);
}

static void test_managed_shaders(void **state)
{
    (void)state;
    enum { size = 32 };
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *source = NULL, *destination = NULL;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    sulfur_status status = sulfur_graphics_offscreen_target_create(context, size, size, &source);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, size, size, &destination), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_shader_description desc = {
        .kind = SULFUR_GRAPHICS_SHADER_GEOMETRY,
        .vertex = {managed_vert_spirv, sizeof(managed_vert_spirv), "missing"},
        .fragment = {vulkan_interop_frag_spirv, sizeof(vulkan_interop_frag_spirv), NULL},
    };
    sulfur_graphics_shader *shader = NULL, *post = NULL;
    assert_int_equal(sulfur_graphics_shader_create(context, &desc, &shader), SULFUR_STATUS_INVALID_PROGRAM);
    assert_null(shader);
    desc.vertex.entry_point = "main";
    assert_int_equal(sulfur_graphics_shader_create(context, &desc, &shader), SULFUR_STATUS_SUCCESS);
    desc = (sulfur_graphics_shader_description){
        .kind = SULFUR_GRAPHICS_SHADER_POST_PROCESS,
        .fragment = {managed_frag_spirv, sizeof(managed_frag_spirv), NULL},
        .texture_count = 2U,
    };
    assert_int_equal(sulfur_graphics_shader_create(context, &desc, &post), SULFUR_STATUS_SUCCESS);
    const uint8_t white[] = {255, 255, 255, 255};
    sulfur_graphics_texture *gain = NULL, *source_texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create(context, 1, 1, white, &gain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_get_texture(source, &source_texture), SULFUR_STATUS_SUCCESS);
    const float vertices[] = {4, 4, 20, 4, 4, 24, 20, 24};
    const uint32_t indices[] = {0, 1, 2, 2, 1, 3};
    sulfur_graphics_geometry *geometry = NULL;
    assert_int_equal(sulfur_graphics_geometry_create(context, &(sulfur_graphics_geometry_description){
        .positions = vertices, .position_components = 2, .vertex_count = 4, .indices = indices, .index_count = 6,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    }, &geometry), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_shader_material material = {
        .shader = shader, .color = {1, 0, 0, 1}, .inputs.parameters = {6, 0, 0, 0},
    };
    assert_int_equal(sulfur_graphics_begin(source, size, size, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(source, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_set_clip(source, 0, 0, 18, size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_shader(source, geometry, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(shader), SULFUR_STATUS_RESOURCE_BUSY);
    const sulfur_graphics_shader_inputs inputs = {.textures = {{.texture = source_texture}, {.texture = gain}}};
    assert_int_equal(sulfur_graphics_draw_post_process(source, post, &inputs), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_end(source), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[size * size * 4];
    assert_int_equal(sulfur_graphics_target_read_rgba8(source, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pixels[(12 * size + 6) * 4], 0);
    assert_int_equal(pixels[(12 * size + 12) * 4], 255);
    assert_int_equal(pixels[(12 * size + 20) * 4], 0);
    assert_int_equal(sulfur_graphics_begin(destination, size, size, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_post_process(destination, post, &inputs), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(gain), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_end(destination), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(destination, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pixels[(12 * size + 12) * 4], 0);
    assert_int_equal(pixels[(12 * size + 12) * 4 + 2], 255);
    assert_int_equal(pixels[(12 * size + 20) * 4 + 2], 0);

    const sulfur_primitive_plane_description plane = {
        .width = 1, .height = 1, .x_segments = 1, .y_segments = 1,
        .normal = {0, 0, 1}, .up = {0, 1, 0},
    };
    sulfur_primitive_mesh *primitive = NULL;
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &primitive), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL;
    assert_int_equal(sulfur_graphics_mesh_create_from_primitive(context, primitive, &mesh), SULFUR_STATUS_SUCCESS);
    sulfur_primitive_mesh_destroy(primitive);
    material.color = (sulfur_graphics_color){0, 1, 0, 1};
    material.inputs.parameters[0] = 0;
    assert_int_equal(sulfur_graphics_mesh_set_section_shader(mesh, 0, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(shader), SULFUR_STATUS_RESOURCE_BUSY);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_mesh_draw draw = {.model = identity, .view = identity, .projection = identity};
    assert_int_equal(sulfur_graphics_begin(source, size, size, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(source, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(source, mesh, &draw), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(source, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pixels[(16 * size + 16) * 4 + 1], 255);
    assert_int_equal(pixels[(16 * size + 16) * 4], 0);

    sulfur_graphics_target *optical;
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(context, size, size, &optical), SULFUR_STATUS_SUCCESS);
    const float optical_positions[] = {-1,-1,.5f, 1,-1,.5f, -1,1,.5f, 1,1,.5f};
    const float optical_normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
    const sulfur_graphics_geometry_description optical_desc = {.positions = optical_positions, .position_components = 3U,
        .vertex_count = 4U, .normals = optical_normals, .indices = indices, .index_count = 6U};
    sulfur_graphics_geometry *glass_geometry;
    assert_int_equal(sulfur_graphics_geometry_create(context, &optical_desc, &glass_geometry), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material glass;
    assert_int_equal(sulfur_graphics_lit_material_init(&glass, SULFUR_GRAPHICS_SHADING_PBR), SULFUR_STATUS_SUCCESS);
    glass.layers.optics.transmission = 1.f;
    glass.roughness = 0.f;
    assert_int_equal(sulfur_graphics_begin(optical, size, size, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(optical, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(optical, mesh, &draw), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_spatial_lit(optical, glass_geometry, &glass, NULL,
        identity, identity, identity, (sulfur_graphics_depth_state){.test = true, .write = true}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(optical), SULFUR_STATUS_SUCCESS);
    float radiance[size * size * 4];
    assert_int_equal(sulfur_graphics_target_read_rgba32f(optical, radiance, size * size * 4), SULFUR_STATUS_SUCCESS);
    assert_float_equal(radiance[(16 * size + 16) * 4 + 1], .96f, .002f);
    assert_float_equal(radiance[(16 * size + 3) * 4 + 1], 0.f, .001f);
    assert_int_equal(sulfur_graphics_geometry_destroy(glass_geometry), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(optical);

    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(shader), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(post), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(geometry), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(gain), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(destination);
    sulfur_graphics_target_destroy(source);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_scene_occurrence_shaders(void **state)
{
    (void)state;
    enum { SIZE = 48 };
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_shader_description desc = {
        .kind = SULFUR_GRAPHICS_SHADER_GEOMETRY,
        .vertex = {managed_vert_spirv, sizeof(managed_vert_spirv), NULL},
        .fragment = {vulkan_interop_frag_spirv, sizeof(vulkan_interop_frag_spirv), NULL},
    };
    sulfur_graphics_shader *red, *green;
    assert_int_equal(sulfur_graphics_shader_create(context, &desc, &red), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_create(context, &desc, &green), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_shader_material red_material = {.shader = red, .color = {1, 0, 0, 1}};
    const sulfur_graphics_shader_material green_material = {.shader = green, .color = {0, 1, 0, 1}};

    const sulfur_vec3f positions[] = {{-.2f, -.3f, .5f}, {.2f, -.3f, .5f}, {-.2f, .3f, .5f}, {.2f, .3f, .5f}};
    const uint32_t indices[] = {0, 1, 2, 2, 1, 3};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6, .material = UINT32_MAX};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions, .vertex_count = 4, .indices = indices,
        .index_count = 6, .sections = &section, .section_count = 1}};
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    uint32_t shared_mesh, replacement_mesh, definition, occurrences[3];
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &shared_mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &replacement_mesh), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = shared_mesh;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &definition), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 3; ++i) {
        assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &occurrences[i]), SULFUR_STATUS_SUCCESS);
    }
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_mat4f placement = sulfur_transform_translation_f32((sulfur_vec3f){.65f * ((float)i - 1), 0, 0});
        assert_int_equal(sulfur_scene_instance_set_local(instance, occurrences[i], placement), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);

    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    float packed[4][9] = {0};
    for (size_t i = 0; i < 4; ++i) {
        packed[i][0] = positions[i].x;
        packed[i][1] = positions[i].y;
        packed[i][2] = positions[i].z;
        for (size_t channel = 3; channel < 7; ++channel) {
            packed[i][channel] = 1.0f;
        }
    }
    sulfur_buffer *vertex_buffer = NULL, *index_buffer = NULL;
    const uint64_t offset = sizeof(uint32_t);
    assert_int_equal(sulfur_graphics_buffer_create(context, &(sulfur_buffer_description){.size = offset + sizeof packed,
        .usage = SULFUR_BUFFER_VERTEX | SULFUR_BUFFER_STORAGE}, &vertex_buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_buffer_create(context, &(sulfur_buffer_description){.size = offset + sizeof indices,
        .usage = SULFUR_BUFFER_INDEX | SULFUR_BUFFER_STORAGE}, &index_buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_buffer_write(vertex_buffer, offset, packed, sizeof packed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_buffer_write(index_buffer, offset, indices, sizeof indices), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_set_mesh_buffers(renderer, shared_mesh,
        &(sulfur_graphics_geometry_buffers){.vertices = vertex_buffer, .indices = index_buffer,
            .vertex_offset = offset, .index_offset = offset, .vertex_count = 4U, .index_count = 6U,
            .topology = SULFUR_GRAPHICS_TRIANGLES, .bounds = {{-.2f, -.3f, .5f}, {.2f, .3f, .5f}}}), SULFUR_STATUS_SUCCESS);
    sulfur_buffer_destroy(index_buffer);
    sulfur_buffer_destroy(vertex_buffer);
    assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, UINT32_MAX, 0, &red_material),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[2], 1, &red_material),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[2], 0, &red_material),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(red), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_CPU), SULFUR_STATUS_SUCCESS);

    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_scene_draw draw = {.camera.view = identity, .camera.projection = identity, .unlit = true};
    const uint8_t red_pixel[] = {255, 0, 0, 255}, green_pixel[] = {0, 255, 0, 255};
    uint8_t baseline[4] = {0};
    const uint8_t *const expected_left[] = {baseline, red_pixel, green_pixel, baseline, green_pixel, baseline};
    for (unsigned frame = 0; frame < sizeof(expected_left) / sizeof(*expected_left); ++frame) {
        if (frame == 1) {
            assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[0], 0, &red_material),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[2], 0, NULL),
                SULFUR_STATUS_SUCCESS);
        } else if (frame == 2) {
            assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[0], 0, &green_material),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_shader_destroy(red), SULFUR_STATUS_SUCCESS);
        } else if (frame == 3 || frame == 4) {
            assert_int_equal(sulfur_scene_instance_set_definition_mesh(instance, definition,
                frame == 3 ? replacement_mesh : shared_mesh), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_CPU), SULFUR_STATUS_SUCCESS);
        }
        assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, &draw), SULFUR_STATUS_SUCCESS);
        const bool stock_only = frame == 3 || frame == 5;
        size_t draws;
        assert_int_equal(sulfur_graphics_scene_renderer_get_mesh_draw_calls(renderer, &draws), SULFUR_STATUS_SUCCESS);
        assert_int_equal(draws, stock_only ? 1 : 2);
        if (frame == 4) {
            assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[0], 0, NULL),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_shader_destroy(green), SULFUR_STATUS_RESOURCE_BUSY);
        }
        assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
        uint8_t pixels[SIZE * SIZE * 4];
        assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
        const uint8_t *center = pixels + (SIZE / 2 * SIZE + SIZE / 2) * 4;
        if (frame == 0) {
            memcpy(baseline, center, sizeof(baseline));
            assert_true(baseline[0] > 0 && baseline[1] > 0 && baseline[2] > 0);
        }
        assert_memory_equal(center, baseline, sizeof(baseline));
        assert_memory_equal(center - 16 * 4, expected_left[frame], 4);
        assert_memory_equal(center + 16 * 4, frame == 0 ? red_pixel : baseline, 4);
        sulfur_graphics_scene_stats stats;
        assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer, &stats), SULFUR_STATUS_SUCCESS);
        assert_int_equal(stats.material_variants, 0);
        if (frame < 3) assert_int_equal(stats.mesh_uploads, 1);
    }
    assert_int_equal(sulfur_graphics_scene_renderer_set_occurrence_shader(renderer, occurrences[1], 0, &green_material),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_destroy(green), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_shader_resources(void **state)
{
    (void)state;
    enum { WIDTH = 320, HEIGHT = 240 };
    showcase_frame frame = {.width = WIDTH, .height = HEIGHT};
    sulfur_status status = sulfur_graphics_context_create(&frame.graphics);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(frame.graphics, WIDTH, HEIGHT, &frame.target),
        SULFUR_STATUS_SUCCESS);
    void *demo = NULL;
    assert_int_equal(showcase_shader_resources.open(&frame, 0U, &demo), SULFUR_STATUS_SUCCESS);
    sulfur_device *device = NULL;
    assert_int_equal(sulfur_graphics_get_device(frame.graphics, &device), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[WIDTH * HEIGHT * 4];
    for (uint32_t number = 0; number < 2U; ++number) {
        frame.elapsed = number == 0U ? 0.0 : 1.5707963267948966;
        sulfur_memory_stats before, after;
        assert_int_equal(sulfur_device_memory_stats(device, &before), SULFUR_STATUS_SUCCESS);
        assert_int_equal(showcase_shader_resources.prepare(demo, &frame), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(frame.target, WIDTH, HEIGHT, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(showcase_shader_resources.draw(demo, &frame), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(frame.target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_device_memory_stats(device, &after), SULFUR_STATUS_SUCCESS);
        assert_int_equal(after.same_device_copied_bytes, before.same_device_copied_bytes);
        assert_int_equal(after.cross_device_copied_bytes, before.cross_device_copied_bytes);
        assert_int_equal(after.downloaded_bytes - before.downloaded_bytes, number == 0U ? 64U * 64U * 4U : 0U);
        assert_int_equal(sulfur_graphics_target_read_rgba8(frame.target, pixels, sizeof pixels), SULFUR_STATUS_SUCCESS);
        const uint8_t *background = pixels;
        const uint8_t *first_instance = pixels + (113U * WIDTH + 68U) * 4U;
        const uint8_t *second_instance = pixels + (164U * WIDTH + 158U) * 4U;
        const uint8_t *moving_edge = pixels + (157U * WIDTH + 119U) * 4U;
        const uint8_t *texture_edge = pixels + (94U * WIDTH + 215U) * 4U;
        const uint8_t *texture_center = pixels + (122U * WIDTH + 244U) * 4U;
        assert_true(first_instance[1] > background[1] + 35U);
        assert_true(second_instance[1] > background[1] + 35U);
        if (number == 0U) {
            assert_true(moving_edge[1] > background[1] + 35U);
        } else {
            assert_memory_equal(moving_edge, background, 4U);
        }
        assert_true(texture_edge[2] > texture_edge[0] + 35U);
        assert_true(texture_center[0] > texture_center[2] + 35U);
        const uint8_t *reconstructed_center = pixels + (182U * WIDTH + 262U) * 4U;
        assert_true(reconstructed_center[0] > reconstructed_center[2] + 35U);
    }
    assert_int_equal(showcase_shader_resources.prepare(demo, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(showcase_shader_resources.close(demo), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(frame.target);
    assert_int_equal(sulfur_graphics_context_destroy(frame.graphics), SULFUR_STATUS_SUCCESS);
}

static void test_soft_fade(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    enum { size = 32 };
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(graphics, size, size, &target), SULFUR_STATUS_SUCCESS);
    const float positions[] = {-1, -1, 0, 0, -1, 0, -1, 1, 0, 0, 1, 0};
    const uint32_t quad[] = {0, 1, 2, 2, 1, 3};
    sulfur_graphics_geometry *backdrop = NULL;
    assert_int_equal(sulfur_graphics_geometry_create(graphics, &(sulfur_graphics_geometry_description){
        .positions = positions, .position_components = 3U, .vertex_count = 4U, .indices = quad, .index_count = 6U},
        &backdrop), SULFUR_STATUS_SUCCESS);
    const sulfur_primitive_plane_description plane = {
        .width = 2, .height = 2, .x_segments = 1, .y_segments = 1, .normal = {0, 0, 1}, .up = {0, 1, 0},
    };
    sulfur_primitive_mesh *primitive = NULL;
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &primitive), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL;
    assert_int_equal(sulfur_graphics_mesh_create_from_primitive(graphics, primitive, &mesh), SULFUR_STATUS_SUCCESS);
    sulfur_primitive_mesh_destroy(primitive);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    uint8_t pixels[size * size * 4];
    for (int projection_kind = 0; projection_kind < 2; ++projection_kind) {
        sulfur_mat4f projection;
        assert_int_equal(projection_kind == 0 ? sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10, &projection) :
            sulfur_transform_perspective_f32(1.2f, 1, .1f, 10, &projection), SULFUR_STATUS_SUCCESS);
        const float scale = projection_kind == 0 ? 1.f : 3.f;
        for (int soft = 0; soft < 3; ++soft) {
            assert_int_equal(sulfur_graphics_begin(target, size, size, 1), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
            const sulfur_mat4f back = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
                (sulfur_vec3f){0, 0, -3}), sulfur_transform_scale_f32((sulfur_vec3f){scale, scale, 1}));
            assert_int_equal(sulfur_graphics_draw_spatial(target, backdrop, (sulfur_graphics_color){1, 0, 0, 1},
                back, identity, projection, depth), SULFUR_STATUS_SUCCESS);
            const sulfur_mat4f front = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
                (sulfur_vec3f){0, 0, -2.95f}), sulfur_transform_scale_f32((sulfur_vec3f){scale, scale, 1}));
            sulfur_graphics_mesh_draw draw = {.model = front, .view = identity, .projection = projection,
                .depth = {.test = true}, .unlit = true};
            if (soft == 1) {
                draw.soft = (sulfur_graphics_soft_fade){0.f, .5f};
            } else if (soft == 2) {
                draw.soft = (sulfur_graphics_soft_fade){.04f, .06f};
            }
            assert_int_equal(sulfur_graphics_draw_mesh(target, mesh, &draw), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels), SULFUR_STATUS_SUCCESS);
            const uint8_t *near = pixels + (16 * size + 6) * 4, *open = pixels + (16 * size + 26) * 4;
            const double fade = pow(((double)near[1] / 255.0 + 0.055) / 1.055, 2.4);
            assert_true(near[0] > 200);
            assert_true(open[1] > 250);
            if (soft == 0) {
                assert_true(near[1] > 150);
            } else if (soft == 1) {
                assert_true(fade > 0.07 && fade < 0.13);
            } else {
                assert_true(fade > 0.4 && fade < 0.6);
            }
        }
    }
    sulfur_graphics_mesh_draw invalid = {.model = identity, .view = identity, .projection = identity,
        .soft = {.5f, .25f}};
    assert_int_equal(sulfur_graphics_begin(target, size, size, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(target, mesh, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(backdrop), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static void test_chart_rendering(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(graphics, 256, 256, &target), SULFUR_STATUS_SUCCESS);
    const sulfur_vec2d slope[] = {{0, 0}, {2, 2}};
    const sulfur_vec2d marker = {0.5, 1.5};
    const sulfur_vec2d bars[] = {{1, 2}, {3, -2}};
    sulfur_graphics_chart_series series[] = {
        {SULFUR_GRAPHICS_CHART_LINE, slope, 2, {1, 0, 0, 1}, 4},
        {SULFUR_GRAPHICS_CHART_STEP, slope, 2, {0, 1, 0, 1}, 4},
        {SULFUR_GRAPHICS_CHART_SCATTER, &marker, 1, {0, 0, 1, 1}, 8},
    };
    sulfur_graphics_chart chart = {.series = series, .series_count = 3};
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_begin(target, 256, 256, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_chart(target, NULL, 0, 0, 128, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 0, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    series[2].point_count = 0;
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    series[2].point_count = 1;
    series[2].points = &(sulfur_vec2d){NAN, 1};
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    series[2].points = &marker;
    chart.x_max = -1;
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_INVALID_ARGUMENT);
    chart.x_max = 1;
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_INVALID_RANGE);
    chart.x_max = 0;
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 0, 128, 128), SULFUR_STATUS_SUCCESS);

    const sulfur_graphics_chart_series net = {SULFUR_GRAPHICS_CHART_BAR, bars, 2, {1, 1, 0, 1}, 1};
    chart = (sulfur_graphics_chart){.series = &net, .series_count = 1, .x_max = 4};
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 128, 0, 128, 128), SULFUR_STATUS_SUCCESS);
    series[0].point_count = 1;
    chart = (sulfur_graphics_chart){.series = series, .series_count = 1};
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 128, 32, 32), SULFUR_STATUS_SUCCESS);
    chart.label_size = 12;
    chart.axis_color = (sulfur_graphics_color){1, 1, 1, 1};
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 0, 128, 32, 32), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_graphics_draw_chart(target, &chart, 36, 128, 220, 128), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    uint8_t pixels[256][256][4];
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)), SULFUR_STATUS_SUCCESS);
    assert_true(pixels[64][64][0] > 230);
    assert_true(pixels[124][64][1] > 230);
    assert_true(pixels[64][124][1] > 230);
    assert_true(pixels[34][34][2] > 230);
    assert_true(pixels[32][160][0] > 230 && pixels[96][160][0] == 0);
    assert_true(pixels[96][224][0] > 230 && pixels[32][224][0] == 0);
    assert_int_equal(pixels[32][192][0], 0);
    assert_true(pixels[144][16][0] > 230);
    size_t label_pixels = 0;
    for (size_t y = 239; y < 256; ++y) {
        for (size_t x = 36; x < 256; ++x) {
            label_pixels += pixels[y][x][1] > 100;
        }
    }
    assert_true(label_pixels > 20);
    assert_int_equal(sulfur_graphics_target_wait(target), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static void test_texture_readback(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(graphics, 8U, 6U, &target), SULFUR_STATUS_SUCCESS);
    float values[4U * 3U * 4U];
    for (size_t i = 0; i < sizeof values / sizeof *values; ++i) {
        values[i] = (float)i * 3.75f - 40.0f + (i % 5U == 0U ? 1.0e6f : 0.0f);
    }
    const sulfur_image_information scientific = {.width = 4U, .height = 3U, .stride = 4U * 4U * sizeof(float),
        .byte_count = sizeof values, .pixel_format = SULFUR_IMAGE_RGBA32F, .color_encoding = SULFUR_IMAGE_COLOR_LINEAR};
    sulfur_image *source = NULL;
    assert_int_equal(sulfur_image_create(&scientific, values, NULL, &source), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create_from_image(graphics, source, &texture), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture_information info;
    assert_int_equal(sulfur_graphics_texture_get_information(texture, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 4U);
    assert_int_equal(info.height, 3U);
    assert_int_equal(info.depth, 1U);
    assert_int_equal(info.mip_levels, 1U);
    assert_int_equal(info.array_layers, 1U);
    assert_int_equal(info.dimension, SULFUR_GRAPHICS_TEXTURE_2D);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA32F);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_LINEAR);
    assert_true((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK) != 0U);
    assert_true((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_UPLOAD) != 0U);
    assert_true((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_RENDER_TARGET) == 0U);
    sulfur_graphics_texture_read_layout layout;
    assert_int_equal(sulfur_graphics_texture_get_read_layout(texture, NULL, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.row_stride, 4U * 4U * sizeof(float));
    assert_int_equal(layout.byte_count, sizeof values);
    float full[4U * 3U * 4U];
    assert_int_equal(sulfur_graphics_texture_read(texture, NULL, full, sizeof full - 1U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_graphics_texture_read(texture, NULL, full, sizeof full), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(full, values, sizeof values);
    const sulfur_graphics_texture_region region = {.x = 1U, .y = 1U, .width = 2U, .height = 2U};
    assert_int_equal(sulfur_graphics_texture_get_read_layout(texture, &region, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.row_stride, 2U * 4U * sizeof(float));
    float part[2U * 2U * 4U];
    assert_int_equal(sulfur_graphics_texture_read(texture, &region, part, sizeof part), SULFUR_STATUS_SUCCESS);
    for (size_t y = 0; y < 2U; ++y) {
        assert_memory_equal(part + y * 8U, values + ((y + 1U) * 4U + 1U) * 4U, 8U * sizeof(float));
    }
    const sulfur_graphics_texture_region outside = {.x = 3U, .width = 2U};
    assert_int_equal(sulfur_graphics_texture_get_read_layout(texture, &outside, &layout), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_graphics_texture_region missing_level = {.mip_level = 1U};
    assert_int_equal(sulfur_graphics_texture_get_read_layout(texture, &missing_level, &layout), SULFUR_STATUS_INVALID_RANGE);
    sulfur_image *captured = NULL;
    assert_int_equal(sulfur_graphics_texture_read_image(texture, NULL, SULFUR_IMAGE_RGBA32F, SULFUR_IMAGE_COLOR_LINEAR,
        &captured), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *recreated = NULL;
    assert_int_equal(sulfur_graphics_texture_create_from_image(graphics, captured, &recreated), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_read(recreated, NULL, full, sizeof full), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(full, values, sizeof values);
    sulfur_image_destroy(captured);
    sulfur_graphics_texture_release(recreated);

    assert_int_equal(sulfur_graphics_begin(target, 8U, 6U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 1, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_fill_rect(target, 0.0f, 0.0f, 4.0f, 6.0f, (sulfur_graphics_color){1, 0, 0, 1}),
        SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *rendered = NULL;
    assert_int_equal(sulfur_graphics_target_get_texture(target, &rendered), SULFUR_STATUS_SUCCESS);
    uint8_t rgba[8U * 6U * 4U];
    assert_int_equal(sulfur_graphics_texture_read(rendered, NULL, rgba, sizeof rgba), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_get_information(rendered, &info), SULFUR_STATUS_SUCCESS);
    assert_true((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_RENDER_TARGET) != 0U);
    assert_true((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_UPLOAD) == 0U);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA8);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(sulfur_graphics_texture_read(rendered, NULL, rgba, sizeof rgba), SULFUR_STATUS_SUCCESS);
    assert_int_equal(rgba[0], 255U);
    assert_int_equal(rgba[2], 0U);
    assert_int_equal(rgba[7U * 4U + 2U], 255U);
    assert_int_equal(rgba[7U * 4U], 0U);
    assert_int_equal(sulfur_graphics_texture_read_image(rendered, &(sulfur_graphics_texture_region){.x = 6U, .width = 2U},
        SULFUR_IMAGE_RGBA32F, SULFUR_IMAGE_COLOR_LINEAR, &captured), SULFUR_STATUS_SUCCESS);
    const float *linear = NULL;
    assert_int_equal(sulfur_image_get_pixels_rgba32f(captured, &linear), SULFUR_STATUS_SUCCESS);
    assert_float_equal(linear[0], 0.0f, 1.0e-6f);
    assert_float_equal(linear[2], 1.0f, 1.0e-6f);
    assert_float_equal(linear[3], 1.0f, 1.0e-6f);
    assert_int_equal(sulfur_graphics_texture_create_from_image(graphics, captured, &recreated), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(captured);
    assert_int_equal(sulfur_graphics_texture_get_information(recreated, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 2U);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA32F);
    sulfur_graphics_texture_release(recreated);
    sulfur_graphics_texture_release(texture);
    sulfur_image_destroy(source);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static void render_post_scene(sulfur_graphics_target *target, sulfur_graphics_geometry *quad, int scene,
    uint8_t *pixels, size_t size)
{
    enum { extent = 64 };
    sulfur_mat4f projection;
    assert_int_equal(sulfur_transform_perspective_f32(1.2f, 1, .1f, 10, &projection), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    assert_int_equal(sulfur_graphics_begin(target, extent, extent, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    if (scene == 0) {
        const sulfur_mat4f back = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
            (sulfur_vec3f){0, 0, -3}), sulfur_transform_scale_f32((sulfur_vec3f){3, 3, 1}));
        assert_int_equal(sulfur_graphics_draw_spatial(target, quad, (sulfur_graphics_color){.6f, .6f, .6f, 1},
            back, identity, projection, depth), SULFUR_STATUS_SUCCESS);
        const sulfur_mat4f front = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
            (sulfur_vec3f){0, 0, -2.8f}), sulfur_transform_scale_f32((sulfur_vec3f){.6f, .6f, 1}));
        assert_int_equal(sulfur_graphics_draw_spatial(target, quad, (sulfur_graphics_color){.9f, .2f, .1f, 1},
            front, identity, projection, depth), SULFUR_STATUS_SUCCESS);
    } else {
        const sulfur_mat4f light = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
            (sulfur_vec3f){0, 0, -3}), sulfur_transform_scale_f32((sulfur_vec3f){.3f, .3f, 1}));
        assert_int_equal(sulfur_graphics_draw_spatial(target, quad, (sulfur_graphics_color){1, 1, 1, 1},
            light, identity, projection, depth), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, pixels, size), SULFUR_STATUS_SUCCESS);
}

static int post_channel(const uint8_t *pixels, int x, int y, int channel)
{
    return pixels[((size_t)y * 64U + (size_t)x) * 4U + (size_t)channel];
}

static void test_post_process(void **state)
{
    (void)state;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    enum { extent = 64 };
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(graphics, extent, extent, &target), SULFUR_STATUS_SUCCESS);
    const float positions[] = {-1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0};
    const uint32_t indices[] = {0, 1, 2, 2, 1, 3};
    sulfur_graphics_geometry *quad = NULL;
    assert_int_equal(sulfur_graphics_geometry_create(graphics, &(sulfur_graphics_geometry_description){
        .positions = positions, .position_components = 3U, .vertex_count = 4U, .indices = indices, .index_count = 6U},
        &quad), SULFUR_STATUS_SUCCESS);
    static uint8_t baseline[extent * extent * 4], pixels[extent * extent * 4];
    sulfur_post_process post = sulfur_post_process_default();
    sulfur_graphics_texture *lut_out = (sulfur_graphics_texture *)1;
    assert_int_equal(sulfur_graphics_target_get_post_process(target, &post, &lut_out), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_post_process_active(&post));
    assert_null(lut_out);

    render_post_scene(target, quad, 0, baseline, sizeof baseline);
    post.color.enabled = true;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, NULL), SULFUR_STATUS_SUCCESS);
    render_post_scene(target, quad, 0, pixels, sizeof pixels);
    for (size_t i = 0U; i < sizeof pixels; ++i) {
        assert_true(abs((int)pixels[i] - (int)baseline[i]) <= 2);
    }

    post = sulfur_post_process_default();
    post.ambient_occlusion.enabled = true;
    post.ambient_occlusion.intensity = 4.f;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, NULL), SULFUR_STATUS_SUCCESS);
    render_post_scene(target, quad, 0, pixels, sizeof pixels);
    assert_true(post_channel(pixels, 21, 32, 1) + 20 < post_channel(baseline, 21, 32, 1));
    assert_true(post_channel(pixels, 42, 32, 1) + 20 < post_channel(baseline, 42, 32, 1));
    assert_true(abs(post_channel(pixels, 3, 32, 1) - post_channel(baseline, 3, 32, 1)) <= 3);
    assert_true(abs(post_channel(pixels, 32, 32, 0) - post_channel(baseline, 32, 32, 0)) <= 3);

    assert_int_equal(sulfur_graphics_target_set_post_process(target, NULL, NULL), SULFUR_STATUS_SUCCESS);
    render_post_scene(target, quad, 1, baseline, sizeof baseline);
    post = sulfur_post_process_default();
    post.bloom.enabled = true;
    post.bloom.threshold = .5f;
    post.bloom.intensity = 1.f;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, NULL), SULFUR_STATUS_SUCCESS);
    render_post_scene(target, quad, 1, pixels, sizeof pixels);
    int edge = 32;
    while (edge < extent && post_channel(baseline, edge, 32, 1) > 128) {
        ++edge;
    }
    assert_true(edge < extent - 6);
    assert_true(post_channel(baseline, edge + 2, 32, 1) < 5);
    assert_true(post_channel(pixels, edge + 2, 32, 1) > 20);
    assert_true(post_channel(pixels, 2, 2, 1) < 5);

    uint8_t lut[16 * 4 * 4];
    for (int b = 0; b < 4; ++b) {
        for (int g = 0; g < 4; ++g) {
            for (int r = 0; r < 4; ++r) {
                uint8_t *texel = lut + ((size_t)g * 16U + (size_t)b * 4U + (size_t)r) * 4U;
                texel[0] = (uint8_t)(255 - r * 85);
                texel[1] = (uint8_t)(255 - g * 85);
                texel[2] = (uint8_t)(255 - b * 85);
                texel[3] = 255;
            }
        }
    }
    sulfur_graphics_texture *grading = NULL, *wrong = NULL;
    assert_int_equal(sulfur_graphics_texture_create(graphics, 16, 4, lut, &grading), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_create(graphics, 4, 4, lut, &wrong), SULFUR_STATUS_SUCCESS);
    post = sulfur_post_process_default();
    post.color.enabled = true;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, wrong), SULFUR_STATUS_INVALID_RANGE);
    post.color.saturation = -1.f;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, grading), SULFUR_STATUS_INVALID_RANGE);
    post.color.saturation = 1.f;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, grading), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(grading), SULFUR_STATUS_RESOURCE_BUSY);
    render_post_scene(target, quad, 1, pixels, sizeof pixels);
    assert_true(post_channel(pixels, 32, 32, 1) < 10);
    assert_true(post_channel(pixels, 2, 2, 1) > 245);
    post.color.lut_strength = 0.f;
    post.color.saturation = 0.f;
    post.color.tint = (sulfur_vec3f){1, 0, 0};
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, grading), SULFUR_STATUS_SUCCESS);
    render_post_scene(target, quad, 0, pixels, sizeof pixels);
    assert_true(post_channel(pixels, 32, 32, 0) > 60);
    assert_true(post_channel(pixels, 32, 32, 1) < 3 && post_channel(pixels, 32, 32, 2) < 3);
    sulfur_graphics_texture *current = NULL;
    assert_int_equal(sulfur_graphics_target_get_post_process(target, &post, &current), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(current, grading);
    assert_true(post.color.enabled && post.color.saturation == 0.f);

    post.ambient_occlusion.enabled = true;
    post.bloom.enabled = true;
    assert_int_equal(sulfur_graphics_target_set_post_process(target, &post, grading), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_resize(target, 40, 40), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_begin(target, 40, 40, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_set_post_process(target, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(grading), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_texture_destroy(wrong), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(quad), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(graphics), SULFUR_STATUS_SUCCESS);
}

static void noop_native_record(const sulfur_graphics_recording *recording, void *user)
{
    (void)recording;
    (void)user;
}

static void test_batched_commands_and_command_lists(void **state)
{
    (void)state;
    enum { SIZE = 64 };
    sulfur_graphics_context *context = NULL;
    sulfur_status status = sulfur_graphics_context_create(&context);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);

    sulfur_graphics_target *target = NULL;
    sulfur_graphics_target *scaled_target = NULL;
    sulfur_graphics_target *hdr_target = NULL;
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIZE * 2, SIZE * 2, &scaled_target),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create_hdr(context, SIZE, SIZE, &hdr_target),
                     SULFUR_STATUS_SUCCESS);

    const uint8_t red_texel[4] = {255, 0, 0, 255};
    sulfur_graphics_texture *texture = NULL;
    assert_int_equal(sulfur_graphics_texture_create(context, 1, 1, red_texel, &texture),
                     SULFUR_STATUS_SUCCESS);
    const float quad_positions[] = {0.0f, 0.0f, (float)SIZE, 0.0f, (float)SIZE, (float)SIZE, 0.0f, (float)SIZE};
    const float quad_texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    sulfur_graphics_geometry *quad = NULL;
    assert_int_equal(sulfur_graphics_geometry_create(context, &(const sulfur_graphics_geometry_description){
        .positions = quad_positions, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_texcoords, .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES}, &quad), SULFUR_STATUS_SUCCESS);

    /* Record a batch of 2D + textured commands and snapshot into a replayable command list. */
    const sulfur_graphics_command commands[] = {
        {.kind = SULFUR_GRAPHICS_COMMAND_CLEAR, .as.clear = {0.0f, 0.0f, 0.0f, 1.0f}},
        {.kind = SULFUR_GRAPHICS_COMMAND_PUSH_STATE},
        {.kind = SULFUR_GRAPHICS_COMMAND_SET_CLIP, .as.clip = {0.0f, 0.0f, 32.0f, 64.0f}},
        {.kind = SULFUR_GRAPHICS_COMMAND_DRAW_TEXTURED, .as.draw_textured = {
            .geometry = quad, .texture = texture, .filter = SULFUR_GRAPHICS_FILTER_NEAREST,
            .color = {1.0f, 1.0f, 1.0f, 1.0f}}},
        {.kind = SULFUR_GRAPHICS_COMMAND_POP_STATE},
        {.kind = SULFUR_GRAPHICS_COMMAND_FILL_RECT, .as.rect = {
            .x = 32.0f, .y = 0.0f, .width = 32.0f, .height = 64.0f, .color = {0.0f, 1.0f, 0.0f, 1.0f}}},
    };
    assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_submit_commands(target, commands, sizeof(commands) / sizeof(commands[0])),
                     SULFUR_STATUS_SUCCESS);
    sulfur_graphics_command_list *list = NULL;
    assert_int_equal(sulfur_graphics_command_list_capture(target, &list), SULFUR_STATUS_SUCCESS);
    assert_non_null(list);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);

    /* Live command list retains referenced geometry and texture. */
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_geometry_destroy(quad), SULFUR_STATUS_RESOURCE_BUSY);

    /* Verify direct batched submission output. */
    uint8_t pixels[SIZE][SIZE][4];
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)),
                     SULFUR_STATUS_SUCCESS);
    assert_true(pixels[32][16][0] > 230 && pixels[32][16][1] < 20 && pixels[32][16][2] < 20);
    assert_true(pixels[32][48][0] < 20 && pixels[32][48][1] > 230 && pixels[32][48][2] < 20);

    /* Replay onto a fresh frame on the same target via submit_commands. */
    const sulfur_graphics_command replay_cmd = {
        .kind = SULFUR_GRAPHICS_COMMAND_DRAW_COMMAND_LIST, .as.command_list = list};
    assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0.0f, 0.0f, 1.0f, 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_submit_commands(target, &replay_cmd, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)),
                     SULFUR_STATUS_SUCCESS);
    assert_true(pixels[32][16][0] > 230 && pixels[32][16][1] < 20);
    assert_true(pixels[32][48][1] > 230 && pixels[32][48][0] < 20);

    /* Replay onto a differently sized and scaled offscreen target. */
    assert_int_equal(sulfur_graphics_begin(scaled_target, SIZE, SIZE, 2.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(scaled_target, (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_command_list_replay(scaled_target, list), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(scaled_target), SULFUR_STATUS_SUCCESS);
    uint8_t scaled_pixels[SIZE * 2][SIZE * 2][4];
    assert_int_equal(sulfur_graphics_target_read_rgba8(scaled_target, &scaled_pixels[0][0][0], sizeof(scaled_pixels)),
                     SULFUR_STATUS_SUCCESS);
    assert_true(scaled_pixels[64][32][0] > 230 && scaled_pixels[64][32][1] < 20);
    assert_true(scaled_pixels[64][96][1] > 230 && scaled_pixels[64][96][0] < 20);

    /* Replay onto an HDR offscreen target. */
    assert_int_equal(sulfur_graphics_begin(hdr_target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(hdr_target, (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 1.0f}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_command_list_replay(hdr_target, list), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(hdr_target), SULFUR_STATUS_SUCCESS);
    float hdr_pixels[SIZE][SIZE][4];
    assert_int_equal(sulfur_graphics_target_read_rgba32f(hdr_target, &hdr_pixels[0][0][0],
                                                         (size_t)SIZE * SIZE * 4U), SULFUR_STATUS_SUCCESS);
    assert_true(hdr_pixels[32][16][0] > 0.9f && hdr_pixels[32][48][1] > 0.9f);

    /* Reject non-replayable native Vulkan record callbacks. */
    assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_native(target, noop_native_record, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_command_list *rejected = NULL;
    assert_int_equal(sulfur_graphics_command_list_capture(target, &rejected), SULFUR_STATUS_UNSUPPORTED);
    assert_null(rejected);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);

    /* Heterogeneous mesh batch submission. */
    const sulfur_primitive_plane_description plane = {2.0f, 2.0f, 1, 1, {0, 0, 1}, {0, 1, 0}, false};
    sulfur_primitive_mesh *prim = NULL;
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &prim), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_section section = {0};
    sulfur_mesh_material red_mat = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    red_mat.diffuse = (sulfur_vec3f){1, 0, 0};
    sulfur_mesh_material blue_mat = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    blue_mat.diffuse = (sulfur_vec3f){0, 0, 1};
    sulfur_mesh_asset asset = {0};
    assert_int_equal(sulfur_mesh_asset_from_primitive(prim, &section, 1, &asset), SULFUR_STATUS_SUCCESS);
    section.material = 0;
    asset.materials = &red_mat;
    asset.material_count = 1;
    sulfur_graphics_mesh *red_mesh = NULL;
    sulfur_graphics_mesh *blue_mesh = NULL;
    assert_int_equal(sulfur_graphics_mesh_create(context, &asset, &red_mesh), SULFUR_STATUS_SUCCESS);
    asset.materials = &blue_mat;
    assert_int_equal(sulfur_graphics_mesh_create(context, &asset, &blue_mesh), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f proj;
    assert_int_equal(sulfur_transform_orthographic_f32(-2, 2, -2, 2, 0.1f, 10.0f, &proj), SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_mesh_draw red_draw = {
        .model = sulfur_transform_translation_f32((sulfur_vec3f){-1.0f, 0.0f, 0.0f}),
        .view = sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, -4.0f}),
        .projection = proj, .depth = {.test = true, .write = true}, .unlit = true,
    };
    const sulfur_graphics_mesh_draw blue_draw = {
        .model = sulfur_transform_translation_f32((sulfur_vec3f){1.0f, 0.0f, 0.0f}),
        .view = sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, -4.0f}),
        .projection = proj, .depth = {.test = true, .write = true}, .unlit = true,
    };
    const sulfur_graphics_mesh_batch_item mesh_batch[] = {
        {.mesh = red_mesh, .draw = &red_draw},
        {.mesh = blue_mesh, .draw = &blue_draw},
    };
    assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh_batch(target, mesh_batch, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(target, &pixels[0][0][0], sizeof(pixels)),
                     SULFUR_STATUS_SUCCESS);
    assert_true(pixels[32][16][0] > 230 && pixels[32][16][2] < 20);
    assert_true(pixels[32][48][2] > 230 && pixels[32][48][0] < 20);

    /* Validate compute batch argument checks. */
    assert_int_equal(sulfur_graphics_shader_dispatch_compute_batch(context, NULL, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_shader_dispatch_compute_batch(context, NULL, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_graphics_shader_dispatch_compute_batch(NULL, NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_graphics_command_list_destroy(list);
    assert_int_equal(sulfur_graphics_mesh_destroy(blue_mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(red_mesh), SULFUR_STATUS_SUCCESS);
    sulfur_primitive_mesh_destroy(prim);
    assert_int_equal(sulfur_graphics_texture_destroy(texture), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_geometry_destroy(quad), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(hdr_target);
    sulfur_graphics_target_destroy(scaled_target);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_repeated_scene_instances_batching(void **state)
{
    (void)state;
    enum { SIZE = 64, MESHES = 167, MATERIALS = 32, INSTANCES = 30 };
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    assert_int_equal(sulfur_graphics_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target), SULFUR_STATUS_SUCCESS);

    const sulfur_vec3f positions[] = {{-0.1f, -0.1f, 0.0f}, {0.1f, -0.1f, 0.0f}, {0.0f, 0.1f, 0.0f}};
    const sulfur_vec3f normals[] = {{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}};
    const uint32_t indices[] = {0U, 1U, 2U};
    sulfur_mesh_material materials[MATERIALS];
    for (uint32_t i = 0U; i < MATERIALS; ++i) {
        materials[i] = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
        materials[i].diffuse = (sulfur_vec3f){(float)i / (float)MATERIALS, 0.5f, 0.25f};
    }
    sulfur_mesh_section sections[MESHES];
    sulfur_scene_mesh meshes[MESHES];
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    uint32_t mesh_ids[MESHES];
    uint32_t child_defs[MESHES];
    uint32_t root_def = UINT32_MAX;
    sulfur_scene_node group = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_definition(scene, &group, &root_def), SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0U; i < MESHES; ++i) {
        sections[i] = (sulfur_mesh_section){
            .topology = SULFUR_MESH_TRIANGLES, .index_count = 3U, .material = i % MATERIALS};
        meshes[i] = (sulfur_scene_mesh){
            .geometry = {
                .positions = positions, .normals = normals, .vertex_count = 3U,
                .indices = indices, .index_count = 3U,
                .sections = &sections[i], .section_count = 1U,
                .materials = materials, .material_count = MATERIALS,
            },
        };
        assert_int_equal(sulfur_scene_add_mesh(scene, &meshes[i], &mesh_ids[i]), SULFUR_STATUS_SUCCESS);
        sulfur_scene_node node = sulfur_scene_node_default();
        node.mesh = mesh_ids[i];
        assert_int_equal(sulfur_scene_add_definition(scene, &node, &child_defs[i]), SULFUR_STATUS_SUCCESS);
        uint32_t edge = 0U;
        assert_int_equal(sulfur_scene_add_definition_child(scene, root_def, child_defs[i], &edge),
                         SULFUR_STATUS_SUCCESS);
    }
    uint32_t instances_occ[INSTANCES];
    for (uint32_t i = 0U; i < INSTANCES; ++i) {
        assert_int_equal(sulfur_scene_instantiate(scene, root_def, UINT32_MAX, &instances_occ[i]),
                         SULFUR_STATUS_SUCCESS);
    }
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0U; i < INSTANCES; ++i) {
        const sulfur_mat4f placement = sulfur_transform_translation_f32((sulfur_vec3f){0.02f * (float)i, 0.0f, 0.0f});
        assert_int_equal(sulfur_scene_instance_set_local(instance, instances_occ[i], placement), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);

    sulfur_graphics_scene_renderer *renderer = NULL;
    assert_int_equal(sulfur_graphics_scene_renderer_create(context, instance, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_CPU), SULFUR_STATUS_SUCCESS);

    sulfur_mat4f projection;
    assert_int_equal(sulfur_transform_orthographic_f32(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f, &projection),
                     SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_scene_draw draw = {
        .camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, -4.0f}),
        .camera.projection = projection,
        .depth = {.test = true, .write = true},
    };
    assert_int_equal(sulfur_graphics_begin(target, SIZE, SIZE, 1.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer, target, &draw), SULFUR_STATUS_SUCCESS);
    size_t draw_calls = 0U;
    assert_int_equal(sulfur_graphics_scene_renderer_get_mesh_draw_calls(renderer, &draw_calls), SULFUR_STATUS_SUCCESS);
    assert_int_equal(draw_calls, MESHES);
    assert_int_equal(sulfur_graphics_end(target), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert_int_equal(sulfur_graphics_context_destroy(context), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_cli_and_no_silent_fallback),
        cmocka_unit_test(test_all_nine_demonstrations_and_controls),
        cmocka_unit_test(test_navigation_resource_reuse_and_switching),
        cmocka_unit_test(test_native_window_if_available),
        cmocka_unit_test(test_runtime_extrusion_render),
        cmocka_unit_test(test_scene_particle_rendering),
        cmocka_unit_test(test_managed_shaders),
        cmocka_unit_test(test_scene_occurrence_shaders),
        cmocka_unit_test(test_shader_resources),
        cmocka_unit_test(test_chart_rendering),
        cmocka_unit_test(test_texture_readback),
        cmocka_unit_test(test_soft_fade),
        cmocka_unit_test(test_soft_particles),
        cmocka_unit_test(test_post_process),
        cmocka_unit_test(test_batched_commands_and_command_lists),
        cmocka_unit_test(test_repeated_scene_instances_batching),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
