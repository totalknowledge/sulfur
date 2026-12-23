#define _POSIX_C_SOURCE 200809L
#include <sulfur/math.h>
#include <sulfur/format/obj.h>
#include <sulfur/graphics_mesh.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

enum { FRAMES = 24, WARMUP = 4, WIDTH = 512, HEIGHT = 512, GRID = 256 };

static uint64_t now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static bool copy_file(const char *from, const char *to)
{
    FILE *input = fopen(from, "rb");
    if (input == NULL) {
        return false;
    }
    FILE *output = fopen(to, "wb");
    bool ok = output != NULL;
    if (ok) {
        unsigned char bytes[4096];
        size_t count;
        while ((count = fread(bytes, 1, sizeof(bytes), input)) != 0) {
            if (fwrite(bytes, 1, count, output) != count) {
                ok = false;
                break;
            }
        }
        bool read_error = ferror(input) != 0;
        if (fclose(output) != 0 || read_error) {
            ok = false;
        }
    }
    fclose(input);
    return ok;
}

static bool make_grid(const char *path)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    fputs("mtllib sample.mtl\no Grid\ns 1\nusemtl Ceramic\n", file);
    for (unsigned y = 0; y <= GRID; ++y) {
        for (unsigned x = 0; x <= GRID; ++x) {
            fprintf(file, "v %u %u 0\nvt %.6f %.6f\n", x, y, x / (double)GRID, y / (double)GRID);
        }
    }
    for (unsigned y = 0; y < GRID; ++y) {
        for (unsigned x = 0; x < GRID; ++x) {
            unsigned a = y * (GRID + 1U) + x + 1U;
            unsigned b = a + 1U, c = b + GRID + 1U, d = c - 1U;
            fprintf(file, "f %u/%u %u/%u %u/%u %u/%u\n", a, a, b, b, c, c, d, d);
        }
    }
    return fclose(file) == 0;
}

static sulfur_status benchmark(sulfur_graphics_context *graphics, const char *path, const char *label)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, WIDTH, HEIGHT, &target);
    sulfur_obj_profile profile;
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.profile = &profile;
    sulfur_obj *obj = NULL;
    sulfur_obj_diagnostic diagnostic;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_obj_load_file(path, &config, &diagnostic, &obj);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s:%zu: %s\n", diagnostic.file, diagnostic.line, diagnostic.reason);
        }
    }
    sulfur_graphics_mesh *mesh = NULL;
    uint64_t upload_time = 0, gpu_bytes = 0;
    uint32_t vertices = 0, indices = 0, images = 0;
    sulfur_mesh_bounds bounds = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *asset = sulfur_obj_get_mesh(obj);
        bounds = asset->bounds;
        vertices = asset->vertex_count;
        indices = asset->index_count;
        images = asset->image_count;
        uint64_t start = now();
        status = sulfur_graphics_mesh_create(graphics, asset, &mesh);
        upload_time = now() - start;
    }
    sulfur_obj_destroy(obj);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_get_allocation(mesh, &gpu_bytes);
    }
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .color = {1, 1, 1}, .intensity = .6f, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .color = {1, 1, 1}, .intensity = .8f,
         .direction = {-.3f, -.4f, -1}, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .color = {1, .65f, .45f}, .intensity = 2.f,
         .position = {-.5f, .2f, 1.7f}, .direction = {.3f, -.15f, -1}, .range = 3.5f,
         .inner_cone = .22f, .outer_cone = .55f, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .color = {.4f, .65f, 1}, .intensity = 1.5f,
         .position = {.5f, .2f, 1.7f}, .direction = {-.3f, -.15f, -1}, .range = 3.5f,
         .inner_cone = .38f, .outer_cone = .38f, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .color = {1, .4f, .65f}, .intensity = 1.5f,
         .position = {0, -.6f, 1.6f}, .direction = {0, .3f, -1}, .range = 3.5f,
         .inner_cone = .25f, .outer_cone = .5f, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .color = {.4f, 1, .65f}, .intensity = 1.5f,
         .position = {0, .6f, 1.6f}, .direction = {0, -.3f, -1}, .range = 3.5f,
         .inner_cone = .25f, .outer_cone = .5f, .enabled = true},
    };
    const size_t baseline_lights = 2U;
    const size_t spotlight_counts[] = {0, 1, sizeof(lights) / sizeof(lights[0]) - baseline_lights};
    uint64_t render_times[1U + sizeof(spotlight_counts) / sizeof(spotlight_counts[0])] = {0};
    float scale = bounds.radius > 0.0 ? (float)(1.0 / bounds.radius) : 1.f;
    sulfur_graphics_mesh_draw draw = {
        .model = sulfur_transform_compose_f32(sulfur_transform_scale_uniform_f32(scale),
            sulfur_transform_translation_f32((sulfur_vec3f){(float)-bounds.center.x,
                (float)-bounds.center.y, (float)-bounds.center.z})),
        .view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -3}),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .lights = lights,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(.85f, 1.f, .1f, 10.f, &draw.projection);
    }
    const size_t combinations = sizeof(spotlight_counts)/sizeof(spotlight_counts[0]);
    for (size_t configuration = 0; configuration <= combinations && status == SULFUR_STATUS_SUCCESS; ++configuration) {
        const bool without_maps = configuration == combinations;
        draw.disabled_maps = without_maps ? SULFUR_GRAPHICS_MESH_MAP_ALL : 0U;
        draw.light_count = baseline_lights + (without_maps ? 0U : spotlight_counts[configuration]);
        for (unsigned i = 0; i < WARMUP + FRAMES && status == SULFUR_STATUS_SUCCESS; ++i) {
            uint64_t start = now();
            status = sulfur_graphics_begin(target, WIDTH, HEIGHT, 1);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_clear(target, (sulfur_graphics_color){.05f, .07f, .1f, 1});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_mesh(target, mesh, &draw);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_end(target);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_target_wait(target);
            }
            if (i >= WARMUP) {
                render_times[configuration] += now() - start;
            }
        }
    }
    sulfur_graphics_target_destroy(target);
    if (mesh != NULL) {
        sulfur_status destroyed = sulfur_graphics_mesh_destroy(mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%s (%u vertices, %u indices, %u shared decoded images)\n"
            "  read %.3f ms, parse %.3f ms, triangulate %.3f ms, deduplicate %.3f ms,\n"
            "  generate normals %.3f ms, decode textures %.3f ms, upload %.3f ms,\n"
            "  CPU peak %zu B, retained %zu B, Vulkan allocations %" PRIu64 " B\n",
            label, vertices, indices, images, profile.read_ns * 1e-6, profile.parse_ns * 1e-6,
            profile.triangulate_ns * 1e-6, profile.deduplicate_ns * 1e-6, profile.normals_ns * 1e-6,
            profile.decode_ns * 1e-6, upload_time * 1e-6, profile.peak_bytes, profile.retained_bytes, gpu_bytes);
        for (size_t i = 0; i < sizeof(spotlight_counts) / sizeof(spotlight_counts[0]); ++i) {
            printf("  render with %zu spotlights: %.3f ms/frame (%u frames at %ux%u including Vulkan completion)\n",
                spotlight_counts[i], render_times[i] * 1e-6 / FRAMES, FRAMES, WIDTH, HEIGHT);
        }
        printf("  render without maps and spotlights: %.3f ms/frame\n",render_times[combinations] * 1e-6 / FRAMES);
    }
    return status;
}

static sulfur_status benchmark_pbr(sulfur_graphics_context *graphics)
{
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *packed = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, WIDTH, HEIGHT, &target);
    const float positions[] = {-1, -1, 1, -1, 1, 1, -1, 1};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2, .vertex_count = 4, .texcoords = uv,
        .normals = normals, .indices = indices, .index_count = 6,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    }
    const uint8_t pixels[] = {52, 148, 110, 255, 235, 210, 192, 255, 140, 205, 33, 255, 255, 99, 128, 255};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 2, 2, pixels, &packed);
    }
    sulfur_graphics_light lights[16];
    for (size_t i = 0; i < sizeof(lights) / sizeof(lights[0]); ++i) {
        lights[i] = (sulfur_graphics_light){
            .type = SULFUR_GRAPHICS_LIGHT_POINT, .color = {1, .9f, .8f}, .intensity = .35f,
            .position = {((float)(i % 4U) - 1.5f) / 2.f, ((float)(i / 4U) - 1.5f) / 2.f, 1.f},
            .range = 5.f, .enabled = true,
        };
    }
    sulfur_graphics_lit_material material;
    (void)sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR);
    material.roughness = .66f;
    material.metallic = .6f;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const size_t light_counts[] = {1, 4, 16};
    for (unsigned textured = 0; textured < 2 && status == SULFUR_STATUS_SUCCESS; ++textured) {
        if (textured) {
            sulfur_graphics_material_map map = {packed, SULFUR_GRAPHICS_FILTER_LINEAR};
            material.surface.diffuse_map = material.metallic_map = material.roughness_map = material.occlusion_map = map;
            material.metallic_channel = SULFUR_GRAPHICS_OPACITY_BLUE;
            material.roughness_channel = SULFUR_GRAPHICS_OPACITY_GREEN;
        }
        for (size_t configuration = 0; configuration < sizeof(light_counts) / sizeof(light_counts[0]) &&
                status == SULFUR_STATUS_SUCCESS; ++configuration) {
            const sulfur_graphics_lighting lighting = {.lights = lights, .light_count = light_counts[configuration]};
            uint64_t elapsed = 0;
            for (unsigned i = 0; i < WARMUP + FRAMES && status == SULFUR_STATUS_SUCCESS; ++i) {
                const uint64_t start = now();
                status = sulfur_graphics_begin(target, WIDTH, HEIGHT, 1);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_spatial_lit(target, quad, &material, &lighting,
                        identity, identity, identity, (sulfur_graphics_depth_state){0});
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_end(target);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_target_wait(target);
                }
                if (i >= WARMUP) {
                    elapsed += now() - start;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("  PBR %s, %zu lights: %.3f ms/frame (%u frames at %ux%u including Vulkan completion)\n",
                    textured ? "packed textures" : "untextured", lighting.light_count,
                    elapsed * 1e-6 / FRAMES, FRAMES, WIDTH, HEIGHT);
            }
        }
    }
    sulfur_graphics_target_destroy(target);
    if (packed != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(packed);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status benchmark_normalization(void)
{
    const uint32_t counts[] = {42, (GRID + 1U) * (GRID + 1U), 1048576};
    size_t maximum = counts[sizeof(counts) / sizeof(counts[0]) - 1U];
    sulfur_vec3d *sums = calloc(maximum, sizeof(*sums));
    sulfur_vec3d *normals = calloc(maximum, sizeof(*normals));
    if (sums == NULL || normals == NULL) {
        free(sums);
        free(normals);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < maximum; ++i) {
        sums[i] = (sulfur_vec3d){(double)(i % 29U) - 14.0, (double)(i % 31U) - 15.0, 16.0};
    }
    sulfur_math_context *math = NULL;
    sulfur_status status = sulfur_math_context_create(&math);
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof(counts) / sizeof(counts[0]); ++i) {
        for (unsigned adaptive = 0; adaptive < 2 && status == SULFUR_STATUS_SUCCESS; ++adaptive) {
            uint64_t elapsed = 0;
            sulfur_math_context *context = adaptive ? math : NULL;
            enum { REPEATS = 6 };
            for (unsigned j = 0; j <= REPEATS && status == SULFUR_STATUS_SUCCESS; ++j) {
                uint64_t start = now();
                status = sulfur_vec3d_array_normalize(context, sums, normals, counts[i]);
                if (j != 0) {
                    elapsed += now() - start;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_math_diagnostics diagnostics = {0};
                if (adaptive) {
                    status = sulfur_math_last_diagnostics(math, &diagnostics);
                }
                const char *path = diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED ? "scheduled" : "CPU";
                printf("  %u normals, %s (%s): %.3f ms, %" PRIu64 " B uploaded, %" PRIu64 " B read back\n",
                    counts[i], adaptive ? "adaptive" : "direct", path, elapsed * 1e-6 / REPEATS,
                    diagnostics.upload_bytes, diagnostics.readback_bytes);
            }
        }
    }
    sulfur_math_context_destroy(math);
    free(sums);
    free(normals);
    return status;
}

int main(void)
{
    char directory[] = "/tmp/sulfur-obj-bench-XXXXXX";
    if (mkdtemp(directory) == NULL) {
        perror("OBJ benchmark temporary directory");
        return EXIT_FAILURE;
    }
    char grid[128], mtl[128], texture[128], data_map[128], normal_map[128];
    snprintf(grid, sizeof(grid), "%s/grid.obj", directory);
    snprintf(mtl, sizeof(mtl), "%s/sample.mtl", directory);
    snprintf(texture, sizeof(texture), "%s/sample.png", directory);
    snprintf(data_map,sizeof(data_map),"%s/sample_data.ppm",directory);
    snprintf(normal_map,sizeof(normal_map),"%s/sample_normal.ppm",directory);
    bool prepared = copy_file("examples/graphics/sample.mtl", mtl) &&
        copy_file("examples/graphics/sample_data.ppm",data_map) &&
        copy_file("examples/graphics/sample_normal.ppm",normal_map) &&
        copy_file("examples/graphics/sample.png", texture) && make_grid(grid);
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = prepared ? sulfur_graphics_context_create(&graphics) : SULFUR_STATUS_TRANSFER_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = benchmark(graphics, "examples/graphics/sample.obj", "Bundled sample");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = benchmark(graphics, grid, "256 by 256 quad grid");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = benchmark_pbr(graphics);
    }
    if (graphics != NULL) {
        sulfur_graphics_native native;
        if (sulfur_graphics_get_native(graphics, &native) == SULFUR_STATUS_SUCCESS &&
            native.physical_device != VK_NULL_HANDLE) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(native.physical_device, &properties);
            printf("Vulkan device: %s\n", properties.deviceName);
        }
        sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Math array normalization, mean after warmup");
        status = benchmark_normalization();
    }
    unlink(grid);
    unlink(mtl);
    unlink(texture);
    unlink(data_map);
    unlink(normal_map);
    rmdir(directory);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "OBJ benchmark: %s\n", sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
