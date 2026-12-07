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
    sulfur_physics_world_config config;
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

static sulfur_status scene_pose(const sulfur_scene_physics *bridge, const scene_physics_binding *binding,
    sulfur_mat4d world, sulfur_physics_pose *pose, sulfur_vec3d *scale)
{
    sulfur_vec3d position;
    sulfur_quatd rotation;
    sulfur_status status = sulfur_transform_decompose_trs_f64(world, &position, &rotation, scale);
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
    const sulfur_mat4d physics = sulfur_mat4d_mul(binding->to_physics,
        sulfur_mat4d_mul(rigid, binding->to_scene));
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
        const sulfur_mat4d converted = sulfur_mat4d_mul(binding->to_scene,
            sulfur_mat4d_mul(physics, binding->to_physics));
        const sulfur_mat4d world = sulfur_mat4d_mul(converted, sulfur_transform_scale_f64(binding->scale));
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
    const sulfur_status status = sulfur_physics_world_get_config(world, &bridge->config);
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
    uint32_t occurrence, const sulfur_physics_body_desc *desc, sulfur_scene_physics_geometry geometry,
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
    sulfur_physics_body_desc description = *desc;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = scene_pose(bridge, &binding, world, &description.pose, &binding.scale);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!derive) {
        return sulfur_physics_body_add(bridge->world, &description, body);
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
    const sulfur_mat4d to_local = sulfur_mat4d_mul(inverse, sulfur_mat4d_mul(binding.to_physics, geometry_world));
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
    sulfur_scene_physics_evaluate_fn evaluate, void *user)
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
