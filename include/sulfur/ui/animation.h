#ifndef SULFUR_UI_ANIMATION_H
#define SULFUR_UI_ANIMATION_H

#include <sulfur/ui/control.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_animation_track sulfur_ui_animation_track;
typedef struct sulfur_ui_animation_group sulfur_ui_animation_group;

typedef enum sulfur_ui_animation_property {
    SULFUR_UI_ANIMATION_OFFSET_X,
    SULFUR_UI_ANIMATION_OFFSET_Y,
    SULFUR_UI_ANIMATION_SCALE_X,
    SULFUR_UI_ANIMATION_SCALE_Y,
    SULFUR_UI_ANIMATION_ROTATION,
    SULFUR_UI_ANIMATION_PIVOT_X,
    SULFUR_UI_ANIMATION_PIVOT_Y,
    SULFUR_UI_ANIMATION_OPACITY,
    SULFUR_UI_ANIMATION_TINT_RED,
    SULFUR_UI_ANIMATION_TINT_GREEN,
    SULFUR_UI_ANIMATION_TINT_BLUE,
    SULFUR_UI_ANIMATION_TINT_ALPHA,
    SULFUR_UI_ANIMATION_CLIP_LEFT,
    SULFUR_UI_ANIMATION_CLIP_RIGHT,
    SULFUR_UI_ANIMATION_CLIP_TOP,
    SULFUR_UI_ANIMATION_CLIP_BOTTOM,
    SULFUR_UI_ANIMATION_PROPERTY_COUNT,
} sulfur_ui_animation_property;

typedef enum sulfur_ui_animation_blend {
    SULFUR_UI_ANIMATION_BLEND_REPLACE,
    SULFUR_UI_ANIMATION_BLEND_ADD,
    SULFUR_UI_ANIMATION_BLEND_MULTIPLY,
} sulfur_ui_animation_blend;

typedef enum sulfur_ui_animation_ease {
    SULFUR_UI_ANIMATION_LINEAR,
    SULFUR_UI_ANIMATION_STEP,
    SULFUR_UI_ANIMATION_QUAD_IN,
    SULFUR_UI_ANIMATION_QUAD_OUT,
    SULFUR_UI_ANIMATION_QUAD_IN_OUT,
    SULFUR_UI_ANIMATION_CUBIC_IN,
    SULFUR_UI_ANIMATION_CUBIC_OUT,
    SULFUR_UI_ANIMATION_CUBIC_IN_OUT,
    SULFUR_UI_ANIMATION_OVERSHOOT,
    SULFUR_UI_ANIMATION_BOUNCE,
    SULFUR_UI_ANIMATION_ELASTIC,
    SULFUR_UI_ANIMATION_CUBIC_BEZIER,
    SULFUR_UI_ANIMATION_SPRING,
} sulfur_ui_animation_ease;

typedef enum sulfur_ui_animation_playback {
    SULFUR_UI_ANIMATION_ONCE,
    SULFUR_UI_ANIMATION_ONCE_RESET,
    SULFUR_UI_ANIMATION_LOOP,
    SULFUR_UI_ANIMATION_PING_PONG,
} sulfur_ui_animation_playback;

typedef enum sulfur_ui_animation_event {
    SULFUR_UI_ANIMATION_STARTED,
    SULFUR_UI_ANIMATION_LOOPED,
    SULFUR_UI_ANIMATION_REVERSED,
    SULFUR_UI_ANIMATION_FINISHED,
    SULFUR_UI_ANIMATION_STOPPED,
} sulfur_ui_animation_event;

typedef void (*sulfur_ui_animation_callback)(sulfur_ui_animation_track *track,
    sulfur_ui_animation_event event, void *user);

typedef struct sulfur_ui_animation_keyframe {
    double time;
    double value;
    sulfur_ui_animation_ease ease;
    double bezier_x1;
    double bezier_y1;
    double bezier_x2;
    double bezier_y2;
    double spring_stiffness;
    double spring_damping;
    double spring_mass;
} sulfur_ui_animation_keyframe;

typedef struct sulfur_ui_animation_description {
    sulfur_ui_animation_property property;
    sulfur_ui_animation_blend blend;
    sulfur_ui_animation_playback playback;
    sulfur_ui_animation_ease ease;
    double from;
    double to;
    const sulfur_ui_animation_keyframe *keyframes;
    size_t keyframe_count;
    uint64_t duration_ns;
    uint64_t delay_ns;
    uint64_t loop_delay_ns;
    double speed;
    uint32_t repeat_count;
    bool ignore_global_time_scale;
    bool auto_remove;
    double bezier_x1;
    double bezier_y1;
    double bezier_x2;
    double bezier_y2;
    double spring_stiffness;
    double spring_damping;
    double spring_mass;
    sulfur_ui_animation_callback callback;
    void *callback_user;
} sulfur_ui_animation_description;

typedef struct sulfur_ui_animation_pose {
    double offset_x;
    double offset_y;
    double scale_x;
    double scale_y;
    double rotation;
    double pivot_x;
    double pivot_y;
    double opacity;
    sulfur_graphics_color tint;
    sulfur_ui_insets clip;
} sulfur_ui_animation_pose;

sulfur_ui_animation_pose sulfur_ui_animation_pose_identity(void);

sulfur_status sulfur_ui_animation_track_create_control(sulfur_ui_context *context,
    sulfur_ui_control *control, const sulfur_ui_animation_description *desc,
    sulfur_ui_animation_track **track);
sulfur_status sulfur_ui_animation_track_create_pane(sulfur_ui_context *context,
    sulfur_pane *pane, const sulfur_ui_animation_description *desc,
    sulfur_ui_animation_track **track);
sulfur_status sulfur_ui_animation_track_play(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_play_reversed(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_pause(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_resume(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_stop(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_reset(sulfur_ui_animation_track *track);
sulfur_status sulfur_ui_animation_track_seek(sulfur_ui_animation_track *track, double normalized);
sulfur_status sulfur_ui_animation_track_destroy(sulfur_ui_animation_track *track);
bool sulfur_ui_animation_track_is_live(const sulfur_ui_animation_track *track);

sulfur_status sulfur_ui_animation_group_create(sulfur_ui_context *context,
    sulfur_ui_animation_group **group);
sulfur_status sulfur_ui_animation_group_add(sulfur_ui_animation_group *group,
    sulfur_ui_animation_track *track, uint64_t stagger_nanoseconds);
sulfur_status sulfur_ui_animation_group_play(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_play_reversed(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_pause(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_resume(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_stop(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_reset(sulfur_ui_animation_group *group);
sulfur_status sulfur_ui_animation_group_seek(sulfur_ui_animation_group *group, double normalized);
sulfur_status sulfur_ui_animation_group_destroy(sulfur_ui_animation_group *group);
bool sulfur_ui_animation_group_is_live(const sulfur_ui_animation_group *group);

sulfur_status sulfur_ui_animation_set_time_scale(sulfur_ui_context *context, double scale);
sulfur_status sulfur_ui_animation_get_time_scale(const sulfur_ui_context *context, double *scale);
sulfur_status sulfur_ui_animation_advance(sulfur_ui_context *context, uint64_t delta_nanoseconds);

sulfur_status sulfur_ui_control_get_animation_pose(const sulfur_ui_control *control,
    sulfur_ui_animation_pose *pose);
sulfur_status sulfur_ui_pane_get_animation_pose(const sulfur_pane *pane,
    sulfur_ui_animation_pose *pose);
sulfur_status sulfur_ui_control_get_accumulated_animation_pose(const sulfur_ui_control *control,
    sulfur_ui_animation_pose *pose);

#ifdef __cplusplus
}
#endif

#endif
