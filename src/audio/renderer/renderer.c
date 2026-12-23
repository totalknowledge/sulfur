#include "renderer_internal.h"
#include "../dsp_internal.h"
#include "../audio_internal.h"

#include <sulfur/audio/acoustics.h>
#include <sulfur/audio/binaural.h>
#include <sulfur/audio/post.h>
#include <sulfur/audio/reverb.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct rendered_element {
    sulfur_audio_element *element;
    sulfur_audio_gain_bus *bus;
    sulfur_audio_layout input_layout;
    float previous_gain;
    float previous_speaker_gains[SULFUR_AUDIO_MAX_CHANNELS];
    bool primed, motion_bypassed;
    sulfur_quatd previous_orientation;
    motion_line motion, reflection;
    double reflection_delay;
    float reflection_gain;
    float band_gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float band_level;
    bool band_shaped;
    biquad_coefficients band_stages[SULFUR_AUDIO_ACOUSTIC_BANDS];
    biquad_history band_history[SULFUR_AUDIO_ACOUSTIC_BANDS];
} rendered_element;

struct sulfur_audio_gain_bus {
    sulfur_audio_gain_bus *next;
    float gain;
};

struct sulfur_audio_renderer {
    sulfur_audio_layout layout;
    sulfur_audio_listener listener;
    uint32_t sample_rate;
    rendered_element *elements;
    sulfur_audio_gain_bus *buses;
    size_t element_count;
    size_t element_capacity;
    float *input_samples;
    float *delayed_samples;
    float *shaped_samples;
    sulfur_audio_motion motion;
    bool motion_enabled;
    float output_gain;
    float *decoders;
    sulfur_audio_buffer *mix;
    sulfur_audio_buffer_view mix_view;
    binaural_engine *binaural;
    uint32_t field_order;
    uint32_t field_channels;
    sulfur_audio_buffer *field;
    sulfur_audio_buffer_view field_view;
    float *bypass_samples;
    sulfur_quatd head_orientation;
    sulfur_quatd previous_head_orientation;
    bool head_primed;
    sulfur_audio_post_processing post;
    sulfur_audio_limiter *limiter;
    sulfur_audio_reverb *reverb;
    float reflection_samples[RENDER_CHUNK_FRAMES];
    float previous_post_gain;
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

void sulfur_audio_renderer_destroy(sulfur_audio_renderer *renderer)
{
    if (renderer == NULL) {
        return;
    }
    sulfur_audio_renderer_disable_motion(renderer);
    while (renderer->buses != NULL) {
        sulfur_audio_gain_bus *bus = renderer->buses;
        renderer->buses = bus->next;
        free(bus);
    }
    for (size_t index = 0; index < renderer->element_count; ++index)
        motion_line_destroy(&renderer->elements[index].reflection);
    sulfur_audio_reverb_destroy(renderer->reverb);
    sulfur_audio_limiter_destroy(renderer->limiter);
    binaural_engine_destroy(renderer->binaural);
    sulfur_audio_buffer_destroy(renderer->field);
    sulfur_audio_buffer_destroy(renderer->mix);
    free(renderer->bypass_samples);
    free(renderer->decoders);
    free(renderer->delayed_samples);
    free(renderer->shaped_samples);
    free(renderer->input_samples);
    free(renderer->elements);
    free(renderer);
}

static sulfur_status prepare_binaural(sulfur_audio_renderer *renderer, const sulfur_audio_binaural_description *desc)
{
    renderer->field_order = desc->order;
    renderer->field_channels = (desc->order + 1U) * (desc->order + 1U);
    sulfur_audio_format field_format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                        .layout = SULFUR_AUDIO_PLANAR,
                                        .sample_rate = renderer->sample_rate,
                                        .channel_count = renderer->field_channels};
    renderer->bypass_samples = calloc(RENDER_CHUNK_FRAMES, sizeof(float));
    if (renderer->bypass_samples == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_buffer_create(&field_format, RENDER_CHUNK_FRAMES, &renderer->field);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_buffer_get_view(renderer->field, &renderer->field_view);
    return binaural_engine_create(desc->hrtf, desc->order, &renderer->binaural);
}

static sulfur_status create_renderer(const sulfur_audio_layout *layout, uint32_t sample_rate, size_t element_capacity,
                                     const sulfur_audio_binaural_description *binaural, sulfur_audio_renderer **renderer)
{
    if (element_capacity > SIZE_MAX / sizeof(rendered_element)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_renderer *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->layout = *layout;
    created->listener = sulfur_audio_listener_default();
    created->motion = sulfur_audio_motion_default();
    created->sample_rate = sample_rate;
    created->output_gain = 1.0f;
    created->element_capacity = element_capacity;
    created->head_orientation = sulfur_quatd_identity();
    created->post = sulfur_audio_post_processing_default();
    created->previous_post_gain = 1.0f;
    created->previous_head_orientation = created->head_orientation;
    created->elements = calloc(element_capacity, sizeof(*created->elements));
    created->input_samples = calloc((size_t)SULFUR_AUDIO_MAX_CHANNELS * RENDER_CHUNK_FRAMES, sizeof(float));
    created->delayed_samples = calloc(RENDER_CHUNK_FRAMES, sizeof(float));
    created->shaped_samples = calloc(RENDER_CHUNK_FRAMES, sizeof(float));
    if (binaural == NULL) {
        created->decoders = calloc(decoder_offset(layout, SULFUR_AUDIO_AMBISONICS_MAX_ORDER + 1U), sizeof(float));
    }
    sulfur_audio_format mix_format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                      .layout = SULFUR_AUDIO_PLANAR,
                                      .sample_rate = sample_rate};
    sulfur_audio_layout_fill_format(layout, &mix_format);
    sulfur_status status = created->elements == NULL || created->input_samples == NULL ||
                                   created->delayed_samples == NULL || created->shaped_samples == NULL ||
                                   (binaural == NULL && created->decoders == NULL)
                               ? SULFUR_STATUS_ALLOCATION_FAILED
                               : sulfur_audio_buffer_create(&mix_format, RENDER_CHUNK_FRAMES, &created->mix);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_get_view(created->mix, &created->mix_view);
        status = binaural == NULL ? prepare_decoders(layout, created->decoders) : prepare_binaural(created, binaural);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_renderer_destroy(created);
        return status;
    }
    *renderer = created;
    return SULFUR_STATUS_SUCCESS;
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
    return create_renderer(layout, sample_rate, element_capacity, NULL, renderer);
}

sulfur_status sulfur_audio_renderer_create_binaural(const sulfur_audio_binaural_description *desc, uint32_t sample_rate,
                                                    size_t element_capacity, sulfur_audio_renderer **renderer)
{
    if (renderer != NULL) {
        *renderer = NULL;
    }
    sulfur_audio_hrtf_information info;
    if (renderer == NULL || desc == NULL || sample_rate == 0U || element_capacity == 0U || desc->order == 0U ||
        desc->order > SULFUR_AUDIO_AMBISONICS_MAX_ORDER ||
        sulfur_audio_hrtf_get_information(desc->hrtf, &info) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (info.sample_rate != sample_rate) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_layout stereo;
    sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &stereo);
    return create_renderer(&stereo, sample_rate, element_capacity, desc, renderer);
}

sulfur_status sulfur_audio_renderer_is_binaural(const sulfur_audio_renderer *renderer, bool *binaural)
{
    if (renderer == NULL || binaural == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *binaural = renderer->binaural != NULL;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_head_orientation(sulfur_audio_renderer *renderer, sulfur_quatd orientation)
{
    sulfur_quatd unit;
    if (renderer == NULL || !isfinite(orientation.x) || !isfinite(orientation.y) || !isfinite(orientation.z) ||
        !isfinite(orientation.w) || sulfur_quatd_normalize(orientation, &unit) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (renderer->binaural == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    renderer->head_orientation = unit;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_head_orientation(const sulfur_audio_renderer *renderer,
                                                         sulfur_quatd *orientation)
{
    if (renderer == NULL || orientation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *orientation = renderer->head_orientation;
    return SULFUR_STATUS_SUCCESS;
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
    rendered_element added = {.element = element, .band_level = 1.0f};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        added.band_gains[band] = 1.0f;
    }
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
            motion_line_destroy(&renderer->elements[index].reflection);
            memmove(&renderer->elements[index], &renderer->elements[index + 1U],
                    (renderer->element_count - index - 1U) * sizeof(renderer->elements[0]));
            renderer->element_count--;
            renderer->elements[renderer->element_count].motion = released;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_audio_gain_bus **find_gain_bus(sulfur_audio_renderer *renderer, const sulfur_audio_gain_bus *bus)
{
    sulfur_audio_gain_bus **link = &renderer->buses;
    while (*link != NULL && *link != bus) {
        link = &(*link)->next;
    }
    return link;
}

bool sulfur_audio_renderer_has_gain_bus(const sulfur_audio_renderer *renderer, const sulfur_audio_gain_bus *bus)
{
    if (!renderer || !bus) {
        return false;
    }
    for (const sulfur_audio_gain_bus *entry = renderer->buses; entry; entry = entry->next) {
        if (entry == bus) {
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_audio_renderer_create_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus **bus)
{
    if (renderer == NULL || bus == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bus = malloc(sizeof(**bus));
    if (*bus == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    **bus = (sulfur_audio_gain_bus){.next = renderer->buses, .gain = 1.0f};
    renderer->buses = *bus;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_remove_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus *bus)
{
    if (renderer == NULL || bus == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_gain_bus **link = find_gain_bus(renderer, bus);
    if (*link == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < renderer->element_count; ++i) {
        if (renderer->elements[i].bus == bus) {
            renderer->elements[i].bus = NULL;
        }
    }
    *link = bus->next;
    free(bus);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_gain_bus_gain(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus *bus,
    float gain)
{
    if (renderer == NULL || bus == NULL || !isfinite(gain) || gain < 0 || *find_gain_bus(renderer, bus) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bus->gain = gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_gain_bus_gain(const sulfur_audio_renderer *renderer,
    const sulfur_audio_gain_bus *bus, float *gain)
{
    if (gain == NULL || !sulfur_audio_renderer_has_gain_bus(renderer, bus)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *gain = bus->gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_element_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_element *element,
    sulfur_audio_gain_bus *bus)
{
    if (renderer == NULL || element == NULL || (bus != NULL && *find_gain_bus(renderer, bus) == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < renderer->element_count; ++i) {
        if (renderer->elements[i].element == element) {
            renderer->elements[i].bus = bus;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_renderer_element_capacity(const sulfur_audio_renderer *renderer,size_t *capacity)
{
    if (renderer == NULL || capacity == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *capacity = renderer->element_capacity;
    return SULFUR_STATUS_SUCCESS;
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

static uint32_t target_count(const sulfur_audio_renderer *renderer)
{
    return renderer->binaural != NULL ? renderer->field_channels : renderer->layout.speaker_count;
}

static void field_gains(const sulfur_audio_renderer *renderer, const sulfur_audio_speaker *input,
                        float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (sulfur_audio_layout_is_low_frequency(input)) {
        memset(gains, 0, renderer->field_channels * sizeof(gains[0]));
        gains[0] = 1.0f;
        return;
    }
    sulfur_audio_ambisonics_encode(renderer->field_order, SULFUR_AUDIO_AMBISONICS_SN3D, input->azimuth_degrees,
                                   input->elevation_degrees, gains);
}

static void channel_gains(const sulfur_audio_renderer *renderer, const sulfur_audio_speaker *input,
                          float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (renderer->binaural != NULL) {
        field_gains(renderer, input, gains);
        return;
    }
    const sulfur_audio_layout *output = &renderer->layout;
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

static const double near_field_distance = 0.1;

static void place_object(const sulfur_audio_renderer *renderer, const sulfur_audio_polar *position,
                         float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (renderer->binaural == NULL) {
        sulfur_audio_layout_pan_position(&renderer->layout, position, gains);
        return;
    }
    sulfur_audio_ambisonics_encode(renderer->field_order, SULFUR_AUDIO_AMBISONICS_SN3D, position->azimuth_degrees,
                                   position->elevation_degrees, gains);
    if (position->distance >= near_field_distance) {
        return;
    }
    double closeness = position->distance / near_field_distance;
    for (uint32_t channel = 1U; channel < renderer->field_channels; channel++) {
        uint32_t band = (uint32_t)floor(sqrt((double)channel));
        gains[channel] *= (float)pow(closeness, (double)band);
    }
}

static void object_gains(const sulfur_audio_renderer *renderer, const sulfur_audio_element *element,
                         const sulfur_audio_sound *sound, const sulfur_audio_polar *specified, float gain,
                         float gains[SULFUR_AUDIO_MAX_CHANNELS], double *travel_distance)
{
    bool follows_sound = false;
    sulfur_audio_polar position = {0};
    sulfur_audio_element_get_follows_sound(element, &follows_sound);
    *travel_distance = 0.0;
    if (specified != NULL) {
        position = *specified;
        *travel_distance = position.distance * renderer->listener.loudspeaker_distance;
    } else if (follows_sound) {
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
    place_object(renderer, &position, gains);
    for (uint32_t speaker = 0U; speaker < target_count(renderer); speaker++) {
        gains[speaker] *= gain;
    }
}

static void render_object(sulfur_audio_renderer *renderer, rendered_element *rendered, const sulfur_audio_sound *sound,
                          const sulfur_audio_polar *position, float gain, const float *input,
                          const sulfur_audio_buffer_view *mix)
{
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    double travel_distance = 0.0;
    object_gains(renderer, rendered->element, sound, position, gain * rendered->band_level, gains, &travel_distance);
    if (rendered->reflection.history != NULL) {
        motion_line_process(&rendered->reflection,input,renderer->reflection_samples,mix->frames,
            rendered->reflection_delay*renderer->sample_rate);
        if (gain != 0.f && rendered->reflection_gain != 0.f) {
            const sulfur_audio_polar center = {0};
            float reflected[SULFUR_AUDIO_MAX_CHANNELS];
            place_object(renderer,&center,reflected);
            for (uint32_t channel = 0; channel < target_count(renderer); ++channel) {
                const float level = gain*rendered->reflection_gain*reflected[channel];
                if (level != 0.f)
                    accumulate(renderer->reflection_samples,mix->frames,level,level,mix->planes[channel]);
            }
        }
    }
    if (rendered->band_shaped) {
        for (size_t frame = 0U; frame < mix->frames; frame++) {
            double sample = input[frame];
            for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
                sample = biquad_step(&rendered->band_stages[band], &rendered->band_history[band], sample);
            }
            renderer->shaped_samples[frame] = (float)sample;
        }
        input = renderer->shaped_samples;
    }
    if (renderer->motion_enabled && !rendered->motion_bypassed) {
        double delay_frames = renderer->motion.doppler_factor * travel_distance / renderer->motion.speed_of_sound *
                              (double)renderer->sample_rate;
        motion_line_process(&rendered->motion, input, renderer->delayed_samples, mix->frames, delay_frames);
        input = renderer->delayed_samples;
    }
    if (!rendered->primed || position != NULL) {
        memcpy(rendered->previous_speaker_gains, gains, target_count(renderer) * sizeof(gains[0]));
        rendered->primed = true;
    }
    for (uint32_t speaker = 0U; speaker < target_count(renderer); speaker++) {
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

static void field_matrix(const sulfur_audio_renderer *renderer, uint32_t order,
                         sulfur_audio_ambisonics_normalization normalization, sulfur_quatd orientation, float gain,
                         float *matrix)
{
    uint32_t channel_count = (order + 1U) * (order + 1U);
    uint32_t shared_order = order < renderer->field_order ? order : renderer->field_order;
    memset(matrix, 0, (size_t)renderer->field_channels * channel_count * sizeof(float));
    sulfur_audio_ambisonics_rotation rotation;
    sulfur_audio_ambisonics_rotation_create(shared_order, orientation, &rotation);
    matrix[0] = gain;
    size_t offset = 1U;
    for (uint32_t band = 1U; band <= shared_order; band++) {
        uint32_t width = 2U * band + 1U;
        uint32_t first_channel = band * band;
        for (uint32_t row = 0U; row < width; row++) {
            for (uint32_t column = 0U; column < width; column++) {
                float conversion = 1.0f;
                sulfur_audio_ambisonics_normalization_gain(first_channel + column, normalization,
                                                           SULFUR_AUDIO_AMBISONICS_SN3D, &conversion);
                matrix[(size_t)(first_channel + row) * channel_count + first_channel + column] =
                    gain * conversion * rotation.coefficients[offset + row * width + column];
            }
        }
        offset += (size_t)width * width;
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
    if (renderer->binaural != NULL && order == 0U) {
        accumulate(input->planes[0], mix->frames, rendered->previous_gain, gain, renderer->bypass_samples);
        rendered->previous_gain = gain;
        return;
    }
    void (*build)(const sulfur_audio_renderer *, uint32_t, sulfur_audio_ambisonics_normalization, sulfur_quatd,
                  float, float *) = renderer->binaural != NULL ? field_matrix : scene_matrix;
    float current[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    float previous[(size_t)SULFUR_AUDIO_MAX_CHANNELS * SULFUR_AUDIO_MAX_CHANNELS];
    build(renderer, order, normalization, orientation, gain, current);
    bool steady = rendered->previous_gain == gain &&
                  memcmp(&rendered->previous_orientation, &orientation, sizeof(orientation)) == 0;
    if (!steady) {
        build(renderer, order, normalization, rendered->previous_orientation, rendered->previous_gain, previous);
    }
    for (uint32_t speaker = 0U; speaker < target_count(renderer); speaker++) {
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

static sulfur_status fetch_element(const sulfur_audio_element *element, uint64_t frame, size_t frames,
                                   float *samples, sulfur_audio_buffer_view *input)
{
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_element_get_sound(element, &sound);
    *input = (sulfur_audio_buffer_view){.frames = frames};
    sulfur_audio_sound_get_format(sound, &input->format);
    input->format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    input->format.layout = SULFUR_AUDIO_PLANAR;
    for (uint32_t channel = 0U; channel < input->format.channel_count; channel++) {
        input->planes[channel] = &samples[(size_t)channel * RENDER_CHUNK_FRAMES];
    }
    return sulfur_audio_sound_render(sound, frame, input);
}

static void spatialize_element(sulfur_audio_renderer *renderer, rendered_element *rendered,
                               const sulfur_audio_buffer_view *fetched, const sulfur_audio_buffer_view *mix,
                               uint64_t frame)
{
    sulfur_audio_sound *sound = NULL;
    float gain = 1.0f;
    sulfur_audio_element_get_sound(rendered->element, &sound);
    sulfur_audio_element_get_gain(rendered->element, &gain);
    if (rendered->bus != NULL) {
        gain *= rendered->bus->gain;
    }
    sulfur_audio_buffer_view input = *fetched;
    sulfur_audio_element_kind kind;
    sulfur_audio_element_get_kind(rendered->element, &kind);
    if (kind == SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        void *user;
        const sulfur_audio_object_position_function provider = sulfur_audio_element_position_provider(rendered->element, &user);
        if (provider == NULL) {
            render_object(renderer, rendered, sound, NULL, gain, input.planes[0], mix);
        } else {
            const float *samples = input.planes[0];
            for (size_t done = 0; done < mix->frames;) {
                sulfur_audio_polar position = {0};
                const size_t frames = provider(user, frame + done, mix->frames - done, &position);
                sulfur_audio_buffer_view part = *mix;
                if (frames == 0 || frames > mix->frames - done || !isfinite(position.azimuth_degrees) ||
                    !isfinite(position.elevation_degrees) || fabs(position.elevation_degrees) > 90.0 ||
                    !isfinite(position.distance) || position.distance < 0.0) {
                    sulfur_audio_buffer_view_slice(mix, done, mix->frames - done, &part);
                    render_object(renderer, rendered, sound, NULL, gain, samples + done, &part);
                    break;
                }
                part.frames = frames;
                for (uint32_t channel = 0; channel < part.format.channel_count; ++channel) {
                    part.planes[channel] = (float *)mix->planes[channel] + done;
                }
                render_object(renderer, rendered, sound, &position, gain, samples + done, &part);
                done += frames;
            }
        }
        return;
    }
    if (kind == SULFUR_AUDIO_ELEMENT_SCENE_BASED) {
        render_scene(renderer, rendered, gain, &input, mix);
        return;
    }
    bool follows_sound;
    sulfur_audio_element_get_follows_sound(rendered->element, &follows_sound);
    if (follows_sound) {
        sulfur_audio_sound_spatial spatial;
        sulfur_audio_sound_get_spatial(sound, &spatial);
        if (spatial.spatialize) {
            float mono[RENDER_CHUNK_FRAMES];
            if (sulfur_audio_buffer_view_downmix_mono(&input, mono) == SULFUR_STATUS_SUCCESS) {
                render_object(renderer, rendered, sound, NULL, gain, mono, mix);
            }
            return;
        }
        float attenuation = 0.f;
        sulfur_audio_listener_attenuation(&renderer->listener, &spatial, &attenuation);
        gain *= attenuation * rendered->band_level;
    }
    float start_gain = rendered->primed ? rendered->previous_gain : gain;
    rendered->previous_gain = gain;
    rendered->primed = true;
    if (start_gain == 0.0f && gain == 0.0f) {
        return;
    }
    float speaker_gains[SULFUR_AUDIO_MAX_CHANNELS];
    for (uint32_t channel = 0U; channel < input.format.channel_count; channel++) {
        channel_gains(renderer, &rendered->input_layout.speakers[channel], speaker_gains);
        for (uint32_t speaker = 0U; speaker < target_count(renderer); speaker++) {
            if (speaker_gains[speaker] != 0.0f) {
                accumulate(input.planes[channel], mix->frames, start_gain * speaker_gains[speaker],
                           gain * speaker_gains[speaker], mix->planes[speaker]);
            }
        }
    }
}

static float post_gain(const sulfur_audio_post_processing *post)
{
    float gain = (float)pow(10.0, post->output_gain_db / 20.0);
    float normalization = 1.0f;
    if (post->normalize_loudness &&
        sulfur_audio_loudness_normalization_gain(post->program_loudness_lufs, post->target_loudness_lufs,
                                                 post->max_normalization_gain_db,
                                                 &normalization) == SULFUR_STATUS_SUCCESS) {
        gain *= normalization;
    }
    return gain;
}

static void post_process(sulfur_audio_renderer *renderer, const sulfur_audio_buffer_view *mix)
{
    float gain = post_gain(&renderer->post);
    float start = renderer->previous_post_gain;
    renderer->previous_post_gain = gain;
    if (start != 1.0f || gain != 1.0f) {
        float step = (gain - start) / (float)mix->frames;
        for (uint32_t channel = 0U; channel < mix->format.channel_count; channel++) {
            float *samples = mix->planes[channel];
            for (size_t frame = 0U; frame < mix->frames; frame++) {
                samples[frame] *= start + step * (float)(frame + 1U);
            }
        }
    }
    if (renderer->limiter != NULL) {
        limiter_process_planes(renderer->limiter, (float *const *)mix->planes, mix->frames);
    }
}

static void turn_field(sulfur_audio_renderer *renderer, const sulfur_audio_buffer_view *field)
{
    sulfur_quatd head = renderer->head_orientation;
    sulfur_quatd previous_head = renderer->head_primed ? renderer->previous_head_orientation : head;
    renderer->head_primed = true;
    renderer->previous_head_orientation = head;
    sulfur_quatd identity = sulfur_quatd_identity();
    bool steady = memcmp(&head, &previous_head, sizeof(head)) == 0;
    if (steady && memcmp(&head, &identity, sizeof(head)) == 0) {
        return;
    }
    sulfur_audio_ambisonics_rotation current;
    sulfur_audio_ambisonics_rotation previous;
    sulfur_audio_ambisonics_rotation_create(renderer->field_order, sulfur_quatd_conjugate(head), &current);
    if (!steady) {
        sulfur_audio_ambisonics_rotation_create(renderer->field_order, sulfur_quatd_conjugate(previous_head),
                                                &previous);
    }
    uint32_t channel_count = renderer->field_channels;
    for (size_t frame = 0U; frame < field->frames; frame++) {
        float input[SULFUR_AUDIO_MAX_CHANNELS];
        float turned[SULFUR_AUDIO_MAX_CHANNELS];
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            input[channel] = ((const float *)field->planes[channel])[frame];
        }
        sulfur_audio_ambisonics_rotate(&current, input, turned);
        if (!steady) {
            float earlier[SULFUR_AUDIO_MAX_CHANNELS];
            float progress = (float)(frame + 1U) / (float)field->frames;
            sulfur_audio_ambisonics_rotate(&previous, input, earlier);
            for (uint32_t channel = 0U; channel < channel_count; channel++) {
                turned[channel] = earlier[channel] + (turned[channel] - earlier[channel]) * progress;
            }
        }
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            ((float *)field->planes[channel])[frame] = turned[channel];
        }
    }
}

static sulfur_status validate_destination(const sulfur_audio_renderer *renderer, uint64_t frame,
                                          const sulfur_audio_buffer_view *destination)
{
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
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_reverb(sulfur_audio_renderer *renderer,const sulfur_audio_reverb_description *desc)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (desc == NULL) {
        sulfur_audio_reverb_destroy(renderer->reverb);
        renderer->reverb = NULL;
        return SULFUR_STATUS_SUCCESS;
    }
    if (renderer->reverb != NULL) {
        sulfur_status status = sulfur_audio_reverb_set_description(renderer->reverb,desc);
        if (status != SULFUR_STATUS_UNSUPPORTED) return status;
    }
    sulfur_audio_reverb *next;
    sulfur_status status = sulfur_audio_reverb_create(desc,renderer->layout.speaker_count,renderer->sample_rate,&next);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_audio_reverb_destroy(renderer->reverb);
        renderer->reverb = next;
    }
    return status;
}

sulfur_status sulfur_audio_renderer_set_output_gain(sulfur_audio_renderer *renderer, float gain)
{
    if (renderer == NULL || !isfinite(gain) || gain < 0.f) return SULFUR_STATUS_INVALID_ARGUMENT;
    renderer->output_gain = gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_output_gain(const sulfur_audio_renderer *renderer, float *gain)
{
    if (renderer == NULL || gain == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *gain = renderer->output_gain;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status render_chunk(sulfur_audio_renderer *renderer, uint64_t frame, size_t done, size_t frames,
                                  const sulfur_audio_buffer_view *destination, sulfur_audio_renderer_group *group,
                                  const sulfur_math_executor *executor)
{
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    sulfur_audio_buffer_view mix;
    sulfur_audio_buffer_view part;
    sulfur_audio_buffer_view_slice(&renderer->mix_view, 0U, frames, &mix);
    sulfur_audio_buffer_view_slice(destination, done, frames, &part);
    sulfur_audio_buffer_view target = mix;
    if (renderer->binaural != NULL) {
        sulfur_audio_buffer_view_slice(&renderer->field_view, 0U, frames, &target);
        memset(renderer->bypass_samples, 0, frames * sizeof(float));
    }
    sulfur_audio_buffer_view_silence(&target);
    for (size_t index = 0U; index < renderer->element_count; index++) {
        rendered_element *rendered = &renderer->elements[index];
        sulfur_audio_buffer_view input;
        sulfur_status status = group == NULL
                                   ? fetch_element(rendered->element, frame + done, frames, renderer->input_samples,
                                                   &input)
                                   : renderer_group_fetch(group, rendered->element, frame + done, frames, &input);
        if (status == SULFUR_STATUS_SUCCESS) {
            spatialize_element(renderer, rendered, &input, &target, frame + done);
        } else if (first_failure == SULFUR_STATUS_SUCCESS) {
            first_failure = status;
        }
    }
    if (renderer->binaural != NULL) {
        turn_field(renderer, &target);
        binaural_engine_process(renderer->binaural, executor, (float *const *)target.planes,
                                renderer->bypass_samples, frames, mix.planes[0], mix.planes[1]);
    }
    if (renderer->reverb != NULL) {
        sulfur_status status = sulfur_audio_reverb_process(renderer->reverb,&mix);
        if (first_failure == SULFUR_STATUS_SUCCESS) first_failure = status;
    }
    if (renderer->output_gain == 0.f) {
        sulfur_audio_buffer_view_silence(&mix);
    } else if (renderer->output_gain != 1.f) {
        for (uint32_t channel = 0; channel < mix.format.channel_count; ++channel) {
            float *samples = mix.planes[channel];
            for (size_t index = 0; index < frames; ++index) samples[index] *= renderer->output_gain;
        }
    }
    post_process(renderer, &mix);
    sulfur_audio_buffer_view_convert(&mix, &part);
    return first_failure;
}

sulfur_status sulfur_audio_renderer_render_accelerated(sulfur_audio_renderer *renderer, const sulfur_math_executor *executor,
                                                       uint64_t frame, const sulfur_audio_buffer_view *destination)
{
    if (renderer == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = validate_destination(renderer, frame, destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    for (size_t done = 0U; done < destination->frames;) {
        size_t frames = destination->frames - done < RENDER_CHUNK_FRAMES ? destination->frames - done
                                                                           : RENDER_CHUNK_FRAMES;
        status = render_chunk(renderer, frame, done, frames, destination, NULL, executor);
        if (first_failure == SULFUR_STATUS_SUCCESS) {
            first_failure = status;
        }
        done += frames;
    }
    return first_failure;
}

sulfur_status sulfur_audio_renderer_render(sulfur_audio_renderer *renderer, uint64_t frame,
                                           const sulfur_audio_buffer_view *destination)
{
    return sulfur_audio_renderer_render_accelerated(renderer, NULL, frame, destination);
}

struct sulfur_audio_renderer_group {
    sulfur_audio_renderer **renderers;
    size_t renderer_count;
    size_t renderer_capacity;
    const sulfur_audio_element **cached_elements;
    sulfur_status *cached_status;
    size_t cached_count;
    size_t cache_capacity;
    float *cache;
    uint64_t cached_frame;
};

sulfur_status renderer_group_fetch(sulfur_audio_renderer_group *group, const sulfur_audio_element *element,
                                   uint64_t frame, size_t frames, sulfur_audio_buffer_view *input)
{
    if (group->cached_frame != frame) {
        group->cached_frame = frame;
        group->cached_count = 0U;
    }
    for (size_t index = 0U; index < group->cached_count; index++) {
        if (group->cached_elements[index] == element) {
            sulfur_audio_sound *sound = NULL;
            sulfur_audio_element_get_sound(element, &sound);
            *input = (sulfur_audio_buffer_view){.frames = frames};
            sulfur_audio_sound_get_format(sound, &input->format);
            input->format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
            input->format.layout = SULFUR_AUDIO_PLANAR;
            float *samples = &group->cache[index * SULFUR_AUDIO_MAX_CHANNELS * RENDER_CHUNK_FRAMES];
            for (uint32_t channel = 0U; channel < input->format.channel_count; channel++) {
                input->planes[channel] = &samples[(size_t)channel * RENDER_CHUNK_FRAMES];
            }
            return group->cached_status[index];
        }
    }
    if (group->cached_count == group->cache_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t slot = group->cached_count++;
    group->cached_elements[slot] = element;
    group->cached_status[slot] =
        fetch_element(element, frame, frames, &group->cache[slot * SULFUR_AUDIO_MAX_CHANNELS * RENDER_CHUNK_FRAMES],
                      input);
    return group->cached_status[slot];
}

void sulfur_audio_renderer_group_destroy(sulfur_audio_renderer_group *group)
{
    if (group == NULL) {
        return;
    }
    free(group->cache);
    free(group->cached_status);
    free(group->cached_elements);
    free(group->renderers);
    free(group);
}

sulfur_status sulfur_audio_renderer_group_create(size_t renderer_capacity, size_t element_capacity,
                                                 sulfur_audio_renderer_group **group)
{
    if (group != NULL) {
        *group = NULL;
    }
    if (group == NULL || renderer_capacity == 0U || element_capacity == 0U ||
        element_capacity > SIZE_MAX / sizeof(float) / SULFUR_AUDIO_MAX_CHANNELS / RENDER_CHUNK_FRAMES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_renderer_group *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->renderer_capacity = renderer_capacity;
    created->cache_capacity = element_capacity;
    created->cached_frame = UINT64_MAX;
    created->renderers = calloc(renderer_capacity, sizeof(*created->renderers));
    created->cached_elements = calloc(element_capacity, sizeof(*created->cached_elements));
    created->cached_status = calloc(element_capacity, sizeof(*created->cached_status));
    created->cache = calloc(element_capacity * SULFUR_AUDIO_MAX_CHANNELS * RENDER_CHUNK_FRAMES, sizeof(float));
    if (created->renderers == NULL || created->cached_elements == NULL || created->cached_status == NULL ||
        created->cache == NULL) {
        sulfur_audio_renderer_group_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *group = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_group_add(sulfur_audio_renderer_group *group, sulfur_audio_renderer *renderer)
{
    if (group == NULL || renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < group->renderer_count; index++) {
        if (group->renderers[index] == renderer) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (group->renderer_count > 0U && group->renderers[0]->sample_rate != renderer->sample_rate) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (group->renderer_count == group->renderer_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    group->renderers[group->renderer_count++] = renderer;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_group_remove(sulfur_audio_renderer_group *group, sulfur_audio_renderer *renderer)
{
    if (group == NULL || renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < group->renderer_count; index++) {
        if (group->renderers[index] == renderer) {
            memmove(&group->renderers[index], &group->renderers[index + 1U],
                    (group->renderer_count - index - 1U) * sizeof(group->renderers[0]));
            group->renderer_count--;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_renderer_group_count(const sulfur_audio_renderer_group *group, size_t *count)
{
    if (group == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = group->renderer_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_group_render(sulfur_audio_renderer_group *group, uint64_t frame,
                                                 const sulfur_audio_buffer_view *destinations)
{
    if (group == NULL || destinations == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t total = 0U;
    for (size_t index = 0U; index < group->renderer_count; index++) {
        sulfur_status status = validate_destination(group->renderers[index], frame, &destinations[index]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (index > 0U && destinations[index].frames != total) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        total = destinations[index].frames;
    }
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    for (size_t done = 0U; done < total;) {
        size_t frames = total - done < RENDER_CHUNK_FRAMES ? total - done : RENDER_CHUNK_FRAMES;
        group->cached_frame = UINT64_MAX;
        for (size_t index = 0U; index < group->renderer_count; index++) {
            sulfur_status status =
                render_chunk(group->renderers[index], frame, done, frames, &destinations[index], group, NULL);
            if (first_failure == SULFUR_STATUS_SUCCESS) {
                first_failure = status;
            }
        }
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

sulfur_audio_post_processing sulfur_audio_post_processing_default(void)
{
    return (sulfur_audio_post_processing){
        .target_loudness_lufs = -23.0,
        .program_loudness_lufs = -23.0,
        .max_normalization_gain_db = INFINITY,
        .limiter = sulfur_audio_limiter_description_default(),
    };
}

static bool valid_post(const sulfur_audio_post_processing *post)
{
    return post != NULL && isfinite(post->output_gain_db) && post->output_gain_db <= 60.0 &&
           (!post->normalize_loudness ||
            (isfinite(post->program_loudness_lufs) && isfinite(post->target_loudness_lufs) &&
             !isnan(post->max_normalization_gain_db))) &&
           (!post->limit || limiter_desc_valid(&post->limiter));
}

sulfur_status sulfur_audio_renderer_set_post_processing(sulfur_audio_renderer *renderer,
                                                        const sulfur_audio_post_processing *post)
{
    if (renderer == NULL || !valid_post(post)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_limiter *limiter = NULL;
    if (post->limit) {
        sulfur_status status = sulfur_audio_limiter_create(&post->limiter, renderer->layout.speaker_count,
                                                           renderer->sample_rate, &limiter);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_audio_limiter_destroy(renderer->limiter);
    renderer->limiter = limiter;
    renderer->post = *post;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_post_processing(const sulfur_audio_renderer *renderer,
                                                        sulfur_audio_post_processing *post)
{
    if (renderer == NULL || post == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *post = renderer->post;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_latency(const sulfur_audio_renderer *renderer, size_t *frames)
{
    if (renderer == NULL || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t limiter_frames = 0U;
    if (renderer->limiter != NULL) {
        sulfur_audio_limiter_latency(renderer->limiter, &limiter_frames);
    }
    *frames = (renderer->binaural != NULL ? SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES : 0U) + limiter_frames;
    return SULFUR_STATUS_SUCCESS;
}

static const float band_floor = 0.001f;
static const double half_octave = 1.4142135623730951;

static rendered_element *find_rendered(sulfur_audio_renderer *renderer, const sulfur_audio_element *element)
{
    for (size_t index = 0U; renderer != NULL && index < renderer->element_count; index++) {
        if (renderer->elements[index].element == element) {
            return &renderer->elements[index];
        }
    }
    return NULL;
}

sulfur_status sulfur_audio_renderer_set_element_reflection(sulfur_audio_renderer *renderer,
    const sulfur_audio_element *element,double delay_seconds,float gain)
{
    rendered_element *rendered = find_rendered(renderer,element);
    if (rendered == NULL || !isfinite(delay_seconds) || delay_seconds < 0 ||
        delay_seconds > SULFUR_AUDIO_MAX_REFLECTION_DELAY_SECONDS || !isfinite(gain) || gain < 0)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (gain > 0.f && rendered->reflection.history == NULL) {
        const size_t frames = (size_t)ceil(SULFUR_AUDIO_MAX_REFLECTION_DELAY_SECONDS*renderer->sample_rate);
        sulfur_status status = motion_line_create(frames,&rendered->reflection);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    rendered->reflection_delay = delay_seconds;
    rendered->reflection_gain = gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_element_motion(sulfur_audio_renderer *renderer,
                                                        const sulfur_audio_element *element, bool enabled)
{
    rendered_element *rendered = find_rendered(renderer, element);
    if (rendered == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (rendered->motion_bypassed == enabled) motion_line_reset(&rendered->motion);
    rendered->motion_bypassed = !enabled;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_set_element_bands(sulfur_audio_renderer *renderer,
                                                      const sulfur_audio_element *element,
                                                      const float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    rendered_element *rendered = find_rendered(renderer, element);
    if (rendered == NULL || gains == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float level = 0.0f;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        if (!isfinite(gains[band]) || gains[band] < 0.0f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        level = fmaxf(level, gains[band]);
    }
    sulfur_audio_element_kind kind;
    sulfur_audio_element_get_kind(element, &kind);
    bool follows_sound;
    sulfur_audio_element_get_follows_sound(element, &follows_sound);
    if (kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED && !follows_sound) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool shaped = false;
    biquad_coefficients stages[SULFUR_AUDIO_ACOUSTIC_BANDS];
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        double relative = level > 0.0f ? fmaxf(gains[band] / level, band_floor) : 1.0f;
        double decibels = 20.0 * log10(relative);
        double centre = 0.0;
        sulfur_audio_acoustic_band_frequency(band, &centre);
        sulfur_audio_biquad_type type = SULFUR_AUDIO_BIQUAD_PEAKING;
        if (band == 0U) {
            type = SULFUR_AUDIO_BIQUAD_LOWSHELF;
            centre *= half_octave;
        } else if (band + 1U == SULFUR_AUDIO_ACOUSTIC_BANDS) {
            type = SULFUR_AUDIO_BIQUAD_HIGHSHELF;
            centre /= half_octave;
        }
        stages[band] = biquad_compute(type, renderer->sample_rate, centre, 0.0, half_octave, decibels);
        shaped = shaped || decibels != 0.0;
    }
    if (shaped && !rendered->band_shaped) {
        memset(rendered->band_history, 0, sizeof(rendered->band_history));
    }
    memcpy(rendered->band_stages, stages, sizeof(stages));
    memcpy(rendered->band_gains, gains, sizeof(rendered->band_gains));
    rendered->band_level = level;
    rendered->band_shaped = shaped;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_renderer_get_element_bands(const sulfur_audio_renderer *renderer,
                                                      const sulfur_audio_element *element,
                                                      float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    const rendered_element *rendered = find_rendered((sulfur_audio_renderer *)renderer, element);
    if (rendered == NULL || gains == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memcpy(gains, rendered->band_gains, sizeof(rendered->band_gains));
    return SULFUR_STATUS_SUCCESS;
}
