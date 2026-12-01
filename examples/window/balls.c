#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/math/physics.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <time.h>

enum { BALL_COUNT = 18 };

static double elapsed_seconds(struct timespec current, struct timespec previous)
{
    return (double)(current.tv_sec - previous.tv_sec) +
           (double)(current.tv_nsec - previous.tv_nsec) * 1.0e-9;
}

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: balls [--frames N]\n", stderr);
        return 2;
    }
    sulfur_vec2f positions[BALL_COUNT];
    sulfur_vec2f velocities[BALL_COUNT];
    float radii[BALL_COUNT];
    float inverse_masses[BALL_COUNT];
    for (uint32_t i = 0U; i < BALL_COUNT; ++i) {
        positions[i] = (sulfur_vec2f){
            70.0f + (float)(i % 6U) * 120.0f,
            65.0f + (float)(i / 6U) * 125.0f,
        };
        velocities[i] = (sulfur_vec2f){
            (i % 2U == 0U ? 1.0f : -1.0f) * (80.0f + (float)i * 4.0f),
            -120.0f + (float)(i % 5U) * 45.0f,
        };
        radii[i] = 16.0f + (float)(i % 4U) * 3.0f;
        inverse_masses[i] = 0.002f + (float)(i % 4U) * 0.0008f;
    }
    const sulfur_graphics_color colors[6] = {
        {0.97f, 0.45f, 0.43f, 1.0f},
        {0.98f, 0.70f, 0.35f, 1.0f},
        {0.42f, 0.86f, 0.65f, 1.0f},
        {0.43f, 0.75f, 0.98f, 1.0f},
        {0.72f, 0.58f, 0.98f, 1.0f},
        {0.97f, 0.55f, 0.75f, 1.0f},
    };
    const sulfur_pane_config pane_config = {
        .bounds = {.x = 70, .y = 55, .width = 780U, .height = 510U},
        .stacking_order = 1,
        .visible = true,
    };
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
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *pane = NULL;
    sulfur_pane *base = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Bouncing Balls";
    config.width = 920U;
    config.height = 630U;
    config.resizable = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &pane_config, &pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Bouncing balls: close the window to exit.");
    }
    struct timespec previous = {0};
    if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &previous) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    double accumulated = 0.0;
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        struct timespec current = {0};
        if (status == SULFUR_STATUS_SUCCESS &&
            clock_gettime(CLOCK_MONOTONIC, &current) != 0) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        double elapsed = elapsed_seconds(current, previous);
        previous = current;
        accumulated += elapsed < 0.05 ? elapsed : 0.05;
        for (uint32_t step = 0U; step < 6U && accumulated >= simulation.dt &&
             status == SULFUR_STATUS_SUCCESS; ++step) {
            status = sulfur_circles_step_f32(positions, velocities, radii,
                                             inverse_masses, BALL_COUNT, &simulation);
            accumulated -= simulation.dt;
        }
        sulfur_graphics_target *target = NULL;
        bool pane_started = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.05f, 0.07f, 0.11f, 1.0f});
            sulfur_status end_status = sulfur_pane_frame_end(base);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end_status;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(pane, &target);
            pane_started = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.10f, 0.15f, 0.22f, 1.0f});
        }
        for (uint32_t i = 0U; i < BALL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
            float diameter = 2.0f * radii[i];
            status = sulfur_graphics_fill_rounded_rect(target,
                positions[i].x - radii[i], positions[i].y - radii[i],
                diameter, diameter, radii[i], colors[i % 6U]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_stroke_rect(target, 1.0f, 1.0f,
                778.0f, 508.0f, 2.0f,
                (sulfur_graphics_color){0.35f, 0.45f, 0.57f, 1.0f});
        }
        if (pane_started) {
            sulfur_status end_status = sulfur_pane_frame_end(pane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end_status;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Bouncing balls failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
