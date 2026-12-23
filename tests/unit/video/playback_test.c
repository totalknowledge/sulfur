#include <sulfur/video_playback.h>

#include <assert.h>
#include <stdlib.h>

#define OK(expression) assert((expression) == SULFUR_STATUS_SUCCESS)

static sulfur_status seek(uint64_t time, void *user)
{
    *(uint64_t *)user = time;
    return SULFUR_STATUS_SUCCESS;
}

static void submit(sulfur_video_playback *playback, uint64_t time, uint64_t duration)
{
    sulfur_video_frame *frame;
    const sulfur_video_frame_description desc = {.width = 2, .height = 2, .format = SULFUR_VIDEO_I420,
        .timestamp_ns = time, .duration_ns = duration};
    OK(sulfur_video_frame_create(&desc, 6, &frame));
    OK(sulfur_video_playback_queue(playback, frame));
    sulfur_video_frame_release(frame);
}

static sulfur_event_flow state_changed(const void *payload, void *user)
{
    const sulfur_video_playback_event *event = payload;
    assert(event->id == 15);
    ++*(size_t *)user;
    return SULFUR_EVENT_CONTINUE;
}

int main(void)
{
    sulfur_event_context *events;
    const sulfur_event_configuration event_config = {.queue_capacity = 32, .dispatch_limit = 32};
    OK(sulfur_event_context_create(&event_config, &events));
    sulfur_event_subscription subscription;
    size_t notifications = 0;
    OK(sulfur_event_on(events, sulfur_video_playback_event_type(), 0, state_changed, &notifications, &subscription));
    uint64_t sought = UINT64_MAX;
    sulfur_video_playback *playback;
    const sulfur_video_playback_configuration config = {.queue_frames = 3, .preload_frames = 2, .duration_ns = 200000000,
        .default_frame_duration_ns = 40000000, .seek = seek, .user = &sought, .events = events, .event_id = 15};
    OK(sulfur_video_playback_create(&config, &playback));
    assert(sulfur_video_playback_get_state(playback) == SULFUR_VIDEO_STOPPED);
    assert(sulfur_video_playback_duration(playback) == 200000000);
    OK(sulfur_video_playback_play(playback, 1000000000));
    submit(playback, 0, 30000000);
    sulfur_video_frame *frame = NULL;
    OK(sulfur_video_playback_update(playback, 1000000000, NULL, &frame));
    assert(!frame && sulfur_video_playback_get_state(playback) == SULFUR_VIDEO_BUFFERING);
    submit(playback, 30000000, 50000000);
    submit(playback, 80000000, 40000000);
    OK(sulfur_video_playback_update(playback, 1050000000, NULL, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 0);
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_update(playback, 1060000000, NULL, &frame));
    assert(!frame);
    OK(sulfur_video_playback_update(playback, 1140000000, NULL, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 80000000);
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_update(playback, 1180000000, NULL, &frame));
    assert(!frame && sulfur_video_playback_get_state(playback) == SULFUR_VIDEO_BUFFERING);
    assert(sulfur_video_playback_position(playback) == 120000000);
    OK(sulfur_video_playback_pause(playback));
    submit(playback, 120000000, 40000000);
    OK(sulfur_video_playback_step(playback, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 120000000);
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_seek(playback, 0));
    assert(sought == 0);
    submit(playback, 0, 40000000);
    submit(playback, 40000000, 40000000);
    OK(sulfur_video_playback_loop(playback, true, 0, 80000000));
    OK(sulfur_video_playback_speed(playback, 2));
    OK(sulfur_video_playback_play(playback, 1200000000));
    OK(sulfur_video_playback_update(playback, 1200000000, NULL, &frame));
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_update(playback, 1245000000, NULL, &frame));
    assert(!frame && sought == 10000000);
    OK(sulfur_video_playback_stop(playback));
    assert(sought == 0);
    OK(sulfur_video_playback_loop(playback, false, 0, 0));
    OK(sulfur_video_playback_speed(playback, 1));
    submit(playback, 0, 40000000);
    submit(playback, 40000000, 160000000);
    sulfur_video_playback_end_input(playback);
    OK(sulfur_video_playback_play(playback, 2000000000));
    const sulfur_audio_clock clock = {.timed = true, .sample_rate = 48000, .monotonic_ns = 2000000000, .frame = 2000};
    OK(sulfur_video_playback_update(playback, 2000000000, &clock, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 0);
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_update(playback, 2050000000, &clock, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 40000000);
    sulfur_video_frame_release(frame);
    OK(sulfur_video_playback_update(playback, 2200000000, &clock, &frame));
    assert(!frame && sulfur_video_playback_get_state(playback) == SULFUR_VIDEO_ENDED);
    size_t dispatched;
    OK(sulfur_event_dispatch(events, 0, &dispatched));
    assert(dispatched == notifications && notifications >= 10);
    sulfur_video_playback_destroy(playback);
    OK(sulfur_event_off(events, subscription));
    sulfur_event_context_destroy(events);
    return EXIT_SUCCESS;
}
