#include "examples/graphics/showcase.h"
#include <sulfur/math/physics.h>
#include <stdlib.h>

enum { BALL_COUNT = 18 };
typedef struct ball_state {
    sulfur_vec2f positions[BALL_COUNT], velocities[BALL_COUNT];
    float radii[BALL_COUNT], inverse_masses[BALL_COUNT];
} ball_state;

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)frame;
    (void)mode;
    ball_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0U; i < BALL_COUNT; ++i) {
        demo->positions[i] = (sulfur_vec2f){
            70.0f + (float)(i % 6U) * 120.0f,
            65.0f + (float)(i / 6U) * 125.0f,
        };
        demo->velocities[i] = (sulfur_vec2f){
            (i % 2U == 0U ? 1.0f : -1.0f) * (80.0f + (float)i * 4.0f),
            -120.0f + (float)(i % 5U) * 45.0f,
        };
        demo->radii[i] = 16.0f + (float)(i % 4U) * 3.0f;
        demo->inverse_masses[i] = 0.002f + (float)(i % 4U) * 0.0008f;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    (void)frame;
    ball_state *demo = state;
    const sulfur_circle_step_config_f32 simulation = {
        .min = {0.0f, 0.0f},
        .max = {780.0f, 510.0f},
        .acceleration = {0.0f, 180.0f},
        .dt = 1.0f / 120.0f,
        .restitution = 0.88f,
        .restitution_velocity_threshold = 8.0f,
        .substeps = 2U,
        .solver_iterations = 4U,
    };
    sulfur_status status = sulfur_circles_step_f32(demo->positions, demo->velocities, demo->radii,
        demo->inverse_masses, BALL_COUNT, &simulation);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_circles_step_f32(demo->positions, demo->velocities, demo->radii,
            demo->inverse_masses, BALL_COUNT, &simulation);
    return status;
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
        float diameter = 2.0f * demo->radii[i];
        status = sulfur_graphics_fill_rounded_rect(target,
            demo->positions[i].x - demo->radii[i], demo->positions[i].y - demo->radii[i],
            diameter, diameter, demo->radii[i], colors[i % 6U]);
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
    free(state);
    return SULFUR_STATUS_SUCCESS;
}

const showcase_demo showcase_balls = {
    .open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo,
};
