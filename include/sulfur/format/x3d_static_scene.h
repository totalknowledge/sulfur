#ifndef SULFUR_FORMAT_X3D_STATIC_SCENE_H
#define SULFUR_FORMAT_X3D_STATIC_SCENE_H

#include <sulfur/execution_policy.h>

#include <sulfur/audio.h>
#include <sulfur/format/x3d.h>
#include <sulfur/event.h>
#include <sulfur/input.h>
#include <sulfur/format/image.h>
#include <sulfur/mesh.h>
#include <sulfur/scene.h>
#include <sulfur/text.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_x3d sulfur_x3d;

typedef struct sulfur_x3d_limits {
    size_t max_bytes;
    uint32_t max_elements;
    uint32_t max_depth;
    uint32_t max_occurrences;
} sulfur_x3d_limits;

typedef struct sulfur_x3d_diagnostic {
    size_t line, column;
    char reason[192];
} sulfur_x3d_diagnostic;

typedef struct sulfur_x3d_scene_information {
    const char *title;
    sulfur_vec3f background;
    uint32_t viewpoint_count, authored_viewpoint_count;
    size_t unsupported_count;
    sulfur_x3d_document_diagnostic first_unsupported;
    size_t mapping_fallback_count;
    sulfur_x3d_document_diagnostic first_mapping_fallback;
    uint32_t initial_viewpoint, document_count;
    size_t inline_failure_count;
    sulfur_x3d_document_diagnostic first_inline_failure;
    const sulfur_x3d_document_diagnostic *diagnostics;
    size_t diagnostic_count, dropped_diagnostic_count;
} sulfur_x3d_scene_information;

typedef struct sulfur_x3d_binding {
    uint32_t source_node, definition, mesh, appearance, material;
    uint32_t coord, normal, color, texcoord;
    bool has_bounds;
    sulfur_vec3f bounds_center, bounds_size;
    uint32_t back_material;
    sulfur_scene_material_coverage coverage;
    uint32_t texture, image, texture_transform;
    uint32_t font_style;
    uint32_t light, fog_coord;
} sulfur_x3d_binding;

typedef struct sulfur_x3d_material_texture {
    const char *field;
    const char *mapping;
    uint32_t texture_node;
} sulfur_x3d_material_texture;

typedef struct sulfur_x3d_interpolator_information {
    const char *node_type, *def, *input_field, *output_field, *normal_field;
    sulfur_x3d_field_type input_type, output_type, normal_type;
    uint32_t document, source_node, key_count;
    sulfur_vec2d lower, upper;
} sulfur_x3d_interpolator_information;

typedef struct sulfur_x3d_interpolator_values {
    const double *keys, *values, *velocities;
    uint32_t key_count, value_count, velocity_count;
    bool closed, normalize_velocity;
} sulfur_x3d_interpolator_values;

typedef struct sulfur_x3d_interpolator_result {
    const float *values;
    uint32_t count, key_count;
    unsigned components;
    sulfur_x3d_field_type type;
    sulfur_vec2f fraction;
    sulfur_vec3f normal;
    double timestamp;
    bool has_event, has_normal;
} sulfur_x3d_interpolator_result;

uint32_t sulfur_x3d_interpolator_count(const sulfur_x3d *model);
const sulfur_x3d_interpolator_information *sulfur_x3d_get_interpolator(const sulfur_x3d *model, uint32_t index);
sulfur_status sulfur_x3d_find_interpolator(const sulfur_x3d *model, uint32_t document, uint32_t source_node,
    uint32_t *index);
sulfur_status sulfur_x3d_interpolator_sample(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_vec2f fraction, double timestamp);
sulfur_status sulfur_x3d_interpolator_get_result(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_x3d_interpolator_result *result);
sulfur_status sulfur_x3d_interpolator_replace(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_x3d_interpolator_values *values);

sulfur_status sulfur_x3d_interpolator_replace_nurbs(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_nurbs_surface *description);

typedef struct sulfur_x3d_runtime sulfur_x3d_runtime;

typedef enum sulfur_x3d_route_status {
    SULFUR_X3D_ROUTE_ACTIVE,
    SULFUR_X3D_ROUTE_DUPLICATE,
    SULFUR_X3D_ROUTE_INVALID,
    SULFUR_X3D_ROUTE_UNSUPPORTED,
    SULFUR_X3D_ROUTE_PENDING,
} sulfur_x3d_route_status;

typedef struct sulfur_x3d_route_information {
    const char *from_node, *from_field, *to_node, *to_field;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_field_type type;
    sulfur_x3d_route_status status;
    uint32_t document, scope, source_node;
} sulfur_x3d_route_information;

typedef struct sulfur_x3d_route_trace {
    uint64_t deliveries;
    double timestamp, value[4];
    size_t component_count;
    sulfur_status result;
    char text[128];
} sulfur_x3d_route_trace;

typedef struct sulfur_x3d_node_ref {
    uint32_t scope, source_node;
} sulfur_x3d_node_ref;

typedef enum sulfur_x3d_name_status {
    SULFUR_X3D_NAME_RESOLVED,
    SULFUR_X3D_NAME_PENDING,
    SULFUR_X3D_NAME_INVALID,
} sulfur_x3d_name_status;

typedef struct sulfur_x3d_name_information {
    const char *name, *node_name, *inline_name;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_node_ref target;
    uint32_t scope, source_node;
    sulfur_x3d_name_status status;
} sulfur_x3d_name_information;

uint32_t sulfur_x3d_runtime_name_count(const sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_get_name(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_name_information *info);
const sulfur_x3d_route_information *sulfur_x3d_runtime_route(const sulfur_x3d_runtime *runtime,uint32_t index);

sulfur_status sulfur_x3d_runtime_send_nodes(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const sulfur_x3d_node_ref *nodes,size_t count);
sulfur_status sulfur_x3d_runtime_send_strings(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const char *const *strings,size_t count);
typedef struct sulfur_x3d_inline_job sulfur_x3d_inline_job;

typedef struct sulfur_x3d_inline_information {
    sulfur_x3d_node_ref node;
    bool load, loaded, pending;
    sulfur_status status;
    const sulfur_x3d_document_diagnostic *diagnostic;
    bool loading;
} sulfur_x3d_inline_information;

uint32_t sulfur_x3d_runtime_inline_count(const sulfur_x3d_runtime *runtime);
typedef struct sulfur_x3d_motion_information {
    const char *name, *description;
    uint32_t frame, frame_count, start_frame, end_frame;
    int32_t frame_increment, loa;
    double frame_duration, elapsed_time;
    bool enabled, running, loop;
} sulfur_x3d_motion_information;

uint32_t sulfur_x3d_runtime_motion_count(const sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_get_motion(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_motion_information *info);
double sulfur_x3d_runtime_motion_deadline(const sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_get_inline(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_inline_information *info);
double sulfur_x3d_runtime_inline_deadline(const sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_take_inline(sulfur_x3d_runtime *runtime,double time,sulfur_x3d_inline_job **job);
sulfur_status sulfur_x3d_inline_job_load(sulfur_x3d_inline_job *job,const sulfur_x3d_configuration *config);
void sulfur_x3d_inline_job_cancel(sulfur_x3d_inline_job *job);
bool sulfur_x3d_inline_job_cancelled(const sulfur_x3d_inline_job *job);
bool sulfur_x3d_inline_job_is_script(const sulfur_x3d_inline_job *job);
bool sulfur_x3d_inline_job_is_image(const sulfur_x3d_inline_job *job);
sulfur_status sulfur_x3d_runtime_complete_inline(sulfur_x3d_runtime *runtime,sulfur_x3d_inline_job *job,double time);
void sulfur_x3d_inline_job_destroy(sulfur_x3d_inline_job *job);
typedef enum sulfur_x3d_pointer_phase {
    SULFUR_X3D_POINTER_MOVE, SULFUR_X3D_POINTER_PRESS, SULFUR_X3D_POINTER_RELEASE, SULFUR_X3D_POINTER_LEAVE,
} sulfur_x3d_pointer_phase;

typedef enum sulfur_x3d_key_action {
    SULFUR_X3D_KEY_CHARACTER = 0, SULFUR_X3D_KEY_F1 = 1, SULFUR_X3D_KEY_F12 = 12,
    SULFUR_X3D_KEY_HOME, SULFUR_X3D_KEY_END, SULFUR_X3D_KEY_PAGE_UP, SULFUR_X3D_KEY_PAGE_DOWN,
    SULFUR_X3D_KEY_UP, SULFUR_X3D_KEY_DOWN, SULFUR_X3D_KEY_LEFT, SULFUR_X3D_KEY_RIGHT,
    SULFUR_X3D_KEY_BACKSPACE, SULFUR_X3D_KEY_ENTER, SULFUR_X3D_KEY_ESCAPE,
} sulfur_x3d_key_action;

typedef struct sulfur_x3d_sensor_information {
    const char *node_type, *field;
    uint32_t scope, source_node, occurrence;
    sulfur_x3d_field_type type;
    uint64_t outputs;
    double timestamp, value[4];
    size_t components;
    bool enabled, active, over;
    char description[160], text[128];
} sulfur_x3d_sensor_information;

typedef struct sulfur_x3d_sensor_output {
    const char *field;
    uint32_t sensor;
    sulfur_x3d_field_type type;
    double timestamp, value[4];
    size_t components;
    char text[128];
} sulfur_x3d_sensor_output;

const sulfur_x3d_sensor_output *sulfur_x3d_runtime_sensor_output(const sulfur_x3d_runtime *runtime, uint32_t newest_offset);
bool sulfur_x3d_runtime_has_pointer_sensors(const sulfur_x3d_runtime *runtime);
uint32_t sulfur_x3d_runtime_sensor_count(const sulfur_x3d_runtime *runtime);
const sulfur_x3d_sensor_information *sulfur_x3d_runtime_sensor(const sulfur_x3d_runtime *runtime, uint32_t index);
bool sulfur_x3d_runtime_has_text_sensor(const sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_pointer(sulfur_x3d_runtime *runtime, double time, sulfur_scene_viewport viewport,
    sulfur_vec2d position, sulfur_x3d_pointer_phase phase, bool *captured);
sulfur_status sulfur_x3d_runtime_key_input(sulfur_x3d_runtime *runtime, double time, const sulfur_input_event *event,
    sulfur_x3d_key_action action, bool *consumed);
sulfur_status sulfur_x3d_runtime_cancel_input(sulfur_x3d_runtime *runtime, double time);
sulfur_status sulfur_x3d_runtime_collision(sulfur_x3d_runtime *runtime, double time, uint32_t hit);
uint32_t sulfur_x3d_route_count(const sulfur_x3d *model);
const sulfur_x3d_route_information *sulfur_x3d_get_route(const sulfur_x3d *model, uint32_t index);
sulfur_status sulfur_x3d_runtime_create(const sulfur_x3d *model, sulfur_scene_instance *instance,
    sulfur_x3d_runtime **runtime);
typedef struct sulfur_x3d_script_resource {
    sulfur_x3d_node_ref script;
    uint64_t identity;
    const void *data;
    size_t size;
} sulfur_x3d_script_resource;

typedef bool (*sulfur_x3d_script_permission_function)(const char *document_origin, const char *resource_origin, void *user);

typedef struct sulfur_x3d_script_configuration {
    const char *worker_path;
    const sulfur_execution_policy *policy;
    uint64_t request_timeout_ns;
    bool allow_hierarchy, allow_routes;
    const sulfur_x3d_script_resource *resources;
    size_t resource_count;
    void (*print)(double timestamp, const char *message, void *user);
    void *print_user;
    sulfur_event_loop *event_loop;
} sulfur_x3d_script_configuration;
typedef struct sulfur_x3d_script_stats {
    size_t declared, initializing, initialized, running, failed, unavailable, loading;
} sulfur_x3d_script_stats;
typedef struct sulfur_x3d_anchor_activation {
    sulfur_x3d_node_ref anchor;
    const char *description, *source;
    const char *const *urls;
    size_t url_count;
    const char *const *parameters;
    size_t parameter_count;
    double timestamp;
} sulfur_x3d_anchor_activation;

bool sulfur_x3d_runtime_take_anchor(sulfur_x3d_runtime *runtime, sulfur_x3d_anchor_activation *activation);

typedef sulfur_status (*sulfur_x3d_audio_capture_function)(void *user, const char *device_id,
    sulfur_audio_stream **stream);

typedef sulfur_status (*sulfur_x3d_audio_stream_function)(void *user, bool output, const char *device_id,
    const char *const *identifiers, size_t identifier_count, sulfur_audio_stream **stream);

typedef struct sulfur_x3d_audio_configuration {
    sulfur_audio_renderer *renderer;
    uint32_t sample_rate;
    double time_origin;
    size_t max_sounds;
    sulfur_x3d_audio_capture_function capture;
    void *capture_user;
    const char *destination_device_id;
    sulfur_x3d_audio_stream_function resolve_stream;
    void *stream_user;
} sulfur_x3d_audio_configuration;

sulfur_status sulfur_x3d_runtime_enable_audio(sulfur_x3d_runtime *runtime, const sulfur_x3d_audio_configuration *config);
sulfur_status sulfur_x3d_runtime_add_audio_listener(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref listener,
    sulfur_audio_renderer *renderer);
sulfur_status sulfur_x3d_runtime_render_audio(sulfur_x3d_runtime *runtime,uint64_t frame,
    const sulfur_audio_buffer_view *destinations,size_t count);
sulfur_status sulfur_x3d_runtime_set_convolver_impulse(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const sulfur_audio_resource *impulse,bool normalize);
sulfur_status sulfur_x3d_runtime_render_streams(sulfur_x3d_runtime *runtime, size_t max_frames);
sulfur_status sulfur_x3d_runtime_analyser_data(sulfur_x3d_runtime *runtime, sulfur_x3d_node_ref node,
    bool frequency, float *samples, size_t count);
sulfur_status sulfur_x3d_runtime_enable_scripts(sulfur_x3d_runtime *runtime, const sulfur_x3d_script_configuration *config);
sulfur_status sulfur_x3d_runtime_enable_scripts_with_permission(sulfur_x3d_runtime *runtime,
    const sulfur_x3d_script_configuration *config, sulfur_x3d_script_permission_function allow_script, void *permission_user);
sulfur_x3d_script_stats sulfur_x3d_runtime_script_stats(const sulfur_x3d_runtime *runtime);
bool sulfur_x3d_runtime_scripts_pending(const sulfur_x3d_runtime *runtime);
bool sulfur_x3d_runtime_scripts_initializing(const sulfur_x3d_runtime *runtime);
bool sulfur_x3d_runtime_scripts_prepares_events(const sulfur_x3d_runtime *runtime);
const char *sulfur_x3d_runtime_script_error(const sulfur_x3d_runtime *runtime);
const sulfur_x3d_document_diagnostic *sulfur_x3d_runtime_diagnostics(const sulfur_x3d_runtime *runtime,
    size_t *count, size_t *omitted, uint64_t *revision);
void sulfur_x3d_runtime_shutdown_scripts(sulfur_x3d_runtime *runtime);
void sulfur_x3d_runtime_destroy(sulfur_x3d_runtime *runtime);
sulfur_status sulfur_x3d_runtime_step(sulfur_x3d_runtime *runtime, double time, float aspect);
sulfur_status sulfur_x3d_runtime_send(sulfur_x3d_runtime *runtime, uint32_t scope, uint32_t source_node,
    const char *field, sulfur_x3d_field_type type, const double *components, size_t count);
void sulfur_x3d_runtime_trace(sulfur_x3d_runtime *runtime, bool enabled);
const sulfur_x3d_route_trace *sulfur_x3d_runtime_get_trace(const sulfur_x3d_runtime *runtime, uint32_t route);

sulfur_status sulfur_x3d_get_binding(const sulfur_x3d *model, uint32_t source_node, sulfur_x3d_binding *binding);
sulfur_status sulfur_x3d_get_document_binding(const sulfur_x3d *model, uint32_t document_index,
    uint32_t source_node, sulfur_x3d_binding *binding);
const sulfur_mesh *sulfur_x3d_get_explicit_mesh(const sulfur_x3d *model, uint32_t source_node);
const sulfur_spatial_text *sulfur_x3d_get_text(const sulfur_x3d *model, uint32_t source_node);
const char *sulfur_x3d_get_font_language(const sulfur_x3d *model, uint32_t source_node);
const sulfur_x3d_material_texture *sulfur_x3d_get_material_texture(
    const sulfur_x3d *model, uint32_t material_node, const char *field);
sulfur_status sulfur_x3d_document_convert(const sulfur_x3d_document *document,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **model);
const sulfur_x3d_scene_information *sulfur_x3d_get_scene_information(const sulfur_x3d *model);
const sulfur_x3d_document *sulfur_x3d_get_source_document(const sulfur_x3d *model);
const char *sulfur_x3d_get_document_source(const sulfur_x3d *model, uint32_t document_index);
sulfur_status sulfur_x3d_get_viewpoint(const sulfur_x3d *model, uint32_t index, uint32_t *occurrence);
sulfur_status sulfur_x3d_select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index);
sulfur_status sulfur_x3d_select_viewpoint_at(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, float aspect, double time);
sulfur_status sulfur_x3d_update_view(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index,
    float aspect);

sulfur_status sulfur_x3d_load_memory(const void *data, size_t size, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **document);
sulfur_status sulfur_x3d_load_file(const char *path, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **document);
const sulfur_scene_asset *sulfur_x3d_get_scene(const sulfur_x3d *document);
void sulfur_x3d_destroy(sulfur_x3d *document);

#ifdef __cplusplus
}
#endif

#endif
