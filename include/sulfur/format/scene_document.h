#ifndef SULFUR_FORMAT_SCENE_DOCUMENT_H
#define SULFUR_FORMAT_SCENE_DOCUMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/animation.h>
#include <sulfur/format/model.h>
#include <sulfur/physics.h>
#include <sulfur/format/x3d_static_scene.h>

#ifdef __cplusplus
extern "C" {
#endif


#define SULFUR_SCENE_DOCUMENT_NONE UINT32_MAX

typedef struct sulfur_scene_document sulfur_scene_document;
typedef struct sulfur_scene_document_runtime sulfur_scene_document_runtime;
typedef struct sulfur_scene_document_load sulfur_scene_document_load;
typedef void (*sulfur_scene_document_load_notify_function)(void *user);

typedef enum sulfur_scene_document_format {
    SULFUR_SCENE_DOCUMENT_AUTO,
    SULFUR_SCENE_DOCUMENT_X3D,
    SULFUR_SCENE_DOCUMENT_GLTF,
    SULFUR_SCENE_DOCUMENT_GLB,
    SULFUR_SCENE_DOCUMENT_OBJ,
    SULFUR_SCENE_DOCUMENT_FBX,
} sulfur_scene_document_format;

typedef enum sulfur_scene_document_diagnostic_kind {
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_NONE,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_IDENTIFICATION,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_STRUCTURE,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_CONVERSION,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SCRIPT,
    SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RUNTIME,
} sulfur_scene_document_diagnostic_kind;

typedef struct sulfur_scene_document_diagnostic {
    sulfur_scene_document_format format;
    sulfur_scene_document_diagnostic_kind kind;
    sulfur_status status;
    size_t line, column;
    char source[512];
    char subject[80];
    char reason[256];
    bool recovered;
} sulfur_scene_document_diagnostic;

typedef struct sulfur_scene_document_configuration {
    sulfur_scene_document_format format;
    sulfur_asset_resolver resolver;
    bool (*cancelled)(void *user);
    void *cancel_user;
    bool retain_scripts;
    const sulfur_x3d_configuration *x3d;
    const sulfur_model_configuration *model;
} sulfur_scene_document_configuration;

typedef struct sulfur_scene_document_information {
    sulfur_scene_document_format format;
    const char *source;
    const char *title;
    uint32_t viewpoint_count;
    uint32_t initial_viewpoint;
    uint32_t animation_count;
    size_t diagnostic_count, omitted_diagnostic_count;
    bool interactive;
} sulfur_scene_document_information;

typedef struct sulfur_scene_document_physics_collection {
    const char *name;
    sulfur_vec3d gravity;
    int axes[3];
    double meters_per_unit, kilograms_per_unit;
    uint32_t solver_iterations;
} sulfur_scene_document_physics_collection;

typedef struct sulfur_scene_document_physics_visitor {
    sulfur_status (*collection)(void *user, const sulfur_scene_document_physics_collection *collection);
    sulfur_status (*body)(void *user, const char *name, const sulfur_physics_body_description *body);
    void *user;
} sulfur_scene_document_physics_visitor;

typedef enum sulfur_scene_document_pointer_phase {
    SULFUR_SCENE_DOCUMENT_POINTER_MOVE,
    SULFUR_SCENE_DOCUMENT_POINTER_PRESS,
    SULFUR_SCENE_DOCUMENT_POINTER_RELEASE,
    SULFUR_SCENE_DOCUMENT_POINTER_LEAVE,
} sulfur_scene_document_pointer_phase;

typedef struct sulfur_scene_document_runtime_configuration {
    double start_time;
    uint32_t animation;
    sulfur_animation_playback playback;
    const char *script_worker_path;
    const sulfur_execution_policy *script_policy;
    sulfur_event_loop *event_loop;
    void (*print)(double timestamp, const char *message, void *user);
    void *print_user;
    sulfur_audio_renderer *audio_renderer;
    uint32_t audio_sample_rate;
    uint64_t script_request_timeout_ns;
} sulfur_scene_document_runtime_configuration;

typedef struct sulfur_scene_document_runtime_state {
    double evaluation_deadline;
    double load_deadline;
    bool has_scripts;
    bool has_audio;
} sulfur_scene_document_runtime_state;

typedef struct sulfur_scene_document_script_permissions {
    bool (*allow_script)(const char *document_origin, const char *resource_origin, void *user);
    void *user;
} sulfur_scene_document_script_permissions;

void sulfur_scene_document_configuration_default(sulfur_scene_document_configuration *config);
void sulfur_scene_document_runtime_configuration_default(sulfur_scene_document_runtime_configuration *config);

sulfur_status sulfur_scene_document_identify(const void *data, size_t size, const char *source,
    sulfur_scene_document_format *format);
const char *sulfur_scene_document_format_name(sulfur_scene_document_format format);

sulfur_status sulfur_scene_load(const char *location, sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_scene_document_configuration *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_location(const char *location, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_file(const char *path, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document);

sulfur_status sulfur_scene_document_get_information(const sulfur_scene_document *document, sulfur_scene_document_information *info);
sulfur_status sulfur_scene_document_get_diagnostic(const sulfur_scene_document *document, size_t index,
    sulfur_scene_document_diagnostic *diagnostic);
const sulfur_scene_asset *sulfur_scene_document_get_scene(const sulfur_scene_document *document);

sulfur_status sulfur_scene_document_visit_physics(const sulfur_scene_document *document,
    const sulfur_scene_document_physics_visitor *visitor, sulfur_scene_document_diagnostic *diagnostic);

sulfur_status sulfur_scene_document_instance_create(const sulfur_scene_document *document,
    sulfur_scene_instance **instance);

sulfur_status sulfur_scene_document_runtime_create(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_configuration *config,
    sulfur_scene_document_runtime **runtime);
sulfur_status sulfur_scene_document_runtime_create_with_script_permissions(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_configuration *config,
    const sulfur_scene_document_script_permissions *permissions, sulfur_scene_document_runtime **runtime);
sulfur_status sulfur_scene_document_runtime_step(sulfur_scene_document_runtime *runtime, double time, float aspect);
sulfur_status sulfur_scene_document_runtime_evaluate_instance(void *runtime, sulfur_scene_instance *instance, double time);
sulfur_status sulfur_scene_document_runtime_get_state(const sulfur_scene_document_runtime *runtime,
    double sample_period, sulfur_scene_document_runtime_state *state);
sulfur_status sulfur_scene_document_runtime_set_audio(sulfur_scene_document_runtime *runtime,
    sulfur_audio_renderer *renderer, uint32_t sample_rate);
sulfur_status sulfur_scene_document_runtime_play_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback);
sulfur_status sulfur_scene_document_runtime_set_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback, float weight);
sulfur_status sulfur_scene_document_runtime_get_animation(const sulfur_scene_document_runtime *runtime,
    uint32_t animation, sulfur_animation_playback *playback, float *weight);
sulfur_status sulfur_scene_document_runtime_stop_animation(sulfur_scene_document_runtime *runtime, uint32_t animation);

sulfur_status sulfur_scene_document_runtime_select_viewpoint(sulfur_scene_document_runtime *runtime,
    uint32_t viewpoint, float aspect, double time);

/*
 * Captures the runtime into a versioned sulfur_scene_state: the runtime clock, animation
 * playback, timing, weights and paused state, time sensors, the Scene instance state
 * (fields changed at run time, switches, visibility, bindables and the active viewpoint)
 * and the format adapter's own runtime state, including explicitly serializable script
 * fields. Restoring requires a runtime created from the same document; it neither
 * restarts animations, replays consumed events nor runs script initialization, and the
 * next step continues from the restored clock. Unsupported state is listed in the state.
 */
sulfur_status sulfur_scene_document_runtime_capture_state(const sulfur_scene_document_runtime *runtime,
    sulfur_scene_state *state);
sulfur_status sulfur_scene_document_runtime_restore_state(sulfur_scene_document_runtime *runtime,
    const sulfur_scene_state *state);

sulfur_status sulfur_scene_document_runtime_pointer(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_viewport viewport, sulfur_vec2d position, sulfur_scene_document_pointer_phase phase, bool *captured);
sulfur_status sulfur_scene_document_runtime_key(sulfur_scene_document_runtime *runtime, double time,
    const sulfur_input_event *event, bool *consumed);
sulfur_status sulfur_scene_document_runtime_cancel_input(sulfur_scene_document_runtime *runtime, double time);
sulfur_status sulfur_scene_document_runtime_input(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_viewport viewport, const sulfur_input_event *event, bool *consumed, bool *capture);

sulfur_status sulfur_scene_document_runtime_take_load(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_document_load **load);
sulfur_status sulfur_scene_document_load_run(sulfur_scene_document_load *load);
sulfur_status sulfur_scene_document_load_submit(sulfur_scene_document_load *load);
sulfur_status sulfur_scene_document_load_submit_notify(sulfur_scene_document_load *load,
    sulfur_scene_document_load_notify_function notify, void *user);
bool sulfur_scene_document_load_poll(sulfur_scene_document_load *load, sulfur_status *status);
sulfur_status sulfur_scene_document_load_join(sulfur_scene_document_load *load, sulfur_status *status);
void sulfur_scene_document_load_cancel(sulfur_scene_document_load *load);
sulfur_status sulfur_scene_document_runtime_complete_load(sulfur_scene_document_runtime *runtime,
    sulfur_scene_document_load *load, double time);
void sulfur_scene_document_load_destroy(sulfur_scene_document_load *load);

size_t sulfur_scene_document_runtime_diagnostic_count(const sulfur_scene_document_runtime *runtime,
    uint64_t *revision);
sulfur_status sulfur_scene_document_runtime_get_diagnostic(const sulfur_scene_document_runtime *runtime,
    size_t index, sulfur_scene_document_diagnostic *diagnostic);
void sulfur_scene_document_runtime_destroy(sulfur_scene_document_runtime *runtime);
void sulfur_scene_document_destroy(sulfur_scene_document *document);

const sulfur_x3d *sulfur_scene_document_get_x3d(const sulfur_scene_document *document);
const sulfur_model *sulfur_scene_document_get_model(const sulfur_scene_document *document);
sulfur_x3d_runtime *sulfur_scene_document_runtime_get_x3d(sulfur_scene_document_runtime *runtime);

#ifdef __cplusplus
}
#endif

#endif
