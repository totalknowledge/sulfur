#include <sulfur/scene_physics.h>
#include <sulfur/math/coordinate.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct scene_physics_binding {
    sulfur_scene_instance *instance;
    uint32_t occurrence;
    sulfur_physics_body body;
    sulfur_scene_physics_authority authority;
    sulfur_mat4d to_physics, to_scene;
    sulfur_vec3d scale;
} scene_physics_binding;

struct sulfur_scene_physics {
    sulfur_physics_world *world;
    sulfur_physics_world_configuration config;
    scene_physics_binding *bindings;
    size_t count, capacity;
};

static int signed_axis(sulfur_scene_axis axis)
{
    switch (axis) {
    case SULFUR_SCENE_AXIS_POSITIVE_X: return 1;
    case SULFUR_SCENE_AXIS_NEGATIVE_X: return -1;
    case SULFUR_SCENE_AXIS_POSITIVE_Y: return 2;
    case SULFUR_SCENE_AXIS_NEGATIVE_Y: return -2;
    case SULFUR_SCENE_AXIS_POSITIVE_Z: return 3;
    case SULFUR_SCENE_AXIS_NEGATIVE_Z: return -3;
    default: return 0;
    }
}

static sulfur_status conversion(const sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    sulfur_mat4d *to_physics, sulfur_mat4d *to_scene)
{
    sulfur_scene_axes convention;
    double meters;
    const sulfur_status described = sulfur_scene_instance_get_axes(instance, &convention, &meters);
    if (described != SULFUR_STATUS_SUCCESS) {
        return described;
    }
    const int axes[] = {signed_axis(convention.right), signed_axis(convention.up), signed_axis(convention.front)};
    const sulfur_status status = sulfur_coordinate_axes_transform_f64(axes, bridge->config.axes,
        meters / bridge->config.meters_per_unit, to_physics);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_transform_inverse_f64(*to_physics, to_scene) : status;
}

static sulfur_mat4d linear_part(sulfur_mat4d transform)
{
    transform.m[3] = transform.m[7] = transform.m[11] = 0;
    return transform;
}

/* The basis that takes an instance's authored asset space into its scene space: the root and any
   axis or unit convention the instance applies. */
static sulfur_status asset_to_scene(const sulfur_scene_instance *instance, sulfur_mat4d *transform)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    sulfur_scene_axes axes;
    double meters;
    sulfur_status status = sulfur_scene_instance_get_axes(instance, &axes, &meters);
    sulfur_mat4d root;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_get_root_f64(instance, &root);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    int from[] = {signed_axis(asset->axes.right), signed_axis(asset->axes.up), signed_axis(asset->axes.front)};
    if (from[0] == 0 || from[1] == 0 || from[2] == 0) {
        from[0] = 1;
        from[1] = 2;
        from[2] = 3;
    }
    const int to[] = {signed_axis(axes.right), signed_axis(axes.up), signed_axis(axes.front)};
    const double authored = isfinite(asset->unit_meters) && asset->unit_meters > 0 ? asset->unit_meters : 1;
    sulfur_mat4d basis;
    status = sulfur_coordinate_axes_transform_f64(from, to, authored / meters, &basis);
    if (status == SULFUR_STATUS_SUCCESS) {
        *transform = sulfur_mat4d_multiply(root, basis);
    }
    return status;
}

typedef struct converted_shapes {
    sulfur_physics_shape *shapes;
    sulfur_vec3d *vertices;
    uint32_t *indices;
} converted_shapes;

static void release_shapes(converted_shapes *converted)
{
    free(converted->shapes);
    free(converted->vertices);
    free(converted->indices);
}

/* Expresses shapes authored in a source body frame in the physics body frame that `transform` maps
   it to. The transform is a similarity: a rotation or reflection with a uniform scale. Shapes are
   placed in their own frames, so a reflection is absorbed by mirroring the shape within its frame,
   which leaves spheres, boxes, capsules and planes unchanged and reverses mesh winding to keep
   their surfaces facing outward. */
static sulfur_status convert_shapes(sulfur_mat4d transform, const sulfur_physics_shape *shapes, uint32_t count,
    converted_shapes *converted)
{
    *converted = (converted_shapes){0};
    if (count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (shapes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mat3d linear = {{transform.m[0], transform.m[1], transform.m[2], transform.m[4], transform.m[5],
        transform.m[6], transform.m[8], transform.m[9], transform.m[10]}};
    const double determinant = sulfur_mat3d_determinant(linear);
    const double scale = cbrt(fabs(determinant));
    if (!isfinite(scale) || scale <= 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_mat3d gram = sulfur_mat3d_multiply(sulfur_mat3d_transpose(linear), linear);
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned column = 0; column < 3; ++column) {
            const double expected = row == column ? scale * scale : 0;
            if (fabs(gram.m[3 * row + column] - expected) > 1e-9 * scale * scale) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        }
    }
    const sulfur_mat3d basis = sulfur_mat3d_scale(linear, 1 / scale);
    const bool reflect = determinant < 0;
    const sulfur_mat3d mirror = {{reflect ? -1 : 1, 0, 0, 0, 1, 0, 0, 0, 1}};
    size_t vertices = 0, indices = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (shapes[i].kind == SULFUR_PHYSICS_CONVEX_HULL) {
            vertices += shapes[i].hull.vertex_count;
        } else if (shapes[i].kind == SULFUR_PHYSICS_TRIANGLE_MESH) {
            vertices += shapes[i].mesh.vertex_count;
            indices += shapes[i].mesh.index_count;
        }
    }
    converted->shapes = calloc(count, sizeof(*converted->shapes));
    converted->vertices = vertices != 0 ? calloc(vertices, sizeof(*converted->vertices)) : NULL;
    converted->indices = indices != 0 ? calloc(indices, sizeof(*converted->indices)) : NULL;
    if (converted->shapes == NULL || (vertices != 0 && converted->vertices == NULL) ||
        (indices != 0 && converted->indices == NULL)) {
        release_shapes(converted);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t used_vertices = 0, used_indices = 0;
    for (uint32_t i = 0; i < count; ++i) {
        sulfur_physics_shape shape = shapes[i];
        if (shape.local.rotation.x == 0 && shape.local.rotation.y == 0 && shape.local.rotation.z == 0 &&
            shape.local.rotation.w == 0) {
            shape.local.rotation.w = 1;
        }
        sulfur_mat3d rotation;
        sulfur_status status = sulfur_quatd_to_mat3(shape.local.rotation, &rotation);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_quatd_from_mat3(sulfur_mat3d_multiply(sulfur_mat3d_multiply(basis, rotation), mirror),
                &shape.local.rotation);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_quatd_normalize(shape.local.rotation, &shape.local.rotation);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_transform_point_f64(transform, shape.local.position, &shape.local.position);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            release_shapes(converted);
            return status;
        }
        switch (shape.kind) {
        case SULFUR_PHYSICS_SPHERE:
        case SULFUR_PHYSICS_CIRCLE:
            shape.radius *= scale;
            break;
        case SULFUR_PHYSICS_BOX:
            shape.half_extents = sulfur_vec3d_scale(shape.half_extents, scale);
            break;
        case SULFUR_PHYSICS_CAPSULE:
            shape.capsule.radius *= scale;
            shape.capsule.half_length *= scale;
            break;
        case SULFUR_PHYSICS_PLANE:
            shape.plane.normal = sulfur_mat3d_mul_vec(mirror, shape.plane.normal);
            shape.plane.offset *= scale;
            break;
        case SULFUR_PHYSICS_CONVEX_HULL:
        case SULFUR_PHYSICS_TRIANGLE_MESH: {
            const bool mesh = shape.kind == SULFUR_PHYSICS_TRIANGLE_MESH;
            const sulfur_vec3d *source = mesh ? shape.mesh.vertices : shape.hull.vertices;
            const uint32_t vertex_count = mesh ? shape.mesh.vertex_count : shape.hull.vertex_count;
            if (vertex_count != 0 && source == NULL) {
                release_shapes(converted);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            sulfur_vec3d *target = converted->vertices + used_vertices;
            for (uint32_t v = 0; v < vertex_count; ++v) {
                target[v] = sulfur_vec3d_scale(sulfur_mat3d_mul_vec(mirror, source[v]), scale);
            }
            used_vertices += vertex_count;
            if (mesh) {
                if (shape.mesh.index_count != 0 && shape.mesh.indices == NULL) {
                    release_shapes(converted);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                uint32_t *order = converted->indices + used_indices;
                memcpy(order, shape.mesh.indices, (size_t)shape.mesh.index_count * sizeof(*order));
                for (uint32_t t = 0; reflect && t + 2 < shape.mesh.index_count; t += 3) {
                    const uint32_t swap = order[t + 1];
                    order[t + 1] = order[t + 2];
                    order[t + 2] = swap;
                }
                used_indices += shape.mesh.index_count;
                shape.mesh.vertices = target;
                shape.mesh.indices = order;
            } else {
                shape.hull.vertices = target;
            }
            break;
        }
        default:
            release_shapes(converted);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        converted->shapes[i] = shape;
    }
    return SULFUR_STATUS_SUCCESS;
}

/* Converts the shapes, velocities and inertia of a body description from a source frame into the
   physics world. `body` maps the source body frame to the physics body frame and `space` maps source
   world vectors to physics vectors. */
static sulfur_status convert_body(sulfur_mat4d body, sulfur_mat4d space, const sulfur_physics_body_description *source,
    sulfur_physics_body_description *description, converted_shapes *shapes)
{
    sulfur_status status = convert_shapes(body, source->shapes, source->shape_count, shapes);
    if (status == SULFUR_STATUS_SUCCESS) {
        description->shapes = shapes->shapes;
        status = sulfur_coordinate_transform_vector_f64(space, SULFUR_COORDINATE_VELOCITY, source->linear_velocity,
            &description->linear_velocity);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_coordinate_transform_vector_f64(space, SULFUR_COORDINATE_ANGULAR_VELOCITY,
            source->angular_velocity, &description->angular_velocity);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        /* Principal moments follow the permuted body axes and scale with the square of length. */
        const double scale = cbrt(fabs(sulfur_mat3d_determinant((sulfur_mat3d){{body.m[0], body.m[1], body.m[2],
            body.m[4], body.m[5], body.m[6], body.m[8], body.m[9], body.m[10]}})));
        const double moments[] = {source->inertia.x, source->inertia.y, source->inertia.z};
        double result[3];
        for (unsigned row = 0; row < 3; ++row) {
            result[row] = 0;
            for (unsigned column = 0; column < 3; ++column) {
                result[row] += fabs(body.m[4 * row + column]) / scale * moments[column];
            }
            result[row] *= scale * scale;
        }
        description->inertia = (sulfur_vec3d){result[0], result[1], result[2]};
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        release_shapes(shapes);
    }
    return status;
}

/* Decomposes a scene world transform. Instances without spatial precision compose single-precision
   matrices, whose axes are orthogonal only to single precision; their rotation is then taken at that
   precision while the translation and scale keep double precision. */
static sulfur_status decompose_world(sulfur_mat4d world, sulfur_vec3d *position, sulfur_quatd *rotation,
    sulfur_vec3d *scale)
{
    sulfur_status status = sulfur_transform_decompose_trs_f64(world, position, rotation, scale);
    if (status != SULFUR_STATUS_INVALID_ARGUMENT) {
        return status;
    }
    sulfur_mat4f narrow;
    for (unsigned i = 0; i < 16; ++i) {
        narrow.m[i] = (float)world.m[i];
    }
    sulfur_vec3f translation, extent;
    sulfur_quatf turn;
    status = sulfur_transform_decompose_trs_f32(narrow, &translation, &turn, &extent);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *position = (sulfur_vec3d){world.m[3], world.m[7], world.m[11]};
    *scale = (sulfur_vec3d){copysign(hypot(hypot(world.m[0], world.m[4]), world.m[8]), extent.x),
        hypot(hypot(world.m[1], world.m[5]), world.m[9]), hypot(hypot(world.m[2], world.m[6]), world.m[10])};
    return sulfur_quatd_normalize((sulfur_quatd){turn.x, turn.y, turn.z, turn.w}, rotation);
}

static sulfur_status scene_pose(const sulfur_scene_physics *bridge, const scene_physics_binding *binding,
    sulfur_mat4d world, sulfur_physics_pose *pose, sulfur_vec3d *scale)
{
    sulfur_vec3d position;
    sulfur_quatd rotation;
    sulfur_status status = decompose_world(world, &position, &rotation, scale);
    sulfur_mat4d rigid;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_from_quat_f64(rotation, &rigid);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    rigid.m[3] = position.x;
    rigid.m[7] = position.y;
    rigid.m[11] = position.z;
    const sulfur_mat4d physics = sulfur_mat4d_multiply(binding->to_physics,
        sulfur_mat4d_multiply(rigid, binding->to_scene));
    sulfur_vec3d unit_scale;
    status = sulfur_transform_decompose_trs_f64(physics, &pose->position, &pose->rotation, &unit_scale);
    if (status == SULFUR_STATUS_SUCCESS && bridge->config.dimension == SULFUR_PHYSICS_2D) {
        if (fabs(pose->position.z) > bridge->config.contact_tolerance ||
            fabs(pose->rotation.x) > 1e-10 || fabs(pose->rotation.y) > 1e-10) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        pose->position.z = 0;
        pose->rotation.x = 0;
        pose->rotation.y = 0;
        status = sulfur_quatd_normalize(pose->rotation, &pose->rotation);
    }
    return status;
}

static sulfur_status pose_matrix(sulfur_physics_pose pose, sulfur_mat4d *matrix)
{
    const sulfur_status status = sulfur_transform_from_quat_f64(pose.rotation, matrix);
    if (status == SULFUR_STATUS_SUCCESS) {
        matrix->m[3] = pose.position.x;
        matrix->m[7] = pose.position.y;
        matrix->m[11] = pose.position.z;
    }
    return status;
}

static sulfur_status push_binding(const sulfur_scene_physics *bridge, const scene_physics_binding *binding)
{
    sulfur_physics_body_state state;
    sulfur_status status = sulfur_physics_body_get(bridge->world, binding->body, &state);
    sulfur_mat4d physics;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = pose_matrix(state.pose, &physics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mat4d converted = sulfur_mat4d_multiply(binding->to_scene,
            sulfur_mat4d_multiply(physics, binding->to_physics));
        const sulfur_mat4d world = sulfur_mat4d_multiply(converted, sulfur_transform_scale_f64(binding->scale));
        status = binding->occurrence == UINT32_MAX ? sulfur_scene_instance_set_root_f64(binding->instance, world) :
            sulfur_scene_instance_set_external_world(binding->instance, binding->occurrence, bridge, &world);
    }
    return status;
}

sulfur_status sulfur_scene_physics_create(sulfur_physics_world *world, sulfur_scene_physics **output)
{
    if (world == NULL || output == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *output = NULL;
    sulfur_scene_physics *bridge = calloc(1, sizeof(*bridge));
    if (bridge == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    bridge->world = world;
    const sulfur_status status = sulfur_physics_world_get_configuration(world, &bridge->config);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(bridge);
        return status;
    }
    *output = bridge;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_physics_destroy(sulfur_scene_physics *bridge)
{
    if (bridge != NULL) {
        while (bridge->count != 0) {
            const scene_physics_binding binding = bridge->bindings[--bridge->count];
            if (binding.authority == SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE && binding.occurrence != UINT32_MAX) {
                (void)sulfur_scene_instance_set_external_world(binding.instance, binding.occurrence, bridge, NULL);
            }
        }
        free(bridge->bindings);
        free(bridge);
    }
}

static sulfur_status binding_world(const scene_physics_binding *binding, sulfur_mat4d *world, sulfur_mat4d *geometry_world)
{
    return binding->occurrence == UINT32_MAX ? sulfur_scene_instance_get_root_f64(binding->instance, world) :
        sulfur_scene_instance_get_world_f64(binding->instance, binding->occurrence, world, geometry_world);
}

static sulfur_status read_occurrence(const sulfur_scene_physics *bridge, scene_physics_binding *binding,
    sulfur_mat4d *world, sulfur_mat4d *geometry_world)
{
    sulfur_status status = conversion(bridge, binding->instance, &binding->to_physics, &binding->to_scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update(binding->instance);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = binding_world(binding, world, geometry_world);
    }
    return status;
}

sulfur_status sulfur_scene_physics_body_add(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_physics_body_description *desc, sulfur_scene_physics_geometry geometry,
    sulfur_physics_body *body)
{
    if (bridge == NULL || instance == NULL || occurrence == UINT32_MAX || desc == NULL || body == NULL ||
        geometry < SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES || geometry > SULFUR_SCENE_PHYSICS_MESH_TRIANGLES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool hull = geometry == SULFUR_SCENE_PHYSICS_MESH_HULL;
    const bool derive = geometry != SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES;
    scene_physics_binding binding = {.instance = instance, .occurrence = occurrence};
    sulfur_mat4d world, geometry_world;
    sulfur_status status = read_occurrence(bridge, &binding, &world, derive ? &geometry_world : NULL);
    sulfur_physics_body_description description = *desc;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = scene_pose(bridge, &binding, world, &description.pose, &binding.scale);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!derive) {
        converted_shapes shapes;
        status = convert_body(linear_part(binding.to_physics), binding.to_physics, desc, &description, &shapes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_physics_body_add(bridge->world, &description, body);
            release_shapes(&shapes);
        }
        return status;
    }
    status = sulfur_coordinate_transform_vector_f64(binding.to_physics, SULFUR_COORDINATE_VELOCITY,
        desc->linear_velocity, &description.linear_velocity);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_coordinate_transform_vector_f64(binding.to_physics, SULFUR_COORDINATE_ANGULAR_VELOCITY,
            desc->angular_velocity, &description.angular_velocity);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, occurrence);
    if (mesh == NULL || mesh->geometry.positions == NULL || mesh->geometry.vertex_count == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *asset = &mesh->geometry;
    sulfur_mat4d rigid, inverse;
    status = pose_matrix(description.pose, &rigid);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(rigid, &inverse);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4d to_local = sulfur_mat4d_multiply(inverse, sulfur_mat4d_multiply(binding.to_physics, geometry_world));
    const uint32_t vertex_count = asset->vertex_count;
    if (SIZE_MAX / vertex_count < sizeof(sulfur_vec3d)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3d *vertices = malloc((size_t)vertex_count * sizeof(*vertices));
    if (vertices == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < vertex_count; ++i) {
        const sulfur_vec3f point = asset->positions[i];
        status = sulfur_transform_point_f64(to_local, (sulfur_vec3d){point.x, point.y, point.z}, &vertices[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(vertices);
            return status;
        }
        if (hull && bridge->config.dimension == SULFUR_PHYSICS_2D) {
            vertices[i].z = 0;
        }
    }
    sulfur_physics_shape shape = {.kind = SULFUR_PHYSICS_CONVEX_HULL};
    uint32_t *indices = NULL;
    if (hull) {
        shape.hull.vertices = vertices;
        shape.hull.vertex_count = vertex_count;
    } else {
        uint32_t count = 0;
        for (uint32_t i = 0; i < asset->section_count; ++i) {
            const sulfur_mesh_section *section = &asset->sections[i];
            if (section->topology == SULFUR_MESH_TRIANGLES) {
                if (!sulfur_mesh_section_valid(asset, section) || section->index_count > UINT32_MAX - count) {
                    free(vertices);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                count += section->index_count;
            }
        }
        if (count == 0 || SIZE_MAX / count < sizeof(*indices)) {
            free(vertices);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        indices = malloc((size_t)count * sizeof(*indices));
        if (indices == NULL) {
            free(vertices);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        uint32_t used = 0;
        for (uint32_t i = 0; i < asset->section_count; ++i) {
            const sulfur_mesh_section *section = &asset->sections[i];
            if (section->topology == SULFUR_MESH_TRIANGLES && section->index_count != 0) {
                memcpy(indices + used, asset->indices + section->first_index,
                    (size_t)section->index_count * sizeof(*indices));
                used += section->index_count;
            }
        }
        /* A reflecting conversion reverses the triangles' winding; restore it so their surfaces keep
           facing the way the scene authored them. */
        if (sulfur_mat3d_determinant((sulfur_mat3d){{to_local.m[0], to_local.m[1], to_local.m[2], to_local.m[4],
                to_local.m[5], to_local.m[6], to_local.m[8], to_local.m[9], to_local.m[10]}}) < 0) {
            for (uint32_t t = 0; t + 2 < count; t += 3) {
                const uint32_t swap = indices[t + 1];
                indices[t + 1] = indices[t + 2];
                indices[t + 2] = swap;
            }
        }
        shape.kind = SULFUR_PHYSICS_TRIANGLE_MESH;
        shape.mesh.vertices = vertices;
        shape.mesh.vertex_count = vertex_count;
        shape.mesh.indices = indices;
        shape.mesh.index_count = count;
    }
    description.shapes = &shape;
    description.shape_count = 1;
    status = sulfur_physics_body_add(bridge->world, &description, body);
    free(indices);
    free(vertices);
    return status;
}

static sulfur_status bind(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    uint32_t occurrence, sulfur_physics_body body, sulfur_scene_physics_authority authority)
{
    if (bridge == NULL || instance == NULL || (authority != SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE &&
            authority != SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_physics_body_state state;
    sulfur_status status = sulfur_physics_body_get(bridge->world, body, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (authority == SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC && state.motion != SULFUR_PHYSICS_KINEMATIC) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < bridge->count; ++i) {
        const scene_physics_binding *binding = &bridge->bindings[i];
        if (binding->body == body || (binding->instance == instance && binding->occurrence == occurrence)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    scene_physics_binding binding = {.instance = instance, .occurrence = occurrence, .body = body, .authority = authority};
    sulfur_mat4d world;
    status = read_occurrence(bridge, &binding, &world, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_physics_pose pose;
        status = scene_pose(bridge, &binding, world, &pose, &binding.scale);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (bridge->count == bridge->capacity) {
        if (bridge->capacity > SIZE_MAX / (2 * sizeof(binding))) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const size_t capacity = bridge->capacity == 0 ? 8 : 2 * bridge->capacity;
        scene_physics_binding *bindings = realloc(bridge->bindings, capacity * sizeof(binding));
        if (bindings == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        bridge->bindings = bindings;
        bridge->capacity = capacity;
    }
    if (authority == SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) {
        status = push_binding(bridge, &binding);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        bridge->bindings[bridge->count++] = binding;
    }
    return status;
}

sulfur_status sulfur_scene_physics_bind(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    uint32_t occurrence, sulfur_physics_body body, sulfur_scene_physics_authority authority)
{
    return occurrence != UINT32_MAX ? bind(bridge, instance, occurrence, body, authority) :
        SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_scene_physics_bind_instance(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    sulfur_physics_body body, sulfur_scene_physics_authority authority)
{
    return bind(bridge, instance, UINT32_MAX, body, authority);
}

sulfur_status sulfur_scene_physics_unbind(sulfur_scene_physics *bridge, sulfur_physics_body body)
{
    if (bridge == NULL || body == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < bridge->count; ++i) {
        const scene_physics_binding binding = bridge->bindings[i];
        if (binding.body == body) {
            sulfur_status status = SULFUR_STATUS_SUCCESS;
            if (binding.authority == SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE && binding.occurrence != UINT32_MAX) {
                status = sulfur_scene_instance_set_external_world(binding.instance, binding.occurrence, bridge, NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS ||
                !sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(binding.instance), binding.occurrence)) {
                --bridge->count;
                memmove(bridge->bindings + i, bridge->bindings + i + 1, (bridge->count - i) * sizeof(binding));
                return SULFUR_STATUS_SUCCESS;
            }
            return status;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_scene_physics_pull_evaluated(sulfur_scene_physics *bridge, double scene_time, double duration,
    sulfur_scene_physics_evaluate_function evaluate, void *user)
{
    if (bridge == NULL || !isfinite(scene_time) || !isfinite(duration) || duration <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (evaluate != NULL) {
        for (size_t i = 0; i < bridge->count; ++i) {
            const scene_physics_binding *binding = &bridge->bindings[i];
            if (binding->authority != SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC) {
                continue;
            }
            size_t earlier = 0;
            for (; earlier < i; ++earlier) {
                if (bridge->bindings[earlier].instance == binding->instance &&
                    bridge->bindings[earlier].authority == SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC) {
                    break;
                }
            }
            if (earlier == i) {
                const sulfur_status status = evaluate(user, binding->instance, scene_time);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    for (size_t i = 0; i < bridge->count; ++i) {
        scene_physics_binding *binding = &bridge->bindings[i];
        if (binding->authority == SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC) {
            sulfur_status status = conversion(bridge, binding->instance, &binding->to_physics, &binding->to_scene);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_update_at(binding->instance, scene_time);
            }
            sulfur_mat4d world;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = binding_world(binding, &world, NULL);
            }
            sulfur_physics_pose pose;
            sulfur_vec3d scale;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = scene_pose(bridge, binding, world, &pose, &scale);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_physics_body_set_kinematic_target(bridge->world, binding->body, pose, duration);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_physics_pull(sulfur_scene_physics *bridge, double scene_time, double duration)
{
    return sulfur_scene_physics_pull_evaluated(bridge, scene_time, duration, NULL, NULL);
}

sulfur_status sulfur_scene_physics_push(sulfur_scene_physics *bridge)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < bridge->count; ++i) {
        scene_physics_binding *binding = &bridge->bindings[i];
        if (binding->authority == SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE) {
            sulfur_status status = conversion(bridge, binding->instance, &binding->to_physics, &binding->to_scene);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = push_binding(bridge, binding);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status instance_conversion(const sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    sulfur_scene_physics_direction direction, sulfur_mat4d *transform)
{
    if (bridge == NULL || instance == NULL || transform == NULL ||
        (direction != SULFUR_SCENE_PHYSICS_TO_PHYSICS && direction != SULFUR_SCENE_PHYSICS_TO_SCENE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d to_physics, to_scene;
    const sulfur_status status = conversion(bridge, instance, &to_physics, &to_scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        *transform = direction == SULFUR_SCENE_PHYSICS_TO_PHYSICS ? to_physics : to_scene;
    }
    return status;
}

sulfur_status sulfur_scene_physics_convert_point(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction, sulfur_vec3d point,
    sulfur_vec3d *result)
{
    sulfur_mat4d transform;
    const sulfur_status status = instance_conversion(bridge, instance, direction, &transform);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return result != NULL ? sulfur_transform_point_f64(transform, point, result) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_scene_physics_convert_vector(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction,
    sulfur_coordinate_quantity quantity, sulfur_vec3d vector, sulfur_vec3d *result)
{
    sulfur_mat4d transform;
    const sulfur_status status = instance_conversion(bridge, instance, direction, &transform);
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_coordinate_transform_vector_f64(transform, quantity, vector, result) : status;
}

sulfur_status sulfur_scene_physics_convert_pose(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction, sulfur_physics_pose pose,
    sulfur_physics_pose *result)
{
    if (result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d to_physics, to_scene, rigid;
    sulfur_status status = instance_conversion(bridge, instance, SULFUR_SCENE_PHYSICS_TO_PHYSICS, &to_physics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(to_physics, &to_scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = pose_matrix(pose, &rigid);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool forward = direction == SULFUR_SCENE_PHYSICS_TO_PHYSICS;
    /* Conjugating by the conversion keeps the pose rigid: a reflection of both frames is a rotation. */
    const sulfur_mat4d converted = forward ? sulfur_mat4d_multiply(to_physics, sulfur_mat4d_multiply(rigid, to_scene)) :
        sulfur_mat4d_multiply(to_scene, sulfur_mat4d_multiply(rigid, to_physics));
    sulfur_vec3d scale;
    return sulfur_transform_decompose_trs_f64(converted, &result->position, &result->rotation, &scale);
}

sulfur_status sulfur_scene_physics_raycast(const sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    sulfur_vec3d origin, sulfur_vec3d displacement, const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit)
{
    sulfur_mat4d to_physics, to_scene;
    sulfur_status status = instance_conversion(bridge, instance, SULFUR_SCENE_PHYSICS_TO_PHYSICS, &to_physics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(to_physics, &to_scene);
    }
    if (status == SULFUR_STATUS_SUCCESS && hit == NULL) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_point_f64(to_physics, origin, &origin);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_coordinate_transform_vector_f64(to_physics, SULFUR_COORDINATE_DISPLACEMENT, displacement,
            &displacement);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_world_raycast(bridge->world, origin, displacement, filter, hit);
    }
    if (status == SULFUR_STATUS_SUCCESS && hit->body != 0) {
        status = sulfur_transform_point_f64(to_scene, hit->point, &hit->point);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_coordinate_transform_vector_f64(to_scene, SULFUR_COORDINATE_NORMAL, hit->normal,
                &hit->normal);
        }
    }
    return status;
}

sulfur_status sulfur_scene_physics_body_add_authored(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    const sulfur_physics_body_description *desc, sulfur_physics_body *body)
{
    if (bridge == NULL || instance == NULL || desc == NULL || body == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scene_physics_binding binding = {.instance = instance, .occurrence = UINT32_MAX};
    sulfur_mat4d asset, authored, world, rigid, inverse;
    sulfur_status status = conversion(bridge, instance, &binding.to_physics, &binding.to_scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = asset_to_scene(instance, &asset);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = pose_matrix(desc->pose, &authored);
    }
    sulfur_physics_body_description description = *desc;
    sulfur_vec3d scale;
    if (status == SULFUR_STATUS_SUCCESS) {
        world = sulfur_mat4d_multiply(asset, authored);
        status = scene_pose(bridge, &binding, world, &description.pose, &scale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = pose_matrix(description.pose, &rigid);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(rigid, &inverse);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    converted_shapes shapes;
    const sulfur_mat4d to_body = sulfur_mat4d_multiply(inverse, sulfur_mat4d_multiply(binding.to_physics, world));
    status = convert_body(to_body, sulfur_mat4d_multiply(binding.to_physics, asset), desc, &description, &shapes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_physics_body_add(bridge->world, &description, body);
        release_shapes(&shapes);
    }
    return status;
}

sulfur_status sulfur_scene_physics_joint_add(sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    const sulfur_physics_joint_description *desc, sulfur_physics_joint *joint)
{
    sulfur_mat4d transform;
    sulfur_status status = instance_conversion(bridge, instance, SULFUR_SCENE_PHYSICS_TO_PHYSICS, &transform);
    if (status == SULFUR_STATUS_SUCCESS && (desc == NULL || joint == NULL)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    /* Anchors and axes are body-relative, so they follow the axes and units alone. */
    sulfur_physics_joint_description description = *desc;
    const sulfur_mat4d linear = linear_part(transform);
    status = sulfur_coordinate_transform_vector_f64(linear, SULFUR_COORDINATE_DISPLACEMENT, desc->anchor_a,
        &description.anchor_a);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_coordinate_transform_vector_f64(linear, SULFUR_COORDINATE_DISPLACEMENT, desc->anchor_b,
            &description.anchor_b);
    }
    const bool axes = desc->kind == SULFUR_PHYSICS_HINGE || desc->kind == SULFUR_PHYSICS_SLIDER;
    if (status == SULFUR_STATUS_SUCCESS && axes) {
        status = sulfur_coordinate_transform_vector_f64(linear, SULFUR_COORDINATE_DIRECTION, desc->axis_a,
            &description.axis_a);
    }
    if (status == SULFUR_STATUS_SUCCESS && axes) {
        status = sulfur_coordinate_transform_vector_f64(linear, SULFUR_COORDINATE_DIRECTION, desc->axis_b,
            &description.axis_b);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        description.distance *= cbrt(fabs(sulfur_mat3d_determinant((sulfur_mat3d){{linear.m[0], linear.m[1],
            linear.m[2], linear.m[4], linear.m[5], linear.m[6], linear.m[8], linear.m[9], linear.m[10]}})));
        status = sulfur_physics_joint_add(bridge->world, &description, joint);
    }
    return status;
}
