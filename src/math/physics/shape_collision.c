#include "rigid_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

bool sulfur_rigid_finite(sulfur_vec3d vector)
{
    return isfinite(vector.x) && isfinite(vector.y) && isfinite(vector.z);
}

sulfur_vec3d sulfur_rigid_rotate(sulfur_quatd rotation, sulfur_vec3d vector)
{
    sulfur_vec3d result = {0};
    (void)sulfur_quatd_rotate_vec3(rotation, vector, &result);
    return result;
}

sulfur_vec3d sulfur_rigid_unit(sulfur_vec3d vector, sulfur_vec3d fallback)
{
    sulfur_vec3d result;
    return sulfur_vec3d_normalize(vector, &result) == SULFUR_STATUS_SUCCESS ? result : fallback;
}

static bool positive(double value)
{
    return isfinite(value) && value > 0;
}

sulfur_status sulfur_rigid_pose(sulfur_physics_pose *pose, unsigned dimensions)
{
    if (!sulfur_rigid_finite(pose->position)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_quatd_length_sq(pose->rotation) == 0 &&
        pose->rotation.x == 0 && pose->rotation.y == 0 && pose->rotation.z == 0 && pose->rotation.w == 0) {
        pose->rotation = sulfur_quatd_identity();
    }
    if (dimensions == 2 && (pose->position.z != 0 || pose->rotation.x != 0 || pose->rotation.y != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_quatd_normalize(pose->rotation, &pose->rotation);
}

sulfur_status sulfur_rigid_shape_validate(sulfur_physics_shape *shape, unsigned dimensions,
    sulfur_physics_motion motion)
{
    sulfur_status status = sulfur_rigid_pose(&shape->local, dimensions);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    switch (shape->kind) {
    case SULFUR_PHYSICS_SPHERE:
    case SULFUR_PHYSICS_CIRCLE:
        if (positive(shape->radius) && (shape->kind != SULFUR_PHYSICS_CIRCLE || dimensions == 2)) {
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    case SULFUR_PHYSICS_BOX:
        if (positive(shape->half_extents.x) && positive(shape->half_extents.y) &&
            (dimensions == 2 || positive(shape->half_extents.z))) {
            if (dimensions == 2) {
                shape->half_extents.z = 0;
            }
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    case SULFUR_PHYSICS_CAPSULE:
        if (positive(shape->capsule.radius) && isfinite(shape->capsule.half_length) &&
            shape->capsule.half_length >= 0) {
            return SULFUR_STATUS_SUCCESS;
        }
        break;
    case SULFUR_PHYSICS_PLANE:
        if (motion == SULFUR_PHYSICS_DYNAMIC) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (isfinite(shape->plane.offset) && (dimensions == 3 || shape->plane.normal.z == 0)) {
            const double length = sulfur_vec3d_length(shape->plane.normal);
            status = sulfur_vec3d_normalize(shape->plane.normal, &shape->plane.normal);
            if (status == SULFUR_STATUS_SUCCESS) {
                shape->plane.offset /= length;
                if (!isfinite(shape->plane.offset)) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
            }
            return status;
        }
        break;
    case SULFUR_PHYSICS_CONVEX_HULL:
    case SULFUR_PHYSICS_TRIANGLE_MESH: {
        const bool mesh = shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH;
        if (mesh && (dimensions != 3 || motion == SULFUR_PHYSICS_DYNAMIC)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const sulfur_vec3d *vertices = mesh ? shape->mesh.vertices : shape->hull.vertices;
        const uint32_t count = mesh ? shape->mesh.vertex_count : shape->hull.vertex_count;
        if (vertices == NULL || count < (mesh ? 3U : dimensions + 1)) {
            break;
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (!sulfur_rigid_finite(vertices[i]) || (dimensions == 2 && vertices[i].z != 0)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (mesh) {
            if (shape->mesh.indices == NULL || shape->mesh.index_count == 0 ||
                shape->mesh.index_count % 3 != 0) {
                break;
            }
            for (uint32_t i = 0; i < shape->mesh.index_count; i += 3) {
                const uint32_t a = shape->mesh.indices[i], b = shape->mesh.indices[i + 1];
                const uint32_t c = shape->mesh.indices[i + 2];
                if (a >= count || b >= count || c >= count ||
                    sulfur_vec3d_length_sq(sulfur_vec3d_cross(sulfur_vec3d_sub(vertices[b], vertices[a]),
                        sulfur_vec3d_sub(vertices[c], vertices[a]))) == 0) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

rigid_proxy sulfur_rigid_proxy(const sulfur_physics_shape *shape, sulfur_physics_pose pose,
    unsigned dimensions)
{
    return (rigid_proxy){.shape = shape, .pose = {
        sulfur_vec3d_add(pose.position, sulfur_rigid_rotate(pose.rotation, shape->local.position)),
        sulfur_quatd_multiply(pose.rotation, shape->local.rotation)}, .dimensions = dimensions};
}

static const sulfur_vec3d *vertices_for(const rigid_proxy *proxy, uint32_t *count)
{
    if (proxy->triangle != NULL) {
        *count = 3;
        return proxy->triangle;
    }
    if (proxy->shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH) {
        *count = proxy->shape->mesh.vertex_count;
        return proxy->shape->mesh.vertices;
    }
    *count = proxy->shape->hull.vertex_count;
    return proxy->shape->hull.vertices;
}

static sulfur_vec3d core_support(const void *object, sulfur_vec3d direction)
{
    const rigid_proxy *proxy = object;
    const sulfur_physics_shape *shape = proxy->shape;
    const sulfur_vec3d local = sulfur_rigid_rotate(sulfur_quatd_conjugate(proxy->pose.rotation), direction);
    sulfur_vec3d point = {0};
    switch (shape->kind) {
    case SULFUR_PHYSICS_SPHERE:
    case SULFUR_PHYSICS_CIRCLE:
    case SULFUR_PHYSICS_PLANE:
        break;
    case SULFUR_PHYSICS_CAPSULE:
        point.y = copysign(shape->capsule.half_length, local.y);
        break;
    case SULFUR_PHYSICS_BOX:
        point = (sulfur_vec3d){copysign(shape->half_extents.x, local.x),
            copysign(shape->half_extents.y, local.y), copysign(shape->half_extents.z, local.z)};
        break;
    case SULFUR_PHYSICS_TRIANGLE_MESH:
    case SULFUR_PHYSICS_CONVEX_HULL: {
        uint32_t count;
        const sulfur_vec3d *vertices = vertices_for(proxy, &count);
        uint32_t best = 0;
        double score = sulfur_vec3d_dot(local, vertices[0]);
        for (uint32_t i = 1; i < count; ++i) {
            const double value = sulfur_vec3d_dot(local, vertices[i]);
            if (value > score) {
                best = i;
                score = value;
            }
        }
        point = vertices[best];
        break;
    }
    }
    return sulfur_vec3d_add(proxy->pose.position, sulfur_rigid_rotate(proxy->pose.rotation, point));
}

static double padding(const sulfur_physics_shape *shape)
{
    switch (shape->kind) {
    case SULFUR_PHYSICS_SPHERE:
    case SULFUR_PHYSICS_CIRCLE:
        return shape->radius;
    case SULFUR_PHYSICS_CAPSULE:
        return shape->capsule.radius;
    default:
        return 0;
    }
}

sulfur_aabbd sulfur_rigid_bounds(rigid_proxy proxy)
{
    const double radius = padding(proxy.shape);
    const sulfur_vec3d x = {1, 0, 0}, y = {0, 1, 0}, z = {0, 0, 1};
    return (sulfur_aabbd){
        {core_support(&proxy, sulfur_vec3d_neg(x)).x - radius,
         core_support(&proxy, sulfur_vec3d_neg(y)).y - radius,
         proxy.dimensions == 2 ? 0 : core_support(&proxy, sulfur_vec3d_neg(z)).z - radius},
        {core_support(&proxy, x).x + radius, core_support(&proxy, y).y + radius,
         proxy.dimensions == 2 ? 0 : core_support(&proxy, z).z + radius},
    };
}

sulfur_aabbd sulfur_rigid_bounds_merge(sulfur_aabbd a, sulfur_aabbd b)
{
    return (sulfur_aabbd){
        {fmin(a.min.x, b.min.x), fmin(a.min.y, b.min.y), fmin(a.min.z, b.min.z)},
        {fmax(a.max.x, b.max.x), fmax(a.max.y, b.max.y), fmax(a.max.z, b.max.z)}};
}

sulfur_status sulfur_rigid_shape_copy(const sulfur_physics_shape *shape, unsigned dimensions,
    sulfur_physics_motion motion, rigid_shape *owned)
{
    owned->description = *shape;
    sulfur_physics_shape *copy = &owned->description;
    const sulfur_status status = sulfur_rigid_shape_validate(copy, dimensions, motion);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (shape->kind == SULFUR_PHYSICS_CONVEX_HULL || shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH) {
        const rigid_proxy proxy = {.shape = copy};
        uint32_t count;
        const sulfur_vec3d *vertices = vertices_for(&proxy, &count);
        if (SIZE_MAX / count < sizeof(*vertices)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        owned->vertices = malloc((size_t)count * sizeof(*vertices));
        if (owned->vertices == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(owned->vertices, vertices, (size_t)count * sizeof(*vertices));
        if (shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH) {
            copy->mesh.vertices = owned->vertices;
            if (SIZE_MAX / copy->mesh.index_count < sizeof(*owned->indices)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const size_t bytes = (size_t)copy->mesh.index_count * sizeof(*owned->indices);
            owned->indices = malloc(bytes);
            if (owned->indices == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            memcpy(owned->indices, copy->mesh.indices, bytes);
            copy->mesh.indices = owned->indices;
        } else {
            copy->hull.vertices = owned->vertices;
        }
    }
    if (copy->kind != SULFUR_PHYSICS_PLANE) {
        const rigid_proxy proxy = sulfur_rigid_proxy(copy, (sulfur_physics_pose){.rotation = {0, 0, 0, 1}},
            dimensions);
        const sulfur_aabbd bounds = sulfur_rigid_bounds(proxy);
        owned->radius = sulfur_vec3d_length((sulfur_vec3d){
            fmax(fabs(bounds.min.x), fabs(bounds.max.x)), fmax(fabs(bounds.min.y), fabs(bounds.max.y)),
            fmax(fabs(bounds.min.z), fabs(bounds.max.z))});
        if (!isfinite(owned->radius)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void reverse_proximity(sulfur_convex_proximity_f64 *proximity)
{
    const sulfur_vec3d point = proximity->point_a;
    proximity->point_a = proximity->point_b;
    proximity->point_b = point;
    proximity->normal = sulfur_vec3d_neg(proximity->normal);
}

static sulfur_convex_proximity_f64 plane_proximity(const rigid_proxy *plane, const rigid_proxy *convex,
    sulfur_vec3d direction)
{
    const sulfur_vec3d normal = sulfur_rigid_rotate(plane->pose.rotation, plane->shape->plane.normal);
    const sulfur_vec3d point = sulfur_vec3d_sub(core_support(convex, direction),
        sulfur_vec3d_scale(normal, padding(convex->shape)));
    const double height = sulfur_vec3d_dot(sulfur_vec3d_sub(point, plane->pose.position), normal) -
        plane->shape->plane.offset;
    return (sulfur_convex_proximity_f64){sulfur_vec3d_sub(point, sulfur_vec3d_scale(normal, height)),
        point, normal, height};
}

static sulfur_convex_proximity_f64 proximity(rigid_proxy a, rigid_proxy b, double tolerance)
{
    if (a.shape->kind == SULFUR_PHYSICS_PLANE) {
        return plane_proximity(&a, &b, sulfur_vec3d_neg(
            sulfur_rigid_rotate(a.pose.rotation, a.shape->plane.normal)));
    }
    if (b.shape->kind == SULFUR_PHYSICS_PLANE) {
        sulfur_convex_proximity_f64 result = proximity(b, a, tolerance);
        reverse_proximity(&result);
        return result;
    }

    const double radius_a = padding(a.shape), radius_b = padding(b.shape);
    const sulfur_vec3d axis = sulfur_vec3d_sub(b.pose.position, a.pose.position);
    sulfur_convex_proximity_f64 result = {.separation = INFINITY};
    if (sulfur_convex_proximity_query_f64(core_support, &a, core_support, &b, a.dimensions,
            axis, tolerance * 0.1, &result) != SULFUR_STATUS_SUCCESS) {
        return result;
    }
    result.point_a = sulfur_vec3d_add(result.point_a, sulfur_vec3d_scale(result.normal, radius_a));
    result.point_b = sulfur_vec3d_sub(result.point_b, sulfur_vec3d_scale(result.normal, radius_b));
    result.separation -= radius_a + radius_b;
    return result;
}

static bool mesh_proxy(rigid_proxy proxy)
{
    return proxy.shape->kind == SULFUR_PHYSICS_TRIANGLE_MESH && proxy.triangle == NULL;
}

static void triangle_at(const sulfur_physics_shape *mesh, uint32_t item, sulfur_vec3d triangle[3])
{
    for (uint32_t i = 0; i < 3; ++i) {
        triangle[i] = mesh->mesh.vertices[mesh->mesh.indices[item * 3 + i]];
    }
}

static void append_contact(sulfur_physics_manifold *manifold, sulfur_convex_proximity_f64 hit,
    double tolerance, uint32_t shape_a, uint32_t shape_b)
{
    if (hit.separation > tolerance) {
        return;
    }
    const sulfur_physics_contact contact = {
        .point = sulfur_vec3d_lerp(hit.point_a, hit.point_b, 0.5), .normal = hit.normal,
        .penetration = fmax(0, -hit.separation), .shape_a = shape_a, .shape_b = shape_b,
    };
    unsigned weakest = 0;
    for (unsigned i = 0; i < manifold->count; ++i) {
        const sulfur_physics_contact existing = manifold->contacts[i];
        if (sulfur_vec3d_distance_sq(existing.point, contact.point) <= tolerance * tolerance &&
            sulfur_vec3d_dot(existing.normal, contact.normal) > 0.99) {
            if (contact.penetration > existing.penetration) {
                manifold->contacts[i] = contact;
            }
            return;
        }
        if (existing.penetration < manifold->contacts[weakest].penetration) {
            weakest = i;
        }
    }
    if (manifold->count < SULFUR_PHYSICS_MAX_CONTACTS) {
        manifold->contacts[manifold->count++] = contact;
    } else if (contact.penetration > manifold->contacts[weakest].penetration) {
        manifold->contacts[weakest] = contact;
    }
}

void sulfur_rigid_contacts(rigid_proxy a, rigid_proxy b, double tolerance, uint32_t shape_a,
    uint32_t shape_b, sulfur_physics_manifold *manifold)
{
    if (mesh_proxy(a) || mesh_proxy(b)) {
        rigid_proxy *mesh = mesh_proxy(a) ? &a : &b;
        sulfur_vec3d triangle[3];
        mesh->triangle = triangle;
        for (uint32_t i = 0; i < mesh->shape->mesh.index_count / 3; ++i) {
            triangle_at(mesh->shape, i, triangle);
            sulfur_rigid_contacts(a, b, tolerance, shape_a, shape_b, manifold);
        }
        return;
    }
    const bool plane_a = a.shape->kind == SULFUR_PHYSICS_PLANE;
    const bool plane_b = b.shape->kind == SULFUR_PHYSICS_PLANE;
    if (plane_a && plane_b) {
        return;
    }
    sulfur_convex_proximity_f64 hit = proximity(a, b, tolerance);
    append_contact(manifold, hit, tolerance, shape_a, shape_b);
    if (hit.separation > tolerance || (!plane_a && !plane_b)) {
        return;
    }
    const rigid_proxy *plane = plane_a ? &a : &b;
    const rigid_proxy *convex = plane_a ? &b : &a;
    if (convex->shape->kind == SULFUR_PHYSICS_SPHERE || convex->shape->kind == SULFUR_PHYSICS_CIRCLE) {
        return;
    }
    const sulfur_vec3d normal = plane_a ? hit.normal : sulfur_vec3d_neg(hit.normal);
    const sulfur_vec3d tangent = a.dimensions == 2 ? (sulfur_vec3d){-normal.y, normal.x, 0} :
        sulfur_rigid_unit(sulfur_vec3d_cross(normal,
            fabs(normal.x) < 0.8 ? (sulfur_vec3d){1, 0, 0} : (sulfur_vec3d){0, 1, 0}),
            (sulfur_vec3d){0, 0, 1});
    const sulfur_vec3d bitangent = sulfur_vec3d_cross(normal, tangent);
    for (unsigned i = 0; i < (a.dimensions == 2 ? 2U : 4U); ++i) {
        sulfur_vec3d direction = sulfur_vec3d_add(sulfur_vec3d_neg(normal),
            sulfur_vec3d_scale(tangent, (i & 1U) ? 0.0001 : -0.0001));
        if (a.dimensions == 3) {
            direction = sulfur_vec3d_add(direction, sulfur_vec3d_scale(bitangent, (i & 2U) ? 0.0001 : -0.0001));
        }
        hit = plane_proximity(plane, convex, direction);
        if (plane_b) {
            reverse_proximity(&hit);
        }
        append_contact(manifold, hit, tolerance, shape_a, shape_b);
    }
}

static rigid_proxy advance_proxy(rigid_proxy start, rigid_motion motion, double fraction)
{
    const sulfur_vec3d translation = sulfur_vec3d_scale(motion.translation, fraction);
    const double angle = sulfur_vec3d_length(motion.angular);
    sulfur_quatd rotation;
    if (angle != 0 && sulfur_quatd_from_axis_angle(motion.angular, angle * fraction, &rotation)
            == SULFUR_STATUS_SUCCESS) {
        start.pose.position = sulfur_vec3d_add(motion.pivot, sulfur_rigid_rotate(rotation,
            sulfur_vec3d_sub(start.pose.position, motion.pivot)));
        start.pose.rotation = sulfur_quatd_multiply(rotation, start.pose.rotation);
    }
    start.pose.position = sulfur_vec3d_add(start.pose.position, translation);
    return start;
}

bool sulfur_rigid_cast(rigid_proxy a, rigid_proxy b, rigid_motion motion_a,
    rigid_motion motion_b, double tolerance, uint32_t iterations, bool initial,
    sulfur_convex_proximity_f64 *result, double *fraction)
{
    if (mesh_proxy(a) || mesh_proxy(b)) {
        rigid_proxy *mesh = mesh_proxy(a) ? &a : &b;
        sulfur_vec3d triangle[3];
        mesh->triangle = triangle;
        bool found = false;
        for (uint32_t i = 0; i < mesh->shape->mesh.index_count / 3; ++i) {
            double time;
            sulfur_convex_proximity_f64 hit;
            triangle_at(mesh->shape, i, triangle);
            if (sulfur_rigid_cast(a, b, motion_a, motion_b, tolerance, iterations,
                    initial, &hit, &time) && (!found || time < *fraction)) {
                found = true;
                *fraction = time;
                *result = hit;
            }
        }
        return found;
    }
    if (a.shape->kind == SULFUR_PHYSICS_PLANE && b.shape->kind == SULFUR_PHYSICS_PLANE) {
        return false;
    }
    const sulfur_vec3d relative = sulfur_vec3d_sub(motion_a.translation, motion_b.translation);
    const rigid_proxy start_a = a, start_b = b;
    const bool plane_a = a.shape->kind == SULFUR_PHYSICS_PLANE;
    const bool plane_b = b.shape->kind == SULFUR_PHYSICS_PLANE;
    const double separation = sulfur_vec3d_length(sulfur_vec3d_sub(motion_a.pivot, motion_b.pivot)) +
        sulfur_vec3d_length(relative);
    const double rotation_a = sulfur_vec3d_length(motion_a.angular);
    const double rotation_b = sulfur_vec3d_length(motion_b.angular);
    const double angular_bound =
        rotation_a * (plane_a ? separation + motion_b.radius : motion_a.radius) +
        rotation_b * (plane_b ? separation + motion_a.radius : motion_b.radius);
    double time = 0;
    for (uint32_t i = 0; i < iterations; ++i) {
        sulfur_convex_proximity_f64 hit = proximity(a, b, tolerance);
        const double closing = (rotation_a > 0 && plane_a) || (rotation_b > 0 && plane_b) ?
            sulfur_vec3d_length(relative) + angular_bound : sulfur_vec3d_dot(relative, hit.normal) + angular_bound;
        if (hit.separation <= tolerance) {
            if (time == 0 && !initial) {
                return false;
            }
            *fraction = time;
            *result = hit;
            return true;
        }
        if (closing <= 0) {
            return false;
        }
        const double next = time + (hit.separation - 0.5 * tolerance) / closing;
        if (next <= time || next > 1) {
            return false;
        }
        time = next;
        a = advance_proxy(start_a, motion_a, time);
        b = advance_proxy(start_b, motion_b, time);
    }
    return false;
}
