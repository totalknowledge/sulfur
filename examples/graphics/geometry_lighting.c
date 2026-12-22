#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <string.h>

static const sulfur_graphics_color white_ink = {.92f, .96f, 1.f, 1.f};

void geom_area_init_defaults(geom_area_state *state)
{
    *state = (geom_area_state){
        .sample_index = 1U,
        .shape_index = 0U,
        .dimension = 1.f,
        .radiance = 1.f,
        .show_emitters = true,
        .two_sided = false,
    };
}

sulfur_status geom_area_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_area_state *state, float width, float height, float roughness_bias,
    float metallic_bias, float exposure, sulfur_graphics_tone_map tone_map, float time)
{
    static const char *const names[4] = {"Point", "Rectangle", "Disk", "Sphere"};
    static const uint32_t quality[4] = {4U, 16U, 64U, 256U};

    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 16.f;
    const float gap = 10.f;
    const float card_w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = (height - top - 16.f - gap) / 2.f;
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -4.9f});
    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
    };
    sulfur_graphics_geometry *receiver_shape =
        shared->shapes[state->shape_index % GEOM_SHARED_SHAPES];

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const unsigned shape = i % 4U;
        const float x = margin + (float)shape * (card_w + gap);
        const float y = top + (float)(i / 4U) * (card_h + gap);
        const char *kind = i < 4U ? (shape == 0U ? "Lambert" : "Traditional") :
            (shape < 2U ? "Smooth metal" : "Rough dielectric");

        char label[64];
        snprintf(label, sizeof(label), "%s / %s", names[shape], kind);
        status = geom_draw_card_box(target, x, y, card_w, card_h, label, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const float vp_h = card_h - 34.f;
        sulfur_mat4f proj;
        status = sulfur_transform_perspective_f32(.64f, card_w / vp_h, .1f, 35.f, &proj);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        proj = sulfur_transform_compose_f32(
            geom_viewport_matrix(x, y + 28.f, card_w, vp_h, width, height), proj);

        const float theta = state->angle + .57f * sinf(time * .8f);
        const sulfur_vec3f center = {
            -.36f + .52f * sinf(time) + state->light_x,
            .18f,
            2.3f + state->light_z,
        };
        const uint32_t samples = quality[state->sample_index % 4U];
        const sulfur_graphics_light lights[] = {
            {
                .type = shape == 0U ? SULFUR_GRAPHICS_LIGHT_POINT : SULFUR_GRAPHICS_LIGHT_AREA,
                .area_shape = shape == 0U ? SULFUR_GRAPHICS_AREA_RECTANGLE :
                    (sulfur_graphics_area_shape)(shape - 1U),
                .position = center,
                .direction = {-sinf(theta), 0.f, -cosf(theta)},
                .up = {0.f, 1.f, 0.f},
                .color = {1.f, .74f, .40f},
                .enabled = true,
                .intensity = 4.2f * state->radiance,
                .width = state->dimension,
                .height = .58f * state->dimension,
                .radius = .48f * state->dimension,
                .area_samples = samples,
                .area_double_sided = state->two_sided,
            },
            {
                .type = SULFUR_GRAPHICS_LIGHT_AREA,
                .area_shape = SULFUR_GRAPHICS_AREA_DISK,
                .enabled = (shape == 3U),
                .position = {.92f, -.52f, 1.90f},
                .direction = {-.3f, .3f, -1.f},
                .up = {0.f, 1.f, 0.f},
                .color = {.18f, .55f, 1.f},
                .intensity = 2.f * state->radiance,
                .radius = .30f,
                .area_samples = samples,
            },
        };

        sulfur_graphics_lit_material material;
        status = sulfur_graphics_lit_material_init(&material, i < 4U ?
            (shape == 0U ? SULFUR_GRAPHICS_SHADING_LAMBERT : SULFUR_GRAPHICS_SHADING_TRADITIONAL) :
            SULFUR_GRAPHICS_SHADING_PBR);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        material.surface.diffuse = (sulfur_vec3f){.81f, .84f, .86f};
        if (i < 4U && shape != 0U) {
            material.surface.properties.traditional.specular = (sulfur_vec3f){.8f, .8f, .8f};
            material.surface.properties.traditional.shininess = .82f;
        }
        material.roughness = fminf(1.f, fmaxf(.045f,
            (shape < 2U ? .16f : .62f) + roughness_bias));
        material.metallic = fminf(1.f, fmaxf(0.f,
            (shape < 2U ? 1.f : 0.f) + metallic_bias));

        const sulfur_graphics_lighting lighting = {
            .lights = lights,
            .light_count = 2U,
            .exposure_ev = exposure,
            .tone_map = tone_map,
        };
        status = sulfur_graphics_set_clip(target, x, y + 28.f, card_w, vp_h);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_spatial_lit(target, receiver_shape, &material,
                &lighting, sulfur_mat4f_identity(), view, proj, depth);
        }
        if (status == SULFUR_STATUS_SUCCESS && state->show_emitters) {
            sulfur_graphics_geometry *emitter_geom = shape == 2U ? shared->disk :
                shape == 1U ? shared->receiver : shared->shapes[0];
            const float rscale = shape == 0U ? .08f : lights[0].radius;
            const sulfur_vec3f dims = shape == 1U ?
                (sulfur_vec3f){lights[0].width * .25f, lights[0].height * .5f, 1.f} :
                (sulfur_vec3f){rscale, rscale, rscale};
            sulfur_mat4f transform = sulfur_transform_scale_f32(dims);
            if (shape == 2U) {
                transform = sulfur_transform_compose_f32(
                    sulfur_transform_rotate_x_f32(.5f * SULFUR_MATH_PI_F32), transform);
            }
            transform = sulfur_transform_compose_f32(
                sulfur_transform_rotate_y_f32(theta), transform);
            transform = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(center), transform);
            status = sulfur_graphics_draw_spatial(target, emitter_geom,
                (sulfur_graphics_color){1.f, .75f, .38f, 1.f}, transform, view, proj,
                (sulfur_graphics_depth_state){.test = true});
        }
        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

sulfur_status geom_env_prepare(sulfur_graphics_context *graphics, const char *panorama_path,
    geom_env_state *state)
{
    *state = (geom_env_state){
        .env_index = panorama_path != NULL ? 2U : 1U,
        .preview_map = 0U,
        .intensity = 1.f,
        .diffuse_strength = 1.f,
        .specular_strength = 1.f,
        .tone_map = SULFUR_GRAPHICS_TONE_MAP_ACES,
        .background = true,
        .direct_spot = true,
    };

    static const char header[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
    unsigned char rgbe[sizeof(header) - 1U + 4U * 4U * 8U];
    memcpy(rgbe, header, sizeof(header) - 1U);
    for (unsigned y = 0U; y < 4U; ++y) {
        for (unsigned x = 0U; x < 8U; ++x) {
            unsigned char *p = rgbe + sizeof(header) - 1U + 4U * (y * 8U + x);
            p[0] = (unsigned char)(94U + 9U * x);
            p[1] = (unsigned char)(131U - 21U * y);
            p[2] = (unsigned char)(228U - 48U * y);
            p[3] = (x == 5U && y == 1U) ? 134U : 127U;
        }
    }

    sulfur_image *image = NULL;
    sulfur_status status = panorama_path != NULL ?
        sulfur_image_load_file(panorama_path, NULL, &image) :
        sulfur_image_decode_memory(rgbe, sizeof(rgbe), 0U, 0U, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    static const float cube_faces[6][4] = {
        {4.f, 1.f, .55f, 1.f}, {.18f, .035f, .035f, 1.f}, {.8f, 1.7f, 3.f, 1.f},
        {.10f, .06f, .025f, 1.f}, {.2f, 2.0f, .78f, 1.f}, {.23f, .15f, .66f, 1.f},
    };
    const sulfur_graphics_environment_source sources[4] = {
        {.color = {.72f, .83f, 1.f}},
        {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL,
            .color = {.30f, .75f, 1.6f},
            .ground = {.24f, .09f, .035f},
            .sun_color = {18.f, 12.f, 4.f},
            .sun_direction = {.5f, .7f, .25f},
            .sun_exponent = 420.f,
        },
        {.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA, .image = image},
        {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
            .encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR,
            .pixels = cube_faces,
            .byte_count = sizeof(cube_faces),
            .width = 1U,
            .height = 1U,
        },
    };
    const sulfur_graphics_environment_quality quality = {
        .face_size = 128U,
        .diffuse_size = 16U,
        .diffuse_samples = 128U,
        .specular_samples = 128U,
    };
    for (size_t i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_environment_create(graphics, &sources[i], &quality,
            &state->environments[i]);
    }
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_shadow_atlas_create(graphics, 512U, 512U, 0U,
            &state->shadow_atlas);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        state->active = true;
    } else {
        (void)geom_env_destroy(state);
    }
    return status;
}

static void build_env_sphere_models(sulfur_mat4f models[8])
{
    for (unsigned i = 0U; i < 8U; ++i) {
        models[i] = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){
                ((float)(i % 4U) - 1.5f) * 1.84f,
                i < 4U ? .68f : -1.15f,
                0.f,
            }),
            sulfur_transform_scale_uniform_f32(.70f));
    }
}

static sulfur_graphics_light make_env_spot(bool enabled)
{
    return (sulfur_graphics_light){
        .type = SULFUR_GRAPHICS_LIGHT_SPOT,
        .enabled = enabled,
        .color = {1.f, .86f, .75f},
        .intensity = 65.f,
        .position = {1.45f, 2.85f, 4.2f},
        .direction = {-.22f, -.46f, -1.f},
        .inner_cone = .31f,
        .outer_cone = .82f,
        .range = 18.f,
        .shadow_near = .2f,
        .shadow_resolution = 512U,
        .shadow_intensity = 1.f,
        .shadow_depth_bias = .002f,
        .shadow_view_count = 1U,
        .shadow_update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED,
    };
}

sulfur_status geom_env_prepare_shadows(const geom_shared *shared, geom_env_state *state,
    sulfur_graphics_shadow_view *shadow_out, sulfur_graphics_texture **atlas_tex_out)
{
    *atlas_tex_out = NULL;
    if (!state->direct_spot || state->shadow_atlas == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat4f models[8];
    build_env_sphere_models(models);
    sulfur_graphics_shadow_caster casters[8];
    for (unsigned i = 0U; i < 8U; ++i) {
        casters[i] = (sulfur_graphics_shadow_caster){
            .geometry = shared->shapes[0],
            .model = models[i],
        };
    }
    const sulfur_graphics_light spot = make_env_spot(true);
    sulfur_status status = sulfur_graphics_shadow_views(&spot, NULL, NULL, shadow_out, 1U);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_shadow_pack(512U, 512U, shadow_out, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_shadow_render(state->shadow_atlas, shadow_out, 1U, casters, 8U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_get_texture(state->shadow_atlas, atlas_tex_out);
    }
    return status;
}

sulfur_status geom_env_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_env_state *state, const sulfur_graphics_shadow_view *shadow_view,
    sulfur_graphics_texture *atlas_tex, float width, float height)
{
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -8.2f});
    sulfur_mat4f proj;
    sulfur_status status = sulfur_transform_perspective_f32(.82f, width / height, .1f, 35.f, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    const float c = cosf(state->angle);
    const float s = sinf(state->angle);
    settings.orientation = (sulfur_mat3f){{c, 0.f, -s, 0.f, 1.f, 0.f, s, 0.f, c}};
    settings.diffuse_intensity = state->diffuse_strength;
    settings.specular_intensity = state->specular_strength;
    settings.intensity = state->intensity;
    settings.background_intensity = .43f;
    settings.background_visible = state->background;
    settings.background_map = (sulfur_graphics_environment_background)(state->preview_map % 3U);
    settings.background_roughness = fminf(1.f, fmaxf(.045f, .42f + state->roughness_bias));

    sulfur_graphics_environment *env = state->environments[state->env_index % 4U];
    status = sulfur_graphics_draw_environment(target, env, &settings,
        view, proj, state->exposure, state->tone_map);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_mat4f models[8];
    build_env_sphere_models(models);
    const sulfur_graphics_light direct = make_env_spot(state->direct_spot);
    const sulfur_graphics_lighting lighting = {
        .lights = &direct,
        .light_count = 1U,
        .environment_map = env,
        .environment_settings = &settings,
        .shadow_atlas = atlas_tex,
        .shadow_views = atlas_tex != NULL ? shadow_view : NULL,
        .shadow_view_count = atlas_tex != NULL ? 1U : 0U,
        .exposure_ev = state->exposure,
        .tone_map = state->tone_map,
    };

    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
    };
    sulfur_graphics_lit_material material;
    status = sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_LAMBERT);
    material.surface.diffuse = (sulfur_vec3f){.40f, .40f, .44f};
    const sulfur_mat4f receiver = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.f, -.22f, -1.1f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2.24f, 1.45f, 1.f}));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial_lit(target, shared->receiver, &material,
            &lighting, receiver, view, proj,
            (sulfur_graphics_depth_state){.test = true, .write = true});
    }
    for (unsigned i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_lit_material_init(&material,
            i == 7U ? SULFUR_GRAPHICS_SHADING_TRADITIONAL : SULFUR_GRAPHICS_SHADING_PBR);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        material.surface.diffuse = i < 4U ?
            (sulfur_vec3f){.94f, .76f, .48f} : (sulfur_vec3f){.29f, .66f, .93f};
        material.metallic = fminf(1.f, fmaxf(0.f, (i < 4U ? 1.f : 0.f) + state->metallic_bias));
        material.roughness = fminf(1.f, fmaxf(.045f,
            .075f + .25f * (float)(i % 4U) + state->roughness_bias));
        if (i == 7U) {
            material.surface.properties.traditional.specular = (sulfur_vec3f){.75f, .75f, .75f};
            material.surface.properties.traditional.shininess = .85f;
        }
        status = sulfur_graphics_draw_spatial_lit(target, shared->shapes[0], &material,
            &lighting, models[i], view, proj, depth);
    }
    return status;
}

sulfur_status geom_env_destroy(geom_env_state *state)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (state->shadow_atlas != NULL) {
        sulfur_graphics_target_destroy(state->shadow_atlas);
        state->shadow_atlas = NULL;
    }
    for (size_t i = 0U; i < 4U; ++i) {
        if (state->environments[i] != NULL) {
            const sulfur_status end = sulfur_graphics_environment_destroy(state->environments[i]);
            state->environments[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    state->active = false;
    return status;
}

static sulfur_status resolve_pair_mtl(const char *path, size_t max_bytes, void *user,
    sulfur_obj_resource *resource)
{
    (void)user;
    static const char mtl[] =
        "newmtl Copper\n"
        "Ka 0.16 0.09 0.04\n"
        "Kd 0.81 0.49 0.30\n"
        "Ks 0.8 0.6 0.35\n"
        "Ns 38.4\n"
        "illum 2\n";
    if (strcmp(path, "pair.mtl") != 0 || sizeof(mtl) - 1U > max_bytes) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_obj_resource){.data = mtl, .size = sizeof(mtl) - 1U};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status build_common_pair(sulfur_graphics_context *graphics,
    geom_scene_lighting_demo *demo)
{
    static const char obj[] =
        "mtllib pair.mtl\n"
        "v 0 1 0\n"
        "v -0.95 -0.55 0\n"
        "v 0.95 -0.55 0\n"
        "v 0 -0.04 0.65\n"
        "usemtl Copper\n"
        "f 1 2 4\n"
        "f 2 3 4\n"
        "f 3 1 4\n";
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.resolve = resolve_pair_mtl;
    sulfur_status status = sulfur_obj_load_string(obj, "pair.obj", &config, NULL, &demo->imported);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    static const sulfur_vec3f corners[4] = {
        {0.f, 1.f, 0.f}, {-.95f, -.55f, 0.f}, {.95f, -.55f, 0.f}, {0.f, -.04f, .65f},
    };
    for (uint32_t i = 0U; i < 3U; ++i) {
        const sulfur_vec3f a = corners[i];
        const sulfur_vec3f b = corners[(i + 1U) % 3U];
        const sulfur_vec3f c = corners[3];
        sulfur_vec3f normal;
        status = sulfur_vec3f_normalize(
            sulfur_vec3f_cross(sulfur_vec3f_sub(b, a), sulfur_vec3f_sub(c, a)), &normal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        demo->positions[3U * i] = a;
        demo->positions[3U * i + 1U] = b;
        demo->positions[3U * i + 2U] = c;
        for (uint32_t j = 3U * i; j < 3U * i + 3U; ++j) {
            demo->normals[j] = normal;
            demo->indices[j] = j;
        }
    }

    demo->pair_material = sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL);
    demo->pair_material.diffuse = (sulfur_vec3f){.81f, .49f, .30f};
    demo->pair_material.ambient = (sulfur_vec3f){.16f, .09f, .04f};
    demo->pair_material.specular = (sulfur_vec3f){.8f, .6f, .35f};
    demo->pair_material.shininess = 38.4f;
    demo->sections[1] = (sulfur_mesh_section){
        .topology = SULFUR_MESH_TRIANGLES, .index_count = 9U, .material = 0U,
    };
    const sulfur_mesh_asset native = {
        .positions = demo->positions,
        .normals = demo->normals,
        .indices = demo->indices,
        .vertex_count = 9U,
        .index_count = 9U,
        .sections = &demo->sections[1],
        .section_count = 1U,
        .materials = &demo->pair_material,
        .material_count = 1U,
    };
    const sulfur_mesh_asset *imported = sulfur_obj_get_mesh(demo->imported);
    status = sulfur_graphics_mesh_create(graphics, &native, &demo->meshes[1]);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_create(graphics, imported, &demo->meshes[2]);
    }
    uint32_t resource = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_mesh mesh = {.geometry = native};
        status = sulfur_scene_add_mesh(demo->scene, &mesh, &resource);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_mesh mesh = {.geometry = *imported};
        status = sulfur_scene_add_mesh(demo->scene, &mesh, &resource);
    }
    return status;
}

sulfur_status geom_scene_lighting_prepare(sulfur_graphics_context *graphics,
    geom_scene_lighting_demo *demo)
{
    *demo = (geom_scene_lighting_demo){
        .light_selection = 1U,
        .attenuation = SULFUR_LIGHT_INVERSE_SQUARE,
        .inner_cone = .22f,
        .outer_cone = .62f,
        .intensity = 2.2f,
        .diffuse_strength = .45f,
        .specular_strength = .65f,
        .opacity = 1.f,
        .shine = .4f,
        .dimension = 1.f,
        .independent = true,
        .background = true,
        .dirty = true,
    };

    sulfur_status status = sulfur_scene_create(NULL, &demo->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_sphere(.97f, 40U, 20U, NULL, &demo->sphere);
    }
    sulfur_scene_mesh ball = {.shared_materials = &demo->material_id};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_asset_from_primitive(demo->sphere, &demo->sections[0],
            1U, &ball.geometry);
    }
    demo->material = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    demo->material.diffuse = (sulfur_vec3f){.45f, .75f, .93f};
    demo->material.pbr.roughness = .28f;
    demo->material.pbr.metallic = .34f;
    demo->sections[0].material = 0U;
    ball.geometry.materials = &demo->material;
    ball.geometry.material_count = 1U;

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_material(demo->scene, &demo->material, NULL, 0U,
            &demo->material_id);
    }
    uint32_t resource = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_mesh(demo->scene, &ball, &resource);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_create(graphics, &ball.geometry, &demo->meshes[0]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = build_common_pair(graphics, demo);
    }

    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
    light.scope = SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_light(demo->scene, &light, &demo->light_id);
    }
    sulfur_scene_node node = sulfur_scene_node_default();
    node.light = demo->light_id;
    uint32_t definition = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(demo->scene, &node, &definition);
    }
    for (uint32_t i = 0U; i < GEOM_SCENE_CARDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        node = sulfur_scene_node_default();
        node.mesh = i < 10U ? 0U : i - 9U;
        status = sulfur_scene_add_node(demo->scene, &node, &demo->cards[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instantiate(demo->scene, definition, demo->cards[i],
                &demo->lights[i]);
        }
    }

    static const sulfur_environment_source sky = {
        .type = SULFUR_ENVIRONMENT_PROCEDURAL,
        .color = {.2f, .58f, 1.f},
        .ground = {.17f, .055f, .022f},
        .sun_color = {3.5f, 2.f, .65f},
        .sun_direction = {-.3f, .7f, .5f},
        .sun_exponent = 150.f,
    };
    sulfur_scene_environment environment = sulfur_scene_environment_default(&sky);
    environment.quality = (sulfur_environment_quality){
        .face_size = 32U,
        .diffuse_size = 8U,
        .diffuse_samples = 64U,
        .specular_samples = 64U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_environment(demo->scene, &environment);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(sulfur_scene_get_asset(demo->scene),
            &demo->instance);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_environment_create(graphics, demo->instance,
            &demo->environment);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = geom_scene_lighting_apply(demo);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->active = true;
    } else {
        (void)geom_scene_lighting_destroy(demo);
    }
    return status;
}

sulfur_status geom_scene_lighting_apply(geom_scene_lighting_demo *demo)
{
    static const sulfur_light_type types[8] = {
        SULFUR_LIGHT_AMBIENT, SULFUR_LIGHT_DIRECTIONAL, SULFUR_LIGHT_POINT, SULFUR_LIGHT_SPOT,
        SULFUR_LIGHT_AREA, SULFUR_LIGHT_AREA, SULFUR_LIGHT_AREA, SULFUR_LIGHT_DIRECTIONAL,
    };

    sulfur_mesh_material edited = demo->material;
    edited.diffuse = (sulfur_vec3f){
        .52f + .32f * sinf(demo->hue),
        .65f + .23f * cosf(demo->hue),
        .74f - .22f * sinf(demo->hue),
    };
    edited.ambient = (sulfur_vec3f){.55f, .55f, .55f};
    edited.ambient_intensity = demo->diffuse_strength;
    edited.ambient_intensity_explicit = true;
    edited.specular = (sulfur_vec3f){
        demo->specular_strength,
        .85f * demo->specular_strength,
        .65f * demo->specular_strength,
    };
    edited.normalized_shininess_explicit = true;
    edited.normalized_shininess = demo->shine;
    edited.pbr.roughness = fminf(1.f, fmaxf(.045f, .28f + demo->roughness_bias));
    edited.pbr.metallic = fminf(1.f, fmaxf(0.f, .34f + demo->metallic_bias));
    edited.emissive = (sulfur_vec3f){.6f, .18f, .08f};
    edited.pbr.emissive_intensity = demo->emission;
    edited.opacity = demo->opacity;
    edited.coverage = edited.opacity < 1.f ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_OPAQUE;

    sulfur_status status = sulfur_scene_instance_set_shared_material(demo->instance,
        demo->material_id, &edited);
    for (uint32_t i = 0U; i < 10U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mesh_material mat = edited;
        if (i < 3U) {
            static const sulfur_shading_model models[3] = {
                SULFUR_SHADING_UNLIT, SULFUR_SHADING_LAMBERT, SULFUR_SHADING_TRADITIONAL,
            };
            mat.shading = models[i];
            mat.emissive = (sulfur_vec3f){0};
            status = sulfur_scene_instance_set_occurrence_material(demo->instance,
                demo->cards[i], 0U, &mat);
        } else if (i == 9U) {
            if (demo->independent) {
                mat.diffuse = (sulfur_vec3f){.92f, .38f, .25f};
            }
            status = sulfur_scene_instance_set_occurrence_material(demo->instance,
                demo->cards[i], 0U, demo->independent ? &mat : NULL);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (demo->variants[i] == NULL) {
            status = sulfur_graphics_mesh_create_occurrence_variant(demo->meshes[0],
                demo->instance, demo->cards[i], &demo->variants[i]);
        } else {
            status = sulfur_graphics_mesh_update_occurrence_variant(demo->variants[i],
                demo->instance, demo->cards[i]);
        }
    }

    const uint32_t sel = demo->light_selection % 8U;
    sulfur_scene_light light = sulfur_scene_light_default(types[sel]);
    light.area_shape = (sel >= 4U && sel <= 6U) ?
        (sulfur_light_area_shape)(sel - 4U) : SULFUR_LIGHT_AREA_RECTANGLE;
    light.scope = SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    light.color = (sulfur_vec3f){1.f, .86f, .71f};
    light.intensity = demo->intensity;
    light.enabled = !demo->disabled && sel != 7U;
    light.position = (sulfur_vec3d){-.45, .45, 2.2};
    light.direction = (sulfur_vec3f){.22f, -.22f, -1.f};
    light.width = demo->dimension;
    light.height = .62f * demo->dimension;
    light.radius = .52f * demo->dimension;
    light.inner_cone = fminf(demo->inner_cone, demo->outer_cone);
    light.outer_cone = demo->outer_cone;
    light.profile.attenuation = (sulfur_light_attenuation)(demo->attenuation % 6U);
    light.profile.coefficients = (sulfur_vec3f){1.f, .65f, .32f};
    light.profile.falloff = (sulfur_spot_falloff)(demo->falloff % 3U);

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_set_light(demo->instance, demo->light_id, &light);
    }
    for (uint32_t i = 4U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_light test = light;
        test.type = (i == 7U) ? SULFUR_LIGHT_SPOT : SULFUR_LIGHT_POINT;
        test.enabled = !demo->disabled;
        test.position.z = (i == 7U) ? 2.3 : 1.6 + .97 * (double)(i - 4U);
        test.range = 5.5f;
        status = sulfur_scene_instance_set_occurrence_light(demo->instance,
            demo->lights[i], &test);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mat4d shifted = sulfur_transform_translation_f64(
            (sulfur_vec3d){demo->light_x, 0.0, 0.0});
        status = sulfur_scene_instance_set_local_f64(demo->instance, demo->lights[9], shifted);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_environment env = *sulfur_scene_instance_get_environment(demo->instance);
        env.enabled = (sel == 7U);
        env.settings.diffuse_intensity = demo->diffuse_strength;
        env.settings.specular_intensity = demo->specular_strength;
        env.settings.background_visible = demo->background;
        env.settings.intensity = demo->intensity;
        const float c = cosf(demo->angle);
        const float s = sinf(demo->angle);
        env.settings.orientation = (sulfur_mat3f){{c, 0.f, -s, 0.f, 1.f, 0.f, s, 0.f, c}};
        status = sulfur_scene_instance_set_environment(demo->instance, &env);
    }
    demo->dirty = false;
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_scene_instance_update(demo->instance) : status;
}

sulfur_status geom_scene_lighting_draw(sulfur_graphics_target *target,
    const geom_scene_lighting_demo *demo, float width, float height)
{
    static const char *const labels[GEOM_SCENE_CARDS] = {
        "Unlit", "Diffuse", "Traditional", "PBR",
        "Near", "Middle", "Far", "Spot cone",
        "Shared material", "Occurrence edit", "Native geometry", "Imported OBJ / MTL",
    };

    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 14.f;
    const float gap = 8.f;
    const float card_w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = (height - top - 14.f - 2.f * gap) / 3.f;
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -4.3f});

    sulfur_mat4f proj;
    sulfur_status status = sulfur_transform_perspective_f32(.73f, card_w / (card_h - 28.f),
        .1f, 25.f, &proj);
    sulfur_graphics_lighting env_lighting = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_environment_lighting(demo->instance,
            demo->environment, &env_lighting);
    }
    if (status == SULFUR_STATUS_SUCCESS && env_lighting.environment_map != NULL &&
        demo->background) {
        status = sulfur_graphics_draw_environment(target, env_lighting.environment_map,
            env_lighting.environment_settings, view, proj, 0.f, SULFUR_GRAPHICS_TONE_MAP_NONE);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, width, 0.f, height);
    }

    for (uint32_t i = 0U; i < GEOM_SCENE_CARDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = margin + (float)(i % 4U) * (card_w + gap);
        const float y = top + (float)(i / 4U) * (card_h + gap);
        status = sulfur_graphics_fill_rounded_rect(target, x, y, card_w, card_h, 8.f,
            (sulfur_graphics_color){.125f, .16f, .22f, .91f});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, labels[i], x + 10.f, y + 19.f,
                14.5f, card_w - 20.f, white_ink);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, x, y + 25.f, card_w, card_h - 28.f);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        sulfur_graphics_light resolved[2];
        size_t count = 0U;
        status = sulfur_graphics_scene_lights(demo->instance, demo->cards[i],
            (sulfur_vec3d){0}, resolved, 2U, &count, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_lighting lighting = (i < 4U || i >= 8U) ?
                env_lighting : (sulfur_graphics_lighting){0};
            lighting.lights = resolved;
            lighting.light_count = count;
            const sulfur_graphics_mesh_draw draw = {
                .view = view,
                .projection = sulfur_transform_compose_f32(
                    geom_viewport_matrix(x, y + 25.f, card_w, card_h - 28.f, width, height), proj),
                .lighting = &lighting,
                .depth = {.test = true, .write = true},
            };
            const sulfur_graphics_mesh *mesh = i < 10U ? demo->variants[i] : demo->meshes[i - 9U];
            if (mesh == NULL) {
                mesh = demo->meshes[0];
            }
            status = sulfur_graphics_draw_scene_mesh(target, mesh, demo->instance,
                demo->cards[i], (sulfur_vec3d){0}, &draw);
        }
        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

sulfur_status geom_scene_lighting_destroy(geom_scene_lighting_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < 10U; ++i) {
        if (demo->variants[i] != NULL) {
            const sulfur_status end = sulfur_graphics_mesh_destroy(demo->variants[i]);
            demo->variants[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    for (size_t i = 0U; i < 3U; ++i) {
        if (demo->meshes[i] != NULL) {
            const sulfur_status end = sulfur_graphics_mesh_destroy(demo->meshes[i]);
            demo->meshes[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->environment != NULL) {
        const sulfur_status end = sulfur_graphics_environment_destroy(demo->environment);
        demo->environment = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_scene_instance_destroy(demo->instance);
    demo->instance = NULL;
    sulfur_scene_destroy(demo->scene);
    demo->scene = NULL;
    sulfur_primitive_mesh_destroy(demo->sphere);
    demo->sphere = NULL;
    sulfur_obj_destroy(demo->imported);
    demo->imported = NULL;
    demo->active = false;
    return status;
}
