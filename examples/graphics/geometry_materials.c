#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <string.h>

enum { MAT_CARDS = 16 };

static const sulfur_graphics_color card_ink = {.92f, .96f, 1.f, 1.f};

sulfur_status geom_materials_prepare(sulfur_graphics_context *graphics, bool pbr_mode,
    bool headless, geom_materials_demo *demo)
{
    *demo = (geom_materials_demo){
        .shape_index = 0U,
        .tone_map = SULFUR_GRAPHICS_TONE_MAP_ACES,
        .spot_inner = .18f,
        .spot_outer = .43f,
        .spot_range = 3.1f,
        .fill_lights = true,
        .pbr_mode = pbr_mode,
    };
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (pbr_mode) {
        status = sulfur_graphics_offscreen_target_create_hdr(graphics,
            GEOM_DEFAULT_WIDTH, GEOM_DEFAULT_HEIGHT, &demo->hdr_target);
        if (status == SULFUR_STATUS_UNSUPPORTED && !headless) {
            demo->pbr_mode = false;
            status = SULFUR_STATUS_SUCCESS;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->active = true;
    } else {
        (void)geom_materials_destroy(demo);
    }
    return status;
}

static sulfur_status draw_spot_card(sulfur_graphics_target *target, const geom_shared *shared,
    sulfur_graphics_geometry *shape, size_t index, sulfur_mat4f view, sulfur_mat4f projection,
    sulfur_graphics_depth_state depth, const geom_materials_demo *demo, float time, float aspect)
{
    const float inner = fminf(demo->spot_inner, demo->spot_outer);
    const sulfur_graphics_light stationary = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT,
        .enabled = true,
        .color = {1.f, .58f, .33f},
        .intensity = 2.2f,
        .position = {index == 12U ? 0.f : -.45f, .12f, 1.9f},
        .direction = {.09f, -.02f, -1.f},
        .range = demo->spot_range,
        .minimum_distance = .65f,
        .inner_cone = demo->spot_outer,
        .outer_cone = demo->spot_outer,
    };
    const sulfur_graphics_light moving = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT,
        .enabled = true,
        .color = {.29f, .66f, 1.f},
        .intensity = 3.4f,
        .position = {.63f * sinf(time), .17f, 2.15f + .35f * cosf(time)},
        .direction = {.19f * cosf(time), -.12f, -1.f},
        .range = demo->spot_range,
        .minimum_distance = .75f,
        .inner_cone = inner,
        .outer_cone = demo->spot_outer,
    };
    sulfur_graphics_light lights[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = true,
            .color = {1.f, 1.f, 1.f},
            .intensity = .55f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = (index == 14U),
            .color = {.52f, .62f, 1.f},
            .direction = {-.4f, -.5f, -1.f},
            .intensity = .16f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_POINT,
            .enabled = (index == 14U),
            .color = {.36f, .9f, .55f},
            .position = {1.1f, -.3f, 1.1f},
            .intensity = .36f,
        },
        stationary,
        moving,
    };
    lights[3].enabled = (index != 13U);
    lights[4].enabled = (index != 12U);

    sulfur_graphics_material material = shared->materials[index == 14U ? 6U : 1U];
    if (index != 14U) {
        material.diffuse = (sulfur_vec3f){.8f, .8f, .8f};
    }
    if (index == 15U) {
        material.properties.traditional.specular = (sulfur_vec3f){1.f, 1.f, 1.f};
        material.properties.traditional.shininess = .65f;
    }
    const sulfur_mat4f model = index == 15U ? sulfur_mat4f_identity() :
        sulfur_transform_scale_f32((sulfur_vec3f){.5f * aspect, 1.f, 1.f});
    return sulfur_graphics_draw_spatial_material_lights(target,
        index == 15U ? shape : shared->receiver, &material,
        lights, sizeof(lights) / sizeof(lights[0]), model, view, projection, depth);
}

static sulfur_status draw_traditional_grid(sulfur_graphics_target *target,
    const geom_shared *shared, const geom_materials_demo *demo,
    float width, float height, float yaw, float pitch, float time)
{
    static const char *const titles[MAT_CARDS] = {
        "Unlit", "Matte", "Glossy plastic", "Polished highlight",
        "Colored specular", "Emissive", "Diffuse map", "Specular map",
        "Shininess map", "Alpha masked", "Alpha blended", "Overlapping surfaces",
        "Hard spotlight", "Soft spotlight", "Overlapping spots", "Spotlight highlights",
    };
    static const char *const descriptions[MAT_CARDS] = {
        "Uniform surface color", "Diffuse reflection", "Shininess 0.15", "Shininess 0.88",
        "Warm highlight on blue", "Emission without light", "Two-tone surface", "Patterned highlights",
        "Broad and narrow lobes", "Cutouts reveal both sides", "55% opacity", "Opaque, masked & blended",
        "Stationary beam", "Moving beam with falloff", "Multi-light beams on map", "Diffuse & specular spot",
    };

    sulfur_graphics_geometry *shape = shared->shapes[demo->shape_index % GEOM_SHARED_SHAPES];
    const sulfur_graphics_directional_light dir_light = {
        .direction = {-.72f * cosf(time), -.58f, -1.f},
        .color = {1.f, .98f, .94f},
        .ambient_intensity = .50f,
        .diffuse_intensity = .85f,
        .enabled = true,
    };

    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 18.f;
    const float gap = 10.f;
    const float card_w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = (height - top - 16.f - 3.f * gap) / 4.f;
    const sulfur_mat4f tilt = sulfur_transform_compose_f32(
        sulfur_transform_rotate_x_f32(.23f + pitch),
        sulfur_transform_rotate_y_f32(yaw));
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -4.45f});

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < MAT_CARDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = margin + (float)(i % 4U) * (card_w + gap);
        const float y = top + (float)(i / 4U) * (card_h + gap);
        const float vp_h = card_h - 46.f;
        const float aspect = card_w / vp_h;

        status = geom_draw_card_box(target, x, y, card_w, card_h, titles[i], descriptions[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_mat4f proj;
        if (i >= GEOM_SHARED_MATERIALS && i != 15U) {
            status = sulfur_transform_orthographic_f32(-aspect, aspect, -1.f, 1.f, .1f, 30.f, &proj);
        } else {
            status = sulfur_transform_perspective_f32(.63f, aspect, .1f, 30.f, &proj);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        proj = sulfur_transform_compose_f32(
            geom_viewport_matrix(x, y + 26.f, card_w, vp_h, width, height), proj);

        sulfur_graphics_depth_state depth = {
            .test = true,
            .write = (i != 10U),
            .cull = (i == 9U) ? SULFUR_GRAPHICS_CULL_NONE : SULFUR_GRAPHICS_CULL_BACK,
        };
        if (i >= GEOM_SHARED_MATERIALS) {
            status = draw_spot_card(target, shared, shape, i, view, proj, depth,
                demo, time, aspect);
        } else if (i != 11U) {
            status = sulfur_graphics_draw_spatial_material(target, shape,
                &shared->materials[i], i == 5U ? NULL : &dir_light, tilt, view, proj, depth);
        } else {
            static const size_t layers[3] = {11U, 9U, 10U};
            static const sulfur_vec3f offsets[3] = {
                {-.83f, .09f, -.4f}, {0.f, .12f, .05f}, {.77f, -.15f, .5f},
            };
            for (size_t k = 0U; k < 3U && status == SULFUR_STATUS_SUCCESS; ++k) {
                const sulfur_mat4f m = sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32(offsets[k]),
                    sulfur_transform_compose_f32(tilt, sulfur_transform_scale_uniform_f32(.76f)));
                depth.write = (k != 2U);
                depth.cull = (layers[k] == 9U) ?
                    SULFUR_GRAPHICS_CULL_NONE : SULFUR_GRAPHICS_CULL_BACK;
                status = sulfur_graphics_draw_spatial_material(target, shape,
                    &shared->materials[layers[k]], &dir_light, m, view, proj, depth);
            }
        }
    }
    return status;
}

static sulfur_status draw_pbr_card(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_materials_demo *demo, const sulfur_graphics_lighting *lighting, size_t index,
    float x, float y, float w, float h, float total_w, float total_h, float yaw, float pitch)
{
    const sulfur_graphics_color panel = {.13f, .17f, .24f, 1.f};
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, x, y, w, h, 9.f, panel);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float vp_h = h - 26.f;
    sulfur_mat4f proj;
    status = sulfur_transform_perspective_f32(.62f, w / vp_h, .1f, 30.f, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    proj = sulfur_transform_compose_f32(
        geom_viewport_matrix(x, y + 24.f, w, vp_h, total_w, total_h), proj);

    const sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -4.35f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(pitch),
            sulfur_transform_rotate_y_f32(yaw)));
    sulfur_graphics_depth_state depth = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
    };
    const sulfur_mat4f model = sulfur_transform_rotate_x_f32(.2f);
    sulfur_graphics_geometry *shape = shared->shapes[demo->shape_index % GEOM_SHARED_SHAPES];

    if (index == 12U || index == 13U) {
        return sulfur_graphics_draw_spatial_material_lights(target, shape,
            &shared->materials[index == 12U ? 2U : 0U], lighting->lights, lighting->light_count,
            model, view, proj, depth);
    }

    sulfur_graphics_lit_material material;
    status = sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    static const sulfur_vec3f colors[3] = {
        {.66f, .84f, 1.f}, {.97f, .65f, .35f}, {.81f, .38f, .56f},
    };
    const size_t column = index % 4U;
    const size_t row = index / 4U;
    material.surface.diffuse = colors[row % 3U];
    material.metallic = fminf(1.f, fmaxf(0.f, .5f * (float)column + demo->metallic_bias));
    material.roughness = fminf(1.f, fmaxf(.045f, .17f + .33f * (float)row + demo->roughness_bias));

    if (index == 3U || index == 7U) {
        const sulfur_graphics_material_map packed = {
            shared->maps[4], SULFUR_GRAPHICS_FILTER_NEAREST,
        };
        material.surface.diffuse_map = (sulfur_graphics_material_map){
            shared->maps[0], SULFUR_GRAPHICS_FILTER_LINEAR,
        };
        material.metallic_map = packed;
        material.roughness_map = packed;
        material.occlusion_map = packed;
        material.metallic_channel = SULFUR_GRAPHICS_OPACITY_BLUE;
        material.roughness_channel = SULFUR_GRAPHICS_OPACITY_GREEN;
        material.metallic = 1.f;
        material.roughness = 1.f;
        if (index == 7U) {
            material.normal_map = (sulfur_graphics_material_map){
                shared->maps[5], SULFUR_GRAPHICS_FILTER_LINEAR,
            };
            material.normal_sampling = (sulfur_graphics_map_sampling){
                .transform = true, .repeat = true, .scale = {2.f, 2.f},
            };
        }
    } else if (index == 11U) {
        material.surface.emissive = (sulfur_vec3f){.16f, .73f, .95f};
        material.surface.emissive_map = (sulfur_graphics_material_map){
            shared->maps[2], SULFUR_GRAPHICS_FILTER_LINEAR,
        };
        material.emissive_intensity = 3.f;
    } else if (index == 14U) {
        material.surface.double_sided = true;
        depth.cull = SULFUR_GRAPHICS_CULL_NONE;
        material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
        material.surface.opacity_map = (sulfur_graphics_material_map){
            shared->maps[3], SULFUR_GRAPHICS_FILTER_NEAREST,
        };
        material.surface.opacity_channel = SULFUR_GRAPHICS_OPACITY_ALPHA;
    } else if (index == 15U) {
        const sulfur_mat4f back = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-.42f, .12f, -.6f}),
            sulfur_transform_scale_uniform_f32(.75f));
        material.surface.emissive = (sulfur_vec3f){.87f, .33f, .16f};
        material.emissive_intensity = 2.f;
        status = sulfur_graphics_draw_spatial_lit(target, shape, &material, lighting,
            back, view, proj, depth);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        material.surface.emissive = (sulfur_vec3f){0};
        material.surface.diffuse = (sulfur_vec3f){.48f, .84f, .96f};
        material.surface.opacity = .5f;
        material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
        depth.write = false;
    }
    return sulfur_graphics_draw_spatial_lit(target, shape, &material, lighting,
        model, view, proj, depth);
}

sulfur_status geom_materials_prepare_hdr(sulfur_graphics_context *graphics,
    const geom_shared *shared, geom_materials_demo *demo, float yaw, float pitch,
    float time, bool headless)
{
    if (!demo->pbr_mode) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (demo->hdr_target == NULL) {
        const sulfur_status create = sulfur_graphics_offscreen_target_create_hdr(graphics,
            GEOM_DEFAULT_WIDTH, GEOM_DEFAULT_HEIGHT, &demo->hdr_target);
        if (create == SULFUR_STATUS_UNSUPPORTED && !headless) {
            demo->pbr_mode = false;
            return SULFUR_STATUS_SUCCESS;
        }
        if (create != SULFUR_STATUS_SUCCESS) {
            return create;
        }
    }

    const sulfur_graphics_light lights[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true,
            .color = {1.f, .94f, .86f},
            .direction = {-.9f * cosf(time), -.65f, -1.f},
            .intensity = 2.5f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = demo->fill_lights,
            .color = {.63f, .72f, 1.f},
            .intensity = .32f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_POINT,
            .enabled = demo->fill_lights,
            .color = {.47f, .74f, 1.f},
            .position = {1.4f, .8f * sinf(time), 1.7f},
            .intensity = 3.f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_SPOT,
            .enabled = demo->fill_lights,
            .color = {1.f, .44f, .55f},
            .position = {-.7f, .9f * cosf(time), 2.2f},
            .direction = {.2f, -.2f, -1.f},
            .inner_cone = .25f,
            .outer_cone = .72f,
            .range = 4.f,
            .intensity = 5.f,
        },
    };
    const sulfur_graphics_lighting lighting = {
        .lights = lights,
        .light_count = sizeof(lights) / sizeof(lights[0]),
    };

    const float hw = (float)GEOM_DEFAULT_WIDTH;
    const float hh = (float)GEOM_DEFAULT_HEIGHT;
    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 18.f;
    const float gap = 10.f;
    const float card_w = (hw - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = (hh - top - 16.f - 3.f * gap) / 4.f;

    sulfur_status status = sulfur_graphics_begin(demo->hdr_target,
        GEOM_DEFAULT_WIDTH, GEOM_DEFAULT_HEIGHT, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(demo->hdr_target,
        (sulfur_graphics_color){.050f, .068f, .100f, 1.f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(demo->hdr_target, 0.f, hw, 0.f, hh);
    }
    for (size_t i = 0U; i < MAT_CARDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_pbr_card(demo->hdr_target, shared, demo, &lighting, i,
            margin + (float)(i % 4U) * (card_w + gap),
            top + (float)(i / 4U) * (card_h + gap),
            card_w, card_h, hw, hh, yaw, pitch);
    }
    const sulfur_status end = sulfur_graphics_end(demo->hdr_target);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

sulfur_status geom_materials_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_materials_demo *demo, float width, float height, float yaw, float pitch, float time)
{
    if (!demo->pbr_mode || demo->hdr_target == NULL) {
        return draw_traditional_grid(target, shared, demo, width, height, yaw, pitch, time);
    }

    sulfur_graphics_texture *hdr_tex = NULL;
    sulfur_status status = sulfur_graphics_target_get_texture(demo->hdr_target, &hdr_tex);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, width, 0.f, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_tone_mapped(target, 0.f, 0.f, width, height, hdr_tex,
            SULFUR_GRAPHICS_FILTER_LINEAR, demo->exposure, demo->tone_map);
    }

    static const char *const labels[MAT_CARDS] = {
        NULL, NULL, NULL, "Packed metallic / roughness / AO",
        NULL, NULL, NULL, "Packed maps + normal map",
        NULL, NULL, NULL, "HDR emission",
        "Traditional", "Unlit", "Alpha masked", "HDR alpha blended",
    };
    const float sx = width / (float)GEOM_DEFAULT_WIDTH;
    const float sy = height / (float)GEOM_DEFAULT_HEIGHT;
    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 18.f;
    const float gap = 10.f;
    const float card_w = ((float)GEOM_DEFAULT_WIDTH - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = ((float)GEOM_DEFAULT_HEIGHT - top - 16.f - 3.f * gap) / 4.f;
    for (size_t i = 0U; i < MAT_CARDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        char factors[64];
        const char *label = labels[i];
        if (label == NULL) {
            snprintf(factors, sizeof(factors), "M %.2f  R %.2f",
                fminf(1.f, fmaxf(0.f, .5f * (float)(i % 4U) + demo->metallic_bias)),
                fminf(1.f, fmaxf(.045f, .17f + .33f * (float)(i / 4U) + demo->roughness_bias)));
            label = factors;
        }
        const float lx = (margin + 10.f + (float)(i % 4U) * (card_w + gap)) * sx;
        const float ly = (top + 19.f + (float)(i / 4U) * (card_h + gap)) * sy;
        status = sulfur_graphics_draw_text(target, label, lx, ly, 13.5f * sy,
            (card_w - 20.f) * sx, card_ink);
    }
    return status;
}

sulfur_status geom_materials_destroy(geom_materials_demo *demo)
{
    if (demo->hdr_target != NULL) {
        sulfur_graphics_target_destroy(demo->hdr_target);
        demo->hdr_target = NULL;
    }
    demo->active = false;
    return SULFUR_STATUS_SUCCESS;
}
