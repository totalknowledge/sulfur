#include <sulfur/audio.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/coordinate.h>

#include <math.h>

static bool finite_vector(sulfur_vec3d vector)
{
    return isfinite(vector.x) && isfinite(vector.y) && isfinite(vector.z);
}

sulfur_audio_listener sulfur_audio_listener_default(void)
{
    return (sulfur_audio_listener){
        .position = sulfur_vec3d_make(0.0, 0.0, 0.0),
        .orientation = sulfur_quatd_identity(),
        .loudspeaker_distance = 1.0,
    };
}

sulfur_status sulfur_audio_listener_validate(const sulfur_audio_listener *listener)
{
    sulfur_quatd unit;
    if (listener == NULL || !finite_vector(listener->position) || !isfinite(listener->loudspeaker_distance) ||
        listener->loudspeaker_distance <= 0.0 || !isfinite(listener->orientation.x) ||
        !isfinite(listener->orientation.y) || !isfinite(listener->orientation.z) ||
        !isfinite(listener->orientation.w) ||
        sulfur_quatd_normalize(listener->orientation, &unit) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_listener_locate(const sulfur_audio_listener *listener, sulfur_vec3d point,
                                           sulfur_audio_polar *polar)
{
    if (polar == NULL || !finite_vector(point) || sulfur_audio_listener_validate(listener) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd orientation;
    sulfur_quatd_normalize(listener->orientation, &orientation);
    sulfur_vec3d heard;
    sulfur_quatd_rotate_vec3(sulfur_quatd_conjugate(orientation), sulfur_vec3d_sub(point, listener->position), &heard);
    if (sulfur_vec3d_length_sq(heard) == 0.0) {
        *polar = (sulfur_audio_polar){0};
        return SULFUR_STATUS_SUCCESS;
    }
    const double front_left_up[3] = {-heard.z, -heard.x, heard.y};
    double spherical[3];
    const sulfur_coordinate_system cartesian = {.kind = SULFUR_COORDINATE_CARTESIAN_3D};
    const sulfur_coordinate_system radius_inclination_azimuth = {.kind = SULFUR_COORDINATE_SPHERICAL};
    sulfur_status status =
        sulfur_coordinate_convert_f64(&cartesian, &radius_inclination_azimuth, front_left_up, spherical);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *polar = (sulfur_audio_polar){
        .azimuth_degrees = sulfur_math_rad_to_deg_f64(spherical[2]),
        .elevation_degrees = 90.0 - sulfur_math_rad_to_deg_f64(spherical[1]),
        .distance = spherical[0] / listener->loudspeaker_distance,
    };
    return SULFUR_STATUS_SUCCESS;
}

static double ellipsoid_reach(double front, double back, double cosine)
{
    double semi_major = (front + back) / 2.0;
    double focus_offset = (front - back) / 2.0;
    double denominator = semi_major - focus_offset * cosine;
    if (denominator <= 0.0) {
        return cosine > 0.0 ? front : back;
    }
    return front * back / denominator;
}

sulfur_status sulfur_audio_listener_attenuation(const sulfur_audio_listener *listener,
                                                const sulfur_audio_sound_spatial *spatial, float *gain)
{
    if (spatial == NULL || gain == NULL || sulfur_audio_listener_validate(listener) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d source = sulfur_vec3d_make(spatial->position[0], spatial->position[1], spatial->position[2]);
    sulfur_vec3d facing;
    if (sulfur_vec3d_normalize(sulfur_vec3d_make(spatial->direction[0], spatial->direction[1], spatial->direction[2]),
                               &facing) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d toward_listener = sulfur_vec3d_sub(listener->position, source);
    double distance = sulfur_vec3d_length(toward_listener);
    double cosine = distance > 0.0 ? sulfur_vec3d_dot(toward_listener, facing) / distance : 1.0;
    double inner = ellipsoid_reach(spatial->min_front, spatial->min_back, cosine);
    double outer = ellipsoid_reach(spatial->max_front, spatial->max_back, cosine);
    if (distance <= inner) {
        *gain = 1.0f;
    } else if (distance >= outer) {
        *gain = 0.0f;
    } else {
        double decibels = -20.0 * (distance - inner) / (outer - inner);
        *gain = (float)pow(10.0, decibels / 20.0);
    }
    return SULFUR_STATUS_SUCCESS;
}
