#include <sulfur/video_playback.h>

#include <math.h>
#include <stdlib.h>

struct sulfur_video_playback {
    sulfur_video_playback_config config;
    sulfur_video_playback_state state;
    sulfur_video_playback_source source;
    const char *(*backend)(void *source);
    sulfur_audio_context *audio_context;
    sulfur_audio_stream *audio;
    sulfur_audio_buffer_view audio_pending;
    uint64_t audio_sample, audio_base_ns, audio_end;
    uint32_t audio_media_rate, audio_output_rate;
    bool audio_started, audio_eof, owns_audio_context, resume_seek;
    double speed;
    uint64_t position, anchor_position, anchor_time, audio_anchor;
    uint64_t end_time, loop_start, loop_end;
    size_t start, count;
    bool ended_input, anchored, audio_master, looping;
    sulfur_video_frame *queue[];
};

const sulfur_event_type *sulfur_video_playback_event_type(void)
{
    static const sulfur_event_type type = {.size = sizeof(sulfur_video_playback_event)};
    return &type;
}

static sulfur_status change_state(sulfur_video_playback *playback, sulfur_video_playback_state state)
{
    if (playback->state == state) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (playback->config.events) {
        const sulfur_video_playback_event event = {playback->config.event_id, playback->position, state};
        sulfur_status status = sulfur_event_enqueue(playback->config.events, sulfur_video_playback_event_type(), &event);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    playback->state = state;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_video_frame *pop(sulfur_video_playback *playback)
{
    sulfur_video_frame *frame = playback->queue[playback->start];
    playback->start = (playback->start + 1) % playback->config.queue_frames;
    --playback->count;
    return frame;
}

static void flush(sulfur_video_playback *playback)
{
    while (playback->count) {
        sulfur_video_frame_release(pop(playback));
    }
}

sulfur_status sulfur_video_playback_create_with_source(const sulfur_video_playback_config *config,
    const sulfur_video_playback_source *source, sulfur_audio_context *audio, sulfur_video_playback **playback)
{
    if (!config || !playback || !config->queue_frames || config->preload_frames > config->queue_frames ||
        !config->default_frame_duration_ns ||
        (source && (!source->read_video || (source->read_audio && !config->seek))) ||
        config->queue_frames > (SIZE_MAX - sizeof(**playback)) / sizeof(sulfur_video_frame *)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_video_playback *created = calloc(1, sizeof(*created) + config->queue_frames * sizeof(sulfur_video_frame *));
    *playback = created;
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->config = *config;
    if (source) {
        created->source = *source;
    }
    created->audio_context = audio;
    created->speed = 1.0;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_create(const sulfur_video_playback_config *config, sulfur_video_playback **playback)
{
    return sulfur_video_playback_create_with_source(config, NULL, NULL, playback);
}

void sulfur_video_playback_set_backend_query(sulfur_video_playback *playback, const char *(*query)(void *))
{
    playback->backend = query;
}

const char *sulfur_video_playback_backend(const sulfur_video_playback *playback)
{
    return playback && playback->backend ? playback->backend(playback->config.user) : NULL;
}

static void reset_audio(sulfur_video_playback *playback)
{
    sulfur_audio_stream_destroy(playback->audio);
    playback->audio = NULL;
    playback->audio_pending = (sulfur_audio_buffer_view){0};
    playback->audio_started = false;
    playback->audio_eof = false;
    playback->audio_end = 0;
}

void sulfur_video_playback_destroy(sulfur_video_playback *playback)
{
    if (playback) {
        reset_audio(playback);
        if (playback->owns_audio_context) {
            sulfur_audio_context_destroy(playback->audio_context);
        }
        if (playback->source.destroy) {
            playback->source.destroy(playback->config.user);
        }
        flush(playback);
        free(playback);
    }
}

sulfur_status sulfur_video_playback_queue(sulfur_video_playback *playback, sulfur_video_frame *frame)
{
    const sulfur_video_frame_desc *desc = sulfur_video_frame_description(frame);
    if (!playback || !desc || playback->ended_input) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->count == playback->config.queue_frames) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const size_t size = playback->config.queue_frames;
    if (playback->count) {
        const sulfur_video_frame_desc *last =
            sulfur_video_frame_description(playback->queue[(playback->start + playback->count - 1) % size]);
        if (desc->timestamp_ns < last->timestamp_ns) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (!sulfur_video_frame_retain(frame)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    playback->queue[(playback->start + playback->count) % size] = frame;
    ++playback->count;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_video_playback_end_input(sulfur_video_playback *playback)
{
    if (playback) {
        playback->ended_input = true;
    }
}

sulfur_status sulfur_video_playback_play(sulfur_video_playback *playback, uint64_t now_ns)
{
    if (!playback || playback->state == SULFUR_VIDEO_ENDED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->state == SULFUR_VIDEO_PLAYING || playback->state == SULFUR_VIDEO_BUFFERING) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (playback->resume_seek) {
        sulfur_status status = sulfur_video_playback_seek(playback, playback->position);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = change_state(playback, SULFUR_VIDEO_BUFFERING);
    if (status == SULFUR_STATUS_SUCCESS) {
        playback->anchor_time = now_ns;
        playback->anchored = false;
    }
    return status;
}

sulfur_status sulfur_video_playback_pause(sulfur_video_playback *playback)
{
    if (!playback || (playback->state != SULFUR_VIDEO_PLAYING && playback->state != SULFUR_VIDEO_BUFFERING &&
        playback->state != SULFUR_VIDEO_PAUSED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = change_state(playback, SULFUR_VIDEO_PAUSED);
    if (status == SULFUR_STATUS_SUCCESS && playback->source.read_audio) {
        reset_audio(playback);
        playback->resume_seek = true;
    }
    return status;
}

sulfur_status sulfur_video_playback_seek(sulfur_video_playback *playback, uint64_t position_ns)
{
    if (!playback || (playback->config.duration_ns && position_ns > playback->config.duration_ns)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!playback->config.seek) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = playback->config.seek(position_ns, playback->config.user);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    flush(playback);
    reset_audio(playback);
    playback->resume_seek = false;
    playback->audio_base_ns = position_ns;
    playback->position = position_ns;
    playback->end_time = position_ns;
    playback->ended_input = false;
    playback->anchored = false;
    if (playback->state == SULFUR_VIDEO_ENDED) {
        return change_state(playback, SULFUR_VIDEO_PAUSED);
    }
    if (playback->state == SULFUR_VIDEO_PLAYING) {
        return change_state(playback, SULFUR_VIDEO_BUFFERING);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_stop(sulfur_video_playback *playback)
{
    if (!playback) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->config.seek) {
        sulfur_status status = sulfur_video_playback_seek(playback, 0);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    } else {
        flush(playback);
        playback->position = 0;
        playback->end_time = 0;
        playback->ended_input = false;
        playback->anchored = false;
    }
    return change_state(playback, SULFUR_VIDEO_STOPPED);
}

sulfur_status sulfur_video_playback_speed(sulfur_video_playback *playback, double speed)
{
    if (!playback || !isfinite(speed) || speed <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->source.read_audio && playback->speed != speed) {
        const double rate = round(playback->audio_media_rate * speed);
        if (playback->audio_media_rate && (rate < 1.0 || rate > UINT32_MAX)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (playback->audio || playback->audio_eof) {
            sulfur_status status = sulfur_video_playback_seek(playback, playback->position);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    playback->speed = speed;
    playback->anchored = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_loop(sulfur_video_playback *playback, bool enabled, uint64_t start_ns, uint64_t end_ns)
{
    if (!playback || (enabled && (!playback->config.seek || end_ns <= start_ns ||
        (playback->config.duration_ns && end_ns > playback->config.duration_ns)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->source.read_audio && (playback->audio || playback->audio_eof)) {
        sulfur_status status = sulfur_video_playback_seek(playback, playback->position);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    playback->looping = enabled;
    playback->loop_start = start_ns;
    playback->loop_end = end_ns;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fill_video(sulfur_video_playback *playback)
{
    for (size_t i = 0; playback->source.read_video && !playback->ended_input &&
         playback->count < playback->config.queue_frames && i < playback->config.queue_frames; ++i) {
        sulfur_video_frame *frame = NULL;
        bool eof = false;
        sulfur_status status = playback->source.read_video(playback->config.user, &frame, &eof);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS && frame) {
            status = sulfur_video_playback_queue(playback, frame);
        }
        sulfur_video_frame_release(frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        playback->ended_input = eof;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_step(sulfur_video_playback *playback, sulfur_video_frame **frame)
{
    if (!playback || !frame || (playback->state != SULFUR_VIDEO_PAUSED && playback->state != SULFUR_VIDEO_STOPPED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    sulfur_status status = fill_video(playback);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!playback->count) {
        return playback->ended_input ? change_state(playback, SULFUR_VIDEO_ENDED) : SULFUR_STATUS_RESOURCE_BUSY;
    }
    status = change_state(playback, SULFUR_VIDEO_PAUSED);
    if (status == SULFUR_STATUS_SUCCESS) {
        *frame = pop(playback);
        playback->position = sulfur_video_frame_description(*frame)->timestamp_ns;
        playback->resume_seek = playback->source.read_audio != NULL;
    }
    return status;
}

static uint64_t add_time(uint64_t base, long double elapsed)
{
    return elapsed >= (long double)(UINT64_MAX - base) ? UINT64_MAX : base + (uint64_t)elapsed;
}

static uint64_t timestamp_sample(uint64_t timestamp, uint32_t rate)
{
    return timestamp / 1000000000ULL * rate +
        (timestamp % 1000000000ULL * rate + 500000000ULL) / 1000000000ULL;
}

static sulfur_status open_audio(sulfur_video_playback *playback)
{
    if (!playback->audio_context) {
        sulfur_status status = sulfur_audio_context_create(&playback->audio_context);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        playback->owns_audio_context = true;
    }
    sulfur_audio_playback_desc desc = {
        .format = playback->audio_pending.format, .queue_frames = 8192,
    };
    const double rate = round(desc.format.sample_rate * playback->speed);
    if (rate < 1.0 || rate > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    playback->audio_media_rate = desc.format.sample_rate;
    playback->audio_output_rate = (uint32_t)rate;
    desc.format.sample_rate = playback->audio_output_rate;
    return sulfur_audio_playback_create(playback->audio_context, &desc, &playback->audio);
}

static sulfur_status fill_audio(sulfur_video_playback *playback)
{
    for (size_t i = 0; i < 32 && !playback->audio_eof; ++i) {
        if (!playback->audio_pending.frames) {
            sulfur_status status = playback->source.read_audio(playback->config.user, &playback->audio_pending,
                &playback->audio_sample, &playback->audio_eof);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (status != SULFUR_STATUS_SUCCESS || playback->audio_eof) {
                return status;
            }
        }
        sulfur_audio_buffer_view samples = playback->audio_pending;
        const uint32_t rate = samples.format.sample_rate;
        if (!samples.frames || !rate || samples.frames > UINT64_MAX - playback->audio_sample ||
            (playback->audio && rate != playback->audio_media_rate)) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        const uint64_t base = timestamp_sample(playback->audio_base_ns, rate);
        const uint64_t end = playback->looping ? timestamp_sample(playback->loop_end, rate) : UINT64_MAX;
        if (playback->audio_sample >= end) {
            playback->audio_eof = true;
            break;
        }
        if (!playback->audio) {
            sulfur_status status = open_audio(playback);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        size_t skip = 0;
        if (playback->audio_sample < base) {
            uint64_t gap = base - playback->audio_sample;
            skip = gap < samples.frames ? (size_t)gap : samples.frames;
        }
        const uint64_t remaining = end - playback->audio_sample;
        size_t count = remaining < samples.frames ? (size_t)remaining : samples.frames;
        size_t consumed = skip;
        if (count > skip) {
            sulfur_status status = sulfur_audio_buffer_view_slice(&playback->audio_pending, skip, count - skip, &samples);
            if (status == SULFUR_STATUS_SUCCESS) {
                size_t written;
                samples.format.sample_rate = playback->audio_output_rate;
                status = sulfur_audio_stream_write_at(playback->audio, &samples,
                    playback->audio_sample + skip - base, &written);
                if (status == SULFUR_STATUS_SUCCESS) {
                    consumed += written;
                }
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        playback->audio_sample += consumed;
        if (playback->audio_sample > base && playback->audio_sample - base > playback->audio_end) {
            playback->audio_end = playback->audio_sample - base;
        }
        if (consumed == playback->audio_pending.frames) {
            playback->audio_pending.frames = 0;
        } else {
            if (consumed) {
                sulfur_status status = sulfur_audio_buffer_view_slice(&playback->audio_pending, consumed,
                    playback->audio_pending.frames - consumed, &samples);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                playback->audio_pending = samples;
            }
            break;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_update(sulfur_video_playback *playback, uint64_t now_ns,
    const sulfur_audio_clock *active_audio, sulfur_video_frame **frame)
{
    if (!playback || !frame) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    if (playback->state != SULFUR_VIDEO_PLAYING && playback->state != SULFUR_VIDEO_BUFFERING) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = fill_video(playback);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (playback->source.read_audio) {
        status = fill_audio(playback);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const bool owned_audio = playback->audio != NULL;
    sulfur_audio_clock clock;
    if (playback->state == SULFUR_VIDEO_BUFFERING) {
        size_t required = playback->config.preload_frames ? playback->config.preload_frames : 1;
        const bool external_clock = active_audio && active_audio->timed && active_audio->sample_rate;
        if (playback->count < required && !playback->ended_input && !external_clock) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (playback->source.read_audio && !owned_audio && !playback->audio_eof) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (owned_audio && !playback->audio_started) {
            status = sulfur_audio_stream_start(playback->audio);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            playback->audio_started = true;
        }
        status = change_state(playback, SULFUR_VIDEO_PLAYING);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (owned_audio) {
        sulfur_audio_stream_state state;
        sulfur_audio_stream_get_state(playback->audio, &state);
        if (state == SULFUR_AUDIO_STREAM_DISCONNECTED) {
            return SULFUR_STATUS_DEVICE_LOST;
        }
        sulfur_audio_stream_get_clock(playback->audio, &clock);
        active_audio = &clock;
    }
    const bool use_audio = active_audio && active_audio->timed && active_audio->sample_rate;
    uint64_t audio_frame = 0;
    if (use_audio) {
        status = sulfur_audio_clock_frame_at(active_audio, now_ns, &audio_frame);
        if (status != SULFUR_STATUS_SUCCESS && !(owned_audio && now_ns < active_audio->monotonic_ns)) {
            return status;
        }
        if (owned_audio && audio_frame > clock.rendered_frames) {
            audio_frame = clock.rendered_frames;
        }
    } else if (owned_audio) {
        audio_frame = clock.rendered_frames;
    }
    if (!playback->anchored || use_audio != playback->audio_master || now_ns < playback->anchor_time ||
        (use_audio && audio_frame < playback->audio_anchor)) {
        playback->anchored = true;
        playback->audio_master = use_audio;
        playback->audio_anchor = audio_frame;
        playback->anchor_position = playback->position;
        playback->anchor_time = now_ns;
    }
    const long double elapsed = use_audio ? (audio_frame - playback->audio_anchor) * 1000000000.0L / active_audio->sample_rate :
        now_ns - playback->anchor_time;
    if (owned_audio) {
        playback->position = add_time(playback->audio_base_ns, audio_frame * 1000000000.0L / playback->audio_media_rate);
    } else {
        playback->position = add_time(playback->anchor_position, elapsed * playback->speed);
    }
    if (playback->looping && playback->position >= playback->loop_end) {
        return sulfur_video_playback_seek(playback,
            playback->loop_start + (playback->position - playback->loop_end) % (playback->loop_end - playback->loop_start));
    }
    while (playback->count) {
        const sulfur_video_frame_desc *desc = sulfur_video_frame_description(playback->queue[playback->start]);
        uint64_t duration = desc->duration_ns;
        if (!duration && playback->count > 1) {
            const size_t next_index = (playback->start + 1) % playback->config.queue_frames;
            const sulfur_video_frame_desc *next = sulfur_video_frame_description(playback->queue[next_index]);
            duration = next->timestamp_ns - desc->timestamp_ns;
        }
        if (!duration) {
            duration = playback->config.default_frame_duration_ns;
        }
        sulfur_audio_video_action action = desc->timestamp_ns > playback->position ? SULFUR_AUDIO_VIDEO_HOLD :
            (playback->position - desc->timestamp_ns >= duration ? SULFUR_AUDIO_VIDEO_DROP : SULFUR_AUDIO_VIDEO_PRESENT);
        if (!owned_audio && use_audio && playback->speed == 1.0 && desc->timestamp_ns >= playback->anchor_position) {
            sulfur_audio_video_sync_result result;
            sulfur_status status = sulfur_audio_video_sync(active_audio, playback->audio_anchor, playback->anchor_position,
                desc->timestamp_ns, duration, now_ns, &result);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            action = result.action;
        }
        if (action == SULFUR_AUDIO_VIDEO_HOLD) {
            break;
        }
        playback->end_time = add_time(desc->timestamp_ns, duration);
        sulfur_video_frame *ready = pop(playback);
        if (action == SULFUR_AUDIO_VIDEO_PRESENT) {
            *frame = ready;
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_video_frame_release(ready);
    }
    if (!playback->count && playback->ended_input) {
        uint64_t end = playback->config.duration_ns ? playback->config.duration_ns : playback->end_time;
        if (owned_audio && !playback->config.duration_ns) {
            if (!playback->audio_eof) {
                return SULFUR_STATUS_SUCCESS;
            }
            const uint64_t audio_end = add_time(playback->audio_base_ns,
                playback->audio_end * 1000000000.0L / playback->audio_media_rate);
            if (audio_end > end) {
                end = audio_end;
            }
        }
        if (playback->position >= end) {
            playback->position = end;
            reset_audio(playback);
            return change_state(playback, SULFUR_VIDEO_ENDED);
        }
    } else if (!playback->count && !owned_audio && !use_audio && playback->position >= playback->end_time) {
        playback->anchored = false;
        playback->position = playback->end_time;
        return change_state(playback, SULFUR_VIDEO_BUFFERING);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_video_playback_state sulfur_video_playback_get_state(const sulfur_video_playback *playback)
{
    return playback ? playback->state : SULFUR_VIDEO_STOPPED;
}

uint64_t sulfur_video_playback_position(const sulfur_video_playback *playback)
{
    return playback ? playback->position : 0;
}

uint64_t sulfur_video_playback_duration(const sulfur_video_playback *playback)
{
    return playback ? playback->config.duration_ns : 0;
}
