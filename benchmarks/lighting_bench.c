#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#include <sulfur/graphics_mesh.h>
#include <sulfur/memory.h>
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
    if (sulfur_monotonic_time(&t) != 0) return 0U;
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
        nodes[i].local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(point), sulfur_transform_scale_f32(scale));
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

static sulfur_status shared_appearance(sulfur_graphics_context *context, sulfur_graphics_target *target)
{
    enum { MATERIALS = 192, OCCURRENCES = 384, NODES = 2 * OCCURRENCES, ITERATIONS = 20, DRAWN = 24 };
    sulfur_mesh_material *materials = calloc(MATERIALS, sizeof(*materials));
    sulfur_scene_node *nodes = calloc(NODES, sizeof(*nodes));
    uint32_t *bindings = calloc(OCCURRENCES, sizeof(*bindings));
    sulfur_graphics_mesh **variants = calloc(OCCURRENCES, sizeof(*variants));
    sulfur_status status = materials != NULL && nodes != NULL && bindings != NULL && variants != NULL ?
        SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_mesh *mesh = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_environment *environment_map = NULL;
    sulfur_image *image = NULL;
    sulfur_device *device = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_get_device(context,&device);
    static const uint8_t image_bytes[] = "P6\n2 2\n255\n" "\x80\xc0\xf0\xac\x77\x55\x32\x98\xbe\xcf\x68\x8c";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_decode_memory(image_bytes,sizeof(image_bytes)-1U,0U,0U,&image);
    }
    const sulfur_mesh_image texture = {.image = image};
    const sulfur_vec3f positions[] = {{-.95f,-.95f,0},{.95f,-.95f,0},{.95f,.95f,0},{-.95f,.95f,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1}};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{1,1},{0,1}};
    const uint32_t indices[] = {0,1,2,0,2,3}, slot = 0U;
    const sulfur_mesh_section section = {.topology=SULFUR_MESH_TRIANGLES,.index_count=6U,.material=0U};
    const sulfur_scene_mesh geometry = {.geometry = {.positions=positions,.normals=normals,.texcoords=uv,
        .vertex_count=4U,.indices=indices,.index_count=6U,.sections=&section,.section_count=1U,.materials=materials,
        .material_count=MATERIALS,.images=&texture,.image_count=1U},.material_slots=&slot};
    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    light.scope = SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    light.position.z = 2.;
    const sulfur_environment_source sky = {.color={.9f,.7f,.5f}};
    sulfur_scene_environment environment = sulfur_scene_environment_default(&sky);
    environment.quality = (sulfur_environment_quality){.face_size=16U,.diffuse_size=4U,.diffuse_samples=32U,.specular_samples=64U};
    const sulfur_scene_asset asset = {.nodes=nodes,.node_count=NODES,.meshes=&geometry,.mesh_count=1U,
        .lights=&light,.light_count=1U,.materials=materials,.material_count=MATERIALS,.material_images=&texture,
        .material_image_count=1U,.environment=&environment,.unit_meters=1.};
    for (uint32_t i = 0U; i < MATERIALS && status == SULFUR_STATUS_SUCCESS; ++i) {
        materials[i] = sulfur_mesh_material_default(i%2U == 0U ? SULFUR_SHADING_PBR : SULFUR_SHADING_TRADITIONAL);
        materials[i].diffuse_map.image = 0U;
        materials[i].diffuse = (sulfur_vec3f){1.f,.5f+(float)(i%24U)/48.f,.75f};
    }
    for (uint32_t i = 0U; i < OCCURRENCES && status == SULFUR_STATUS_SUCCESS; ++i) {
        nodes[2U*i] = sulfur_scene_node_default();
        nodes[2U*i].mesh = 0U;
        bindings[i] = i%MATERIALS;
        nodes[2U*i].materials = &bindings[i];
        nodes[2U*i].material_count = 1U;
        nodes[2U*i+1U] = sulfur_scene_node_default();
        nodes[2U*i+1U].parent = 2U*i;
        nodes[2U*i+1U].light = 0U;
    }
    sulfur_memory_stats before = {0}, uploaded = {0}, prepared = {0}, after = {0};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&before);
    const uint64_t upload_start = now();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_mesh_create(context,&geometry.geometry,&mesh);
    const uint64_t upload_time = now() - upload_start;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&uploaded);
    const uint64_t prepare_start = now();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(&asset,&instance);
    for (uint32_t i = 0U; i < OCCURRENCES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_material *material = &materials[bindings[i]];
        if (i%4U == 0U) {
            sulfur_mesh_material independent = *material;
            independent.diffuse.z = .3f;
            status = sulfur_scene_instance_set_occurrence_material(instance,2U*i,0U,&independent);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_mesh_create_occurrence_variant(mesh,instance,2U*i,&variants[i]);
    }
    const uint64_t prepare_time = now() - prepare_start;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_environment_create(context,instance,&environment_map);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&prepared);
    uint64_t material_ns = 0U, dynamic_light_ns = 0U, static_light_ns = 0U, environment_ns = 0U;
    sulfur_graphics_light light_buffer[DRAWN];
    sulfur_graphics_scene_light_cache cached[DRAWN] = {0};
    sulfur_graphics_lighting environment_lighting = {0};
    for (uint32_t i = 0U; i < DRAWN; ++i) {
        cached[i].lights = &light_buffer[i];
        cached[i].capacity = 1U;
    }
    for (unsigned repeat = 0U; repeat < ITERATIONS && status == SULFUR_STATUS_SUCCESS; ++repeat) {
        uint64_t start = now();
        const float factor = (float)repeat / (float)ITERATIONS;
        for (uint32_t i = 0U; i < MATERIALS && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_mesh_material edit = materials[i];
            edit.pbr.roughness = factor;
            edit.diffuse.x = .5f + .5f*factor;
            status = sulfur_scene_instance_set_shared_material(instance,i,&edit);
        }
        for (uint32_t i = 0U; i < OCCURRENCES && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (variants[i] == NULL) {
                status = sulfur_graphics_mesh_create_occurrence_variant(mesh,instance,2U*i,&variants[i]);
            } else {
                status = sulfur_graphics_mesh_update_occurrence_variant(variants[i],instance,2U*i);
            }
        }
        material_ns += now() - start;
        start = now();
        sulfur_scene_light edit = light;
        edit.intensity = .75f + factor;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_light(instance,0U,&edit);
        for (uint32_t i = 0U; i < DRAWN && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_graphics_scene_lights_update(instance,2U*i,(sulfur_vec3d){0},&cached[i]);
            if (status == SULFUR_STATUS_SUCCESS && cached[i].count != 1U) status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        dynamic_light_ns += now() - start;
        start = now();
        for (uint32_t i = 0U; i < DRAWN && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_graphics_scene_lights_update(instance,2U*i,(sulfur_vec3d){0},&cached[i]);
        }
        static_light_ns += now() - start;
        start = now();
        environment.settings.intensity = .6f + factor;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_environment(instance,&environment);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_environment_lighting(instance,environment_map,&environment_lighting);
        }
        environment_ns += now() - start;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&after);
    if (status == SULFUR_STATUS_SUCCESS && (after.uploaded_bytes != prepared.uploaded_bytes ||
        after.active_allocations != prepared.active_allocations || after.allocated_bytes != prepared.allocated_bytes)) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t times[REPEATS];
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    for (unsigned repeat = 0U; repeat <= REPEATS && status == SULFUR_STATUS_SUCCESS; ++repeat) {
        const uint64_t start = now();
        status = sulfur_graphics_begin(target,SIDE,SIDE,1U);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const sulfur_mat4f scale = sulfur_transform_scale_f32((sulfur_vec3f){1.f/6.f,.25f,1.f});
        for (uint32_t i = 0U; i < DRAWN && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_graphics_lighting lighting = environment_lighting;
            lighting.lights = cached[i].lights;
            lighting.light_count = cached[i].count;
            const sulfur_vec3f offset = {((float)(i%6U)-2.5f)/3.f,((float)(i/6U)-1.5f)*.5f,0.f};
            const sulfur_graphics_mesh_draw draw = {.view=identity,
                .projection=sulfur_mat4f_multiply(sulfur_transform_translation_f32(offset),scale),.lighting=&lighting};
            status = sulfur_graphics_draw_scene_mesh(target,variants[i],instance,2U*i,(sulfur_vec3d){0},&draw);
        }
        const sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
        if (repeat != 0U) times[repeat-1U] = now() - start;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint64_t device_bytes;
        sulfur_scene_stats scene_stats;
        sulfur_graphics_environment_stats env_stats;
        status = sulfur_graphics_mesh_get_allocation(mesh,&device_bytes);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_stats(instance,&scene_stats);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_environment_get_stats(environment_map,&env_stats);
        qsort(times,REPEATS,sizeof(times[0]),compare);
        if (status == SULFUR_STATUS_SUCCESS) {
            const double ms = 1e-6 / ITERATIONS;
            printf("%u materials, %u mesh/light occurrences, %u independent overrides, %u draws/frame\n",
                MATERIALS,OCCURRENCES,OCCURRENCES/4U,DRAWN);
            printf("upload %.3f ms; initial Scene and material preparation %.3f ms; median frame %.3f ms\n",
                upload_time*1e-6,prepare_time*1e-6,times[REPEATS/2U]*1e-6);
            printf("updates %.3f ms materials, %.3f ms scoped lights, %.3f µs cached lights, %.3f µs environment\n",
                material_ns*ms,dynamic_light_ns*ms,static_light_ns*ms*1e3,environment_ns*ms*1e3);
            printf("host Scene %zu B; mesh device %" PRIu64 " B; buffer upload %" PRIu64 " B; buffer allocation delta %u\n",
                scene_stats.owned_instance_bytes,device_bytes,uploaded.uploaded_bytes-before.uploaded_bytes,
                uploaded.active_allocations-before.active_allocations);
            printf("environment %" PRIu64 " B; convert %.3f ms, diffuse %.3f ms, specular %.3f ms; edit uploads and allocations zero\n",
                env_stats.image_bytes,env_stats.conversion_ms,env_stats.diffuse_ms,env_stats.specular_ms);
        }
    }
    if (environment_map != NULL) (void)sulfur_graphics_environment_destroy(environment_map);
    if (variants != NULL) {
        for (uint32_t i = 0U; i < OCCURRENCES; ++i) {
            if (variants[i] != NULL) (void)sulfur_graphics_mesh_destroy(variants[i]);
        }
    }
    if (mesh != NULL) (void)sulfur_graphics_mesh_destroy(mesh);
    sulfur_scene_instance_destroy(instance);
    sulfur_image_destroy(image);
    free(variants);
    free(bindings);
    free(nodes);
    free(materials);
    return status;
}

static sulfur_status material_textures(sulfur_graphics_context *context, sulfur_graphics_target *target, const char *path)
{
    sulfur_image *image = NULL;
    uint64_t decoding[REPEATS];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < REPEATS && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_image_destroy(image);
        const uint64_t start = now();
        status = sulfur_image_load_file(path, NULL, &image);
        decoding[i] = now() - start;
    }
    sulfur_image_information info;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_image_get_information(image, &info);
    if (status == SULFUR_STATUS_SUCCESS) {
        qsort(decoding, REPEATS, sizeof(*decoding), compare);
        printf("%u x %u, %zu decoded pixel bytes, median file load and decode %.3f ms\n",
            info.width, info.height, info.byte_count, decoding[REPEATS / 2] * 1e-6);
    }
    const sulfur_vec3f positions[] = {{-1,-1,0}, {1,-1,0}, {1,1,0}, {-1,1,0}};
    const sulfur_vec2f coordinates[] = {{0,0}, {64,0}, {64,64}, {0,64}};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .material = 0, .index_count = 6};
    const sulfur_mesh_image pixels = {.image = image};
    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    sulfur_mesh_asset asset = {.positions = positions, .texcoords = coordinates, .vertex_count = 4,
        .indices = indices, .index_count = 6, .sections = &section, .section_count = 1,
        .materials = &material, .material_count = 1, .images = &pixels};
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_mesh_draw draw = {.view = identity, .projection = identity};
    const char *modes[] = {"untextured", "base-level texture", "mipmapped texture"};
    for (unsigned mode = 0; mode < 3 && status == SULFUR_STATUS_SUCCESS; ++mode) {
        material.diffuse_map.image = mode != 0 ? 0 : UINT32_MAX;
        material.diffuse_map.sampler.mipmapped = mode == 2;
        asset.image_count = mode != 0;
        sulfur_graphics_mesh *mesh = NULL;
        uint64_t upload[REPEATS], record[REPEATS], frame[REPEATS];
        for (unsigned repeat = 0; repeat <= REPEATS && status == SULFUR_STATUS_SUCCESS; ++repeat) {
            if (mesh != NULL) status = sulfur_graphics_mesh_destroy(mesh);
            if (status != SULFUR_STATUS_SUCCESS) break;
            const uint64_t start = now();
            status = sulfur_graphics_mesh_create(context, &asset, &mesh);
            if (repeat != 0) upload[repeat - 1] = now() - start;
            if (status != SULFUR_STATUS_SUCCESS) break;
            status = sulfur_graphics_begin(target, SIDE, SIDE, 1);
            if (status != SULFUR_STATUS_SUCCESS) break;
            const uint64_t recorded = now();
            status = sulfur_graphics_draw_mesh(target, mesh, &draw);
            const uint64_t submitted = now();
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
            if (repeat != 0) {
                record[repeat - 1] = submitted - recorded;
                frame[repeat - 1] = now() - submitted;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            uint64_t bytes;
            status = sulfur_graphics_mesh_get_allocation(mesh, &bytes);
            qsort(upload, REPEATS, sizeof(*upload), compare);
            qsort(record, REPEATS, sizeof(*record), compare);
            qsort(frame, REPEATS, sizeof(*frame), compare);
            printf("%s, %" PRIu64 " GPU bytes, upload %.3f ms, record %.3f ms, prepare/submit/wait %.3f ms\n",
                modes[mode], bytes, upload[REPEATS / 2] * 1e-6, record[REPEATS / 2] * 1e-6, frame[REPEATS / 2] * 1e-6);
        }
        if (mesh != NULL) (void)sulfur_graphics_mesh_destroy(mesh);
    }
    sulfur_image_destroy(image);
    return status;
}

int main(int argc, char **argv)
{
    const bool worlds = argc == 2 && strcmp(argv[1], "--large-world") == 0;
    const bool scene = argc == 2 && strcmp(argv[1], "--scene") == 0;
    const bool textures = argc == 3 && strcmp(argv[1], "--material-textures") == 0;
    if (argc != 1 && !worlds && !scene && !textures) return 2;
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    const float positions[] = {-1,-1,1,-1,1,1,-1,1};
    const float normals[] = {0,0,1,0,0,1,0,0,1,0,0,1};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_graphics_geometry_description geometry = {.positions = positions, .position_components = 2U,
        .normals = normals, .indices = indices, .index_count = 6U, .vertex_count = 4U};
    sulfur_status status = sulfur_graphics_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create_hdr(context, SIDE, SIDE, &target);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_create(context, &geometry, &quad);
    if (status == SULFUR_STATUS_SUCCESS && worlds) status = large_world(target, quad);
    if (status == SULFUR_STATUS_SUCCESS && scene) status = shared_appearance(context,target);
    if (status == SULFUR_STATUS_SUCCESS && textures) status = material_textures(context, target, argv[2]);
    if (status == SULFUR_STATUS_SUCCESS && argc == 1) status = area_cases(target, quad);
    if (status == SULFUR_STATUS_SUCCESS && argc == 1) status = environment_cases(context, target, quad);
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) (void)sulfur_graphics_geometry_destroy(quad);
    if (context != NULL) (void)sulfur_graphics_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "%s\n", sulfur_status_string(status));
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
