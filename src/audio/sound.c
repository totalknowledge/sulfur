#include <sulfur/audio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SOUND_CHUNK_FRAMES = 256 };

typedef enum sound_output {
    SOUND_SKIP,
    SOUND_RENDER,
    SOUND_MIX,
} sound_output;

struct sulfur_audio_sound {
    sulfur_audio_source *source;
    sulfur_audio_format format;
    uint64_t length;
    sulfur_audio_buffer *scratch;
    sulfur_audio_buffer_view scratch_view;
    sulfur_audio_sound_spatial spatial;
    float gain;
    bool looping;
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

static sulfur_status finish_create(sulfur_audio_source *source, uint64_t length, sulfur_audio_sound **sound)
{
    sulfur_audio_sound *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        sulfur_audio_source_destroy(source);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->source = source;
    created->length = length;
    sulfur_audio_source_get_format(source, &created->format);
    sulfur_audio_format scratch_format = created->format;
    scratch_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    scratch_format.layout = SULFUR_AUDIO_PLANAR;
    sulfur_status status = sulfur_audio_buffer_create(&scratch_format, SOUND_CHUNK_FRAMES, &created->scratch);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_source_destroy(source);
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->scratch, &created->scratch_view);
    created->spatial = default_spatial;
    created->gain = 1.0f;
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

sulfur_status sulfur_audio_sound_create_generator(const sulfur_audio_format *format, sulfur_audio_generate_fn generate,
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

void sulfur_audio_sound_destroy(sulfur_audio_sound *sound)
{
    if (sound == NULL) {
        return;
    }
    sulfur_audio_source_destroy(sound->source);
    sulfur_audio_buffer_destroy(sound->scratch);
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

sulfur_status sulfur_audio_sound_set_gain(sulfur_audio_sound *sound, float gain)
{
    if (sound == NULL || !isfinite(gain) || gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sound->gain = gain;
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
           spatial->max_back >= spatial->min_back;
}

sulfur_status sulfur_audio_sound_set_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial)
{
    if (sound == NULL || spatial == NULL || !spatial_valid(spatial)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sound->spatial = *spatial;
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

static uint64_t effective_frame(const sulfur_audio_sound *sound, uint64_t frame)
{
    return frame < sound->next ? sound->next : frame;
}

sulfur_status sulfur_audio_sound_start(sulfur_audio_sound *sound, uint64_t frame)
{
    if (sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_source_seek(sound->source, 0U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sound->started = true;
    sound->ended = false;
    sound->has_stop = false;
    sound->has_pause = false;
    sound->has_resume = false;
    sound->start_frame = effective_frame(sound, frame);
    sound->position = 0U;
    sound->played = 0U;
    sound->start_announced = false;
    sound->pause_announced = false;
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

static uint64_t skip_frames(sulfur_audio_sound *sound, uint64_t frames)
{
    if (sound->length == 0U) {
        sound->position += frames;
        sound->played += frames;
    } else if (sound->looping) {
        sound->position = (sound->position % sound->length + frames % sound->length) % sound->length;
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

static void apply_gain(const sulfur_audio_buffer_view *samples, float gain)
{
    if (gain == 1.0f) {
        return;
    }
    for (uint32_t channel = 0U; channel < samples->format.channel_count; channel++) {
        float *plane = samples->planes[channel];
        for (size_t frame = 0U; frame < samples->frames; frame++) {
            plane[frame] *= gain;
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

static sulfur_status play_frames(sulfur_audio_sound *sound, const sulfur_audio_buffer_view *destination,
                                 sound_output output, size_t first_frame, size_t frames, size_t *covered)
{
    size_t done = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (done < frames) {
        size_t wanted = frames - done < SOUND_CHUNK_FRAMES ? frames - done : SOUND_CHUNK_FRAMES;
        sulfur_audio_buffer_view chunk;
        size_t read = 0U;
        sulfur_audio_buffer_view_slice(&sound->scratch_view, 0U, wanted, &chunk);
        status = sulfur_audio_source_read(sound->source, &chunk, &read);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sound->position += read;
        if (sound->length != 0U && sound->looping) {
            sound->position %= sound->length;
        }
        sound->played += read;
        if (read > 0U) {
            chunk.frames = read;
            apply_gain(&chunk, sound->gain);
            if (output == SOUND_MIX) {
                add_frames(&chunk, destination, first_frame + done);
            } else {
                sulfur_audio_buffer_view part;
                sulfur_audio_buffer_view_slice(destination, first_frame + done, read, &part);
                sulfur_audio_buffer_view_convert(&chunk, &part);
            }
        }
        done += read;
        if (read < wanted) {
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
                covered = skip_frames(sound, boundary - frame);
            } else {
                size_t played = 0U;
                sulfur_status status = play_frames(sound, destination, output, offset, span, &played);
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
