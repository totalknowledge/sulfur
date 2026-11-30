#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <string.h>

static sulfur_mat4f object_model(sulfur_vec3f position, sulfur_vec3f scale, float yaw)
{
    return sulfur_transform_compose_f32(
        sulfur_transform_translation_f32(position),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(yaw),
            sulfur_transform_scale_f32(scale)));
}

static void build_shadow_scene_objects(const geom_shared *shared, const geom_shadows_demo *demo,
    float time, sulfur_mat4f matrices[GEOM_SHADOW_OBJECTS],
    sulfur_graphics_lit_material materials[GEOM_SHADOW_OBJECTS],
    sulfur_graphics_shadow_caster casters[GEOM_SHADOW_OBJECTS])
{
    static const sulfur_graphics_shading_model shading[GEOM_SHADOW_OBJECTS] = {
        SULFUR_GRAPHICS_SHADING_PBR,
        SULFUR_GRAPHICS_SHADING_PBR,
        SULFUR_GRAPHICS_SHADING_TRADITIONAL,
        SULFUR_GRAPHICS_SHADING_PBR,
        SULFUR_GRAPHICS_SHADING_TRADITIONAL,
    };
    static const sulfur_vec3f colors[GEOM_SHADOW_OBJECTS] = {
        {.9f, .9f, .92f},
        {.92f, .59f, .3f},
        {.38f, .72f, .72f},
        {1.f, 1.f, 1.f},
        {.79f, .41f, .47f},
    };

    for (size_t i = 0U; i < GEOM_SHADOW_OBJECTS; ++i) {
        (void)sulfur_graphics_lit_material_init(&materials[i], shading[i]);
        materials[i].surface.diffuse = colors[i];
    }
    materials[0].receive_shadows = demo->receive_floor;
    materials[0].surface.diffuse_map = (sulfur_graphics_material_map){
        shared->checker, SULFUR_GRAPHICS_FILTER_NEAREST,
    };
    materials[0].surface.diffuse_sampling = (sulfur_graphics_map_sampling){
        .repeat = true, .transform = true, .scale = {6.f, 6.f},
    };
    materials[1].metallic = .32f;
    materials[1].roughness = .28f;
    materials[2].surface.properties.traditional.specular = (sulfur_vec3f){.42f, .48f, .5f};
    materials[3].surface.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    materials[3].surface.double_sided = true;
    materials[3].surface.diffuse_map = (sulfur_graphics_material_map){
        shared->cutout, SULFUR_GRAPHICS_FILTER_NEAREST,
    };

    matrices[0] = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.f, -1.f, 0.f}),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_x_f32(-.5f * SULFUR_MATH_PI_F32),
            sulfur_transform_scale_uniform_f32(5.f)));
    matrices[1] = object_model((sulfur_vec3f){.95f * sinf(time), -.04f, .6f},
        (sulfur_vec3f){.62f, .85f, .62f}, .76f * time);
    matrices[2] = object_model((sulfur_vec3f){-2.1f, -.46f, -1.3f},
        (sulfur_vec3f){.72f, .54f, .68f}, .3f);
    matrices[3] = object_model((sulfur_vec3f){2.f, .16f, -.65f},
        (sulfur_vec3f){.83f, 1.13f, 1.f}, -.44f);
    matrices[4] = object_model((sulfur_vec3f){.2f, -.68f, -2.7f},
        (sulfur_vec3f){.67f, .32f, .67f}, 0.f);

    for (size_t i = 0U; i < GEOM_SHADOW_OBJECTS; ++i) {
        casters[i] = (sulfur_graphics_shadow_caster){
            .geometry = (i == 0U || i == 3U) ? shared->plane_3d : shared->cube_non_indexed,
            .model = matrices[i],
            .material = &materials[i].surface,
            .skip = (i == 0U) || (i == 1U && !demo->cast_cube),
        };
    }
}

void geom_shadows_init_defaults(geom_shadows_demo *demo)
{
    *demo = (geom_shadows_demo){
        .shadows_enabled = true,
        .cast_cube = true,
        .receive_floor = true,
        .atlas_visible = true,
        .lights = {true, true, true},
        .light_preset = 0U,
        .quality_preset = 0U,
        .resolution = 256U,
        .radius = 1U,
        .cascades = 3U,
        .depth_bias = .0006f,
        .normal_bias = .025f,
        .update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED,
    };
}

sulfur_status geom_shadows_prepare(sulfur_graphics_context *graphics, geom_shadows_demo *demo)
{
    if (demo->atlas == NULL) {
        const sulfur_status status = sulfur_graphics_shadow_atlas_create(graphics,
            GEOM_SHADOW_ATLAS_SIZE, GEOM_SHADOW_ATLAS_SIZE,
            UINT64_C(24) * 1024U * 1024U, &demo->atlas);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    demo->active = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status geom_shadows_render_atlas(sulfur_graphics_context *graphics, const geom_shared *shared,
    geom_shadows_demo *demo, float width, float height, float time,
    sulfur_graphics_light lights_out[4], sulfur_graphics_shadow_view views_out[11],
    size_t *view_count_out, sulfur_mat4f *view_mat_out, sulfur_mat4f *proj_mat_out)
{
    *view_count_out = 0U;
    *view_mat_out = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.f, -.25f, -8.6f}),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_x_f32(.56f),
            sulfur_transform_rotate_y_f32(-.2f)));

    sulfur_graphics_shadow_camera camera = {
        .view = *view_mat_out,
        .near_plane = .5f,
        .far_plane = 30.f,
        .transition_fraction = .13f,
        .split_balance = .05f,
    };
    sulfur_status status = sulfur_transform_perspective_f32(.88f, width / height,
        camera.near_plane, camera.far_plane, &camera.projection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *proj_mat_out = camera.projection;

    lights_out[0] = (sulfur_graphics_light){
        .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
        .enabled = true,
        .color = {.78f, .85f, 1.f},
        .intensity = .34f,
    };
    lights_out[1] = (sulfur_graphics_light){
        .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
        .enabled = demo->lights[0],
        .color = {1.f, .91f, .74f},
        .intensity = 1.2f,
        .direction = {-.65f, -1.f, -.48f},
        .shadow_view_count = demo->cascades,
        .shadow_distance = 18.f,
    };
    lights_out[2] = (sulfur_graphics_light){
        .type = SULFUR_GRAPHICS_LIGHT_POINT,
        .enabled = demo->lights[1],
        .color = {.35f, .76f, 1.f},
        .intensity = 13.f,
        .position = {-2.5f + .5f * cosf(time) + demo->light_x, 1.9f, .8f},
        .range = 8.f,
        .shadow_view_count = 6U,
    };
    lights_out[3] = (sulfur_graphics_light){
        .type = SULFUR_GRAPHICS_LIGHT_SPOT,
        .enabled = demo->lights[2],
        .color = {1.f, .38f, .25f},
        .intensity = 28.f,
        .position = {2.7f + demo->light_x, 3.2f, 2.5f},
        .direction = {-.34f + demo->light_angle, -.9f, -.65f + .2f * sinf(time)},
        .inner_cone = .31f,
        .outer_cone = .64f,
        .range = 12.f,
        .shadow_view_count = 1U,
    };

    memset(views_out, 0, sizeof(sulfur_graphics_shadow_view) * 11U);
    size_t total_views = 0U;
    for (size_t i = 1U; i < 4U; ++i) {
        sulfur_graphics_light *light = &lights_out[i];
        if (!demo->shadows_enabled || !light->enabled) {
            light->shadow_view_count = 0U;
            continue;
        }
        light->first_shadow_view = (uint32_t)total_views;
        light->shadow_resolution = demo->resolution;
        light->shadow_near = .12f;
        light->shadow_intensity = .92f;
        light->shadow_depth_bias = demo->depth_bias;
        light->shadow_normal_bias = demo->normal_bias;
        light->shadow_filter = demo->radius > 0U ?
            SULFUR_GRAPHICS_SHADOW_PCF : SULFUR_GRAPHICS_SHADOW_HARD;
        light->shadow_filter_radius = demo->radius;
        light->shadow_update = demo->update;
        status = sulfur_graphics_shadow_views(light, i == 1U ? &camera : NULL, NULL,
            views_out + light->first_shadow_view, light->shadow_view_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        total_views += light->shadow_view_count;
    }

    if (total_views != 0U) {
        if (demo->atlas == NULL) {
            status = geom_shadows_prepare(graphics, demo);
        }
        if (status == SULFUR_STATUS_SUCCESS && demo->invalidate) {
            status = sulfur_graphics_shadow_invalidate(demo->atlas, NULL);
            demo->invalidate = false;
        }
        sulfur_mat4f matrices[GEOM_SHADOW_OBJECTS];
        sulfur_graphics_lit_material materials[GEOM_SHADOW_OBJECTS];
        sulfur_graphics_shadow_caster casters[GEOM_SHADOW_OBJECTS];
        build_shadow_scene_objects(shared, demo, time, matrices, materials, casters);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_pack(GEOM_SHADOW_ATLAS_SIZE, GEOM_SHADOW_ATLAS_SIZE,
                views_out, total_views);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_render(demo->atlas, views_out, total_views,
                casters, GEOM_SHADOW_OBJECTS);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    *view_count_out = total_views;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status geom_shadows_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_shadows_demo *demo, const sulfur_graphics_light lights[4],
    const sulfur_graphics_shadow_view *views, size_t view_count,
    sulfur_mat4f view_mat, sulfur_mat4f proj_mat, float width, float height, float time)
{
    sulfur_graphics_texture *atlas_tex = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (view_count != 0U && demo->atlas != NULL) {
        status = sulfur_graphics_target_get_texture(demo->atlas, &atlas_tex);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    sulfur_mat4f matrices[GEOM_SHADOW_OBJECTS];
    sulfur_graphics_lit_material materials[GEOM_SHADOW_OBJECTS];
    sulfur_graphics_shadow_caster casters[GEOM_SHADOW_OBJECTS];
    build_shadow_scene_objects(shared, demo, time, matrices, materials, casters);

    const sulfur_graphics_lighting lighting = {
        .lights = lights,
        .light_count = 4U,
        .shadow_atlas = atlas_tex,
        .shadow_views = views,
        .shadow_view_count = view_count,
    };
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    for (size_t i = 0U; i < GEOM_SHADOW_OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_draw_spatial_lit(target, casters[i].geometry,
            &materials[i], &lighting, matrices[i], view_mat, proj_mat, depth);
    }
    if (status == SULFUR_STATUS_SUCCESS && demo->atlas_visible && atlas_tex != NULL) {
        const float size = fminf(width * .26f, (height - (float)GEOM_HEADER_HEIGHT) * .44f);
        status = sulfur_graphics_draw_shadow_atlas(target, width - size - 18.f,
            (float)GEOM_HEADER_HEIGHT + 12.f, size, size, atlas_tex);
    }
    return status;
}

sulfur_status geom_shadows_destroy(geom_shadows_demo *demo)
{
    if (demo->atlas != NULL) {
        sulfur_graphics_target_destroy(demo->atlas);
        demo->atlas = NULL;
    }
    demo->active = false;
    return SULFUR_STATUS_SUCCESS;
}
