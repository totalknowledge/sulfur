#define _POSIX_C_SOURCE 200809L
#include <sulfur/graphics.h>
#include <sulfur/scene.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SIDE = 192, REPEATS = 7 };

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0U;
    return UINT64_C(1000000000) * (uint64_t)t.tv_sec + (uint64_t)t.tv_nsec;
}

static int compare(const void *a, const void *b)
{
    const uint64_t left = *(const uint64_t *)a, right = *(const uint64_t *)b;
    return (left > right) - (left < right);
}

static sulfur_status frames(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_lighting *lighting, sulfur_graphics_shading_model model, double *elapsed)
{
    sulfur_graphics_lit_material material;
    sulfur_status status = sulfur_graphics_lit_material_init(&material, model);
    material.surface.diffuse = (sulfur_vec3f){.8f,.7f,.6f};
    const sulfur_mat4f matrix = sulfur_mat4f_identity();
    uint64_t durations[REPEATS];
    for (unsigned i = 0U; i <= REPEATS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint64_t start = now();
        status = sulfur_graphics_begin(target, SIDE, SIDE, 1U);
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = sulfur_graphics_draw_spatial_lit(target, geometry, &material, lighting,
            matrix, matrix, matrix, (sulfur_graphics_depth_state){0});
        const sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
        if (i > 0U) durations[i - 1U] = now() - start;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        qsort(durations, REPEATS, sizeof(durations[0]), compare);
        *elapsed = durations[REPEATS / 2U] * 1e-6;
    }
    return status;
}

static sulfur_status area_cases(sulfur_graphics_target *target, sulfur_graphics_geometry *quad)
{
    sulfur_graphics_light lights[4];
    for (unsigned i = 0U; i < 4U; ++i) {
        lights[i] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_AREA, .enabled = true,
            .color = {1,.7f,.55f}, .intensity = 2.f, .position = {((float)i-1.5f)*.3f,0,2},
            .direction = {0,0,-1}, .up = {0,1,0}, .width = 1, .height = .75f, .radius = .55f};
    }
    sulfur_graphics_lighting lighting = {.lights = lights};
    const unsigned counts[] = {1U, 4U}, samples[] = {4U, 16U, 64U, 256U};
    const char *const shapes[] = {"rectangle", "disk", "sphere"};
    puts("area columns: material shape light_count sample_count median_frame_ms");
    for (unsigned pbr = 0U; pbr <= 1U; ++pbr) {
        const sulfur_graphics_shading_model model = pbr ? SULFUR_GRAPHICS_SHADING_PBR : SULFUR_GRAPHICS_SHADING_TRADITIONAL;
        const char *name = pbr ? "pbr" : "traditional";
        double elapsed;
        lighting.light_count = 0U;
        sulfur_status status = frames(target, quad, &lighting, model, &elapsed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        printf("%s none 0 0 %.3f\n", name, elapsed);
        for (unsigned s = 0U; s < 3U; ++s) {
            for (size_t n = 0U; n < sizeof(counts)/sizeof(counts[0]); ++n) {
                lighting.light_count = counts[n];
                for (size_t q = 0U; q < sizeof(samples)/sizeof(samples[0]); ++q) {
                    for (size_t i = 0U; i < lighting.light_count; ++i) {
                        lights[i].area_shape = (sulfur_graphics_area_shape)s;
                        lights[i].area_samples = samples[q];
                    }
                    status = frames(target, quad, &lighting, model, &elapsed);
                    if (status != SULFUR_STATUS_SUCCESS) return status;
                    printf("%s %s %u %u %.3f\n", name, shapes[s], counts[n], samples[q], elapsed);
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status environment_cases(sulfur_graphics_context *context, sulfur_graphics_target *target,
    sulfur_graphics_geometry *quad)
{
    const float panorama[][4] = {{1,.5f,.25f,1},{16,8,4,1},{.1f,.06f,.03f,1},{.1f,.06f,.03f,1}};
    const sulfur_graphics_environment_source source = {.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA,
        .encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR, .pixels = panorama, .byte_count = sizeof(panorama),
        .width = 2U, .height = 2U};
    const sulfur_graphics_shading_model model = SULFUR_GRAPHICS_SHADING_PBR;
    const uint32_t resolutions[] = {32U,128U,256U}, samples[] = {32U,128U,256U};
    sulfur_graphics_lighting lighting = {0};
    double elapsed = 0;
    sulfur_status status = frames(target, quad, &lighting, model, &elapsed);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    printf("environment disabled: %.3f ms/frame\n", elapsed);
    puts("env columns: face diffuse samples initial_ms regenerate_ms conversion_ms diffuse_ms specular_ms brdf_ms cached_brdf_ms image_bytes shared_brdf_bytes median_frame_ms");
    for (size_t r = 0U; r < 3U && status == SULFUR_STATUS_SUCCESS; ++r) {
        for (size_t q = 0U; q < 3U && status == SULFUR_STATUS_SUCCESS; ++q) {
            const sulfur_graphics_environment_quality quality = {.face_size = resolutions[r],
                .diffuse_size = resolutions[r] / 8U, .diffuse_samples = samples[q], .specular_samples = samples[q]};
            const uint64_t start = now();
            status = sulfur_graphics_environment_create(context, &source, &quality, &lighting.environment_map);
            if (status != SULFUR_STATUS_SUCCESS) break;
            const double initial = (now() - start) * 1e-6;
            sulfur_graphics_environment_stats stats, cached;
            status = sulfur_graphics_environment_get_stats(lighting.environment_map, &stats);
            const uint64_t regenerate = now();
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_environment_replace(lighting.environment_map, &source, &quality);
            const double regen_ms = (now() - regenerate) * 1e-6;
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_environment_get_stats(lighting.environment_map, &cached);
            if (status == SULFUR_STATUS_SUCCESS) status = frames(target, quad, &lighting, model, &elapsed);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("%u %u %u %.3f %.3f %.3f %.3f %.3f %.3f %.3f %" PRIu64 " %" PRIu64 " %.3f\n",
                    quality.face_size, quality.diffuse_size, quality.diffuse_samples, initial, regen_ms,
                    stats.conversion_ms, stats.diffuse_ms, stats.specular_ms, stats.brdf_ms, cached.brdf_ms,
                    stats.image_bytes, stats.shared_brdf_bytes, elapsed);
            }
            const sulfur_status end = sulfur_graphics_environment_destroy(lighting.environment_map);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
            lighting.environment_map = NULL;
        }
    }
    return status;
}

static sulfur_status large_world(sulfur_graphics_target *target, sulfur_graphics_geometry *quad)
{
    enum { OBJECTS = 128 };
    sulfur_scene_node nodes[OBJECTS];
    sulfur_graphics_lit_material material;
    sulfur_status status = sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    material.surface.diffuse = (sulfur_vec3f){.7f, .4f, .2f};
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .color = {1,1,1},
        .intensity = 1.f, .enabled = true};
    const sulfur_graphics_lighting lighting = {.lights = &light, .light_count = 1};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_vec3f scale = {.045f, .075f, 1.f};
    for (uint32_t i = 0U; i < OBJECTS; ++i) {
        nodes[i] = sulfur_scene_node_default();
        const sulfur_vec3f point = {(float)(i % 16U) / 8.f - .9375f, (float)(i / 16U) / 4.f - .875f, .5f};
        nodes[i].local = sulfur_mat4f_mul(sulfur_transform_translation_f32(point), sulfur_transform_scale_f32(scale));
    }
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = OBJECTS};
    sulfur_scene_instance *instance = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(&asset, &instance);
    }
    float *reference = malloc((size_t)SIDE * SIDE * 4U * sizeof(*reference));
    float *pixels = malloc((size_t)SIDE * SIDE * 4U * sizeof(*pixels));
    if (reference == NULL || pixels == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (unsigned distant = 0U; distant < 2U && status == SULFUR_STATUS_SUCCESS; ++distant) {
        uint64_t measured[REPEATS];
        const sulfur_vec3d origin = {distant * 1e12, distant * -1e12, distant * 1e12};
        if (distant != 0U) {
            status = sulfur_scene_instance_set_root_f64(instance, sulfur_transform_translation_f64(origin));
        }
        for (unsigned repeat = 0U; repeat <= REPEATS && status == SULFUR_STATUS_SUCCESS; ++repeat) {
            const uint64_t started = now();
            status = sulfur_scene_instance_update(instance);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_begin(target, SIDE, SIDE, 1U);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            status = sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1});
            for (uint32_t i = 0U; i < OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
                sulfur_mat4f model;
                status = sulfur_scene_instance_get_render_transform(instance, i, origin, &model);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_spatial_lit(target, quad, &material, &lighting, model, identity,
                        identity, (sulfur_graphics_depth_state){0});
                }
            }
            const sulfur_status ended = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = ended;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_target_wait(target);
            }
            if (repeat > 0U) {
                measured[repeat - 1U] = now() - started;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_read_rgba32f(target, distant != 0U ? pixels : reference, SIDE * SIDE * 4U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            qsort(measured, REPEATS, sizeof(*measured), compare);
            printf("large-world %u draws, origin %.0f, %.3f ms median including submit and wait, %u readback bytes\n",
                OBJECTS, origin.x, measured[REPEATS / 2U] * 1e-6, (unsigned)(SIDE * SIDE * 4U * sizeof(float)));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        bool shaded = false;
        for (size_t i = 0U; i < (size_t)SIDE * SIDE * 4U; i += 4U) {
            shaded |= reference[i] > 0.f;
        }
        if (!shaded || memcmp(reference, pixels, SIDE * SIDE * 4U * sizeof(*pixels)) != 0) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            puts("large-world near and far pixels match");
        }
    }
    free(reference);
    free(pixels);
    sulfur_scene_instance_destroy(instance);
    return status;
}

int main(int argc, char **argv)
{
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--large-world") != 0)) {
        return 2;
    }
    const bool worlds = argc == 2;
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    const float positions[] = {-1,-1,1,-1,1,1,-1,1};
    const float normals[] = {0,0,1,0,0,1,0,0,1,0,0,1};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_graphics_geometry_desc geometry = {.positions = positions, .position_components = 2U,
        .normals = normals, .indices = indices, .index_count = 6U, .vertex_count = 4U};
    sulfur_status status = sulfur_graphics_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create_hdr(context, SIDE, SIDE, &target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_create(context, &geometry, &quad);
    if (status == SULFUR_STATUS_SUCCESS && worlds) status = large_world(target, quad);
    if (status == SULFUR_STATUS_SUCCESS && !worlds) status = area_cases(target, quad);
    if (status == SULFUR_STATUS_SUCCESS && !worlds) status = environment_cases(context, target, quad);
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) (void)sulfur_graphics_geometry_destroy(quad);
    if (context != NULL) (void)sulfur_graphics_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "%s\n", sulfur_status_string(status));
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
