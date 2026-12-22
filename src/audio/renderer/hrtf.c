#include <sulfur/audio/hrtf.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    INTERPOLATION_NEIGHBOURS = 3,
    NEIGHBOUR_CANDIDATES = 8,
    MINIMUM_RESPONSE_FRAMES = 64,
    PINNA_ECHOES = 5,
    LEADING_FRAMES = 2,
};

static const double onset_threshold = 0.1;
static const double tie_tolerance = 1e-9;
static const double response_seconds = 0.005;
static const double pinna_reference_rate = 44100.0;
static const double pinna_reflections[PINNA_ECHOES] = {0.5, -1.0, 0.5, -0.25, 0.25};
static const double pinna_spread[PINNA_ECHOES] = {1.0, 5.0, 5.0, 5.0, 5.0};
static const double pinna_offset[PINNA_ECHOES] = {2.0, 4.0, 7.0, 11.0, 13.0};
static const double pinna_elevation_scale[PINNA_ECHOES] = {1.0, 0.5, 0.5, 0.5, 0.5};

typedef struct measured_ear {
    float *aligned;
    double onset_frames;
} measured_ear;

struct sulfur_audio_hrtf {
    sulfur_audio_hrtf_information info;
    sulfur_audio_polar *directions;
    sulfur_vec3d *unit_directions;
    float *left;
    float *right;
    float *aligned;
    double *onsets;
};

static sulfur_vec3d front_left_up(double azimuth_degrees, double elevation_degrees)
{
    double azimuth = sulfur_math_deg_to_rad_f64(azimuth_degrees);
    double elevation = sulfur_math_deg_to_rad_f64(elevation_degrees);
    return sulfur_vec3d_make(cos(elevation) * cos(azimuth), cos(elevation) * sin(azimuth), sin(elevation));
}

sulfur_audio_spherical_head sulfur_audio_spherical_head_default(void)
{
    return (sulfur_audio_spherical_head){
        .head_radius_meters = 0.0875,
        .speed_of_sound = 343.0,
        .ear_azimuth_degrees = 100.0,
        .minimum_shadow = 0.1,
        .shadow_angle_degrees = 150.0,
        .pinna_echoes = true,
    };
}

void sulfur_audio_hrtf_destroy(sulfur_audio_hrtf *hrtf)
{
    if (hrtf == NULL) {
        return;
    }
    free(hrtf->onsets);
    free(hrtf->aligned);
    free(hrtf->right);
    free(hrtf->left);
    free(hrtf->unit_directions);
    free(hrtf->directions);
    free(hrtf);
}

static bool valid_desc(const sulfur_audio_hrir_set_description *desc)
{
    if (desc == NULL || desc->sample_rate == 0U || desc->measurement_count == 0U || desc->response_frames == 0U ||
        desc->response_frames > SULFUR_AUDIO_HRIR_MAX_FRAMES ||
        desc->directions == NULL || desc->left == NULL || desc->right == NULL) {
        return false;
    }
    for (uint32_t index = 0U; index < desc->measurement_count; index++) {
        const sulfur_audio_polar *direction = &desc->directions[index];
        if (!isfinite(direction->azimuth_degrees) || !isfinite(direction->elevation_degrees) ||
            direction->elevation_degrees < -90.0 || direction->elevation_degrees > 90.0) {
            return false;
        }
    }
    size_t samples = (size_t)desc->measurement_count * desc->response_frames;
    for (size_t index = 0U; index < samples; index++) {
        if (!isfinite(desc->left[index]) || !isfinite(desc->right[index])) {
            return false;
        }
    }
    return true;
}

static double onset_of(const float *response, uint32_t frames)
{
    float peak = 0.0f;
    for (uint32_t frame = 0U; frame < frames; frame++) {
        peak = fmaxf(peak, fabsf(response[frame]));
    }
    if (peak == 0.0f) {
        return 0.0;
    }
    for (uint32_t frame = 0U; frame < frames; frame++) {
        if (fabsf(response[frame]) >= (float)onset_threshold * peak) {
            return frame > LEADING_FRAMES ? (double)(frame - LEADING_FRAMES) : 0.0;
        }
    }
    return 0.0;
}

static void align(const float *response, uint32_t frames, double onset, float *aligned)
{
    uint32_t shift = (uint32_t)onset;
    memset(aligned, 0, frames * sizeof(float));
    memcpy(aligned, response + shift, (frames - shift) * sizeof(float));
}

sulfur_status sulfur_audio_hrtf_create(const sulfur_audio_hrir_set_description *desc, sulfur_audio_hrtf **hrtf)
{
    if (hrtf != NULL) {
        *hrtf = NULL;
    }
    if (hrtf == NULL || !valid_desc(desc)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t count = desc->measurement_count;
    size_t frames = desc->response_frames;
    if (frames > SIZE_MAX / sizeof(float) / count / 2U) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_hrtf *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->directions = calloc(count, sizeof(*created->directions));
    created->unit_directions = calloc(count, sizeof(*created->unit_directions));
    created->left = calloc(count * frames, sizeof(float));
    created->right = calloc(count * frames, sizeof(float));
    created->aligned = calloc(2U * count * frames, sizeof(float));
    created->onsets = calloc(2U * count, sizeof(double));
    if (created->directions == NULL || created->unit_directions == NULL || created->left == NULL ||
        created->right == NULL || created->aligned == NULL || created->onsets == NULL) {
        sulfur_audio_hrtf_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->info = (sulfur_audio_hrtf_information){desc->sample_rate, desc->measurement_count, desc->response_frames};
    memcpy(created->left, desc->left, count * frames * sizeof(float));
    memcpy(created->right, desc->right, count * frames * sizeof(float));
    for (size_t index = 0U; index < count; index++) {
        created->directions[index] = desc->directions[index];
        created->directions[index].distance = 1.0;
        created->unit_directions[index] =
            front_left_up(desc->directions[index].azimuth_degrees, desc->directions[index].elevation_degrees);
        const float *ears[2] = {created->left + index * frames, created->right + index * frames};
        for (size_t ear = 0U; ear < 2U; ear++) {
            double onset = onset_of(ears[ear], (uint32_t)frames);
            created->onsets[index * 2U + ear] = onset;
            align(ears[ear], (uint32_t)frames, onset, created->aligned + (index * 2U + ear) * frames);
        }
    }
    *hrtf = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_hrtf_get_information(const sulfur_audio_hrtf *hrtf, sulfur_audio_hrtf_information *info)
{
    if (hrtf == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = hrtf->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_hrtf_get_measurement(const sulfur_audio_hrtf *hrtf, uint32_t index,
                                                sulfur_audio_polar *direction, const float **left,
                                                const float **right)
{
    if (hrtf == NULL || direction == NULL || left == NULL || right == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= hrtf->info.measurement_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t offset = (size_t)index * hrtf->info.response_frames;
    *direction = hrtf->directions[index];
    *left = hrtf->left + offset;
    *right = hrtf->right + offset;
    return SULFUR_STATUS_SUCCESS;
}

static float sample_at(const float *response, int64_t index, uint32_t frames)
{
    return index < 0 || index >= (int64_t)frames ? 0.0f : response[index];
}

static void delayed(const float *aligned, uint32_t frames, double delay, float *output, size_t output_frames)
{
    for (size_t frame = 0U; frame < output_frames; frame++) {
        double position = (double)frame - delay;
        double whole = floor(position);
        int64_t index = (int64_t)whole;
        float fraction = (float)(position - whole);
        float before = sample_at(aligned, index - 1, frames);
        float first = sample_at(aligned, index, frames);
        float second = sample_at(aligned, index + 1, frames);
        float after = sample_at(aligned, index + 2, frames);
        float slope_first = 0.5f * (second - before);
        float slope_second = 0.5f * (after - first);
        float difference = first - second;
        float cubic = slope_first + slope_second + 2.0f * difference;
        float quadratic = -(difference + slope_first + cubic);
        output[frame] = ((cubic * fraction + quadratic) * fraction + slope_first) * fraction + first;
    }
}

sulfur_status sulfur_audio_hrtf_interpolate(const sulfur_audio_hrtf *hrtf, double azimuth_degrees,
                                            double elevation_degrees, float *left, float *right, size_t frames)
{
    if (hrtf == NULL || left == NULL || right == NULL || !isfinite(azimuth_degrees) ||
        !isfinite(elevation_degrees) || frames == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d target = front_left_up(azimuth_degrees, fmin(fmax(elevation_degrees, -90.0), 90.0));
    uint32_t nearest[NEIGHBOUR_CANDIDATES] = {0};
    double angles[NEIGHBOUR_CANDIDATES];
    uint32_t found = 0U;
    for (uint32_t index = 0U; index < hrtf->info.measurement_count; index++) {
        double cosine = fmin(fmax(sulfur_vec3d_dot(target, hrtf->unit_directions[index]), -1.0), 1.0);
        double angle = acos(cosine);
        uint32_t position = found < NEIGHBOUR_CANDIDATES ? found++ : NEIGHBOUR_CANDIDATES;
        while (position > 0U && angles[position - 1U] > angle) {
            if (position < NEIGHBOUR_CANDIDATES) {
                angles[position] = angles[position - 1U];
                nearest[position] = nearest[position - 1U];
            }
            position--;
        }
        if (position < NEIGHBOUR_CANDIDATES) {
            angles[position] = angle;
            nearest[position] = index;
        }
    }
    uint32_t last = found < INTERPOLATION_NEIGHBOURS ? found - 1U : INTERPOLATION_NEIGHBOURS - 1U;
    while (last + 1U < found && angles[last + 1U] - angles[last] < tie_tolerance) {
        last++;
    }
    while (last > 0U && angles[0] < tie_tolerance && angles[last] >= tie_tolerance) {
        last--;
    }
    found = last + 1U;
    double weights[NEIGHBOUR_CANDIDATES] = {0};
    double total = 0.0;
    for (uint32_t neighbour = 0U; neighbour < found; neighbour++) {
        weights[neighbour] = angles[0] < tie_tolerance ? 1.0 : 1.0 / angles[neighbour];
        total += weights[neighbour];
    }
    uint32_t response_frames = hrtf->info.response_frames;
    float *outputs[2] = {left, right};
    for (size_t ear = 0U; ear < 2U; ear++) {
        float blended[SULFUR_AUDIO_HRIR_MAX_FRAMES];
        uint32_t blend_frames = response_frames;
        memset(blended, 0, blend_frames * sizeof(float));
        double onset = 0.0;
        for (uint32_t neighbour = 0U; neighbour < found; neighbour++) {
            double weight = weights[neighbour] / total;
            if (weight == 0.0) {
                continue;
            }
            const float *aligned = hrtf->aligned + ((size_t)nearest[neighbour] * 2U + ear) * response_frames;
            for (uint32_t frame = 0U; frame < blend_frames; frame++) {
                blended[frame] += (float)weight * aligned[frame];
            }
            onset += weight * hrtf->onsets[nearest[neighbour] * 2U + ear];
        }
        delayed(blended, blend_frames, onset, outputs[ear], frames);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_head(const sulfur_audio_spherical_head *head)
{
    return head != NULL && isfinite(head->head_radius_meters) && head->head_radius_meters > 0.0 &&
           head->head_radius_meters < 1.0 && isfinite(head->speed_of_sound) && head->speed_of_sound > 0.0 &&
           isfinite(head->ear_azimuth_degrees) && head->ear_azimuth_degrees > 0.0 &&
           head->ear_azimuth_degrees < 180.0 && isfinite(head->minimum_shadow) && head->minimum_shadow > 0.0 &&
           head->minimum_shadow <= 1.0 && isfinite(head->shadow_angle_degrees) &&
           head->shadow_angle_degrees > 90.0 && head->shadow_angle_degrees <= 180.0;
}

static void add_impulse(float *response, uint32_t frames, double position, double amplitude)
{
    double whole = floor(position);
    double fraction = position - whole;
    int64_t index = (int64_t)whole;
    if (index >= 0 && index < (int64_t)frames) {
        response[index] += (float)(amplitude * (1.0 - fraction));
    }
    if (index + 1 >= 0 && index + 1 < (int64_t)frames) {
        response[index + 1] += (float)(amplitude * fraction);
    }
}

static void spherical_ear(const sulfur_audio_spherical_head *head, uint32_t sample_rate, sulfur_vec3d source,
                          double elevation_degrees, double ear_side, float *response, uint32_t frames)
{
    sulfur_vec3d ear = front_left_up(ear_side * head->ear_azimuth_degrees, 0.0);
    double incidence = acos(fmin(fmax(sulfur_vec3d_dot(source, ear), -1.0), 1.0));
    double travel_seconds = head->head_radius_meters / head->speed_of_sound;
    double arrival = incidence < SULFUR_MATH_PI_F64 / 2.0
                         ? travel_seconds * (1.0 - cos(incidence))
                         : travel_seconds * (1.0 + incidence - SULFUR_MATH_PI_F64 / 2.0);
    double shadow_angle = sulfur_math_deg_to_rad_f64(head->shadow_angle_degrees);
    double shadow = (1.0 + head->minimum_shadow / 2.0) +
                    (1.0 - head->minimum_shadow / 2.0) * cos(incidence / shadow_angle * SULFUR_MATH_PI_F64);
    double ratio = (double)sample_rate * travel_seconds;
    double feed = (1.0 + shadow * ratio) / (1.0 + ratio);
    double feed_delayed = (1.0 - shadow * ratio) / (1.0 + ratio);
    double feedback = (1.0 - ratio) / (1.0 + ratio);

    float excitation[SULFUR_AUDIO_HRIR_MAX_FRAMES];
    memset(excitation, 0, frames * sizeof(float));
    double start = LEADING_FRAMES + arrival * (double)sample_rate;
    add_impulse(excitation, frames, start, 1.0);
    if (head->pinna_echoes) {
        double lateral = sulfur_math_rad_to_deg_f64(asin(fmin(fmax(sulfur_vec3d_dot(source, ear), -1.0), 1.0)));
        double rate_scale = (double)sample_rate / pinna_reference_rate;
        for (uint32_t echo = 0U; echo < PINNA_ECHOES; echo++) {
            double delay = pinna_spread[echo] * cos(sulfur_math_deg_to_rad_f64(lateral) / 2.0) *
                               sin(sulfur_math_deg_to_rad_f64(pinna_elevation_scale[echo] *
                                                              (90.0 - elevation_degrees))) +
                           pinna_offset[echo];
            add_impulse(excitation, frames, start + fabs(delay) * rate_scale, pinna_reflections[echo]);
        }
    }
    double previous_input = 0.0;
    double previous_output = 0.0;
    for (uint32_t frame = 0U; frame < frames; frame++) {
        double input = excitation[frame];
        double output = feed * input + feed_delayed * previous_input - feedback * previous_output;
        response[frame] = (float)output;
        previous_input = input;
        previous_output = output;
    }
}

sulfur_status sulfur_audio_hrtf_create_spherical_head(const sulfur_audio_spherical_head *head, uint32_t sample_rate,
                                                      sulfur_audio_hrtf **hrtf)
{
    if (hrtf != NULL) {
        *hrtf = NULL;
    }
    if (hrtf == NULL || !valid_head(head) || sample_rate < 8000U || sample_rate > 384000U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t frames = MINIMUM_RESPONSE_FRAMES;
    while ((double)frames < response_seconds * sample_rate) {
        frames *= 2U;
    }
    uint32_t count = 0U;
    for (int32_t elevation = -80; elevation <= 90; elevation += 10) {
        count += elevation == 90 ? 1U : (uint32_t)fmax(1.0, round(72.0 * cos(sulfur_math_deg_to_rad_f64(elevation))));
    }
    sulfur_audio_polar *directions = calloc(count, sizeof(*directions));
    float *left = calloc((size_t)count * frames, sizeof(float));
    float *right = calloc((size_t)count * frames, sizeof(float));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (directions == NULL || left == NULL || right == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        uint32_t index = 0U;
        for (int32_t elevation = -80; elevation <= 90; elevation += 10) {
            uint32_t ring = elevation == 90
                                ? 1U
                                : (uint32_t)fmax(1.0, round(72.0 * cos(sulfur_math_deg_to_rad_f64(elevation))));
            for (uint32_t step = 0U; step < ring; step++) {
                double azimuth = -180.0 + 360.0 * (double)step / ring;
                directions[index] = (sulfur_audio_polar){azimuth, (double)elevation, 1.0};
                sulfur_vec3d source = front_left_up(azimuth, elevation);
                spherical_ear(head, sample_rate, source, elevation, 1.0, left + (size_t)index * frames, frames);
                spherical_ear(head, sample_rate, source, elevation, -1.0, right + (size_t)index * frames, frames);
                index++;
            }
        }
        sulfur_audio_hrir_set_description desc = {sample_rate, count, frames, directions, left, right};
        status = sulfur_audio_hrtf_create(&desc, hrtf);
    }
    free(right);
    free(left);
    free(directions);
    return status;
}
