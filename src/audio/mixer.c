#include "audio_internal.h"

#include <sulfur/math.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MIXER_CHUNK_FRAMES = 256 };

struct sulfur_audio_mixer {
    sulfur_audio_format format;
    sulfur_audio_sound **sounds;
    size_t sound_count;
    size_t sound_capacity;
    sulfur_audio_buffer *mix;
    sulfur_audio_buffer_view mix_view;
    const sulfur_math_executor *executor;
    float *mix_inputs;
    float *mix_weights;
    float *mix_output;
    float gain;
};

static bool same_timeline(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first->sample_rate == second->sample_rate && first->channel_count == second->channel_count &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

sulfur_status sulfur_audio_mixer_create(const sulfur_audio_format *format, size_t sound_capacity,
                                        sulfur_audio_mixer **mixer)
{
    if (mixer != NULL) {
        *mixer = NULL;
    }
    if (format == NULL || mixer == NULL || sound_capacity == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound_capacity > SIZE_MAX / sizeof(sulfur_audio_sound *)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_mixer *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->sounds = calloc(sound_capacity, sizeof(*created->sounds));
    sulfur_audio_format mix_format = *format;
    mix_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    mix_format.layout = SULFUR_AUDIO_PLANAR;
    sulfur_status status = created->sounds == NULL
                               ? SULFUR_STATUS_ALLOCATION_FAILED
                               : sulfur_audio_buffer_create(&mix_format, MIXER_CHUNK_FRAMES, &created->mix);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created->sounds);
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->mix, &created->mix_view);
    created->format = *format;
    created->sound_capacity = sound_capacity;
    created->gain = 1.0f;
    *mixer = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_mixer_destroy(sulfur_audio_mixer *mixer)
{
    if (mixer == NULL) {
        return;
    }
    sulfur_audio_buffer_destroy(mixer->mix);
    free(mixer->mix_inputs);
    free(mixer->sounds);
    free(mixer);
}

sulfur_status sulfur_audio_mixer_add(sulfur_audio_mixer *mixer, sulfur_audio_sound *sound)
{
    if (mixer == NULL || sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format sound_format;
    sulfur_audio_sound_get_format(sound, &sound_format);
    if (!same_timeline(&sound_format, &mixer->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t index = 0U; index < mixer->sound_count; index++) {
        if (mixer->sounds[index] == sound) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (mixer->sound_count == mixer->sound_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    mixer->sounds[mixer->sound_count++] = sound;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_mixer_remove(sulfur_audio_mixer *mixer, sulfur_audio_sound *sound)
{
    if (mixer == NULL || sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < mixer->sound_count; index++) {
        if (mixer->sounds[index] == sound) {
            memmove(&mixer->sounds[index], &mixer->sounds[index + 1U],
                    (mixer->sound_count - index - 1U) * sizeof(mixer->sounds[0]));
            mixer->sound_count--;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_mixer_sound_count(const sulfur_audio_mixer *mixer, size_t *count)
{
    if (mixer == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = mixer->sound_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_mixer_set_gain(sulfur_audio_mixer *mixer, float gain)
{
    if (mixer == NULL || !isfinite(gain) || gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    mixer->gain = gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_mixer_set_acceleration(sulfur_audio_mixer *mixer, const sulfur_math_executor *executor)
{
    if (mixer == NULL || (executor != NULL && executor->matrix_multiply == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (executor == NULL) {
        free(mixer->mix_inputs);
        mixer->mix_inputs = NULL;
        mixer->mix_weights = NULL;
        mixer->mix_output = NULL;
    } else if (mixer->mix_inputs == NULL) {
        size_t samples = MIXER_CHUNK_FRAMES * mixer->format.channel_count;
        if (mixer->sound_capacity > (SIZE_MAX / sizeof(float) - samples) / (samples + 1U)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        size_t input_samples = mixer->sound_capacity * samples;
        float *workspace = malloc((input_samples + mixer->sound_capacity + samples) * sizeof(*workspace));
        if (workspace == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        mixer->mix_inputs = workspace;
        mixer->mix_weights = workspace + input_samples;
        mixer->mix_output = mixer->mix_weights + mixer->sound_capacity;
        for (size_t i = 0; i < mixer->sound_capacity; ++i) {
            mixer->mix_weights[i] = 1.0f;
        }
    }
    mixer->executor = executor;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mix_sources(sulfur_audio_mixer *mixer, uint64_t frame, const sulfur_audio_buffer_view *mix,
                                 bool accelerate)
{
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    size_t samples = mix->frames * mix->format.channel_count;
    for (size_t index = 0; index < mixer->sound_count; ++index) {
        sulfur_audio_buffer_view target = *mix;
        if (accelerate) {
            float *input = mixer->mix_inputs + index * samples;
            for (uint32_t channel = 0; channel < target.format.channel_count; ++channel) {
                target.planes[channel] = input + channel * mix->frames;
            }
            sulfur_audio_buffer_view_silence(&target);
        }
        sulfur_status status = sulfur_audio_sound_mix(mixer->sounds[index], frame, &target);
        if (first_failure == SULFUR_STATUS_SUCCESS) {
            first_failure = status;
        }
    }
    if (accelerate) {
        sulfur_matrix weights, inputs, output;
        sulfur_matrix_view(1U, mixer->sound_count, SULFUR_MATH_F32, mixer->mix_weights, &weights);
        sulfur_matrix_view(mixer->sound_count, samples, SULFUR_MATH_F32, mixer->mix_inputs, &inputs);
        sulfur_matrix_view(1U, samples, SULFUR_MATH_F32, mixer->mix_output, &output);
        if (mixer->executor->matrix_multiply(mixer->executor->context, &weights, &inputs, &output) != SULFUR_STATUS_SUCCESS) {
            sulfur_status status = mixer->executor->matrix_multiply(NULL, &weights, &inputs, &output);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        for (uint32_t channel = 0; channel < mix->format.channel_count; ++channel) {
            memcpy(mix->planes[channel], mixer->mix_output + channel * mix->frames, mix->frames * sizeof(float));
        }
    }
    return first_failure;
}

static void scale_mix(const sulfur_audio_buffer_view *mix, float gain)
{
    if (gain == 1.0f) {
        return;
    }
    for (uint32_t channel = 0U; channel < mix->format.channel_count; channel++) {
        float *samples = mix->planes[channel];
        for (size_t frame = 0U; frame < mix->frames; frame++) {
            samples[frame] *= gain;
        }
    }
}

sulfur_status sulfur_audio_mix_block(sulfur_audio_mixer *mixer, uint64_t frame,
                                      const sulfur_audio_buffer_view *destination, bool allow_acceleration)
{
    if (mixer == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!same_timeline(&destination->format, &mixer->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (destination->frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status first_failure = SULFUR_STATUS_SUCCESS;
    bool accelerate = allow_acceleration && mixer->executor != NULL && mixer->sound_count > 1U;
    for (size_t done = 0U; done < destination->frames;) {
        size_t frames = destination->frames - done < MIXER_CHUNK_FRAMES ? destination->frames - done
                                                                          : MIXER_CHUNK_FRAMES;
        sulfur_audio_buffer_view mix;
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view_slice(&mixer->mix_view, 0U, frames, &mix);
        sulfur_audio_buffer_view_slice(destination, done, frames, &part);
        sulfur_audio_buffer_view_silence(&mix);
        status = mix_sources(mixer, frame + done, &mix, accelerate);
        if (first_failure == SULFUR_STATUS_SUCCESS) {
            first_failure = status;
        }
        scale_mix(&mix, mixer->gain);
        sulfur_audio_buffer_view_convert(&mix, &part);
        done += frames;
    }
    return first_failure;
}

sulfur_status sulfur_audio_mixer_render(sulfur_audio_mixer *mixer, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination)
{
    return sulfur_audio_mix_block(mixer, frame, destination, true);
}
