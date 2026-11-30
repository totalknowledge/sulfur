#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/obj.h>
#include <sulfur/math.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIDTH = 920, HEIGHT = 660, MODEL_COUNT = 5 };

static double now(void)
{
    struct timespec time;
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0 ? time.tv_sec + 1e-9 * time.tv_nsec : 0.0;
}

static sulfur_mesh_attribute attribute(const void *data, size_t bytes, uint32_t count)
{
    return (sulfur_mesh_attribute){.data = data, .byte_count = bytes, .count = count};
}

static sulfur_mesh_material mesh_color(sulfur_vec3f color)
{
    const sulfur_mesh_map absent = sulfur_mesh_map_default();
    return (sulfur_mesh_material){.diffuse = color,
                                  .ambient = {.3f, .3f, .3f},
                                  .shading = SULFUR_MESH_SHADING_DIFFUSE,
                                  .opacity = 1.f,
                                  .diffuse_map = absent,
                                  .opacity_map = absent,
                                  .bump_map = absent};
}

static sulfur_status construct(unsigned model, sulfur_graphics_context *context, const sulfur_mesh_image *texture,
                               sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh **out)
{
    const double started = now();
    sulfur_mesh_material materials[] = {
        mesh_color((sulfur_vec3f){.25f, .8f, .95f}),
        mesh_color((sulfur_vec3f){1.f, .54f, .20f}),
    };
    if (model != 0U) {
        materials[0].diffuse = (sulfur_vec3f){.85f, .91f, 1.f};
        materials[0].diffuse_map.image = 0U;
        materials[0].diffuse_map.scale = (sulfur_vec2f){2.f, 2.f};
    }
    sulfur_mesh *mesh = NULL;
    sulfur_status status;
    uint32_t source_count = 0U;
    if (model == 0U) {
        const sulfur_vec3f positions[] = {{-1, -.8f, 0}, {1, -.8f, 0}, {1, .8f, 0}, {0, .05f, 0}, {-1, .8f, 0}};
        const sulfur_vec2f coordinates[] = {{0, 0}, {1, 0}, {1, 1}, {.5f, .6f}, {0, 1}, {.65f, .6f}};
        const uint32_t sizes[] = {5U}, uv[] = {0, 1, 2, 5, 4};
        const sulfur_mesh_vertex_source sources[] = {{0, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0},
                                                     {1, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0},
                                                     {2, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0},
                                                     {3, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0},
                                                     {4, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0}};
        sulfur_mesh_batch batch = {
            .positions = attribute(positions, sizeof(positions), 5U),
            .texcoords = attribute(coordinates, sizeof(coordinates), 6U),
            .corner_count = 5U,
            .polygon_sizes = sizes,
            .polygon_count = 1U,
            .topology = SULFUR_MESH_INPUT_POLYGONS,
            .material = 0U,
            .group = "Concave",
            .position_sources = sources,
            .position_source_count = 5U,
        };
        batch.texcoords.rate = SULFUR_MESH_ATTRIBUTE_CORNER;
        batch.texcoords.indices = uv;
        batch.texcoords.index_count = 5U;
        source_count = 15U;
        const sulfur_mesh_build_options options = {.normals = SULFUR_MESH_NORMAL_MISSING_FLAT};
        sulfur_mesh_builder *builder = NULL;
        status = sulfur_mesh_builder_create(&options, materials, 2, texture, 1, &builder);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        batch.polygon_sizes = NULL;
        batch.polygon_count = 0U;
        batch.topology = SULFUR_MESH_INPUT_LINE_LOOP;
        batch.material = 1U;
        batch.group = "Outline";
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        batch.topology = SULFUR_MESH_INPUT_POINTS;
        batch.group = "Vertices";
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_finish(builder, &mesh);
        }
        sulfur_mesh_builder_destroy(builder);
    } else {
        const sulfur_vec3f positions[] = {{-1, -.8f, 0}, {1, -.8f, 0}, {1, .8f, 0},
                                          {-1, .8f, 0},  {0, -.7f, 1}, {0, .8f, 1}};
        const sulfur_vec2f uv[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {.5f, 0}, {.6f, 1}};
        const uint32_t indices[] = {0, 4, 5, 0, 5, 3, 4, 1, 2, 4, 2, 5};
        const uint32_t uv_indices[] = {0, 1, 2, 0, 2, 3, 4, 1, 2, 4, 2, 5};
        sulfur_mesh_batch batch = {.positions = attribute(positions, sizeof(positions), 6U),
                                   .texcoords = attribute(uv, sizeof(uv), 6U),
                                   .vertices = indices,
                                   .corner_count = 12U,
                                   .material = 0U,
                                   .group = "Fold"};
        batch.texcoords.rate = SULFUR_MESH_ATTRIBUTE_CORNER;
        batch.texcoords.indices = uv_indices;
        batch.texcoords.index_count = 12U;
        source_count = 6U;
        const sulfur_mesh_build_options options = {.normals = model == 1U ? SULFUR_MESH_NORMAL_RECALCULATE_FLAT
                                                                          : SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH,
                                                   .crease_radians = model == 1U ? 0.3 : 1.8};
        status = sulfur_mesh_build(&batch, &options, materials, 2, texture, 1, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_transform(mesh, sulfur_transform_rotate_x_f32(.3f));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh, &memory);
        unsigned triangles = 0U;
        for (uint32_t i = 0U; i < asset->section_count; ++i) {
            if (asset->sections[i].topology == SULFUR_MESH_TRIANGLES) {
                triangles += asset->sections[i].index_count / 3U;
            }
        }
        printf("Mesh %u: %u source positions, %u vertices, %u triangles, %.2fx source/output, %.2f ms, %zu "
               "retained and %zu peak scratch bytes\n",
               model + 1U, source_count, asset->vertex_count, triangles, (double)source_count / asset->vertex_count,
               1000.0 * (now() - started), memory.retained_bytes, memory.peak_temporary_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = image_owner != NULL ? sulfur_graphics_mesh_create_with_shared_images(image_owner, asset, out)
                                         : sulfur_graphics_mesh_create(context, asset, out);
        }
    }
    sulfur_mesh_destroy(mesh);
    return status;
}

static sulfur_status prepare(sulfur_graphics_context *context, sulfur_graphics_mesh *meshes[MODEL_COUNT])
{
    const unsigned char pattern[] = "P6\n2 2\n255\n\x13\xbc\xfd\xfd\x99\x1f\xfd\x99\x1f\x26\x4d\x9f";
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_image_decode_memory(pattern, sizeof(pattern) - 1U, 2U, 4U, &image);
    const sulfur_mesh_image texture = {.image = image};
    for (unsigned i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = construct(i, context, &texture, i != 0U ? meshes[0] : NULL, &meshes[i]);
    }
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_SUCCESS) {
        const char obj[] = "o Imported\nv -.9 -.8 0 1 .75 .3\nv .9 -.8 0 .3 .7 1\nv .6 .8 0 .9 .3 .4\nv -.7 .5 0 "
                           ".6 1 .3\nf 1 2 3 4\n";
        sulfur_obj *imported = NULL;
        status = sulfur_obj_load_string(obj, "imported.obj", NULL, NULL, &imported);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_mesh_create(context, sulfur_obj_get_mesh(imported), &meshes[3]);
        }
        sulfur_obj_destroy(imported);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh *primitive = NULL;
        const sulfur_primitive_options options = {.vertex_colors = true, .color = {.9f, .4f, .25f, 1}};
        status = sulfur_primitive_torus(.66f, .26f, 48U, 24U, &options, &primitive);
        sulfur_mesh_section section;
        sulfur_mesh_asset asset;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_asset_from_primitive(primitive, &section, 1U, &asset);
        }
        const sulfur_mesh_material material = mesh_color((sulfur_vec3f){1.f, 1.f, 1.f});
        if (status == SULFUR_STATUS_SUCCESS) {
            section.material = 0U;
            asset.materials = &material;
            asset.material_count = 1U;
            status = sulfur_graphics_mesh_create(context, &asset, &meshes[4]);
        }
        sulfur_primitive_mesh_destroy(primitive);
    }
    return status;
}

static sulfur_status render(sulfur_graphics_target *target, uint32_t width, uint32_t height,
                            sulfur_graphics_mesh *const *meshes, float angle)
{
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.055f, .074f, .12f, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, (float)width, 0, (float)height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Shared mesh construction", 24, 41, 26, (float)width - 48,
                                           (sulfur_graphics_color){.94f, .97f, 1, 1});
    }
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_orthographic_f32(-5.0f, 5.0f, -3.5f, 3.5f, .1f, 18.f, &projection);
    }
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
         .intensity = 1.2f,
         .direction = {-.8f, -.2f, -1},
         .color = {1, .91f, .8f},
         .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .intensity = .4f, .color = {.7f, .8f, 1}, .enabled = true},
    };
    const sulfur_vec3f locations[] = {
        {-3.f, .8f, 0}, {0, .8f, 0}, {3.f, .8f, 0}, {-1.5f, -1.65f, 0}, {1.5f, -1.65f, 0}};
    const char *const names[] = {"Concave / mixed topology", "Flat / split normals", "Smooth / UV seams",
                                 "Imported OBJ", "Procedural torus"};
    for (unsigned i = 0U; i < MODEL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32(locations[i]), sulfur_transform_rotate_y_f32(i == 0U ? .15f : angle));
        const sulfur_graphics_mesh_draw draw = {.model = model,
                                                .projection = projection,
                                                .view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -6}),
                                                .depth = {.test = true, .write = true},
                                                .lights = lights,
                                                .light_count = 2U};
        status = sulfur_graphics_draw_mesh(target, meshes[i], &draw);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float x = ((locations[i].x + 5.f) / 10.f) * (float)width - 76.f;
            const float y = i < 3U ? .57f * (float)height : .91f * (float)height;
            status = sulfur_graphics_draw_text(target, names[i], x, y, 15, 180,
                                               (sulfur_graphics_color){.82f, .88f, .96f, 1});
        }
    }
    return status;
}

int main(int argc, char **argv)
{
    bool headless = false;
    unsigned long frames = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] >= '1' &&
                   argv[i + 1][0] <= '9') {
            char *end;
            errno = 0;
            frames = strtoul(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0') {
                return EXIT_FAILURE;
            }
        } else {
            return EXIT_FAILURE;
        }
    }
    if (headless && frames == 0U) {
        frames = 1U;
    }
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_graphics_mesh *meshes[MODEL_COUNT] = {0};
    sulfur_status status;
    if (headless) {
        status = sulfur_graphics_context_create(&context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(context, WIDTH, HEIGHT, &offscreen);
        }
    } else {
        status = sulfur_window_context_create(&windows);
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Shared Mesh Construction";
        config.width = WIDTH;
        config.height = HEIGHT;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(windows, &context);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(context, meshes);
    }
    unsigned long frame = 0U;
    const struct timespec delay = {.tv_nsec = 16666667L};
    while (status == SULFUR_STATUS_SUCCESS && (frames == 0U || frame < frames) &&
           (headless || !sulfur_window_should_close(window))) {
        sulfur_graphics_target *target = offscreen;
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        if (headless) {
            status = sulfur_graphics_begin(target, WIDTH, HEIGHT, 1U);
        } else {
            status = sulfur_window_poll_events(windows);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_info(window, &info);
            }
            if (status == SULFUR_STATUS_SUCCESS && info.minimized) {
                nanosleep(&delay, NULL);
                continue;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_frame_begin(window, &target);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = render(target, info.logical_width, info.logical_height, meshes, .36f + (float)frame * .008f);
        const sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
        if (!headless) {
            nanosleep(&delay, NULL);
        }
        ++frame;
    }
    sulfur_graphics_target_destroy(offscreen);
    sulfur_window_destroy(window);
    for (unsigned i = MODEL_COUNT; i != 0U; --i) {
        if (meshes[i - 1U] != NULL) {
            const sulfur_status end = sulfur_graphics_mesh_destroy(meshes[i - 1U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    sulfur_window_context_destroy(windows);
    if (headless && context != NULL) {
        const sulfur_status end = sulfur_graphics_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Rendered %lu frames %s\n", frame, headless ? "offscreen" : "on Wayland");
    } else {
        fprintf(stderr, "Mesh example failed: %s\n", sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
