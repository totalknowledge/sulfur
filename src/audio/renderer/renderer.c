#include "renderer_internal.h"

#include <sulfur/audio/ambisonics.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct rendered_element {
    sulfur_audio_element *element;
    sulfur_audio_layout input_layout;
    float previous_gain;
    float previous_speaker_gains[SULFUR_AUDIO_MAX_CHANNELS];
    bool primed;
    sulfur_quatd previous_orientation;
    motion_line motion;
} rendered_element;

struct sulfur_audio_renderer {
    sulfur_audio_layout layout;
    sulfur_audio_listener listener;
    uint32_t sample_rate;
    rendered_element *elements;
    size_t element_count;
    size_t element_capacity;
    float *input_samples;
    float *delayed_samples;
    sulfur_audio_motion motion;
    bool motion_enabled;
    float *decoders;
    sulfur_audio_buffer *mix;
    sulfur_audio_buffer_view mix_view;
};

static size_t decoder_offset(const sulfur_audio_layout *layout, uint32_t order)
{
    size_t channels = 0U;
    for (uint32_t band = 0U; band < order; band++) {
        channels += (size_t)(band + 1U) * (band + 1U);
    }
    return channels * (layout == NULL ? 0U : layout->speaker_count);
}

static sulfur_status prepare_decoders(const sulfur_audio_layout *layout, float *decoders)
{
    float panning[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_status status = ambisonics_decoder_accumulate(layout, SULFUR_AUDIO_AMBISONICS_MAX_ORDER, panning);
    for (uint32_t order = 0U; status == SULFUR_STATUS_SUCCESS && order <= SULFUR_AUDIO_AMBISONICS_MAX_ORDER;
         order++) {
        ambisonics_decoder_from_panning(layout, panning, SULFUR_AUDIO_AMBISONICS_MAX_ORDER, order,
                                        decoders + decoder_offset(layout, order));
    }
    return status;
}

sulfur_status sulfur_audio_renderer_create(const sulfur_audio_layout *layout, uint32_t sample_rate,
                                           size_t element_capacity, sulfur_audio_renderer **renderer)
{
    if (renderer != NULL) {
        *renderer = NULL;
    }
    if (renderer == NULL || sample_rate == 0U || element_capacity == 0U ||
        sulfur_audio_layout_validate(layout) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element_capacity > SIZE_MAX / sizeof(rendered_element)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_renderer *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->elements = calloc(element_capacity, sizeof(*created->elements));
    created->input_samples = calloc((size_t)SULFUR_AUDIO_MAX_CHANNELS * RENDER_CHUNK_FRAMES, sizeof(float));
    created->delayed_samples = calloc(RENDER_CHUNK_FRAMES, sizeof(float));
    created->decoders = calloc(decoder_offset(layout, SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1U), sizeof(float));
    sulfur_audio_format mix_format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                      .layout = SULFUR_AUDIO_PLANAR,
                                      .sample_rate = sample_rate};
    sulfur_audio_layout_fill_format(layout, &mix_format);
    sulfur_status status = created->elements == NULL || created->input_samples == NULL ||
                                   created->delayed_samples == NULL || created->decoders == NULL
                               ? SULFUR_STATUS_ALLOCATION_FAILED
                               : sulfur_audio_buffer_create(&mix_format, RENDER_CHUNK_FRAMES, &created->mix);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare_decoders(layout, created->decoders);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_audio_buffer_destroy(created->mix);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created->decoders);
        free(created->delayed_samples);
        free(created->input_samples);
        free(created->elements);
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->mix, &created->mix_view);
    created->layout = *layout;
    created->listener = sulfur_audio_listener_default();
    created->motion = sulfur_audio_motion_default();
    created->sample_rate = sample_rate;
    created->element_capacity = element_capacity;
    *renderer = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_renderer_destroy(sulfur_audio_renderer *renderer)
{
    if (renderer == NULL) {
        return;
    }
    sulfur_audio_renderer_disable_motion(renderer);
    sulfur_audio_buffer_destroy(renderer->mix);
    free(renderer->decoders);
    free(renderer->delayed_samples);
    free(renderer->input_samples);
    free(renderer->elements);
    free(renderer);
}

sulfur_status sulfur_audio_renderer_get_layout(const sulfur_audio_renderer *renderer, sulfur_audio_layout *layout)
{
    if (renderer == NULL || layout == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *layout = renderer->layout;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_listener(sulfur_audio_renderer *renderer, const sulfur_audio_listener *listener)
{
    if (renderer == NULL || sulfur_audio_listener_validate(listener) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    renderer->listener = *listener;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_listener(const sulfur_audio_renderer *renderer, sulfur_audio_listener *listener)
{
    if (renderer == NULL || listener == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *listener = renderer->listener;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_add(sulfur_audio_renderer *renderer, sulfur_audio_element *element)
{
    if (renderer == NULL || element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < renderer->element_count; index++) {
        if (renderer->elements[index].element == element) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_audio_element_kind kind;
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_format format;
    sulfur_audio_element_get_kind(element, &kind);
    sulfur_audio_element_get_sound(element, &sound);
    sulfur_audio_sound_get_format(sound, &format);
    rendered_element added = {.element = element};
    if (format.sample_rate != renderer->sample_rate ||
        (kind == SULFUR_AUDIO_ELEMENT_CHANNEL_BASED &&
         sulfur_audio_layout_from_format(&format, &added.input_layout) != SULFUR_STATUS_SUCCESS)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (renderer->element_count == renderer->element_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    added.motion = renderer->elements[renderer->element_count].motion;
    motion_line_reset(&added.motion);
    renderer->elements[renderer->element_count++] = added;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_remove(sulfur_audio_renderer *renderer, sulfur_audio_element *element)
{
    if (renderer == NULL || element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < renderer->element_count; index++) {
        if (renderer->elements[index].element == element) {
            motion_line released = renderer->elements[index].motion;
            memmove(&renderer->elements[index], &renderer->elements[index + 1U],
                    (renderer->element_count - index - 1U) * sizeof(renderer->elements[0]));
            renderer->element_count--;
            renderer->elements[renderer->element_count].motion = released;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_renderer_element_count(const sulfur_audio_renderer *renderer, size_t *count)
{
    if (renderer == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = renderer->element_count;
    return SULFUR_STATUS_SUCCESS;
}

static bool matching_speaker(const sulfur_audio_layout *layout, sulfur_audio_channel channel, uint32_t *speaker)
{
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        if (layout->speakers[index].channel == channel) {
            *speaker = index;
            return true;
        }
    }
    return false;
}

static const float top_back_fold_gain = 0.707f;

static bool folds_into_top_front(const sulfur_audio_layout *output, sulfur_audio_channel channel, uint32_t *speaker)
{
    uint32_t unused = 0U;
    if (matching_speaker(output, SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT, &unused) ||
        matching_speaker(output, SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, &unused)) {
        return false;
    }
    if (channel == SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT) {
        return matching_speaker(output, SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, speaker);
    }
    if (channel == SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT) {
        return matching_speaker(output, SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, speaker);
    }
    return false;
}

static void channel_gains(const sulfur_audio_layout *output, const sulfur_audio_speaker *input,
                          float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    uint32_t speaker = 0U;
    if (matching_speaker(output, input->channel, &speaker)) {
        memset(gains, 0, output->speaker_count * sizeof(gains[0]));
        gains[speaker] = 1.0f;
        return;
    }
    if (folds_into_top_front(output, input->channel, &speaker)) {
        memset(gains, 0, output->speaker_count * sizeof(gains[0]));
        gains[speaker] = top_back_fold_gain;
        return;
    }
    if (sulfur_audio_layout_is_low_frequency(input)) {
        memset(gains, 0, output->speaker_count * sizeof(gains[0]));
        if (matching_speaker(output, SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, &speaker)) {
            gains[speaker] = 1.0f;
        }
        return;
    }
    sulfur_audio_layout_pan(output, input->azimuth_degrees, input->elevation_degrees, gains);
}

static void accumulate(const float *input, size_t frames, float start_gain, float end_gain, float *output)
{
    if (start_gain == end_gain) {
        for (size_t frame = 0U; frame < frames; frame++) {
            output[frame] += input[frame] * end_gain;
        }
        return;
    }
    float step = (end_gain - start_gain) / (float)frames;
    for (size_t frame = 0U; frame < frames; frame++) {
        output[frame] += input[frame] * (start_gain + step * (float)(frame + 1U));
    }
}

static void object_gains(const sulfur_audio_renderer *renderer, const sulfur_audio_element *element,
                         const sulfur_audio_sound *sound, float gain, float gains[SULFUR_AUDIO_MAX_CHANNELS],
                         double *travel_distance)
{
    bool follows_sound = false;
    sulfur_audio_polar position = {0};
    sulfur_audio_element_get_follows_sound(element, &follows_sound);
    *travel_distance = 0.0;
    if (follows_sound) {
        sulfur_audio_sound_spatial spatial;
        float attenuation = 0.0f;
        sulfur_audio_sound_get_spatial(sound, &spatial);
        sulfur_audio_listener_attenuation(&renderer->listener, &spatial, &attenuation);
        gain *= attenuation;
        if (spatial.spatialize) {
            sulfur_audio_listener_locate(
                &renderer->listener, sulfur_vec3d_make(spatial.position[0], spatial.position[1], spatial.position[2]),
                &position);
            *travel_distance = position.distance * renderer->listener.loudspeaker_distance;
        }
    } else {
        sulfur_audio_element_get_position(element, &position);
        *travel_distance = position.distance * renderer->listener.loudspeaker_distance;
    }
    sulfur_audio_layout_pan_position(&renderer->layout, &position, gains);
    for (uint32_t speaker = 0U; speaker < renderer->layout.speaker_count; speaker++) {
        gains[speaker] *= gain;
    }
}

static void render_object(sulfur_audio_renderer *renderer, rendered_element *rendered, const sulfur_audio_sound *sound,
                          float gain, const float *input, const sulfur_audio_buffer_view *mix)
{
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    double travel_distance = 0.0;
    object_gains(renderer, rendered->element, sound, gain, gains, &travel_distance);
    if (renderer->motion_enabled) {
        double delay_frames = renderer->motion.doppler_factor * travel_distance / renderer->motion.speed_of_sound *
                              (double)renderer->sample_rate;
        motion_line_process(&rendered->motion, input, renderer->delayed_samples, mix->frames, delay_frames);
        input = renderer->delayed_samples;
    }
    if (!rendered->primed) {
        memcpy(rendered->previous_speaker_gains, gains, renderer->layout.speaker_count * sizeof(gains[0]));
        rendered->primed = true;
    }
    for (uint32_t speaker = 0U; speaker < renderer->layout.speaker_count; speaker++) {
        float start_gain = rendered->previous_speaker_gains[speaker];
        if (start_gain != 0.0f || gains[speaker] != 0.0f) {
            accumulate(input, mix->frames, start_gain, gains[speaker], mix->planes[speaker]);
        }
        rendered->previous_speaker_gains[speaker] = gains[speaker];
    }
}

static void scene_matrix(const sulfur_audio_renderer *renderer, uint32_t order,
                         sulfur_audio_ambisonics_normalization normalization, sulfur_quatd orientation, float gain,
                         float *matrix)
{
    uint32_t speaker_count = renderer->layout.speaker_count;
    uint32_t channel_count = (order + 1U) * (order + 1U);
    const float *decoder = renderer->decoders + decoder_offset(&renderer->layout, order);
    sulfur_audio_ambisonics_rotation rotation;
    sulfur_audio_ambisonics_rotation_create(order, orientation, &rotation);
    for (uint32_t speaker = 0U; speaker < speaker_count; speaker++) {
        const float *row = decoder + (size_t)speaker * channel_count;
        float *turned = matrix + (size_t)speaker * channel_count;
        turned[0] = row[0];
        size_t offset = 1U;
        for (uint32_t band = 1U; band <= order; band++) {
            uint32_t width = 2U * band + 1U;
            uint32_t first_channel = band * band;
            for (uint32_t column = 0U; column < width; column++) {
                float sum = 0.0f;
                for (uint32_t inner = 0U; inner < width; inner++) {
                    sum += row[first_channel + inner] * rotation.coefficients[offset + inner * width + column];
                }
                turned[first_channel + column] = sum;
            }
            offset += (size_t)width * width;
        }
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            float conversion = 1.0f;
            sulfur_audio_ambisonics_normalization_gain(channel, normalization, SULFUR_AUDIO_AMBISONICS_SN3D,
                                                       &conversion);
            turned[channel] *= conversion * gain;
        }
    }
}

static void render_scene(sulfur_audio_renderer *renderer, rendered_element *rendered, float gain,
                         const sulfur_audio_buffer_view *input, const sulfur_audio_buffer_view *mix)
{
    uint32_t order = 0U;
    sulfur_audio_ambisonics_normalization normalization = SULFUR_AUDIO_AMBISONICS_SN3D;
    sulfur_quatd orientation = sulfur_quatd_identity();
    sulfur_audio_element_get_ambisonics(rendered->element, &order, &normalization);
    sulfur_audio_element_get_orientation(rendered->element, &orientation);
    if (!rendered->primed) {
        rendered->previous_gain = gain;
        rendered->previous_orientation = orientation;
        rendered->primed = true;
    }
    uint32_t channel_count = (order + 1U) * (order + 1U);
    float current[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    float previous[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    scene_matrix(renderer, order, normalization, orientation, gain, current);
    bool steady = rendered->previous_gain == gain &&
                  memcmp(&rendered->previous_orientation, &orientation, sizeof(orientation)) == 0;
    if (!steady) {
        scene_matrix(renderer, order, normalization, rendered->previous_orientation, rendered->previous_gain,
                     previous);
    }
    for (uint32_t speaker = 0U; speaker < renderer->layout.speaker_count; speaker++) {
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            size_t index = (size_t)speaker * channel_count + channel;
            float start = steady ? current[index] : previous[index];
            if (start != 0.0f || current[index] != 0.0f) {
                accumulate(input->planes[channel], mix->frames, start, current[index], mix->planes[speaker]);
            }
        }
    }
    rendered->previous_gain = gain;
    rendered->previous_orientation = orientation;
}

static sulfur_status render_element(sulfur_audio_renderer *renderer, rendered_element *rendered, uint64_t frame,
                                    const sulfur_audio_buffer_view *mix)
{
    sulfur_audio_sound *sound = NULL;
    float gain = 1.0f;
    sulfur_audio_element_get_sound(rendered->element, &sound);
    sulfur_audio_element_get_gain(rendered->element, &gain);
    sulfur_audio_buffer_view input = {.frames = mix->frames};
    sulfur_audio_sound_get_format(sound, &input.format);
    input.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    input.format.layout = SULFUR_AUDIO_PLANAR;
    for (uint32_t channel = 0U; channel < input.format.channel_count; channel++) {
        input.planes[channel] = &renderer->input_samples[(size_t)channel * RENDER_CHUNK_FRAMES];
    }
    sulfur_status status = sulfur_audio_sound_render(sound, frame, &input);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_element_kind kind;
    sulfur_audio_element_get_kind(rendered->element, &kind);
    if (kind == SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        render_object(renderer, rendered, sound, gain, input.planes[0], mix);
        return SULFUR_STATUS_SUCCESS;
    }
    if (kind == SULFUR_AUDIO_ELEMENT_SCENE_BASED) {
        render_scene(renderer, rendered, gain, &input, mix);
        return SULFUR_STATUS_SUCCESS;
    }
    float start_gain = rendered->primed ? rendered->previous_gain : gain;
    rendered->previous_gain = gain;
    rendered->primed = true;
    if (start_gain == 0.0f && gain == 0.0f) {
        return SULFUR_STATUS_SUCCESS;
    }
    float speaker_gains[SULFUR_AUDIO_MAX_CHANNELS];
    for (uint32_t channel = 0U; channel < input.format.channel_count; channel++) {
        channel_gains(&renderer->layout, &rendered->input_layout.speakers[channel], speaker_gains);
        for (uint32_t speaker = 0U; speaker < renderer->layout.speaker_count; speaker++) {
            if (speaker_gains[speaker] != 0.0f) {
                accumulate(input.planes[channel], mix->frames, start_gain * speaker_gains[speaker],
                           gain * speaker_gains[speaker], mix->planes[speaker]);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_render(sulfur_audio_renderer *renderer, uint64_t frame,
                                           const sulfur_audio_buffer_view *destination)
{
    if (renderer == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (destination->format.sample_rate != renderer->sample_rate ||
        destination->format.channel_count != renderer->mix_view.format.channel_count ||
        memcmp(destination->format.channels, renderer->mix_view.format.channels,
               destination->format.channel_count * sizeof(destination->format.channels[0])) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (destination->frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    for (size_t done = 0U; done < destination->frames;) {
        size_t frames = destination->frames - done < RENDER_CHUNK_FRAMES ? destination->frames - done
                                                                           : RENDER_CHUNK_FRAMES;
        sulfur_audio_buffer_view mix;
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view_slice(&renderer->mix_view, 0U, frames, &mix);
        sulfur_audio_buffer_view_slice(destination, done, frames, &part);
        sulfur_audio_buffer_view_silence(&mix);
        for (size_t index = 0U; index < renderer->element_count; index++) {
            status = render_element(renderer, &renderer->elements[index], frame + done, &mix);
            if (first_failure == SULFUR_STATUS_SUCCESS) {
                first_failure = status;
            }
        }
        sulfur_audio_buffer_view_convert(&mix, &part);
        done += frames;
    }
    return first_failure;
}

static bool valid_motion(const sulfur_audio_motion *motion)
{
    return motion != NULL && isfinite(motion->speed_of_sound) && motion->speed_of_sound > 0.0 &&
           isfinite(motion->doppler_factor) && motion->doppler_factor >= 0.0 && isfinite(motion->max_delay_seconds) &&
           motion->max_delay_seconds >= 0.0 && motion->max_delay_seconds <= 60.0;
}

sulfur_status sulfur_audio_renderer_enable_motion(sulfur_audio_renderer *renderer, const sulfur_audio_motion *motion)
{
    if (renderer == NULL || !valid_motion(motion)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t max_delay_frames = (size_t)ceil(motion->max_delay_seconds * (double)renderer->sample_rate);
    motion_line *lines = calloc(renderer->element_capacity, sizeof(*lines));
    if (lines == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t index = 0U; index < renderer->element_capacity; index++) {
        sulfur_status status = motion_line_create(max_delay_frames, &lines[index]);
        if (status != SULFUR_STATUS_SUCCESS) {
            for (size_t created = 0U; created < index; created++) {
                motion_line_destroy(&lines[created]);
            }
            free(lines);
            return status;
        }
    }
    sulfur_audio_renderer_disable_motion(renderer);
    for (size_t index = 0U; index < renderer->element_capacity; index++) {
        renderer->elements[index].motion = lines[index];
    }
    free(lines);
    renderer->motion = *motion;
    renderer->motion_enabled = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_disable_motion(sulfur_audio_renderer *renderer)
{
    if (renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (renderer->motion_enabled) {
        for (size_t index = 0U; index < renderer->element_capacity; index++) {
            motion_line_destroy(&renderer->elements[index].motion);
        }
    }
    renderer->motion_enabled = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_motion(const sulfur_audio_renderer *renderer, sulfur_audio_motion *motion,
                                               bool *enabled)
{
    if (renderer == NULL || motion == NULL || enabled == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *motion = renderer->motion;
    *enabled = renderer->motion_enabled;
    return SULFUR_STATUS_SUCCESS;
}
