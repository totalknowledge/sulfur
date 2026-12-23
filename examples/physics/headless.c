#include <sulfur/physics.h>
#include "tests/integration/visual_example.h"

#include <stdio.h>

static sulfur_event_flow contact(const void *payload, void *user)
{
    const sulfur_physics_event *event = payload;
    unsigned *began = user;
    if (event->phase == SULFUR_PHYSICS_BEGIN) {
        ++*began;
        printf("contact at %.4f s, normal impulse %.6f\n", event->time,
            event->manifold.contacts[0].normal_impulse);
    }
    return SULFUR_EVENT_CONTINUE;
}

int main(int argc, char **argv)
{
    uint32_t steps = 360;
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--steps") != 0 ||
            !sulfur_example_parse_frames(argv[2], &steps))) {
        fputs("Usage: headless [--steps N]\n", stderr);
        return 2;
    }
    sulfur_physics_context *context = NULL;
    sulfur_physics_world *world = NULL;
    sulfur_status status = sulfur_physics_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_world_create(context, NULL, &world);
    }
    sulfur_physics_context_destroy(context);

    unsigned contacts = 0;
    sulfur_event_subscription subscription;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(sulfur_physics_world_events(world), sulfur_physics_contact_event_type(),
            0, contact, &contacts, &subscription);
    }
    const sulfur_physics_shape plane = {.kind = SULFUR_PHYSICS_PLANE, .plane.normal = {0, 1, 0}};
    sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    desc.shapes = &plane;
    desc.shape_count = 1;
    sulfur_physics_body ground, sample;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_add(world, &desc, &ground);
    }

    const sulfur_physics_shape sphere = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.25};
    desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
    desc.mass = 0.4;
    desc.pose.position = (sulfur_vec3d){0, 2, 0};
    desc.material.restitution = 0.48;
    desc.continuous = true;
    desc.shapes = &sphere;
    desc.shape_count = 1;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_add(world, &desc, &sample);
    }
    for (uint32_t i = 0; i < steps && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_physics_world_step(world, 1.0 / 60, NULL);
    }
    sulfur_physics_body_state state;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_get(world, sample, &state);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%u steps, %u impacts, final height %.6f m, speed %.6f m/s\n", steps, contacts,
            state.pose.position.y, sulfur_vec3d_length(state.linear_velocity));
    } else {
        fprintf(stderr, "Physics failed: %s\n", sulfur_status_string(status));
    }
    sulfur_physics_world_destroy(world);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
