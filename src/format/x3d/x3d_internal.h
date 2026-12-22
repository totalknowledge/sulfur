#ifndef SULFUR_X3D_INTERNAL_H
#define SULFUR_X3D_INTERNAL_H

#include <sulfur/animation.h>
#include <sulfur/mesh.h>
#include <sulfur/format/scene_document.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/format/audio.h>
#include <sulfur/audio/graph.h>
#include <sulfur/audio/binaural.h>
#include <sulfur/scene_audio.h>
#include <sulfur/version.h>

#include "../asset_io_internal.h"
#include "../image/image_internal.h"
#define SULFUR_X3D_SCENE_DOCUMENT
#include "fields_internal.h"
#include "script_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum element {
    X3D_ROOT, X3D_HEAD, X3D_META, X3D_SCENE, X3D_GROUP, X3D_TRANSFORM, X3D_SHAPE,
    X3D_APPEARANCE, X3D_MATERIAL, X3D_UNLIT, X3D_PHYSICAL,
    X3D_BOX, X3D_SPHERE, X3D_CYLINDER, X3D_CONE, X3D_DIRECTIONAL, X3D_VIEWPOINT, X3D_UNKNOWN, X3D_TWO_SIDED
};

struct x3d_extrusion {
    sulfur_primitive_extrusion_description desc;
    sulfur_mesh_mappings mappings;
    void *mapping_storage;
    void *fields[4];
};

struct x3d_nurbs_geometry;

struct x3d_mesh {
    struct x3d_mesh *next;
    sulfur_primitive_mesh *primitive;
    sulfur_mesh *explicit_mesh;
    struct x3d_extrusion *extrusion;
    struct x3d_nurbs_geometry *nurbs;
    sulfur_spatial_text text;
    sulfur_spatial_text_options text_layout;
    sulfur_font *text_font;
    sulfur_mesh_section sections[6];
    sulfur_mesh_material material;
    sulfur_mesh_asset asset;
    sulfur_mesh_material *local_materials;
    uint32_t *shared_materials;
    uint32_t first_shape, index, geometry_source;
    uint32_t elevation_columns, elevation_count;
    float elevation_dx, elevation_dz;
    sulfur_vec3d origin;
    const char *geometry_type;
    bool solid, geometry_seen, appearance_seen, material_seen;
    bool rebased, is_text, script_geometry, routed_text, animated_polygon, reverse_winding;
};

struct x3d_deformation {
    sulfur_scene_skin skin;
    sulfur_skin_joint *joints;
    uint32_t *first_influence;
    sulfur_skin_influence *influences;
    sulfur_vec3f *positions, *normals;
    sulfur_scene_morph *morphs;
    sulfur_morph_shape *shapes;
    uint32_t *sources;
    uint32_t morph_count, source_points;
    sulfur_mat4d morph_to_geometry;
    const struct x3d_mesh *source_mesh;
};

struct x3d_viewpoint {
    char *description;
};

struct x3d_background {
    sulfur_scene_environment environment;
    sulfur_environment_source source;
    sulfur_environment_backdrop backdrop;
    sulfur_environment_color_stop *stops;
    const sulfur_texture_resource *textures[SULFUR_ENVIRONMENT_FACE_COUNT];
};

struct x3d_interpolator;

struct x3d_route;

struct x3d_route_field;

struct x3d_route_node;

struct x3d_name_binding;

struct x3d_proto_route;

struct x3d_motion;

struct x3d_motion_association;

struct x3d_stream_identifiers;

struct x3d_binding {
    sulfur_x3d_binding published;
    struct x3d_background *background;
    float acoustic_coefficients[4];
    uint32_t acoustic_source;
    bool acoustic_enabled, acoustic_authored;
    float line_width;
    struct x3d_interpolator *interpolator;
    struct x3d_mesh *geometry;
    struct x3d_mesh *shape_geometry;
    struct x3d_deformation *deformation;
    sulfur_x3d_material_texture *textures;
    uint32_t texture_count;
    sulfur_mesh_map texture;
    sulfur_texture_resource image_binding;
    sulfur_texture_transform uv_transform;
    sulfur_font *font;
    sulfur_spatial_text_options text_options;
    sulfur_font_style font_face;
    char *language;
    unsigned texture_components;
    uint32_t next_shape, root_definition, source_material;
    uint32_t nurbs_divisions[2];
    bool resource_ready, texture_resolved, font_resolved, inline_node;
};

struct x3d_definition_ref {
    sulfur_x3d_node_ref node;
    bool transform_target, hanim_segment;
};

struct x3d_stream_identifiers {
    char **values;
    size_t count;
};

enum x3d_audio_source_kind {
    AUDIO_CLIP, AUDIO_BUFFER, AUDIO_OSCILLATOR, AUDIO_MICROPHONE, AUDIO_LISTENER, AUDIO_STREAM,
};

struct x3d_audio_clip {
    uint32_t definition;
    sulfur_audio_resource *resource;
    unsigned char *encoded;
    size_t encoded_size;
    double duration;
    float pitch, gain, detune, frequency;
    bool loop, track_view, doppler;
    enum x3d_audio_source_kind kind;
    sulfur_audio_oscillator_type waveform;
    uint32_t wave_definition;
    sulfur_audio_periodic_wave *wave;
    char *device;
    struct x3d_stream_identifiers identifiers;
    uint64_t loop_first, loop_end;
    sulfur_vec3d position;
    sulfur_quatd orientation;
};

struct x3d_audio_processor {
    sulfur_audio_node_kind kind;
    sulfur_audio_biquad_type filter;
    sulfur_audio_channel_configuration channels;
    uint32_t selected_channel, output_count, input_count, oversample;
    uint32_t *outputs, *feedback_inputs;
    uint32_t feedback_count;
    double max_delay, delay;
    float gain, frequency, detune, quality;
    float dynamics[5];
    sulfur_audio_analyser_configuration analyser;
    float *samples;
    size_t sample_count;
    sulfur_audio_resource *impulse;
    bool normalize, impulse_replaced;
};

struct x3d_sound {
    uint32_t definition;
    sulfur_scene_audio_emitter emitter;
    char *device;
    uint32_t max_channels;
    float intensity, priority;
    sulfur_audio_channel_count_mode channel_mode;
    bool enabled, destination, hrtf, doppler, stream_destination;
    struct x3d_stream_identifiers identifiers;
    struct x3d_audio_processor processor;
};

struct sulfur_x3d {
    atomic_size_t references;
    sulfur_scene *scene;
    sulfur_scene_document *external_model;
    const sulfur_scene_asset *asset;
    struct x3d_motion_association *motions;
    uint32_t motion_count, motion_capacity;
    struct sulfur_x3d *next_document;
    char *source;
    sulfur_x3d_document *imported_document, *expanded_document;
    uint32_t document_index, mesh_offset, material_offset, camera_offset, light_offset;
    uint32_t default_view, inline_count;
    bool default_headlight, canonical_source, bindings_published;
    bool inline_geometry_bound, has_scripts;
    struct x3d_mesh *meshes;
    sulfur_x3d_scene_information info;
    size_t diagnostic_capacity;
    bool diagnostic_allocation_failed;
    struct x3d_viewpoint *viewpoints;
    uint32_t description_count, viewpoint_capacity, headlight, initial_navigation;
    uint32_t *viewpoint_occurrences;
    uint32_t initial_background, initial_fog;
    uint64_t geometry_bytes;
    struct x3d_binding *bindings;
    uint32_t binding_count, interpolator_count, authored_interpolator_count;
    struct x3d_route *routes;
    struct x3d_route_field *route_fields;
    struct x3d_route_node *route_nodes;
    struct x3d_name_binding *names;
    struct x3d_proto_route *proto_routes;
    uint32_t proto_route_count, proto_route_capacity;
    uint32_t *scope_inlines;
    uint32_t name_count, name_capacity, scope_capacity;
    struct x3d_definition_ref *definition_refs;
    uint32_t definition_ref_count;
    uint32_t route_count, route_capacity, field_count, field_capacity, node_count, node_capacity, route_scope_count;
    uint32_t route_target_count, requests, composed_nodes, inline_depth, external_depth;
    size_t transferred;
    sulfur_x3d_composition_limits composition_limits;
    size_t retained_bytes[3], inline_retained_limit[3];
    size_t interpolator_bytes;
    struct x3d_interpolator **interpolators;
    sulfur_mesh_image *images;
    uint32_t image_count;
    sulfur_font_cache *font_cache;
    struct x3d_audio_clip *audio_clips;
    struct x3d_sound *sounds;
    uint32_t audio_clip_count, audio_clip_capacity, sound_count, sound_capacity;
    size_t audio_bytes;
};

enum { X3D_IMAGE_COUNT = 256 };

struct composition {
    const sulfur_x3d_configuration *config;
    sulfur_x3d *root, *last;
    sulfur_mesh_image *images;
    sulfur_font_cache *font_cache;
    uint32_t image_count, documents, nodes, definitions, interpolator_count, inherited_depth;
    size_t parsed_bytes, image_bytes, geometry_bytes, interpolator_bytes, script_bytes;
    sulfur_asset_transfer_scope transfer;
    asset_deadline deadline;
};

struct conversion {
    const sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic *diagnostic;
    sulfur_mesh_material *materials;
    uint32_t material_count, material_capacity, default_material;
    struct composition *composition;
    double angle_unit, length_unit;
    const sulfur_x3d_field *edited_points, *edited_indices;
    const sulfur_vec3d *edited_origin;
    struct x3d_binding *edited_geometry_binding;
};

enum {
    X3D_IMAGE_SOURCE_BYTES = 16 << 20, X3D_IMAGE_DIMENSION = 4096,
};

enum x3d_property { X3D_COORD, X3D_NORMAL, X3D_COLOR, X3D_TEXCOORD, X3D_PROPERTY_COUNT };

struct x3d_geometry_type {
    const char *name, *index, *counts, *fields;
    sulfur_mesh_input_topology topology;
    uint32_t face_size;
};

enum { X3D_GEOMETRY_ITEMS = 2000000, X3D_POLYGON_CORNERS = 65536 };

struct x3d_property_input {
    const sulfur_x3d_node *node, *texcoord_group;
    const sulfur_x3d_field *values, *index;
    sulfur_mesh_attribute attribute;
    uint32_t *packed_indices;
    void *data;
    bool per_vertex;
};

struct x3d_topology_input {
    uint32_t *vertices, *sizes;
    uint32_t count, runs, faces, largest_run;
};

enum x3d_planar_type {
    X3D_PLANAR_NONE, X3D_ARC_2D, X3D_ARC_CLOSE_2D, X3D_CIRCLE_2D, X3D_DISK_2D,
    X3D_POLYLINE_2D, X3D_POLYPOINT_2D, X3D_RECTANGLE_2D, X3D_TRIANGLE_SET_2D,
};

enum { X3D_NURBS_CONTROLS = 262144, X3D_NURBS_SUBDIVISIONS = 2048 };

struct x3d_nurbs {
    sulfur_nurbs_surface surface;
    sulfur_vec3d *points;
    double *weights, *knots[2];
    uint32_t subdivisions[2];
    uint32_t authored_dimensions[2];
};

struct x3d_nurbs_geometry {
    struct x3d_nurbs control, texture;
    sulfur_nurbs_tessellation settings;
    sulfur_vec3d linear_points[4];
    double linear_knots[4];
};

enum { X3D_INTERPOLATOR_COUNT = 1024, X3D_INTERPOLATOR_BYTES = 64 << 20 };

struct x3d_interpolator_type {
    const char *name;
    sulfur_x3d_field_type output;
    sulfur_animation_interpolator_mode mode;
    unsigned components;
    bool array, nurbs, surface;
};

struct x3d_interpolator {
    sulfur_x3d_interpolator_information info;
    const struct x3d_interpolator_type *type;
    sulfur_animation_interpolator *keys;
    sulfur_x3d_interpolator_values authored;
    double *authored_values;
    struct x3d_nurbs nurbs;
    double angle_unit;
    uint32_t index;
};

enum { X3D_SCENE_DEPTH = 256, X3D_SCENE_OCCURRENCES = 1048576 };

enum x3d_sensor_kind {
    SENSOR_NONE, SENSOR_TOUCH, SENSOR_PLANE, SENSOR_CYLINDER, SENSOR_SPHERE, SENSOR_KEY, SENSOR_STRING,
    SENSOR_PROXIMITY, SENSOR_VISIBILITY, SENSOR_TRANSFORM, SENSOR_COLLISION, SENSOR_ANCHOR, SENSOR_LOAD,
};

struct x3d_sensor_config {
    enum x3d_sensor_kind kind;
    uint32_t target;
    bool enabled, auto_offset, deletion_allowed;
    sulfur_vec3d center, size, offset;
    sulfur_vec2d minimum, maximum;
    sulfur_quatd axis, orientation;
    double disk_angle, minimum_angle, maximum_angle, angle;
    char description[160];
    uint32_t watch_nodes[16];
    uint32_t watch_count;
    double timeout;
    const char *anchor_source;
    const char *const *anchor_urls, *const *anchor_parameters;
    size_t anchor_url_count, anchor_parameter_count;
};

enum {
    X3D_AUDIO_SOURCE_BYTES = 16 << 20, X3D_AUDIO_DECODED_BYTES = 64 << 20, X3D_AUDIO_BLOCK_FRAMES = 4096,
    X3D_AUDIO_SOUND_LIMIT = 64, X3D_AUDIO_LISTENER_LIMIT = 8, X3D_AUDIO_STREAM_SECONDS = 30, X3D_AUDIO_STREAM_QUEUE_SECONDS = 2,
    X3D_AUDIO_GRAPH_NODES = 128, X3D_AUDIO_DELAY_BYTES = 64 << 20,
};

enum { X3D_HANIM_JOINT_LIMIT = 4096 };

struct inline_instance {
    struct inline_instance *parent;
    sulfur_x3d *model;
    const sulfur_x3d_document *document;
    struct inline_instance **children;
    uint32_t *definitions;
    uint32_t depth, scope;
    uint32_t *mesh_copies;
    uint32_t first_route_node;
    size_t candidate;
};

enum { X3D_ROUTE_LIMIT = 4096, X3D_ROUTE_TARGET_LIMIT = 65536 };

enum x3d_route_node_kind {
    ROUTE_NONE, ROUTE_TIMER, ROUTE_INTERPOLATOR, ROUTE_TRANSFORM, ROUTE_MATERIAL,
    ROUTE_LIGHT, ROUTE_TEXTURE, ROUTE_VIEW, ROUTE_NAVIGATION, ROUTE_BACKGROUND, ROUTE_FOG,
    ROUTE_SWITCH, ROUTE_COORDINATE, ROUTE_NORMAL, ROUTE_SENSOR, ROUTE_BOOLEAN_FILTER, ROUTE_TIME_TRIGGER,
    ROUTE_BOOLEAN_TRIGGER, ROUTE_INTEGER_TRIGGER, ROUTE_INTEGER_SEQUENCE, ROUTE_BOOLEAN_TOGGLE,
    ROUTE_GROUP, ROUTE_INLINE, ROUTE_INDEX, ROUTE_TEXT,
    ROUTE_PROTOTYPE, ROUTE_DISPLACER, ROUTE_MOTION, ROUTE_EXTRUSION, ROUTE_ELEVATION, ROUTE_SCRIPT, ROUTE_IMAGE,
    ROUTE_AUDIO_CLIP, ROUTE_SOUND, ROUTE_AUDIO_PROCESSOR, ROUTE_ACOUSTIC,
};

struct x3d_route_node {
    enum x3d_route_node_kind kind;
    uint32_t scope, source, document_node, definition, interpolator, first_field;
    uint32_t authored_count;
    int32_t integer_key;
    double *sequence[2];
    size_t sequence_count[2];
    const struct x3d_mesh *generated_mesh;
    uint32_t generated_mesh_index;
    uint32_t target_count, *targets;
    uint32_t *morph_channels;
    const struct x3d_deformation **target_deformations;
    int32_t *displacer_indices;
    double *displacements;
    size_t displacer_index_count, displacement_count;
    struct x3d_motion *motion;
    const struct x3d_mesh **target_meshes;
    double angle_unit;
    sulfur_spatial_transform transform;
    sulfur_texture_transform texture;
    struct x3d_sensor_config *sensor;
    char *inline_urls, *inline_source, *inline_ancestors;
    size_t inline_url_bytes, inline_url_count, inline_preferred, inline_ancestor_bytes;
    uint32_t inline_depth;
    double refresh_interval, refresh_limit, inline_unit_meters;
    bool inline_load, inline_loaded, toggle;
    sulfur_status inline_status;
    bool visible;
    const struct x3d_binding *binding;
    unsigned major;
    char *node_type;
    x3d_script_source *script_source;
    const sulfur_x3d_document *script_document;
    bool script_load;
    const sulfur_x3d_document *document;
};

struct x3d_route_field {
    const sulfur_x3d_field_definition *definition;
    uint32_t node, next;
};

struct x3d_route {
    sulfur_x3d_route_information info;
    uint32_t from, to;
    uint32_t from_import, to_import;
};

struct x3d_name_binding {
    sulfur_x3d_name_information info;
    uint32_t node, name_scope;
};

struct x3d_proto_route {
    uint32_t interface, body;
    bool input, output;
};

enum { X3D_MOTION_GROUPS = 4096, X3D_MOTION_CHANNELS = 9*X3D_MOTION_GROUPS };

struct x3d_motion_group {
    char *name;
    uint32_t first;
    uint8_t count, channels[9];
};

struct x3d_motion {
    char *name, *description, *joints, *channels;
    struct x3d_motion_group *groups;
    uint32_t group_count, channel_count, frame_count;
    size_t bytes;
    double *values;
    bool *enabled_channels;
    uint32_t enabled_count;
    int32_t start, end, frame, increment, loa;
    double duration;
    bool enabled, loop, authored_frame;
};

struct x3d_motion_joint {
    char *name;
    uint32_t route_node;
};

struct x3d_motion_association {
    uint32_t motion_node, humanoid, slot;
    struct x3d_motion_joint *joints;
    uint32_t joint_count, joint_capacity;
    bool enabled;
};

/* Script source is bounded by the document's total script bytes; the worker's policy value budget bounds the
 * request that carries it. */
enum { MAX_SCRIPT_BYTES = 8U << 20, MAX_SCRIPT_SOURCE = MAX_SCRIPT_BYTES };

struct x3d_interpolator_state {
    sulfur_animation_interpolator *keys;
    struct x3d_nurbs nurbs;
    sulfur_vec2d lower, upper;
    sulfur_x3d_interpolator_result result;
    float *buffer;
    size_t capacity, override_bytes;
    uint32_t key_count;
    double *authored_edits[2];
    uint32_t authored_edit_counts[2];
    bool has_authored_edit[2];
    bool replaced, initialized;
};

struct x3d_interpolation_workspace {
    size_t override_bytes, buffer_bytes, authored_edit_bytes;
    uint32_t count;
    struct x3d_interpolator_state states[];
};

struct x3d_event_value {
    const double *values;
    const char *text, *strings;
    const uint32_t *nodes;
    size_t count, bytes;
    double scalar[4];
};

struct x3d_runtime_field {
    sulfur_x3d_runtime *runtime;
    uint32_t index;
    sulfur_event_endpoint input, output;
    sulfur_event_endpoint prototype_input, prototype_output;
};

enum { X3D_SENSOR_OCCURRENCE_LIMIT = 65536, X3D_SENSOR_TEXT_LIMIT = 4096, X3D_SENSOR_OUTPUT_LIMIT = 32 };

struct x3d_sensor_occurrence {
    uint32_t occurrence;
    sulfur_scene_region_sample region;
};

struct x3d_region_event {
    uint32_t index, occurrence, order;
    double time;
    sulfur_scene_region_change change;
    sulfur_scene_region_pose pose;
};

struct x3d_runtime_sensor {
    struct x3d_sensor_config config;
    sulfur_x3d_sensor_information info;
    uint32_t index, first, count, selected;
    sulfur_scene_drag drag;
    sulfur_vec3d translation, position, pivot;
    sulfur_quatd rotation, orientation, drag_axis;
    double angle, load_began, load_progress;
    bool load_active, load_settled;
    char *entered;
    size_t entered_size;
};

struct x3d_inline_budget {
    atomic_uint references, script_jobs;
    atomic_size_t image_bytes;
    sulfur_asset_transfer_budget *transfer;
    uint32_t max_requests;
    size_t max_transfer, max_image_bytes;
};

struct x3d_replacement_image {
    sulfur_image *image;
    struct x3d_inline_budget *budget;
    size_t bytes;
};

struct sulfur_x3d_inline_job {
    atomic_uint references;
    atomic_bool cancelled;
    sulfur_x3d *model;
    x3d_script_source *scripts;
    struct x3d_inline_budget *budget;
    char *base, *ancestors, *urls;
    size_t count, preferred, ancestor_bytes, script_bytes, url_bytes;
    uint32_t index, scope_base, depth, max_dependency_depth;
    sulfur_status status;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_document_diagnostic *alternatives;
    size_t alternative_count, alternative_omitted;
    struct x3d_replacement_image *replacement;
    sulfur_scene_texture_image image;
    size_t image_work_bytes;
    bool finished, script, texture;
};

struct x3d_runtime_inline {
    char *urls;
    size_t bytes, url_count, preferred;
    sulfur_x3d_inline_job *job;
    sulfur_x3d_runtime *mounted, *retiring;
    double interval, limit, started, deadline;
    sulfur_status status;
    bool load, loaded, pending;
};


enum { X3D_NODE_CONSTANT = 256, X3D_ACCESS_CONSTANT = 260 };

struct x3d_runtime_node {
    sulfur_spatial_transform transform;
    sulfur_texture_transform texture;
    sulfur_scene_navigation navigation;
    sulfur_fog fog;
    sulfur_mesh_material material;
    sulfur_scene_light light;
    float acoustic_coefficients[4];
    bool acoustic_enabled, acoustic_edited;
    bool material_initialized, light_initialized, visible, script_started, toggle;
    int32_t integer_key;
    double *sequence[2];
    size_t sequence_count[2], sequence_index;
    sulfur_x3d_field edited_points, edited_indices;
    const struct x3d_mesh *indexed_mesh;
    uint64_t indexed_revision;
    char *edited_text;
    size_t edited_text_bytes, edited_text_count;
    bool text_edited;
    bool sequence_edited[2], sequence_emitted;
    struct x3d_extrusion *extrusion;
    int32_t *displacer_indices;
    double *displacements;
    struct x3d_motion *edited_motion;
    char *motion_description;
    int32_t motion_loa;
    bool has_motion_loa;
    sulfur_quatd rotation_baseline;
    size_t displacer_index_count, displacement_count;
    uint32_t occurrence, sensor;
    int32_t lod_level;
    bool lod_reported;
    struct x3d_runtime_sensor *interactive;
    struct x3d_runtime_inline *inline_state;
    x3d_script *script;
    struct x3d_script_access *script_access;
    x3d_script_source *script_override, *script_next;
    sulfur_x3d_inline_job *script_job, *texture_job;
    bool texture_job_ready;
    char *script_urls;
    size_t script_url_count, script_url_bytes, script_source_bytes, script_next_bytes;
    bool script_replaced, script_job_ready, script_reload_ready, script_loading_enabled, script_deferred_url;
    sulfur_embed_value script_state;
    bool script_state_pending;
};

struct x3d_runtime_route {
    sulfur_x3d_route_information info;
    sulfur_event_endpoint from, to;
    sulfur_event_connection connection;
};

struct x3d_motion_state {
    sulfur_animation_frame_player player;
    bool enabled, associated;
};

struct x3d_graph_node {
    sulfur_audio_node *node, *input, *output, *gain;
    struct x3d_runtime_voice *source;
    uint32_t definition, occurrence, group, channels;
    bool compiling, controls_set, processing;
    float applied_gain, reduction;
};

struct x3d_runtime_graph {
    uint32_t count, channel_capacity;
    size_t delay_bytes;
    sulfur_audio_graph *graph;
    uint64_t frame_origin;
    struct x3d_graph_node nodes[X3D_AUDIO_GRAPH_NODES];
};

struct x3d_runtime_voice {
    sulfur_audio_sound *sound;
    sulfur_audio_element *element;
    sulfur_audio_decoder *decoder;
    sulfur_audio_graph *graph;
    sulfur_audio_node *oscillator;
    struct x3d_runtime_graph *processing;
    sulfur_audio_stream *stream;
    sulfur_audio_buffer *stream_buffer;
    uint64_t stream_frame;
    sulfur_audio_format decoded_format;
    sulfur_audio_buffer *block;
    float *mono;
    uint32_t sensor, source, clip, destination, occurrence;
    bool active, paused, stream_channels_announced;
};

struct x3d_runtime_clip {
    float pitch, gain, detune, frequency;
    sulfur_vec3d position;
    sulfur_quatd orientation;
    bool loop, track_view, doppler;
    struct x3d_stream_identifiers identifiers;
    struct x3d_audio_clip replacement;
    bool replaced;
    size_t replacement_bytes;
    uint32_t waveform_clip;
};

struct x3d_pending_anchor {
    const sulfur_x3d_runtime *runtime;
    uint32_t node;
    double timestamp;
    bool pending;
};

struct x3d_audio_output {
    sulfur_x3d_node_ref node;
    sulfur_scene_audio *bridge;
    sulfur_audio_renderer *renderer;
    bool doppler, motion_owned, reverb_owned;
};

struct x3d_runtime_audio {
    sulfur_scene_audio *bridge;
    sulfur_scene_acoustic_geometry *acoustics;
    uint64_t acoustic_revision;
    bool acoustics_prepared;
    sulfur_x3d_audio_configuration config;
    struct x3d_audio_output outputs[X3D_AUDIO_LISTENER_LIMIT];
    size_t output_count, voice_capacity;
    sulfur_audio_renderer_group *renderers;
    bool capacity_reported, resuming;
    size_t delay_bytes;
};

struct sulfur_x3d_runtime {
    const sulfur_x3d *model;
    sulfur_x3d *mapped_model, *retained_model;
    bool account_inline;
    uint32_t *mapped_targets;
    sulfur_x3d_runtime *root;
    struct x3d_inline_budget *inline_budget;
    char *inline_ancestors;
    size_t inline_ancestor_bytes;
    sulfur_scene_instance *instance;
    sulfur_scene_subscene_mapping mapping;
    struct x3d_interpolation_workspace *interpolation;
    sulfur_event_context *events;
    struct x3d_runtime_field *fields;
    struct x3d_runtime_node *nodes;
    struct x3d_motion_state *motions;
    size_t motion_edit_bytes;
    sulfur_x3d_route_trace *trace;
    struct x3d_runtime_route *routes;
    uint32_t *timer_nodes;
    uint32_t sensor_count;
    uint32_t *interactive_nodes, *inline_nodes;
    uint32_t interactive_count, occurrence_count, keyboard, inline_count, scope_base, next_scope, inline_depth, inline_nodes_retained;
    uint32_t inline_scopes_retained;
    size_t inline_retained[3];
    struct x3d_sensor_occurrence *sensor_occurrences;
    struct x3d_region_event *region_events;
    sulfur_scene_region_span *region_spans;
    uint32_t region_event_count;
    uint64_t structure_revision;
    sulfur_input_captured_key held[64];
    sulfur_x3d_sensor_output recent[X3D_SENSOR_OUTPUT_LIMIT];
    uint64_t recent_count;
    uint32_t modifiers;
    bool pointer_down, has_environment, has_pointer, pick_deformation;
    bool tracing, initialized, stepping;
    float aspect;
    double time;
    sulfur_status error;
    sulfur_vec3f *vertices, *normals;
    uint32_t vertex_capacity;
    sulfur_x3d_script_configuration script_config;
    sulfur_x3d_script_permission_function allow_script;
    void *script_permission_user;
    char script_error[384];
    sulfur_x3d_document_diagnostic *runtime_diagnostics;
    size_t runtime_diagnostic_count, runtime_diagnostic_omitted;
    uint64_t diagnostic_revision;
    size_t scripts, script_worker_limit, script_replacement_bytes, indexed_edit_bytes, text_edit_bytes;
    double script_start_time;
    double script_step_time;
    uint64_t script_input_order;
    bool script_time_set, script_preparing_step, shutting_down_scripts, retiring_scripts;
    struct x3d_runtime_audio *audio;
    struct x3d_runtime_voice *voices;
    struct x3d_sound *sounds;
    struct x3d_runtime_clip *clips;
    uint32_t voice_count;
    uint64_t voice_revision;
    bool priority_saturated;
    bool voices_prepared, durations_announced, destinations_announced;
    struct x3d_pending_anchor pending_anchor;
};

enum { X3D_HIERARCHY_REFERENCES = 4096, X3D_URL_BYTES = 65536, X3D_URL_COUNT = 128 };

struct runtime_inline_resolution {
    sulfur_x3d_inline_job *job;
    sulfur_x3d_configuration host;
    sulfur_asset_transfer_scope transfer;
};

const struct x3d_interpolator_type *x3d_internal_interpolator_type(const char *name);
void x3d_internal_interpolator_destroy(struct x3d_interpolator *interpolator);
sulfur_status x3d_internal_prepare_interpolators(struct conversion *conversion, uint32_t count);
sulfur_status x3d_internal_publish_interpolators(struct composition *composition);
sulfur_status x3d_internal_hanim_meshes(struct conversion *conversion);
void x3d_internal_release_motion(struct x3d_motion *motion);
sulfur_status x3d_internal_prepare_motion(struct conversion *conversion,const sulfur_x3d_node *source,struct x3d_motion **out);
sulfur_status x3d_internal_prepare_motion_associations(struct conversion *conversion,const struct inline_instance *scope);
void x3d_internal_release_x3d_interpolation(void *data);
sulfur_status x3d_internal_evaluate_interpolator(const struct x3d_interpolator *interpolator,
    struct x3d_interpolation_workspace *workspace, sulfur_vec2f fraction, double timestamp, bool initial);
sulfur_status x3d_internal_time_sensor_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_time_sensor_inputs *inputs, const char **out_description);
void x3d_internal_receive_time_output(const sulfur_time_sensor_event *event,void *user);
sulfur_status x3d_internal_apply_time_input(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double value,bool *accepted);
sulfur_status x3d_internal_interpolate_route(sulfur_x3d_runtime *runtime,uint32_t node,double timestamp,const double *value);
sulfur_status x3d_internal_update_interpolator_route(sulfur_x3d_runtime *runtime, uint32_t node,
    bool update_keys, const double *values, size_t count);
sulfur_status x3d_internal_update_route_transform(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value);
sulfur_status x3d_internal_update_integer_sequence(sulfur_x3d_runtime *runtime, uint32_t index,
    const char *name, double time, const double *values, size_t count);
sulfur_status x3d_internal_update_displacer(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,const double *values,size_t count);
void x3d_internal_initialize_motion_state(struct x3d_motion_state *state,const struct x3d_motion *motion,bool associated);
sulfur_status x3d_internal_update_motion(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,double time,
    const struct x3d_event_value *payload);
sulfur_status x3d_internal_advance_motion_frames(sulfur_x3d_runtime *runtime,double time);

sulfur_status x3d_internal_resolve_texture_image(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *value, bool packed, bool backdrop, struct x3d_binding *binding);
sulfur_status x3d_internal_resolve_texture(struct conversion *conversion, const sulfur_x3d_node *node, bool backdrop);
sulfur_status x3d_internal_resolve_appearance(struct conversion *conversion, const sulfur_x3d_node *appearance,
    sulfur_x3d_binding *target);
void x3d_internal_inspect_texture_mappings(struct conversion *conversion, const sulfur_x3d_binding *shape,
    const sulfur_mesh_asset *geometry);
sulfur_status x3d_internal_update_route_material(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value);
sulfur_status x3d_internal_update_route_texture(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value);

uint32_t x3d_internal_runtime_sound(const sulfur_x3d_runtime *runtime,uint32_t definition);
uint32_t x3d_internal_runtime_clip(const sulfur_x3d_runtime *runtime,uint32_t definition);
sulfur_status x3d_internal_update_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted);
sulfur_status x3d_internal_update_acoustic_properties(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    double value,bool *accepted);
sulfur_status x3d_internal_update_audio_processor(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    const struct x3d_event_value *payload,double timestamp,bool *accepted);
sulfur_status x3d_internal_update_sound(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted);
sulfur_status x3d_internal_announce_audio_fields(sulfur_x3d_runtime *runtime,double time);
sulfur_status x3d_internal_update_audio_stream(sulfur_x3d_runtime *runtime,uint32_t node,const struct x3d_event_value *value);
sulfur_status x3d_internal_replace_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    const struct x3d_event_value *value);
sulfur_status x3d_internal_update_periodic_wave(sulfur_x3d_runtime *runtime,uint32_t node,
    const struct x3d_event_value *value);
void x3d_internal_release_voices(sulfur_x3d_runtime *runtime);
void x3d_internal_release_audio_output(sulfur_x3d_runtime *runtime);
sulfur_status x3d_internal_update_audio(sulfur_x3d_runtime *runtime);
sulfur_status x3d_internal_runtime_disable_audio(sulfur_x3d_runtime *runtime);

sulfur_status x3d_internal_resolve_acoustic_properties(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_binding *appearance);
sulfur_status x3d_internal_open_audio_decoder(const void *data, size_t size, sulfur_audio_decoder **decoder,
    sulfur_audio_decoder_information *info);
sulfur_status x3d_internal_decode_audio_clip(const struct composition *composition, size_t *used, const sulfur_asset_resource *resource,
    struct x3d_audio_clip *clip);
bool x3d_internal_audio_clip_loaded(const struct x3d_audio_clip *clip);
bool x3d_internal_audio_source_node(const char *type);
void x3d_internal_destroy_stream_identifiers(struct x3d_stream_identifiers *identifiers);
sulfur_audio_node_kind x3d_internal_audio_processor_kind(const char *type);
bool x3d_internal_audio_processor_timed(sulfur_audio_node_kind kind);
bool x3d_internal_audio_group_node(const char *type);
sulfur_status x3d_internal_audio_pcm_resource(const double *samples,size_t count,int32_t channels,double rate,
    size_t *used,struct x3d_audio_clip *clip);
void x3d_internal_audio_buffer_loop(const sulfur_x3d_document *document,const sulfur_x3d_node *node,
    struct x3d_audio_clip *clip);
sulfur_status x3d_internal_audio_clip_definition(struct conversion *conversion, const sulfur_x3d_node *source, uint32_t *clip);
sulfur_audio_channel_count_mode x3d_internal_audio_channel_count_mode(const char *name);
sulfur_audio_channel_interpretation x3d_internal_audio_channel_interpretation(const char *name);
sulfur_audio_biquad_type x3d_internal_audio_filter_type(const char *name);
extern const char *const x3d_internal_compressor_fields[5];
extern const sulfur_audio_param x3d_internal_compressor_parameters[5];
sulfur_status x3d_internal_sound_definition(struct conversion *conversion,const sulfur_x3d_node *node,
    sulfur_scene_node *definition,uint32_t depth,uint32_t *out);

sulfur_status x3d_internal_composition_status(const struct composition *composition);
sulfur_status x3d_internal_composition_resource(struct conversion *conversion, const sulfur_x3d_node *node,
    size_t index, size_t limit, sulfur_asset_resource *resource, sulfur_asset_location *location);
sulfur_status x3d_internal_convert_document(const sulfur_x3d_document *document,uint32_t inherited_depth,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out);

const sulfur_x3d_node *x3d_internal_resolved_node(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *container, bool allow_use);
float x3d_internal_document_number(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, float fallback);
bool x3d_internal_document_boolean(const struct conversion *conversion, const sulfur_x3d_node *node, const char *name);
sulfur_vec3f x3d_internal_document_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3f fallback);
bool x3d_internal_version_four(const struct conversion *conversion);
sulfur_scene_mesh x3d_internal_scene_mesh_descriptor(const struct x3d_mesh *mesh);
sulfur_vec3d x3d_internal_transform_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3d fallback);
sulfur_status x3d_internal_transform_rotation(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_quatd *rotation);
bool x3d_internal_hanim_transform(const char *type);
bool x3d_internal_event_utility(const char *type);
sulfur_status x3d_internal_spatial_definition(struct conversion *conversion, const sulfur_x3d_node *source,
    const char *container, uint32_t depth, uint32_t *out);
sulfur_status x3d_internal_prepare_document(const sulfur_x3d_document *document, struct composition *composition,
    bool root_document,uint32_t dependency_depth,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out);

void x3d_internal_conversion_diagnostic(sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_diagnostic_kind kind,
    const sulfur_x3d_node *node, const char *field, const char *reason);
void x3d_internal_diagnostic_source_at(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document,
    const sulfur_x3d_node *node);
void x3d_internal_diagnostic_source(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document);
void x3d_internal_retain_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic);
void x3d_internal_record_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic);
void x3d_internal_conversion_warning(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason, sulfur_x3d_diagnostic_kind kind, bool recovered);
bool x3d_internal_deferred_node(const sulfur_x3d_node *node);
bool x3d_internal_metadata_node(const sulfur_x3d_node *node);
void x3d_internal_unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason);
sulfur_status x3d_internal_invalid_field(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason);
void x3d_internal_inspect_fields(struct conversion *conversion, const sulfur_x3d_node *node, const char *supported);
void x3d_internal_inspect_children(struct conversion *conversion, const sulfur_x3d_node *node);
void x3d_internal_inline_diagnostic(struct composition *composition, const struct inline_instance *instance,
    const sulfur_x3d_node *node, const char *reason, sulfur_x3d_diagnostic_kind kind, bool record);
void x3d_internal_resource_diagnostic_url(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_asset_location *location,
    const char *reference);
void x3d_internal_record_runtime_diagnostic(sulfur_x3d_runtime *root,const sulfur_x3d_document_diagnostic *diagnostic);
sulfur_x3d_document_diagnostic x3d_internal_runtime_diagnostic_value(const sulfur_x3d_runtime *runtime,uint32_t index,
    sulfur_x3d_diagnostic_kind kind,const char *field,const char *effective,const char *reason);
void x3d_internal_runtime_diagnostic(sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *effective,const char *reason);

sulfur_status x3d_internal_navigation_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_navigation *out);
sulfur_status x3d_internal_background_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool textured, const sulfur_scene_environment **out);
sulfur_status x3d_internal_fog_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool local, sulfur_fog *out);
sulfur_status x3d_internal_viewpoint_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *definition);
sulfur_status x3d_internal_update_route_atmosphere(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const struct x3d_event_value *payload);
uint32_t x3d_internal_runtime_viewpoint(const sulfur_x3d_runtime *runtime);

sulfur_status x3d_internal_describe_primitive(struct x3d_mesh *mesh, sulfur_scene_mesh *descriptor);
void x3d_internal_destroy_extrusion(struct x3d_extrusion *extrusion);
enum element x3d_internal_primitive_type(const char *type);
sulfur_status x3d_internal_make_primitive(enum element type, sulfur_vec3f size, float radius, float height,
    uint32_t segments, uint32_t surfaces, sulfur_primitive_mesh **mesh);
const struct x3d_geometry_type *x3d_internal_explicit_geometry(const char *type);
sulfur_status x3d_internal_geometry_limit(struct conversion *conversion, const sulfur_x3d_node *node, const char *field,
    const char *reason);
sulfur_vec3d x3d_internal_coordinate_value(const double *values);
enum x3d_planar_type x3d_internal_planar_geometry(const char *name);
sulfur_status x3d_internal_explicit_mesh_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_geometry_type *type, struct x3d_mesh *mesh);
const char *x3d_internal_extrusion_diagnostic(const sulfur_extrusion_result *result, char *reason, size_t size);
const char *x3d_internal_extrusion_split_message(unsigned mask);
bool x3d_internal_extrusion_deadline(void *user);
void x3d_internal_nurbs_destroy(struct x3d_nurbs *nurbs);
void x3d_internal_destroy_nurbs_geometry(struct x3d_nurbs_geometry *geometry);
sulfur_status x3d_internal_nurbs_child(struct conversion *conversion, const sulfur_x3d_node *child, const char *field,
    const sulfur_x3d_node **target);
sulfur_status x3d_internal_nurbs_load(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *points, bool surface, bool texture, struct x3d_nurbs *nurbs);
sulfur_nurbs_curve x3d_internal_nurbs_curve(const struct x3d_nurbs *nurbs);
bool x3d_internal_nurbs_renderable(const char *name);
sulfur_status x3d_internal_nurbs_sets(struct conversion *conversion, uint32_t count);
sulfur_status x3d_internal_resolve_geometry(struct conversion *conversion, const sulfur_x3d_node *node);

void x3d_internal_release_inline_instance(struct inline_instance *instance);
void x3d_internal_discard_images(struct composition *composition, uint32_t count, size_t bytes);
uint32_t x3d_internal_inline_definition_slots(const sulfur_scene_asset *asset);
sulfur_status x3d_internal_discover_inline(struct composition *composition, struct inline_instance *instance);
void x3d_internal_cancel_inline_job(struct x3d_runtime_inline *inline_state);
void x3d_internal_release_inline_budget(struct x3d_inline_budget *budget);
sulfur_status x3d_internal_update_inline_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *value,bool *accepted);
void x3d_internal_initialize_inline_refresh(sulfur_x3d_runtime *runtime,double time);
sulfur_x3d_runtime *x3d_internal_runtime_in_scope(sulfur_x3d_runtime *runtime,uint32_t scope);
bool x3d_internal_runtime_inline_cancelled(void *data);
sulfur_status x3d_internal_resolve_runtime_inline(const char *source,const char *reference,size_t limit,void *data,
    sulfur_asset_resource *resource,sulfur_asset_location *location);
void x3d_internal_retain_job_diagnostic(sulfur_x3d_inline_job *job);
void x3d_internal_release_inline_subscene(void *owner);


sulfur_status x3d_internal_light_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_light_type light_type, const char *name, uint32_t *out);
sulfur_light_type x3d_internal_authored_light_type(const sulfur_x3d_node *node);
sulfur_status x3d_internal_update_route_light(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value);

sulfur_status x3d_internal_visit_physics(const sulfur_x3d *model, const sulfur_scene_document_physics_visitor *visitor,
    sulfur_x3d_document_diagnostic *diagnostic);

sulfur_status x3d_internal_resolve_prototype_document(const sulfur_x3d_document *document,uint32_t declaration,
    const char *reference,void *user,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d_document **out);
sulfur_status x3d_internal_prepare_proto_routes(struct conversion *conversion, const struct inline_instance *scope,
    unsigned version);
sulfur_status x3d_internal_prepare_names(struct conversion *conversion,const struct inline_instance *scope);
sulfur_status x3d_internal_receive_prototype_output(const sulfur_event_delivery *delivery,void *owner);
bool x3d_internal_active_scope(const sulfur_x3d_runtime *runtime,uint32_t scope);
sulfur_status x3d_internal_refresh_import_routes(sulfur_x3d_runtime *runtime);

sulfur_status x3d_internal_update_indexed_geometry(sulfur_x3d_runtime *runtime, uint32_t index,
    const double *values, size_t count, bool coordinates);
sulfur_status x3d_internal_update_route_text(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value);
sulfur_status x3d_internal_update_route_geometry(sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const double *values,size_t count);
sulfur_status x3d_internal_update_extrusion(sulfur_x3d_runtime *runtime, uint32_t index, const char *name,
    const double *values, size_t count);
void x3d_internal_release_replacement_image(void *owner);
void x3d_internal_cancel_texture_job(struct x3d_runtime_node *state);
sulfur_status x3d_internal_update_image_url(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value);
void x3d_internal_report_job_diagnostics(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job, bool recovered);
sulfur_status x3d_internal_complete_texture_load(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job);
sulfur_status x3d_internal_load_script_urls(struct runtime_inline_resolution *resolution,const char *const *urls);
sulfur_status x3d_internal_complete_script_load(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job);
sulfur_status x3d_internal_load_texture_urls(struct runtime_inline_resolution *resolution, const char *const *urls);

void x3d_internal_routes_destroy(sulfur_x3d *model);
bool x3d_internal_grouping_node(const char *name);
enum x3d_route_node_kind x3d_internal_route_node_kind(const sulfur_x3d_node *node);
bool x3d_internal_route_field_supported(enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field);
void *x3d_internal_grow_routes(void *storage, uint32_t count, uint32_t *capacity, size_t width);
sulfur_status x3d_internal_prepare_route_field(struct conversion *conversion, const struct inline_instance *scope,
    const sulfur_x3d_node *source, enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field,
    uint32_t *out);
bool x3d_internal_scene_statement(const sulfur_x3d_document *document,const sulfur_x3d_node *node);
uint32_t x3d_internal_find_name(const sulfur_x3d *model,uint32_t scope,uint32_t name_scope,const char *name,bool imported);
bool x3d_internal_route_access(const sulfur_x3d_field_definition *field,bool output);
const sulfur_x3d_field_definition *x3d_internal_resolve_route_field(const sulfur_x3d_document *document,
    const sulfur_x3d_node *node,const char *name,unsigned major,bool output);
sulfur_status x3d_internal_prepare_routes(struct composition *composition, const struct inline_instance *scope);
extern const sulfur_event_type x3d_internal_route_payload_types[43];
sulfur_status x3d_internal_emit_route_field(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double timestamp,const struct x3d_event_value *value);
sulfur_status x3d_internal_receive_route(const sulfur_event_delivery *delivery,void *owner);
sulfur_status x3d_internal_route_endpoint(sulfur_x3d_runtime *runtime,uint32_t index,bool output,sulfur_event_endpoint *out);
uint32_t x3d_internal_runtime_route_field(const sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const char *name,bool output);
sulfur_status x3d_internal_dispatch_routes(sulfur_x3d_runtime *runtime);

sulfur_status x3d_internal_bind_route_node(sulfur_x3d_runtime *runtime,uint32_t index,bool bind,double timestamp);
bool x3d_internal_definition_reference(const sulfur_x3d_runtime *runtime,uint32_t definition,uint32_t scope);
sulfur_status x3d_internal_update_group_children(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *payload);
sulfur_status x3d_internal_create_runtime(const sulfur_x3d *model,sulfur_scene_instance *instance,
    sulfur_x3d_runtime *root,sulfur_scene_subscene_mapping mapping,sulfur_x3d_runtime **out);
sulfur_status x3d_internal_advance_runtime_timers(sulfur_x3d_runtime *runtime,double time);
sulfur_status x3d_internal_refresh_runtime_tree(sulfur_x3d_runtime *runtime,double time);
bool x3d_internal_runtime_evaluated_at(const sulfur_x3d_runtime *runtime,double time);
sulfur_status x3d_internal_runtime_capture_state(const sulfur_x3d_runtime *runtime,sulfur_scene_state *state);
sulfur_status x3d_internal_runtime_restore_state(sulfur_x3d_runtime *runtime,const sulfur_scene_state *state);
void x3d_internal_runtime_services(const sulfur_x3d_runtime *runtime,double sample_period,
    sulfur_scene_document_runtime_state *state);

void x3d_internal_release_script_sources(x3d_script_source *source);
const char *x3d_internal_inline_ecmascript(const char *url);
bool x3d_internal_other_script_language(const char *url);
sulfur_status x3d_internal_copy_script_source(size_t *retained,x3d_script_source **slot,
    const char *body,size_t length,const char *name,bool external,const char *origin);
sulfur_status x3d_internal_prepare_script_source(struct conversion *conversion, const sulfur_x3d_node *source,
    struct x3d_route_node *record);
sulfur_status x3d_internal_prepare_script_references(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *source);
void x3d_internal_report_script(void *user,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *source,const char *reason);
sulfur_status x3d_internal_script_input_value(sulfur_x3d_field_type type,const struct x3d_event_value *payload,
    const struct x3d_script_access *access,sulfur_embed_value *value);
void x3d_internal_destroy_script_state(struct x3d_runtime_node *node);
const x3d_script_source *x3d_internal_runtime_script_source(const sulfur_x3d_runtime *runtime,uint32_t index);
void x3d_internal_cancel_script_job(struct x3d_runtime_node *state);
sulfur_status x3d_internal_update_script_url(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const struct x3d_event_value *value);
sulfur_status x3d_internal_update_script_load(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool enabled);
void x3d_internal_pump_scripts(sulfur_x3d_runtime *runtime,double time,double cascade_time,uint64_t input_order,bool allow_processed);
double x3d_internal_script_cascade_time(const sulfur_x3d_runtime *runtime);
uint64_t x3d_internal_script_input_order(const sulfur_x3d_runtime *runtime,double time);
bool x3d_internal_script_callbacks_pending(const sulfur_x3d_runtime *runtime,double time,bool preparing);
bool x3d_internal_request_scripts_prepare(sulfur_x3d_runtime *runtime,double time);
void x3d_internal_shutdown_scripts(sulfur_x3d_runtime *runtime,double time,bool retiring);

void x3d_internal_copy_sensor_text(char *destination,size_t capacity,const char *source);
enum x3d_sensor_kind x3d_internal_sensor_kind(const char *type);
sulfur_status x3d_internal_advance_load_sensors(sulfur_x3d_runtime *runtime, double time);
sulfur_status x3d_internal_prepare_sensor_config(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *node,struct x3d_route_node *record);
sulfur_status x3d_internal_prepare_anchor_config(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_route_node *record);
sulfur_status x3d_internal_sensor_over(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool over);
bool x3d_internal_is_keyboard_sensor(enum x3d_sensor_kind kind);
bool x3d_internal_is_pointing_sensor(enum x3d_sensor_kind kind);
bool x3d_internal_is_region_sensor(enum x3d_sensor_kind kind);
sulfur_status x3d_internal_clear_keyboard_sensor(sulfur_x3d_runtime *runtime,uint32_t index,double time);
sulfur_status x3d_internal_update_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,
    double time,const struct x3d_event_value *value);
sulfur_status x3d_internal_evaluated_sensor_camera(sulfur_x3d_runtime *runtime,double time,float aspect,
    sulfur_scene_camera_pose *pose);
sulfur_status x3d_internal_interactive_finish(sulfur_x3d_runtime *runtime,double time,sulfur_status status);
sulfur_status x3d_internal_end_pointing(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool release);
sulfur_status x3d_internal_settle_regions(sulfur_x3d_runtime *runtime,double previous,double time,sulfur_status status);

bool x3d_internal_token_in(const char *list, const char *name);
void *x3d_internal_grow(void *data, uint32_t size, uint32_t *capacity, size_t width);
const sulfur_x3d *x3d_internal_document_model(const sulfur_x3d *model, uint32_t document_index);

#endif
