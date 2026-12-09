#include "examples/graphics/showcase.h"

#include <sulfur/format/image.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>

enum { SPRITE, DEBRIS, PLATFORM, MESH_COUNT, LOCAL_DUST = 0, WORLD_DUST, SPARKS, CHIPS, EMITTER_COUNT };

struct particle_demo {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_primitive_mesh *geometry[MESH_COUNT];
    sulfur_image *sprite;
    sulfur_mesh_image image;
    sulfur_mesh_section sections[MESH_COUNT][6];
    sulfur_mesh_material materials[MESH_COUNT];
    sulfur_scene_particle_emitter *emitters[EMITTER_COUNT];
    uint32_t mounts[2];
    uint64_t last_tick;
    double motion;
    float yaw;
    bool burst, paused;
};

static sulfur_status make_atlas(sulfur_image **image)
{
    enum { CELL = 32, COLUMNS = 4, WIDTH = CELL * COLUMNS };
    uint8_t rgba[CELL][WIDTH][4];
    for (uint32_t row = 0; row < CELL; ++row) {
        for (uint32_t column = 0; column < WIDTH; ++column) {
            const float x = ((float)(column % CELL) + .5f) / CELL * 2 - 1;
            const float y = ((float)row + .5f) / CELL * 2 - 1;
            const float angle = atan2f(y, x) + 1.45f * (float)(column / CELL);
            const float radius = .69f + .16f * cosf(5 * angle) + .08f * sinf(3 * angle);
            const float core = fmaxf(0, 1 - hypotf(x, y) / radius);
            rgba[row][column][0] = rgba[row][column][1] = rgba[row][column][2] = 255;
            rgba[row][column][3] = (uint8_t)(255 * core * core);
        }
    }
    const sulfur_image_info info = {.width = WIDTH, .height = CELL, .stride = sizeof(rgba[0]),
        .byte_count = sizeof(rgba), .pixel_format = SULFUR_IMAGE_RGBA8, .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = SULFUR_IMAGE_COLOR_SRGB};
    return sulfur_image_create(&info, rgba, NULL, image);
}

static sulfur_status make_scene(struct particle_demo *demo)
{
    sulfur_status status = sulfur_scene_create(NULL, &demo->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_atlas(&demo->sprite);
    }
    const sulfur_primitive_plane_desc sprite = {1, 1, 1, 1, {0,0,1}, {0,1,0}, false};
    const sulfur_primitive_box_desc platform = {1,1,1,1,1,1,SULFUR_BOX_ALL_FACES};
    demo->image = (sulfur_mesh_image){.image = demo->sprite, .has_transparency = true};
    uint32_t meshes[MESH_COUNT] = {0};
    for (unsigned i = 0; i < MESH_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (i == SPRITE) {
            status = sulfur_primitive_plane(&sprite, NULL, &demo->geometry[i]);
        } else if (i == DEBRIS) {
            status = sulfur_primitive_cone(.5f, 1, 5, 1, SULFUR_REVOLVED_ALL_SURFACES, NULL, &demo->geometry[i]);
        } else {
            status = sulfur_primitive_box(&platform, NULL, &demo->geometry[i]);
        }
        sulfur_scene_mesh mesh = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_asset_from_primitive(demo->geometry[i], demo->sections[i], 6, &mesh.geometry);
        }
        sulfur_mesh_material material = sulfur_mesh_material_default(i == SPRITE ? SULFUR_SHADING_UNLIT : SULFUR_SHADING_LAMBERT);
        if (i == SPRITE) {
            material.coverage = SULFUR_COVERAGE_BLENDED;
            material.diffuse_map.image = 0;
            material.diffuse_map.enabled = true;
            material.diffuse_map.clamp = true;
            mesh.geometry.images = &demo->image;
            mesh.geometry.image_count = 1;
        } else {
            material.diffuse = i == DEBRIS ? (sulfur_vec3f){.78f,.50f,.27f} : (sulfur_vec3f){.20f,.25f,.34f};
            material.ambient_intensity = .45f;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            for (uint32_t j = 0; j < mesh.geometry.section_count; ++j) {
                demo->sections[i][j].material = 0;
            }
            demo->materials[i] = material;
            mesh.geometry.materials = &demo->materials[i];
            mesh.geometry.material_count = 1;
            status = sulfur_scene_add_mesh(demo->scene, &mesh, &meshes[i]);
        }
    }
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = meshes[PLATFORM];
    node.local = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0,-1.17f,0}),
        sulfur_transform_scale_f32((sulfur_vec3f){10,.15f,4.5f}));
    uint32_t floor;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_node(demo->scene, &node, &floor);
    }
    for (unsigned i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        node = sulfur_scene_node_default();
        status = sulfur_scene_add_node(demo->scene, &node, &demo->mounts[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            node.mesh = meshes[DEBRIS];
            node.local = sulfur_transform_scale_f32((sulfur_vec3f){.45f,.22f,.45f});
            uint32_t marker;
            status = sulfur_scene_add_occurrence(demo->scene, &node, demo->mounts[i], &marker);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(sulfur_scene_get_asset(demo->scene), &demo->instance);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_scene_particle_key local[] = {{0,.65f,{.27f,.9f,1,.75f}}, {.28f,1,{.13f,.76f,1,.85f}},
        {1,2,{.10f,.30f,.85f,0}}};
    const sulfur_scene_particle_key world[] = {{0,.65f,{1,.82f,.37f,.8f}}, {.28f,1,{1,.47f,.15f,.85f}},
        {1,2,{.66f,.19f,.07f,0}}};
    const sulfur_scene_particle_key spark[] = {{0,1,{1,.94f,.55f,1}}, {.35f,1,{1,.40f,.14f,.95f}}, {1,.35f,{.85f,.13f,.03f,0}}};
    sulfur_scene_particle_emitter_desc emitter = sulfur_scene_particle_emitter_default();
    emitter.max_particles = 320;
    emitter.shape = SULFUR_SAMPLE_DISC;
    emitter.dimensions.x = .30;
    emitter.lifetime = 1.8;
    emitter.lifetime_variation = .37;
    emitter.speed = .60;
    emitter.speed_variation = .32;
    emitter.angular_spread = .72;
    emitter.acceleration.y = .28;
    emitter.size = .44;
    emitter.size_variation = .20;
    emitter.angular_velocity = .9;
    emitter.emission_rate = 90;
    emitter.key_count = 3;
    emitter.seeded = true;
    emitter.seed = 861;
    emitter.presentation.mesh = meshes[SPRITE];
    emitter.presentation.atlas_columns = 4;
    emitter.presentation.atlas_rows = 1;
    emitter.presentation.atlas_frames_per_second = 13;
    for (unsigned i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        emitter.space = i == LOCAL_DUST ? SULFUR_SCENE_PARTICLE_LOCAL : SULFUR_SCENE_PARTICLE_WORLD;
        emitter.presentation.mode = i == LOCAL_DUST ? SULFUR_SCENE_PARTICLE_AXIS_BILLBOARD : SULFUR_SCENE_PARTICLE_BILLBOARD;
        emitter.keys = i == LOCAL_DUST ? local : world;
        status = sulfur_scene_particle_emitter_create(demo->instance, demo->mounts[i], &emitter, &demo->emitters[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_scene_particle_emitter_start(demo->emitters[i]);
        }
    }
    emitter.emission_rate = 0;
    emitter.lifetime = 1.25;
    emitter.lifetime_variation = .2;
    emitter.speed = 3.5;
    emitter.speed_variation = 1.4;
    emitter.angular_spread = .82;
    emitter.size = .25;
    emitter.size_variation = .12;
    emitter.gravity.y = -4.5;
    emitter.keys = spark;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_particle_emitter_create(demo->instance, UINT32_MAX, &emitter, &demo->emitters[SPARKS]);
    }
    emitter.presentation = (sulfur_scene_particle_presentation){.mesh = meshes[DEBRIS], .mode = SULFUR_SCENE_PARTICLE_MESH,
        .lit = true};
    emitter.max_particles = 128;
    emitter.keys = NULL;
    emitter.key_count = 0;
    emitter.size = .20;
    emitter.size_variation = .085;
    emitter.spin_axis = (sulfur_vec3d){1,1,.4};
    emitter.angular_velocity = 5.5;
    emitter.speed = 2.8;
    emitter.speed_variation = .8;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_particle_emitter_create(demo->instance, UINT32_MAX, &emitter, &demo->emitters[CHIPS]);
    }
    return status;
}

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    struct particle_demo *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = make_scene(demo);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_create(frame->graphics, demo->instance, &demo->renderer);
    }
    demo->burst = true;
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    struct particle_demo *demo = state;
    const uint64_t tick = sulfur_event_loop_now_ns(frame->loop);
    const double elapsed = demo->last_tick == 0 || tick == 0 ? 1. / 60 :
        fmin((double)(tick - demo->last_tick) * 1e-9, .10);
    demo->last_tick = tick;
    if (!demo->paused) {
        demo->motion += elapsed;
    }
    const float drift = .93f * (float)sin(2 * demo->motion);
    const float depth = .70f * (float)cos(2 * demo->motion);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float offset = i == LOCAL_DUST ? -2.7f : 2.7f;
        status = sulfur_scene_instance_set_local(demo->instance, demo->mounts[i],
            sulfur_transform_translation_f32((sulfur_vec3f){offset + drift,-.98f,depth}));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update_at(demo->instance, demo->motion);
    }
    if (status == SULFUR_STATUS_SUCCESS && demo->burst) {
        status = sulfur_scene_particle_emitter_emit(demo->emitters[SPARKS], 74, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_particle_emitter_emit(demo->emitters[CHIPS], 28, NULL);
        }
        demo->burst = false;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_advance_particles(demo->instance, elapsed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_prepare(demo->renderer, SULFUR_DEFORMATION_AUTO);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const struct particle_demo *demo = state;
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .direction = {.28f,-1,-.35f}, .color = {1,.92f,.75f},
            .intensity = 1.2f, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .color = {.46f,.61f,1}, .intensity = .45f, .enabled = true},
    };
    const sulfur_mat4f view = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0,-.56f,-11.7f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.22f), sulfur_transform_rotate_y_f32(demo->yaw)));
    sulfur_graphics_scene_draw draw = {.camera = {.view = view, .near_plane = .1f, .far_plane = 40},
        .depth = {.test = true, .write = true}, .additional_lights = lights, .additional_light_count = 2};
    sulfur_status status = sulfur_transform_perspective_f32(.70f, (float)frame->width / frame->height,
        draw.camera.near_plane, draw.camera.far_plane, &draw.camera.projection);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.023f,.033f,.065f,1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_draw(demo->renderer, frame->target, &draw);
    }
    const sulfur_graphics_color white = {.84f,.88f,.96f,1};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(frame->target, "Local-space dust", 26, 31, 16, (float)frame->width * .42f,
            (sulfur_graphics_color){.42f,.84f,1,1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(frame->target, "World-space dust", (float)frame->width * .55f, 31, 16,
            (float)frame->width * .42f, (sulfur_graphics_color){1,.71f,.37f,1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(frame->target,
            demo->paused ? "P resume   Space burst   S start   X stop   R restart   A/D orbit" :
            "P pause   Space burst   S start   X stop   R restart   A/D orbit",
            26, (float)frame->height - 23, 14, (float)frame->width - 52, white);
    }
    return status;
}

static sulfur_event_flow input_demo(const void *payload, void *state)
{
    const sulfur_input_event *event = payload;
    if (event->kind != SULFUR_INPUT_KEY_PRESSED) {
        return SULFUR_EVENT_CONTINUE;
    }
    struct particle_demo *demo = state;
    switch (event->control_index) {
        case KEY_SPACE: demo->burst = true; break;
        case KEY_A: demo->yaw -= .13f; break;
        case KEY_D: demo->yaw += .13f; break;
        case KEY_P:
            demo->paused = !demo->paused;
            for (unsigned i = 0; i < EMITTER_COUNT; ++i) {
                if (demo->paused) {
                    sulfur_scene_particle_emitter_pause(demo->emitters[i]);
                } else {
                    sulfur_scene_particle_emitter_resume(demo->emitters[i]);
                }
            }
            break;
        case KEY_S:
        case KEY_X:
        case KEY_R:
            for (unsigned i = 0; i < 2; ++i) {
                if (event->control_index == KEY_S) {
                    sulfur_scene_particle_emitter_start(demo->emitters[i]);
                } else if (event->control_index == KEY_X) {
                    sulfur_scene_particle_emitter_stop(demo->emitters[i], false);
                } else {
                    sulfur_scene_particle_emitter_restart(demo->emitters[i]);
                }
                if (demo->paused) {
                    sulfur_scene_particle_emitter_pause(demo->emitters[i]);
                }
            }
            demo->burst |= event->control_index == KEY_R;
            break;
        default: return SULFUR_EVENT_CONTINUE;
    }
    return SULFUR_EVENT_STOP;
}

static sulfur_status close_demo(void *state)
{
    struct particle_demo *demo = state;
    if (demo == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = demo->renderer == NULL ? SULFUR_STATUS_SUCCESS :
        sulfur_graphics_scene_renderer_destroy(demo->renderer);
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) {
        return status;
    }
    sulfur_scene_instance_destroy(demo->instance);
    sulfur_scene_destroy(demo->scene);
    for (unsigned i = 0; i < MESH_COUNT; ++i) {
        sulfur_primitive_mesh_destroy(demo->geometry[i]);
    }
    sulfur_image_destroy(demo->sprite);
    free(demo);
    return status;
}

const showcase_demo showcase_particles = {.open = open_demo, .prepare = prepare_demo, .draw = draw_demo,
    .close = close_demo, .input = input_demo};
