#define _POSIX_C_SOURCE 200809L
#include <sulfur/graphics.h>

#include <inttypes.h>
#include <stdio.h>
#include <time.h>

enum { SIZE = 256, MAX_CASTERS = 256, MAX_LIGHTS = 4, MAX_VIEWS = 12, WARMUP = 3, SAMPLES = 12 };

typedef struct shadow_case {
    unsigned casters, lights, cascades, resolution, radius;
    bool cached;
} shadow_case;

static uint64_t now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static sulfur_status run_case(sulfur_graphics_context *context, sulfur_graphics_target *target,
    sulfur_graphics_geometry *quad, const shadow_case *scenario)
{
    const unsigned view_count = scenario->lights * scenario->cascades;
    sulfur_graphics_target *atlas = NULL;
    uint64_t bytes = 0U;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    sulfur_graphics_shadow_camera camera = {.view = identity, .near_plane = .25f, .far_plane = 10.f,
        .split_balance = .47f, .transition_fraction = .12f};
    sulfur_status status = sulfur_transform_orthographic_f32(-2.f, 2.f, -2.f, 2.f, camera.near_plane,
        camera.far_plane, &camera.projection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_light lights[MAX_LIGHTS];
    sulfur_graphics_shadow_view views[MAX_VIEWS] = {0};
    const size_t light_count = scenario->lights != 0U ? scenario->lights : 1U;
    for (size_t i = 0U; i < light_count; ++i) {
        lights[i] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true,
            .color = {1, 1, 1}, .intensity = .9f, .direction = {.18f * (float)i, -.2f, -1.f},
            .first_shadow_view = (uint32_t)i * scenario->cascades, .shadow_view_count = scenario->cascades,
            .shadow_filter = scenario->radius == 0U ? SULFUR_GRAPHICS_SHADOW_HARD : SULFUR_GRAPHICS_SHADOW_PCF,
            .shadow_update = scenario->cached ? SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED : SULFUR_GRAPHICS_SHADOW_EVERY_FRAME,
            .shadow_resolution = scenario->resolution, .shadow_intensity = 1.f, .shadow_filter_radius = scenario->radius,
            .shadow_depth_bias = .001f};
        if (view_count != 0U) {
            status = sulfur_graphics_shadow_views(&lights[i], &camera, NULL, views + lights[i].first_shadow_view,
                scenario->cascades);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    sulfur_graphics_lighting lighting = {.lights = lights, .light_count = light_count,
        .shadow_view_count = view_count, .shadow_views = views};
    if (view_count != 0U) {
        const uint32_t width = (view_count < 4U ? view_count : 4U) * scenario->resolution;
        const uint32_t height = ((view_count + 3U) / 4U) * scenario->resolution;
        status = sulfur_graphics_shadow_pack(width, height, views, view_count);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_atlas_create(context, width, height, 0, &atlas);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_atlas_memory(atlas, &bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_get_texture(atlas, &lighting.shadow_atlas);
        }
    }
    sulfur_graphics_shadow_caster casters[MAX_CASTERS];
    for (unsigned i = 0U; i < scenario->casters; ++i) {
        const sulfur_vec3f translation = {-.19f * (float)(i % 16U) + 1.5f,
            .19f * (float)(i / 16U) - 1.5f, -3.f + (float)(i % 7U) * .17f};
        casters[i] = (sulfur_graphics_shadow_caster){.geometry = quad, .model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32(translation), sulfur_transform_scale_uniform_f32(.085f))};
    }
    sulfur_graphics_lit_material material;
    (void)sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR);
    const sulfur_mat4f receiver = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -4}),
        sulfur_transform_scale_uniform_f32(2.f));
    uint64_t generation_ns = 0U, material_ns = 0U;
    for (unsigned i = 0U; i < WARMUP + SAMPLES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint64_t start = now();
        if (atlas != NULL) {
            status = sulfur_graphics_shadow_render(atlas, views, view_count, casters, scenario->casters);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_target_wait(atlas);
            }
        }
        const uint64_t shaded_start = now();
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_begin(target, SIZE, SIZE, 1U);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_graphics_draw_spatial_lit(target, quad, &material, &lighting, receiver,
            identity, camera.projection, (sulfur_graphics_depth_state){0});
        const sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
        if (i >= WARMUP && status == SULFUR_STATUS_SUCCESS) {
            generation_ns += shaded_start - start;
            material_ns += now() - shaded_start;
        }
    }
    sulfur_graphics_target_destroy(atlas);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%7u %6u %8u %10u %7u %11s %13.3f %12.3f %12" PRIu64 "\n", scenario->casters,
            scenario->lights, scenario->cascades, scenario->resolution, scenario->radius,
            view_count == 0U ? "none" : scenario->cached ? "cached" : "regenerated",
            (double)generation_ns / (SAMPLES * 1e6), (double)material_ns / (SAMPLES * 1e6), bytes);
    }
    return status;
}

int main(void)
{
    const shadow_case scenarios[] = {{0,0,0,0,0,false}, {16,1,1,128,0,false}, {64,1,1,128,0,false},
        {256,1,1,128,0,false}, {64,1,1,512,0,false}, {64,1,1,512,2,false}, {64,1,1,512,4,false},
        {64,4,1,512,0,false}, {64,4,3,512,0,false}, {64,4,3,512,0,true}};
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_status status = sulfur_graphics_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const float positions[] = {-1,-1,0, 1,-1,0, 1,1,0, -1,1,0};
        const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
        const uint32_t indices[] = {0,1,2, 0,2,3};
        const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 3, .vertex_count = 4,
            .indices = indices, .index_count = 6, .normals = normals};
        status = sulfur_graphics_geometry_create(context, &desc, &quad);
    }
    puts("Shadow generation and PBR material draw wall times including Vulkan completion");
    puts("Casters Lights Cascades Resolution Radius      Policy Generation ms  Material ms  Atlas bytes");
    for (size_t i = 0U; i < sizeof(scenarios) / sizeof(scenarios[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = run_case(context, target, quad, &scenarios[i]);
    }
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) {
        const sulfur_status cleanup = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    if (context != NULL) {
        const sulfur_status cleanup = sulfur_graphics_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Shadow benchmark failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
