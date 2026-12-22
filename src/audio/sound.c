#include "audio_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SOUND_CHUNK_FRAMES = 256,
    SOUND_RAMP_POINTS = SULFUR_AUDIO_SOUND_RAMP_CAPACITY * 2 + 1,
    SPATIAL_VALUES = 16,
    SPATIALIZE_VALUE = 10,
    DISTANCE_MODEL_VALUE = 11,
};

typedef struct sound_point {
    uint64_t frame;
    double values[SPATIAL_VALUES];
} sound_point;

typedef struct sound_automation {
    sound_point points[SOUND_RAMP_POINTS];
    size_t count;
    size_t width;
} sound_automation;

typedef enum sound_output {
    SOUND_SKIP,
    SOUND_RENDER,
    SOUND_MIX,
} sound_output;

struct sulfur_audio_sound {
    sulfur_audio_source *source;
    bool streamed;
    sulfur_audio_format source_format;
    sulfur_audio_format format;
    uint64_t length;
    sulfur_audio_buffer *scratch;
    sulfur_audio_buffer_view scratch_view;
    sulfur_audio_buffer *resampled;
    sulfur_audio_buffer_view resampled_view;
    sulfur_audio_resampler *resampler;
    float pitch;
    bool resampling;
    bool source_drained;
    size_t pending_offset;
    size_t pending_frames;
    size_t padding_frames;
    double resampled_source_frames;
    sulfur_audio_sound_spatial spatial;
    sound_automation gain_automation;
    sound_automation pitch_automation;
    sound_automation spatial_automation;
    float gain;
    bool looping, reverse, hold_playhead;
    bool seek_on_start;
    bool started;
    bool ended;
    bool has_stop;
    bool has_pause;
    bool has_resume;
    uint64_t start_frame;
    uint64_t stop_frame;
    uint64_t pause_frame;
    uint64_t resume_frame;
    uint64_t next;
    uint64_t position;
    uint64_t loop_first, loop_end;
    uint64_t played;
    bool start_announced;
    bool pause_announced;
    sulfur_audio_sound_event events[SULFUR_AUDIO_SOUND_EVENT_CAPACITY];
    size_t first_event;
    size_t event_count;
};

static const sulfur_audio_sound_spatial default_spatial = {
    .direction = {0.0, 0.0, 1.0},
    .min_front = 1.0,
    .min_back = 1.0,
    .max_front = 10.0,
    .max_back = 10.0,
    .spatialize = true,
};

static void automation_hold(sound_automation *automation, size_t width, const double *values)
{
    automation->count = 1U;
    automation->width = width;
    automation->points[0].frame = 0U;
    memcpy(automation->points[0].values, values, width * sizeof(*values));
}

static void automation_value(const sound_automation *automation, uint64_t frame, double *values)
{
    size_t index = 0U;
    while (index + 1U < automation->count && automation->points[index + 1U].frame <= frame) {
        index++;
    }
    const sound_point *from = &automation->points[index];
    if (index + 1U == automation->count || frame < from->frame) {
        memcpy(values, from->values, automation->width * sizeof(*values));
        return;
    }
    const sound_point *to = &automation->points[index + 1U];
    double progress = (double)(frame - from->frame) / (double)(to->frame - from->frame);
    for (size_t value = 0U; value < automation->width; value++) {
        values[value] = from->values[value] + (to->values[value] - from->values[value]) * progress;
    }
}

static bool automation_bends_within(const sound_automation *automation, uint64_t first, uint64_t end)
{
    for (size_t index = 0U; index < automation->count; index++) {
        if (automation->points[index].frame > first && automation->points[index].frame < end) {
            return true;
        }
    }
    return false;
}

static void automation_prune(sound_automation *automation, uint64_t frame)
{
    size_t passed = 0U;
    while (passed + 1U < automation->count && automation->points[passed + 1U].frame <= frame) {
        passed++;
    }
    if (passed > 0U) {
        automation->count -= passed;
        memmove(automation->points, &automation->points[passed], automation->count * sizeof(automation->points[0]));
    }
}

static sulfur_status automation_ramp(sound_automation *automation, const double *values, uint64_t now, uint64_t frame,
                                     uint64_t frames)
{
    if (frame < now) {
        frame = now;
    }
    if (frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    automation_prune(automation, now);
    size_t kept = automation->count;
    while (kept > 0U && automation->points[kept - 1U].frame >= frame) {
        kept--;
    }
    if (kept + 2U > SOUND_RAMP_POINTS) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sound_point start = {.frame = frame};
    automation_value(automation, frame, start.values);
    if (automation->width == SPATIAL_VALUES) {
        start.values[SPATIALIZE_VALUE] = values[SPATIALIZE_VALUE];
        start.values[DISTANCE_MODEL_VALUE] = values[DISTANCE_MODEL_VALUE];
    }
    sound_point end = {.frame = frame + frames};
    memcpy(end.values, values, automation->width * sizeof(*values));
    automation->points[kept] = start;
    automation->points[kept + 1U] = end;
    automation->count = kept + 2U;
    return SULFUR_STATUS_SUCCESS;
}

static void spatial_values(const sulfur_audio_sound_spatial *spatial, double values[SPATIAL_VALUES])
{
    for (size_t axis = 0U; axis < 3U; axis++) {
        values[axis] = spatial->position[axis];
        values[3U + axis] = spatial->direction[axis];
    }
    values[6] = spatial->min_front;
    values[7] = spatial->min_back;
    values[8] = spatial->max_front;
    values[9] = spatial->max_back;
    values[SPATIALIZE_VALUE] = spatial->spatialize ? 1.0 : 0.0;
    values[DISTANCE_MODEL_VALUE] = spatial->profile.distance_model;
    values[12] = spatial->profile.rolloff;
    values[13] = spatial->profile.cone_inner_angle;
    values[14] = spatial->profile.cone_outer_angle;
    values[15] = spatial->profile.cone_outer_gain;
}

static void spatial_at(const sulfur_audio_sound *sound, uint64_t frame, sulfur_audio_sound_spatial *spatial)
{
    double values[SPATIAL_VALUES];
    automation_value(&sound->spatial_automation, frame, values);
    double length = 0.0;
    for (size_t axis = 0U; axis < 3U; axis++) {
        spatial->position[axis] = values[axis];
        spatial->direction[axis] = values[3U + axis];
        length += values[3U + axis] * values[3U + axis];
    }
    if (!(length > 1e-12)) {
        const sound_point *last = &sound->spatial_automation.points[sound->spatial_automation.count - 1U];
        memcpy(spatial->direction, &last->values[3], sizeof(spatial->direction));
    }
    spatial->min_front = values[6];
    spatial->min_back = values[7];
    spatial->max_front = values[8] > values[6] ? values[8] : values[6];
    spatial->max_back = values[9] > values[7] ? values[9] : values[7];
    spatial->spatialize = values[SPATIALIZE_VALUE] > 0.5;
    spatial->profile = (sulfur_audio_spatial_profile){
        .distance_model = (sulfur_audio_distance_model)values[DISTANCE_MODEL_VALUE], .rolloff = values[12],
        .cone_inner_angle = values[13], .cone_outer_angle = values[14], .cone_outer_gain = (float)values[15],
    };
}

static void hold_scalar(sound_automation *automation, float value)
{
    const double values[1] = {value};
    automation_hold(automation, 1U, values);
}

static void hold_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial)
{
    double values[SPATIAL_VALUES];
    spatial_values(spatial, values);
    automation_hold(&sound->spatial_automation, SPATIAL_VALUES, values);
    sound->spatial = *spatial;
}

static sulfur_status finish_create(sulfur_audio_source *source, uint64_t length, sulfur_audio_sound **sound)
{
    sulfur_audio_sound *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        sulfur_audio_source_destroy(source);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->source = source;
    created->length = length;
    created->loop_end = length;
    sulfur_audio_source_get_format(source, &created->source_format);
    created->format = created->source_format;
    sulfur_audio_format scratch_format = created->format;
    scratch_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    scratch_format.layout = SULFUR_AUDIO_PLANAR;
    sulfur_status status = sulfur_audio_buffer_create(&scratch_format, SOUND_CHUNK_FRAMES, &created->scratch);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_create(&scratch_format, SOUND_CHUNK_FRAMES, &created->resampled);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resampler_create(&created->source_format, created->source_format.sample_rate,
                                               &created->resampler);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_destroy(created->scratch);
        sulfur_audio_buffer_destroy(created->resampled);
        sulfur_audio_source_destroy(source);
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->scratch, &created->scratch_view);
    sulfur_audio_buffer_get_view(created->resampled, &created->resampled_view);
    hold_spatial(created, &default_spatial);
    created->gain = 1.0f;
    created->pitch = 1.0f;
    hold_scalar(&created->gain_automation, 1.0f);
    hold_scalar(&created->pitch_automation, 1.0f);
    *sound = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_create(const sulfur_audio_resource *resource, sulfur_audio_sound **sound)
{
    if (sound != NULL) {
        *sound = NULL;
    }
    if (resource == NULL || sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_buffer_view samples;
    sulfur_audio_resource_get_view(resource, &samples);
    sulfur_audio_source *source = NULL;
    sulfur_status status = sulfur_audio_source_create_resource(resource, &source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return finish_create(source, samples.frames, sound);
}

sulfur_status sulfur_audio_sound_create_generator(const sulfur_audio_format *format, sulfur_audio_generate_function generate,
                                                  void *user, sulfur_audio_sound **sound)
{
    if (sound != NULL) {
        *sound = NULL;
    }
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_source *source = NULL;
    sulfur_status status = sulfur_audio_source_create_generator(format, generate, user, &source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return finish_create(source, 0U, sound);
}

sulfur_status sulfur_audio_sound_create_stream(const sulfur_audio_format *format, size_t queue_frames,
                                               sulfur_audio_sound **sound)
{
    if (sound != NULL) {
        *sound = NULL;
    }
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_source *source = NULL;
    sulfur_status status = sulfur_audio_source_create_stream(format, queue_frames, &source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = finish_create(source, 0U, sound);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*sound)->streamed = true;
    }
    return status;
}

sulfur_status sulfur_audio_sound_get_stream(sulfur_audio_sound *sound, sulfur_audio_source **source)
{
    if (source != NULL) {
        *source = NULL;
    }
    if (sound == NULL || source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sound->streamed) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *source = sound->source;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_sound_destroy(sulfur_audio_sound *sound)
{
    if (sound == NULL) {
        return;
    }
    sulfur_audio_source_destroy(sound->source);
    sulfur_audio_buffer_destroy(sound->scratch);
    sulfur_audio_buffer_destroy(sound->resampled);
    sulfur_audio_resampler_destroy(sound->resampler);
    free(sound);
}

sulfur_status sulfur_audio_sound_get_format(const sulfur_audio_sound *sound, sulfur_audio_format *format)
{
    if (sound == NULL || format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = sound->format;
    return SULFUR_STATUS_SUCCESS;
}

static void clear_resampler_input(sulfur_audio_sound *sound)
{
    sulfur_audio_resampler_reset(sound->resampler);
    sound->source_drained = false;
    sound->pending_offset = 0U;
    sound->pending_frames = 0U;
    sound->padding_frames = 0U;
}

static void restart_resampling(sulfur_audio_sound *sound)
{
    clear_resampler_input(sound);
    if (!sound->resampling) {
        sound->resampled_source_frames = (double)sound->played;
    }
    sound->resampling = sound->format.sample_rate != sound->source_format.sample_rate || sound->pitch != 1.0f;
}

sulfur_status sulfur_audio_sound_set_sample_rate(sulfur_audio_sound *sound, uint32_t sample_rate)
{
    if (sound == NULL || sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_resampler *resampler = NULL;
    sulfur_status status = sulfur_audio_resampler_create(&sound->source_format, sample_rate, &resampler);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_resampler_set_pitch(resampler, sound->pitch);
    sulfur_audio_resampler_destroy(sound->resampler);
    sound->resampler = resampler;
    sound->format.sample_rate = sample_rate;
    sound->resampled_view.format.sample_rate = sample_rate;
    restart_resampling(sound);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_pitch(sulfur_audio_sound *sound, float pitch)
{
    if (pitch == sound->pitch) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_audio_resampler_set_pitch(sound->resampler, pitch);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sound->pitch = pitch;
    if (!sound->resampling && pitch != 1.0f) {
        restart_resampling(sound);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool pitch_valid(float pitch)
{
    return isfinite(pitch) && pitch > 0.0f && pitch <= SULFUR_AUDIO_MAX_PITCH;
}

sulfur_status sulfur_audio_sound_set_pitch(sulfur_audio_sound *sound, float pitch)
{
    if (sound == NULL || !pitch_valid(pitch)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = apply_pitch(sound, pitch);
    if (status == SULFUR_STATUS_SUCCESS) {
        hold_scalar(&sound->pitch_automation, pitch);
    }
    return status;
}

sulfur_status sulfur_audio_sound_set_playback_rate(sulfur_audio_sound *sound, float rate)
{
    if (sound == NULL || !isfinite(rate) || fabsf(rate) > SULFUR_AUDIO_MAX_PITCH) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound->length == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sound->hold_playhead = rate == 0.0f;
    if (sound->hold_playhead) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool reverse = rate < 0.0f;
    bool changed = reverse != sound->reverse;
    if (changed) {
        uint64_t position = sound->position;
        if (sound->resampling && sound->resampled_source_frames < (double)UINT64_MAX) {
            position = (uint64_t)sound->resampled_source_frames;
            if (sound->looping && position >= sound->loop_end) {
                position = sound->loop_first + (position - sound->loop_end) % (sound->loop_end - sound->loop_first);
            }
        }
        uint64_t first = sound->length - sound->loop_end;
        uint64_t end = sound->length - sound->loop_first;
        sulfur_audio_source_set_loop_region(sound->source, first, end);
        sound->loop_first = first;
        sound->loop_end = end;
        sound->position = sound->started && position < sound->length ? sound->length - 1U - position : 0U;
        sound->reverse = reverse;
        sulfur_audio_source_reverse(sound->source, reverse);
        sulfur_audio_source_seek(sound->source, sound->position);
        restart_resampling(sound);
    }
    sulfur_status status = sulfur_audio_sound_set_pitch(sound, fabsf(rate));
    if (changed) {
        sound->resampled_source_frames = (double)sound->position;
    }
    return status;
}

static void follow_pitch(sulfur_audio_sound *sound, uint64_t frame)
{
    double pitch = 1.0;
    automation_value(&sound->pitch_automation, frame, &pitch);
    (void)apply_pitch(sound, (float)pitch);
}

sulfur_status sulfur_audio_sound_get_pitch(const sulfur_audio_sound *sound, float *pitch)
{
    if (sound == NULL || pitch == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pitch = sound->pitch;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_set_looping(sulfur_audio_sound *sound, bool looping)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_source_set_looping(sound->source, looping);
    if (status == SULFUR_STATUS_SUCCESS) {
        sound->looping = looping;
    }
    return status;
}

sulfur_status sulfur_audio_sound_set_loop_region(sulfur_audio_sound *sound, uint64_t first, uint64_t end)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound->reverse) {
        uint64_t last = end == 0U ? sound->length : end;
        if (first >= last || last > sound->length) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        end = sound->length - first;
        first = sound->length - last;
    }
    const sulfur_status status = sulfur_audio_source_set_loop_region(sound->source, first, end);
    if (status == SULFUR_STATUS_SUCCESS) {
        sound->loop_first = first;
        sound->loop_end = end == 0 ? sound->length : end;
    }
    return status;
}

sulfur_status sulfur_audio_sound_set_gain(sulfur_audio_sound *sound, float gain)
{
    if (sound == NULL || !isfinite(gain) || gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sound->gain = gain;
    hold_scalar(&sound->gain_automation, gain);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_get_gain(const sulfur_audio_sound *sound, float *gain)
{
    if (sound == NULL || gain == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *gain = sound->gain;
    return SULFUR_STATUS_SUCCESS;
}

static bool spatial_valid(const sulfur_audio_sound_spatial *spatial)
{
    double length = 0.0;
    for (size_t axis = 0U; axis < 3U; axis++) {
        if (!isfinite(spatial->position[axis]) || !isfinite(spatial->direction[axis])) {
            return false;
        }
        length += spatial->direction[axis] * spatial->direction[axis];
    }
    const double ranges[4] = {spatial->min_front, spatial->min_back, spatial->max_front, spatial->max_back};
    for (size_t index = 0U; index < 4U; index++) {
        if (!isfinite(ranges[index]) || ranges[index] < 0.0) {
            return false;
        }
    }
    return length > 0.0 && isfinite(length) && spatial->max_front >= spatial->min_front &&
           spatial->max_back >= spatial->min_back && sulfur_audio_spatial_profile_valid(&spatial->profile);
}

sulfur_status sulfur_audio_sound_set_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial)
{
    if (sound == NULL || spatial == NULL || !spatial_valid(spatial)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    hold_spatial(sound, spatial);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_get_spatial(const sulfur_audio_sound *sound, sulfur_audio_sound_spatial *spatial)
{
    if (sound == NULL || spatial == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *spatial = sound->spatial;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_ramp(sulfur_audio_sound *sound, sulfur_audio_sound_parameter parameter, float value,
                                      uint64_t frame, uint64_t frames)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double values[1] = {value};
    if (parameter == SULFUR_AUDIO_SOUND_GAIN && isfinite(value) && value >= 0.0f) {
        return automation_ramp(&sound->gain_automation, values, sound->next, frame, frames);
    }
    if (parameter == SULFUR_AUDIO_SOUND_PITCH && pitch_valid(value)) {
        return automation_ramp(&sound->pitch_automation, values, sound->next, frame, frames);
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_sound_ramp_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial,
                                              uint64_t frame, uint64_t frames)
{
    if (sound == NULL || spatial == NULL || !spatial_valid(spatial)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double values[SPATIAL_VALUES];
    spatial_values(spatial, values);
    return automation_ramp(&sound->spatial_automation, values, sound->next, frame, frames);
}

static uint64_t effective_frame(const sulfur_audio_sound *sound, uint64_t frame)
{
    return frame < sound->next ? sound->next : frame;
}

sulfur_status sulfur_audio_sound_start(sulfur_audio_sound *sound, uint64_t frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t position = sound->seek_on_start ? sound->position : 0U;
    sulfur_status status = sulfur_audio_source_seek(sound->source, position);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sound->started = true;
    sound->ended = false;
    sound->has_stop = false;
    sound->has_pause = false;
    sound->has_resume = false;
    sound->start_frame = effective_frame(sound, frame);
    sound->position = position;
    sound->played = position;
    sound->resampled_source_frames = (double)position;
    sound->seek_on_start = false;
    sound->resampling = false;
    sound->start_announced = false;
    sound->pause_announced = false;
    restart_resampling(sound);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_stop(sulfur_audio_sound *sound, uint64_t frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sound->started) {
        return SULFUR_STATUS_SUCCESS;
    }
    frame = effective_frame(sound, frame);
    if (frame <= sound->start_frame) {
        sound->started = false;
        sound->has_stop = false;
    } else {
        sound->has_stop = true;
        sound->stop_frame = frame;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_seek(sulfur_audio_sound *sound, uint64_t source_frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound->streamed || sound->length == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source_frame > sound->length) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t position = sound->reverse && source_frame < sound->length ?
        sound->length - 1 - source_frame : source_frame;
    const sulfur_status status = sulfur_audio_source_seek(sound->source, position);
    if (status == SULFUR_STATUS_SUCCESS) {
        sound->seek_on_start = !sound->started || sound->ended || (sound->has_stop && sound->next >= sound->stop_frame);
        sound->position = sound->played = position;
        sound->resampled_source_frames = (double)position;
        clear_resampler_input(sound);
    }
    return status;
}

sulfur_status sulfur_audio_sound_pause(sulfur_audio_sound *sound, uint64_t frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound->started) {
        sound->has_pause = true;
        sound->has_resume = false;
        sound->pause_frame = effective_frame(sound, frame);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_sound_resume(sulfur_audio_sound *sound, uint64_t frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sound->started && sound->has_pause) {
        frame = effective_frame(sound, frame);
        sound->has_resume = true;
        sound->resume_frame = frame < sound->pause_frame ? sound->pause_frame : frame;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool paused_at(const sulfur_audio_sound *sound, uint64_t frame)
{
    return sound->has_pause && frame >= sound->pause_frame && !(sound->has_resume && frame >= sound->resume_frame);
}

sulfur_status sulfur_audio_sound_get_status(const sulfur_audio_sound *sound, sulfur_audio_sound_status *status)
{
    if (sound == NULL || status == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t frame = sound->next;
    sulfur_audio_sound_state state = SULFUR_AUDIO_SOUND_PLAYING;
    if (!sound->started || sound->ended || (sound->has_stop && frame >= sound->stop_frame)) {
        state = SULFUR_AUDIO_SOUND_STOPPED;
    } else if (frame < sound->start_frame) {
        state = SULFUR_AUDIO_SOUND_SCHEDULED;
    } else if (paused_at(sound, frame)) {
        state = SULFUR_AUDIO_SOUND_PAUSED;
    }
    *status = (sulfur_audio_sound_status){
        .state = state,
        .frame = frame,
        .played_frames = sound->played,
        .duration_frames = sound->length,
        .ended = sound->ended,
    };
    if (sound->streamed) {
        sulfur_audio_source_stream_starved(sound->source, &status->starved_frames);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void announce(sulfur_audio_sound *sound, sulfur_audio_sound_event_type type, uint64_t frame)
{
    if (sound->event_count == SULFUR_AUDIO_SOUND_EVENT_CAPACITY) {
        sound->first_event = (sound->first_event + 1U) % SULFUR_AUDIO_SOUND_EVENT_CAPACITY;
        sound->event_count--;
    }
    size_t slot = (sound->first_event + sound->event_count) % SULFUR_AUDIO_SOUND_EVENT_CAPACITY;
    sound->events[slot] = (sulfur_audio_sound_event){.type = type, .frame = frame};
    sound->event_count++;
}

sulfur_status sulfur_audio_sound_poll_event(sulfur_audio_sound *sound, sulfur_audio_sound_event *event,
                                            bool *available)
{
    if (sound == NULL || event == NULL || available == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *available = sound->event_count > 0U;
    if (*available) {
        *event = sound->events[sound->first_event];
        sound->first_event = (sound->first_event + 1U) % SULFUR_AUDIO_SOUND_EVENT_CAPACITY;
        sound->event_count--;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void apply_transitions(sulfur_audio_sound *sound, uint64_t frame)
{
    bool audible = sound->start_announced && !sound->ended;
    if (sound->has_pause && sound->has_resume && frame >= sound->resume_frame) {
        if (sound->pause_announced && audible) {
            announce(sound, SULFUR_AUDIO_SOUND_EVENT_RESUMED, frame);
        }
        sound->has_pause = false;
        sound->has_resume = false;
        sound->pause_announced = false;
    }
    if (sound->has_stop && frame >= sound->stop_frame) {
        if (audible) {
            announce(sound, SULFUR_AUDIO_SOUND_EVENT_STOPPED, frame);
        }
        sound->started = false;
        sound->has_stop = false;
        sound->has_pause = false;
        sound->has_resume = false;
        return;
    }
    if (!sound->started || frame < sound->start_frame) {
        return;
    }
    if (!sound->start_announced) {
        sound->start_announced = true;
        announce(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, frame);
    }
    if (sound->has_pause && !sound->pause_announced && frame >= sound->pause_frame && !sound->ended) {
        sound->pause_announced = true;
        announce(sound, SULFUR_AUDIO_SOUND_EVENT_PAUSED, frame);
    }
}

static bool active_at(const sulfur_audio_sound *sound, uint64_t frame)
{
    return sound->started && !sound->ended && frame >= sound->start_frame && !paused_at(sound, frame);
}

static uint64_t earlier_event(uint64_t boundary, bool present, uint64_t event, uint64_t frame)
{
    return present && event > frame && event < boundary ? event : boundary;
}

static uint64_t next_boundary(const sulfur_audio_sound *sound, uint64_t frame, uint64_t end)
{
    uint64_t boundary = earlier_event(end, sound->started, sound->start_frame, frame);
    boundary = earlier_event(boundary, sound->has_stop, sound->stop_frame, frame);
    boundary = earlier_event(boundary, sound->has_pause, sound->pause_frame, frame);
    return earlier_event(boundary, sound->has_resume, sound->resume_frame, frame);
}

static double source_step(const sulfur_audio_sound *sound)
{
    return (double)sound->source_format.sample_rate / sound->format.sample_rate * sound->pitch;
}

static uint64_t advance_loop(const sulfur_audio_sound *sound, uint64_t position, uint64_t frames)
{
    const uint64_t span = sound->loop_end - sound->loop_first;
    if (position < sound->loop_end) {
        const uint64_t remaining = sound->loop_end - position;
        if (frames < remaining) {
            return position + frames;
        }
        return sound->loop_first + (frames - remaining) % span;
    }
    return sound->loop_first + frames % span;
}

static uint64_t skip_resampled(sulfur_audio_sound *sound, uint64_t timeline_frames)
{
    double step = source_step(sound);
    double target = sound->resampled_source_frames + (double)timeline_frames * step;
    uint64_t covered = timeline_frames;
    if (sound->length != 0U && !sound->looping && target >= (double)sound->length) {
        double remaining = (double)sound->length - sound->resampled_source_frames;
        covered = remaining > 0.0 ? (uint64_t)ceil(remaining / step) : 0U;
        target = (double)sound->length;
        sound->ended = true;
    }
    uint64_t whole = (uint64_t)target;
    sound->position = sound->length != 0U && sound->looping ? advance_loop(sound, 0, whole) : whole;
    (void)sulfur_audio_source_seek(sound->source, sound->position);
    clear_resampler_input(sound);
    sound->resampled_source_frames = target;
    sound->played = whole;
    return covered;
}

static uint64_t skip_frames(sulfur_audio_sound *sound, uint64_t frames)
{
    if (sound->hold_playhead) {
        return frames;
    }
    if (sound->resampling) {
        return skip_resampled(sound, frames);
    }
    if (sound->length == 0U) {
        sound->position += frames;
        sound->played += frames;
    } else if (sound->looping) {
        sound->position = advance_loop(sound, sound->position, frames);
        sound->played += frames;
    } else {
        uint64_t remaining = sound->length - sound->position;
        if (frames >= remaining) {
            frames = remaining;
            sound->ended = true;
        }
        sound->position += frames;
        sound->played += frames;
    }
    (void)sulfur_audio_source_seek(sound->source, sound->position);
    return frames;
}

static void apply_gain(sulfur_audio_sound *sound, const sulfur_audio_buffer_view *samples, uint64_t first)
{
    const sound_automation *automation = &sound->gain_automation;
    uint64_t end = first + samples->frames;
    double start_gain = 1.0;
    double end_gain = 1.0;
    automation_value(automation, first, &start_gain);
    automation_value(automation, end, &end_gain);
    sound->gain = (float)end_gain;
    bool straight = !automation_bends_within(automation, first, end);
    if (straight && start_gain == 1.0 && end_gain == 1.0) {
        return;
    }
    double step = (end_gain - start_gain) / (double)samples->frames;
    for (size_t frame = 0U; frame < samples->frames; frame++) {
        double gain = start_gain + step * (double)frame;
        if (!straight) {
            automation_value(automation, first + frame, &gain);
        }
        for (uint32_t channel = 0U; channel < samples->format.channel_count; channel++) {
            float *plane = samples->planes[channel];
            plane[frame] *= (float)gain;
        }
    }
}

static void add_frames(const sulfur_audio_buffer_view *samples, const sulfur_audio_buffer_view *destination,
                       size_t first_frame)
{
    const sulfur_audio_format *format = &destination->format;
    bool planar = format->layout == SULFUR_AUDIO_PLANAR;
    size_t channels = format->channel_count;
    for (size_t channel = 0U; channel < channels; channel++) {
        const float *input = samples->planes[channel];
        size_t index = planar ? first_frame : first_frame * channels + channel;
        size_t stride = planar ? 1U : channels;
        void *plane = destination->planes[planar ? channel : 0U];
        if (format->sample_type == SULFUR_AUDIO_SAMPLE_F32) {
            float *output = plane;
            for (size_t frame = 0U; frame < samples->frames; frame++, index += stride) {
                output[index] += input[frame];
            }
        } else {
            double *output = plane;
            for (size_t frame = 0U; frame < samples->frames; frame++, index += stride) {
                output[index] += (double)input[frame];
            }
        }
    }
}

static sulfur_status read_source(sulfur_audio_sound *sound, const sulfur_audio_buffer_view *chunk, size_t *read)
{
    sulfur_status status = sulfur_audio_source_read(sound->source, chunk, read);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sound->length != 0U && sound->looping) {
        sound->position = advance_loop(sound, sound->position, *read);
    } else {
        sound->position += *read;
    }
    sound->played += *read;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status refill_pending(sulfur_audio_sound *sound)
{
    sound->pending_offset = 0U;
    if (!sound->source_drained) {
        size_t read = 0U;
        sulfur_status status = read_source(sound, &sound->scratch_view, &read);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sound->pending_frames = read;
        if (read == SOUND_CHUNK_FRAMES) {
            return SULFUR_STATUS_SUCCESS;
        }
        sound->source_drained = true;
        sulfur_audio_resampler_latency(sound->resampler, &sound->padding_frames);
        sound->padding_frames++;
    }
    size_t padding = SOUND_CHUNK_FRAMES - sound->pending_frames;
    if (padding > sound->padding_frames) {
        padding = sound->padding_frames;
    }
    if (padding > 0U) {
        sulfur_audio_buffer_view silence;
        sulfur_audio_buffer_view_slice(&sound->scratch_view, sound->pending_frames, padding, &silence);
        sulfur_audio_buffer_view_silence(&silence);
        sound->pending_frames += padding;
        sound->padding_frames -= padding;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resample_frames(sulfur_audio_sound *sound, const sulfur_audio_buffer_view *chunk, size_t *made)
{
    size_t done = 0U;
    while (done < chunk->frames) {
        if (sound->pending_frames == 0U) {
            sulfur_status status = refill_pending(sound);
            if (status != SULFUR_STATUS_SUCCESS) {
                *made = done;
                return status;
            }
        }
        sulfur_audio_buffer_view input;
        sulfur_audio_buffer_view output;
        sulfur_audio_buffer_view_slice(&sound->scratch_view, sound->pending_offset, sound->pending_frames, &input);
        sulfur_audio_buffer_view_slice(chunk, done, chunk->frames - done, &output);
        size_t consumed = 0U;
        size_t produced = 0U;
        sulfur_audio_resampler_process(sound->resampler, sound->pending_frames > 0U ? &input : NULL, &consumed,
                                       &output, &produced);
        sound->pending_offset += consumed;
        sound->pending_frames -= consumed;
        done += produced;
        if (consumed == 0U && produced == 0U) {
            break;
        }
    }
    *made = done;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status play_frames(sulfur_audio_sound *sound, const sulfur_audio_buffer_view *destination,
                                 sound_output output, uint64_t timeline_frame, size_t first_frame, size_t frames,
                                 size_t *covered)
{
    if (sound->hold_playhead) {
        *covered = 0U;
        return SULFUR_STATUS_SUCCESS;
    }
    size_t done = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (done < frames) {
        size_t wanted = frames - done < SOUND_CHUNK_FRAMES ? frames - done : SOUND_CHUNK_FRAMES;
        follow_pitch(sound, timeline_frame + done);
        sulfur_audio_buffer_view chunk;
        size_t made = 0U;
        if (sound->resampling) {
            sulfur_audio_buffer_view_slice(&sound->resampled_view, 0U, wanted, &chunk);
            status = resample_frames(sound, &chunk, &made);
            sound->resampled_source_frames += (double)made * source_step(sound);
            sound->played = (uint64_t)llround(sound->resampled_source_frames);
        } else {
            sulfur_audio_buffer_view_slice(&sound->scratch_view, 0U, wanted, &chunk);
            status = read_source(sound, &chunk, &made);
        }
        if (made > 0U) {
            chunk.frames = made;
            apply_gain(sound, &chunk, timeline_frame + done);
            if (output == SOUND_MIX) {
                add_frames(&chunk, destination, first_frame + done);
            } else {
                sulfur_audio_buffer_view part;
                sulfur_audio_buffer_view_slice(destination, first_frame + done, made, &part);
                sulfur_audio_buffer_view_convert(&chunk, &part);
            }
        }
        done += made;
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (made < wanted) {
            sound->ended = true;
            break;
        }
    }
    *covered = done;
    return status;
}

static sulfur_status advance(sulfur_audio_sound *sound, uint64_t from, uint64_t to,
                             const sulfur_audio_buffer_view *destination, sound_output output)
{
    uint64_t frame = from;
    while (frame < to) {
        apply_transitions(sound, frame);
        uint64_t boundary = next_boundary(sound, frame, to);
        size_t offset = (size_t)(frame - from);
        size_t span = (size_t)(boundary - frame);
        uint64_t covered = 0U;
        if (active_at(sound, frame)) {
            if (output == SOUND_SKIP) {
                follow_pitch(sound, frame);
                covered = skip_frames(sound, boundary - frame);
            } else {
                size_t played = 0U;
                sulfur_status status = play_frames(sound, destination, output, frame, offset, span, &played);
                covered = played;
                if (status != SULFUR_STATUS_SUCCESS) {
                    sound->next = frame + covered;
                    return status;
                }
            }
            if (sound->ended) {
                announce(sound, SULFUR_AUDIO_SOUND_EVENT_ENDED, frame + covered);
            }
        }
        if (output == SOUND_RENDER && covered < span) {
            sulfur_audio_buffer_view silent;
            sulfur_audio_buffer_view_slice(destination, offset + (size_t)covered, span - (size_t)covered, &silent);
            sulfur_audio_buffer_view_silence(&silent);
        }
        frame = boundary;
    }
    sound->next = to;
    follow_pitch(sound, to);
    double gain = 1.0;
    automation_value(&sound->gain_automation, to, &gain);
    sound->gain = (float)gain;
    spatial_at(sound, to, &sound->spatial);
    automation_prune(&sound->gain_automation, to);
    automation_prune(&sound->pitch_automation, to);
    automation_prune(&sound->spatial_automation, to);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status produce(sulfur_audio_sound *sound, uint64_t frame, const sulfur_audio_buffer_view *destination,
                             sound_output output)
{
    if (sound == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_audio_format *format = &destination->format;
    if (format->sample_rate != sound->format.sample_rate || format->channel_count != sound->format.channel_count ||
        memcmp(format->channels, sound->format.channels, format->channel_count * sizeof(format->channels[0])) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (output == SOUND_MIX && format->sample_type != SULFUR_AUDIO_SAMPLE_F32 &&
        format->sample_type != SULFUR_AUDIO_SAMPLE_F64) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (frame < sound->next || destination->frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (frame > sound->next) {
        (void)advance(sound, sound->next, frame, NULL, SOUND_SKIP);
    }
    return advance(sound, frame, frame + destination->frames, destination, output);
}

sulfur_status sulfur_audio_sound_render(sulfur_audio_sound *sound, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination)
{
    return produce(sound, frame, destination, SOUND_RENDER);
}

sulfur_status sulfur_audio_sound_mix(sulfur_audio_sound *sound, uint64_t frame,
                                     const sulfur_audio_buffer_view *destination)
{
    return produce(sound, frame, destination, SOUND_MIX);
}
