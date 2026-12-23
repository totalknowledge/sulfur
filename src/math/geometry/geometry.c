#include <sulfur/math/geometry.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

sulfur_vec3d sulfur_sample_shape_f64(sulfur_sample_shape shape, sulfur_vec3d dimensions, sulfur_vec3d uniform)
{
    switch (shape) {
        case SULFUR_SAMPLE_POINT:
            return (sulfur_vec3d){0};
        case SULFUR_SAMPLE_LINE:
            return (sulfur_vec3d){(uniform.x - .5) * dimensions.x, 0, 0};
        case SULFUR_SAMPLE_BOX:
            return sulfur_vec3d_multiply(sulfur_vec3d_sub(uniform, (sulfur_vec3d){.5,.5,.5}), dimensions);
        case SULFUR_SAMPLE_SPHERE:
            return sulfur_vec3d_scale(sulfur_sample_solid_angle_f64((sulfur_vec3d){0,1,0}, -1,
                (sulfur_vec2d){uniform.x,uniform.y}), dimensions.x * cbrt(uniform.z));
        case SULFUR_SAMPLE_CONE:
        case SULFUR_SAMPLE_DISC: {
            const double axial = shape == SULFUR_SAMPLE_CONE ? cbrt(uniform.z) : 1;
            const double radius = dimensions.x * axial * sqrt(uniform.x);
            const double angle = 2 * SULFUR_MATH_PI_F64 * uniform.y;
            return (sulfur_vec3d){radius * cos(angle), shape == SULFUR_SAMPLE_CONE ? axial * dimensions.y : 0,
                radius * sin(angle)};
        }
    }
    return (sulfur_vec3d){0};
}

sulfur_vec3d sulfur_sample_solid_angle_f64(sulfur_vec3d unit_axis, double cosine_spread, sulfur_vec2d uniform)
{
    if (cosine_spread == 1) {
        return unit_axis;
    }
    const sulfur_vec3d reference = fabs(unit_axis.y) < .9 ? (sulfur_vec3d){0,1,0} : (sulfur_vec3d){1,0,0};
    sulfur_vec3d tangent;
    if (sulfur_vec3d_normalize(sulfur_vec3d_cross(reference, unit_axis), &tangent) != SULFUR_STATUS_SUCCESS) {
        return unit_axis;
    }
    const sulfur_vec3d bitangent = sulfur_vec3d_cross(unit_axis, tangent);
    const double cosine = sulfur_math_lerp_f64(cosine_spread, 1, uniform.x);
    const double sine = sqrt(fmax(0, 1 - cosine * cosine));
    const double angle = 2 * SULFUR_MATH_PI_F64 * uniform.y;
    return sulfur_vec3d_add(sulfur_vec3d_scale(unit_axis, cosine),
        sulfur_vec3d_add(sulfur_vec3d_scale(tangent, sine * cos(angle)), sulfur_vec3d_scale(bitangent, sine * sin(angle))));
}

sulfur_vec3d sulfur_sample_planar_angle_f64(sulfur_vec3d axis, double spread, double uniform)
{
    const double base = axis.x == 0 && axis.y == 0 ? 0 : atan2(axis.y, axis.x);
    const double angle = base + (2 * uniform - 1) * spread;
    return (sulfur_vec3d){cos(angle), sin(angle), 0};
}

static bool valid_vec2d(sulfur_vec2d v)
{
    return isfinite(v.x) && isfinite(v.y);
}

static sulfur_vec2d map_point_2x3(const double m[6], sulfur_vec2d p)
{
    if (m == NULL) {
        return p;
    }
    return (sulfur_vec2d){
        .x = m[0] * p.x + m[2] * p.y + m[4],
        .y = m[1] * p.x + m[3] * p.y + m[5],
    };
}

static sulfur_status push_vec2d(sulfur_vec2d **points, size_t *count,
                                size_t *capacity, size_t max_points,
                                sulfur_vec2d value)
{
    if (!valid_vec2d(value) || *count >= max_points) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (*count == *capacity) {
        size_t next = *capacity == 0U ? 32U : *capacity * 2U;
        if (next < *capacity || next > max_points) {
            next = max_points;
        }
        if (next <= *count || next > SIZE_MAX / sizeof(**points)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_vec2d *grown = realloc(*points, next * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *points = grown;
        *capacity = next;
    }
    (*points)[(*count)++] = value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_arc_to_cubics_f64(sulfur_vec2d start, double rx, double ry,
                                       double x_axis_rotation_deg,
                                       bool large_arc, bool sweep,
                                       sulfur_vec2d end,
                                       sulfur_vec2d cubics_out[12],
                                       size_t *segment_count_out)
{
    if (cubics_out == NULL || segment_count_out == NULL ||
        !valid_vec2d(start) || !valid_vec2d(end) ||
        !isfinite(rx) || !isfinite(ry) || !isfinite(x_axis_rotation_deg)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *segment_count_out = 0U;
    double dx_total = end.x - start.x;
    double dy_total = end.y - start.y;
    if (hypot(dx_total, dy_total) <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }
    rx = fabs(rx);
    ry = fabs(ry);
    if (rx <= 1e-12 || ry <= 1e-12) {
        cubics_out[0] = (sulfur_vec2d){start.x + dx_total / 3.0,
                                       start.y + dy_total / 3.0};
        cubics_out[1] = (sulfur_vec2d){start.x + dx_total * (2.0 / 3.0),
                                       start.y + dy_total * (2.0 / 3.0)};
        cubics_out[2] = end;
        *segment_count_out = 1U;
        return SULFUR_STATUS_SUCCESS;
    }

    double phi = fmod(x_axis_rotation_deg, 360.0) * (SULFUR_MATH_PI_F64 / 180.0);
    double cos_phi = cos(phi);
    double sin_phi = sin(phi);
    double dx2 = (start.x - end.x) * 0.5;
    double dy2 = (start.y - end.y) * 0.5;
    double x1p = cos_phi * dx2 + sin_phi * dy2;
    double y1p = -sin_phi * dx2 + cos_phi * dy2;

    double rx2 = rx * rx;
    double ry2 = ry * ry;
    double x1p2 = x1p * x1p;
    double y1p2 = y1p * y1p;
    double lambda = x1p2 / rx2 + y1p2 / ry2;
    if (lambda > 1.0) {
        double scale = sqrt(lambda);
        rx *= scale;
        ry *= scale;
        rx2 = rx * rx;
        ry2 = ry * ry;
    }

    double num = rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2;
    double den = rx2 * y1p2 + ry2 * x1p2;
    double rad = (den > 0.0 && num > 0.0) ? sqrt(num / den) : 0.0;
    if (large_arc == sweep) {
        rad = -rad;
    }
    double cxp = rad * (rx * y1p / ry);
    double cyp = rad * (-ry * x1p / rx);
    double cx = cos_phi * cxp - sin_phi * cyp + (start.x + end.x) * 0.5;
    double cy = sin_phi * cxp + cos_phi * cyp + (start.y + end.y) * 0.5;

    double ux = (x1p - cxp) / rx;
    double uy = (y1p - cyp) / ry;
    double vx = (-x1p - cxp) / rx;
    double vy = (-y1p - cyp) / ry;
    double theta1 = atan2(uy, ux);
    double dtheta = atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    if (!sweep && dtheta > 0.0) {
        dtheta -= 2.0 * SULFUR_MATH_PI_F64;
    } else if (sweep && dtheta < 0.0) {
        dtheta += 2.0 * SULFUR_MATH_PI_F64;
    }
    if (fabs(dtheta) <= 1e-12) {
        cubics_out[0] = (sulfur_vec2d){start.x + dx_total / 3.0,
                                       start.y + dy_total / 3.0};
        cubics_out[1] = (sulfur_vec2d){start.x + dx_total * (2.0 / 3.0),
                                       start.y + dy_total * (2.0 / 3.0)};
        cubics_out[2] = end;
        *segment_count_out = 1U;
        return SULFUR_STATUS_SUCCESS;
    }

    size_t segments = (size_t)ceil(fabs(dtheta) / (SULFUR_MATH_PI_F64 * 0.5));
    if (segments < 1U) {
        segments = 1U;
    } else if (segments > 4U) {
        segments = 4U;
    }
    double step = dtheta / (double)segments;
    double alpha = (4.0 / 3.0) * tan(step * 0.25);

    for (size_t i = 0U; i < segments; ++i) {
        double a1 = theta1 + (double)i * step;
        double a2 = theta1 + (double)(i + 1U) * step;
        double c1_u = cos(a1) - alpha * sin(a1);
        double s1_u = sin(a1) + alpha * cos(a1);
        double c2_u = cos(a2) + alpha * sin(a2);
        double s2_u = sin(a2) - alpha * cos(a2);
        double ce_u = cos(a2);
        double se_u = sin(a2);

        cubics_out[i * 3U] = (sulfur_vec2d){
            .x = cx + cos_phi * (rx * c1_u) - sin_phi * (ry * s1_u),
            .y = cy + sin_phi * (rx * c1_u) + cos_phi * (ry * s1_u),
        };
        cubics_out[i * 3U + 1U] = (sulfur_vec2d){
            .x = cx + cos_phi * (rx * c2_u) - sin_phi * (ry * s2_u),
            .y = cy + sin_phi * (rx * c2_u) + cos_phi * (ry * s2_u),
        };
        cubics_out[i * 3U + 2U] = (i + 1U == segments) ? end : (sulfur_vec2d){
            .x = cx + cos_phi * (rx * ce_u) - sin_phi * (ry * se_u),
            .y = cy + sin_phi * (rx * ce_u) + cos_phi * (ry * se_u),
        };
    }
    *segment_count_out = segments;
    return SULFUR_STATUS_SUCCESS;
}

static void expand_scalar_quad(double p0, double p1, double p2,
                               double *lo, double *hi)
{
    *lo = fmin(p0, p2);
    *hi = fmax(p0, p2);
    double denom = p0 - 2.0 * p1 + p2;
    if (fabs(denom) > 1e-12) {
        double t = (p0 - p1) / denom;
        if (t > 0.0 && t < 1.0) {
            double u = 1.0 - t;
            double v = u * u * p0 + 2.0 * u * t * p1 + t * t * p2;
            *lo = fmin(*lo, v);
            *hi = fmax(*hi, v);
        }
    }
}

void sulfur_bezier_quadratic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                        sulfur_vec2d p2, sulfur_vec2d *min_out,
                                        sulfur_vec2d *max_out)
{
    if (min_out == NULL || max_out == NULL) {
        return;
    }
    expand_scalar_quad(p0.x, p1.x, p2.x, &min_out->x, &max_out->x);
    expand_scalar_quad(p0.y, p1.y, p2.y, &min_out->y, &max_out->y);
}

static void expand_scalar_cubic_t(double p0, double p1, double p2, double p3,
                                  double t, double *lo, double *hi)
{
    if (t > 0.0 && t < 1.0) {
        double u = 1.0 - t;
        double v = u * u * u * p0 + 3.0 * u * u * t * p1 +
                   3.0 * u * t * t * p2 + t * t * t * p3;
        *lo = fmin(*lo, v);
        *hi = fmax(*hi, v);
    }
}

static void expand_scalar_cubic(double p0, double p1, double p2, double p3,
                                double *lo, double *hi)
{
    *lo = fmin(p0, p3);
    *hi = fmax(p0, p3);
    double a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
    double b = 2.0 * (p0 - 2.0 * p1 + p2);
    double c = p1 - p0;
    if (fabs(a) <= 1e-12) {
        if (fabs(b) > 1e-12) {
            expand_scalar_cubic_t(p0, p1, p2, p3, -c / b, lo, hi);
        }
        return;
    }
    double disc = b * b - 4.0 * a * c;
    if (disc >= 0.0) {
        double root = sqrt(disc);
        expand_scalar_cubic_t(p0, p1, p2, p3, (-b - root) / (2.0 * a), lo, hi);
        expand_scalar_cubic_t(p0, p1, p2, p3, (-b + root) / (2.0 * a), lo, hi);
    }
}

void sulfur_bezier_cubic_bounds_f64(sulfur_vec2d p0, sulfur_vec2d p1,
                                    sulfur_vec2d p2, sulfur_vec2d p3,
                                    sulfur_vec2d *min_out,
                                    sulfur_vec2d *max_out)
{
    if (min_out == NULL || max_out == NULL) {
        return;
    }
    expand_scalar_cubic(p0.x, p1.x, p2.x, p3.x, &min_out->x, &max_out->x);
    expand_scalar_cubic(p0.y, p1.y, p2.y, p3.y, &min_out->y, &max_out->y);
}

static sulfur_status flatten_quad_rec(sulfur_vec2d p0, sulfur_vec2d p1,
                                      sulfur_vec2d p2, const double m[6],
                                      double tol_sq, unsigned depth,
                                      sulfur_vec2d **points, size_t *count,
                                      size_t *capacity, size_t max_points)
{
    sulfur_vec2d q0 = map_point_2x3(m, p0);
    sulfur_vec2d q1 = map_point_2x3(m, p1);
    sulfur_vec2d q2 = map_point_2x3(m, p2);
    double dx = q1.x - 0.5 * (q0.x + q2.x);
    double dy = q1.y - 0.5 * (q0.y + q2.y);
    if (depth >= 16U || 0.25 * (dx * dx + dy * dy) <= tol_sq) {
        return push_vec2d(points, count, capacity, max_points, p2);
    }
    sulfur_vec2d p01 = {(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5};
    sulfur_vec2d p12 = {(p1.x + p2.x) * 0.5, (p1.y + p2.y) * 0.5};
    sulfur_vec2d mid = {(p01.x + p12.x) * 0.5, (p01.y + p12.y) * 0.5};
    sulfur_status status = flatten_quad_rec(p0, p01, mid, m, tol_sq,
        depth + 1U, points, count, capacity, max_points);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return flatten_quad_rec(mid, p12, p2, m, tol_sq, depth + 1U, points, count,
                            capacity, max_points);
}

sulfur_status sulfur_bezier_quadratic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points)
{
    if (points == NULL || count == NULL || capacity == NULL ||
        !valid_vec2d(p0) || !valid_vec2d(p1) || !valid_vec2d(p2) ||
        !isfinite(tolerance) || tolerance <= 0.0 || max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return flatten_quad_rec(p0, p1, p2, transform_2x3, tolerance * tolerance,
                            0U, points, count, capacity, max_points);
}

static sulfur_status flatten_cubic_rec(sulfur_vec2d p0, sulfur_vec2d p1,
                                       sulfur_vec2d p2, sulfur_vec2d p3,
                                       const double m[6], double tol_sq,
                                       unsigned depth, sulfur_vec2d **points,
                                       size_t *count, size_t *capacity,
                                       size_t max_points)
{
    sulfur_vec2d q0 = map_point_2x3(m, p0);
    sulfur_vec2d q1 = map_point_2x3(m, p1);
    sulfur_vec2d q2 = map_point_2x3(m, p2);
    sulfur_vec2d q3 = map_point_2x3(m, p3);
    double ux = 3.0 * q1.x - 2.0 * q0.x - q3.x;
    double uy = 3.0 * q1.y - 2.0 * q0.y - q3.y;
    double vx = 3.0 * q2.x - q0.x - 2.0 * q3.x;
    double vy = 3.0 * q2.y - q0.y - 2.0 * q3.y;
    double max_x = fmax(ux * ux, vx * vx);
    double max_y = fmax(uy * uy, vy * vy);
    if (depth >= 16U || (max_x + max_y) <= 16.0 * tol_sq) {
        return push_vec2d(points, count, capacity, max_points, p3);
    }
    sulfur_vec2d p01 = {(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5};
    sulfur_vec2d p12 = {(p1.x + p2.x) * 0.5, (p1.y + p2.y) * 0.5};
    sulfur_vec2d p23 = {(p2.x + p3.x) * 0.5, (p2.y + p3.y) * 0.5};
    sulfur_vec2d p012 = {(p01.x + p12.x) * 0.5, (p01.y + p12.y) * 0.5};
    sulfur_vec2d p123 = {(p12.x + p23.x) * 0.5, (p12.y + p23.y) * 0.5};
    sulfur_vec2d mid = {(p012.x + p123.x) * 0.5, (p012.y + p123.y) * 0.5};
    sulfur_status status = flatten_cubic_rec(p0, p01, p012, mid, m, tol_sq,
        depth + 1U, points, count, capacity, max_points);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return flatten_cubic_rec(mid, p123, p23, p3, m, tol_sq, depth + 1U,
                             points, count, capacity, max_points);
}

sulfur_status sulfur_bezier_cubic_flatten_f64(
    sulfur_vec2d p0, sulfur_vec2d p1, sulfur_vec2d p2, sulfur_vec2d p3,
    const double transform_2x3[6], double tolerance,
    sulfur_vec2d **points, size_t *count, size_t *capacity, size_t max_points)
{
    if (points == NULL || count == NULL || capacity == NULL ||
        !valid_vec2d(p0) || !valid_vec2d(p1) || !valid_vec2d(p2) ||
        !valid_vec2d(p3) || !isfinite(tolerance) || tolerance <= 0.0 ||
        max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return flatten_cubic_rec(p0, p1, p2, p3, transform_2x3,
                             tolerance * tolerance, 0U, points, count,
                             capacity, max_points);
}

sulfur_status sulfur_contour_append_planar_f64(sulfur_contour_f64 *contour, const sulfur_vec3d *points,
    size_t count, size_t max_points, double tolerance)
{
    if (contour == NULL || points == NULL || count < 2 || contour->closed ||
        (contour->count != 0 && contour->points == NULL) || !(tolerance >= 0 && isfinite(tolerance))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool join = contour->count != 0;
    if (join) {
        const sulfur_vec2d last = contour->points[contour->count-1];
        if (!sulfur_polyline_points_match_f64((sulfur_vec3d){last.x,last.y,0},points[0],tolerance)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (max_points > SIZE_MAX/sizeof(*contour->points)) max_points = SIZE_MAX/sizeof(*contour->points);
    if (contour->count > max_points || count-join > max_points-contour->count) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_vec2d *joined = realloc(contour->points,(contour->count+count-join)*sizeof(*joined));
    if (joined == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    contour->points = joined;
    for (size_t i = join; i < count; ++i) {
        contour->points[contour->count++] = (sulfur_vec2d){points[i].x,points[i].y};
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_contour_close_f64(sulfur_contour_f64 *contour, double tolerance)
{
    if (contour == NULL || contour->points == NULL || !(tolerance >= 0 && isfinite(tolerance))) return false;
    if (contour->closed) return contour->count >= 3;
    if (contour->count < 4) return false;
    const sulfur_vec2d first = contour->points[0], last = contour->points[contour->count-1];
    contour->closed = sulfur_polyline_points_match_f64((sulfur_vec3d){first.x,first.y,0},
        (sulfur_vec3d){last.x,last.y,0},tolerance);
    if (contour->closed) --contour->count;
    return contour->closed;
}

void sulfur_contours_free_f64(sulfur_contour_f64 *contours, size_t count)
{
    if (contours == NULL) {
        return;
    }
    for (size_t i = 0U; i < count; ++i) {
        free(contours[i].points);
    }
    free(contours);
}

bool sulfur_point_in_contours_f64(sulfur_vec2d point,
                                  const sulfur_contour_f64 *contours,
                                  size_t contour_count, bool even_odd)
{
    if (contours == NULL || !valid_vec2d(point)) {
        return false;
    }
    int winding = 0;
    for (size_t c = 0U; c < contour_count; ++c) {
        const sulfur_contour_f64 *contour = &contours[c];
        if (contour->points == NULL || contour->count < 3U) {
            continue;
        }
        for (size_t i = 0U; i < contour->count; ++i) {
            sulfur_vec2d a = contour->points[i];
            sulfur_vec2d b = contour->points[(i + 1U) % contour->count];
            if ((a.y <= point.y && b.y > point.y) ||
                (b.y <= point.y && a.y > point.y)) {
                double crossing = a.x + (point.y - a.y) * (b.x - a.x) / (b.y - a.y);
                if (point.x < crossing) {
                    winding += b.y > a.y ? 1 : -1;
                }
            }
        }
    }
    return even_odd ? ((winding & 1) != 0) : (winding != 0);
}

typedef struct stroke_builder {
    sulfur_contour_f64 *contours;
    size_t count;
    size_t capacity;
    size_t total_points;
    size_t max_points;
} stroke_builder;

static double contour_signed_area(const sulfur_vec2d *pts, size_t n)
{
    double area = 0.0;
    for (size_t i = 0U; i < n; ++i) {
        sulfur_vec2d a = pts[i];
        sulfur_vec2d b = pts[(i + 1U) % n];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5;
}

static sulfur_status builder_add_ccw(stroke_builder *b, const sulfur_vec2d *pts,
                                     size_t n)
{
    if (n < 3U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (b->total_points > b->max_points || n > b->max_points - b->total_points) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double area = contour_signed_area(pts, n);
    if (fabs(area) <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (b->count == b->capacity) {
        size_t next = b->capacity == 0U ? 16U : b->capacity * 2U;
        if (next < b->capacity || next > SIZE_MAX / sizeof(*b->contours)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_contour_f64 *grown = realloc(b->contours,
                                            next * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        b->contours = grown;
        b->capacity = next;
    }
    sulfur_vec2d *copy = malloc(n * sizeof(*copy));
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (area > 0.0) {
        memcpy(copy, pts, n * sizeof(*copy));
    } else {
        for (size_t i = 0U; i < n; ++i) {
            copy[i] = pts[n - 1U - i];
        }
    }
    b->contours[b->count++] = (sulfur_contour_f64){
        .points = copy, .count = n, .closed = true,
    };
    b->total_points += n;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_round_fan(stroke_builder *b, sulfur_vec2d center,
                                    double radius, double a0, double a1,
                                    double tol)
{
    double span = fabs(a1 - a0);
    if (span <= 1e-6 || radius <= 1e-9) {
        return SULFUR_STATUS_SUCCESS;
    }
    double ratio = fmax(-1.0, fmin(1.0, 1.0 - tol / radius));
    double step_max = fmax(0.05, 2.0 * acos(ratio));
    size_t steps = (size_t)ceil(span / step_max);
    if (steps < 2U) {
        steps = 2U;
    } else if (steps > 128U) {
        steps = 128U;
    }
    sulfur_vec2d fan[131];
    fan[0] = center;
    for (size_t i = 0U; i <= steps; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)steps);
        fan[i + 1U] = (sulfur_vec2d){
            center.x + cos(a) * radius,
            center.y + sin(a) * radius,
        };
    }
    return builder_add_ccw(b, fan, steps + 2U);
}

static sulfur_status emit_cap(stroke_builder *b, sulfur_vec2d p,
                              sulfur_vec2d dir, double hw, sulfur_line_cap cap,
                              double tol)
{
    sulfur_vec2d n = {-dir.y * hw, dir.x * hw};
    if (cap == SULFUR_LINE_CAP_SQUARE) {
        sulfur_vec2d ext = {dir.x * hw, dir.y * hw};
        sulfur_vec2d quad[4] = {
            {p.x - n.x, p.y - n.y},
            {p.x + ext.x - n.x, p.y + ext.y - n.y},
            {p.x + ext.x + n.x, p.y + ext.y + n.y},
            {p.x + n.x, p.y + n.y},
        };
        return builder_add_ccw(b, quad, 4U);
    }
    if (cap == SULFUR_LINE_CAP_ROUND) {
        double a0 = atan2(-n.y, -n.x);
        return emit_round_fan(b, p, hw, a0, a0 + SULFUR_MATH_PI_F64, tol);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status emit_degenerate_cap(stroke_builder *b, sulfur_vec2d p,
                                         sulfur_vec2d dir, double hw,
                                         sulfur_line_cap cap, double tol)
{
    if (cap == SULFUR_LINE_CAP_BUTT) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (cap == SULFUR_LINE_CAP_ROUND) {
        return emit_round_fan(b, p, hw, 0.0, 2.0 * SULFUR_MATH_PI_F64, tol);
    }
    sulfur_vec2d n = {-dir.y * hw, dir.x * hw};
    sulfur_vec2d t = {dir.x * hw, dir.y * hw};
    sulfur_vec2d quad[4] = {
        {p.x - t.x - n.x, p.y - t.y - n.y},
        {p.x + t.x - n.x, p.y + t.y - n.y},
        {p.x + t.x + n.x, p.y + t.y + n.y},
        {p.x - t.x + n.x, p.y - t.y + n.y},
    };
    return builder_add_ccw(b, quad, 4U);
}

static sulfur_status emit_join(stroke_builder *b, sulfur_vec2d p,
                               sulfur_vec2d d0, sulfur_vec2d d1, double hw,
                               sulfur_line_join join, double miter_limit,
                               double tol)
{
    double cross = d0.x * d1.y - d0.y * d1.x;
    double dot = d0.x * d1.x + d0.y * d1.y;
    if (fabs(cross) <= 1e-9 && dot > 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec2d n0 = cross > 0.0
        ? (sulfur_vec2d){d0.y, -d0.x} : (sulfur_vec2d){-d0.y, d0.x};
    sulfur_vec2d n1 = cross > 0.0
        ? (sulfur_vec2d){d1.y, -d1.x} : (sulfur_vec2d){-d1.y, d1.x};
    if (fabs(cross) <= 1e-9 && dot < 0.0) {
        n0 = (sulfur_vec2d){-d0.y, d0.x};
        n1 = (sulfur_vec2d){-d1.y, d1.x};
    }
    sulfur_vec2d o0 = {p.x + n0.x * hw, p.y + n0.y * hw};
    sulfur_vec2d o1 = {p.x + n1.x * hw, p.y + n1.y * hw};

    if (join == SULFUR_LINE_JOIN_ROUND) {
        double a0 = atan2(n0.y, n0.x);
        double a1 = atan2(n1.y, n1.x);
        double diff = a1 - a0;
        while (diff <= -SULFUR_MATH_PI_F64) {
            diff += 2.0 * SULFUR_MATH_PI_F64;
        }
        while (diff > SULFUR_MATH_PI_F64) {
            diff -= 2.0 * SULFUR_MATH_PI_F64;
        }
        if (fabs(cross) <= 1e-9 && dot < 0.0) {
            diff = SULFUR_MATH_PI_F64;
        }
        return emit_round_fan(b, p, hw, a0, a0 + diff, tol);
    }

    if (join == SULFUR_LINE_JOIN_MITER) {
        double denom = 1.0 + (n0.x * n1.x + n0.y * n1.y);
        if (denom > 1e-9) {
            double miter_ratio_sq = 2.0 / denom;
            if (miter_ratio_sq <= miter_limit * miter_limit) {
                sulfur_vec2d m = {
                    p.x + (n0.x + n1.x) * (hw / denom),
                    p.y + (n0.y + n1.y) * (hw / denom),
                };
                sulfur_vec2d quad[4] = {p, o0, m, o1};
                return builder_add_ccw(b, quad, 4U);
            }
        }
    }

    sulfur_vec2d tri[3] = {p, o0, o1};
    return builder_add_ccw(b, tri, 3U);
}

static sulfur_status expand_subpath(stroke_builder *b, const sulfur_vec2d *pts,
                                    size_t count, bool closed,
                                    sulfur_vec2d fallback_dir,
                                    const sulfur_stroke_style_f64 *style,
                                    double hw, double tol)
{
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec2d *clean = malloc((count + 1U) * sizeof(*clean));
    if (clean == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t n = 0U;
    for (size_t i = 0U; i < count; ++i) {
        if (n == 0U || hypot(pts[i].x - clean[n - 1U].x,
                             pts[i].y - clean[n - 1U].y) > 1e-9) {
            clean[n++] = pts[i];
        }
    }
    if (closed && n > 1U &&
        hypot(clean[n - 1U].x - clean[0].x, clean[n - 1U].y - clean[0].y) <= 1e-9) {
        --n;
    }
    if (n <= 1U) {
        sulfur_vec2d p = clean[0];
        free(clean);
        return emit_degenerate_cap(b, p, fallback_dir, hw, style->cap, tol);
    }

    size_t seg_count = closed ? n : (n - 1U);
    sulfur_vec2d *dirs = malloc(seg_count * sizeof(*dirs));
    if (dirs == NULL) {
        free(clean);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0U; i < seg_count; ++i) {
        sulfur_vec2d a = clean[i];
        sulfur_vec2d c = clean[(i + 1U) % n];
        double len = hypot(c.x - a.x, c.y - a.y);
        dirs[i] = len > 1e-12
            ? (sulfur_vec2d){(c.x - a.x) / len, (c.y - a.y) / len}
            : (sulfur_vec2d){1.0, 0.0};
    }

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < seg_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_vec2d a = clean[i];
        sulfur_vec2d c = clean[(i + 1U) % n];
        sulfur_vec2d nx = {-dirs[i].y * hw, dirs[i].x * hw};
        sulfur_vec2d quad[4] = {
            {a.x - nx.x, a.y - nx.y},
            {c.x - nx.x, c.y - nx.y},
            {c.x + nx.x, c.y + nx.y},
            {a.x + nx.x, a.y + nx.y},
        };
        status = builder_add_ccw(b, quad, 4U);
    }
    for (size_t i = 1U; i < n - 1U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = emit_join(b, clean[i], dirs[i - 1U], dirs[i], hw,
                           style->join, style->miter_limit, tol);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (closed) {
            status = emit_join(b, clean[n - 1U], dirs[n - 2U], dirs[n - 1U],
                               hw, style->join, style->miter_limit, tol);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = emit_join(b, clean[0], dirs[n - 1U], dirs[0], hw,
                                   style->join, style->miter_limit, tol);
            }
        } else {
            sulfur_vec2d start_dir = {-dirs[0].x, -dirs[0].y};
            status = emit_cap(b, clean[0], start_dir, hw, style->cap, tol);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = emit_cap(b, clean[n - 1U], dirs[seg_count - 1U], hw,
                                  style->cap, tol);
            }
        }
    }
    free(dirs);
    free(clean);
    return status;
}

static sulfur_status expand_dashed_contour(stroke_builder *b,
                                           const sulfur_contour_f64 *contour,
                                           const double *dashes,
                                           size_t dash_len, double period,
                                           const sulfur_stroke_style_f64 *style,
                                           double hw, double tol)
{
    size_t n = contour->count;
    if (n == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t seg_total = contour->closed ? n : (n > 1U ? n - 1U : 0U);
    if (seg_total == 0U) {
        double phase = fmod(style->dash_offset, period);
        if (phase < 0.0) {
            phase += period;
        }
        size_t idx = 0U;
        while (idx + 1U < dash_len && phase >= dashes[idx] && dashes[idx] > 0.0) {
            phase -= dashes[idx++];
        }
        if ((idx & 1U) == 0U) {
            return emit_degenerate_cap(b, contour->points[0],
                (sulfur_vec2d){1.0, 0.0}, hw, style->cap, tol);
        }
        return SULFUR_STATUS_SUCCESS;
    }

    double phase = fmod(style->dash_offset, period);
    if (phase < 0.0) {
        phase += period;
    }
    size_t dash_idx = 0U;
    while (phase > 0.0) {
        if (phase < dashes[dash_idx]) {
            break;
        }
        phase -= dashes[dash_idx];
        dash_idx = (dash_idx + 1U) % dash_len;
    }
    double dash_rem = dashes[dash_idx] - phase;
    bool dash_on = (dash_idx & 1U) == 0U;

    sulfur_vec2d *sub = NULL;
    size_t sub_count = 0U;
    size_t sub_cap = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t s = 0U; s < seg_total && status == SULFUR_STATUS_SUCCESS; ++s) {
        sulfur_vec2d p0 = contour->points[s];
        sulfur_vec2d p1 = contour->points[(s + 1U) % n];
        double seg_len = hypot(p1.x - p0.x, p1.y - p0.y);
        if (seg_len <= 1e-12) {
            continue;
        }
        sulfur_vec2d dir = {(p1.x - p0.x) / seg_len, (p1.y - p0.y) / seg_len};
        double pos = 0.0;
        if (dash_on && sub_count == 0U) {
            status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, p0);
        }
        while (pos < seg_len && status == SULFUR_STATUS_SUCCESS) {
            if (dash_rem <= 1e-12) {
                if (dash_on && dashes[dash_idx] <= 1e-12) {
                    sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
                    status = emit_degenerate_cap(b, cur, dir, hw, style->cap, tol);
                } else if (dash_on && sub_count > 0U) {
                    status = expand_subpath(b, sub, sub_count, false, dir,
                                            style, hw, tol);
                    sub_count = 0U;
                }
                dash_idx = (dash_idx + 1U) % dash_len;
                dash_on = (dash_idx & 1U) == 0U;
                dash_rem = dashes[dash_idx];
                if (dash_on && dash_rem > 1e-12) {
                    sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
                    status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
                }
                continue;
            }
            double step = fmin(dash_rem, seg_len - pos);
            pos += step;
            dash_rem -= step;
            sulfur_vec2d cur = {p0.x + dir.x * pos, p0.y + dir.y * pos};
            if (dash_on) {
                status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
            }
            if (dash_rem <= 1e-12) {
                if (dash_on && sub_count > 0U) {
                    status = expand_subpath(b, sub, sub_count, false, dir,
                                            style, hw, tol);
                    sub_count = 0U;
                }
                dash_idx = (dash_idx + 1U) % dash_len;
                dash_on = (dash_idx & 1U) == 0U;
                dash_rem = dashes[dash_idx];
                if (dash_on && pos < seg_len && dash_rem > 1e-12 &&
                    status == SULFUR_STATUS_SUCCESS) {
                    status = push_vec2d(&sub, &sub_count, &sub_cap, b->max_points, cur);
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && dash_on && sub_count > 0U) {
        status = expand_subpath(b, sub, sub_count, false,
            (sulfur_vec2d){1.0, 0.0}, style, hw, tol);
    }
    free(sub);
    return status;
}

sulfur_status sulfur_stroke_expand_contours_f64(
    const sulfur_contour_f64 *input_contours, size_t input_count,
    const sulfur_stroke_style_f64 *style, sulfur_contour_f64 **out_contours,
    size_t *out_count, size_t max_points)
{
    if (out_contours == NULL || out_count == NULL || style == NULL ||
        (input_count != 0U && input_contours == NULL) ||
        !isfinite(style->width) || style->width < 0.0 ||
        !isfinite(style->miter_limit) || style->miter_limit < 1.0 ||
        !isfinite(style->dash_offset) || !isfinite(style->tolerance) ||
        style->tolerance <= 0.0 || max_points == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out_contours = NULL;
    *out_count = 0U;
    if (input_count == 0U || style->width <= 1e-12) {
        return SULFUR_STATUS_SUCCESS;
    }

    double *dashes = NULL;
    size_t dash_len = 0U;
    double period = 0.0;
    if (style->dash_count > 0U) {
        if (style->dash_array == NULL || style->dash_count > 4096U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t i = 0U; i < style->dash_count; ++i) {
            if (!isfinite(style->dash_array[i]) || style->dash_array[i] < 0.0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            period += style->dash_array[i];
        }
        if (period > 1e-12) {
            size_t mult = (style->dash_count & 1U) != 0U ? 2U : 1U;
            dash_len = style->dash_count * mult;
            period *= (double)mult;
            dashes = malloc(dash_len * sizeof(*dashes));
            if (dashes == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (size_t i = 0U; i < dash_len; ++i) {
                dashes[i] = style->dash_array[i % style->dash_count];
            }
        }
    }

    stroke_builder builder = {.max_points = max_points};
    double hw = style->width * 0.5;
    double tol = style->tolerance;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    for (size_t i = 0U; i < input_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (dash_len > 0U) {
            status = expand_dashed_contour(&builder, &input_contours[i],
                dashes, dash_len, period, style, hw, tol);
        } else {
            status = expand_subpath(&builder, input_contours[i].points,
                input_contours[i].count, input_contours[i].closed,
                (sulfur_vec2d){1.0, 0.0}, style, hw, tol);
        }
    }
    free(dashes);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_contours_free_f64(builder.contours, builder.count);
        return status;
    }
    *out_contours = builder.contours;
    *out_count = builder.count;
    return SULFUR_STATUS_SUCCESS;
}

enum { NURBS_CONTROL_LIMIT = 262144, NURBS_SAMPLE_LIMIT = 1048576 };

static bool nurbs_axis_size(uint32_t count, uint32_t order)
{
    return order >= 2 && order <= SULFUR_NURBS_MAX_ORDER && count >= order && count <= NURBS_CONTROL_LIMIT;
}

sulfur_status sulfur_nurbs_knots_f64(uint32_t count, uint32_t order, bool clamped, double *knots)
{
    if (knots == NULL || !nurbs_axis_size(count, order)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const double intervals = count - order + 1;
    for (uint32_t i = 0; i < count + order; ++i) {
        const double knot = ((double)i - order + 1) / intervals;
        knots[i] = clamped ? fmax(0, fmin(1, knot)) : knot;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nurbs_axis_domain(const sulfur_nurbs_axis *axis, sulfur_vec2d *domain)
{
    if (axis == NULL || domain == NULL || axis->knots == NULL || !nurbs_axis_size(axis->count, axis->order) ||
        axis->knot_count != axis->count + axis->order) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t multiplicity = 0;
    for (uint32_t i = 0; i < axis->knot_count; ++i) {
        const double k = axis->knots[i];
        if (!isfinite(k) || (i != 0 && k < axis->knots[i - 1])) return SULFUR_STATUS_INVALID_ARGUMENT;
        multiplicity = i != 0 && k == axis->knots[i - 1] ? multiplicity + 1 : 1;
        if (multiplicity > axis->order) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec2d range = {axis->knots[axis->order - 1], axis->knots[axis->count]};
    if (!(range.x < range.y) || !isfinite(axis->knots[axis->knot_count - 1] - axis->knots[0])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *domain = range;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nurbs_continuous_axis_domain(const sulfur_nurbs_axis *axis, sulfur_vec2d *domain)
{
    sulfur_vec2d range;
    if (domain == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_status status = sulfur_nurbs_axis_domain(axis,&range);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = axis->order-1; i < axis->count; ++i) {
        const double knot = axis->knots[i];
        if (knot > range.x && knot < range.y && knot == axis->knots[i-axis->order+1]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    *domain = range;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_nurbs_grid_has_unit_weight_seam_f64(const double *points, const double *weights,
    uint32_t u_count, uint32_t v_count, uint32_t tuple_size, uint32_t order, bool along_v)
{
    const uint32_t length = along_v ? v_count : u_count, lines = along_v ? u_count : v_count;
    const size_t stride = along_v ? u_count : 1;
    if (points == NULL || order < 2 || length <= order || lines == 0 || tuple_size == 0 ||
        u_count > SIZE_MAX / sizeof(*points) / v_count / tuple_size) return false;
    for (uint32_t line = 0; line < lines; ++line) {
        const size_t first = along_v ? line : (size_t)line*u_count;
        const size_t last = first+(length-1)*stride;
        for (uint32_t c = 0; c < tuple_size; ++c) {
            if (points[first*tuple_size+c] != points[last*tuple_size+c]) return false;
        }
        for (uint32_t c = 0; weights != NULL && c+1 < order; ++c) {
            if (weights[first+c*stride] != 1 || weights[last-c*stride] != 1) return false;
        }
    }
    return true;
}

static bool nurbs_ended(const sulfur_nurbs_limits *limits)
{
    return limits != NULL && limits->cancelled != NULL && limits->cancelled(limits->user);
}

sulfur_status sulfur_nurbs_axis_sample(const sulfur_nurbs_axis *axis, uint32_t subdivisions,
    const sulfur_nurbs_limits *limits, sulfur_nurbs_parameter **samples, uint32_t *count)
{
    if (samples == NULL || count == NULL || subdivisions == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    *samples = NULL;
    *count = 0;
    sulfur_vec2d domain;
    sulfur_status status = sulfur_nurbs_axis_domain(axis, &domain);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t max_samples = limits != NULL && limits->max_samples && limits->max_samples < NURBS_SAMPLE_LIMIT ?
        limits->max_samples : NURBS_SAMPLE_LIMIT;
    const size_t max_bytes = limits != NULL && limits->max_working_bytes ? limits->max_working_bytes : (256U << 20);
    const uint64_t capacity = (uint64_t)subdivisions + 1 + 2ULL * (axis->count - axis->order);
    if (capacity > max_samples || capacity > max_bytes / sizeof(**samples)) return SULFUR_STATUS_INVALID_RANGE;
    if (nurbs_ended(limits)) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_nurbs_parameter *result = calloc((size_t)capacity, sizeof(*result));
    if (result == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    uint32_t written = 0, i = 0, k = axis->order;
    while (i <= subdivisions) {
        if ((written & 255U) == 0 && nurbs_ended(limits)) {
            free(result);
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        const double grid = i == subdivisions ? domain.y : domain.x + (domain.y - domain.x) * ((double)i / subdivisions);
        const double knot = axis->knots[k];
        if (k < axis->count && knot <= grid) {
            const uint32_t begin = k;
            while (k < axis->count && axis->knots[k] == knot) ++k;
            if (knot > domain.x && knot < domain.y) {
                const bool split = k - begin >= axis->order - 1;
                const double left = nextafter(knot, -INFINITY);
                if (split && (written == 0 || left > result[written - 1].value)) {
                    result[written++] = (sulfur_nurbs_parameter){.value = left};
                }
                result[written++] = (sulfur_nurbs_parameter){knot, split};
            }
            if (knot != grid) continue;
        }
        if (written == 0 || grid > result[written - 1].value) {
            result[written++] = (sulfur_nurbs_parameter){.value = grid};
        }
        ++i;
    }
    *samples = result;
    *count = written;
    return SULFUR_STATUS_SUCCESS;
}

struct nurbs_basis {
    double value[SULFUR_NURBS_MAX_ORDER], derivative[SULFUR_NURBS_MAX_ORDER];
    uint32_t first;
};

static sulfur_status nurbs_basis_at(const sulfur_nurbs_axis *axis, sulfur_vec2d domain, double parameter,
    struct nurbs_basis *basis)
{
    if (!(parameter >= domain.x && parameter <= domain.y)) return SULFUR_STATUS_INVALID_RANGE;
    const uint32_t degree = axis->order - 1;
    const double *knots = axis->knots;
    uint32_t first = degree, last = axis->count;
    while (first + 1 < last) {
        const uint32_t middle = first + (last - first) / 2;
        if (knots[middle] < parameter || (parameter != domain.y && knots[middle] == parameter)) first = middle;
        else last = middle;
    }
    basis->first = first - degree;
    basis->value[0] = 1;
    double left[SULFUR_NURBS_MAX_ORDER], right[SULFUR_NURBS_MAX_ORDER], lower[SULFUR_NURBS_MAX_ORDER];
    for (uint32_t j = 1; j <= degree; ++j) {
        if (j == degree) memcpy(lower, basis->value, degree * sizeof(*lower));
        left[j] = parameter - knots[first + 1 - j];
        right[j] = knots[first + j] - parameter;
        double saved = 0;
        for (uint32_t r = 0; r < j; ++r) {
            const double width = right[r + 1] + left[j - r];
            const double value = width > 0 ? basis->value[r] / width : 0;
            basis->value[r] = saved + right[r + 1] * value;
            saved = left[j - r] * value;
        }
        basis->value[j] = saved;
    }
    for (uint32_t i = 0; i <= degree; ++i) {
        const uint32_t k = basis->first + i;
        const double low_width = knots[k + degree] - knots[k];
        const double high_width = knots[k + degree + 1] - knots[k + 1];
        const double a = i != 0 && low_width > 0 ? lower[i - 1] / low_width : 0;
        const double b = i != degree && high_width > 0 ? lower[i] / high_width : 0;
        basis->derivative[i] = degree * (a - b);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool nurbs_finite(sulfur_vec3d p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}

static sulfur_status nurbs_controls(const sulfur_vec3d *points, const double *weights, uint32_t weight_count,
    uint64_t count)
{
    if (count > NURBS_CONTROL_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
    if (points == NULL || weight_count != (weights == NULL ? 0 : count)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) {
        if (!nurbs_finite(points[i]) || (weights != NULL && !(weights[i] > 0 && isfinite(weights[i])))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status nurbs_local(const sulfur_vec3d *points, const double *weights, uint32_t stride,
    const struct nurbs_basis *u, uint32_t u_order, const struct nurbs_basis *v, uint32_t v_order,
    sulfur_nurbs_surface_result *result)
{
    double scale = weights == NULL ? 1 : 0;
    for (uint32_t j = 0; weights != NULL && j < v_order; ++j) {
        for (uint32_t i = 0; i < u_order; ++i) {
            scale = fmax(scale, weights[(v->first + j) * stride + u->first + i]);
        }
    }
    sulfur_vec3d position = {0}, du = {0}, dv = {0};
    double denominator = 0;
    for (uint32_t j = 0; j < v_order; ++j) {
        for (uint32_t i = 0; i < u_order; ++i) {
            const uint32_t vertex = (v->first + j) * stride + u->first + i;
            const double weight = weights != NULL ? weights[vertex] / scale : 1;
            const double coefficient = u->value[i] * v->value[j] * weight;
            denominator += coefficient;
            position = sulfur_vec3d_add(position, sulfur_vec3d_scale(points[vertex], coefficient));
        }
    }
    if (!(denominator > 0) || !isfinite(denominator)) return SULFUR_STATUS_INVALID_RANGE;
    position = sulfur_vec3d_scale(position, 1 / denominator);
    for (uint32_t j = 0; j < v_order; ++j) {
        for (uint32_t i = 0; i < u_order; ++i) {
            const uint32_t vertex = (v->first + j) * stride + u->first + i;
            const double weight = (weights != NULL ? weights[vertex] / scale : 1) / denominator;
            const sulfur_vec3d delta = sulfur_vec3d_sub(points[vertex], position);
            du = sulfur_vec3d_add(du, sulfur_vec3d_scale(delta, (weight * v->value[j]) * u->derivative[i]));
            dv = sulfur_vec3d_add(dv, sulfur_vec3d_scale(delta, (weight * u->value[i]) * v->derivative[j]));
        }
    }
    if (!nurbs_finite(position) || !nurbs_finite(du) || !nurbs_finite(dv)) return SULFUR_STATUS_INVALID_RANGE;
    *result = (sulfur_nurbs_surface_result){.position = position, .du = du, .dv = dv};
    if (v_order != 1) {
        sulfur_vec3d unit_u, unit_v;
        result->normal_defined = sulfur_vec3d_normalize(du, &unit_u) == SULFUR_STATUS_SUCCESS &&
            sulfur_vec3d_normalize(dv, &unit_v) == SULFUR_STATUS_SUCCESS &&
            sulfur_vec3d_normalize(sulfur_vec3d_cross(unit_u, unit_v), &result->normal) == SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status nurbs_evaluation_budget(uint32_t u, uint32_t v, uint32_t count, const sulfur_nurbs_limits *limits)
{
    const uint32_t max_samples = limits != NULL && limits->max_samples && limits->max_samples < NURBS_SAMPLE_LIMIT ?
        limits->max_samples : NURBS_SAMPLE_LIMIT;
    const uint64_t work = limits != NULL && limits->max_work ? limits->max_work : (1ULL << 28);
    if (count > max_samples || (uint64_t)count * (u * u + v * v + 2U * u * v) > work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return nurbs_ended(limits) ? SULFUR_STATUS_RESOURCE_BUSY : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nurbs_curve_evaluate_many_f64(const sulfur_nurbs_curve *curve,
    const double *parameters, uint32_t count, const sulfur_nurbs_limits *limits, sulfur_nurbs_curve_result *results)
{
    if (curve == NULL || (count != 0 && (parameters == NULL || results == NULL))) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_vec2d domain;
    sulfur_status status = sulfur_nurbs_axis_domain(&curve->axis, &domain);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = nurbs_evaluation_budget(curve->axis.order, 1, count, limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = nurbs_controls(curve->control_points, curve->weights, curve->weight_count, curve->axis.count);
    }
    const struct nurbs_basis unit = {.value = {1}};
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        if ((i & 63U) == 0 && nurbs_ended(limits)) return SULFUR_STATUS_RESOURCE_BUSY;
        struct nurbs_basis basis;
        sulfur_nurbs_surface_result result;
        status = nurbs_basis_at(&curve->axis, domain, parameters[i], &basis);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = nurbs_local(curve->control_points, curve->weights, curve->axis.count, &basis,
                curve->axis.order, &unit, 1, &result);
        }
        if (status == SULFUR_STATUS_SUCCESS) results[i] = (sulfur_nurbs_curve_result){result.position, result.du};
    }
    return status;
}

bool sulfur_polyline_points_match_f64(sulfur_vec3d reference, sulfur_vec3d point, double tolerance)
{
    if (!isfinite(reference.x) || !isfinite(reference.y) || !isfinite(reference.z) ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) return false;
    const double scale = fmax(1,fmax(fabs(reference.x),fmax(fabs(reference.y),fabs(reference.z))));
    return sulfur_vec3d_approx_equal(reference,point,scale*tolerance,0);
}

sulfur_status sulfur_nurbs_curve_polyline_f64(const sulfur_nurbs_curve *curve, uint32_t subdivisions,
    double tolerance, const sulfur_nurbs_limits *limits, sulfur_vec3d **points, uint32_t *count)
{
    if (curve == NULL || points == NULL || count == NULL || !(tolerance >= 0 && isfinite(tolerance))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *points = NULL;
    *count = 0;
    sulfur_nurbs_parameter *samples = NULL;
    uint32_t sampled = 0;
    sulfur_status status = sulfur_nurbs_axis_sample(&curve->axis,subdivisions,limits,&samples,&sampled);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const size_t width = sizeof(*samples)+sizeof(double)+sizeof(sulfur_nurbs_curve_result)+sizeof(sulfur_vec3d);
    const size_t budget = limits != NULL && limits->max_working_bytes != 0 ? limits->max_working_bytes : SIZE_MAX;
    if (sampled > budget/width || (limits != NULL && limits->max_retained_bytes != 0 &&
        sampled > limits->max_retained_bytes/sizeof(sulfur_vec3d))) {
        free(samples);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double *parameters = malloc((size_t)sampled*sizeof(*parameters));
    sulfur_nurbs_curve_result *results = malloc((size_t)sampled*sizeof(*results));
    sulfur_vec3d *positions = malloc((size_t)sampled*sizeof(*positions));
    if (parameters == NULL || results == NULL || positions == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        for (uint32_t i = 0; i < sampled; ++i) parameters[i] = samples[i].value;
        status = sulfur_nurbs_curve_evaluate_many_f64(curve,parameters,sampled,limits,results);
    }
    uint32_t used = 0;
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sampled; ++i) {
        const sulfur_vec3d position = results[i].position;
        if (used != 0 && sulfur_polyline_points_match_f64(position,positions[used-1],tolerance)) continue;
        if (samples[i].break_before) status = SULFUR_STATUS_UNSUPPORTED;
        else positions[used++] = position;
    }
    free(results);
    free(parameters);
    free(samples);
    if (status == SULFUR_STATUS_SUCCESS) {
        *points = positions;
        *count = used;
    } else {
        free(positions);
    }
    return status;
}

sulfur_status sulfur_nurbs_surface_evaluate_many_f64(const sulfur_nurbs_surface *surface,
    const sulfur_vec2d *parameters, uint32_t count, const sulfur_nurbs_limits *limits, sulfur_nurbs_surface_result *results)
{
    if (surface == NULL || (count != 0 && (parameters == NULL || results == NULL))) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_vec2d u_domain, v_domain;
    sulfur_status status = sulfur_nurbs_axis_domain(&surface->u, &u_domain);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_axis_domain(&surface->v, &v_domain);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = nurbs_evaluation_budget(surface->u.order, surface->v.order, count, limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = nurbs_controls(surface->control_points, surface->weights, surface->weight_count,
            (uint64_t)surface->u.count * surface->v.count);
    }
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        if ((i & 63U) == 0 && nurbs_ended(limits)) return SULFUR_STATUS_RESOURCE_BUSY;
        struct nurbs_basis u, v;
        status = nurbs_basis_at(&surface->u, u_domain, parameters[i].x, &u);
        if (status == SULFUR_STATUS_SUCCESS) status = nurbs_basis_at(&surface->v, v_domain, parameters[i].y, &v);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = nurbs_local(surface->control_points, surface->weights, surface->u.count, &u, surface->u.order,
                &v, surface->v.order, &results[i]);
        }
    }
    return status;
}

sulfur_status sulfur_nurbs_curve_evaluate_f64(const sulfur_nurbs_curve *curve, double parameter,
    sulfur_nurbs_curve_result *result)
{
    return sulfur_nurbs_curve_evaluate_many_f64(curve, &parameter, 1, NULL, result);
}

sulfur_status sulfur_nurbs_surface_evaluate_f64(const sulfur_nurbs_surface *surface, sulfur_vec2d parameter,
    sulfur_nurbs_surface_result *result)
{
    return sulfur_nurbs_surface_evaluate_many_f64(surface, &parameter, 1, NULL, result);
}

struct nurbs_edge {
    const sulfur_nurbs_surface *surface;
    const sulfur_nurbs_axis *axis;
    sulfur_vec2d domain;
    uint32_t stride, start;
};

static bool nurbs_edge_view(const sulfur_nurbs_surface *surface, sulfur_nurbs_boundary boundary, struct nurbs_edge *out)
{
    if (surface == NULL || (unsigned)boundary > SULFUR_NURBS_MAX_V ||
        (uint64_t)surface->u.count * surface->v.count > NURBS_CONTROL_LIMIT || surface->control_points == NULL ||
        (surface->weights != NULL && surface->weight_count != surface->u.count * surface->v.count)) return false;
    const bool along_v = boundary == SULFUR_NURBS_MIN_U || boundary == SULFUR_NURBS_MAX_U;
    const bool end = boundary == SULFUR_NURBS_MAX_U || boundary == SULFUR_NURBS_MAX_V;
    const sulfur_nurbs_axis *fixed = along_v ? &surface->u : &surface->v;
    sulfur_vec2d fixed_domain;
    if (sulfur_nurbs_axis_domain(fixed,&fixed_domain) != SULFUR_STATUS_SUCCESS) return false;
    if (end ? fixed->knots[fixed->knot_count-1] != fixed_domain.y : fixed->knots[0] != fixed_domain.x) return false;
    const sulfur_nurbs_axis *varying = along_v ? &surface->v : &surface->u;
    sulfur_vec2d domain;
    if (sulfur_nurbs_axis_domain(varying,&domain) != SULFUR_STATUS_SUCCESS) return false;
    const uint32_t start = end ? (fixed->count-1)*(along_v ? 1 : surface->u.count) : 0;
    *out = (struct nurbs_edge){surface,varying,domain,along_v ? surface->u.count : 1,start};
    return true;
}

static bool nurbs_edges_equal(const struct nurbs_edge *a, const struct nurbs_edge *b, bool reverse)
{
    const uint32_t count = a->axis->count, knots = a->axis->knot_count;
    const double a_width = a->domain.y-a->domain.x, b_width = b->domain.y-b->domain.x;
    for (uint32_t i = 0; i < knots; ++i) {
        const double left = (a->axis->knots[i]-a->domain.x)/a_width;
        const double right = reverse ? (b->domain.y-b->axis->knots[knots-1-i])/b_width :
            (b->axis->knots[i]-b->domain.x)/b_width;
        if (!isfinite(left) || !isfinite(right) || fabs(left-right) > 1e-12) return false;
    }
    const double *wa = a->surface->weights, *wb = b->surface->weights;
    const uint32_t b_first = b->start+(reverse ? count-1 : 0)*b->stride;
    const double first_a = wa != NULL ? wa[a->start] : 1, first_b = wb != NULL ? wb[b_first] : 1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t ai = a->start+i*a->stride, bi = b->start+(reverse ? count-1-i : i)*b->stride;
        const sulfur_vec3d left = a->surface->control_points[ai], right = b->surface->control_points[bi];
        if (left.x != right.x || left.y != right.y || left.z != right.z) return false;
        const double aw = (wa != NULL ? wa[ai] : 1)/first_a, bw = (wb != NULL ? wb[bi] : 1)/first_b;
        if (!(isfinite(aw) && isfinite(bw) && aw > 0 && bw > 0) || fabs(aw-bw) > fmax(aw,bw)*1e-12) return false;
    }
    return true;
}

bool sulfur_nurbs_boundaries_match(const sulfur_nurbs_surface *a, sulfur_nurbs_boundary a_edge,
    const sulfur_nurbs_surface *b, sulfur_nurbs_boundary b_edge)
{
    struct nurbs_edge left, right;
    return nurbs_edge_view(a,a_edge,&left) && nurbs_edge_view(b,b_edge,&right) &&
        left.axis->count == right.axis->count && left.axis->order == right.axis->order &&
        (nurbs_edges_equal(&left,&right,false) || nurbs_edges_equal(&left,&right,true));
}

struct nurbs_subdivision_axis {
    uint32_t parent, divisions;
};

struct sulfur_nurbs_subdivision_plan {
    uint32_t count;
    struct nurbs_subdivision_axis axes[];
};

sulfur_status sulfur_nurbs_subdivision_plan_create(uint32_t patch_count, sulfur_nurbs_subdivision_plan **plan)
{
    if (plan == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *plan = NULL;
    if (patch_count > UINT32_MAX / 2 ||
        (uint64_t)patch_count * 2 * sizeof(struct nurbs_subdivision_axis) > SIZE_MAX - sizeof(**plan)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t count = 2 * patch_count;
    sulfur_nurbs_subdivision_plan *created = malloc(sizeof(*created) + (size_t)count * sizeof(*created->axes));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    created->count = count;
    for (uint32_t i = 0; i < count; ++i) created->axes[i] = (struct nurbs_subdivision_axis){.parent = i};
    *plan = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_nurbs_subdivision_plan_destroy(sulfur_nurbs_subdivision_plan *plan)
{
    free(plan);
}

static uint32_t subdivision_root(struct nurbs_subdivision_axis *axes, uint32_t index)
{
    uint32_t root = index;
    while (axes[root].parent != root) root = axes[root].parent;
    while (index != root) {
        const uint32_t next = axes[index].parent;
        axes[index].parent = root;
        index = next;
    }
    return root;
}

sulfur_status sulfur_nurbs_subdivision_plan_connect(sulfur_nurbs_subdivision_plan *plan,
    const sulfur_nurbs_patch_subdivisions *patches, uint32_t count, bool (*cancelled)(void *user), void *user)
{
    if (plan == NULL || (count != 0 && patches == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) {
        if (patches[i].patch >= plan->count / 2 || patches[i].surface == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct nurbs_subdivision_axis *axes = plan->axes;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t u = subdivision_root(axes, 2 * patches[i].patch);
        const uint32_t v = subdivision_root(axes, 2 * patches[i].patch + 1);
        if (axes[u].divisions < patches[i].u) axes[u].divisions = patches[i].u;
        if (axes[v].divisions < patches[i].v) axes[v].divisions = patches[i].v;
    }
    for (uint32_t a = 0; a < count; ++a) {
        for (uint32_t b = a + 1; b < count; ++b) {
            if (cancelled != NULL && cancelled(user)) return SULFUR_STATUS_RESOURCE_BUSY;
            if (patches[a].patch == patches[b].patch) continue;
            for (unsigned i = SULFUR_NURBS_MIN_U; i <= SULFUR_NURBS_MAX_V; ++i) {
                for (unsigned j = SULFUR_NURBS_MIN_U; j <= SULFUR_NURBS_MAX_V; ++j) {
                    if (!sulfur_nurbs_boundaries_match(patches[a].surface, i, patches[b].surface, j)) continue;
                    const uint32_t left = subdivision_root(axes, 2 * patches[a].patch + (i <= SULFUR_NURBS_MAX_U));
                    const uint32_t right = subdivision_root(axes, 2 * patches[b].patch + (j <= SULFUR_NURBS_MAX_U));
                    if (left == right) continue;
                    const uint32_t first = left < right ? left : right, second = left < right ? right : left;
                    axes[second].parent = first;
                    if (axes[first].divisions < axes[second].divisions) axes[first].divisions = axes[second].divisions;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_nurbs_subdivision_plan_get(sulfur_nurbs_subdivision_plan *plan, uint32_t patch,
    uint32_t subdivisions[2])
{
    if (plan == NULL || subdivisions == NULL || patch >= plan->count / 2) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (unsigned i = 0; i < 2; ++i) {
        subdivisions[i] = plan->axes[subdivision_root(plan->axes, 2 * patch + i)].divisions;
    }
    return SULFUR_STATUS_SUCCESS;
}

/* Clips a triangle given in homogeneous clip coordinates to the volume -w <= x <= w, -w <= y <= w,
   0 <= z <= w, the projection volume shared by orthographic and perspective projections. Each
   resulting vertex keeps its barycentric coordinates in the source triangle for interpolating
   attributes. The result is a convex polygon, empty when the triangle lies outside. */
sulfur_status sulfur_geometry_clip_triangle_volume(const sulfur_vec4d triangle[3],
    sulfur_clip_vertex polygon[SULFUR_GEOMETRY_CLIP_MAX_VERTICES], uint32_t *count)
{
    if (triangle == NULL || polygon == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!isfinite(triangle[i].x) || !isfinite(triangle[i].y) || !isfinite(triangle[i].z) ||
            !isfinite(triangle[i].w)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_clip_vertex buffers[2][SULFUR_GEOMETRY_CLIP_MAX_VERTICES];
    uint32_t size = 3;
    for (unsigned i = 0; i < 3; ++i) {
        buffers[0][i] = (sulfur_clip_vertex){triangle[i], {i == 0, i == 1, i == 2}};
    }
    /* Plane distances: x + w, w - x, y + w, w - y, z, w - z. */
    static const double planes[6][4] = {{1, 0, 0, 1}, {-1, 0, 0, 1}, {0, 1, 0, 1}, {0, -1, 0, 1},
        {0, 0, 1, 0}, {0, 0, -1, 1}};
    unsigned from = 0;
    for (unsigned p = 0; p < 6 && size != 0; ++p) {
        const sulfur_clip_vertex *input = buffers[from];
        sulfur_clip_vertex *output = buffers[from ^ 1];
        uint32_t produced = 0;
        for (uint32_t i = 0; i < size; ++i) {
            const sulfur_clip_vertex a = input[i], b = input[(i + 1) % size];
            const double da = planes[p][0] * a.position.x + planes[p][1] * a.position.y +
                planes[p][2] * a.position.z + planes[p][3] * a.position.w;
            const double db = planes[p][0] * b.position.x + planes[p][1] * b.position.y +
                planes[p][2] * b.position.z + planes[p][3] * b.position.w;
            if (da >= 0) {
                output[produced++] = a;
            }
            if ((da >= 0) != (db >= 0)) {
                const double t = da / (da - db);
                output[produced++] = (sulfur_clip_vertex){
                    {a.position.x + (b.position.x - a.position.x) * t, a.position.y + (b.position.y - a.position.y) * t,
                     a.position.z + (b.position.z - a.position.z) * t, a.position.w + (b.position.w - a.position.w) * t},
                    {a.barycentric.x + (b.barycentric.x - a.barycentric.x) * t,
                     a.barycentric.y + (b.barycentric.y - a.barycentric.y) * t,
                     a.barycentric.z + (b.barycentric.z - a.barycentric.z) * t}};
            }
        }
        size = produced;
        from ^= 1;
    }
    *count = size >= 3 ? size : 0;
    memcpy(polygon, buffers[from], (size_t)*count * sizeof(*polygon));
    return SULFUR_STATUS_SUCCESS;
}
