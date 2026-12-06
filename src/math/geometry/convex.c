#include <sulfur/math/geometry.h>

#include <float.h>
#include <math.h>

typedef struct convex_vertex {
    sulfur_vec3d delta, a, b;
} convex_vertex;

typedef struct convex_pair {
    sulfur_convex_support_f64 a, b;
    const void *shape_a, *shape_b;
    unsigned dimensions;
    double tolerance;
} convex_pair;

typedef struct convex_face {
    unsigned vertices[3];
    sulfur_vec3d normal;
    double distance;
} convex_face;

static convex_vertex support(const convex_pair *pair, sulfur_vec3d axis)
{
    convex_vertex vertex = {.a = pair->a(pair->shape_a, axis),
        .b = pair->b(pair->shape_b, sulfur_vec3d_neg(axis))};
    vertex.delta = sulfur_vec3d_sub(vertex.a, vertex.b);
    if (pair->dimensions == 2) {
        vertex.delta.z = 0;
    }
    return vertex;
}

static bool affine_weights(const convex_vertex *vertices, const unsigned *indices,
    unsigned count, sulfur_vec3d target, double weights[4])
{
    const sulfur_vec3d origin = vertices[indices[0]].delta;
    const sulfur_vec3d rhs = sulfur_vec3d_sub(target, origin);
    weights[0] = 1;
    if (count == 1) {
        return true;
    }
    const sulfur_vec3d a = sulfur_vec3d_sub(vertices[indices[1]].delta, origin);
    double aa = sulfur_vec3d_dot(a, a);
    if (count == 2) {
        if (aa == 0) {
            return false;
        }
        weights[1] = sulfur_vec3d_dot(rhs, a) / aa;
    } else {
        const sulfur_vec3d b = sulfur_vec3d_sub(vertices[indices[2]].delta, origin);
        const sulfur_vec3d cross = sulfur_vec3d_cross(a, b);
        if (count == 3) {
            const double denominator = sulfur_vec3d_length_sq(cross);
            if (denominator <= DBL_EPSILON * aa * sulfur_vec3d_length_sq(b)) {
                return false;
            }
            weights[1] = sulfur_vec3d_dot(sulfur_vec3d_cross(rhs, b), cross) / denominator;
            weights[2] = sulfur_vec3d_dot(sulfur_vec3d_cross(a, rhs), cross) / denominator;
        } else {
            const sulfur_vec3d c = sulfur_vec3d_sub(vertices[indices[3]].delta, origin);
            const double denominator = sulfur_vec3d_dot(cross, c);
            if (fabs(denominator) <= 8 * DBL_EPSILON * sqrt(
                    sulfur_vec3d_length_sq(cross) * sulfur_vec3d_length_sq(c))) {
                return false;
            }
            weights[1] = sulfur_vec3d_dot(sulfur_vec3d_cross(rhs, b), c) / denominator;
            weights[2] = sulfur_vec3d_dot(sulfur_vec3d_cross(a, rhs), c) / denominator;
            weights[3] = sulfur_vec3d_dot(cross, rhs) / denominator;
        }
    }
    for (unsigned i = 1; i < count; ++i) {
        weights[0] -= weights[i];
    }
    return true;
}

static sulfur_vec3d closest_simplex(convex_vertex *vertices, unsigned *count, double result_weights[4])
{
    double best = INFINITY;
    sulfur_vec3d closest = {0};
    unsigned best_indices[4] = {0}, best_count = 0;
    for (unsigned mask = 1; mask < (1U << *count); ++mask) {
        unsigned indices[4], size = 0;
        for (unsigned i = 0; i < *count; ++i) {
            if (mask & (1U << i)) {
                indices[size++] = i;
            }
        }
        double weights[4];
        if (!affine_weights(vertices, indices, size, (sulfur_vec3d){0}, weights)) {
            continue;
        }
        sulfur_vec3d point = {0};
        unsigned i = 0;
        for (; i < size && weights[i] >= 0; ++i) {
            point = sulfur_vec3d_add(point, sulfur_vec3d_scale(vertices[indices[i]].delta, weights[i]));
        }
        const double distance = sulfur_vec3d_length_sq(point);
        if (i == size && distance < best) {
            best = distance;
            closest = point;
            best_count = size;
            for (unsigned j = 0; j < size; ++j) {
                best_indices[j] = indices[j];
                result_weights[j] = weights[j];
            }
        }
    }
    for (unsigned i = 0; i < best_count; ++i) {
        vertices[i] = vertices[best_indices[i]];
    }
    *count = best_count;
    return closest;
}

static void witnesses(const convex_vertex *vertices, const unsigned *indices, const double *weights,
    unsigned count, sulfur_convex_proximity_f64 *result)
{
    result->point_a = (sulfur_vec3d){0};
    result->point_b = (sulfur_vec3d){0};
    for (unsigned i = 0; i < count; ++i) {
        result->point_a = sulfur_vec3d_add(result->point_a,
            sulfur_vec3d_scale(vertices[indices[i]].a, weights[i]));
        result->point_b = sulfur_vec3d_add(result->point_b,
            sulfur_vec3d_scale(vertices[indices[i]].b, weights[i]));
    }
}

static bool add_distinct(convex_vertex *vertices, unsigned *count, convex_vertex candidate, double tolerance)
{
    for (unsigned i = 0; i < *count; ++i) {
        if (sulfur_vec3d_distance_sq(vertices[i].delta, candidate.delta) <= tolerance * tolerance) {
            return false;
        }
    }
    vertices[(*count)++] = candidate;
    return true;
}

static bool contains_origin(const convex_vertex *vertices, unsigned *indices, unsigned size)
{
    double weights[4];
    if (!affine_weights(vertices, indices, size, (sulfur_vec3d){0}, weights)) {
        return false;
    }
    for (unsigned i = 0; i < size; ++i) {
        if (weights[i] < -16 * DBL_EPSILON) {
            return false;
        }
    }
    return true;
}

static bool penetration_seed(const convex_pair *pair, convex_vertex *vertices, unsigned *count)
{
    const sulfur_vec3d directions[] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0},
        {1, 1, 0}, {-1, -1, 0}, {1, -1, 0}, {-1, 1, 0},
        {0, 0, 1}, {0, 0, -1}, {1, 1, 1}, {-1, -1, -1},
        {-1, 1, 1}, {1, -1, -1}, {1, -1, 1}, {-1, 1, -1}, {1, 1, -1}, {-1, -1, 1},
    };
    const unsigned size = pair->dimensions + 1;
    unsigned indices[4] = {0, 1, 2, 3};
    if (*count == size && contains_origin(vertices, indices, size)) {
        return true;
    }
    const unsigned direction_count = pair->dimensions == 2 ? 8 : sizeof(directions) / sizeof(*directions);
    for (unsigned d = 0; d < direction_count; ++d) {
        if (!add_distinct(vertices, count, support(pair, directions[d]), pair->tolerance)) {
            continue;
        }
        for (unsigned i = 0; i + 2 < *count; ++i) {
            for (unsigned j = i + 1; j + 1 < *count; ++j) {
                const unsigned end = size == 3 ? *count : *count - 1;
                for (unsigned k = j + 1; k < end; ++k) {
                    if (size == 3 && k != *count - 1) {
                        continue;
                    }
                    const unsigned candidate[4] = {i, j, k, *count - 1};
                    for (unsigned n = 0; n < size; ++n) {
                        indices[n] = candidate[n];
                    }
                    if (contains_origin(vertices, indices, size)) {
                        for (unsigned n = 0; n < size; ++n) {
                            vertices[n] = vertices[indices[n]];
                        }
                        *count = size;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

static void penetration_2d(const convex_pair *pair, convex_vertex *vertices,
    sulfur_convex_proximity_f64 *result)
{
    unsigned count = 3;
    const sulfur_vec3d edge_a = sulfur_vec3d_sub(vertices[1].delta, vertices[0].delta);
    const sulfur_vec3d edge_b = sulfur_vec3d_sub(vertices[2].delta, vertices[0].delta);
    const double winding = copysign(1, sulfur_vec3d_cross(edge_a, edge_b).z);
    for (;;) {
        double distance = INFINITY;
        sulfur_vec3d normal = {0};
        unsigned edge = 0;
        for (unsigned i = 0; i < count; ++i) {
            const sulfur_vec3d a = vertices[i].delta;
            const sulfur_vec3d tangent = sulfur_vec3d_sub(vertices[(i + 1) % count].delta, a);
            sulfur_vec3d axis;
            if (sulfur_vec3d_normalize((sulfur_vec3d){winding * tangent.y, -winding * tangent.x, 0}, &axis)
                    != SULFUR_STATUS_SUCCESS) {
                continue;
            }
            const double depth = fmax(0, sulfur_vec3d_dot(axis, a));
            if (depth < distance) {
                distance = depth;
                normal = axis;
                edge = i;
            }
        }
        const convex_vertex next = support(pair, normal);
        if (count == 64 || sulfur_vec3d_dot(normal, next.delta) - distance <= pair->tolerance) {
            const unsigned indices[2] = {edge, (edge + 1) % count};
            double weights[4] = {1, 0};
            if (affine_weights(vertices, indices, 2, sulfur_vec3d_scale(normal, distance), weights)) {
                weights[1] = fmin(1, fmax(0, weights[1]));
                weights[0] = 1 - weights[1];
            }
            witnesses(vertices, indices, weights, 2, result);
            result->normal = normal;
            result->separation = -distance;
            return;
        }
        for (unsigned i = count; i > edge + 1; --i) {
            vertices[i] = vertices[i - 1];
        }
        vertices[edge + 1] = next;
        ++count;
    }
}

static bool make_face(const convex_vertex *vertices, unsigned a, unsigned b, unsigned c,
    const convex_vertex *inside, convex_face *face)
{
    const sulfur_vec3d origin = vertices[a].delta;
    sulfur_vec3d normal;
    if (sulfur_vec3d_normalize(sulfur_vec3d_cross(sulfur_vec3d_sub(vertices[b].delta, origin),
            sulfur_vec3d_sub(vertices[c].delta, origin)), &normal) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    double distance = sulfur_vec3d_dot(normal, origin);
    if (inside != NULL && sulfur_vec3d_dot(normal, sulfur_vec3d_sub(inside->delta, origin)) > 0) {
        const unsigned swap = b;
        b = c;
        c = swap;
        normal = sulfur_vec3d_neg(normal);
        distance = -distance;
    }
    *face = (convex_face){{a, b, c}, normal, fmax(0, distance)};
    return true;
}

static void penetration_3d(const convex_pair *pair, convex_vertex *vertices,
    sulfur_convex_proximity_f64 *result)
{
    convex_face faces[128];
    unsigned face_count = 0, count = 4;
    const unsigned initial[4][4] = {{0, 1, 2, 3}, {0, 3, 1, 2}, {0, 2, 3, 1}, {1, 3, 2, 0}};
    for (unsigned i = 0; i < 4; ++i) {
        if (make_face(vertices, initial[i][0], initial[i][1], initial[i][2], &vertices[initial[i][3]],
                &faces[face_count])) {
            ++face_count;
        }
    }
    while (face_count != 0) {
        unsigned nearest = 0;
        for (unsigned i = 1; i < face_count; ++i) {
            if (faces[i].distance < faces[nearest].distance) {
                nearest = i;
            }
        }
        const convex_face face = faces[nearest];
        convex_vertex triangle[3] = {vertices[face.vertices[0]], vertices[face.vertices[1]],
            vertices[face.vertices[2]]};
        unsigned triangle_count = 3;
        double weights[4];
        const sulfur_vec3d closest = closest_simplex(triangle, &triangle_count, weights);
        const unsigned indices[3] = {0, 1, 2};
        witnesses(triangle, indices, weights, triangle_count, result);
        result->normal = face.normal;
        result->separation = -fmax(0, sulfur_vec3d_dot(face.normal, closest));

        const convex_vertex next = support(pair, face.normal);
        if (count == 64 || sulfur_vec3d_dot(face.normal, next.delta) - face.distance <= pair->tolerance ||
            !add_distinct(vertices, &count, next, pair->tolerance)) {
            return;
        }
        unsigned edges[384][2], edge_count = 0;
        for (unsigned i = 0; i < face_count;) {
            const convex_face visible = faces[i];
            if (sulfur_vec3d_dot(visible.normal, next.delta) - visible.distance <= pair->tolerance * 0.25) {
                ++i;
                continue;
            }
            faces[i] = faces[--face_count];
            for (unsigned j = 0; j < 3; ++j) {
                const unsigned a = visible.vertices[j], b = visible.vertices[(j + 1) % 3];
                unsigned edge = 0;
                while (edge < edge_count && (edges[edge][0] != b || edges[edge][1] != a)) {
                    ++edge;
                }
                if (edge < edge_count) {
                    --edge_count;
                    edges[edge][0] = edges[edge_count][0];
                    edges[edge][1] = edges[edge_count][1];
                } else {
                    edges[edge_count][0] = a;
                    edges[edge_count++][1] = b;
                }
            }
        }
        for (unsigned i = 0; i < edge_count && face_count < 128; ++i) {
            if (make_face(vertices, edges[i][0], edges[i][1], count - 1, NULL, &faces[face_count])) {
                ++face_count;
            }
        }
    }
}

static sulfur_vec3d degenerate_normal(const convex_vertex *vertices, unsigned count, unsigned dimensions,
    sulfur_vec3d axis, double tolerance)
{
    const sulfur_vec3d origin = vertices[0].delta;
    double longest = tolerance * tolerance;
    sulfur_vec3d edge = {0};
    for (unsigned i = 1; i < count; ++i) {
        const sulfur_vec3d offset = sulfur_vec3d_sub(vertices[i].delta, origin);
        const double length = sulfur_vec3d_length_sq(offset);
        if (length > longest) {
            longest = length;
            edge = offset;
        }
    }
    sulfur_vec3d tangent;
    if (sulfur_vec3d_normalize(edge, &tangent) != SULFUR_STATUS_SUCCESS) {
        return axis;
    }
    if (dimensions == 2) {
        const sulfur_vec3d normal = {-tangent.y, tangent.x, 0};
        return sulfur_vec3d_dot(axis, normal) >= 0 ? normal : sulfur_vec3d_neg(normal);
    }
    sulfur_vec3d normal = {0};
    longest = tolerance * tolerance;
    for (unsigned i = 1; i < count; ++i) {
        const sulfur_vec3d cross = sulfur_vec3d_cross(tangent, sulfur_vec3d_sub(vertices[i].delta, origin));
        const double length = sulfur_vec3d_length_sq(cross);
        if (length > longest) {
            longest = length;
            normal = cross;
        }
    }
    if (sulfur_vec3d_normalize(normal, &normal) != SULFUR_STATUS_SUCCESS) {
        normal = sulfur_vec3d_sub(axis, sulfur_vec3d_scale(tangent, sulfur_vec3d_dot(axis, tangent)));
        if (sulfur_vec3d_length_sq(normal) <= DBL_EPSILON) {
            const sulfur_vec3d seed = fabs(tangent.x) < 0.8 ? (sulfur_vec3d){1, 0, 0} :
                (sulfur_vec3d){0, 1, 0};
            normal = sulfur_vec3d_cross(tangent, seed);
        }
        (void)sulfur_vec3d_normalize(normal, &normal);
    }
    return sulfur_vec3d_dot(axis, normal) >= 0 ? normal : sulfur_vec3d_neg(normal);
}

sulfur_status sulfur_convex_proximity_query_f64(sulfur_convex_support_f64 support_a, const void *a,
    sulfur_convex_support_f64 support_b, const void *b, unsigned dimensions, sulfur_vec3d initial_axis,
    double tolerance, sulfur_convex_proximity_f64 *result)
{
    if (support_a == NULL || support_b == NULL || result == NULL || (dimensions != 2 && dimensions != 3) ||
        !isfinite(tolerance) || tolerance <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const convex_pair pair = {support_a, support_b, a, b, dimensions, tolerance};
    if (dimensions == 2) {
        initial_axis.z = 0;
    }
    if (sulfur_vec3d_normalize(initial_axis, &initial_axis) != SULFUR_STATUS_SUCCESS) {
        initial_axis = (sulfur_vec3d){1, 0, 0};
    }
    convex_vertex vertices[64] = {support(&pair, initial_axis)};
    unsigned count = 1;
    double weights[4] = {1};
    sulfur_vec3d closest = vertices[0].delta;
    sulfur_vec3d normal = initial_axis;
    for (unsigned i = 0; i < 64; ++i) {
        const double distance = sulfur_vec3d_length(closest);
        if (!isfinite(distance)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (distance <= tolerance || count == dimensions + 1) {
            break;
        }
        normal = sulfur_vec3d_scale(closest, -1 / distance);
        const convex_vertex next = support(&pair, normal);
        if (sulfur_vec3d_dot(next.delta, normal) + distance <= tolerance ||
            !add_distinct(vertices, &count, next, tolerance)) {
            break;
        }
        closest = closest_simplex(vertices, &count, weights);
    }
    const unsigned indices[4] = {0, 1, 2, 3};
    witnesses(vertices, indices, weights, count, result);
    result->separation = sulfur_vec3d_length(closest);
    result->normal = normal;
    if (result->separation > tolerance) {
        result->normal = sulfur_vec3d_scale(closest, -1 / result->separation);
    } else if (penetration_seed(&pair, vertices, &count)) {
        if (dimensions == 2) {
            penetration_2d(&pair, vertices, result);
        } else {
            penetration_3d(&pair, vertices, result);
        }
    } else if (result->separation <= tolerance) {
        result->normal = degenerate_normal(vertices, count, dimensions, initial_axis, tolerance);
    }
    return SULFUR_STATUS_SUCCESS;
}
