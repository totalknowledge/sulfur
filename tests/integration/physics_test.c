#include <sulfur/scene_physics.h>
#include <sulfur/format/scene_document.h>

#include <assert.h>
#include <math.h>
#include <string.h>

typedef struct event_log {
    uint64_t world;
    unsigned begin, persist, end;
} event_log;

static sulfur_event_flow receive(const void *payload, void *user)
{
    const sulfur_physics_event *event = payload;
    event_log *log = user;
    assert(event->world_id == log->world);
    assert(event->manifold.count > 0);
    switch (event->phase) {
    case SULFUR_PHYSICS_BEGIN: ++log->begin; break;
    case SULFUR_PHYSICS_PERSIST: ++log->persist; break;
    case SULFUR_PHYSICS_END: ++log->end; break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_physics_world *world_create(sulfur_physics_world_configuration config)
{
    sulfur_physics_context *context;
    sulfur_physics_world *world;
    assert(sulfur_physics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_world_create(context, &config, &world) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_context_destroy(context);
    return world;
}

static void events_and_ccd(void)
{
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    config.gravity = (sulfur_vec3d){0};
    config.fixed_step = 0;
    config.substeps = 1;
    sulfur_physics_world *world = world_create(config);
    event_log collisions = {.world = sulfur_physics_world_id(world)}, contacts = collisions, triggers = collisions;
    sulfur_event_subscription subscription;
    sulfur_event_context *events = sulfur_physics_world_events(world);
    assert(sulfur_event_on(events, sulfur_physics_collision_event_type(), 0, receive, &collisions,
        &subscription) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_event_on(events, sulfur_physics_contact_event_type(), 0, receive, &contacts,
        &subscription) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_event_on(events, sulfur_physics_trigger_event_type(), 0, receive, &triggers,
        &subscription) == SULFUR_STATUS_SUCCESS);
    const sulfur_physics_shape box = {.kind = SULFUR_PHYSICS_BOX, .half_extents = {0.025, 1, 1}};
    sulfur_physics_body_description fixed = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    fixed.shapes = &box;
    fixed.shape_count = 1;
    sulfur_physics_body wall, sensor;
    assert(sulfur_physics_body_add(world, &fixed, &wall) == SULFUR_STATUS_SUCCESS);
    fixed.trigger = true;
    fixed.pose.position.x = -2;
    assert(sulfur_physics_body_add(world, &fixed, &sensor) == SULFUR_STATUS_SUCCESS);

    const sulfur_physics_shape sphere = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.1};
    sulfur_physics_body_description moving = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
    moving.shapes = &sphere;
    moving.shape_count = 1;
    moving.pose.position.x = -4;
    moving.linear_velocity.x = 100;
    moving.continuous = true;
    sulfur_physics_body bullet;
    assert(sulfur_physics_body_add(world, &moving, &bullet) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_world_step(world, 0.1, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_body_state state;
    assert(sulfur_physics_body_get(world, bullet, &state) == SULFUR_STATUS_SUCCESS);
    assert(fabs(state.pose.position.x + 0.125) < 1e-5 && fabs(state.linear_velocity.x) < 1e-8);
    assert(collisions.begin == 1 && contacts.begin == 1 && triggers.begin == 1);
    assert(sulfur_physics_world_step(world, 0.1, NULL) == SULFUR_STATUS_SUCCESS);
    assert(collisions.persist == 1 && contacts.persist == 1 && triggers.end == 1);
    assert(sulfur_physics_body_remove(world, wall) == SULFUR_STATUS_SUCCESS);
    assert(collisions.end == 1 && contacts.end == 1);
    sulfur_physics_world_destroy(world);
}

static void scene_bridge(void)
{
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    config.gravity = (sulfur_vec3d){0};
    config.fixed_step = 0;
    config.axes[1] = 3;
    config.axes[2] = -2;
    sulfur_physics_world *world = world_create(config);
    sulfur_scene_node nodes[] = {
        {.parent = UINT32_MAX, .mesh = UINT32_MAX, .camera = UINT32_MAX, .light = UINT32_MAX, .visible = true,
            .local = {{1,0,0,100, 0,1,0,0, 0,0,1,0, 0,0,0,1}}},
        {.parent = 0, .mesh = UINT32_MAX, .camera = UINT32_MAX, .light = UINT32_MAX, .visible = true,
            .local = {{1,0,0,0, 0,1,0,100, 0,0,1,0, 0,0,0,1}}},
        {.parent = 1, .mesh = UINT32_MAX, .camera = UINT32_MAX, .light = UINT32_MAX, .visible = true,
            .local = {{1,0,0,0, 0,1,0,100, 0,0,1,0, 0,0,0,1}}},
    };
    for (unsigned i = 0; i < 3; ++i) {
        nodes[i].geometry_to_node = sulfur_mat4f_identity();
    }
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3, .unit_meters = 0.01,
        .axes = {SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z}};
    sulfur_scene_instance *instance;
    sulfur_scene_physics *bridge, *other;
    assert(sulfur_scene_instance_create(&asset, &instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_create(world, &bridge) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_create(world, &other) == SULFUR_STATUS_SUCCESS);
    const sulfur_physics_shape shape = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.1};
    sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
    desc.shapes = &shape;
    desc.shape_count = 1;
    sulfur_physics_body dynamic, kinematic;
    assert(sulfur_scene_physics_body_add(bridge, instance, 1, &desc,
        SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES, &dynamic) == SULFUR_STATUS_SUCCESS);
    desc.motion = SULFUR_PHYSICS_KINEMATIC;
    assert(sulfur_scene_physics_body_add(bridge, instance, 0, &desc,
        SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES, &kinematic) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_body_state state;
    assert(sulfur_physics_body_get(world, dynamic, &state) == SULFUR_STATUS_SUCCESS);
    assert(fabs(state.pose.position.x - 1) < 1e-9 && fabs(state.pose.position.z - 1) < 1e-9);
    assert(sulfur_scene_physics_bind(bridge, instance, 1, dynamic,
        SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_bind(other, instance, 1, dynamic,
        SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) == SULFUR_STATUS_RESOURCE_BUSY);
    assert(sulfur_scene_physics_bind(bridge, instance, 0, kinematic,
        SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_set_local_f64(instance, 0,
        sulfur_transform_translation_f64((sulfur_vec3d){300, 0, 0})) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_set_local_f64(instance, 1,
        sulfur_transform_translation_f64((sulfur_vec3d){900, 0, 0})) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_pull(bridge, 1, 1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_set_velocity(world, dynamic, (sulfur_vec3d){0, 0, 1},
        (sulfur_vec3d){0}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_world_step(world, 1, NULL) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_get(world, kinematic, &state) == SULFUR_STATUS_SUCCESS);
    assert(fabs(state.pose.position.x - 3) < 1e-9);
    assert(sulfur_scene_physics_push(bridge) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    sulfur_mat4d transform;
    assert(sulfur_scene_instance_get_world_f64(instance, 2, &transform, NULL) == SULFUR_STATUS_SUCCESS);
    assert(fabs(transform.m[3] - 100) < 1e-8 && fabs(transform.m[7] - 300) < 1e-8);
    assert(sulfur_scene_physics_unbind(bridge, dynamic) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_get_world_f64(instance, 2, &transform, NULL) == SULFUR_STATUS_SUCCESS);
    assert(fabs(transform.m[3] - 1200) < 1e-8);
    sulfur_scene_physics_destroy(other);
    sulfur_scene_physics_destroy(bridge);
    sulfur_scene_instance_destroy(instance);
    sulfur_physics_world_destroy(world);
}

static void derived_geometry(void)
{
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    sulfur_physics_world *world = world_create(config);
    const sulfur_vec3f vertices[] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES,
        .index_count = 3, .material = UINT32_MAX};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = vertices, .vertex_count = 3,
        .indices = indices, .index_count = 3, .sections = &section, .section_count = 1}};
    const sulfur_scene_node node = {.parent = UINT32_MAX, .mesh = 0, .camera = UINT32_MAX, .light = UINT32_MAX,
        .visible = true, .local = sulfur_transform_translation_f32((sulfur_vec3f){2, 0, 0}),
        .geometry_to_node = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, 1})};
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1, .meshes = &mesh, .mesh_count = 1};
    sulfur_scene_instance *instance;
    sulfur_scene_physics *bridge;
    assert(sulfur_scene_instance_create(&asset, &instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_create(world, &bridge) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
    sulfur_physics_body body;
    assert(sulfur_scene_physics_body_add(bridge, instance, 0, &desc,
        SULFUR_SCENE_PHYSICS_MESH_TRIANGLES, &body) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_hit hit;
    assert(sulfur_physics_world_raycast(world, (sulfur_vec3d){2, 0, 3},
        (sulfur_vec3d){0, 0, -4}, NULL, &hit) == SULFUR_STATUS_SUCCESS);
    assert(hit.body == body && fabs(hit.fraction - 0.5) < 1e-5);
    sulfur_scene_physics_destroy(bridge);
    sulfur_scene_instance_destroy(instance);
    sulfur_physics_world_destroy(world);
}

typedef struct authored_world {
    sulfur_physics_world *world;
    sulfur_physics_body body;
} authored_world;

static sulfur_status read_collection(void *user, const sulfur_scene_document_physics_collection *collection)
{
    authored_world *authored = user;
    assert(strcmp(collection->name, "World") == 0);
    assert(collection->gravity.y == -10 && collection->solver_iterations == 12);
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    config.gravity = collection->gravity;
    config.solver_iterations = collection->solver_iterations;
    config.meters_per_unit = collection->meters_per_unit;
    config.kilograms_per_unit = collection->kilograms_per_unit;
    memcpy(config.axes, collection->axes, sizeof(config.axes));
    authored->world = world_create(config);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_authored_body(void *user, const char *name, const sulfur_physics_body_description *body)
{
    authored_world *authored = user;
    assert(strcmp(name, "Ball") == 0 && body->mass == 2 && body->shape_count == 2);
    assert(body->shapes[0].kind == SULFUR_PHYSICS_SPHERE && body->shapes[0].radius == 0.5);
    assert(body->shapes[1].kind == SULFUR_PHYSICS_BOX && body->shapes[1].half_extents.y == 2);
    return sulfur_physics_body_add(authored->world, body, &authored->body);
}

static void authored_physics(void)
{
    const char text[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<RigidBodyCollection DEF='World' gravity='0 -10 0' iterations='12'>"
        "<RigidBody DEF='Ball' mass='2' position='0 2 0'>"
        "<CollidableShape><Shape><Sphere radius='0.5'/></Shape></CollidableShape>"
        "<CollidableShape><Shape><Box size='2 4 2'/></Shape></CollidableShape>"
        "</RigidBody></RigidBodyCollection></Scene></X3D>";
    sulfur_scene_document *document;
    assert(sulfur_scene_document_load_memory(text, strlen(text), "physics.x3d", NULL, NULL, &document)
        == SULFUR_STATUS_SUCCESS);
    authored_world authored = {0};
    const sulfur_scene_document_physics_visitor visitor = {read_collection, read_authored_body, &authored};
    assert(sulfur_scene_document_visit_physics(document, &visitor, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_destroy(document);
    assert(authored.world != NULL && authored.body != 0);
    assert(sulfur_physics_world_step(authored.world, 1.0 / 60, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_body_state state;
    assert(sulfur_physics_body_get(authored.world, authored.body, &state) == SULFUR_STATUS_SUCCESS);
    assert(state.pose.position.y < 2 && state.linear_acceleration.y == -10);
    sulfur_physics_world_destroy(authored.world);

    const char unsupported[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<RigidBodyCollection maxCorrectionSpeed='1'/></Scene></X3D>";
    assert(sulfur_scene_document_load_memory(unsupported, strlen(unsupported), "physics.x3d", NULL, NULL,
        &document) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_diagnostic diagnostic;
    assert(sulfur_scene_document_visit_physics(document, &visitor, &diagnostic) == SULFUR_STATUS_UNSUPPORTED);
    assert(diagnostic.kind == SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED &&
        strcmp(diagnostic.subject, "RigidBodyCollection") == 0);
    sulfur_scene_document_destroy(document);
}

static sulfur_vec3d world_point(const sulfur_scene_instance *instance, uint32_t node, sulfur_vec3d local)
{
    sulfur_mat4d world;
    sulfur_vec3d point;
    assert(sulfur_scene_instance_get_world_f64(instance, node, &world, NULL) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_transform_point_f64(world, local, &point) == SULFUR_STATUS_SUCCESS);
    return point;
}

/* Casts a scene-space ray through `local` along the node's local Z axis; returns whether it hit. */
static bool probe(const sulfur_scene_physics *bridge, const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3d local, sulfur_physics_hit *hit)
{
    const sulfur_vec3d start = world_point(instance, node, (sulfur_vec3d){local.x, local.y, local.z + 3});
    const sulfur_vec3d end = world_point(instance, node, (sulfur_vec3d){local.x, local.y, local.z - 3});
    assert(sulfur_scene_physics_raycast(bridge, instance, start, sulfur_vec3d_sub(end, start), NULL, hit) ==
        SULFUR_STATUS_SUCCESS);
    return hit->body != 0;
}

/* Scenes and physics worlds with different axes, handedness and units stay aligned: scene-derived
   and explicit collision geometry, poses, velocities, gravity, queries and repeated synchronization. */
static void coordinate_interoperability(void)
{
    const sulfur_scene_axes scene_axes[] = {
        {SULFUR_SCENE_AXIS_NEGATIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z},
        {SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Z, SULFUR_SCENE_AXIS_NEGATIVE_Y},
    };
    const double scene_units[] = {1, 0.01};
    const int physics_axes[][3] = {{1, 2, 3}, {-1, 2, 3}, {1, 3, -2}};
    const double physics_units[] = {1, 0.5, 2};
    const sulfur_vec3f vertices[] = {{0, 0, 0}, {2, 0, 0}, {0, 1, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 3, .material = UINT32_MAX};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = vertices, .vertex_count = 3,
        .indices = indices, .index_count = 3, .sections = &section, .section_count = 1}};
    for (unsigned a = 0; a < 2; ++a) {
        for (unsigned p = 0; p < 3; ++p) {
            sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
            config.gravity = (sulfur_vec3d){0};
            config.fixed_step = 0;
            memcpy(config.axes, physics_axes[p], sizeof(config.axes));
            config.meters_per_unit = physics_units[p];
            sulfur_physics_world *world = world_create(config);
            const double unit = 1 / scene_units[a];
            sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(),
                sulfur_scene_node_default()};
            sulfur_mat4f tilt;
            assert(sulfur_transform_rotate_axis_f32((sulfur_vec3f){0.3f, 1, 0.2f}, 0.7f, &tilt) == SULFUR_STATUS_SUCCESS);
            nodes[0].local = sulfur_mat4f_multiply(
                sulfur_transform_translation_f32((sulfur_vec3f){(float)(2 * unit), (float)unit, (float)-unit}), tilt);
            nodes[1].parent = 0;
            nodes[1].mesh = 0;
            nodes[1].local = sulfur_transform_scale_uniform_f32((float)unit);
            nodes[2].parent = 0;
            nodes[2].local = sulfur_transform_translation_f32((sulfur_vec3f){0, (float)(4 * unit), 0});
            const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3, .meshes = &mesh, .mesh_count = 1,
                .axes = scene_axes[a], .unit_meters = scene_units[a]};
            sulfur_scene_instance *instance;
            sulfur_scene_physics *bridge;
            assert(sulfur_scene_instance_create(&asset, &instance) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_physics_create(world, &bridge) == SULFUR_STATUS_SUCCESS);

            /* Scene-derived triangles: the authored triangle is hit and its mirror image is not. */
            sulfur_physics_body_description desc = sulfur_physics_body_defaults(SULFUR_PHYSICS_STATIC);
            sulfur_physics_body floor, marker;
            assert(sulfur_scene_physics_body_add(bridge, instance, 1, &desc, SULFUR_SCENE_PHYSICS_MESH_TRIANGLES,
                &floor) == SULFUR_STATUS_SUCCESS);
            sulfur_physics_hit hit;
            assert(probe(bridge, instance, 1, (sulfur_vec3d){1.2, 0.2, 0}, &hit) && hit.body == floor);
            const sulfur_vec3d expected = world_point(instance, 1, (sulfur_vec3d){1.2, 0.2, 0});
            assert(sulfur_vec3d_length(sulfur_vec3d_sub(hit.point, expected)) < 1e-6 * unit);
            const sulfur_vec3d normal = sulfur_vec3d_sub(world_point(instance, 1, (sulfur_vec3d){0, 0, 1}),
                world_point(instance, 1, (sulfur_vec3d){0}));
            assert(fabs(fabs(sulfur_vec3d_dot(hit.normal, normal) / sulfur_vec3d_length(normal)) - 1) < 1e-6);
            assert(!probe(bridge, instance, 1, (sulfur_vec3d){-1.2, 0.2, 0}, &hit));

            /* Explicit shapes keep their local offsets, in scene axes and units, on the authored side. */
            const sulfur_physics_shape sphere = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.25 * unit,
                .local = {.position = {1.5 * unit, 0, 0}, .rotation = {0, 0, 0, 1}}};
            desc.shapes = &sphere;
            desc.shape_count = 1;
            desc.layers = 2;
            assert(sulfur_scene_physics_body_add(bridge, instance, 0, &desc, SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES,
                &marker) == SULFUR_STATUS_SUCCESS);
            const sulfur_physics_query_filter markers = {.layers = UINT64_MAX, .mask = 2};
            const sulfur_vec3d top = world_point(instance, 0, (sulfur_vec3d){1.5 * unit, 0, 3 * unit});
            const sulfur_vec3d bottom = world_point(instance, 0, (sulfur_vec3d){1.5 * unit, 0, -3 * unit});
            assert(sulfur_scene_physics_raycast(bridge, instance, top, sulfur_vec3d_sub(bottom, top), &markers, &hit) ==
                SULFUR_STATUS_SUCCESS && hit.body == marker);
            assert(fabs(hit.fraction - (3 - 0.25) / 6) < 1e-6);
            const sulfur_vec3d mirrored = world_point(instance, 0, (sulfur_vec3d){-1.5 * unit, 0, 3 * unit});
            assert(sulfur_scene_physics_raycast(bridge, instance, mirrored,
                sulfur_vec3d_sub(world_point(instance, 0, (sulfur_vec3d){-1.5 * unit, 0, -3 * unit}), mirrored),
                &markers, &hit) == SULFUR_STATUS_SUCCESS && hit.body == 0);

            /* A dynamic body driving node 2 moves by a scene velocity, turns by a scene angular velocity
               and falls with scene gravity, and repeated synchronization does not drift. */
            const sulfur_physics_shape ball = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.1 * unit,
                .local.rotation = {0, 0, 0, 1}};
            sulfur_physics_body_description moving = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
            moving.shapes = &ball;
            moving.shape_count = 1;
            moving.layers = 4;
            moving.mask = 4;
            const sulfur_vec3d velocity = {0.5 * unit, -0.25 * unit, 0.75 * unit};
            const sulfur_vec3d spin = {0, 0, 0.5};
            sulfur_vec3d up;
            assert(sulfur_scene_physics_convert_vector(bridge, instance, SULFUR_SCENE_PHYSICS_TO_SCENE,
                SULFUR_COORDINATE_DIRECTION, (sulfur_vec3d){0, 1, 0}, &up) == SULFUR_STATUS_SUCCESS);
            moving.linear_velocity = velocity;
            moving.angular_velocity = sulfur_vec3d_scale(up, 0.5);
            (void)spin;
            sulfur_physics_body body;
            assert(sulfur_scene_physics_body_add(bridge, instance, 2, &moving, SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES,
                &body) == SULFUR_STATUS_SUCCESS);
            const sulfur_vec3d start = world_point(instance, 2, (sulfur_vec3d){0});
            const sulfur_vec3d axis_start = sulfur_vec3d_sub(world_point(instance, 2, (sulfur_vec3d){unit, 0, 0}), start);
            assert(sulfur_scene_physics_bind(bridge, instance, 2, body, SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) ==
                SULFUR_STATUS_SUCCESS);
            for (unsigned i = 0; i < 500; ++i) {
                assert(sulfur_scene_physics_push(bridge) == SULFUR_STATUS_SUCCESS);
                assert(sulfur_scene_physics_pull(bridge, 0, 1) == SULFUR_STATUS_SUCCESS);
                assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
            }
            assert(sulfur_vec3d_length(sulfur_vec3d_sub(world_point(instance, 2, (sulfur_vec3d){0}), start)) <
                1e-9 * unit);
            assert(sulfur_physics_world_step_seconds(world, 1, NULL) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_physics_push(bridge) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
            const sulfur_vec3d moved = sulfur_vec3d_sub(world_point(instance, 2, (sulfur_vec3d){0}), start);
            assert(sulfur_vec3d_length(sulfur_vec3d_sub(moved, velocity)) < 1e-6 * unit);
            /* The body's local X axis turned half a radian about the scene's up axis, counterclockwise
               when viewed from above in the scene's own handedness. */
            const sulfur_vec3d axis_end = sulfur_vec3d_sub(world_point(instance, 2, (sulfur_vec3d){unit, 0, 0}),
                world_point(instance, 2, (sulfur_vec3d){0}));
            sulfur_quatd turn;
            assert(sulfur_quatd_from_axis_angle(up, 0.5, &turn) == SULFUR_STATUS_SUCCESS);
            sulfur_vec3d turned;
            assert(sulfur_quatd_rotate_vec3(turn, axis_start, &turned) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_vec3d_length(sulfur_vec3d_sub(axis_end, turned)) < 1e-4 * unit);
            sulfur_vec3d gravity;
            assert(sulfur_scene_physics_convert_vector(bridge, instance, SULFUR_SCENE_PHYSICS_TO_PHYSICS,
                SULFUR_COORDINATE_ACCELERATION, sulfur_vec3d_scale(up, -2 * unit), &gravity) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_physics_world_set_gravity(world, gravity) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_physics_body_set_velocity(world, body, (sulfur_vec3d){0}, (sulfur_vec3d){0}) ==
                SULFUR_STATUS_SUCCESS);
            const sulfur_vec3d before = world_point(instance, 2, (sulfur_vec3d){0});
            assert(sulfur_physics_world_step_seconds(world, 0.5, NULL) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_physics_push(bridge) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
            const sulfur_vec3d fall = sulfur_vec3d_sub(world_point(instance, 2, (sulfur_vec3d){0}), before);
            assert(sulfur_vec3d_dot(fall, up) < -0.2 * unit &&
                sulfur_vec3d_length(sulfur_vec3d_sub(fall, sulfur_vec3d_scale(up, sulfur_vec3d_dot(fall, up)))) <
                1e-6 * unit);

            /* Poses round-trip, and a reflection still yields a proper rotation. */
            sulfur_physics_pose pose = {{unit, 2 * unit, 3 * unit}, {0, 0.38268343236, 0, 0.92387953251}}, back;
            sulfur_physics_pose converted;
            assert(sulfur_scene_physics_convert_pose(bridge, instance, SULFUR_SCENE_PHYSICS_TO_PHYSICS, pose,
                &converted) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_physics_convert_pose(bridge, instance, SULFUR_SCENE_PHYSICS_TO_SCENE, converted,
                &back) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_vec3d_length(sulfur_vec3d_sub(back.position, pose.position)) < 1e-9 * unit);
            assert(fabs(fabs(back.rotation.y) - pose.rotation.y) < 1e-9 && fabs(fabs(back.rotation.w) - pose.rotation.w) < 1e-9);

            sulfur_physics_joint joint;
            const sulfur_physics_joint_description hinge = {.kind = SULFUR_PHYSICS_HINGE, .a = marker, .b = body,
                .anchor_a = {unit, 0, 0}, .axis_a = {0, 0, 1}, .axis_b = {0, 0, 1}};
            assert(sulfur_scene_physics_joint_add(bridge, instance, &hinge, &joint) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_scene_physics_unbind(bridge, body) == SULFUR_STATUS_SUCCESS);
            sulfur_scene_physics_destroy(bridge);
            sulfur_scene_instance_destroy(instance);
            sulfur_physics_world_destroy(world);
        }
    }
}

typedef struct authored_bodies {
    sulfur_scene_physics *bridge;
    sulfur_scene_instance *instance;
    sulfur_physics_body body;
} authored_bodies;

static sulfur_status accept_collection(void *user, const sulfur_scene_document_physics_collection *collection)
{
    (void)user;
    (void)collection;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_authored(void *user, const char *name, const sulfur_physics_body_description *body)
{
    authored_bodies *authored = user;
    (void)name;
    return sulfur_scene_physics_body_add_authored(authored->bridge, authored->instance, body, &authored->body);
}

/* An X3D rigid body, authored in X3D's axes, lands where the document places it in a physics world
   with different axes, without the application converting anything. */
static void authored_interoperability(void)
{
    const char text[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<RigidBodyCollection DEF='World'><RigidBody DEF='Block' position='3 2 0' fixed='true'>"
        "<CollidableShape><Shape><Box size='1 1 1'/></Shape></CollidableShape>"
        "</RigidBody></RigidBodyCollection></Scene></X3D>";
    sulfur_scene_document *document;
    assert(sulfur_scene_document_load_memory(text, strlen(text), "authored.x3d", NULL, NULL, &document)
        == SULFUR_STATUS_SUCCESS);
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    config.fixed_step = 0;
    authored_bodies authored = {0};
    sulfur_physics_world *world = world_create(config);
    assert(sulfur_scene_document_instance_create(document, &authored.instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_create(world, &authored.bridge) == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_document_physics_visitor visitor = {accept_collection, add_authored, &authored};
    assert(sulfur_scene_document_visit_physics(document, &visitor, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_hit hit;
    assert(sulfur_scene_physics_raycast(authored.bridge, authored.instance, (sulfur_vec3d){3.4, 5, 0},
        (sulfur_vec3d){0, -10, 0}, NULL, &hit) == SULFUR_STATUS_SUCCESS);
    assert(hit.body == authored.body && fabs(hit.point.y - 2.5) < 1e-6 && fabs(hit.normal.y - 1) < 1e-6);
    assert(sulfur_scene_physics_raycast(authored.bridge, authored.instance, (sulfur_vec3d){-3.4, 5, 0},
        (sulfur_vec3d){0, -10, 0}, NULL, &hit) == SULFUR_STATUS_SUCCESS && hit.body == 0);
    sulfur_scene_physics_destroy(authored.bridge);
    sulfur_scene_instance_destroy(authored.instance);
    sulfur_physics_world_destroy(world);
    sulfur_scene_document_destroy(document);
}

static void host_mutation_and_seconds(void)
{
    sulfur_physics_world_configuration config = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    config.seconds_per_unit = 2;
    config.fixed_step = 0;
    config.gravity = (sulfur_vec3d){0};
    sulfur_physics_world *world = world_create(config);
    sulfur_physics_body_description description = sulfur_physics_body_defaults(SULFUR_PHYSICS_DYNAMIC);
    sulfur_physics_shape shape = {.kind = SULFUR_PHYSICS_SPHERE, .radius = 0.5};
    description.shapes = &shape;
    description.shape_count = 1;
    sulfur_physics_body body;
    assert(sulfur_physics_body_add(world, &description, &body) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_set_mass(world, body, 2, (sulfur_vec3d){1, 1, 1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_set_material(world, body, (sulfur_physics_material){.friction = .25}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_set_collision(world, body, 2, UINT64_MAX, false) == SULFUR_STATUS_SUCCESS);
    shape.radius = 1.5;
    assert(sulfur_physics_body_set_shapes(world, body, &shape, 1) == SULFUR_STATUS_SUCCESS);
    shape.radius = -1;
    assert(sulfur_physics_body_set_shapes(world, body, &shape, 1) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_physics_body_add_impulse(world, body, (sulfur_vec3d){4, 0, 0}, (sulfur_vec3d){0}) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_world_step_seconds(world, 0.5, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_physics_body_state body_state;
    assert(sulfur_physics_body_get(world, body, &body_state) == SULFUR_STATUS_SUCCESS);
    assert(fabs(body_state.pose.position.x - 0.5) < 1e-10);
    assert(sulfur_physics_body_set_motion(world, body, SULFUR_PHYSICS_STATIC) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_physics_body_get(world, body, &body_state) == SULFUR_STATUS_SUCCESS);
    assert(body_state.motion == SULFUR_PHYSICS_STATIC);
    assert(fabs(body_state.pose.position.x - 0.5) < 1e-10);
    sulfur_scene_node node = sulfur_scene_node_default();
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1};
    sulfur_scene_instance *instance;
    sulfur_scene_physics *bridge;
    assert(sulfur_scene_instance_create(&asset, &instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_set_axes(instance, (sulfur_scene_axes){
        SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Z}, .5) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_create(world, &bridge) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_physics_bind_instance(bridge, instance, body, SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) ==
        SULFUR_STATUS_SUCCESS);
    sulfur_mat4d root;
    assert(sulfur_scene_instance_get_root_f64(instance, &root) == SULFUR_STATUS_SUCCESS);
    assert(fabs(root.m[7] - 1) < 1e-10);
    assert(sulfur_scene_physics_unbind(bridge, body) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_physics_destroy(bridge);
    sulfur_scene_instance_destroy(instance);
    sulfur_physics_world_destroy(world);
}

int main(void)
{
    events_and_ccd();
    scene_bridge();
    derived_geometry();
    authored_physics();
    host_mutation_and_seconds();
    coordinate_interoperability();
    authored_interoperability();
    return 0;
}
