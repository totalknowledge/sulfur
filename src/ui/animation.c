#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"
#include "graphics/graphics_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SULFUR_UI_ANIMATION_SPRING_HZ = 240,
};

typedef enum sulfur_ui_animation_run {
    SULFUR_UI_ANIMATION_IDLE,
    SULFUR_UI_ANIMATION_DELAY,
    SULFUR_UI_ANIMATION_PLAYING,
    SULFUR_UI_ANIMATION_PAUSED,
    SULFUR_UI_ANIMATION_HELD,
    SULFUR_UI_ANIMATION_LOOP_WAIT,
} sulfur_ui_animation_run;

struct sulfur_ui_animation_track {
    sulfur_ui_context *context;
    sulfur_ui_control *control;
    sulfur_pane *pane;
    sulfur_ui_animation_description desc;
    sulfur_ui_animation_keyframe *keys;
    size_t key_count;
    sulfur_ui_animation_run run;
    sulfur_ui_animation_run paused_from;
    double progress;
    double value;
    double direction;
    uint32_t completed_cycles;
    uint64_t delay_left_ns;
    uint64_t loop_wait_ns;
    uint32_t generation;
    bool live;
    bool started;
    sulfur_pane_lifetime watch;
};

typedef struct sulfur_ui_animation_member {
    sulfur_ui_animation_track *track;
    uint64_t stagger_ns;
} sulfur_ui_animation_member;

struct sulfur_ui_animation_group {
    sulfur_ui_context *context;
    sulfur_ui_animation_member *members;
    size_t count;
    size_t capacity;
    uint32_t generation;
    bool live;
};

static sulfur_ui_animation_pose identity_pose(void)
{
    return (sulfur_ui_animation_pose){
        .scale_x = 1.0, .scale_y = 1.0, .pivot_x = 0.5, .pivot_y = 0.5, .opacity = 1.0,
        .tint = {1.0f, 1.0f, 1.0f, 1.0f},
    };
}

sulfur_ui_animation_pose sulfur_ui_animation_pose_identity(void)
{
    return identity_pose();
}

static bool finite_pose_value(double value)
{
    return isfinite(value);
}

static double clamp01(double value)
{
    return fmax(0.0, fmin(1.0, value));
}

static double bounce_out(double t)
{
    if (t < 1.0 / 2.75) {
        return 7.5625 * t * t;
    }
    if (t < 2.0 / 2.75) {
        t -= 1.5 / 2.75;
        return 7.5625 * t * t + 0.75;
    }
    if (t < 2.5 / 2.75) {
        t -= 2.25 / 2.75;
        return 7.5625 * t * t + 0.9375;
    }
    t -= 2.625 / 2.75;
    return 7.5625 * t * t + 0.984375;
}

static double cubic_bezier_sample(double x1, double y1, double x2, double y2, double x)
{
    double t = x;
    for (int i = 0; i < 8; ++i) {
        double u = 1.0 - t;
        double bx = 3.0 * u * u * t * x1 + 3.0 * u * t * t * x2 + t * t * t;
        double dx = 3.0 * u * u * x1 + 6.0 * u * t * (x2 - x1) + 3.0 * t * t * (1.0 - x2);
        if (fabs(dx) < 1e-6) {
            break;
        }
        t = clamp01(t - (bx - x) / dx);
    }
    double u = 1.0 - t;
    return 3.0 * u * u * t * y1 + 3.0 * u * t * t * y2 + t * t * t;
}

static double spring_progress(double stiffness, double damping, double mass, double seconds)
{
    if (seconds <= 0.0) {
        return 0.0;
    }
    if (stiffness <= 0.0) {
        stiffness = 170.0;
    }
    if (damping < 0.0) {
        damping = 0.0;
    }
    if (mass <= 0.0) {
        mass = 1.0;
    }
    const double dt = 1.0 / (double)SULFUR_UI_ANIMATION_SPRING_HZ;
    double position = 0.0;
    double velocity = 0.0;
    double remaining = seconds;
    while (remaining > 0.0) {
        double step = remaining < dt ? remaining : dt;
        double accel = (-stiffness * (position - 1.0) - damping * velocity) / mass;
        velocity += accel * step;
        position += velocity * step;
        remaining -= step;
    }
    return position;
}

double sulfur_ui_animation_ease_value(sulfur_ui_animation_ease ease, double t,
    double x1, double y1, double x2, double y2, double stiffness, double damping, double mass,
    double duration_s)
{
    t = clamp01(t);
    switch (ease) {
    case SULFUR_UI_ANIMATION_STEP:
        return t < 1.0 ? 0.0 : 1.0;
    case SULFUR_UI_ANIMATION_QUAD_IN:
        return t * t;
    case SULFUR_UI_ANIMATION_QUAD_OUT:
        return 1.0 - (1.0 - t) * (1.0 - t);
    case SULFUR_UI_ANIMATION_QUAD_IN_OUT:
        return t < 0.5 ? 2.0 * t * t : 1.0 - 2.0 * (1.0 - t) * (1.0 - t);
    case SULFUR_UI_ANIMATION_CUBIC_IN:
        return t * t * t;
    case SULFUR_UI_ANIMATION_CUBIC_OUT: {
        double u = 1.0 - t;
        return 1.0 - u * u * u;
    }
    case SULFUR_UI_ANIMATION_CUBIC_IN_OUT:
        return t < 0.5 ? 4.0 * t * t * t : 1.0 - 4.0 * (1.0 - t) * (1.0 - t) * (1.0 - t);
    case SULFUR_UI_ANIMATION_OVERSHOOT: {
        const double s = 1.70158;
        double u = t - 1.0;
        return u * u * ((s + 1.0) * u + s) + 1.0;
    }
    case SULFUR_UI_ANIMATION_BOUNCE:
        return bounce_out(t);
    case SULFUR_UI_ANIMATION_ELASTIC:
        if (t == 0.0 || t == 1.0) {
            return t;
        }
        return pow(2.0, -10.0 * t) * sin((t - 0.075) * (2.0 * 3.141592653589793) / 0.3) + 1.0;
    case SULFUR_UI_ANIMATION_CUBIC_BEZIER:
        return cubic_bezier_sample(x1, y1, x2, y2, t);
    case SULFUR_UI_ANIMATION_SPRING:
        if (t <= 0.0) {
            return 0.0;
        }
        if (t >= 1.0) {
            return 1.0;
        }
        return spring_progress(stiffness, damping, mass, t * duration_s);
    case SULFUR_UI_ANIMATION_LINEAR:
    default:
        return t;
    }
}

static void notify_track(sulfur_ui_animation_track *track, sulfur_ui_animation_event event)
{
    if (track->desc.callback != NULL) {
        track->desc.callback(track, event, track->desc.callback_user);
    }
}

static double identity_property(sulfur_ui_animation_property property)
{
    switch (property) {
    case SULFUR_UI_ANIMATION_SCALE_X:
    case SULFUR_UI_ANIMATION_SCALE_Y:
    case SULFUR_UI_ANIMATION_OPACITY:
    case SULFUR_UI_ANIMATION_TINT_RED:
    case SULFUR_UI_ANIMATION_TINT_GREEN:
    case SULFUR_UI_ANIMATION_TINT_BLUE:
    case SULFUR_UI_ANIMATION_TINT_ALPHA:
        return 1.0;
    case SULFUR_UI_ANIMATION_PIVOT_X:
    case SULFUR_UI_ANIMATION_PIVOT_Y:
        return 0.5;
    default:
        return 0.0;
    }
}

static void blend_property(sulfur_ui_animation_pose *pose, sulfur_ui_animation_property property,
    sulfur_ui_animation_blend blend, double value)
{
    double current = identity_property(property);
    switch (property) {
    case SULFUR_UI_ANIMATION_OFFSET_X: current = pose->offset_x; break;
    case SULFUR_UI_ANIMATION_OFFSET_Y: current = pose->offset_y; break;
    case SULFUR_UI_ANIMATION_SCALE_X: current = pose->scale_x; break;
    case SULFUR_UI_ANIMATION_SCALE_Y: current = pose->scale_y; break;
    case SULFUR_UI_ANIMATION_ROTATION: current = pose->rotation; break;
    case SULFUR_UI_ANIMATION_PIVOT_X: current = pose->pivot_x; break;
    case SULFUR_UI_ANIMATION_PIVOT_Y: current = pose->pivot_y; break;
    case SULFUR_UI_ANIMATION_OPACITY: current = pose->opacity; break;
    case SULFUR_UI_ANIMATION_TINT_RED: current = pose->tint.red; break;
    case SULFUR_UI_ANIMATION_TINT_GREEN: current = pose->tint.green; break;
    case SULFUR_UI_ANIMATION_TINT_BLUE: current = pose->tint.blue; break;
    case SULFUR_UI_ANIMATION_TINT_ALPHA: current = pose->tint.alpha; break;
    case SULFUR_UI_ANIMATION_CLIP_LEFT: current = pose->clip.left; break;
    case SULFUR_UI_ANIMATION_CLIP_RIGHT: current = pose->clip.right; break;
    case SULFUR_UI_ANIMATION_CLIP_TOP: current = pose->clip.top; break;
    case SULFUR_UI_ANIMATION_CLIP_BOTTOM: current = pose->clip.bottom; break;
    default: break;
    }
    double next = value;
    if (blend == SULFUR_UI_ANIMATION_BLEND_ADD) {
        next = current + value;
    } else if (blend == SULFUR_UI_ANIMATION_BLEND_MULTIPLY) {
        next = current * value;
    }
    switch (property) {
    case SULFUR_UI_ANIMATION_OFFSET_X: pose->offset_x = next; break;
    case SULFUR_UI_ANIMATION_OFFSET_Y: pose->offset_y = next; break;
    case SULFUR_UI_ANIMATION_SCALE_X: pose->scale_x = next; break;
    case SULFUR_UI_ANIMATION_SCALE_Y: pose->scale_y = next; break;
    case SULFUR_UI_ANIMATION_ROTATION: pose->rotation = next; break;
    case SULFUR_UI_ANIMATION_PIVOT_X: pose->pivot_x = next; break;
    case SULFUR_UI_ANIMATION_PIVOT_Y: pose->pivot_y = next; break;
    case SULFUR_UI_ANIMATION_OPACITY: pose->opacity = next; break;
    case SULFUR_UI_ANIMATION_TINT_RED: pose->tint.red = (float)next; break;
    case SULFUR_UI_ANIMATION_TINT_GREEN: pose->tint.green = (float)next; break;
    case SULFUR_UI_ANIMATION_TINT_BLUE: pose->tint.blue = (float)next; break;
    case SULFUR_UI_ANIMATION_TINT_ALPHA: pose->tint.alpha = (float)next; break;
    case SULFUR_UI_ANIMATION_CLIP_LEFT: pose->clip.left = next; break;
    case SULFUR_UI_ANIMATION_CLIP_RIGHT: pose->clip.right = next; break;
    case SULFUR_UI_ANIMATION_CLIP_TOP: pose->clip.top = next; break;
    case SULFUR_UI_ANIMATION_CLIP_BOTTOM: pose->clip.bottom = next; break;
    default: break;
    }
}

static double sample_track(const sulfur_ui_animation_track *track, double progress)
{
    progress = clamp01(progress);
    if (track->key_count >= 2U) {
        size_t index = 0U;
        while (index + 1U < track->key_count && track->keys[index + 1U].time < progress) {
            ++index;
        }
        const sulfur_ui_animation_keyframe *a = &track->keys[index];
        const sulfur_ui_animation_keyframe *b = &track->keys[index + 1U < track->key_count ? index + 1U : index];
        double span = b->time - a->time;
        double local = span > 0.0 ? (progress - a->time) / span : 1.0;
        double duration_s = (double)track->desc.duration_ns / 1e9 * (span > 0.0 ? span : 1.0);
        double eased = sulfur_ui_animation_ease_value(a->ease, local, a->bezier_x1, a->bezier_y1,
            a->bezier_x2, a->bezier_y2, a->spring_stiffness, a->spring_damping, a->spring_mass, duration_s);
        return a->value + (b->value - a->value) * eased;
    }
    double duration_s = (double)track->desc.duration_ns / 1e9;
    double eased = sulfur_ui_animation_ease_value(track->desc.ease, progress, track->desc.bezier_x1,
        track->desc.bezier_y1, track->desc.bezier_x2, track->desc.bezier_y2, track->desc.spring_stiffness,
        track->desc.spring_damping, track->desc.spring_mass, duration_s);
    return track->desc.from + (track->desc.to - track->desc.from) * eased;
}

static bool track_contributes(const sulfur_ui_animation_track *track)
{
    return track->live && (track->run == SULFUR_UI_ANIMATION_PLAYING ||
        track->run == SULFUR_UI_ANIMATION_PAUSED || track->run == SULFUR_UI_ANIMATION_HELD ||
        track->run == SULFUR_UI_ANIMATION_LOOP_WAIT || track->run == SULFUR_UI_ANIMATION_DELAY);
}

static void evaluate_control(sulfur_ui_control *control)
{
    sulfur_ui_animation_pose pose = identity_pose();
    bool active = false;
    sulfur_ui_context *context = control->context;
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        sulfur_ui_animation_track *track = context->animation_tracks[i];
        if (track->control == control && track_contributes(track)) {
            blend_property(&pose, track->desc.property, track->desc.blend, track->value);
            active = true;
        } else if (track->control == control && track->live) {
            active = true;
        }
    }
    control->animation = pose;
    control->animation_active = active;
}

static sulfur_pane_visual pane_visual_from_pose(sulfur_ui_animation_pose pose, bool active)
{
    return (sulfur_pane_visual){
        .offset_x = pose.offset_x, .offset_y = pose.offset_y, .scale_x = pose.scale_x,
        .scale_y = pose.scale_y, .rotation = pose.rotation, .pivot_x = pose.pivot_x,
        .pivot_y = pose.pivot_y, .opacity = pose.opacity, .tint = pose.tint, .clip = pose.clip,
        .active = active,
    };
}

static sulfur_ui_animation_pose pose_from_pane(const sulfur_pane *pane)
{
    if (pane == NULL || !pane->visual.active) {
        return identity_pose();
    }
    return (sulfur_ui_animation_pose){
        .offset_x = pane->visual.offset_x, .offset_y = pane->visual.offset_y,
        .scale_x = pane->visual.scale_x, .scale_y = pane->visual.scale_y,
        .rotation = pane->visual.rotation, .pivot_x = pane->visual.pivot_x,
        .pivot_y = pane->visual.pivot_y, .opacity = pane->visual.opacity, .tint = pane->visual.tint,
        .clip = pane->visual.clip,
    };
}

static void evaluate_pane(sulfur_ui_context *context, sulfur_pane *pane)
{
    sulfur_ui_animation_pose pose = identity_pose();
    bool active = false;
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        sulfur_ui_animation_track *track = context->animation_tracks[i];
        if (track->pane == pane && track_contributes(track)) {
            blend_property(&pose, track->desc.property, track->desc.blend, track->value);
            active = true;
        } else if (track->pane == pane && track->live) {
            active = true;
        }
    }
    pane->visual = pane_visual_from_pose(pose, active);
}

static void unwatch_pane(sulfur_ui_animation_track *track);
static void evaluate_target(sulfur_ui_animation_track *track)
{
    if (track->control != NULL) {
        evaluate_control(track->control);
        sulfur_ui_control_redraw(track->control);
    } else if (track->pane != NULL) {
        evaluate_pane(track->context, track->pane);
        sulfur_ui_mark_dirty(track->context);
    }
}

static void redraw_descendants(sulfur_pane *pane)
{
    (void)sulfur_pane_invalidate(pane);
}

static bool track_live(const sulfur_ui_animation_track *track)
{
    return track != NULL && track->live && track->context != NULL;
}

static bool group_live(const sulfur_ui_animation_group *group)
{
    return group != NULL && group->live && group->context != NULL;
}

static uint32_t repeat_limit(const sulfur_ui_animation_track *track)
{
    if (track->desc.playback == SULFUR_UI_ANIMATION_ONCE ||
        track->desc.playback == SULFUR_UI_ANIMATION_ONCE_RESET) {
        return 1U;
    }
    return track->desc.repeat_count;
}

static void finish_track(sulfur_ui_animation_track *track)
{
    if (track->desc.playback == SULFUR_UI_ANIMATION_ONCE_RESET) {
        track->progress = 0.0;
        track->value = identity_property(track->desc.property);
        track->run = SULFUR_UI_ANIMATION_IDLE;
    } else {
        track->progress = track->direction < 0.0 ? 0.0 : 1.0;
        track->value = sample_track(track, track->progress);
        track->run = SULFUR_UI_ANIMATION_HELD;
    }
    notify_track(track, SULFUR_UI_ANIMATION_FINISHED);
    evaluate_target(track);
    if (track->desc.auto_remove) {
        sulfur_ui_control *control = track->control;
        sulfur_pane *pane = track->pane;
        sulfur_ui_context *context = track->context;
        unwatch_pane(track);
        track->live = false;
        ++track->generation;
        track->control = NULL;
        track->pane = NULL;
        if (control != NULL) {
            evaluate_control(control);
            sulfur_ui_control_redraw(control);
        } else if (pane != NULL) {
            evaluate_pane(context, pane);
        }
    }
}

static void wrap_cycle(sulfur_ui_animation_track *track)
{
    ++track->completed_cycles;
    uint32_t limit = repeat_limit(track);
    if (limit != 0U && track->completed_cycles >= limit) {
        finish_track(track);
        return;
    }
    if (track->desc.playback == SULFUR_UI_ANIMATION_PING_PONG) {
        track->direction = -track->direction;
        notify_track(track, SULFUR_UI_ANIMATION_REVERSED);
    } else {
        track->progress = track->direction < 0.0 ? 1.0 : 0.0;
        notify_track(track, SULFUR_UI_ANIMATION_LOOPED);
    }
    if (track->desc.loop_delay_ns != 0U) {
        track->run = SULFUR_UI_ANIMATION_LOOP_WAIT;
        track->loop_wait_ns = track->desc.loop_delay_ns;
    }
}

static void apply_progress(sulfur_ui_animation_track *track)
{
    track->value = sample_track(track, track->progress);
    evaluate_target(track);
}

static void start_timer(sulfur_ui_context *context);

static sulfur_status ensure_track_capacity(sulfur_ui_context *context)
{
    if (context->animation_track_count < context->animation_track_capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t capacity = context->animation_track_capacity == 0U ? 8U : context->animation_track_capacity * 2U;
    sulfur_ui_animation_track **grown = realloc(context->animation_tracks, capacity * sizeof(*grown));
    if (grown == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    context->animation_tracks = grown;
    context->animation_track_capacity = capacity;
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_ease(sulfur_ui_animation_ease ease)
{
    return ease >= SULFUR_UI_ANIMATION_LINEAR && ease <= SULFUR_UI_ANIMATION_SPRING;
}

static sulfur_status copy_desc(sulfur_ui_animation_track *track, const sulfur_ui_animation_description *desc)
{
    if (desc->property < 0 || desc->property >= SULFUR_UI_ANIMATION_PROPERTY_COUNT ||
        desc->blend < SULFUR_UI_ANIMATION_BLEND_REPLACE || desc->blend > SULFUR_UI_ANIMATION_BLEND_MULTIPLY ||
        desc->playback < SULFUR_UI_ANIMATION_ONCE || desc->playback > SULFUR_UI_ANIMATION_PING_PONG ||
        !valid_ease(desc->ease) || !finite_pose_value(desc->from) || !finite_pose_value(desc->to) ||
        !isfinite(desc->speed)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->desc = *desc;
    if (track->desc.speed == 0.0) {
        track->desc.speed = 1.0;
    }
    if (desc->keyframe_count != 0U) {
        if (desc->keyframes == NULL || desc->keyframe_count < 2U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        track->keys = calloc(desc->keyframe_count, sizeof(*track->keys));
        if (track->keys == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(track->keys, desc->keyframes, desc->keyframe_count * sizeof(*track->keys));
        track->key_count = desc->keyframe_count;
        for (size_t i = 0U; i < track->key_count; ++i) {
            if (!finite_pose_value(track->keys[i].time) || !finite_pose_value(track->keys[i].value) ||
                track->keys[i].time < 0.0 || track->keys[i].time > 1.0 ||
                (i > 0U && track->keys[i].time < track->keys[i - 1U].time) ||
                !valid_ease(track->keys[i].ease)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        track->desc.keyframes = track->keys;
    }
    track->desc.speed = desc->speed == 0.0 ? 1.0 : desc->speed;
    if (track->desc.ease == SULFUR_UI_ANIMATION_CUBIC_BEZIER && track->desc.bezier_x1 == 0.0 &&
        track->desc.bezier_y1 == 0.0 && track->desc.bezier_x2 == 0.0 && track->desc.bezier_y2 == 0.0) {
        track->desc.bezier_x2 = 1.0;
        track->desc.bezier_y2 = 1.0;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void pane_destroyed(void *user)
{
    sulfur_ui_animation_track *track = user;
    if (track->pane != NULL) {
        track->pane = NULL;
        track->live = false;
        ++track->generation;
    }
}

static sulfur_status create_track(sulfur_ui_context *context, sulfur_ui_control *control, sulfur_pane *pane,
    const sulfur_ui_animation_description *desc, sulfur_ui_animation_track **out)
{
    if (context == NULL || desc == NULL || out == NULL || (control == NULL) == (pane == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control != NULL && control->context != context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ensure_track_capacity(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_animation_track *track = calloc(1U, sizeof(*track));
    if (track == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    track->context = context;
    track->control = control;
    track->pane = pane;
    track->live = true;
    track->generation = 1U;
    track->direction = 1.0;
    status = copy_desc(track, desc);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(track->keys);
        free(track);
        return status;
    }
    track->value = sample_track(track, 0.0);
    if (pane != NULL) {
        track->watch.destroyed = pane_destroyed;
        track->watch.user = track;
        track->watch.next = pane->lifetime;
        pane->lifetime = &track->watch;
    }
    context->animation_tracks[context->animation_track_count++] = track;
    *out = track;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_create_control(sulfur_ui_context *context,
    sulfur_ui_control *control, const sulfur_ui_animation_description *desc, sulfur_ui_animation_track **track)
{
    return create_track(context, control, NULL, desc, track);
}

sulfur_status sulfur_ui_animation_track_create_pane(sulfur_ui_context *context,
    sulfur_pane *pane, const sulfur_ui_animation_description *desc, sulfur_ui_animation_track **track)
{
    return create_track(context, NULL, pane, desc, track);
}

static sulfur_status play_track(sulfur_ui_animation_track *track, bool reversed)
{
    if (!track_live(track) || (track->control == NULL && track->pane == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->direction = reversed ? -1.0 : 1.0;
    track->progress = reversed ? 1.0 : 0.0;
    track->completed_cycles = 0U;
    track->started = false;
    track->delay_left_ns = track->desc.delay_ns;
    track->run = track->desc.delay_ns != 0U ? SULFUR_UI_ANIMATION_DELAY : SULFUR_UI_ANIMATION_PLAYING;
    if (track->desc.duration_ns == 0U && track->run == SULFUR_UI_ANIMATION_PLAYING) {
        track->progress = reversed ? 0.0 : 1.0;
        apply_progress(track);
        notify_track(track, SULFUR_UI_ANIMATION_STARTED);
        finish_track(track);
        return SULFUR_STATUS_SUCCESS;
    }
    apply_progress(track);
    if (track->run == SULFUR_UI_ANIMATION_PLAYING) {
        track->started = true;
        notify_track(track, SULFUR_UI_ANIMATION_STARTED);
    }
    start_timer(track->context);
    sulfur_ui_notify_dirty(track->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_play(sulfur_ui_animation_track *track)
{
    return play_track(track, false);
}

sulfur_status sulfur_ui_animation_track_play_reversed(sulfur_ui_animation_track *track)
{
    return play_track(track, true);
}

sulfur_status sulfur_ui_animation_track_pause(sulfur_ui_animation_track *track)
{
    if (!track_live(track)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (track->run == SULFUR_UI_ANIMATION_PLAYING || track->run == SULFUR_UI_ANIMATION_DELAY ||
        track->run == SULFUR_UI_ANIMATION_LOOP_WAIT) {
        track->paused_from = track->run;
        track->run = SULFUR_UI_ANIMATION_PAUSED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_resume(sulfur_ui_animation_track *track)
{
    if (!track_live(track)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (track->run == SULFUR_UI_ANIMATION_PAUSED) {
        track->run = track->paused_from;
        start_timer(track->context);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_stop(sulfur_ui_animation_track *track)
{
    if (!track_live(track)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->run = SULFUR_UI_ANIMATION_HELD;
    notify_track(track, SULFUR_UI_ANIMATION_STOPPED);
    evaluate_target(track);
    sulfur_ui_notify_dirty(track->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_reset(sulfur_ui_animation_track *track)
{
    if (!track_live(track)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->run = SULFUR_UI_ANIMATION_IDLE;
    track->progress = 0.0;
    track->value = identity_property(track->desc.property);
    evaluate_target(track);
    sulfur_ui_notify_dirty(track->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_track_seek(sulfur_ui_animation_track *track, double normalized)
{
    if (!track_live(track) || !isfinite(normalized)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->progress = clamp01(normalized);
    if (track->run == SULFUR_UI_ANIMATION_IDLE || track->run == SULFUR_UI_ANIMATION_DELAY) {
        track->run = SULFUR_UI_ANIMATION_PAUSED;
        track->paused_from = SULFUR_UI_ANIMATION_PLAYING;
    }
    apply_progress(track);
    sulfur_ui_notify_dirty(track->context);
    return SULFUR_STATUS_SUCCESS;
}

static void unwatch_pane(sulfur_ui_animation_track *track)
{
    if (track->pane == NULL) {
        return;
    }
    sulfur_pane_lifetime **link = &track->pane->lifetime;
    while (*link != NULL) {
        if (*link == &track->watch) {
            *link = track->watch.next;
            break;
        }
        link = &(*link)->next;
    }
}

sulfur_status sulfur_ui_animation_track_destroy(sulfur_ui_animation_track *track)
{
    if (track == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!track->live) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_control *control = track->control;
    sulfur_pane *pane = track->pane;
    sulfur_ui_context *context = track->context;
    unwatch_pane(track);
    track->live = false;
    ++track->generation;
    track->control = NULL;
    track->pane = NULL;
    track->run = SULFUR_UI_ANIMATION_IDLE;
    if (control != NULL) {
        evaluate_control(control);
        sulfur_ui_control_redraw(control);
    } else if (pane != NULL) {
        evaluate_pane(context, pane);
    }
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_animation_track_is_live(const sulfur_ui_animation_track *track)
{
    return track_live(track) && (track->control != NULL || track->pane != NULL);
}

sulfur_status sulfur_ui_animation_group_create(sulfur_ui_context *context, sulfur_ui_animation_group **group)
{
    if (context == NULL || group == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_animation_group *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->live = true;
    created->generation = 1U;
    if (context->animation_group_count == context->animation_group_capacity) {
        size_t capacity = context->animation_group_capacity == 0U ? 4U : context->animation_group_capacity * 2U;
        sulfur_ui_animation_group **grown = realloc(context->animation_groups, capacity * sizeof(*grown));
        if (grown == NULL) {
            free(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        context->animation_groups = grown;
        context->animation_group_capacity = capacity;
    }
    context->animation_groups[context->animation_group_count++] = created;
    *group = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_group_add(sulfur_ui_animation_group *group,
    sulfur_ui_animation_track *track, uint64_t stagger_ns)
{
    if (!group_live(group) || !track_live(track) || track->context != group->context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (group->count == group->capacity) {
        size_t capacity = group->capacity == 0U ? 4U : group->capacity * 2U;
        sulfur_ui_animation_member *grown = realloc(group->members, capacity * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        group->members = grown;
        group->capacity = capacity;
    }
    group->members[group->count++] = (sulfur_ui_animation_member){.track = track, .stagger_ns = stagger_ns};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status group_each(sulfur_ui_animation_group *group,
    sulfur_status (*fn)(sulfur_ui_animation_track *track), bool play, bool reversed)
{
    if (!group_live(group)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < group->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_animation_track *track = group->members[i].track;
        if (!track_live(track)) {
            continue;
        }
        if (play) {
            uint64_t saved = track->desc.delay_ns;
            track->desc.delay_ns += group->members[i].stagger_ns;
            status = play_track(track, reversed);
            track->desc.delay_ns = saved;
        } else {
            status = fn(track);
        }
    }
    return status;
}

sulfur_status sulfur_ui_animation_group_play(sulfur_ui_animation_group *group)
{
    return group_each(group, NULL, true, false);
}

sulfur_status sulfur_ui_animation_group_play_reversed(sulfur_ui_animation_group *group)
{
    return group_each(group, NULL, true, true);
}

sulfur_status sulfur_ui_animation_group_pause(sulfur_ui_animation_group *group)
{
    return group_each(group, sulfur_ui_animation_track_pause, false, false);
}

sulfur_status sulfur_ui_animation_group_resume(sulfur_ui_animation_group *group)
{
    return group_each(group, sulfur_ui_animation_track_resume, false, false);
}

sulfur_status sulfur_ui_animation_group_stop(sulfur_ui_animation_group *group)
{
    return group_each(group, sulfur_ui_animation_track_stop, false, false);
}

sulfur_status sulfur_ui_animation_group_reset(sulfur_ui_animation_group *group)
{
    return group_each(group, sulfur_ui_animation_track_reset, false, false);
}

sulfur_status sulfur_ui_animation_group_seek(sulfur_ui_animation_group *group, double normalized)
{
    if (!group_live(group) || !isfinite(normalized)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < group->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (track_live(group->members[i].track)) {
            status = sulfur_ui_animation_track_seek(group->members[i].track, normalized);
        }
    }
    return status;
}

sulfur_status sulfur_ui_animation_group_destroy(sulfur_ui_animation_group *group)
{
    if (group == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!group->live) {
        return SULFUR_STATUS_SUCCESS;
    }
    group->live = false;
    ++group->generation;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_animation_group_is_live(const sulfur_ui_animation_group *group)
{
    return group_live(group);
}

sulfur_status sulfur_ui_animation_set_time_scale(sulfur_ui_context *context, double scale)
{
    if (context == NULL || !isfinite(scale) || scale < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->animation_time_scale = scale;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_animation_get_time_scale(const sulfur_ui_context *context, double *scale)
{
    if (context == NULL || scale == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *scale = context->animation_time_scale;
    return SULFUR_STATUS_SUCCESS;
}

static bool any_running(const sulfur_ui_context *context)
{
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        sulfur_ui_animation_run run = context->animation_tracks[i]->run;
        if (context->animation_tracks[i]->live &&
            (run == SULFUR_UI_ANIMATION_PLAYING || run == SULFUR_UI_ANIMATION_DELAY ||
             run == SULFUR_UI_ANIMATION_LOOP_WAIT)) {
            return true;
        }
    }
    return false;
}

static void animation_tick(void *user)
{
    sulfur_ui_context *context = user;
    uint64_t now = context->config.loop != NULL ? sulfur_event_loop_now_nanoseconds(context->config.loop)
        : sulfur_ui_monotonic_ns();
    uint64_t delta = context->animation_last_ns != 0U && now > context->animation_last_ns
        ? now - context->animation_last_ns : 16000000U;
    context->animation_last_ns = now;
    (void)sulfur_ui_animation_advance(context, delta);
}

static void start_timer(sulfur_ui_context *context)
{
    if (context->config.loop == NULL || context->animation_timer != 0U || !context->animations_enabled) {
        return;
    }
    context->animation_last_ns = sulfur_event_loop_now_nanoseconds(context->config.loop);
    (void)sulfur_event_loop_every(context->config.loop, 16000000U, animation_tick, context,
        &context->animation_timer);
}

static void stop_timer_if_idle(sulfur_ui_context *context)
{
    if (context->animation_timer != 0U && !any_running(context) && context->config.loop != NULL) {
        (void)sulfur_event_loop_cancel_timer(context->config.loop, context->animation_timer);
        context->animation_timer = 0U;
    }
}

sulfur_status sulfur_ui_animation_advance(sulfur_ui_context *context, uint64_t delta_ns)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!context->animations_enabled) {
        return SULFUR_STATUS_SUCCESS;
    }
    ++context->operation_depth;
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        sulfur_ui_animation_track *track = context->animation_tracks[i];
        if (!track->live || (track->control == NULL && track->pane == NULL)) {
            continue;
        }
        double scale = track->desc.ignore_global_time_scale ? 1.0 : context->animation_time_scale;
        uint64_t scaled = (uint64_t)((double)delta_ns * fabs(track->desc.speed) * scale);
        if (track->run == SULFUR_UI_ANIMATION_DELAY) {
            if (scaled < track->delay_left_ns) {
                track->delay_left_ns -= scaled;
                continue;
            }
            scaled -= track->delay_left_ns;
            track->delay_left_ns = 0U;
            track->run = SULFUR_UI_ANIMATION_PLAYING;
            if (!track->started) {
                track->started = true;
                notify_track(track, SULFUR_UI_ANIMATION_STARTED);
            }
        }
        if (track->run == SULFUR_UI_ANIMATION_LOOP_WAIT) {
            if (scaled < track->loop_wait_ns) {
                track->loop_wait_ns -= scaled;
                continue;
            }
            scaled -= track->loop_wait_ns;
            track->loop_wait_ns = 0U;
            track->run = SULFUR_UI_ANIMATION_PLAYING;
        }
        if (track->run != SULFUR_UI_ANIMATION_PLAYING) {
            continue;
        }
        if (track->desc.duration_ns == 0U) {
            finish_track(track);
            continue;
        }
        while (track->run == SULFUR_UI_ANIMATION_PLAYING && scaled > 0U) {
            double remain = track->direction > 0.0 ? 1.0 - track->progress : track->progress;
            uint64_t to_end = (uint64_t)ceil(remain * (double)track->desc.duration_ns);
            if (to_end == 0U) {
                wrap_cycle(track);
                continue;
            }
            if (scaled < to_end) {
                track->progress += track->direction * ((double)scaled / (double)track->desc.duration_ns);
                apply_progress(track);
                break;
            }
            scaled -= to_end;
            track->progress = track->direction > 0.0 ? 1.0 : 0.0;
            apply_progress(track);
            wrap_cycle(track);
            if (track->run == SULFUR_UI_ANIMATION_LOOP_WAIT) {
                if (scaled < track->loop_wait_ns) {
                    track->loop_wait_ns -= scaled;
                    scaled = 0U;
                    break;
                }
                scaled -= track->loop_wait_ns;
                track->loop_wait_ns = 0U;
                track->run = SULFUR_UI_ANIMATION_PLAYING;
            }
        }
        if (track->pane != NULL) {
            redraw_descendants(track->pane);
        }
    }
    stop_timer_if_idle(context);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_animation_control_destroyed(sulfur_ui_control *control)
{
    sulfur_ui_context *context = control->context;
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        sulfur_ui_animation_track *track = context->animation_tracks[i];
        if (track->control == control) {
            track->control = NULL;
            track->live = false;
            ++track->generation;
            track->run = SULFUR_UI_ANIMATION_IDLE;
        }
    }
}

void sulfur_ui_animation_context_destroy(sulfur_ui_context *context)
{
    if (context->animation_timer != 0U && context->config.loop != NULL) {
        (void)sulfur_event_loop_cancel_timer(context->config.loop, context->animation_timer);
        context->animation_timer = 0U;
    }
    for (size_t i = 0U; i < context->animation_track_count; ++i) {
        unwatch_pane(context->animation_tracks[i]);
        free(context->animation_tracks[i]->keys);
        free(context->animation_tracks[i]);
    }
    free(context->animation_tracks);
    for (size_t i = 0U; i < context->animation_group_count; ++i) {
        free(context->animation_groups[i]->members);
        free(context->animation_groups[i]);
    }
    free(context->animation_groups);
}

sulfur_status sulfur_ui_control_get_animation_pose(const sulfur_ui_control *control,
    sulfur_ui_animation_pose *pose)
{
    if (control == NULL || pose == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pose = control->animation_active ? control->animation : identity_pose();
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_pane_get_animation_pose(const sulfur_pane *pane, sulfur_ui_animation_pose *pose)
{
    if (pane == NULL || pose == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pose = pose_from_pane(pane);
    return SULFUR_STATUS_SUCCESS;
}

static void compose_pose(sulfur_ui_animation_pose *out, sulfur_ui_animation_pose local)
{
    out->offset_x += local.offset_x;
    out->offset_y += local.offset_y;
    out->scale_x *= local.scale_x;
    out->scale_y *= local.scale_y;
    out->rotation += local.rotation;
    out->opacity *= local.opacity;
    out->tint.red *= local.tint.red;
    out->tint.green *= local.tint.green;
    out->tint.blue *= local.tint.blue;
    out->tint.alpha *= local.tint.alpha;
    out->clip.left += local.clip.left;
    out->clip.right += local.clip.right;
    out->clip.top += local.clip.top;
    out->clip.bottom += local.clip.bottom;
    out->pivot_x = local.pivot_x;
    out->pivot_y = local.pivot_y;
}

void sulfur_ui_animation_accumulate_pane(const sulfur_pane *pane, sulfur_ui_animation_pose *pose)
{
    *pose = identity_pose();
    const sulfur_pane *chain[64];
    size_t count = 0U;
    for (const sulfur_pane *cursor = pane; cursor != NULL && count < 64U; cursor = cursor->parent) {
        chain[count++] = cursor;
    }
    while (count > 0U) {
        compose_pose(pose, pose_from_pane(chain[--count]));
    }
}

void sulfur_ui_animation_accumulate_control(const sulfur_ui_control *control, sulfur_ui_animation_pose *pose)
{
    sulfur_ui_animation_accumulate_pane(control->layout_parent, pose);
    compose_pose(pose, control->animation_active ? control->animation : identity_pose());
}

sulfur_status sulfur_ui_control_get_accumulated_animation_pose(const sulfur_ui_control *control,
    sulfur_ui_animation_pose *pose)
{
    if (control == NULL || pose == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_animation_accumulate_control(control, pose);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_mat4f pose_matrix(sulfur_ui_animation_pose pose, sulfur_ui_rect bounds)
{
    double px = bounds.x + pose.pivot_x * bounds.width;
    double py = bounds.y + pose.pivot_y * bounds.height;
    sulfur_mat4f matrix = sulfur_transform_translation_f32((sulfur_vec3f){(float)(px + pose.offset_x),
        (float)(py + pose.offset_y), 0.0f});
    if (pose.rotation != 0.0) {
        sulfur_mat4f rotation;
        (void)sulfur_transform_rotate_axis_f32((sulfur_vec3f){0.0f, 0.0f, 1.0f}, (float)pose.rotation, &rotation);
        matrix = sulfur_transform_compose_f32(matrix, rotation);
    }
    matrix = sulfur_transform_compose_f32(matrix,
        sulfur_transform_scale_f32((sulfur_vec3f){(float)pose.scale_x, (float)pose.scale_y, 1.0f}));
    return sulfur_transform_compose_f32(matrix,
        sulfur_transform_translation_f32((sulfur_vec3f){(float)-px, (float)-py, 0.0f}));
}

bool sulfur_ui_animation_pose_is_identity(sulfur_ui_animation_pose pose)
{
    return pose.offset_x == 0.0 && pose.offset_y == 0.0 && pose.scale_x == 1.0 && pose.scale_y == 1.0 &&
        pose.rotation == 0.0 && pose.opacity == 1.0 && pose.tint.red == 1.0f && pose.tint.green == 1.0f &&
        pose.tint.blue == 1.0f && pose.tint.alpha == 1.0f && pose.clip.left == 0.0 && pose.clip.right == 0.0 &&
        pose.clip.top == 0.0 && pose.clip.bottom == 0.0;
}

static sulfur_ui_rect pane_pose_bounds(const sulfur_pane *pane)
{
    return (sulfur_ui_rect){
        pane->layout_outer.x, pane->layout_outer.y, pane->layout_outer.width, pane->layout_outer.height,
    };
}

static sulfur_mat4f control_transform(const sulfur_ui_control *control)
{
    sulfur_mat4f matrix = sulfur_mat4f_identity();
    const sulfur_pane *chain[64];
    size_t count = 0U;
    for (const sulfur_pane *cursor = control->layout_parent; cursor != NULL && count < 64U;
         cursor = cursor->parent) {
        chain[count++] = cursor;
    }
    while (count > 0U) {
        const sulfur_pane *pane = chain[--count];
        sulfur_ui_animation_pose pose = pose_from_pane(pane);
        if (!sulfur_ui_animation_pose_is_identity(pose)) {
            matrix = sulfur_transform_compose_f32(matrix, pose_matrix(pose, pane_pose_bounds(pane)));
        }
    }
    sulfur_ui_animation_pose local = control->animation_active ? control->animation : identity_pose();
    if (!sulfur_ui_animation_pose_is_identity(local)) {
        matrix = sulfur_transform_compose_f32(matrix, pose_matrix(local, control->bounds));
    }
    return matrix;
}

sulfur_status sulfur_ui_animation_unmap_point(const sulfur_ui_control *control, double x, double y,
    double *local_x, double *local_y)
{
    sulfur_mat4f matrix = control_transform(control);
    sulfur_mat4f identity = sulfur_mat4f_identity();
    bool same = true;
    for (size_t i = 0U; i < 16U; ++i) {
        if (matrix.m[i] != identity.m[i]) {
            same = false;
            break;
        }
    }
    if (same) {
        *local_x = x;
        *local_y = y;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat4f inverse;
    sulfur_status status = sulfur_transform_inverse_f32(matrix, &inverse);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_vec3f mapped = {0};
    status = sulfur_transform_point_f32(inverse, (sulfur_vec3f){(float)x, (float)y, 0.0f}, &mapped);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *local_x = mapped.x;
    *local_y = mapped.y;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status begin_draw_matrix(sulfur_graphics_target *target, sulfur_mat4f transform,
    sulfur_ui_animation_pose pose, sulfur_ui_rect bounds, sulfur_ui_animation_draw_state *state)
{
    memset(state, 0, sizeof(*state));
    if (target == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_graphics_get_mapping(target, &state->mapping);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_get_clip_mapped(target, &state->clip[0], &state->clip[1], &state->clip[2],
        &state->clip[3]);
    if (status != SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_clip(target, &state->clip[0], &state->clip[1], &state->clip[2],
            &state->clip[3]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_graphics_get_modulation(target, state->modulate);
    status = sulfur_graphics_push_state(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    state->pushed = true;
    sulfur_mat4f mapped = sulfur_transform_compose_f32(state->mapping, transform);
    status = sulfur_graphics_set_mapping(target, mapped);
    if (status == SULFUR_STATUS_SUCCESS) {
        double left = bounds.x + pose.clip.left;
        double top = bounds.y + pose.clip.top;
        double width = fmax(0.0, bounds.width - pose.clip.left - pose.clip.right);
        double height = fmax(0.0, bounds.height - pose.clip.top - pose.clip.bottom);
        if (mapped.m[1] == 0.0f && mapped.m[4] == 0.0f) {
            float cx, cy, cw, ch;
            if (sulfur_graphics_get_clip_mapped(target, &cx, &cy, &cw, &ch) == SULFUR_STATUS_SUCCESS) {
                double l = fmax(cx, left), t = fmax(cy, top);
                double r = fmin(cx + cw, left + width), b = fmin(cy + ch, top + height);
                status = sulfur_graphics_set_clip_mapped(target, (float)l, (float)t,
                    (float)fmax(0.0, r - l), (float)fmax(0.0, b - t));
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_set_modulation(target,
            state->modulate[0] * pose.tint.red, state->modulate[1] * pose.tint.green,
            state->modulate[2] * pose.tint.blue, state->modulate[3] * (float)pose.opacity * pose.tint.alpha);
    }
    return status;
}

sulfur_status sulfur_ui_animation_begin_draw(sulfur_graphics_target *target, sulfur_ui_animation_pose pose,
    sulfur_ui_rect bounds, sulfur_ui_animation_draw_state *state)
{
    if (sulfur_ui_animation_pose_is_identity(pose) || target == NULL) {
        memset(state, 0, sizeof(*state));
        return SULFUR_STATUS_SUCCESS;
    }
    return begin_draw_matrix(target, pose_matrix(pose, bounds), pose, bounds, state);
}

sulfur_status sulfur_ui_animation_begin_control_draw(sulfur_graphics_target *target,
    const sulfur_ui_control *control, sulfur_ui_animation_draw_state *state)
{
    sulfur_ui_animation_pose pose;
    sulfur_ui_animation_accumulate_control(control, &pose);
    sulfur_mat4f transform = control_transform(control);
    sulfur_mat4f identity = sulfur_mat4f_identity();
    bool moved = false;
    for (size_t i = 0U; i < 16U; ++i) {
        if (transform.m[i] != identity.m[i]) {
            moved = true;
            break;
        }
    }
    if ((!moved && sulfur_ui_animation_pose_is_identity(pose)) || target == NULL) {
        memset(state, 0, sizeof(*state));
        return SULFUR_STATUS_SUCCESS;
    }
    return begin_draw_matrix(target, transform, pose, control->bounds, state);
}

sulfur_status sulfur_ui_animation_end_draw(sulfur_graphics_target *target, sulfur_ui_animation_draw_state *state)
{
    if (!state->pushed) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_set_modulation(target, state->modulate[0], state->modulate[1], state->modulate[2],
        state->modulate[3]);
    return sulfur_graphics_pop_state(target);
}
