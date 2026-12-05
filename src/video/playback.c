#include <sulfur/video_playback.h>

#include <math.h>
#include <stdlib.h>

struct sulfur_video_playback {
    sulfur_video_playback_config config;
    sulfur_video_playback_state state;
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

sulfur_status sulfur_video_playback_create(const sulfur_video_playback_config *config, sulfur_video_playback **playback)
{
    if (!config || !playback || !config->queue_frames || config->preload_frames > config->queue_frames ||
        !config->default_frame_duration_ns ||
        config->queue_frames > (SIZE_MAX - sizeof(**playback)) / sizeof(sulfur_video_frame *)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_video_playback *created = calloc(1, sizeof(*created) + config->queue_frames * sizeof(sulfur_video_frame *));
    *playback = created;
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->config = *config;
    created->speed = 1.0;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_video_playback_destroy(sulfur_video_playback *playback)
{
    if (playback) {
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
    return change_state(playback, SULFUR_VIDEO_PAUSED);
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
    playback->looping = enabled;
    playback->loop_start = start_ns;
    playback->loop_end = end_ns;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_playback_step(sulfur_video_playback *playback, sulfur_video_frame **frame)
{
    if (!playback || !frame || (playback->state != SULFUR_VIDEO_PAUSED && playback->state != SULFUR_VIDEO_STOPPED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    if (!playback->count) {
        return playback->ended_input ? change_state(playback, SULFUR_VIDEO_ENDED) : SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = change_state(playback, SULFUR_VIDEO_PAUSED);
    if (status == SULFUR_STATUS_SUCCESS) {
        *frame = pop(playback);
        playback->position = sulfur_video_frame_description(*frame)->timestamp_ns;
    }
    return status;
}

static uint64_t add_time(uint64_t base, long double elapsed)
{
    return elapsed >= (long double)(UINT64_MAX - base) ? UINT64_MAX : base + (uint64_t)elapsed;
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
    const bool use_audio = active_audio && active_audio->timed && active_audio->sample_rate;
    if (playback->state == SULFUR_VIDEO_BUFFERING) {
        size_t required = playback->config.preload_frames ? playback->config.preload_frames : 1;
        if (playback->count < required && !playback->ended_input && !use_audio) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status status = change_state(playback, SULFUR_VIDEO_PLAYING);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    uint64_t audio_frame = 0;
    if (use_audio) {
        sulfur_status status = sulfur_audio_clock_frame_at(active_audio, now_ns, &audio_frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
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
    playback->position = add_time(playback->anchor_position, elapsed * playback->speed);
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
        if (use_audio && playback->speed == 1.0 && desc->timestamp_ns >= playback->anchor_position) {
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
        if (playback->position >= end) {
            playback->position = end;
            return change_state(playback, SULFUR_VIDEO_ENDED);
        }
    } else if (!playback->count && !use_audio && playback->position >= playback->end_time) {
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
