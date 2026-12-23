#include "examples/graphics/showcase.h"
#include <sulfur/physics.h>
#include <stdlib.h>

enum { BALL_COUNT = 18 };
typedef struct ball_state {
    sulfur_physics_world *world;
    sulfur_physics_body bodies[BALL_COUNT];
    float radii[BALL_COUNT];
} ball_state;

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)frame;
    (void)mode;
    ball_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_physics_context *context;
    sulfur_status status = sulfur_physics_context_create(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_2D);
    config.gravity = (sulfur_vec3d){0, 180, 0};
    config.meters_per_unit = 0.01;
    status = sulfur_physics_world_create(context, &config, &demo->world);
    sulfur_physics_context_destroy(context);
    const sulfur_physics_shape walls[] = {
        {.kind = SULFUR_PHYSICS_PLANE, .plane = {{1, 0, 0}, 0}},
        {.kind = SULFUR_PHYSICS_PLANE, .plane = {{-1, 0, 0}, -780}},
        {.kind = SULFUR_PHYSICS_PLANE, .plane = {{0, 1, 0}, 0}},
        {.kind = SULFUR_PHYSICS_PLANE, .plane = {{0, -1, 0}, -510}},
    };
    sulfur_physics_body_description boundary = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    boundary.shapes = walls;
    boundary.shape_count = sizeof(walls) / sizeof(*walls);
    boundary.material.friction = 0;
    sulfur_physics_body wall;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_add(demo->world, &boundary, &wall);
    }
    for (uint32_t i = 0; i < BALL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        demo->radii[i] = 16.0f + (float)(i % 4U) * 3.0f;
        const sulfur_physics_shape circle = {.kind = SULFUR_PHYSICS_CIRCLE, .radius = demo->radii[i]};
        sulfur_physics_body_description ball = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
        ball.pose.position = (sulfur_vec3d){70.0 + (i % 6U) * 120.0, 65.0 + (i / 6U) * 125.0, 0};
        ball.linear_velocity = (sulfur_vec3d){
            (i % 2U == 0U ? 1.0 : -1.0) * (80.0 + i * 4.0), -120.0 + (i % 5U) * 45.0, 0};
        ball.mass = 1 / (0.002 + (i % 4U) * 0.0008);
        ball.material = (sulfur_physics_material){.restitution = 0.88};
        ball.shapes = &circle;
        ball.shape_count = 1;
        status = sulfur_physics_body_add(demo->world, &ball, &demo->bodies[i]);
    }
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    (void)frame;
    ball_state *demo = state;
    return sulfur_physics_world_step(demo->world, 1.0 / 60, NULL);
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const ball_state *demo = state;
    sulfur_graphics_target *target = frame->target;
    const sulfur_graphics_color colors[6] = {
        {0.97f, 0.45f, 0.43f, 1.0f},
        {0.98f, 0.70f, 0.35f, 1.0f},
        {0.42f, 0.86f, 0.65f, 1.0f},
        {0.43f, 0.75f, 0.98f, 1.0f},
        {0.72f, 0.58f, 0.98f, 1.0f},
        {0.97f, 0.55f, 0.75f, 1.0f},
    };
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.1f, .15f, .22f, 1});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_orthographic(target, 0, 780, 0, 510);
    for (uint32_t i = 0U; i < BALL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_physics_body_state body;
        status = sulfur_physics_body_get(demo->world, demo->bodies[i], &body);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float diameter = 2.0f * demo->radii[i];
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)body.pose.position.x - demo->radii[i], (float)body.pose.position.y - demo->radii[i],
                diameter, diameter, demo->radii[i], colors[i % 6U]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_rect(target, 1.0f, 1.0f,
            778.0f, 508.0f, 2.0f,
            (sulfur_graphics_color){0.35f, 0.45f, 0.57f, 1.0f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    ball_state *demo = state;
    sulfur_physics_world_destroy(demo->world);
    free(demo);
    return SULFUR_STATUS_SUCCESS;
}

const showcase_demo showcase_balls = {
    .open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo,
};
