#include "examples/graphics/showcase.h"

#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>

#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { LUT_SIZE = 16, BLOCK_COUNT = 7, MESH_COUNT = 3 };

struct post_demo {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_texture *lut;
    sulfur_primitive_mesh *geometry[MESH_COUNT];
    sulfur_mesh_section sections[MESH_COUNT][6];
    sulfur_mesh_material materials[MESH_COUNT];
    sulfur_post_process post;
    float yaw;
    bool grading, lut_enabled, paused;
};

/* A warm, slightly crushed grade stored as an N*N by N strip of N blue slices. */
static sulfur_status create_lut(sulfur_graphics_context *graphics, sulfur_graphics_texture **lut)
{
    static uint8_t rgba[LUT_SIZE][LUT_SIZE * LUT_SIZE][4];
    for (uint32_t g = 0; g < LUT_SIZE; ++g) {
        for (uint32_t x = 0; x < LUT_SIZE * LUT_SIZE; ++x) {
            const float r = (float)(x % LUT_SIZE) / (LUT_SIZE - 1), b = (float)(x / LUT_SIZE) / (LUT_SIZE - 1);
            const float green = (float)g / (LUT_SIZE - 1);
            const float curve[3] = {powf(r, .85f), powf(green, 1.05f) * .96f, powf(b, 1.25f) * .82f};
            for (unsigned c = 0; c < 3; ++c) rgba[g][x][c] = (uint8_t)lrintf(255.f * fminf(curve[c], 1.f));
            rgba[g][x][3] = 255;
        }
    }
    return sulfur_graphics_texture_create(graphics, LUT_SIZE * LUT_SIZE, LUT_SIZE, &rgba[0][0][0], lut);
}

static sulfur_status add_mesh(struct post_demo *demo, unsigned index, sulfur_vec3f color, sulfur_vec3f emissive,
    uint32_t *mesh)
{
    const sulfur_primitive_box_description box = {1, 1, 1, 1U, 1U, 1U, SULFUR_BOX_ALL_FACES};
    sulfur_status status = index == 2U ?
        sulfur_primitive_sphere(.5f, 32U, 16U, NULL, &demo->geometry[index]) :
        sulfur_primitive_box(&box, NULL, &demo->geometry[index]);
    sulfur_scene_mesh source = {.name = "Post-processing mesh"};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_asset_from_primitive(demo->geometry[index], demo->sections[index], 6U, &source.geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    demo->materials[index] = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    demo->materials[index].diffuse = color;
    demo->materials[index].emissive = emissive;
    demo->materials[index].pbr.emissive_intensity = index == 2U ? 6.f : 1.f;
    demo->materials[index].pbr.roughness = .6f;
    for (uint32_t i = 0U; i < source.geometry.section_count; ++i) demo->sections[index][i].material = 0U;
    source.geometry.materials = &demo->materials[index];
    source.geometry.material_count = 1U;
    return sulfur_scene_add_mesh(demo->scene, &source, mesh);
}

static sulfur_status add_node(struct post_demo *demo, uint32_t mesh, sulfur_vec3f position, sulfur_vec3f scale)
{
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = mesh;
    node.local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(position), sulfur_transform_scale_f32(scale));
    uint32_t id;
    return sulfur_scene_add_node(demo->scene, &node, &id);
}

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    struct post_demo *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    demo->post = sulfur_post_process_default();
    demo->post.ambient_occlusion.enabled = true;
    demo->post.ambient_occlusion.radius = .6f;
    demo->post.ambient_occlusion.intensity = 1.6f;
    demo->post.bloom.enabled = true;
    demo->post.bloom.threshold = .9f;
    demo->post.color.saturation = 1.15f;
    demo->post.color.contrast = 1.08f;
    demo->post.color.tint = (sulfur_vec3f){1.04f, .98f, .9f};
    demo->post.color.lut_strength = .85f;
    demo->grading = demo->lut_enabled = true;
    uint32_t floor, block, lamp;
    sulfur_status status = sulfur_scene_create(NULL, &demo->scene);
    if (status == SULFUR_STATUS_SUCCESS) status = add_mesh(demo, 0U, (sulfur_vec3f){.62f, .6f, .56f}, (sulfur_vec3f){0}, &floor);
    if (status == SULFUR_STATUS_SUCCESS) status = add_mesh(demo, 1U, (sulfur_vec3f){.35f, .55f, .8f}, (sulfur_vec3f){0}, &block);
    if (status == SULFUR_STATUS_SUCCESS) status = add_mesh(demo, 2U, (sulfur_vec3f){1, .8f, .5f}, (sulfur_vec3f){1, .7f, .3f}, &lamp);
    if (status == SULFUR_STATUS_SUCCESS) status = add_node(demo, floor, (sulfur_vec3f){0, -.1f, 0}, (sulfur_vec3f){9, .2f, 9});
    for (unsigned i = 0U; i < BLOCK_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float angle = (float)i * 6.2831853f / BLOCK_COUNT;
        const float height = .6f + .35f * (float)(i % 3U);
        status = add_node(demo, block, (sulfur_vec3f){2.6f * cosf(angle), height * .5f, 2.6f * sinf(angle)},
            (sulfur_vec3f){.9f, height, .9f});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = add_node(demo, block, (sulfur_vec3f){0, .4f, 0}, (sulfur_vec3f){1.6f, .8f, 1.6f});
    if (status == SULFUR_STATUS_SUCCESS) status = add_node(demo, lamp, (sulfur_vec3f){0, 1.25f, 0}, (sulfur_vec3f){.7f, .7f, .7f});
    sulfur_scene_light sun = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
    sun.direction = (sulfur_vec3f){-.4f, -1, -.3f};
    sun.intensity = 1.4f;
    sulfur_scene_light sky = sulfur_scene_light_default(SULFUR_LIGHT_AMBIENT);
    sky.color = (sulfur_vec3f){.75f, .85f, 1};
    sky.intensity = .7f;
    sulfur_scene_node light = sulfur_scene_node_default();
    uint32_t id;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_light(demo->scene, &sun, &light.light);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_node(demo->scene, &light, &id);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_light(demo->scene, &sky, &light.light);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_node(demo->scene, &light, &id);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(sulfur_scene_get_asset(demo->scene), &demo->instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(demo->instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_create(frame->graphics, demo->instance, &demo->renderer);
    if (status == SULFUR_STATUS_SUCCESS) status = create_lut(frame->graphics, &demo->lut);
    return status;
}

static sulfur_event_flow key(const void *payload, void *state)
{
    struct post_demo *demo = state;
    const sulfur_input_event *event = payload;
    if (event->kind != SULFUR_INPUT_KEY_PRESSED) return SULFUR_EVENT_CONTINUE;
    switch (event->control_index) {
    case KEY_1: demo->post.ambient_occlusion.enabled = !demo->post.ambient_occlusion.enabled; break;
    case KEY_2: demo->post.bloom.enabled = !demo->post.bloom.enabled; break;
    case KEY_3: demo->grading = !demo->grading; break;
    case KEY_4: demo->lut_enabled = !demo->lut_enabled; break;
    case KEY_SPACE: demo->paused = !demo->paused; break;
    default: return SULFUR_EVENT_CONTINUE;
    }
    return SULFUR_EVENT_STOP;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    struct post_demo *demo = state;
    if (!demo->paused) demo->yaw += frame->window != NULL ? .006f : .4f;
    demo->post.color.enabled = demo->grading;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    struct post_demo *demo = state;
    const sulfur_mat4f view = sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){0, -.4f, -9.5f}),
        sulfur_mat4f_multiply(sulfur_transform_rotate_x_f32(.5f), sulfur_transform_rotate_y_f32(demo->yaw)));
    sulfur_graphics_scene_draw params = {.camera = {.view = view, .near_plane = .1f, .far_plane = 60.f},
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .post_process = &demo->post, .grading_lut = demo->grading && demo->lut_enabled ? demo->lut : NULL};
    sulfur_status status = sulfur_transform_perspective_f32(.7f, (float)frame->width / (float)frame->height,
        .1f, 60.f, &params.camera.projection);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.05f, .07f, .1f, 1});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_prepare(demo->renderer, SULFUR_DEFORMATION_AUTO);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_draw(demo->renderer, frame->target, &params);
    char label[200];
    snprintf(label, sizeof(label), "1 ambient occlusion %s   2 bloom %s   3 color grade %s   4 LUT %s   Space %s",
        demo->post.ambient_occlusion.enabled ? "on" : "off", demo->post.bloom.enabled ? "on" : "off",
        demo->grading ? "on" : "off", demo->grading && demo->lut_enabled ? "on" : "off", demo->paused ? "resume" : "pause");
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(frame->target, label, 24, (float)frame->height - 26, 14,
            (float)frame->width - 48.f, (sulfur_graphics_color){.92f, .95f, 1, 1});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    struct post_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->renderer != NULL) status = sulfur_graphics_scene_renderer_destroy(demo->renderer);
    sulfur_graphics_texture_release(demo->lut);
    sulfur_scene_instance_destroy(demo->instance);
    sulfur_scene_destroy(demo->scene);
    for (unsigned i = 0U; i < MESH_COUNT; ++i) sulfur_primitive_mesh_destroy(demo->geometry[i]);
    free(demo);
    return status;
}

const showcase_demo showcase_post_processing = {
    .open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo, .input = key,
};
