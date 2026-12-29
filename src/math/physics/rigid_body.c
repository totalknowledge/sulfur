#include "rigid_internal.h"

#include <sulfur/math.h>
#include <sulfur/math/coordinate.h>
#include <sulfur/scheduler_native.h>

#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_physics_context {
    atomic_size_t references;
};

struct sulfur_physics_world {
    sulfur_physics_context *context;
    sulfur_physics_world_configuration config;
    sulfur_event_context *events;
    sulfur_math_context *math;
    rigid_buffer bodies, joints, backup, bounds, bounds_f32, pairs, detected, contacts, previous;
    uint64_t id;
    uint32_t body_count, joint_count;
    size_t contact_count, previous_count;
    double time, pending;
    bool busy;
};

static atomic_uint_fast64_t next_world = 1;
static atomic_uint_fast64_t next_object = 1;
static const sulfur_event_type collision_event = {.size = sizeof(sulfur_physics_event)};
static const sulfur_event_type contact_event = {.size = sizeof(sulfur_physics_event)};
static const sulfur_event_type trigger_event = {.size = sizeof(sulfur_physics_event)};

static sulfur_status reserve(rigid_buffer *buffer, size_t count, size_t element)
{
    if (count <= buffer->capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (count > SIZE_MAX / element) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t capacity = buffer->capacity ? buffer->capacity : 8;
    while (capacity < count && capacity <= SIZE_MAX / element / 2) {
        capacity *= 2;
    }
    if (capacity < count) {
        capacity = count;
    }
    void *data = realloc(buffer->data, capacity * element);
    if (data == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return SULFUR_STATUS_SUCCESS;
}

static unsigned dimensions(const sulfur_physics_world *world)
{
    return world->config.dimension == SULFUR_PHYSICS_2D ? 2 : 3;
}

static bool nonnegative(double value)
{
    return isfinite(value) && value >= 0;
}

static bool positive(double value)
{
    return isfinite(value) && value > 0;
}

static bool world_vector(const sulfur_physics_world *world, sulfur_vec3d vector, bool angular)
{
    return sulfur_rigid_finite(vector) && (dimensions(world) == 3 ||
        (angular ? vector.x == 0 && vector.y == 0 : vector.z == 0));
}

static sulfur_vec3d planar(const sulfur_physics_world *world, sulfur_vec3d vector, bool angular)
{
    if (dimensions(world) == 2) {
        return angular ? (sulfur_vec3d){0, 0, vector.z} : (sulfur_vec3d){vector.x, vector.y, 0};
    }
    return vector;
}

static rigid_body *body_at(const sulfur_physics_world *world, sulfur_physics_body id)
{
    const uint32_t slot = (uint32_t)id;
    if (slot == 0 || slot > world->body_count) {
        return NULL;
    }
    rigid_body *body = &((rigid_body *)world->bodies.data)[slot - 1];
    return body->id == id ? body : NULL;
}

static uint64_t object_id(uint32_t slot)
{
    const uint64_t generation = atomic_fetch_add_explicit(&next_object, 1, memory_order_relaxed);
    return generation <= UINT32_MAX ? (generation << 32) | ((uint64_t)slot + 1) : 0;
}

static void free_shapes(rigid_body *body)
{
    for (uint32_t i = 0; i < body->shape_count; ++i) {
        free(body->shapes[i].vertices);
        free(body->shapes[i].indices);
    }
    free(body->shapes);
}

static void free_body(rigid_body *body)
{
    free_shapes(body);
    *body = (rigid_body){0};
}

static void wake(rigid_body *body)
{
    body->state.sleeping = false;
    body->quiet_time = 0;
}

static void sleep_body(rigid_body *body)
{
    body->state.sleeping = true;
    body->state.linear_velocity = (sulfur_vec3d){0};
    body->state.angular_velocity = (sulfur_vec3d){0};
    body->state.linear_acceleration = (sulfur_vec3d){0};
    body->state.angular_acceleration = (sulfur_vec3d){0};
    body->force = (sulfur_vec3d){0};
    body->torque = (sulfur_vec3d){0};
}

sulfur_physics_world_configuration sulfur_physics_world_defaults(sulfur_physics_dimension dimension)
{
    return (sulfur_physics_world_configuration){.dimension = dimension, .gravity = {0, -9.80665, 0},
        .axes = {1, 2, 3}, .meters_per_unit = 1, .kilograms_per_unit = 1, .seconds_per_unit = 1,
        .fixed_step = 1.0 / 60, .contact_tolerance = 1e-6, .sleep_time = 0.5,
        .sleep_linear_speed = 0.05, .sleep_angular_speed = 0.05, .max_steps = 8,
        .substeps = 2, .solver_iterations = 10, .ccd_iterations = 24};
}

sulfur_status sulfur_physics_context_create(sulfur_physics_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = malloc(sizeof(**context));
    if (*context == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&(*context)->references, 1);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_physics_context_destroy(sulfur_physics_context *context)
{
    if (context != NULL && atomic_fetch_sub_explicit(&context->references, 1, memory_order_acq_rel) == 1) {
        free(context);
    }
}

sulfur_status sulfur_physics_world_create(sulfur_physics_context *context,
    const sulfur_physics_world_configuration *config, sulfur_physics_world **output)
{
    if (context == NULL || output == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *output = NULL;
    const sulfur_physics_world_configuration defaults = sulfur_physics_world_defaults(SULFUR_PHYSICS_3D);
    if (config == NULL) {
        config = &defaults;
    }
    sulfur_mat4d axes;
    if ((config->dimension != SULFUR_PHYSICS_3D && config->dimension != SULFUR_PHYSICS_2D) ||
        (config->precision != SULFUR_PHYSICS_FLOAT64 && config->precision != SULFUR_PHYSICS_FLOAT32) ||
        !sulfur_rigid_finite(config->gravity) || (config->dimension == SULFUR_PHYSICS_2D && config->gravity.z != 0) ||
        !positive(config->meters_per_unit) || !positive(config->kilograms_per_unit) ||
        !positive(config->seconds_per_unit) || !nonnegative(config->fixed_step) ||
        !positive(config->contact_tolerance) || !nonnegative(config->sleep_time) ||
        !nonnegative(config->sleep_linear_speed) || !nonnegative(config->sleep_angular_speed) ||
        config->max_steps == 0 || config->substeps == 0 || config->solver_iterations == 0 ||
        config->ccd_iterations == 0 || sulfur_coordinate_axes_transform_f64(config->axes,
            defaults.axes, 1, &axes) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_physics_world *world = calloc(1, sizeof(*world));
    if (world == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    world->id = atomic_fetch_add_explicit(&next_world, 1, memory_order_relaxed);
    world->config = *config;
    world->context = context;
    atomic_fetch_add_explicit(&context->references, 1, memory_order_relaxed);
    sulfur_status status = sulfur_event_context_create(NULL, &world->events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_math_context_create(&world->math);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_physics_world_destroy(world);
        return status;
    }
    *output = world;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_physics_world_destroy(sulfur_physics_world *world)
{
    if (world == NULL || world->busy) {
        return;
    }
    for (uint32_t i = 0; i < world->body_count; ++i) {
        free_body(&((rigid_body *)world->bodies.data)[i]);
    }
    free(world->bodies.data);
    free(world->joints.data);
    free(world->backup.data);
    free(world->bounds.data);
    free(world->bounds_f32.data);
    free(world->pairs.data);
    free(world->detected.data);
    free(world->contacts.data);
    free(world->previous.data);
    sulfur_math_context_destroy(world->math);
    sulfur_event_context_destroy(world->events);
    sulfur_physics_context_destroy(world->context);
    free(world);
}

uint64_t sulfur_physics_world_id(const sulfur_physics_world *world)
{
    return world != NULL ? world->id : 0;
}

sulfur_status sulfur_physics_world_get_configuration(const sulfur_physics_world *world, sulfur_physics_world_configuration *config)
{
    if (world == NULL || config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *config = world->config;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_world_set_gravity(sulfur_physics_world *world, sulfur_vec3d gravity)
{
    if (world == NULL || !world_vector(world, gravity, false)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    world->config.gravity = gravity;
    rigid_body *bodies = world->bodies.data;
    for (uint32_t i = 0; i < world->body_count; ++i) {
        if (bodies[i].id != 0 && bodies[i].inverse_mass > 0) {
            wake(&bodies[i]);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_event_context *sulfur_physics_world_events(sulfur_physics_world *world)
{
    return world != NULL ? world->events : NULL;
}

const sulfur_event_type *sulfur_physics_collision_event_type(void) { return &collision_event; }
const sulfur_event_type *sulfur_physics_contact_event_type(void) { return &contact_event; }
const sulfur_event_type *sulfur_physics_trigger_event_type(void) { return &trigger_event; }

sulfur_status sulfur_physics_world_get_contacts(const sulfur_physics_world *world,
    const sulfur_physics_manifold **manifolds, size_t *count)
{
    if (world == NULL || manifolds == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *manifolds = world->contacts.data;
    *count = world->contact_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_physics_body_description sulfur_physics_body_defaults(sulfur_physics_motion motion)
{
    return (sulfur_physics_body_description){.motion = motion, .pose.rotation = {0, 0, 0, 1},
        .mass = 1, .material.friction = 0.5, .layers = 1, .mask = UINT64_MAX, .allow_sleep = true};
}

static sulfur_vec3d estimated_inertia(const rigid_body *body, double mass, unsigned axes)
{
    if (body->shape_count == 1 && sulfur_vec3d_length_sq(body->shapes[0].description.local.position) == 0) {
        const sulfur_physics_shape *shape = &body->shapes[0].description;
        if (shape->kind == SULFUR_PHYSICS_CIRCLE || shape->kind == SULFUR_PHYSICS_SPHERE) {
            const double inertia = mass * shape->radius * shape->radius * (axes == 2 ? 0.5 : 0.4);
            return (sulfur_vec3d){inertia, inertia, inertia};
        }
    }
    sulfur_aabbd bounds = {0};
    const sulfur_physics_pose pose = {.rotation = {0, 0, 0, 1}};
    for (uint32_t i = 0; i < body->shape_count; ++i) {
        bounds = sulfur_rigid_bounds_merge(bounds, sulfur_rigid_bounds(
            sulfur_rigid_proxy(&body->shapes[i].description, pose, axes)));
    }
    const double x = fmax(fabs(bounds.min.x), fabs(bounds.max.x));
    const double y = fmax(fabs(bounds.min.y), fabs(bounds.max.y));
    const double z = fmax(fabs(bounds.min.z), fabs(bounds.max.z));
    return (sulfur_vec3d){mass * (y * y + z * z) / 3, mass * (x * x + z * z) / 3,
        mass * (x * x + y * y) / 3};
}

static bool valid_material(sulfur_physics_material material)
{
    return nonnegative(material.friction) && nonnegative(material.restitution) && material.restitution <= 1 &&
        nonnegative(material.linear_damping) && nonnegative(material.angular_damping);
}

static bool valid_mass(double mass, sulfur_vec3d inertia)
{
    return positive(mass) && nonnegative(inertia.x) && nonnegative(inertia.y) && nonnegative(inertia.z);
}

static sulfur_status update_mass(const sulfur_physics_world *world, rigid_body *body)
{
    body->inverse_mass = 0;
    body->inverse_inertia = body->inertia = (sulfur_vec3d){0};
    if (body->state.motion != SULFUR_PHYSICS_DYNAMIC) {
        return SULFUR_STATUS_SUCCESS;
    }
    const double mass = body->mass;
    const sulfur_vec3d specified = body->specified_inertia;
    if (!valid_mass(mass, specified)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec3d estimate = estimated_inertia(body, mass, dimensions(world));
    body->inertia = (sulfur_vec3d){specified.x > 0 ? specified.x : estimate.x,
        specified.y > 0 ? specified.y : estimate.y, specified.z > 0 ? specified.z : estimate.z};
    body->inverse_mass = 1 / mass;
    body->inverse_inertia = planar(world, (sulfur_vec3d){
        body->inertia.x > 0 ? 1 / body->inertia.x : 0, body->inertia.y > 0 ? 1 / body->inertia.y : 0,
        body->inertia.z > 0 ? 1 / body->inertia.z : 0}, true);
    return sulfur_rigid_finite(body->inertia) && sulfur_rigid_finite(body->inverse_inertia) &&
        positive(body->inverse_mass) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status copy_shapes(const sulfur_physics_world *world, rigid_body *body,
    const sulfur_physics_shape *shapes, uint32_t count)
{
    if (shapes == NULL || count == 0 || SIZE_MAX / count < sizeof(rigid_shape)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    body->shapes = calloc(count, sizeof(*body->shapes));
    if (body->shapes == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    body->shape_count = count;
    body->radius = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_status status = sulfur_rigid_shape_copy(&shapes[i], dimensions(world),
            body->state.motion, &body->shapes[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        body->radius = fmax(body->radius, body->shapes[i].radius);
    }
    return update_mass(world, body);
}

sulfur_status sulfur_physics_body_add(sulfur_physics_world *world,
    const sulfur_physics_body_description *desc, sulfur_physics_body *id)
{
    if (world == NULL || desc == NULL || id == NULL || desc->shapes == NULL ||
        desc->shape_count == 0 || SIZE_MAX / desc->shape_count < sizeof(rigid_shape) ||
        desc->motion < SULFUR_PHYSICS_STATIC || desc->motion > SULFUR_PHYSICS_KINEMATIC ||
        !world_vector(world, desc->linear_velocity, false) || !world_vector(world, desc->angular_velocity, true) ||
        !valid_material(desc->material) ||
        (desc->motion == SULFUR_PHYSICS_DYNAMIC && !valid_mass(desc->mass, desc->inertia))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *id = 0;
    rigid_body body = {.state = {.motion = desc->motion, .pose = desc->pose},
        .material = desc->material, .layers = desc->layers, .mask = desc->mask, .trigger = desc->trigger,
        .mass = desc->mass, .specified_inertia = desc->inertia,
        .continuous = desc->continuous, .allow_sleep = desc->allow_sleep};
    sulfur_status status = sulfur_rigid_pose(&body.state.pose, dimensions(world));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = copy_shapes(world, &body, desc->shapes, desc->shape_count);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free_body(&body);
        return status;
    }
    if (desc->motion != SULFUR_PHYSICS_STATIC) {
        body.state.linear_velocity = desc->linear_velocity;
        body.state.angular_velocity = desc->angular_velocity;
    }
    uint32_t slot = 0;
    rigid_body *bodies = world->bodies.data;
    while (slot < world->body_count && bodies[slot].id != 0) {
        ++slot;
    }
    if (slot == UINT32_MAX) {
        free_body(&body);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    body.id = object_id(slot);
    status = body.id == 0 ? SULFUR_STATUS_INVALID_RANGE : reserve(&world->bodies, (size_t)slot + 1, sizeof(body));
    if (status != SULFUR_STATUS_SUCCESS) {
        free_body(&body);
        return status;
    }
    ((rigid_body *)world->bodies.data)[slot] = body;
    if (slot == world->body_count) {
        ++world->body_count;
    }
    *id = body.id;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit(sulfur_physics_world *world, sulfur_physics_phase phase,
    const sulfur_physics_manifold *manifold)
{
    const sulfur_physics_event event = {world->id, world->time, phase, *manifold};
    if (manifold->trigger) {
        return sulfur_event_emit(world->events, &trigger_event, &event);
    }
    const sulfur_status status = sulfur_event_emit(world->events, &collision_event, &event);
    const sulfur_status contact = sulfur_event_emit(world->events, &contact_event, &event);
    return status != SULFUR_STATUS_SUCCESS ? status : contact;
}

sulfur_status sulfur_physics_body_set_mass(sulfur_physics_world *world, sulfur_physics_body id,
    double mass, sulfur_vec3d inertia)
{
    rigid_body *body = world != NULL ? body_at(world, id) : NULL;
    if (body == NULL || !valid_mass(mass, inertia)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    rigid_body next = *body;
    next.mass = mass;
    next.specified_inertia = inertia;
    const sulfur_status status = update_mass(world, &next);
    if (status == SULFUR_STATUS_SUCCESS) {
        *body = next;
        wake(body);
    }
    return status;
}

sulfur_status sulfur_physics_body_set_motion(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_physics_motion motion)
{
    rigid_body *body = world != NULL ? body_at(world, id) : NULL;
    if (body == NULL || motion < SULFUR_PHYSICS_STATIC || motion > SULFUR_PHYSICS_KINEMATIC) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (body->state.motion == motion) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < body->shape_count; ++i) {
        sulfur_physics_shape shape = body->shapes[i].description;
        const sulfur_status status = sulfur_rigid_shape_validate(&shape, dimensions(world), motion);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    rigid_body next = *body;
    next.state.motion = motion;
    const sulfur_status status = update_mass(world, &next);
    if (status == SULFUR_STATUS_SUCCESS) {
        next.target_remaining = 0;
        if (motion == SULFUR_PHYSICS_STATIC) {
            sleep_body(&next);
        }
        *body = next;
        wake(body);
    }
    return status;
}

sulfur_status sulfur_physics_body_set_material(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_physics_material material)
{
    rigid_body *body = world != NULL ? body_at(world, id) : NULL;
    if (body == NULL || !valid_material(material)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    body->material = material;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_set_collision(sulfur_physics_world *world, sulfur_physics_body id,
    uint64_t layers, uint64_t mask, bool trigger)
{
    rigid_body *body = world != NULL ? body_at(world, id) : NULL;
    if (body == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    body->layers = layers;
    body->mask = mask;
    body->trigger = trigger;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_set_shapes(sulfur_physics_world *world, sulfur_physics_body id,
    const sulfur_physics_shape *shapes, uint32_t shape_count)
{
    rigid_body *body = world != NULL ? body_at(world, id) : NULL;
    if (body == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    rigid_body next = *body;
    next.shapes = NULL;
    next.shape_count = 0;
    const sulfur_status status = copy_shapes(world, &next, shapes, shape_count);
    if (status == SULFUR_STATUS_SUCCESS) {
        free_shapes(body);
        *body = next;
        wake(body);
    } else {
        free_shapes(&next);
    }
    return status;
}

sulfur_status sulfur_physics_body_remove(sulfur_physics_world *world, sulfur_physics_body id)
{
    if (world == NULL || body_at(world, id) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    world->busy = true;
    rigid_joint *joints = world->joints.data;
    for (uint32_t i = 0; i < world->joint_count; ++i) {
        if (joints[i].id != 0 && (joints[i].description.a == id || joints[i].description.b == id)) {
            const sulfur_physics_body other = joints[i].description.a == id ?
                joints[i].description.b : joints[i].description.a;
            wake(body_at(world, other));
            joints[i].id = 0;
        }
    }
    free_body(body_at(world, id));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_physics_manifold *contacts = world->contacts.data;
    for (size_t i = 0; i < world->contact_count;) {
        if (contacts[i].a != id && contacts[i].b != id) {
            ++i;
            continue;
        }
        const sulfur_physics_body other = contacts[i].a == id ? contacts[i].b : contacts[i].a;
        if (!contacts[i].trigger) {
            wake(body_at(world, other));
        }
        const sulfur_physics_manifold ended = contacts[i];
        --world->contact_count;
        memmove(contacts + i, contacts + i + 1, (world->contact_count - i) * sizeof(*contacts));
        const sulfur_status emitted = emit(world, SULFUR_PHYSICS_END, &ended);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = emitted;
        }
    }
    world->busy = false;
    return status;
}

sulfur_status sulfur_physics_body_get(const sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_physics_body_state *state)
{
    if (world == NULL || state == NULL || body_at(world, id) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *state = body_at(world, id)->state;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_set_pose(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_physics_pose pose)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_status status = sulfur_rigid_pose(&pose, dimensions(world));
    if (status == SULFUR_STATUS_SUCCESS) {
        body->state.pose = pose;
        body->target_remaining = 0;
        wake(body);
    }
    return status;
}

sulfur_status sulfur_physics_body_set_kinematic_target(sulfur_physics_world *world,
    sulfur_physics_body id, sulfur_physics_pose target, double duration)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->state.motion != SULFUR_PHYSICS_KINEMATIC || !positive(duration)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_status status = sulfur_rigid_pose(&target, dimensions(world));
    if (status == SULFUR_STATUS_SUCCESS) {
        body->target = target;
        body->target_remaining = duration;
    }
    return status;
}

sulfur_status sulfur_physics_body_set_velocity(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_vec3d linear, sulfur_vec3d angular)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->state.motion == SULFUR_PHYSICS_STATIC || !world_vector(world, linear, false) ||
        !world_vector(world, angular, true)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    body->state.linear_velocity = linear;
    body->state.angular_velocity = angular;
    body->target_remaining = 0;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d inertia_product(const rigid_body *body, sulfur_vec3d vector, sulfur_vec3d diagonal)
{
    const sulfur_quatd rotation = body->state.pose.rotation;
    return sulfur_rigid_rotate(rotation, sulfur_vec3d_multiply(diagonal,
        sulfur_rigid_rotate(sulfur_quatd_conjugate(rotation), vector)));
}

static sulfur_vec3d inverse_inertia(const rigid_body *body, sulfur_vec3d vector)
{
    return inertia_product(body, vector, body->inverse_inertia);
}

static void impulse(rigid_body *body, sulfur_vec3d value, sulfur_vec3d offset)
{
    body->state.linear_velocity = sulfur_vec3d_add(body->state.linear_velocity,
        sulfur_vec3d_scale(value, body->inverse_mass));
    body->state.angular_velocity = sulfur_vec3d_add(body->state.angular_velocity,
        inverse_inertia(body, sulfur_vec3d_cross(offset, value)));
}

sulfur_status sulfur_physics_body_add_force(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_vec3d force, sulfur_vec3d point)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->inverse_mass == 0 || !world_vector(world, force, false) ||
        !world_vector(world, point, false)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_vec3d total_force = sulfur_vec3d_add(body->force, force);
    const sulfur_vec3d total_torque = sulfur_vec3d_add(body->torque,
        sulfur_vec3d_cross(sulfur_vec3d_sub(point, body->state.pose.position), force));
    if (!sulfur_rigid_finite(total_force) || !sulfur_rigid_finite(total_torque)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    body->force = total_force;
    body->torque = total_torque;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_add_torque(sulfur_physics_world *world, sulfur_physics_body id, sulfur_vec3d torque)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->inverse_mass == 0 || !world_vector(world, torque, true)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_vec3d total = sulfur_vec3d_add(body->torque, torque);
    if (!sulfur_rigid_finite(total)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    body->torque = total;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_add_impulse(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_vec3d value, sulfur_vec3d point)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->inverse_mass == 0 || !world_vector(world, value, false) ||
        !world_vector(world, point, false)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    rigid_body updated = *body;
    impulse(&updated, value, sulfur_vec3d_sub(point, body->state.pose.position));
    if (!sulfur_rigid_finite(updated.state.linear_velocity) || !sulfur_rigid_finite(updated.state.angular_velocity)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *body = updated;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_add_angular_impulse(sulfur_physics_world *world, sulfur_physics_body id,
    sulfur_vec3d value)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->inverse_mass == 0 || !world_vector(world, value, true)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_vec3d velocity = sulfur_vec3d_add(body->state.angular_velocity, inverse_inertia(body, value));
    if (!sulfur_rigid_finite(velocity)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    body->state.angular_velocity = velocity;
    wake(body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_body_set_sleeping(sulfur_physics_world *world, sulfur_physics_body id, bool sleeping)
{
    rigid_body *body = world == NULL ? NULL : body_at(world, id);
    if (body == NULL || body->inverse_mass == 0 || (sleeping && !body->allow_sleep)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (sleeping) {
        sleep_body(body);
    } else {
        wake(body);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_joint_add(sulfur_physics_world *world, const sulfur_physics_joint_description *desc,
    sulfur_physics_joint *id)
{
    if (world == NULL || desc == NULL || id == NULL || desc->a == desc->b ||
        desc->kind < SULFUR_PHYSICS_DISTANCE || desc->kind > SULFUR_PHYSICS_SLIDER ||
        !world_vector(world, desc->anchor_a, false) || !world_vector(world, desc->anchor_b, false) ||
        !nonnegative(desc->distance) || !nonnegative(desc->stiffness) || !nonnegative(desc->damping)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    rigid_body *a = body_at(world, desc->a), *b = body_at(world, desc->b);
    if (a == NULL || b == NULL || a->inverse_mass + b->inverse_mass == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    rigid_joint joint = {.description = *desc, .relative_rotation = sulfur_quatd_multiply(
        sulfur_quatd_conjugate(a->state.pose.rotation), b->state.pose.rotation)};
    if (desc->kind == SULFUR_PHYSICS_HINGE || desc->kind == SULFUR_PHYSICS_SLIDER) {
        const bool angular = desc->kind == SULFUR_PHYSICS_HINGE;
        if (!world_vector(world, desc->axis_a, angular) ||
            sulfur_vec3d_normalize(desc->axis_a, &joint.description.axis_a) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (angular && (!world_vector(world, desc->axis_b, true) ||
            sulfur_vec3d_normalize(desc->axis_b, &joint.description.axis_b) != SULFUR_STATUS_SUCCESS)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    uint32_t slot = 0;
    rigid_joint *joints = world->joints.data;
    while (slot < world->joint_count && joints[slot].id != 0) {
        ++slot;
    }
    if (slot == UINT32_MAX || (joint.id = object_id(slot)) == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_status status = reserve(&world->joints, (size_t)slot + 1, sizeof(joint));
    if (status == SULFUR_STATUS_SUCCESS) {
        ((rigid_joint *)world->joints.data)[slot] = joint;
        if (slot == world->joint_count) {
            ++world->joint_count;
        }
        *id = joint.id;
        wake(a);
        wake(b);
    }
    return status;
}

sulfur_status sulfur_physics_joint_remove(sulfur_physics_world *world, sulfur_physics_joint id)
{
    const uint32_t slot = (uint32_t)id;
    if (world == NULL || slot == 0 || slot > world->joint_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    rigid_joint *joint = &((rigid_joint *)world->joints.data)[slot - 1];
    if (joint->id != id) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    wake(body_at(world, joint->description.a));
    wake(body_at(world, joint->description.b));
    joint->id = 0;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct step_work {
    sulfur_physics_world *world;
    double dt;
} step_work;

typedef struct rigid_contact_work {
    sulfur_physics_manifold manifold;
    double bounce[SULFUR_PHYSICS_MAX_CONTACTS];
    sulfur_vec3d friction[SULFUR_PHYSICS_MAX_CONTACTS];
} rigid_contact_work;

static void prepare_velocity(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const step_work *work = user;
    const sulfur_physics_world *world = work->world;
    rigid_body *bodies = world->bodies.data;
    for (uint64_t i = first; i < end; ++i) {
        rigid_body *body = &bodies[i];
        if (body->id == 0 || body->state.motion == SULFUR_PHYSICS_STATIC || body->state.sleeping) {
            continue;
        }
        sulfur_physics_body_state *state = &body->state;
        if (state->motion == SULFUR_PHYSICS_KINEMATIC) {
            if (body->target_remaining > 0) {
                const double duration = fmax(work->dt, body->target_remaining);
                state->linear_velocity = sulfur_vec3d_scale(
                    sulfur_vec3d_sub(body->target.position, state->pose.position), 1 / duration);
                sulfur_vec3d axis = {0};
                double angle = 0;
                (void)sulfur_quatd_to_axis_angle(sulfur_quatd_multiply(body->target.rotation,
                    sulfur_quatd_conjugate(state->pose.rotation)), &axis, &angle);
                state->angular_velocity = planar(world, sulfur_vec3d_scale(axis, angle / duration), true);
            }
            continue;
        }
        state->linear_acceleration = sulfur_vec3d_add(world->config.gravity,
            sulfur_vec3d_scale(body->force, body->inverse_mass));
        const sulfur_vec3d momentum = inertia_product(body, state->angular_velocity, body->inertia);
        state->angular_acceleration = inverse_inertia(body, sulfur_vec3d_sub(body->torque,
            sulfur_vec3d_cross(state->angular_velocity, momentum)));
        state->linear_velocity = sulfur_vec3d_scale(sulfur_vec3d_add(state->linear_velocity,
            sulfur_vec3d_scale(state->linear_acceleration, work->dt)), exp(-body->material.linear_damping * work->dt));
        state->angular_velocity = sulfur_vec3d_scale(sulfur_vec3d_add(state->angular_velocity,
            sulfur_vec3d_scale(state->angular_acceleration, work->dt)), exp(-body->material.angular_damping * work->dt));
    }
}

static void advance_pose(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const step_work *work = user;
    rigid_body *bodies = work->world->bodies.data;
    for (uint64_t i = first; i < end; ++i) {
        rigid_body *body = &bodies[i];
        if (body->id == 0 || body->state.motion == SULFUR_PHYSICS_STATIC || body->state.sleeping) {
            continue;
        }
        sulfur_physics_body_state *state = &body->state;
        state->pose.position = sulfur_vec3d_add(state->pose.position,
            sulfur_vec3d_scale(state->linear_velocity, work->dt));
        const double speed = sulfur_vec3d_length(state->angular_velocity);
        if (speed > 0) {
            sulfur_quatd rotation;
            if (sulfur_quatd_from_axis_angle(state->angular_velocity, speed * work->dt, &rotation)
                    == SULFUR_STATUS_SUCCESS) {
                (void)sulfur_quatd_normalize(sulfur_quatd_multiply(rotation, state->pose.rotation), &state->pose.rotation);
            }
        }
    }
}

static void prepare_bounds(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const step_work *work = user;
    const sulfur_physics_world *world = work->world;
    const unsigned axes = dimensions(world);
    const rigid_body *bodies = world->bodies.data;
    sulfur_aabbd *bounds = world->bounds.data;
    for (uint64_t i = first; i < end; ++i) {
        const rigid_body *body = &bodies[i];
        const sulfur_vec3d position = body->state.pose.position;
        sulfur_aabbd box = {position, position};
        for (uint32_t j = 0; j < body->shape_count; ++j) {
            const sulfur_physics_shape *shape = &body->shapes[j].description;
            if (shape->kind != SULFUR_PHYSICS_PLANE) {
                box = sulfur_rigid_bounds_merge(box, sulfur_rigid_bounds(
                    sulfur_rigid_proxy(shape, body->state.pose, axes)));
            }
        }
        const double tolerance = world->config.contact_tolerance;
        sulfur_vec3d padding = {tolerance, tolerance, axes == 2 ? 0 : tolerance};
        if (work->dt > 0 && body->state.motion != SULFUR_PHYSICS_STATIC && !body->state.sleeping) {
            const sulfur_vec3d delta = sulfur_vec3d_scale(body->state.linear_velocity, work->dt);
            box = sulfur_rigid_bounds_merge(box,
                (sulfur_aabbd){sulfur_vec3d_add(box.min, delta), sulfur_vec3d_add(box.max, delta)});
            const double extension = body->radius * fmin(2, work->dt *
                sulfur_vec3d_length(body->state.angular_velocity));
            padding = sulfur_vec3d_add(padding, (sulfur_vec3d){extension, extension, axes == 2 ? 0 : extension});
        }
        bounds[i] = (sulfur_aabbd){sulfur_vec3d_sub(box.min, padding), sulfur_vec3d_add(box.max, padding)};
    }
}

static bool representable_f32(sulfur_vec3d value)
{
    return fabs(value.x) <= FLT_MAX && fabs(value.y) <= FLT_MAX && fabs(value.z) <= FLT_MAX;
}

static float narrow_bound(double value, bool upper)
{
    const float rounded = (float)value;
    if ((upper && rounded < value) || (!upper && rounded > value)) {
        return nextafterf(rounded, upper ? INFINITY : -INFINITY);
    }
    return rounded;
}

static sulfur_status broad_phase(sulfur_physics_world *world, double dt, size_t *count)
{
    *count = 0;
    if (world->body_count < 2) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = reserve(&world->bounds, world->body_count, sizeof(sulfur_aabbd));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reserve(&world->pairs, world->body_count, sizeof(sulfur_collision_pair));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    step_work work = {world, dt};
    (void)sulfur_scheduler_run_native(world->body_count, 300.0 * world->body_count, prepare_bounds, &work);
    sulfur_aabbd *bounds = world->bounds.data;
    const rigid_body *bodies = world->bodies.data;
    sulfur_aabbd extent = bounds[0];
    for (uint32_t i = 1; i < world->body_count; ++i) {
        extent = sulfur_rigid_bounds_merge(extent, bounds[i]);
    }
    for (uint32_t i = 0; i < world->body_count; ++i) {
        for (uint32_t j = 0; j < bodies[i].shape_count; ++j) {
            if (bodies[i].shapes[j].description.kind == SULFUR_PHYSICS_PLANE) {
                bounds[i] = extent;
                break;
            }
        }
    }

    const bool narrow = world->config.precision == SULFUR_PHYSICS_FLOAT32;
    sulfur_aabbf *bounds_f32 = NULL;
    if (narrow) {
        status = reserve(&world->bounds_f32, world->body_count, sizeof(sulfur_aabbf));
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        bounds_f32 = world->bounds_f32.data;
        for (uint32_t i = 0; i < world->body_count; ++i) {
            const sulfur_aabbd box = bounds[i];
            if (!representable_f32(box.min) || !representable_f32(box.max)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            bounds_f32[i] = (sulfur_aabbf){
                {narrow_bound(box.min.x, false), narrow_bound(box.min.y, false), narrow_bound(box.min.z, false)},
                {narrow_bound(box.max.x, true), narrow_bound(box.max.y, true), narrow_bound(box.max.z, true)}};
        }
    }
    uint64_t total;
    for (;;) {
        status = narrow ?
            sulfur_aabb_detect_collisions_f32(world->math, bounds_f32, world->body_count,
                world->pairs.data, world->pairs.capacity, &total) :
            sulfur_aabb_detect_collisions_f64(world->math, bounds, world->body_count,
                world->pairs.data, world->pairs.capacity, &total);
        if (status != SULFUR_STATUS_INVALID_RANGE || total <= world->pairs.capacity) {
            break;
        }
        if (total > SIZE_MAX / sizeof(sulfur_collision_pair)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        status = reserve(&world->pairs, (size_t)total, sizeof(sulfur_collision_pair));
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *count = (size_t)total;
    }
    return status;
}

static bool eligible(const rigid_body *a, const rigid_body *b)
{
    return a->id != 0 && b->id != 0 && (a->layers & b->mask) != 0 && (b->layers & a->mask) != 0 &&
        (a->trigger || b->trigger || a->inverse_mass > 0 || b->inverse_mass > 0);
}

static void detect_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const sulfur_physics_world *world = user;
    const rigid_body *bodies = world->bodies.data;
    const sulfur_collision_pair *pairs = world->pairs.data;
    rigid_contact_work *detected = world->detected.data;
    for (uint64_t i = first; i < end; ++i) {
        const rigid_body *a = &bodies[pairs[i].a], *b = &bodies[pairs[i].b];
        detected[i] = (rigid_contact_work){0};
        if (!eligible(a, b)) {
            continue;
        }
        sulfur_physics_manifold *manifold = &detected[i].manifold;
        *manifold = (sulfur_physics_manifold){.a = a->id, .b = b->id, .trigger = a->trigger || b->trigger};
        for (uint32_t j = 0; j < a->shape_count; ++j) {
            const rigid_proxy p = sulfur_rigid_proxy(&a->shapes[j].description, a->state.pose, dimensions(world));
            for (uint32_t k = 0; k < b->shape_count; ++k) {
                const rigid_proxy q = sulfur_rigid_proxy(&b->shapes[k].description, b->state.pose, dimensions(world));
                sulfur_rigid_contacts(p, q, world->config.contact_tolerance, j, k, manifold);
            }
        }
    }
}

static sulfur_vec3d relative_velocity(const rigid_body *a, const rigid_body *b, sulfur_vec3d ra, sulfur_vec3d rb)
{
    return sulfur_vec3d_sub(sulfur_vec3d_add(b->state.linear_velocity,
        sulfur_vec3d_cross(b->state.angular_velocity, rb)), sulfur_vec3d_add(a->state.linear_velocity,
        sulfur_vec3d_cross(a->state.angular_velocity, ra)));
}

static double linear_response(const rigid_body *a, const rigid_body *b, sulfur_vec3d ra, sulfur_vec3d rb,
    sulfur_vec3d axis)
{
    const sulfur_vec3d spin_a = sulfur_vec3d_cross(ra, axis), spin_b = sulfur_vec3d_cross(rb, axis);
    return a->inverse_mass + b->inverse_mass + sulfur_vec3d_dot(spin_a, inverse_inertia(a, spin_a)) +
        sulfur_vec3d_dot(spin_b, inverse_inertia(b, spin_b));
}

static void pair_impulse(rigid_body *a, rigid_body *b, sulfur_vec3d ra, sulfur_vec3d rb, sulfur_vec3d value)
{
    if (a->inverse_mass > 0) {
        impulse(a, sulfur_vec3d_neg(value), ra);
    }
    if (b->inverse_mass > 0) {
        impulse(b, value, rb);
    }
}

static bool inactive(const rigid_body *body)
{
    return body->state.sleeping || body->state.motion == SULFUR_PHYSICS_STATIC ||
        (body->state.motion == SULFUR_PHYSICS_KINEMATIC &&
            sulfur_vec3d_length_sq(body->state.linear_velocity) == 0 &&
            sulfur_vec3d_length_sq(body->state.angular_velocity) == 0);
}

static bool prepare_pair(rigid_body *a, rigid_body *b)
{
    const bool idle_a = inactive(a), idle_b = inactive(b);
    if (idle_a && idle_b) {
        return false;
    }
    if (!idle_a && b->state.sleeping) {
        wake(b);
    }
    if (!idle_b && a->state.sleeping) {
        wake(a);
    }
    return true;
}

static void solve_contact(rigid_body *a, rigid_body *b, rigid_contact_work *work)
{
    const double friction = sqrt(a->material.friction) * sqrt(b->material.friction);
    for (unsigned i = 0; i < work->manifold.count; ++i) {
        sulfur_physics_contact *contact = &work->manifold.contacts[i];
        const sulfur_vec3d ra = sulfur_vec3d_sub(contact->point, a->state.pose.position);
        const sulfur_vec3d rb = sulfur_vec3d_sub(contact->point, b->state.pose.position);
        const sulfur_vec3d normal = contact->normal;
        const double speed = sulfur_vec3d_dot(relative_velocity(a, b, ra, rb), normal);
        const double response = linear_response(a, b, ra, rb, normal);
        if (response <= 0) {
            continue;
        }
        const double old = contact->normal_impulse;
        contact->normal_impulse = fmax(0, old + (work->bounce[i] - speed) / response);
        pair_impulse(a, b, ra, rb, sulfur_vec3d_scale(normal, contact->normal_impulse - old));

        const sulfur_vec3d velocity = relative_velocity(a, b, ra, rb);
        const sulfur_vec3d tangent = sulfur_vec3d_sub(velocity,
            sulfur_vec3d_scale(normal, sulfur_vec3d_dot(velocity, normal)));
        const double length = sulfur_vec3d_length(tangent);
        if (friction == 0 || length <= DBL_EPSILON) {
            continue;
        }
        const sulfur_vec3d axis = sulfur_vec3d_scale(tangent, 1 / length);
        const double slip_response = linear_response(a, b, ra, rb, axis);
        if (slip_response <= 0) {
            continue;
        }
        sulfur_vec3d accumulated = sulfur_vec3d_sub(work->friction[i], sulfur_vec3d_scale(tangent, 1 / slip_response));
        const double magnitude = sulfur_vec3d_length(accumulated);
        const double maximum = friction * contact->normal_impulse;
        if (magnitude > maximum) {
            accumulated = sulfur_vec3d_scale(accumulated, maximum / magnitude);
        }
        pair_impulse(a, b, ra, rb, sulfur_vec3d_sub(accumulated, work->friction[i]));
        work->friction[i] = accumulated;
    }
}

static void angular_row(rigid_body *a, rigid_body *b, sulfur_vec3d axis, double error, double dt)
{
    const sulfur_vec3d ia = inverse_inertia(a, axis), ib = inverse_inertia(b, axis);
    const double response = sulfur_vec3d_dot(sulfur_vec3d_add(ia, ib), axis);
    if (response > 0) {
        const double speed = sulfur_vec3d_dot(sulfur_vec3d_sub(b->state.angular_velocity, a->state.angular_velocity), axis);
        const double value = -(speed + 0.2 * error / dt) / response;
        a->state.angular_velocity = sulfur_vec3d_sub(a->state.angular_velocity, sulfur_vec3d_scale(ia, value));
        b->state.angular_velocity = sulfur_vec3d_add(b->state.angular_velocity, sulfur_vec3d_scale(ib, value));
    }
}

static void joint_row(rigid_body *a, rigid_body *b, sulfur_vec3d ra, sulfur_vec3d rb,
    sulfur_vec3d axis, double error, double dt, const sulfur_physics_joint_description *spring)
{
    const double response = linear_response(a, b, ra, rb, axis);
    if (response > 0) {
        const double speed = sulfur_vec3d_dot(relative_velocity(a, b, ra, rb), axis);
        double value = -(speed + 0.2 * error / dt) / response;
        if (spring != NULL) {
            const double damping = spring->damping + dt * spring->stiffness;
            value = -dt * (spring->stiffness * error + damping * speed) / (1 + dt * damping * response);
        }
        pair_impulse(a, b, ra, rb, sulfur_vec3d_scale(axis, value));
    }
}

static void solve_joint(sulfur_physics_world *world, const rigid_joint *joint, double dt, uint32_t iteration)
{
    const sulfur_physics_joint_description *desc = &joint->description;
    const bool spring = desc->kind == SULFUR_PHYSICS_SPRING;
    if (spring && iteration != 0) {
        return;
    }
    rigid_body *a = body_at(world, desc->a), *b = body_at(world, desc->b);
    if (!prepare_pair(a, b)) {
        return;
    }
    const sulfur_quatd rotation_a = a->state.pose.rotation, rotation_b = b->state.pose.rotation;
    const sulfur_vec3d ra = sulfur_rigid_rotate(rotation_a, desc->anchor_a);
    const sulfur_vec3d rb = sulfur_rigid_rotate(rotation_b, desc->anchor_b);
    const sulfur_vec3d delta = sulfur_vec3d_sub(sulfur_vec3d_add(b->state.pose.position, rb),
        sulfur_vec3d_add(a->state.pose.position, ra));
    const sulfur_vec3d axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    if (spring || desc->kind == SULFUR_PHYSICS_DISTANCE) {
        if (desc->distance == 0) {
            for (unsigned i = 0; i < dimensions(world); ++i) {
                joint_row(a, b, ra, rb, axes[i], sulfur_vec3d_dot(delta, axes[i]), dt, spring ? desc : NULL);
            }
        } else {
            const double length = sulfur_vec3d_length(delta);
            const sulfur_vec3d axis = sulfur_rigid_unit(delta, axes[0]);
            joint_row(a, b, ra, rb, axis, length - desc->distance, dt, spring ? desc : NULL);
        }
        return;
    }

    const bool slider = desc->kind == SULFUR_PHYSICS_SLIDER;
    if (slider) {
        const sulfur_vec3d along = sulfur_rigid_rotate(rotation_a, desc->axis_a);
        const sulfur_vec3d tangent = dimensions(world) == 2 ? (sulfur_vec3d){-along.y, along.x, 0} :
            sulfur_rigid_unit(sulfur_vec3d_cross(along, fabs(along.x) < 0.8 ? axes[0] : axes[1]), axes[2]);
        const sulfur_vec3d slider_anchor = sulfur_vec3d_add(ra,
            sulfur_vec3d_scale(along, sulfur_vec3d_dot(delta, along)));
        joint_row(a, b, slider_anchor, rb, tangent, sulfur_vec3d_dot(delta, tangent), dt, NULL);
        if (dimensions(world) == 3) {
            const sulfur_vec3d bitangent = sulfur_vec3d_cross(along, tangent);
            joint_row(a, b, slider_anchor, rb, bitangent, sulfur_vec3d_dot(delta, bitangent), dt, NULL);
        }
    } else {
        for (unsigned i = 0; i < dimensions(world); ++i) {
            joint_row(a, b, ra, rb, axes[i], sulfur_vec3d_dot(delta, axes[i]), dt, NULL);
        }
    }

    if (desc->kind == SULFUR_PHYSICS_HINGE) {
        if (dimensions(world) == 3) {
            const sulfur_vec3d axis_a = sulfur_rigid_rotate(rotation_a, desc->axis_a);
            const sulfur_vec3d axis_b = sulfur_rigid_rotate(rotation_b, desc->axis_b);
            sulfur_quatd alignment;
            sulfur_vec3d error_axis;
            double angle;
            if (sulfur_quatd_from_directions(axis_a, axis_b, &alignment) == SULFUR_STATUS_SUCCESS &&
                sulfur_quatd_to_axis_angle(alignment, &error_axis, &angle) == SULFUR_STATUS_SUCCESS) {
                const sulfur_vec3d tangent = sulfur_rigid_unit(sulfur_vec3d_cross(axis_a,
                    fabs(axis_a.x) < 0.8 ? axes[0] : axes[1]), axes[2]);
                const sulfur_vec3d bitangent = sulfur_vec3d_cross(axis_a, tangent);
                angular_row(a, b, tangent, angle * sulfur_vec3d_dot(error_axis, tangent), dt);
                angular_row(a, b, bitangent, angle * sulfur_vec3d_dot(error_axis, bitangent), dt);
            }
        }
        return;
    }
    const sulfur_quatd expected = sulfur_quatd_multiply(rotation_a, joint->relative_rotation);
    const sulfur_quatd error = sulfur_quatd_multiply(rotation_b, sulfur_quatd_conjugate(expected));
    sulfur_vec3d axis;
    double angle;
    if (sulfur_quatd_to_axis_angle(error, &axis, &angle) == SULFUR_STATUS_SUCCESS) {
        for (unsigned i = dimensions(world) == 2 ? 2 : 0; i < 3; ++i) {
            angular_row(a, b, axes[i], angle * sulfur_vec3d_dot(axis, axes[i]), dt);
        }
    }
}

static int compare_manifold(const void *left, const void *right)
{
    const sulfur_physics_manifold *a = left, *b = right;
    if (a->a != b->a) {
        return a->a < b->a ? -1 : 1;
    }
    return (a->b > b->b) - (a->b < b->b);
}

static sulfur_status record_manifold(sulfur_physics_world *world, const sulfur_physics_manifold *manifold)
{
    sulfur_physics_manifold *contacts = world->contacts.data;
    size_t first = 0, end = world->contact_count;
    while (first < end) {
        const size_t middle = first + (end - first) / 2;
        if (compare_manifold(&contacts[middle], manifold) < 0) {
            first = middle + 1;
        } else {
            end = middle;
        }
    }
    if (first < world->contact_count && compare_manifold(&contacts[first], manifold) == 0) {
        contacts[first] = *manifold;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = reserve(&world->contacts, world->contact_count + 1, sizeof(*contacts));
    if (status == SULFUR_STATUS_SUCCESS) {
        contacts = world->contacts.data;
        memmove(&contacts[first + 1], &contacts[first], (world->contact_count - first) * sizeof(*contacts));
        contacts[first] = *manifold;
        ++world->contact_count;
    }
    return status;
}

static sulfur_status solve(sulfur_physics_world *world, double dt, bool joints)
{
    size_t count;
    sulfur_status status = broad_phase(world, 0, &count);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reserve(&world->detected, count, sizeof(rigid_contact_work));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    (void)sulfur_scheduler_run_native(count, 1000.0 * count, detect_range, world);
    rigid_contact_work *detected = world->detected.data;
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        rigid_contact_work *work = &detected[i];
        sulfur_physics_manifold *manifold = &work->manifold;
        if (manifold->count == 0) {
            continue;
        }
        rigid_body *a = body_at(world, manifold->a), *b = body_at(world, manifold->b);
        if (manifold->trigger || !prepare_pair(a, b)) {
            status = record_manifold(world, manifold);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            continue;
        }
        const double restitution = fmax(a->material.restitution, b->material.restitution);
        for (unsigned j = 0; j < manifold->count; ++j) {
            const sulfur_physics_contact contact = manifold->contacts[j];
            const double velocity = sulfur_vec3d_dot(relative_velocity(a, b,
                sulfur_vec3d_sub(contact.point, a->state.pose.position),
                sulfur_vec3d_sub(contact.point, b->state.pose.position)), contact.normal);
            const double threshold = fmax(world->config.sleep_linear_speed,
                2 * dt * sulfur_vec3d_length(world->config.gravity));
            work->bounce[j] = velocity < -threshold ? -restitution * velocity : 0;
        }
        detected[used++] = *work;
    }
    for (uint32_t iteration = 0; iteration < world->config.solver_iterations; ++iteration) {
        if (joints) {
            const rigid_joint *constraints = world->joints.data;
            for (uint32_t i = 0; i < world->joint_count; ++i) {
                if (constraints[i].id != 0) {
                    solve_joint(world, &constraints[i], dt, iteration);
                }
            }
        }
        for (size_t i = 0; i < used; ++i) {
            const sulfur_physics_manifold *manifold = &detected[i].manifold;
            solve_contact(body_at(world, manifold->a), body_at(world, manifold->b), &detected[i]);
        }
    }
    for (size_t i = 0; i < used; ++i) {
        sulfur_physics_manifold *manifold = &detected[i].manifold;
        rigid_body *a = body_at(world, manifold->a), *b = body_at(world, manifold->b);
        sulfur_vec3d correction = {0};
        for (uint32_t j = 0; j < manifold->count; ++j) {
            const sulfur_physics_contact contact = manifold->contacts[j];
            correction = sulfur_vec3d_add(correction, sulfur_vec3d_scale(contact.normal,
                fmax(0, contact.penetration - world->config.contact_tolerance)));
        }
        correction = sulfur_vec3d_scale(correction, 0.6 /
            (manifold->count * (a->inverse_mass + b->inverse_mass)));
        a->state.pose.position = sulfur_vec3d_sub(a->state.pose.position,
            sulfur_vec3d_scale(correction, a->inverse_mass));
        b->state.pose.position = sulfur_vec3d_add(b->state.pose.position,
            sulfur_vec3d_scale(correction, b->inverse_mass));
        status = record_manifold(world, manifold);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static rigid_motion body_motion(const rigid_body *body, double dt)
{
    return (rigid_motion){.translation = sulfur_vec3d_scale(body->state.linear_velocity, dt),
        .angular = sulfur_vec3d_scale(body->state.angular_velocity, dt), .pivot = body->state.pose.position,
        .radius = body->radius};
}

static bool has_continuous_motion(const sulfur_physics_world *world)
{
    const rigid_body *bodies = world->bodies.data;
    for (uint32_t i = 0; i < world->body_count; ++i) {
        if (bodies[i].id != 0 && bodies[i].continuous && bodies[i].state.motion != SULFUR_PHYSICS_STATIC) {
            return true;
        }
    }
    return false;
}

static sulfur_status time_of_impact(sulfur_physics_world *world, double dt, double *fraction)
{
    const rigid_body *bodies = world->bodies.data;
    size_t count;
    sulfur_status status = broad_phase(world, dt, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_collision_pair *pairs = world->pairs.data;
    const unsigned axes = dimensions(world);
    const double tolerance = world->config.contact_tolerance;

    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < count; ++i) {
            const rigid_body *a = &bodies[pairs[i].a], *b = &bodies[pairs[i].b];
            const bool trigger = a->trigger || b->trigger;
            if (!eligible(a, b) || (!a->continuous && !b->continuous) || trigger != (pass != 0)) {
                continue;
            }
            const rigid_motion motion_a = body_motion(a, dt), motion_b = body_motion(b, dt);
            double earliest = *fraction;
            sulfur_physics_manifold manifold = {.a = a->id, .b = b->id, .trigger = trigger};
            for (uint32_t j = 0; j < a->shape_count; ++j) {
                const rigid_proxy p = sulfur_rigid_proxy(&a->shapes[j].description, a->state.pose, axes);
                for (uint32_t k = 0; k < b->shape_count; ++k) {
                    const rigid_proxy q = sulfur_rigid_proxy(&b->shapes[k].description, b->state.pose, axes);
                    sulfur_convex_proximity_f64 hit;
                    double time;
                    if (sulfur_rigid_cast(p, q, motion_a, motion_b, tolerance, world->config.ccd_iterations,
                            false, &hit, &time) && time <= earliest) {
                        earliest = time;
                        manifold.count = 1;
                        manifold.contacts[0] = (sulfur_physics_contact){
                            .point = sulfur_vec3d_lerp(hit.point_a, hit.point_b, 0.5),
                            .normal = hit.normal, .penetration = fmax(0, -hit.separation),
                            .shape_a = j, .shape_b = k};
                    }
                }
            }
            if (manifold.count != 0) {
                if (trigger) {
                    status = record_manifold(world, &manifold);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        return status;
                    }
                } else {
                    *fraction = earliest;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d narrow_vector(sulfur_vec3d value)
{
    return (sulfur_vec3d){(float)value.x, (float)value.y, (float)value.z};
}

static sulfur_status finish_substep(sulfur_physics_world *world, double dt)
{
    rigid_body *bodies = world->bodies.data;
    for (uint32_t i = 0; i < world->body_count; ++i) {
        rigid_body *body = &bodies[i];
        if (body->id == 0) {
            continue;
        }
        sulfur_physics_body_state *state = &body->state;
        if (body->target_remaining > 0) {
            if (body->target_remaining <= dt * (1 + 8 * DBL_EPSILON)) {
                state->pose = body->target;
                state->linear_velocity = (sulfur_vec3d){0};
                state->angular_velocity = (sulfur_vec3d){0};
                body->target_remaining = 0;
            } else {
                body->target_remaining -= dt;
            }
        }
        if (!sulfur_rigid_finite(state->pose.position) || !sulfur_rigid_finite(state->linear_velocity) ||
            !sulfur_rigid_finite(state->angular_velocity) || !sulfur_rigid_finite(state->linear_acceleration) ||
            !sulfur_rigid_finite(state->angular_acceleration)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (world->config.precision == SULFUR_PHYSICS_FLOAT32) {
            if (!representable_f32(state->pose.position) || !representable_f32(state->linear_velocity) ||
                !representable_f32(state->angular_velocity) || !representable_f32(state->linear_acceleration) ||
                !representable_f32(state->angular_acceleration)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            state->pose.position = narrow_vector(state->pose.position);
            state->linear_velocity = narrow_vector(state->linear_velocity);
            state->angular_velocity = narrow_vector(state->angular_velocity);
            state->linear_acceleration = narrow_vector(state->linear_acceleration);
            state->angular_acceleration = narrow_vector(state->angular_acceleration);
            const sulfur_quatd q = state->pose.rotation;
            (void)sulfur_quatd_normalize((sulfur_quatd){(float)q.x, (float)q.y, (float)q.z, (float)q.w},
                &state->pose.rotation);
        }
        if (body->inverse_mass == 0 || state->sleeping || !body->allow_sleep || world->config.sleep_time == 0) {
            continue;
        }
        if (sulfur_vec3d_length(state->linear_velocity) < world->config.sleep_linear_speed &&
            sulfur_vec3d_length(state->angular_velocity) < world->config.sleep_angular_speed) {
            body->quiet_time += dt;
            if (body->quiet_time >= world->config.sleep_time) {
                sleep_body(body);
            }
        } else {
            body->quiet_time = 0;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status substep(sulfur_physics_world *world, double dt)
{
    step_work work = {world, dt};
    (void)sulfur_scheduler_run_native(world->body_count, 300.0 * world->body_count, prepare_velocity, &work);
    const bool continuous = has_continuous_motion(world);
    if (continuous) {
        const sulfur_status status = solve(world, dt, false);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    double remaining = dt;
    for (uint32_t i = 0; remaining > 0 && i < world->config.ccd_iterations; ++i) {
        double fraction = 1;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (continuous) {
            status = time_of_impact(world, remaining, &fraction);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        work.dt = fraction * remaining;
        (void)sulfur_scheduler_run_native(world->body_count, 200.0 * world->body_count, advance_pose, &work);
        status = solve(world, dt, i == 0);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        remaining -= work.dt;
        if (remaining <= dt * DBL_EPSILON) {
            remaining = 0;
        }
    }
    if (remaining > 0) {
        work.dt = remaining;
        (void)sulfur_scheduler_run_native(world->body_count, 200.0 * world->body_count, advance_pose, &work);
        const sulfur_status status = solve(world, dt, false);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return finish_substep(world, dt);
}

static sulfur_status send_transitions(sulfur_physics_world *world)
{
    const sulfur_physics_manifold *previous = world->previous.data;
    const sulfur_physics_manifold *contacts = world->contacts.data;
    size_t before = 0, after = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (before < world->previous_count || after < world->contact_count) {
        const int order = before == world->previous_count ? 1 : after == world->contact_count ? -1 :
            compare_manifold(&previous[before], &contacts[after]);
        sulfur_status emitted;
        if (order < 0 || (order == 0 && previous[before].trigger != contacts[after].trigger)) {
            const sulfur_physics_manifold *ended = &previous[before++];
            if (!ended->trigger) {
                rigid_body *a = body_at(world, ended->a), *b = body_at(world, ended->b);
                if (a->state.sleeping) {
                    wake(a);
                }
                if (b->state.sleeping) {
                    wake(b);
                }
            }
            emitted = emit(world, SULFUR_PHYSICS_END, ended);
        } else {
            emitted = emit(world, order == 0 ? SULFUR_PHYSICS_PERSIST : SULFUR_PHYSICS_BEGIN, &contacts[after++]);
            if (order == 0) {
                ++before;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = emitted;
        }
    }
    return status;
}

sulfur_status sulfur_physics_world_step(sulfur_physics_world *world, double elapsed, uint32_t *steps)
{
    if (world == NULL || !nonnegative(elapsed) || !isfinite(world->pending + elapsed)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (world->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (steps != NULL) {
        *steps = 0;
    }
    sulfur_status status = reserve(&world->backup, world->body_count, sizeof(rigid_body));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    world->busy = true;
    world->pending += elapsed;
    uint32_t completed = 0;
    while (world->pending > 0 && completed < world->config.max_steps) {
        const double dt = world->config.fixed_step > 0 ? world->config.fixed_step : world->pending;
        if (world->pending < dt * (1 - 8 * DBL_EPSILON)) {
            break;
        }
        if (!positive(dt / world->config.substeps) || !isfinite(world->time + dt) || world->time + dt <= world->time) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        const size_t bytes = (size_t)world->body_count * sizeof(rigid_body);
        if (bytes != 0) {
            memcpy(world->backup.data, world->bodies.data, bytes);
        }
        const rigid_buffer swap = world->contacts;
        world->contacts = world->previous;
        world->previous = swap;
        world->previous_count = world->contact_count;
        world->contact_count = 0;
        for (uint32_t i = 0; i < world->config.substeps; ++i) {
            status = substep(world, dt / world->config.substeps);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            if (bytes != 0) {
                memcpy(world->bodies.data, world->backup.data, bytes);
            }
            world->previous = world->contacts;
            world->contacts = swap;
            world->contact_count = world->previous_count;
            break;
        }
        world->time += dt;
        world->pending = fmax(0, world->pending - dt);
        ++completed;
        status = send_transitions(world);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    if (completed != 0) {
        rigid_body *bodies = world->bodies.data;
        for (uint32_t i = 0; i < world->body_count; ++i) {
            bodies[i].force = (sulfur_vec3d){0};
            bodies[i].torque = (sulfur_vec3d){0};
        }
    }
    if (steps != NULL) {
        *steps = completed;
    }
    world->busy = false;
    return status;
}

sulfur_status sulfur_physics_world_step_seconds(sulfur_physics_world *world, double elapsed_seconds, uint32_t *steps)
{
    if (world == NULL || !nonnegative(elapsed_seconds)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double elapsed = elapsed_seconds / world->config.seconds_per_unit;
    if (!isfinite(elapsed) || (elapsed == 0 && elapsed_seconds > 0)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return sulfur_physics_world_step(world, elapsed, steps);
}

static bool query_match(const rigid_body *body, const sulfur_physics_query_filter *filter)
{
    return body->id != 0 && (filter == NULL || (filter->ignore != body->id &&
        (filter->include_triggers || !body->trigger) && (body->layers & filter->mask) != 0 &&
        (filter->layers & body->mask) != 0));
}

static void cast_query(const sulfur_physics_world *world, rigid_proxy source, sulfur_vec3d displacement,
    const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit)
{
    *hit = (sulfur_physics_hit){.fraction = 1};
    const rigid_body *bodies = world->bodies.data;
    for (uint32_t i = 0; i < world->body_count; ++i) {
        const rigid_body *body = &bodies[i];
        if (!query_match(body, filter)) {
            continue;
        }
        for (uint32_t j = 0; j < body->shape_count; ++j) {
            const rigid_proxy target = sulfur_rigid_proxy(&body->shapes[j].description, body->state.pose,
                source.dimensions);
            sulfur_convex_proximity_f64 proximity;
            double fraction;
            if (sulfur_rigid_cast(source, target, (rigid_motion){.translation = displacement},
                    (rigid_motion){0}, world->config.contact_tolerance, world->config.ccd_iterations,
                    true, &proximity, &fraction) && (hit->body == 0 || fraction < hit->fraction)) {
                *hit = (sulfur_physics_hit){.body = body->id, .shape = j, .point = proximity.point_b,
                    .normal = sulfur_vec3d_neg(proximity.normal), .fraction = fraction};
            }
        }
    }
}

sulfur_status sulfur_physics_world_sweep(const sulfur_physics_world *world,
    const sulfur_physics_shape *shape, sulfur_physics_pose pose, sulfur_vec3d displacement,
    const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit)
{
    if (world == NULL || shape == NULL || hit == NULL || !world_vector(world, displacement, false) ||
        shape->kind == SULFUR_PHYSICS_PLANE || shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_physics_shape query = *shape;
    const unsigned axes = dimensions(world);
    sulfur_status status = sulfur_rigid_pose(&pose, axes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_rigid_shape_validate(&query, axes, SULFUR_PHYSICS_DYNAMIC);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        cast_query(world, sulfur_rigid_proxy(&query, pose, axes), displacement, filter, hit);
    }
    return status;
}

sulfur_status sulfur_physics_world_raycast(const sulfur_physics_world *world, sulfur_vec3d origin,
    sulfur_vec3d displacement, const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit)
{
    if (world == NULL || hit == NULL || !world_vector(world, origin, false) ||
        !world_vector(world, displacement, false) || sulfur_vec3d_length_sq(displacement) == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_physics_shape point = {.kind = SULFUR_PHYSICS_SPHERE, .local.rotation = {0, 0, 0, 1}};
    cast_query(world, sulfur_rigid_proxy(&point, (sulfur_physics_pose){origin, {0, 0, 0, 1}},
        dimensions(world)), displacement, filter, hit);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_physics_world_overlap(const sulfur_physics_world *world,
    const sulfur_physics_shape *shape, sulfur_physics_pose pose, const sulfur_physics_query_filter *filter,
    sulfur_physics_body *ids, size_t capacity, size_t *count)
{
    if (world == NULL || shape == NULL || count == NULL || (capacity != 0 && ids == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_physics_shape query = *shape;
    const unsigned axes = dimensions(world);
    sulfur_status status = sulfur_rigid_pose(&pose, axes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_rigid_shape_validate(&query, axes, SULFUR_PHYSICS_DYNAMIC);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *count = 0;
    const rigid_proxy source = sulfur_rigid_proxy(&query, pose, axes);
    const rigid_body *bodies = world->bodies.data;
    for (uint32_t i = 0; i < world->body_count; ++i) {
        const rigid_body *body = &bodies[i];
        if (!query_match(body, filter)) {
            continue;
        }
        for (uint32_t j = 0; j < body->shape_count; ++j) {
            const rigid_proxy target = sulfur_rigid_proxy(&body->shapes[j].description, body->state.pose, axes);
            sulfur_physics_manifold manifold = {0};
            sulfur_rigid_contacts(source, target, world->config.contact_tolerance, 0, j, &manifold);
            if (manifold.count > 0) {
                if (*count < capacity) {
                    ids[*count] = body->id;
                }
                ++*count;
                break;
            }
        }
    }
    return ids != NULL && *count > capacity ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_SUCCESS;
}
