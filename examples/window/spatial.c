#include "examples/graphics/showcase.h"
#include <sulfur/physics.h>
#include <stdlib.h>

enum { CRATE_COUNT = 6 };

typedef struct draw_state {
    sulfur_graphics_geometry *cube;
    sulfur_physics_world *world;
    sulfur_physics_body crates[CRATE_COUNT];
} draw_state;

static sulfur_status open_physics(draw_state *demo)
{
    sulfur_physics_context *context;
    sulfur_status status = sulfur_physics_context_create(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_physics_world_create(context, NULL, &demo->world);
    sulfur_physics_context_destroy(context);
    sulfur_physics_body_description body = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    const sulfur_physics_shape floor = {.kind = SULFUR_PHYSICS_PLANE, .plane = {{0, 1, 0}, -1.5}};
    body.shapes = &floor;
    body.shape_count = 1;
    sulfur_physics_body ground;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_add(demo->world, &body, &ground);
    }
    const sulfur_physics_shape box = {.kind = SULFUR_PHYSICS_BOX, .half_extents = {0.44, 0.44, 0.44}};
    body = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
    body.shapes = &box;
    body.shape_count = 1;
    body.material.restitution = 0.25;
    body.material.angular_damping = 0.1;
    for (unsigned i = 0; i < CRATE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        body.pose.position = (sulfur_vec3d){(double)(i % 3) * 1.3 - 1.3, (double)(i / 3) * 1.8 + 0.5,
            i < 3 ? 0.2 : -0.65};
        body.angular_velocity = (sulfur_vec3d){0.45 + 0.12 * i, 0.8 - 0.18 * i, 0.25};
        status = sulfur_physics_body_add(demo->world, &body, &demo->crates[i]);
    }
    return status;
}

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    draw_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float positions[8][3] = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const float colors[8][4] = {
        {0.96f, 0.32f, 0.30f, 1.0f}, {0.95f, 0.72f, 0.28f, 1.0f},
        {0.32f, 0.86f, 0.43f, 1.0f}, {0.29f, 0.77f, 0.93f, 1.0f},
        {0.74f, 0.42f, 0.95f, 1.0f}, {0.98f, 0.52f, 0.65f, 1.0f},
        {0.48f, 0.88f, 0.84f, 1.0f}, {0.88f, 0.85f, 0.38f, 1.0f},
    };
    const uint32_t indices[36] = {
        0U, 2U, 1U, 0U, 3U, 2U,
        4U, 5U, 6U, 4U, 6U, 7U,
        0U, 1U, 5U, 0U, 5U, 4U,
        3U, 7U, 6U, 3U, 6U, 2U,
        1U, 2U, 6U, 1U, 6U, 5U,
        0U, 4U, 7U, 0U, 7U, 3U,
    };
    const sulfur_graphics_geometry_description desc = {
        .positions = &positions[0][0],
        .position_components = 3U,
        .vertex_count = 8U,
        .colors = &colors[0][0],
        .indices = indices,
        .index_count = 36U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &demo->cube);
    }
    return status == SULFUR_STATUS_SUCCESS && mode == 1 ? open_physics(demo) : status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    (void)frame;
    draw_state *demo = state;
    return demo->world == NULL ? SULFUR_STATUS_SUCCESS : sulfur_physics_world_step(demo->world, 1.0 / 60, NULL);
}

static sulfur_status draw_physics(const draw_state *demo, const showcase_frame *frame,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    sulfur_mat4f view;
    const sulfur_mat4f camera = sulfur_mat4f_multiply(sulfur_transform_rotate_y_f32(0.36f),
        sulfur_mat4f_multiply(sulfur_transform_rotate_x_f32(-0.28f),
            sulfur_transform_translation_f32((sulfur_vec3f){0, 0.8f, 8.5f})));
    sulfur_status status = sulfur_transform_inverse_f32(camera, &view);
    const sulfur_mat4f floor = sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){0, -1.56f, 0}),
        sulfur_transform_scale_f32((sulfur_vec3f){3.5f, 0.06f, 2.15f}));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial(frame->target, demo->cube,
            (sulfur_graphics_color){0.32f, 0.42f, 0.52f, 1}, floor, view, projection, depth);
    }
    for (unsigned i = 0; i < CRATE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_physics_body_state body;
        status = sulfur_physics_body_get(demo->world, demo->crates[i], &body);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const sulfur_quatd q = body.pose.rotation;
        const sulfur_vec3d p = body.pose.position;
        sulfur_mat4f rotation;
        status = sulfur_transform_from_quat_f32((sulfur_quatf){(float)q.x, (float)q.y, (float)q.z, (float)q.w},
            &rotation);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_mat4f model = sulfur_mat4f_multiply(
                sulfur_transform_translation_f32((sulfur_vec3f){(float)p.x, (float)p.y, (float)p.z}),
                sulfur_mat4f_multiply(rotation, sulfur_transform_scale_uniform_f32(0.44f)));
            status = sulfur_graphics_draw_spatial(frame->target, demo->cube,
                (sulfur_graphics_color){1, 1, 1, 1}, model, view, projection, depth);
        }
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const draw_state *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true,
        .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    const float phase = (float)frame->elapsed;
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.07f, 0.09f, 0.14f, 1.0f});
    }
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
        frame->height != 0U) {
        float aspect = (float)frame->width / (float)frame->height;
        if (demo->world != NULL || ((uint32_t)(phase * 0.4f) & 1U) == 0U) {
            status = sulfur_transform_perspective_f32(1.05f, aspect,
                0.1f, 50.0f, &projection);
        } else {
            status = sulfur_transform_orthographic_f32(-3.2f * aspect,
                3.2f * aspect, -3.2f, 3.2f, 0.1f, 50.0f, &projection);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
        frame->height != 0U) {
        if (demo->world != NULL) {
            return draw_physics(demo, frame, projection, depth);
        }
        sulfur_mat4f camera = sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(phase * 0.22f),
            sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, 8.0f}));
        sulfur_mat4f view;
        status = sulfur_transform_inverse_f32(camera, &view);
        const sulfur_vec3f offsets[3] = {
            {-1.0f, 0.0f, 0.0f}, {0.8f, 0.2f, -0.6f},
            {0.0f, -0.75f, 0.7f},
        };
        const float scales[3] = {1.3f, 1.1f, 0.85f};
        for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_mat4f model = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(offsets[i]),
                sulfur_transform_compose_f32(
                    sulfur_transform_rotate_y_f32(phase * (0.7f + 0.3f * (float)i)),
                    sulfur_transform_compose_f32(
                        sulfur_transform_rotate_x_f32(phase * (0.4f + 0.2f * (float)i)),
                        sulfur_transform_scale_uniform_f32(scales[i]))));
            status = sulfur_graphics_draw_spatial(target, demo->cube, white,
                model, view, projection, depth);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_fill_rect(target, 20.0f, 20.0f, 170.0f,
            5.0f, (sulfur_graphics_color){0.95f, 0.75f, 0.30f, 1.0f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    draw_state *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->cube != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->cube);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_physics_world_destroy(demo->world);
    free(demo);
    return status;
}

const showcase_demo showcase_spatial = {.open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo};
