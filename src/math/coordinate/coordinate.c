#include <sulfur/math/coordinate.h>
#include <sulfur/math/arithmetic.h>
#include "../native_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static sulfur_coordinate_kind kind(const sulfur_coordinate_system *system)
{
    return system != NULL ? system->kind : SULFUR_COORDINATE_CARTESIAN_3D;
}

size_t sulfur_coordinate_dimensions(const sulfur_coordinate_system *system)
{
    switch (kind(system)) {
        case SULFUR_COORDINATE_CARTESIAN_2D:
        case SULFUR_COORDINATE_POLAR: return 2U;
        case SULFUR_COORDINATE_CARTESIAN_3D:
        case SULFUR_COORDINATE_CYLINDRICAL:
        case SULFUR_COORDINATE_SPHERICAL:
        case SULFUR_COORDINATE_GEODETIC: return 3U;
        case SULFUR_COORDINATE_CUSTOM: return system->custom != NULL ? system->custom->dimensions : 0U;
        default: return 0U;
    }
}

size_t sulfur_coordinate_embedding_dimensions(const sulfur_coordinate_system *system)
{
    return kind(system) == SULFUR_COORDINATE_CUSTOM
        ? (system->custom != NULL ? system->custom->embedding_dimensions : 0U) : sulfur_coordinate_dimensions(system);
}

static sulfur_coordinate_map_function custom_operation(const sulfur_coordinate_custom *custom, sulfur_coordinate_operation op)
{
    switch (op) {
        case SULFUR_COORDINATE_FORWARD: return custom->forward;
        case SULFUR_COORDINATE_INVERSE: return custom->inverse;
        case SULFUR_COORDINATE_NORMALIZE: return custom->normalize;
        case SULFUR_COORDINATE_JACOBIAN: return custom->jacobian;
        case SULFUR_COORDINATE_INVERSE_JACOBIAN: return custom->inverse_jacobian;
        case SULFUR_COORDINATE_METRIC: return custom->metric;
        default: return NULL;
    }
}

bool sulfur_coordinate_supports(const sulfur_coordinate_system *system, sulfur_coordinate_operation operation)
{
    return sulfur_coordinate_dimensions(system) != 0U && sulfur_coordinate_embedding_dimensions(system) != 0U &&
        operation >= SULFUR_COORDINATE_FORWARD && operation <= SULFUR_COORDINATE_METRIC &&
        (kind(system) != SULFUR_COORDINATE_CUSTOM || custom_operation(system->custom, operation) != NULL);
}

static bool finite_values(const double *values, size_t count)
{
    for (size_t i = 0U; i < count; ++i) {
        if (!isfinite(values[i])) {
            return false;
        }
    }
    return true;
}

static bool ellipsoid(const sulfur_coordinate_system *system)
{
    const double a = system->equatorial_radius, b = system->polar_radius;
    const double ratio = b / a;
    return isfinite(a) && isfinite(b) && a > 0.0 && b > 0.0 &&
        ratio >= sqrt(DBL_MIN) && ratio <= sqrt(DBL_MAX);
}

static sulfur_status validate(const sulfur_coordinate_system *system, const double *p, bool inverse)
{
    const size_t count = inverse ? sulfur_coordinate_embedding_dimensions(system) : sulfur_coordinate_dimensions(system);
    if (p == NULL || count == 0U || count > SIZE_MAX / sizeof(*p) || !finite_values(p, count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (kind(system) == SULFUR_COORDINATE_GEODETIC && !ellipsoid(system)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (inverse) {
        return SULFUR_STATUS_SUCCESS;
    }
    switch (kind(system)) {
        case SULFUR_COORDINATE_POLAR:
        case SULFUR_COORDINATE_CYLINDRICAL:
            if (p[0] < 0.0) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            break;
        case SULFUR_COORDINATE_SPHERICAL:
            if (p[0] < 0.0 || p[1] < 0.0 || p[1] > SULFUR_MATH_PI_F64) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            break;
        case SULFUR_COORDINATE_GEODETIC: {
            const double a = system->equatorial_radius, b = system->polar_radius, ratio = b / a;
            const double shortest_curvature_radius = ratio <= 1.0 ? b * ratio : a / ratio;
            if (fabs(p[0]) > .5 * SULFUR_MATH_PI_F64 || p[2] <= -shortest_curvature_radius) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            break;
        }
        case SULFUR_COORDINATE_CUSTOM:
            if (system->custom->validate != NULL) {
                return system->custom->validate(p, system->custom->user);
            }
            break;
        default: break;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_validate_f64(const sulfur_coordinate_system *system, const double *point)
{
    return validate(system, point, false);
}

sulfur_status sulfur_coordinate_period(const sulfur_coordinate_system *system, size_t component, double *out)
{
    if (out == NULL || component >= sulfur_coordinate_dimensions(system)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_coordinate_kind type = kind(system);
    double period = 0.0;
    if (type == SULFUR_COORDINATE_CUSTOM && system->custom->periods != NULL) {
        period = system->custom->periods[component];
    } else if (((type == SULFUR_COORDINATE_POLAR || type == SULFUR_COORDINATE_CYLINDRICAL ||
                 type == SULFUR_COORDINATE_GEODETIC) && component == 1U) ||
               (type == SULFUR_COORDINATE_SPHERICAL && component == 2U)) {
        period = 2.0 * SULFUR_MATH_PI_F64;
    }
    if (!isfinite(period) || period < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = period;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_is_singular(const sulfur_coordinate_system *system, const double *point, bool *singular)
{
    if (point == NULL || singular == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = validate(system, point, false);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    switch (kind(system)) {
        case SULFUR_COORDINATE_POLAR:
        case SULFUR_COORDINATE_CYLINDRICAL: *singular = point[0] == 0.0; break;
        case SULFUR_COORDINATE_SPHERICAL:
            *singular = point[0] == 0.0 || point[1] == 0.0 || point[1] == SULFUR_MATH_PI_F64; break;
        case SULFUR_COORDINATE_GEODETIC: *singular = fabs(point[0]) == .5 * SULFUR_MATH_PI_F64; break;
        case SULFUR_COORDINATE_CUSTOM:
            if (system->custom->singular == NULL) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            *singular = system->custom->singular(point, system->custom->user);
            break;
        default: *singular = false; break;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status geodetic(const sulfur_coordinate_system *system, sulfur_coordinate_operation op,
                              const double *p, double *out)
{
    const double a = system->equatorial_radius, b = system->polar_radius;
    const double ratio = b / a, e2 = (1.0 - ratio) * (1.0 + ratio);
    if (op == SULFUR_COORDINATE_INVERSE) {
        const double r = hypot(p[0], p[1]), z = fabs(p[2]);
        if (r == 0.0 && z == 0.0) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        double latitude = atan2(z, r);
        if (r > 0.0 && z > 0.0 && e2 != 0.0) {
            double low = 0.0, high = .5 * SULFUR_MATH_PI_F64;
            const double scale = fmax(fmax(a, b), fmax(r, z));
            const double u = r / scale, v = z / scale, eccentricity = (a / scale) * e2;
            for (unsigned i = 0U; i < 64U; ++i) {
                const double s = sin(latitude), c = cos(latitude);
                const double w = hypot(c, ratio * s), sc = s * c;
                const double residual = u * s - v * c - (eccentricity / w) * sc;
                if (residual == 0.0) {
                    break;
                }
                const double derivative = u * c + v * s - (eccentricity / w) *
                    (c * c - s * s + e2 * (sc / w) * (sc / w));
                const double candidate = latitude - residual / derivative;
                if (isfinite(candidate) && fabs(candidate - latitude) <= 2.0 * DBL_EPSILON) {
                    latitude = fmin(.5 * SULFUR_MATH_PI_F64, fmax(0.0, candidate));
                    break;
                }
                if (residual < 0.0) {
                    low = latitude;
                } else {
                    high = latitude;
                }
                latitude = candidate > low && candidate < high ? candidate : low + .5 * (high - low);
            }
        }
        const double s = sin(latitude), c = r == 0.0 ? 0.0 : cos(latitude);
        const double h = r * c + z * s - hypot(a * c, b * s);
        out[0] = copysign(latitude, p[2]);
        out[1] = r == 0.0 ? 0.0 : sulfur_math_wrap_angle_f64(atan2(p[1], p[0]));
        out[2] = h;
        return validate(system, out, false);
    }
    const double s = sin(p[0]), c = fabs(p[0]) == .5 * SULFUR_MATH_PI_F64 ? 0.0 : cos(p[0]);
    const double sl = sin(p[1]), cl = cos(p[1]);
    const double w = hypot(c, ratio * s), n = a / w, h = p[2];
    if (op == SULFUR_COORDINATE_FORWARD) {
        const double r = a * (c / w) + h * c;
        out[0] = r * cl;
        out[1] = r * sl;
        out[2] = b * ((ratio * s) / w) + h * s;
    } else {
        const double m = n * (ratio / w) * (ratio / w) + h;
        const double r = (n + h) * c;
        const double j[] = {-m * s * cl, -r * sl, c * cl,
                            -m * s * sl,  r * cl, c * sl,
                             m * c,       0.0,    s};
        memcpy(out, j, sizeof(j));
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status built_in(const sulfur_coordinate_system *system, sulfur_coordinate_operation op,
                              const double *p, double *out)
{
    const sulfur_coordinate_kind type = kind(system);
    const size_t n = sulfur_coordinate_dimensions(system);
    if (op == SULFUR_COORDINATE_NORMALIZE) {
        for (size_t i = 0U; i < n; ++i) {
            double period;
            sulfur_status status = sulfur_coordinate_period(system, i, &period);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            out[i] = period > 0.0 ? sulfur_math_wrap_angle_f64(p[i]) : p[i];
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (type == SULFUR_COORDINATE_GEODETIC) {
        return geodetic(system, op, p, out);
    }
    if (type == SULFUR_COORDINATE_CARTESIAN_2D || type == SULFUR_COORDINATE_CARTESIAN_3D) {
        if (op == SULFUR_COORDINATE_JACOBIAN) {
            memset(out, 0, n * n * sizeof(*out));
            for (size_t i = 0U; i < n; ++i) {
                out[i * n + i] = 1.0;
            }
        } else {
            memmove(out, p, n * sizeof(*out));
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (op == SULFUR_COORDINATE_INVERSE) {
        const double r = hypot(p[0], p[1]);
        const double theta = r == 0.0 ? 0.0 : sulfur_math_wrap_angle_f64(atan2(p[1], p[0]));
        out[0] = type == SULFUR_COORDINATE_SPHERICAL ? hypot(r, p[2]) : r;
        out[1] = type == SULFUR_COORDINATE_SPHERICAL ? (out[0] == 0.0 ? 0.0 : atan2(r, p[2])) : theta;
        if (n == 3U) {
            out[2] = type == SULFUR_COORDINATE_SPHERICAL ? theta : p[2];
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const double r = p[0];
    if (type == SULFUR_COORDINATE_SPHERICAL) {
        const double a = p[1], b = p[2];
        const double s = (a == 0.0 || a == SULFUR_MATH_PI_F64) ? 0.0 : sin(a);
        const double c = cos(a), cb = cos(b), sb = sin(b);
        if (op == SULFUR_COORDINATE_FORWARD) {
            out[0] = r * s * cb; out[1] = r * s * sb; out[2] = r * c;
        } else {
            const double j[] = {s * cb, r * c * cb, -r * s * sb,
                                s * sb, r * c * sb,  r * s * cb,
                                c,      -r * s,     0.0};
            memcpy(out, j, sizeof(j));
        }
    } else {
        const double c = cos(p[1]), s = sin(p[1]);
        if (op == SULFUR_COORDINATE_FORWARD) {
            out[0] = r * c; out[1] = r * s;
            if (n == 3U) {
                out[2] = p[2];
            }
        } else if (n == 3U) {
            const double j[] = {c, -r * s, 0.0, s, r * c, 0.0, 0.0, 0.0, 1.0};
            memcpy(out, j, sizeof(j));
        } else {
            const double j[] = {c, -r * s, s, r * c};
            memcpy(out, j, sizeof(j));
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_evaluate_f64(const sulfur_coordinate_system *system, sulfur_coordinate_operation op,
    const double *input, double *output)
{
    if (input == NULL || output == NULL || op < SULFUR_COORDINATE_FORWARD || op > SULFUR_COORDINATE_METRIC ||
        sulfur_coordinate_dimensions(system) == 0U || sulfur_coordinate_embedding_dimensions(system) == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_coordinate_supports(system, op)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t n = sulfur_coordinate_dimensions(system), m = sulfur_coordinate_embedding_dimensions(system);
    if (n > SIZE_MAX / sizeof(double) || m > SIZE_MAX / sizeof(double)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t rows = op == SULFUR_COORDINATE_FORWARD || op == SULFUR_COORDINATE_JACOBIAN ? m : n;
    const size_t cols = op == SULFUR_COORDINATE_METRIC ? n :
        op == SULFUR_COORDINATE_JACOBIAN ? n : op == SULFUR_COORDINATE_INVERSE_JACOBIAN ? m : 1U;
    if (rows > SIZE_MAX / sizeof(double) / cols) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = validate(system, input, op == SULFUR_COORDINATE_INVERSE);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const size_t input_size = (op == SULFUR_COORDINATE_INVERSE ? m : n) * sizeof(double);
    if (sulfur_math_ranges_overlap(input, input_size, output, rows * cols * sizeof(double))) {
        if (input != output) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        double temporary[3], *copy = temporary;
        if (input_size > sizeof(temporary)) {
            copy = malloc(input_size);
            if (copy == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        memcpy(copy, input, input_size);
        status = sulfur_coordinate_evaluate_f64(system, op, copy, output);
        if (copy != temporary) {
            free(copy);
        }
        return status;
    }
    if (kind(system) == SULFUR_COORDINATE_CUSTOM) {
        status = custom_operation(system->custom, op)(input, output, system->custom->user);
        if (status == SULFUR_STATUS_SUCCESS && (op == SULFUR_COORDINATE_INVERSE || op == SULFUR_COORDINATE_NORMALIZE)) {
            status = validate(system, output, false);
        }
    } else if (op == SULFUR_COORDINATE_INVERSE_JACOBIAN || op == SULFUR_COORDINATE_METRIC) {
        sulfur_mat3d j = {{0}};
        status = built_in(system, SULFUR_COORDINATE_JACOBIAN, input, j.m);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (op == SULFUR_COORDINATE_METRIC) {
            if (n == 3U) {
                const sulfur_mat3d metric = sulfur_mat3d_multiply(sulfur_mat3d_transpose(j), j);
                memcpy(output, metric.m, sizeof(metric.m));
            } else {
                const sulfur_mat2d k = {{j.m[0], j.m[1], j.m[2], j.m[3]}};
                const sulfur_mat2d metric = sulfur_mat2d_multiply(sulfur_mat2d_transpose(k), k);
                memcpy(output, metric.m, sizeof(metric.m));
            }
        } else {
            bool singular;
            status = sulfur_coordinate_is_singular(system, input, &singular);
            if (status != SULFUR_STATUS_SUCCESS || singular) {
                return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_RANGE : status;
            }
            if (n == 3U) {
                sulfur_mat3d exact;
                status = sulfur_mat3d_inverse(j, &exact);
                if (status == SULFUR_STATUS_SUCCESS) {
                    memcpy(output, exact.m, sizeof(exact.m));
                }
            } else {
                const sulfur_mat2d k = {{j.m[0], j.m[1], j.m[2], j.m[3]}};
                sulfur_mat2d exact;
                status = sulfur_mat2d_inverse(k, &exact);
                if (status == SULFUR_STATUS_SUCCESS) {
                    memcpy(output, exact.m, sizeof(exact.m));
                }
            }
        }
    } else {
        status = built_in(system, op, input, output);
    }
    return status == SULFUR_STATUS_SUCCESS && !finite_values(output, rows * cols) ? SULFUR_STATUS_INVALID_RANGE : status;
}

sulfur_status sulfur_coordinate_adm_to_polar_f64(const double xyz[3], double azimuth_elevation_distance[3])
{
    if (xyz == NULL || azimuth_elevation_distance == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t axis = 0U; axis < 3U; ++axis) {
        if (!isfinite(xyz[axis])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (fabs(xyz[axis]) > 1.0) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    const double x = fabs(xyz[0]);
    const double y = xyz[1];
    const double z = xyz[2];
    const double horizontal = fmax(x, fabs(y));
    double azimuth = 0.0;
    if (horizontal > 0.0) {
        double middle, half_angle, fraction;
        if (y >= x) {
            middle = 15.0;
            half_angle = 15.0;
            fraction = x / horizontal;
        } else if (-y >= x) {
            middle = 180.0;
            half_angle = 70.0;
            fraction = 0.5 * (1.0 - x / horizontal);
        } else {
            middle = 70.0;
            half_angle = 40.0;
            fraction = 0.5 * (1.0 - y / horizontal);
        }
        const double angle = sulfur_math_deg_to_rad_f64(90.0 * fraction);
        const double right = sin(angle);
        const double balance = right / (cos(angle) + right);
        azimuth = middle + sulfur_math_rad_to_deg_f64(atan((2.0 * balance - 1.0) *
            tan(sulfur_math_deg_to_rad_f64(half_angle))));
        if (xyz[0] > 0.0) {
            azimuth = -azimuth;
        }
    }
    const double tilted = sulfur_math_rad_to_deg_f64(atan2(fabs(z), horizontal));
    const double elevation = tilted <= 45.0 ? tilted * (30.0 / 45.0) :
        30.0 + (tilted - 45.0) * (60.0 / 45.0);
    azimuth_elevation_distance[0] = azimuth;
    azimuth_elevation_distance[1] = copysign(elevation, z);
    azimuth_elevation_distance[2] = fmax(horizontal, fabs(z));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_convert_bulk_f64(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output, size_t count)
{
    const size_t a = sulfur_coordinate_dimensions(from), b = sulfur_coordinate_dimensions(to);
    const size_t embedding = sulfur_coordinate_embedding_dimensions(from);
    if (a == 0U || b == 0U || input == NULL || output == NULL ||
        (input == output && a != b)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (embedding != sulfur_coordinate_embedding_dimensions(to)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (a > SIZE_MAX / sizeof(double) || b > SIZE_MAX / sizeof(double) || embedding > SIZE_MAX / sizeof(double) ||
        count > SIZE_MAX / sizeof(double) / a || count > SIZE_MAX / sizeof(double) / b) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (input != output && sulfur_math_ranges_overlap(input, count * a * sizeof(*input), output, count * b * sizeof(*output))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_coordinate_supports(from, SULFUR_COORDINATE_FORWARD) ||
        !sulfur_coordinate_supports(to, SULFUR_COORDINATE_INVERSE)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (kind(from) == kind(to) && (kind(from) == SULFUR_COORDINATE_CARTESIAN_3D ||
                                   kind(from) == SULFUR_COORDINATE_CARTESIAN_2D)) {
        if (!finite_values(input, a * count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        memmove(output, input, a * count * sizeof(*output));
        return SULFUR_STATUS_SUCCESS;
    }
    double temporary[3], *cartesian = temporary;
    if (embedding > 3U) {
        cartesian = malloc(embedding * sizeof(*cartesian));
        if (cartesian == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_coordinate_evaluate_f64(from, SULFUR_COORDINATE_FORWARD, input + i * a, cartesian);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_coordinate_evaluate_f64(to, SULFUR_COORDINATE_INVERSE, cartesian, output + i * b);
        }
    }
    if (cartesian != temporary) {
        free(cartesian);
    }
    return status;
}

sulfur_status sulfur_coordinate_axes_transform_f64(const int from[3], const int to[3],
    double scale, sulfur_mat4d *transform)
{
    if (from == NULL || to == NULL || transform == NULL || !isfinite(scale) || scale <= 0.) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d result = {.m[15] = 1.};
    unsigned used_from = 0, used_to = 0;
    for (unsigned i = 0; i < 3; ++i) {
        if (from[i] < -3 || from[i] > 3 || from[i] == 0 || to[i] < -3 || to[i] > 3 || to[i] == 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const unsigned column = (unsigned)(from[i] < 0 ? -from[i] : from[i]) - 1U;
        const unsigned row = (unsigned)(to[i] < 0 ? -to[i] : to[i]) - 1U;
        if ((used_from & (1U << column)) || (used_to & (1U << row))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        used_from |= 1U << column;
        used_to |= 1U << row;
        result.m[4U * row + column] = (from[i] < 0) == (to[i] < 0) ? scale : -scale;
    }
    *transform = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_convert_f64(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output)
{
    return sulfur_coordinate_convert_bulk_f64(from, to, input, output, 1U);
}

sulfur_status sulfur_coordinate_convert_bulk_f32(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const float *input, float *output, size_t count)
{
    const size_t a = sulfur_coordinate_dimensions(from), b = sulfur_coordinate_dimensions(to);
    if (a == 0U || b == 0U || input == NULL || output == NULL || (input == output && a != b)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_coordinate_embedding_dimensions(from) != sulfur_coordinate_embedding_dimensions(to) ||
        !sulfur_coordinate_supports(from, SULFUR_COORDINATE_FORWARD) ||
        !sulfur_coordinate_supports(to, SULFUR_COORDINATE_INVERSE)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (count > SIZE_MAX / sizeof(float) / a || count > SIZE_MAX / sizeof(float) / b ||
        b > SIZE_MAX / sizeof(double) || a > SIZE_MAX / sizeof(double) - b) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (input != output && sulfur_math_ranges_overlap(input, count * a * sizeof(*input), output, count * b * sizeof(*output))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double temporary[6], *buffer = temporary;
    if (a + b > 6U) {
        buffer = malloc((a + b) * sizeof(*buffer));
        if (buffer == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        for (size_t j = 0U; j < a; ++j) {
            buffer[j] = input[i * a + j];
            if (kind(from) == SULFUR_COORDINATE_SPHERICAL && j == 1U && input[i * a + j] == SULFUR_MATH_PI_F32) {
                buffer[j] = SULFUR_MATH_PI_F64;
            } else if (kind(from) == SULFUR_COORDINATE_GEODETIC && j == 0U &&
                       fabsf(input[i * a + j]) == .5f * SULFUR_MATH_PI_F32) {
                buffer[j] = copysign(.5 * SULFUR_MATH_PI_F64, buffer[j]);
            }
        }
        status = sulfur_coordinate_convert_f64(from, to, buffer, buffer + a);
        for (size_t j = 0U; j < b && status == SULFUR_STATUS_SUCCESS; ++j) {
            if (fabs(buffer[a + j]) > FLT_MAX) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else {
                output[i * b + j] = (float)buffer[a + j];
            }
        }
    }
    if (buffer != temporary) {
        free(buffer);
    }
    return status;
}

sulfur_status sulfur_coordinate_convert_f32(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const float *input, float *output)
{
    return sulfur_coordinate_convert_bulk_f32(from, to, input, output, 1U);
}

sulfur_status sulfur_coordinate_transform_vector_f64(sulfur_mat4d transform, sulfur_coordinate_quantity quantity,
    sulfur_vec3d vector, sulfur_vec3d *result)
{
    const double v[] = {vector.x, vector.y, vector.z};
    if (result == NULL || !finite_values(v, 3U) || !finite_values(transform.m, 16U) ||
        quantity < SULFUR_COORDINATE_DISPLACEMENT || quantity > SULFUR_COORDINATE_TORQUE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mat3d linear = {{transform.m[0], transform.m[1], transform.m[2], transform.m[4], transform.m[5],
        transform.m[6], transform.m[8], transform.m[9], transform.m[10]}};
    const double determinant = sulfur_mat3d_determinant(linear);
    sulfur_mat3d inverse;
    if (!isfinite(determinant) || determinant == 0. || sulfur_mat3d_inverse(linear, &inverse) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3d value;
    switch (quantity) {
    case SULFUR_COORDINATE_NORMAL:
        return sulfur_vec3d_normalize(sulfur_mat3d_mul_vec(sulfur_mat3d_transpose(inverse), vector), result);
    case SULFUR_COORDINATE_DIRECTION:
        return sulfur_vec3d_normalize(sulfur_mat3d_mul_vec(linear, vector), result);
    case SULFUR_COORDINATE_ANGULAR_VELOCITY:
    case SULFUR_COORDINATE_TORQUE: {
        /* Axial vectors follow the cofactor matrix, so a reflection reverses their sense. An angular
           velocity keeps its magnitude under a uniform change of length units; a torque, the product
           of a lever arm and a force, scales with both. */
        const double scale = quantity == SULFUR_COORDINATE_TORQUE ? 1. : cbrt(fabs(determinant));
        value = sulfur_mat3d_mul_vec(sulfur_mat3d_transpose(inverse), vector);
        value = sulfur_vec3d_scale(value, determinant / (scale * scale));
        break;
    }
    default:
        value = sulfur_mat3d_mul_vec(linear, vector);
        break;
    }
    const double values[] = {value.x, value.y, value.z};
    if (!finite_values(values, 3U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *result = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_vector_f64(const sulfur_coordinate_system *system, sulfur_vec3d point,
    sulfur_coordinate_quantity quantity, sulfur_vec3d native, sulfur_vec3d *cartesian)
{
    const double p[] = {point.x, point.y, point.z}, v[] = {native.x, native.y, native.z};
    if (cartesian == NULL || !finite_values(v, 3U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (quantity < SULFUR_COORDINATE_DISPLACEMENT || quantity > SULFUR_COORDINATE_FORCE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_coordinate_dimensions(system) != 3U || sulfur_coordinate_embedding_dimensions(system) != 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (quantity == SULFUR_COORDINATE_ACCELERATION || quantity == SULFUR_COORDINATE_FORCE) {
        if (kind(system) != SULFUR_COORDINATE_CARTESIAN_3D) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (!finite_values(p, 3U)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *cartesian = native;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat3d basis;
    sulfur_status status = sulfur_coordinate_evaluate_f64(system,
        quantity == SULFUR_COORDINATE_NORMAL ? SULFUR_COORDINATE_INVERSE_JACOBIAN : SULFUR_COORDINATE_JACOBIAN, p, basis.m);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3d result = sulfur_mat3d_mul_vec(
        quantity == SULFUR_COORDINATE_NORMAL ? sulfur_mat3d_transpose(basis) : basis, native);
    if (quantity == SULFUR_COORDINATE_NORMAL || quantity == SULFUR_COORDINATE_DIRECTION) {
        return sulfur_vec3d_normalize(result, cartesian);
    }
    const double values[] = {result.x, result.y, result.z};
    if (!finite_values(values, 3U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *cartesian = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_coordinate_measure_f64(const sulfur_coordinate_system *system, sulfur_vec3d point,
    unsigned dimension, const sulfur_vec3d *directions, double *measure)
{
    if (dimension == 0U || dimension > 3U || directions == NULL || measure == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_coordinate_dimensions(system) != 3U || sulfur_coordinate_embedding_dimensions(system) != 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_mat3d metric;
    const double p[] = {point.x, point.y, point.z};
    sulfur_status status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_METRIC, p, metric.m);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mat3d gram = sulfur_mat3d_identity();
    for (unsigned col = 0U; col < dimension; ++col) {
        const sulfur_vec3d v = sulfur_mat3d_mul_vec(metric, directions[col]);
        for (unsigned row = 0U; row < dimension; ++row) {
            gram.m[row * 3U + col] = sulfur_vec3d_dot(directions[row], v);
        }
    }
    const double squared = sulfur_mat3d_determinant(gram);
    if (!isfinite(squared) || squared < 0.0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *measure = sqrt(squared);
    return SULFUR_STATUS_SUCCESS;
}

static bool frame_acyclic(const sulfur_reference_frame *frame)
{
    const sulfur_reference_frame *fast = frame;
    while (fast != NULL && fast->parent != NULL) {
        frame = frame->parent;
        fast = fast->parent->parent;
        if (frame == fast) {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_reference_frame_information(const sulfur_reference_frame *frame, uint64_t *revision, bool *moving)
{
    if (revision == NULL || moving == NULL || !frame_acyclic(frame)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *revision = UINT64_C(1469598103934665603);
    *moving = false;
    for (; frame != NULL; frame = frame->parent) {
        *revision = (*revision ^ frame->revision) * UINT64_C(1099511628211);
        *moving |= frame->motion != NULL;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status frame_base(const sulfur_reference_frame *frame, sulfur_mat4d *base)
{
    if (!(frame->units > 0.0) || !isfinite(frame->units)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_coordinate_system *parent_system = frame->parent != NULL ? frame->parent->coordinates : NULL;
    const size_t dimensions = sulfur_coordinate_dimensions(parent_system);
    const size_t embedding = sulfur_coordinate_embedding_dimensions(parent_system);
    if (dimensions < 2U || dimensions > 3U || embedding < 2U || embedding > 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double origin[] = {frame->origin.x, frame->origin.y, frame->origin.z};
    double cart[3] = {0};
    sulfur_status status = sulfur_coordinate_evaluate_f64(parent_system, SULFUR_COORDINATE_FORWARD, origin, cart);
    sulfur_mat4d rotation;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_from_quat_f64(frame->orientation, &rotation);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *base = sulfur_mat4d_multiply(sulfur_transform_translation_f64((sulfur_vec3d){cart[0], cart[1], cart[2]}),
            sulfur_mat4d_multiply(rotation, sulfur_transform_scale_uniform_f64(frame->units)));
    }
    return status;
}

static sulfur_status frame_motion(const sulfur_reference_frame *frame, double time, sulfur_mat4d *matrix)
{
    if (frame->motion == NULL) {
        *matrix = sulfur_mat4d_identity();
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = frame->motion(time, matrix, frame->user);
    return status == SULFUR_STATUS_SUCCESS && !sulfur_transform_is_affine_f64(*matrix)
        ? SULFUR_STATUS_INVALID_ARGUMENT : status;
}

static sulfur_status resolve_frame_path(const sulfur_reference_frame *frame, const sulfur_reference_frame *ancestor,
    double time, sulfur_mat4d *world)
{
    sulfur_mat4d result = sulfur_mat4d_identity();
    for (; frame != ancestor; frame = frame->parent) {
        sulfur_mat4d base, motion;
        sulfur_status status = frame_base(frame, &base);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = frame_motion(frame, time, &motion);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        result = sulfur_mat4d_multiply(frame->motion != NULL ? sulfur_mat4d_multiply(base, motion) : base, result);
    }
    if (!sulfur_transform_is_affine_f64(result)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *world = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_reference_frame_resolve(const sulfur_reference_frame *frame, double time, sulfur_mat4d *world)
{
    if (world == NULL || !isfinite(time) || !frame_acyclic(frame)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return resolve_frame_path(frame, NULL, time, world);
}

static bool valid_derivative(sulfur_mat4d derivative)
{
    return finite_values(derivative.m, 12U) && derivative.m[12] == 0.0 && derivative.m[13] == 0.0 &&
        derivative.m[14] == 0.0 && derivative.m[15] == 0.0;
}

static sulfur_vec3d derivative_point(sulfur_mat4d derivative, sulfur_vec3d point)
{
    const sulfur_vec4d result = sulfur_mat4d_mul_vec(derivative, (sulfur_vec4d){point.x, point.y, point.z, 1.0});
    return (sulfur_vec3d){result.x, result.y, result.z};
}

sulfur_status sulfur_reference_frame_kinematics(const sulfur_reference_frame *frame, double time,
    const sulfur_spatial_kinematics *native, bool acceleration, sulfur_spatial_kinematics *world)
{
    if (native == NULL || world == NULL || !isfinite(time) || !frame_acyclic(frame)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_coordinate_system *coordinates = frame != NULL ? frame->coordinates : NULL;
    if (sulfur_coordinate_dimensions(coordinates) != 3U || sulfur_coordinate_embedding_dimensions(coordinates) != 3U ||
        (acceleration && kind(coordinates) != SULFUR_COORDINATE_CARTESIAN_3D)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double input[] = {native->position.x, native->position.y, native->position.z};
    double p[3];
    sulfur_spatial_kinematics state = {0};
    sulfur_status status = sulfur_coordinate_evaluate_f64(coordinates, SULFUR_COORDINATE_FORWARD, input, p);
    if (status == SULFUR_STATUS_SUCCESS) {
        state.position = (sulfur_vec3d){p[0], p[1], p[2]};
        status = sulfur_coordinate_vector_f64(coordinates, native->position, SULFUR_COORDINATE_VELOCITY,
            native->velocity, &state.velocity);
    }
    if (status == SULFUR_STATUS_SUCCESS && acceleration) {
        status = sulfur_coordinate_vector_f64(coordinates, native->position, SULFUR_COORDINATE_ACCELERATION,
            native->acceleration, &state.acceleration);
    }
    for (; frame != NULL && status == SULFUR_STATUS_SUCCESS; frame = frame->parent) {
        sulfur_mat4d base, motion, first = {{0}}, second = {{0}};
        status = frame_base(frame, &base);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = frame_motion(frame, time, &motion);
        }
        if (status == SULFUR_STATUS_SUCCESS && frame->motion != NULL) {
            if (frame->derivatives == NULL) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            status = frame->derivatives(time, &first, acceleration ? &second : NULL, frame->user);
            if (status == SULFUR_STATUS_SUCCESS && (!valid_derivative(first) || !valid_derivative(second))) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const sulfur_mat4d local = sulfur_mat4d_multiply(base, motion);
        if (acceleration) {
            const sulfur_vec3d moving = sulfur_vec3d_add(derivative_point(second, state.position),
                sulfur_vec3d_scale(sulfur_transform_direction_f64(first, state.velocity), 2.0));
            state.acceleration = sulfur_vec3d_add(sulfur_transform_direction_f64(local, state.acceleration),
                sulfur_transform_direction_f64(base, moving));
        }
        state.velocity = sulfur_vec3d_add(sulfur_transform_direction_f64(local, state.velocity),
            sulfur_transform_direction_f64(base, derivative_point(first, state.position)));
        status = sulfur_transform_point_f64(local, state.position, &state.position);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double values[] = {state.position.x, state.position.y, state.position.z, state.velocity.x,
            state.velocity.y, state.velocity.z, state.acceleration.x, state.acceleration.y, state.acceleration.z};
        if (!finite_values(values, sizeof(values) / sizeof(*values))) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *world = state;
    }
    return status;
}

sulfur_status sulfur_reference_frame_convert(const sulfur_reference_frame *from, const sulfur_reference_frame *to,
    double time, sulfur_vec3d point, sulfur_vec3d *result)
{
    const sulfur_coordinate_system *source = from != NULL ? from->coordinates : NULL;
    const sulfur_coordinate_system *target = to != NULL ? to->coordinates : NULL;
    if (result == NULL || !isfinite(time) || !frame_acyclic(from) || !frame_acyclic(to)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t source_dimensions = sulfur_coordinate_dimensions(source), target_dimensions = sulfur_coordinate_dimensions(target);
    const size_t source_embedding = sulfur_coordinate_embedding_dimensions(source);
    const size_t target_embedding = sulfur_coordinate_embedding_dimensions(target);
    if (source_dimensions < 2U || source_dimensions > 3U || target_dimensions < 2U || target_dimensions > 3U ||
        source_embedding < 2U || source_embedding > 3U || target_embedding < 2U || target_embedding > 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t source_depth = 0U, target_depth = 0U;
    for (const sulfur_reference_frame *frame = from; frame != NULL; frame = frame->parent) {
        ++source_depth;
    }
    for (const sulfur_reference_frame *frame = to; frame != NULL; frame = frame->parent) {
        ++target_depth;
    }
    const sulfur_reference_frame *left = from, *right = to;
    for (; source_depth > target_depth; --source_depth) {
        left = left->parent;
    }
    for (; target_depth > source_depth; --target_depth) {
        right = right->parent;
    }
    while (left != right) {
        left = left->parent;
        right = right->parent;
    }
    sulfur_mat4d a, b, inverse;
    sulfur_status status = resolve_frame_path(from, left, time, &a);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = resolve_frame_path(to, left, time, &b);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(b, &inverse);
    }
    const double source_point[] = {point.x, point.y, point.z};
    double cart[3] = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_coordinate_evaluate_f64(source, SULFUR_COORDINATE_FORWARD, source_point, cart);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_point_f64(sulfur_mat4d_multiply(inverse, a), (sulfur_vec3d){cart[0], cart[1], cart[2]}, &point);
    }
    const double p[] = {point.x, point.y, point.z};
    if (status == SULFUR_STATUS_SUCCESS) {
        if (target_embedding == 2U && fabs(p[2]) > 32.0 * DBL_EPSILON * fmax(1.0, fmax(fabs(p[0]), fabs(p[1])))) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        cart[2] = 0.0;
        status = sulfur_coordinate_evaluate_f64(target, SULFUR_COORDINATE_INVERSE, p, cart);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = (sulfur_vec3d){cart[0], cart[1], cart[2]};
    }
    return status;
}
