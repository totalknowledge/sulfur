#include <sulfur/math/spherical_harmonics.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_BAND_WIDTH = 2 * SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE + 1 };

static size_t triangle_index(uint32_t degree, uint32_t order)
{
    return (size_t)degree * (degree + 1U) / 2U + order;
}

sulfur_status sulfur_legendre_polynomial_f64(uint32_t degree, double x, double *value)
{
    if (value == NULL || !isfinite(x)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double previous = 1.0;
    double current = x;
    if (degree == 0U) {
        *value = previous;
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t band = 2U; band <= degree; band++) {
        double next = ((double)(2U * band - 1U) * x * current - (double)(band - 1U) * previous) / (double)band;
        previous = current;
        current = next;
    }
    *value = current;
    return SULFUR_STATUS_SUCCESS;
}

static void legendre_table(uint32_t max_degree, double sine, double cosine, double *values)
{
    values[0] = 1.0;
    for (uint32_t degree = 1U; degree <= max_degree; degree++) {
        values[triangle_index(degree, degree)] =
            (double)(2U * degree - 1U) * cosine * values[triangle_index(degree - 1U, degree - 1U)];
    }
    for (uint32_t order = 0U; order < max_degree; order++) {
        values[triangle_index(order + 1U, order)] =
            (double)(2U * order + 1U) * sine * values[triangle_index(order, order)];
        for (uint32_t degree = order + 2U; degree <= max_degree; degree++) {
            values[triangle_index(degree, order)] =
                ((double)(2U * degree - 1U) * sine * values[triangle_index(degree - 1U, order)] -
                 (double)(degree + order - 1U) * values[triangle_index(degree - 2U, order)]) /
                (double)(degree - order);
        }
    }
}

sulfur_status sulfur_associated_legendre_f64(uint32_t max_degree, double x, double *values)
{
    if (values == NULL || max_degree > SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE || !isfinite(x) || x < -1.0 ||
        x > 1.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    legendre_table(max_degree, x, sqrt(fmax(0.0, 1.0 - x * x)), values);
    return SULFUR_STATUS_SUCCESS;
}

static double factorial_ratio(uint32_t smaller, uint32_t larger)
{
    double ratio = 1.0;
    for (uint32_t value = smaller + 1U; value <= larger; value++) {
        ratio /= (double)value;
    }
    return ratio;
}

sulfur_status sulfur_real_spherical_harmonics_f64(uint32_t max_degree, double azimuth, double elevation,
                                                  double *values)
{
    if (values == NULL || max_degree > SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE || !isfinite(azimuth) ||
        !isfinite(elevation)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double legendre[(SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE + 1U) * (SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE + 2U) /
                    2U];
    legendre_table(max_degree, sin(elevation), cos(elevation), legendre);
    for (uint32_t degree = 0U; degree <= max_degree; degree++) {
        for (int32_t order = -(int32_t)degree; order <= (int32_t)degree; order++) {
            uint32_t magnitude = (uint32_t)abs(order);
            double scale =
                sqrt((magnitude == 0U ? 1.0 : 2.0) * factorial_ratio(degree - magnitude, degree + magnitude));
            double angular = order >= 0 ? cos((double)magnitude * azimuth) : sin((double)magnitude * azimuth);
            values[(int32_t)(degree * (degree + 1U)) + order] =
                scale * legendre[triangle_index(degree, magnitude)] * angular;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef struct band_matrix {
    int32_t band;
    double values[MAX_BAND_WIDTH][MAX_BAND_WIDTH];
} band_matrix;

static double band_at(const band_matrix *matrix, int32_t row, int32_t column)
{
    return matrix->values[row + matrix->band][column + matrix->band];
}

static double rotation_term(int32_t axis, int32_t band, int32_t row, int32_t column, const band_matrix *first,
                            const band_matrix *previous)
{
    double along = band_at(first, axis, 1);
    double against = band_at(first, axis, -1);
    if (column == band) {
        return along * band_at(previous, row, band - 1) - against * band_at(previous, row, -band + 1);
    }
    if (column == -band) {
        return along * band_at(previous, row, -band + 1) + against * band_at(previous, row, band - 1);
    }
    return band_at(first, axis, 0) * band_at(previous, row, column);
}

static double term_v(int32_t band, int32_t row, int32_t column, const band_matrix *first,
                     const band_matrix *previous)
{
    if (row == 0) {
        return rotation_term(1, band, 1, column, first, previous) +
               rotation_term(-1, band, -1, column, first, previous);
    }
    if (row > 0) {
        double edge = row == 1 ? 1.0 : 0.0;
        return rotation_term(1, band, row - 1, column, first, previous) * sqrt(1.0 + edge) -
               rotation_term(-1, band, -row + 1, column, first, previous) * (1.0 - edge);
    }
    double edge = row == -1 ? 1.0 : 0.0;
    return rotation_term(1, band, row + 1, column, first, previous) * (1.0 - edge) +
           rotation_term(-1, band, -row - 1, column, first, previous) * sqrt(1.0 + edge);
}

static double term_w(int32_t band, int32_t row, int32_t column, const band_matrix *first,
                     const band_matrix *previous)
{
    if (row > 0) {
        return rotation_term(1, band, row + 1, column, first, previous) +
               rotation_term(-1, band, -row - 1, column, first, previous);
    }
    return rotation_term(1, band, row - 1, column, first, previous) -
           rotation_term(-1, band, -row + 1, column, first, previous);
}

static void next_band(const band_matrix *first, const band_matrix *previous, band_matrix *next)
{
    int32_t band = previous->band + 1;
    next->band = band;
    for (int32_t row = -band; row <= band; row++) {
        for (int32_t column = -band; column <= band; column++) {
            double zero_row = row == 0 ? 1.0 : 0.0;
            int32_t magnitude = abs(row);
            double denominator = abs(column) == band ? (double)(2 * band) * (double)(2 * band - 1)
                                                     : (double)(band + column) * (double)(band - column);
            double u = sqrt((double)(band + row) * (double)(band - row) / denominator);
            double v = 0.5 * sqrt((1.0 + zero_row) * (double)(band + magnitude - 1) * (double)(band + magnitude) /
                                  denominator) *
                       (1.0 - 2.0 * zero_row);
            double w = -0.5 * sqrt((double)(band - magnitude - 1) * (double)(band - magnitude) / denominator) *
                       (1.0 - zero_row);
            double value = 0.0;
            if (u != 0.0) {
                value += u * rotation_term(0, band, row, column, first, previous);
            }
            if (v != 0.0) {
                value += v * term_v(band, row, column, first, previous);
            }
            if (w != 0.0) {
                value += w * term_w(band, row, column, first, previous);
            }
            next->values[row + band][column + band] = value;
        }
    }
}

sulfur_status sulfur_real_spherical_harmonics_rotation_f64(uint32_t max_degree, const double rotation[9],
                                                           double *blocks)
{
    if (rotation == NULL || blocks == NULL || max_degree > SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t index = 0U; index < 9U; index++) {
        if (!isfinite(rotation[index])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    static const uint32_t axis_of_order[3] = {1U, 2U, 0U};
    band_matrix first = {.band = 1};
    for (uint32_t row = 0U; row < 3U; row++) {
        for (uint32_t column = 0U; column < 3U; column++) {
            first.values[row][column] = rotation[axis_of_order[row] * 3U + axis_of_order[column]];
        }
    }
    blocks[0] = 1.0;
    size_t offset = 1U;
    band_matrix current = first;
    band_matrix previous;
    for (uint32_t band = 1U; band <= max_degree; band++) {
        if (band > 1U) {
            memcpy(&previous, &current, sizeof(current));
            next_band(&first, &previous, &current);
        }
        uint32_t width = 2U * band + 1U;
        for (uint32_t row = 0U; row < width; row++) {
            for (uint32_t column = 0U; column < width; column++) {
                blocks[offset + row * width + column] = current.values[row][column];
            }
        }
        offset += (size_t)width * width;
    }
    return SULFUR_STATUS_SUCCESS;
}
