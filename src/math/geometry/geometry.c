#include <sulfur/math/geometry.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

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
