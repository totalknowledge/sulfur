#include <sulfur/audio/ambisonics.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_BAND_WIDTH = 2 * SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1 };

static bool valid_normalization(sulfur_audio_ambisonics_normalization normalization)
{
    return normalization == SULFUR_AUDIO_AMBISONICS_SN3D || normalization == SULFUR_AUDIO_AMBISONICS_N3D;
}

sulfur_status sulfur_audio_ambisonics_channel_count(uint32_t order, uint32_t *channel_count)
{
    if (channel_count == NULL || order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *channel_count = (order + 1U) * (order + 1U);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_ambisonics_order_from_channels(uint32_t channel_count, uint32_t *order)
{
    if (order == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t candidate = 0U; candidate <= SULFUR_AUDIO_AMBISONICS_MAX_ORDER; candidate++) {
        if ((candidate + 1U) * (candidate + 1U) == channel_count) {
            *order = candidate;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_audio_ambisonics_component(uint32_t channel, uint32_t *order, int32_t *degree)
{
    if (order == NULL || degree == NULL || channel >= SULFUR_AUDIO_MAX_CHANNELS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t band = (uint32_t)floor(sqrt((double)channel));
    *order = band;
    *degree = (int32_t)channel - (int32_t)(band * (band + 1U));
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

static void associated_legendre(uint32_t order, double sine, double cosine,
                                double values[SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1]
                                            [SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1])
{
    values[0][0] = 1.0;
    for (uint32_t degree = 1U; degree <= order; degree++) {
        values[degree][degree] = (double)(2U * degree - 1U) * cosine * values[degree - 1U][degree - 1U];
    }
    for (uint32_t degree = 0U; degree < order; degree++) {
        values[degree + 1U][degree] = (double)(2U * degree + 1U) * sine * values[degree][degree];
        for (uint32_t band = degree + 2U; band <= order; band++) {
            values[band][degree] = ((double)(2U * band - 1U) * sine * values[band - 1U][degree] -
                                    (double)(band + degree - 1U) * values[band - 2U][degree]) /
                                   (double)(band - degree);
        }
    }
}

sulfur_status sulfur_audio_ambisonics_encode(uint32_t order, sulfur_audio_ambisonics_normalization normalization,
                                             double azimuth_degrees, double elevation_degrees,
                                             float coefficients[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (coefficients == NULL || order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER || !valid_normalization(normalization) ||
        !isfinite(azimuth_degrees) || !isfinite(elevation_degrees)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double azimuth = sulfur_math_deg_to_rad_f64(azimuth_degrees);
    double elevation = sulfur_math_deg_to_rad_f64(fmin(fmax(elevation_degrees, -90.0), 90.0));
    double legendre[SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1][SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1];
    associated_legendre(order, sin(elevation), cos(elevation), legendre);
    for (uint32_t band = 0U; band <= order; band++) {
        double band_scale = normalization == SULFUR_AUDIO_AMBISONICS_N3D ? sqrt(2.0 * band + 1.0) : 1.0;
        for (int32_t degree = -(int32_t)band; degree <= (int32_t)band; degree++) {
            uint32_t magnitude = (uint32_t)abs(degree);
            double scale = sqrt((magnitude == 0U ? 1.0 : 2.0) * factorial_ratio(band - magnitude, band + magnitude));
            double angular = degree >= 0 ? cos((double)magnitude * azimuth) : sin((double)magnitude * azimuth);
            coefficients[(int32_t)(band * (band + 1U)) + degree] =
                (float)(band_scale * scale * legendre[band][magnitude] * angular);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_ambisonics_normalization_gain(uint32_t channel,
                                                         sulfur_audio_ambisonics_normalization from,
                                                         sulfur_audio_ambisonics_normalization to, float *gain)
{
    uint32_t order = 0U;
    int32_t degree = 0;
    if (gain == NULL || !valid_normalization(from) || !valid_normalization(to) ||
        sulfur_audio_ambisonics_component(channel, &order, &degree) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double scale = sqrt(2.0 * order + 1.0);
    *gain = from == to ? 1.0f : (float)(to == SULFUR_AUDIO_AMBISONICS_N3D ? scale : 1.0 / scale);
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

static double term_u(int32_t band, int32_t row, int32_t column, const band_matrix *first,
                     const band_matrix *previous)
{
    return rotation_term(0, band, row, column, first, previous);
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
                value += u * term_u(band, row, column, first, previous);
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

static sulfur_vec3d ambisonic_to_listener(sulfur_vec3d ambisonic)
{
    return sulfur_vec3d_make(-ambisonic.y, ambisonic.z, -ambisonic.x);
}

static sulfur_vec3d listener_to_ambisonic(sulfur_vec3d listener)
{
    return sulfur_vec3d_make(-listener.z, -listener.x, listener.y);
}

sulfur_status sulfur_audio_ambisonics_rotation_create(uint32_t order, sulfur_quatd orientation,
                                                      sulfur_audio_ambisonics_rotation *rotation)
{
    sulfur_quatd unit;
    if (rotation == NULL || order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER || !isfinite(orientation.x) ||
        !isfinite(orientation.y) || !isfinite(orientation.z) || !isfinite(orientation.w) ||
        sulfur_quatd_normalize(orientation, &unit) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double cartesian[3][3];
    const sulfur_vec3d axes[3] = {sulfur_vec3d_make(1.0, 0.0, 0.0), sulfur_vec3d_make(0.0, 1.0, 0.0),
                                  sulfur_vec3d_make(0.0, 0.0, 1.0)};
    for (uint32_t column = 0U; column < 3U; column++) {
        sulfur_vec3d turned;
        sulfur_quatd_rotate_vec3(unit, ambisonic_to_listener(axes[column]), &turned);
        sulfur_vec3d ambisonic = listener_to_ambisonic(turned);
        cartesian[0][column] = ambisonic.x;
        cartesian[1][column] = ambisonic.y;
        cartesian[2][column] = ambisonic.z;
    }
    static const uint32_t axis_of_degree[3] = {1U, 2U, 0U};
    band_matrix first = {.band = 1};
    for (uint32_t row = 0U; row < 3U; row++) {
        for (uint32_t column = 0U; column < 3U; column++) {
            first.values[row][column] = cartesian[axis_of_degree[row]][axis_of_degree[column]];
        }
    }
    memset(rotation, 0, sizeof(*rotation));
    rotation->order = order;
    rotation->coefficients[0] = 1.0f;
    size_t offset = 1U;
    band_matrix current = first;
    for (uint32_t band = 1U; band <= order; band++) {
        if (band > 1U) {
            band_matrix previous = current;
            next_band(&first, &previous, &current);
        }
        uint32_t width = 2U * band + 1U;
        for (uint32_t row = 0U; row < width; row++) {
            for (uint32_t column = 0U; column < width; column++) {
                rotation->coefficients[offset + row * width + column] = (float)current.values[row][column];
            }
        }
        offset += (size_t)width * width;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_ambisonics_rotate(const sulfur_audio_ambisonics_rotation *rotation,
                                             const float input[SULFUR_AUDIO_MAX_CHANNELS],
                                             float output[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (rotation == NULL || input == NULL || output == NULL || rotation->order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER ||
        input == output) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    output[0] = input[0];
    size_t offset = 1U;
    for (uint32_t band = 1U; band <= rotation->order; band++) {
        uint32_t width = 2U * band + 1U;
        uint32_t first_channel = band * band;
        for (uint32_t row = 0U; row < width; row++) {
            float sum = 0.0f;
            for (uint32_t column = 0U; column < width; column++) {
                sum += rotation->coefficients[offset + row * width + column] * input[first_channel + column];
            }
            output[first_channel + row] = sum;
        }
        offset += (size_t)width * width;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_ambisonics_rotate_view(const sulfur_audio_ambisonics_rotation *rotation,
                                                  const sulfur_audio_buffer_view *field)
{
    if (rotation == NULL || rotation->order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER ||
        sulfur_audio_buffer_view_validate(field) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t channel_count = (rotation->order + 1U) * (rotation->order + 1U);
    if (field->format.sample_type != SULFUR_AUDIO_SAMPLE_F32 || field->format.layout != SULFUR_AUDIO_PLANAR ||
        field->format.channel_count != channel_count) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t frame = 0U; frame < field->frames; frame++) {
        float input[SULFUR_AUDIO_MAX_CHANNELS];
        float output[SULFUR_AUDIO_MAX_CHANNELS];
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            input[channel] = ((const float *)field->planes[channel])[frame];
        }
        sulfur_audio_ambisonics_rotate(rotation, input, output);
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            ((float *)field->planes[channel])[frame] = output[channel];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
