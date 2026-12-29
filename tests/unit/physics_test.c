#include <sulfur/physics.h>

#include <assert.h>
#include <math.h>

static sulfur_physics_world *world_create(sulfur_physics_dimension dimensions, sulfur_vec3d gravity,
    sulfur_physics_precision precision)
{
    sulfur_physics_context *context;
    sulfur_physics_world *world;
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(dimensions);
    config.gravity = gravity;
    config.precision = precision;
    config.fixed_step = 0.01;
    config.substeps = 1;
    assert(sulfur_physics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_world_create(context, &config, &world) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_context_destroy(context);
    return world;
}

static sulfur_physics_body add(sulfur_physics_world *world, sulfur_physics_motion motion,
    const sulfur_physics_shape *shape, sulfur_vec3d position)
{
    sulfur_physics_body_description desc = sulfur_physics_body_defaults(motion);
    desc.pose.position = position;
    desc.shapes = shape;
    desc.shape_count = 1;
    sulfur_physics_body body;
    assert(sulfur_physics_body_add(world, &desc, &body) == SULFUR_STATUS_SUCCESS);
    return body;
}

static sulfur_physics_body_state read_body(sulfur_physics_world *world, sulfur_physics_body body)
{
    sulfur_physics_body_state state;
    assert(sulfur_physics_body_get(world, body, &state) == SULFUR_STATUS_SUCCESS);
    return state;
}

static void tick(sulfur_physics_world *world, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        assert(sulfur_physics_world_step(world, 0.01, NULL) == SULFUR_STATUS_SUCCESS);
    }
}

static void forces_and_worlds(void)
{
    sulfur_physics_world *fast = world_create(SULFUR_PHYSICS_2D, (sulfur_vec3d){0, -10, 0}, SULFUR_PHYSICS_FLOAT32);
    sulfur_physics_world *still = world_create(SULFUR_PHYSICS_2D, (sulfur_vec3d){0}, SULFUR_PHYSICS_FLOAT64);
    const sulfur_physics_shape circle = {.kind = SULFUR_PHYSICS_CIRCLE, .radius = 1};
    const sulfur_physics_body a = add(fast, SULFUR_PHYSICS_DYNAMIC, &circle, (sulfur_vec3d){0});
    const sulfur_physics_body b = add(still, SULFUR_PHYSICS_DYNAMIC, &circle, (sulfur_vec3d){0});
    sulfur_physics_body_state state;
    assert(a != b && sulfur_physics_body_get(still, a, &state) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_physics_body_add_force(fast, a, (sulfur_vec3d){10, 0, 0},
        (sulfur_vec3d){0, 1, 0}) == SULFUR_STATUS_SUCCESS);
    uint32_t steps;
    assert(sulfur_physics_world_step(fast, 0.004, &steps) == SULFUR_STATUS_SUCCESS && steps == 0);
    assert(sulfur_physics_world_step(fast, 0.006, &steps) == SULFUR_STATUS_SUCCESS && steps == 1);
    state = read_body(fast, a);
    assert(fabs(state.linear_velocity.x - 0.1) < 1e-6);
    assert(fabs(state.linear_velocity.y + 0.1) < 1e-6);
    assert(fabs(state.angular_velocity.z + 0.2) < 1e-6);
    assert(fabs(state.angular_acceleration.z + 20) < 1e-6);
    assert(read_body(still, b).pose.position.y == 0);
    assert(sulfur_physics_body_set_sleeping(fast, a, true) == SULFUR_STATUS_SUCCESS);
    tick(fast, 1);
    assert(read_body(fast, a).sleeping);
    assert(sulfur_physics_body_add_impulse(fast, a, (sulfur_vec3d){2, 0, 0},
        state.pose.position) == SULFUR_STATUS_SUCCESS);
    assert(!read_body(fast, a).sleeping && read_body(fast, a).linear_velocity.x == 2);
    assert(sulfur_physics_body_set_velocity(fast, a, (sulfur_vec3d){0, 0, 1},
        (sulfur_vec3d){0}) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_physics_body_remove(fast, a) == SULFUR_STATUS_SUCCESS);
    assert(add(fast, SULFUR_PHYSICS_DYNAMIC, &circle, (sulfur_vec3d){0}) != a);
    assert(sulfur_physics_body_get(fast, a, &state) == SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_physics_world_destroy(still);
    sulfur_physics_world_destroy(fast);
}

static void contacts_and_sleep(void)
{
    sulfur_physics_world *world = world_create(SULFUR_PHYSICS_3D, (sulfur_vec3d){0, -10, 0}, SULFUR_PHYSICS_FLOAT64);
    const sulfur_physics_shape plane = {.kind = SULFUR_PHYSICS_PLANE, .plane.normal = {0, 1, 0}};
    const sulfur_physics_shape box = {.kind = SULFUR_PHYSICS_BOX, .half_extents = {0.5, 0.5, 0.5}};
    const sulfur_physics_body floor = add(world, SULFUR_PHYSICS_STATIC, &plane, (sulfur_vec3d){0});
    const sulfur_physics_body crate = add(world, SULFUR_PHYSICS_DYNAMIC, &box, (sulfur_vec3d){0, 2, 0});
    tick(world, 180);
    const sulfur_physics_body_state state = read_body(world, crate);
    assert(fabs(state.pose.position.y - 0.5) < 0.004 && state.sleeping);
    const sulfur_physics_manifold *contacts;
    size_t count;
    assert(sulfur_physics_world_get_contacts(world, &contacts, &count) == SULFUR_STATUS_SUCCESS);
    assert(count == 1 && contacts[0].count == 4 && contacts[0].a == floor && contacts[0].b == crate);
    assert(contacts[0].contacts[0].normal.y > 0.999);
    assert(sulfur_physics_body_remove(world, floor) == SULFUR_STATUS_SUCCESS);
    assert(!read_body(world, crate).sleeping);
    tick(world, 1);
    assert(read_body(world, crate).linear_velocity.y < -0.09);
    sulfur_physics_world_destroy(world);
}

static void convex_contacts(void)
{
    for (unsigned dimension = 2; dimension <= 3; ++dimension) {
        const unsigned planar = dimension == 2;
        sulfur_physics_world *world = world_create(planar ? SULFUR_PHYSICS_2D : SULFUR_PHYSICS_3D,
            (sulfur_vec3d){0}, SULFUR_PHYSICS_FLOAT64);
        const sulfur_physics_shape box = {.kind = SULFUR_PHYSICS_BOX, .half_extents = {2, 3, 4}};
        const sulfur_physics_shape sphere = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.2};
        const sulfur_physics_body wall = add(world, SULFUR_PHYSICS_STATIC, &box, (sulfur_vec3d){0});
        const sulfur_physics_body ball = add(world, SULFUR_PHYSICS_DYNAMIC, &sphere, (sulfur_vec3d){0});
        tick(world, 1);
        const sulfur_physics_manifold *contacts;
        size_t count;
        assert(sulfur_physics_world_get_contacts(world, &contacts, &count) == SULFUR_STATUS_SUCCESS);
        assert(count == 1 && contacts[0].a == wall && contacts[0].b == ball);
        assert(fabs(contacts[0].contacts[0].penetration - 2.2) < 1e-6);
        assert(fabs(read_body(world, ball).pose.position.x) > 1);
        sulfur_physics_world_destroy(world);
    }
}

static void queries_and_compound(void)
{
    sulfur_physics_world *world = world_create(SULFUR_PHYSICS_3D, (sulfur_vec3d){0}, SULFUR_PHYSICS_FLOAT64);
    const sulfur_vec3d vertices[] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_physics_shape mesh = {.kind = SULFUR_PHYSICS_TRIANGLE_MESH,
        .mesh = {vertices, indices, 3, 3}};
    const sulfur_physics_shape shapes[] = {
        {.kind = SULFUR_PHYSICS_CAPSULE, .local.position = {-2, 0, 0}, .capsule = {0.5, 0.7}},
        {.kind = SULFUR_PHYSICS_SPHERE, .local.position = {2, 0, 0}, .radius = 0.5},
    };
    sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    desc.shapes = shapes;
    desc.shape_count = 2;
    desc.layers = 2;
    sulfur_physics_body compound;
    assert(sulfur_physics_body_add(world, &desc, &compound) == SULFUR_STATUS_SUCCESS);
    const sulfur_physics_body surface = add(world, SULFUR_PHYSICS_STATIC, &mesh, (sulfur_vec3d){0});
    sulfur_physics_hit hit;
    const sulfur_physics_query_filter filter = {.layers = 1, .mask = 2};
    assert(sulfur_physics_world_raycast(world, (sulfur_vec3d){-2, 0, 3}, (sulfur_vec3d){0, 0, -4},
        &filter, &hit) == SULFUR_STATUS_SUCCESS && hit.body == compound && hit.shape == 0);
    assert(fabs(hit.fraction - 0.625) < 1e-5 && hit.normal.z > 0.99);
    assert(sulfur_physics_world_raycast(world, (sulfur_vec3d){0, 0, 3}, (sulfur_vec3d){0, 0, -4},
        NULL, &hit) == SULFUR_STATUS_SUCCESS && hit.body == surface);
    assert(fabs(hit.fraction - 0.75) < 1e-5);
    assert(sulfur_physics_world_raycast(world, (sulfur_vec3d){0, 0, 3}, (sulfur_vec3d){0, 0, -4},
        &filter, &hit) == SULFUR_STATUS_SUCCESS && hit.body == 0);
    const sulfur_physics_shape ball = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.25};
    assert(sulfur_physics_world_sweep(world, &ball, (sulfur_physics_pose){.position = {2, 0, 3}},
        (sulfur_vec3d){0, 0, -4}, &filter, &hit) == SULFUR_STATUS_SUCCESS && hit.body == compound && hit.shape == 1);
    assert(fabs(hit.fraction - 0.5625) < 1e-5);
    size_t count;
    sulfur_physics_body matched[1];
    assert(sulfur_physics_world_overlap(world, &ball, (sulfur_physics_pose){.position = {2, 0, 0}},
        NULL, matched, 1, &count) == SULFUR_STATUS_SUCCESS && count == 1 && matched[0] == compound);
    const sulfur_vec3d hull_points[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const sulfur_physics_shape hull = {.kind = SULFUR_PHYSICS_CONVEX_HULL, .hull = {hull_points, 4}};
    const sulfur_physics_body tetrahedron = add(world, SULFUR_PHYSICS_STATIC, &hull, (sulfur_vec3d){4, 0, 0});
    assert(sulfur_physics_world_raycast(world, (sulfur_vec3d){4.25, 0.25, 2}, (sulfur_vec3d){0, 0, -3},
        NULL, &hit) == SULFUR_STATUS_SUCCESS && hit.body == tetrahedron && fabs(hit.fraction - 0.5) < 1e-5);
    sulfur_physics_world_destroy(world);
}

static void joints(void)
{
    for (sulfur_physics_joint_kind kind = SULFUR_PHYSICS_DISTANCE; kind <= SULFUR_PHYSICS_SLIDER; ++kind) {
        sulfur_physics_world *world = world_create(SULFUR_PHYSICS_2D, (sulfur_vec3d){0}, SULFUR_PHYSICS_FLOAT64);
        const sulfur_physics_shape ball = {.kind = SULFUR_PHYSICS_CIRCLE, .radius = 0.1};
        const sulfur_physics_body a = add(world, SULFUR_PHYSICS_STATIC, &ball, (sulfur_vec3d){0});
        const sulfur_physics_body b = add(world, SULFUR_PHYSICS_DYNAMIC, &ball, (sulfur_vec3d){2, 0, 0});
        const bool hinge = kind == SULFUR_PHYSICS_HINGE;
        const sulfur_physics_joint_description desc = {.kind = kind, .a = a, .b = b, .distance = 2,
            .anchor_a = kind == SULFUR_PHYSICS_FIXED || hinge ? (sulfur_vec3d){2, 0, 0} : (sulfur_vec3d){0},
            .axis_a = hinge ? (sulfur_vec3d){0, 0, 1} : (sulfur_vec3d){1, 0, 0},
            .axis_b = {0, 0, 1}, .stiffness = 150, .damping = 18};
        sulfur_physics_joint joint;
        assert(sulfur_physics_joint_add(world, &desc, &joint) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_physics_body_set_velocity(world, b, (sulfur_vec3d){2, 2, 0},
            (sulfur_vec3d){0, 0, 2}) == SULFUR_STATUS_SUCCESS);
        tick(world, 100);
        const sulfur_physics_body_state state = read_body(world, b);
        if (kind == SULFUR_PHYSICS_DISTANCE || kind == SULFUR_PHYSICS_SPRING) {
            assert(fabs(sulfur_vec3d_length(state.pose.position) - 2) < 0.05);
        } else {
            assert(fabs(state.pose.position.y) < 0.01);
            assert(kind == SULFUR_PHYSICS_SLIDER ? state.pose.position.x > 3 : fabs(state.pose.position.x - 2) < 0.01);
            assert(hinge ? state.angular_velocity.z > 1.9 : fabs(state.angular_velocity.z) < 0.01);
        }
        assert(sulfur_physics_joint_remove(world, joint) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_physics_joint_remove(world, joint) == SULFUR_STATUS_INVALID_ARGUMENT);
        sulfur_physics_world_destroy(world);
    }
}

static void continuous_colliding_spheres(void)
{
    const struct {
        sulfur_physics_dimension dimension;
        uint32_t ccd_iterations;
        unsigned steps;
    } cases[] = {
        {SULFUR_PHYSICS_2D, 24, 150},
        {SULFUR_PHYSICS_3D, 24, 150},
        {SULFUR_PHYSICS_3D, 4, 100},
        {SULFUR_PHYSICS_3D, 2, 100},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        sulfur_physics_context *context;
        sulfur_physics_world *world;
        sulfur_physics_world_configuration config = sulfur_physics_world_defaults(cases[c].dimension);
        config.gravity = (sulfur_vec3d){0, -18, 0};
        config.ccd_iterations = cases[c].ccd_iterations;
        assert(sulfur_physics_context_create(&context) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_physics_world_create(context, &config, &world) == SULFUR_STATUS_SUCCESS);
        sulfur_physics_context_destroy(context);

        const sulfur_physics_shape wall = {.kind = SULFUR_PHYSICS_BOX, .half_extents = {0.25, 16, 2}};
        (void)add(world, SULFUR_PHYSICS_STATIC, &wall, (sulfur_vec3d){-8.25, 0, 0});
        (void)add(world, SULFUR_PHYSICS_STATIC, &wall, (sulfur_vec3d){8.25, 0, 0});

        const sulfur_physics_shape peg = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.15};
        for (int row = 0; row < 12; ++row) {
            const int count = row % 2 == 0 ? 14 : 13;
            const double offset = (count - 1) * 0.5;
            for (int col = 0; col < count; ++col) {
                (void)add(world, SULFUR_PHYSICS_STATIC, &peg,
                    (sulfur_vec3d){(col - offset) * 1.1, 4.0 - row * 0.9, 0});
            }
        }

        const sulfur_physics_shape ball_shape = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.24};
        sulfur_physics_body balls[192];
        for (int i = 0; i < 192; ++i) {
            sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
            desc.pose.position = (sulfur_vec3d){((i % 16) - 7.5) * 0.85, 6.0 + (i / 16) * 0.7, 0};
            desc.shapes = &ball_shape;
            desc.shape_count = 1;
            desc.continuous = true;
            assert(sulfur_physics_body_add(world, &desc, &balls[i]) == SULFUR_STATUS_SUCCESS);
        }

        for (unsigned step = 0; step < cases[c].steps; ++step) {
            assert(sulfur_physics_world_step_seconds(world, 1.0 / 120.0, NULL) == SULFUR_STATUS_SUCCESS);
        }
        for (int i = 0; i < 192; ++i) {
            const sulfur_physics_body_state state = read_body(world, balls[i]);
            assert(isfinite(state.pose.position.x) && isfinite(state.pose.position.y) &&
                isfinite(state.pose.position.z));
            assert(isfinite(state.linear_velocity.x) && isfinite(state.linear_velocity.y) &&
                isfinite(state.linear_velocity.z));
            assert(fabs(state.pose.position.x) <= 8.0);
        }
        sulfur_physics_world_destroy(world);
    }
}

int main(void)
{
    forces_and_worlds();
    contacts_and_sleep();
    convex_contacts();
    queries_and_compound();
    joints();
    continuous_colliding_spheres();
    return 0;
}
