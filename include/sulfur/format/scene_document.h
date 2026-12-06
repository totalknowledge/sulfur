#ifndef SULFUR_FORMAT_SCENE_DOCUMENT_H
#define SULFUR_FORMAT_SCENE_DOCUMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/animation.h>
#include <sulfur/format/model.h>
#include <sulfur/format/x3d_static_scene.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Format-independent scene documents. Sulfur identifies the format, selects its loader and runtime
 * behavior, and produces a shared Scene asset. Format-specific APIs stay available through the
 * accessors at the end of this header but are never required for ordinary scene consumption. */

#define SULFUR_SCENE_DOCUMENT_NONE UINT32_MAX

typedef struct sulfur_scene_document sulfur_scene_document;
typedef struct sulfur_scene_document_runtime sulfur_scene_document_runtime;
typedef struct sulfur_scene_document_load sulfur_scene_document_load;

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

/* A failure or a recovered problem. source is the effective location of the document or resource
 * concerned, or empty. subject names the element, node or property, or is empty. */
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

typedef struct sulfur_scene_document_config {
    /* AUTO identifies the document from its content and then its source name. */
    sulfur_scene_document_format format;
    /* Resolves every dependent resource of every format, including composed documents. */
    sulfur_asset_resolver resolver;
    bool (*cancelled)(void *user);
    void *cancel_user;
    /* Retains document scripts so a runtime may enable them. Scripts never run unless a runtime
     * is configured with a script worker. */
    bool retain_scripts;
    /* Optional format-specific settings. Their resolver and cancellation fields are replaced by
     * the fields above when those are set. NULL selects the format's defaults. */
    const sulfur_x3d_config *x3d;
    const sulfur_model_config *model;
} sulfur_scene_document_config;

typedef struct sulfur_scene_document_info {
    sulfur_scene_document_format format;
    /* Borrowed from the document. title is NULL when the document authors none. */
    const char *source;
    const char *title;
    uint32_t viewpoint_count;
    /* A viewpoint index, or SULFUR_SCENE_DOCUMENT_NONE. */
    uint32_t initial_viewpoint;
    uint32_t animation_count;
    /* Recovered problems retained by the document, readable with
     * sulfur_scene_document_get_diagnostic, and the count of any that were not retained. */
    size_t diagnostic_count, omitted_diagnostic_count;
    /* True when the document authors behavior that a runtime executes: routes, time sensors or
     * animations. */
    bool interactive;
} sulfur_scene_document_info;

typedef enum sulfur_scene_document_pointer_phase {
    SULFUR_SCENE_DOCUMENT_POINTER_MOVE,
    SULFUR_SCENE_DOCUMENT_POINTER_PRESS,
    SULFUR_SCENE_DOCUMENT_POINTER_RELEASE,
    SULFUR_SCENE_DOCUMENT_POINTER_LEAVE,
} sulfur_scene_document_pointer_phase;

typedef struct sulfur_scene_document_runtime_config {
    /* Clock time at which the runtime starts, in the clock later passed to step and input. Animation
     * playback advances from it and sound uses it as its time origin. */
    double start_time;
    /* An animation index to play from start_time, or SULFUR_SCENE_DOCUMENT_NONE. */
    uint32_t animation;
    sulfur_animation_playback playback;
    /* Scripts run only when the document retained them and a worker path is given. */
    const char *script_worker_path;
    const sulfur_execution_policy *script_policy;
    sulfur_event_loop *event_loop;
    void (*print)(double timestamp, const char *message, void *user);
    void *print_user;
    /* Sound renders through this renderer when it is set. */
    sulfur_audio_renderer *audio_renderer;
    uint32_t audio_sample_rate;
} sulfur_scene_document_runtime_config;

typedef struct sulfur_scene_document_script_permissions {
    bool (*allow_script)(const char *document_origin, const char *resource_origin, void *user);
    void *user;
} sulfur_scene_document_script_permissions;

void sulfur_scene_document_config_default(sulfur_scene_document_config *config);
void sulfur_scene_document_runtime_config_default(sulfur_scene_document_runtime_config *config);

/* Identifies the format from the leading bytes, then from the source name's suffix. Unrecognized
 * data writes AUTO and returns SULFUR_STATUS_UNSUPPORTED. */
sulfur_status sulfur_scene_document_identify(const void *data, size_t size, const char *source,
    sulfur_scene_document_format *format);
const char *sulfur_scene_document_format_name(sulfur_scene_document_format format);

/* source names the document for relative resolution and diagnostics, and may be NULL. Memory
 * loads perform no filesystem or network access except through the configured resolver. File
 * loads resolve dependencies relative to the file unless a resolver is configured. */
sulfur_status sulfur_scene_load(const char *location, sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_scene_document_config *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_location(const char *location, const sulfur_scene_document_config *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document);
sulfur_status sulfur_scene_document_load_file(const char *path, const sulfur_scene_document_config *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document);

sulfur_status sulfur_scene_document_get_info(const sulfur_scene_document *document, sulfur_scene_document_info *info);
sulfur_status sulfur_scene_document_get_diagnostic(const sulfur_scene_document *document, size_t index,
    sulfur_scene_document_diagnostic *diagnostic);
/* Borrowed. The document must outlive every instance, runtime and renderer created from it. */
const sulfur_scene_asset *sulfur_scene_document_get_scene(const sulfur_scene_document *document);

/* Creates an instance of the document's scene with its initial bindings and evaluates it. The
 * caller owns the instance and destroys it with sulfur_scene_instance_destroy. */
sulfur_status sulfur_scene_document_instance_create(const sulfur_scene_document *document,
    sulfur_scene_instance **instance);

/* A runtime executes the document's behavior on one borrowed instance: authored routes, sensors,
 * interpolators, scripts and sound, or animation playback. Destroy it before the instance. */
sulfur_status sulfur_scene_document_runtime_create(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_config *config,
    sulfur_scene_document_runtime **runtime);
sulfur_status sulfur_scene_document_runtime_create_with_script_permissions(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_config *config,
    const sulfur_scene_document_script_permissions *permissions, sulfur_scene_document_runtime **runtime);
/* Advances behavior to time and evaluates the instance. Time never decreases. */
sulfur_status sulfur_scene_document_runtime_step(sulfur_scene_document_runtime *runtime, double time, float aspect);
sulfur_status sulfur_scene_document_runtime_play_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback);
sulfur_status sulfur_scene_document_runtime_set_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback, float weight);
sulfur_status sulfur_scene_document_runtime_get_animation(const sulfur_scene_document_runtime *runtime,
    uint32_t animation, sulfur_animation_playback *playback, float *weight);
sulfur_status sulfur_scene_document_runtime_stop_animation(sulfur_scene_document_runtime *runtime, uint32_t animation);

sulfur_status sulfur_scene_document_runtime_select_viewpoint(sulfur_scene_document_runtime *runtime,
    uint32_t viewpoint, float aspect, double time);

/* Publishes input from the host's viewport and input events. captured and consumed report
 * whether the document used the input, so the host may otherwise apply its own navigation. */
sulfur_status sulfur_scene_document_runtime_pointer(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_viewport viewport, sulfur_vec2d position, sulfur_scene_document_pointer_phase phase, bool *captured);
sulfur_status sulfur_scene_document_runtime_key(sulfur_scene_document_runtime *runtime, double time,
    const sulfur_input_event *event, bool *consumed);
sulfur_status sulfur_scene_document_runtime_cancel_input(sulfur_scene_document_runtime *runtime, double time);

/* Deferred loads requested by behavior. Take a due load on the runtime thread, run it on any
 * thread with the document's resolver, then complete it on the runtime thread. A taken load
 * is destroyed after completion or when it is abandoned. */
sulfur_status sulfur_scene_document_runtime_take_load(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_document_load **load);
sulfur_status sulfur_scene_document_load_run(sulfur_scene_document_load *load);
void sulfur_scene_document_load_cancel(sulfur_scene_document_load *load);
sulfur_status sulfur_scene_document_runtime_complete_load(sulfur_scene_document_runtime *runtime,
    sulfur_scene_document_load *load, double time);
void sulfur_scene_document_load_destroy(sulfur_scene_document_load *load);

/* revision changes whenever the retained runtime diagnostics change. */
size_t sulfur_scene_document_runtime_diagnostic_count(const sulfur_scene_document_runtime *runtime,
    uint64_t *revision);
sulfur_status sulfur_scene_document_runtime_get_diagnostic(const sulfur_scene_document_runtime *runtime,
    size_t index, sulfur_scene_document_diagnostic *diagnostic);
void sulfur_scene_document_runtime_destroy(sulfur_scene_document_runtime *runtime);
void sulfur_scene_document_destroy(sulfur_scene_document *document);

/* Format-specific access for specialized consumers. Each returns NULL for other formats. The
 * objects are borrowed from the document or runtime. */
const sulfur_x3d *sulfur_scene_document_get_x3d(const sulfur_scene_document *document);
const sulfur_model *sulfur_scene_document_get_model(const sulfur_scene_document *document);
sulfur_x3d_runtime *sulfur_scene_document_runtime_get_x3d(sulfur_scene_document_runtime *runtime);

#ifdef __cplusplus
}
#endif

#endif
