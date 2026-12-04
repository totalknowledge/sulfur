#include "renderer_internal.h"

#include <sulfur/audio/ambisonics.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <string.h>

enum { DESIGN_POINTS = 2702 };

static const double golden_angle_degrees = 137.50776405003785;
static const double max_energy_spread_degrees = 137.9;
static const double max_energy_order_offset = 1.51;

static double legendre_polynomial(uint32_t degree, double x)
{
    double previous = 1.0;
    double current = x;
    if (degree == 0U) {
        return previous;
    }
    for (uint32_t band = 2U; band <= degree; band++) {
        double next = ((double)(2U * band - 1U) * x * current - (double)(band - 1U) * previous) / (double)band;
        previous = current;
        current = next;
    }
    return current;
}

void design_direction(uint32_t point, uint32_t point_count, double *azimuth_degrees, double *elevation_degrees)
{
    double height = 1.0 - 2.0 * ((double)point + 0.5) / point_count;
    *elevation_degrees = sulfur_math_rad_to_deg_f64(asin(height));
    *azimuth_degrees = fmod(golden_angle_degrees * (double)point, 360.0);
}

double ambisonics_max_energy_weight(uint32_t band, uint32_t order)
{
    double spread = sulfur_math_deg_to_rad_f64(max_energy_spread_degrees / ((double)order + max_energy_order_offset));
    return legendre_polynomial(band, cos(spread));
}

static double lowest_layer_elevation(const sulfur_audio_layout *layout)
{
    double lowest = 90.0;
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        if (!sulfur_audio_layout_is_low_frequency(&layout->speakers[index])) {
            lowest = fmin(lowest, layout->speakers[index].elevation_degrees);
        }
    }
    return lowest;
}

static double below_layout_weight(double elevation, double lowest)
{
    if (elevation >= lowest || lowest <= -90.0) {
        return 1.0;
    }
    double fraction = (lowest - elevation) / (lowest + 90.0);
    return cos(fraction * SULFUR_MATH_PI_F64 / 2.0);
}

sulfur_status ambisonics_decoder_accumulate(const sulfur_audio_layout *layout, uint32_t order, float *panning)
{
    uint32_t channel_count = (order + 1U) * (order + 1U);
    double lowest = lowest_layer_elevation(layout);
    static const size_t matrix_limit = (size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS;
    double sums[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    memset(sums, 0, matrix_limit * sizeof(sums[0]));
    for (uint32_t point = 0U; point < DESIGN_POINTS; point++) {
        double azimuth = 0.0;
        double elevation = 0.0;
        design_direction(point, DESIGN_POINTS, &azimuth, &elevation);
        float gains[SULFUR_AUDIO_MAX_CHANNELS];
        float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
        sulfur_status status = sulfur_audio_layout_pan(layout, azimuth, elevation, gains);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_audio_ambisonics_encode(order, SULFUR_AUDIO_AMBISONICS_SN3D, azimuth, elevation, harmonics);
        double weight = below_layout_weight(elevation, lowest);
        for (uint32_t speaker = 0U; speaker < layout->speaker_count; speaker++) {
            if (gains[speaker] == 0.0f) {
                continue;
            }
            double gain = weight * gains[speaker];
            for (uint32_t channel = 0U; channel < channel_count; channel++) {
                sums[speaker * channel_count + channel] += gain * harmonics[channel];
            }
        }
    }
    for (size_t index = 0U; index < (size_t)layout->speaker_count * channel_count; index++) {
        panning[index] = (float)(sums[index] / DESIGN_POINTS);
    }
    return SULFUR_STATUS_SUCCESS;
}

void ambisonics_decoder_from_panning(const sulfur_audio_layout *layout, const float *panning,
                                     uint32_t panning_order, uint32_t order, float *matrix)
{
    uint32_t panning_channels = (panning_order + 1U) * (panning_order + 1U);
    uint32_t channel_count = (order + 1U) * (order + 1U);
    double energy = 0.0;
    for (uint32_t speaker = 0U; speaker < layout->speaker_count; speaker++) {
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            uint32_t band = (uint32_t)floor(sqrt((double)channel));
            double value = panning[speaker * panning_channels + channel] * (double)(2U * band + 1U) *
                           ambisonics_max_energy_weight(band, order);
            matrix[speaker * channel_count + channel] = (float)value;
            energy += value * value / (double)(2U * band + 1U);
        }
    }
    double scale = energy > 0.0 ? 1.0 / sqrt(energy) : 0.0;
    for (size_t index = 0U; index < (size_t)layout->speaker_count * channel_count; index++) {
        matrix[index] = (float)(matrix[index] * scale);
    }
}

sulfur_status sulfur_audio_ambisonics_decoder_matrix(const sulfur_audio_layout *layout, uint32_t order,
                                                     float *matrix, size_t matrix_count)
{
    if (matrix == NULL || order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER ||
        sulfur_audio_layout_validate(layout) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t channel_count = (order + 1U) * (order + 1U);
    if (matrix_count < (size_t)layout->speaker_count * channel_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    float panning[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_status status = ambisonics_decoder_accumulate(layout, order, panning);
    if (status == SULFUR_STATUS_SUCCESS) {
        ambisonics_decoder_from_panning(layout, panning, order, order, matrix);
    }
    return status;
}
