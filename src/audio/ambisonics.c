#include <sulfur/audio/ambisonics.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/spherical_harmonics.h>

#include <math.h>
#include <string.h>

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

sulfur_status sulfur_audio_ambisonics_encode(uint32_t order, sulfur_audio_ambisonics_normalization normalization,
                                             double azimuth_degrees, double elevation_degrees,
                                             float coefficients[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (coefficients == NULL || order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER || !valid_normalization(normalization) ||
        !isfinite(azimuth_degrees) || !isfinite(elevation_degrees)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_real_spherical_harmonics_f64(order, sulfur_math_deg_to_rad_f64(azimuth_degrees),
                                        sulfur_math_deg_to_rad_f64(fmin(fmax(elevation_degrees, -90.0), 90.0)),
                                        harmonics);
    for (uint32_t band = 0U; band <= order; band++) {
        double band_scale = normalization == SULFUR_AUDIO_AMBISONICS_N3D ? sqrt(2.0 * band + 1.0) : 1.0;
        for (uint32_t channel = band * band; channel < (band + 1U) * (band + 1U); channel++) {
            coefficients[channel] = (float)(band_scale * harmonics[channel]);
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
    double cartesian[9];
    const sulfur_vec3d axes[3] = {sulfur_vec3d_make(1.0, 0.0, 0.0), sulfur_vec3d_make(0.0, 1.0, 0.0),
                                  sulfur_vec3d_make(0.0, 0.0, 1.0)};
    for (uint32_t column = 0U; column < 3U; column++) {
        sulfur_vec3d turned;
        sulfur_quatd_rotate_vec3(unit, ambisonic_to_listener(axes[column]), &turned);
        sulfur_vec3d ambisonic = listener_to_ambisonic(turned);
        cartesian[column] = ambisonic.x;
        cartesian[3U + column] = ambisonic.y;
        cartesian[6U + column] = ambisonic.z;
    }
    double blocks[SULFUR_AUDIO_AMBISONICS_ROTATION_COEFFICIENTS];
    sulfur_real_spherical_harmonics_rotation_f64(order, cartesian, blocks);
    memset(rotation, 0, sizeof(*rotation));
    rotation->order = order;
    size_t count = 0U;
    for (uint32_t band = 0U; band <= order; band++) {
        count += (size_t)(2U * band + 1U) * (2U * band + 1U);
    }
    for (size_t index = 0U; index < count; index++) {
        rotation->coefficients[index] = (float)blocks[index];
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
