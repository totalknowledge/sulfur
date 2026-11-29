#define _POSIX_C_SOURCE 200809L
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
    sulfur_obj_config config;
    sulfur_obj_config_default(&config);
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
    uint64_t upload_time = 0, render_time = 0, gpu_bytes = 0;
    uint32_t vertices = 0, indices = 0;
    sulfur_mesh_bounds bounds = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *asset = sulfur_obj_get_mesh(obj);
        bounds = asset->bounds;
        vertices = asset->vertex_count;
        indices = asset->index_count;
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
    };
    float scale = bounds.radius > 0.0 ? (float)(1.0 / bounds.radius) : 1.f;
    sulfur_graphics_mesh_draw draw = {
        .model = sulfur_transform_compose_f32(sulfur_transform_scale_uniform_f32(scale),
            sulfur_transform_translation_f32((sulfur_vec3f){(float)-bounds.center.x,
                (float)-bounds.center.y, (float)-bounds.center.z})),
        .view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -3}),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .lights = lights, .light_count = sizeof(lights) / sizeof(lights[0]),
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(.85f, 1.f, .1f, 10.f, &draw.projection);
    }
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
            render_time += now() - start;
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
        printf("%s (%u vertices, %u indices)\n"
            "  read %.3f ms, parse %.3f ms, triangulate %.3f ms, deduplicate %.3f ms,\n"
            "  generate normals %.3f ms, decode textures %.3f ms, upload %.3f ms,\n"
            "  render %.3f ms/frame (%u frames at %ux%u including Vulkan completion),\n"
            "  CPU peak %zu B, retained %zu B, Vulkan allocations %" PRIu64 " B\n",
            label, vertices, indices, profile.read_ns * 1e-6, profile.parse_ns * 1e-6,
            profile.triangulate_ns * 1e-6, profile.deduplicate_ns * 1e-6, profile.normals_ns * 1e-6,
            profile.decode_ns * 1e-6, upload_time * 1e-6, render_time * 1e-6 / FRAMES,
            FRAMES, WIDTH, HEIGHT, profile.peak_bytes, profile.retained_bytes, gpu_bytes);
    }
    return status;
}

int main(void)
{
    char directory[] = "/tmp/sulfur-obj-bench-XXXXXX";
    if (mkdtemp(directory) == NULL) {
        perror("OBJ benchmark temporary directory");
        return EXIT_FAILURE;
    }
    char grid[128], mtl[128], texture[128];
    snprintf(grid, sizeof(grid), "%s/grid.obj", directory);
    snprintf(mtl, sizeof(mtl), "%s/sample.mtl", directory);
    snprintf(texture, sizeof(texture), "%s/sample.png", directory);
    bool prepared = copy_file("examples/graphics/sample.mtl", mtl) &&
        copy_file("examples/graphics/sample.png", texture) && make_grid(grid);
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = prepared ? sulfur_graphics_context_create(&graphics) : SULFUR_STATUS_TRANSFER_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = benchmark(graphics, "examples/graphics/sample.obj", "Bundled sample");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = benchmark(graphics, grid, "256 by 256 quad grid");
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
    unlink(grid);
    unlink(mtl);
    unlink(texture);
    rmdir(directory);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "OBJ benchmark: %s\n", sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
